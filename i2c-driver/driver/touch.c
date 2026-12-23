/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (C) 2026 Manuel Jesus Romero Mateos
 *
 * touch.c -- touch reports in, mouse packets out
 *
 * Everything here runs in the poll DPC, at DISPATCH_LEVEL, except
 * ElanTouchReset. No hardware is touched.
 */

#include "elan1200.h"

#define ELAN_SCROLL_NOTCH       60      /* pad units per wheel notch */
#define ELAN_CONTACT_STALE_MS   120     /* no frame for this long = finger gone */
#define ELAN_TAP_SETTLE_MS      200     /* no tap right after a wheel notch */
#define ELAN_GRAB_SLIDE         31      /* a tap that slides 1 mm starts no drag */
#define ELAN_GRAB_ASIDE         6       /* pixels, out of the double click box (4) */
#define ELAN_TREMOR             2       /* pad units a resting finger moves */

/* The class service wants DISPATCH_LEVEL. */
static VOID
ElanInjectMouse(
    _In_ PELAN1200_DEVICE Device,
    LONG DeltaX,
    LONG DeltaY,
    USHORT Buttons,
    LONG Extra
    )
{
    MOUSE_INPUT_DATA data;
    ULONG consumed = 0;

    if (Device->MouseClass.ClassService == NULL)
    {
        return;
    }

    RtlZeroMemory(&data, sizeof(data));
    data.Flags = MOUSE_MOVE_RELATIVE;
    data.ButtonFlags = Buttons;
    data.ButtonData = (USHORT)Extra;    /* wheel delta lives here */
    data.LastX = DeltaX;
    data.LastY = DeltaY;

    (*(PSERVICE_CALLBACK_ROUTINE)Device->MouseClass.ClassService)(
        Device->MouseClass.ClassDeviceObject, &data, &data + 1, &consumed);
}

/* --- output queue ---------------------------------------------------------
 * v37 sent a click as down and up in the same call, and a scroll as several
 * notches in the same call. Firefox and Task Manager take that; Explorer
 * does not, because it needs to see a press, breathe, and see a release.
 * One queued action leaves per poll tick.
 */
static VOID
ElanQueueAction(
    _Inout_ PELAN1200_DEVICE Device,
    LONG DeltaX,
    LONG DeltaY,
    USHORT Buttons,
    LONG Extra
    )
{
    if (Device->ActionCount >= 8)
    {
        return;         /* drop rather than flood a class queue */
    }

    Device->ActionDx[Device->ActionCount] = DeltaX;
    Device->ActionDy[Device->ActionCount] = DeltaY;
    Device->ActionButtons[Device->ActionCount] = Buttons;
    Device->ActionData[Device->ActionCount] = Extra;
    Device->ActionCount++;
}

static VOID
ElanFlushOneAction(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    ULONG i;

    if (Device->ActionCount == 0)
    {
        return;
    }

    ElanInjectMouse(Device, Device->ActionDx[0], Device->ActionDy[0],
                    Device->ActionButtons[0], Device->ActionData[0]);

    for (i = 1; i < Device->ActionCount; i++)
    {
        Device->ActionDx[i - 1] = Device->ActionDx[i];
        Device->ActionDy[i - 1] = Device->ActionDy[i];
        Device->ActionButtons[i - 1] = Device->ActionButtons[i];
        Device->ActionData[i - 1] = Device->ActionData[i];
    }
    Device->ActionCount--;
}

/* A contact only exists while its frames keep coming. The pad does not always
 * send a last frame with the tip up: it just stops talking about that contact.
 * Trusting the last frame instead of the clock left a phantom second finger
 * behind, which kept the drag button held after the finger was long gone.
 */
static BOOLEAN
ElanContactLive(
    _In_ PELAN1200_DEVICE Device,
    _In_ ULONG Index,
    _In_ ULONG Now
    )
{
    if (!Device->ContactsSeen[Index] || !Device->ContactsTip[Index])
    {
        return FALSE;
    }
    return (ULONG)(Now - Device->ContactsMs[Index]) < ELAN_CONTACT_STALE_MS;
}

/* The pointer stays where it is, whatever was still on its way to it. */
static VOID
ElanForgetMotion(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    Device->BacklogX = 0;
    Device->BacklogY = 0;
    Device->ReadyX = 0;
    Device->ReadyY = 0;
    Device->TapAccX = 0;
    Device->TapAccY = 0;
}

/* The buttons are drawn on the bottom strip of the pad, split in the middle.
 *
 * The finger that presses is not always the one the frame talks about: with one
 * finger moving the pointer and another on the button, the press can come in
 * the frame of the first (log of 22/12, 42.38 s). Of the two, the one that is
 * pressing is the lower one. The frame counts as it is, without waiting for
 * ElanHandleTouch to file it: a finger that lands and presses in one go has no
 * history yet, and that used to turn every such press into a left click.
 */
static ULONG
ElanPressingFinger(
    _In_ PELAN1200_DEVICE Device,
    _In_ ULONG Now,
    _In_ const UCHAR *Frame
    )
{
    ULONG own = Frame[3] >> 4;
    ULONG other = own ^ 1;

    return (other <= 1 && ElanContactLive(Device, other, Now) &&
            Device->ContactsY[other] > (Frame[6] | (Frame[7] << 8))) ? other : own;
}

static BOOLEAN
ElanOnRightButton(
    _In_ PELAN1200_DEVICE Device,
    LONG X,
    LONG Y
    )
{
    return (BOOLEAN)(Device->RightZone < 100 &&
                     (Device->ButtonBand >= 100 ||
                      ((ULONG)Y * 100) / ELAN_PAD_HEIGHT >= Device->ButtonBand) &&
                     ((ULONG)X * 100) / ELAN_PAD_WIDTH >= Device->RightZone);
}

static VOID
ElanHandleButtons(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ ULONG Now,
    _In_ const UCHAR *Frame
    )
{
    UCHAR buttons = Frame[11];
    BOOLEAN pressed = (BOOLEAN)((buttons & 0x01) != 0);
    BOOLEAN right = (BOOLEAN)((buttons & 0x02) != 0);
    BOOLEAN wasPressed = (BOOLEAN)((Device->HeldButtons & 0x01) != 0);
    BOOLEAN wasRight = (BOOLEAN)((Device->HeldButtons & 0x02) != 0);

    if (buttons == Device->HeldButtons)
    {
        return;
    }

    Device->SlopX = 0;              /* a new press starts its own slop */
    Device->SlopY = 0;
    Device->SlopHeld = TRUE;

    /* Bit 0 says a button is down, bit 1 would say it is the one on the
     * right, but this pad has a single switch under the whole surface and
     * never sets that bit. The zone decides instead, which is what every
     * clickpad does in software: press on the right and it is a right click.
     */
    if (pressed && !wasPressed)
    {
        LONG x = Frame[4] | (Frame[5] << 8);
        LONG y = Frame[6] | (Frame[7] << 8);
        UCHAR kind;

        Device->Presser = ElanPressingFinger(Device, Now, Frame);
        if (Device->Presser != (ULONG)(Frame[3] >> 4))
        {
            x = Device->ContactsX[Device->Presser];
            y = Device->ContactsY[Device->Presser];
        }
        DbgPrint("ELAN1200: physical press at %ld,%ld\n", x, y);

        kind = (UCHAR)(right || ElanOnRightButton(Device, x, y));
        Device->HeldKind = kind;
        Device->ExtraIgnored = FALSE;   /* one presses, the others point */
        Device->InertiaNotches = 0;
        ElanForgetMotion(Device);
        Device->LastTapMs = 0;
        Device->PendingTap = FALSE;
        Device->DragCandidate = FALSE;
        Device->FingerDown = FALSE;
        Device->ButtonUsed = TRUE;

        ElanQueueAction(Device, 0, 0,
                        kind ? MOUSE_RIGHT_BUTTON_DOWN : MOUSE_LEFT_BUTTON_DOWN, 0);
    }
    else if (!pressed && wasPressed)
    {
        ElanQueueAction(Device, 0, 0,
                        Device->HeldKind ? MOUSE_RIGHT_BUTTON_UP : MOUSE_LEFT_BUTTON_UP, 0);
        Device->HeldKind = 0;
    }
    else if (pressed && wasPressed && right != wasRight)
    {
        if (wasRight)
        {
            ElanQueueAction(Device, 0, 0, MOUSE_RIGHT_BUTTON_UP, 0);
            ElanQueueAction(Device, 0, 0, MOUSE_LEFT_BUTTON_DOWN, 0);
        }
        else
        {
            ElanQueueAction(Device, 0, 0, MOUSE_LEFT_BUTTON_UP, 0);
            ElanQueueAction(Device, 0, 0, MOUSE_RIGHT_BUTTON_DOWN, 0);
        }
    }

    Device->HeldButtons = buttons;
}

/* v57: how far apart the two fingers may sit and still be a pair.
 *
 * The rule is half the width of the pad, in any direction, so the two
 * contacts are compared by the straight line between them: squares, added,
 * compared with the square of the limit. Nothing is squared that does not fit
 * in a LONG, and there is no square root to take.
 */
static LONG
ElanPairLimit2(
    _In_ PELAN1200_DEVICE Device
    )
{
    ULONG percent = Device->PairSpread;
    LONG limit;

    if (percent < 5 || percent > 100)
    {
        percent = 50;
    }

    limit = (LONG)(((LONG)ELAN_PAD_WIDTH * (LONG)percent) / 100);
    return limit * limit;
}

static BOOLEAN
ElanPairWiderThanHalf(
    _In_ PELAN1200_DEVICE Device
    )
{
    LONG dx = Device->ContactsX[0] - Device->ContactsX[1];
    LONG dy = Device->ContactsY[0] - Device->ContactsY[1];

    return (BOOLEAN)((dx * dx + dy * dy) >= ElanPairLimit2(Device));
}

/* The finger that was there first owns the pad. With two contacts it is the
 * one that landed earlier; with only one live it is that one.
 */
static LONG
ElanOldestLive(
    _In_ PELAN1200_DEVICE Device,
    _In_ ULONG Now
    )
{
    BOOLEAN live0 = ElanContactLive(Device, 0, Now);
    BOOLEAN live1 = ElanContactLive(Device, 1, Now);

    if (live0 && live1)
    {
        return (Device->ContactsDownMs[0] <= Device->ContactsDownMs[1]) ? 0 : 1;
    }
    if (live0)
    {
        return 0;
    }
    if (live1)
    {
        return 1;
    }
    return 0;
}

/* Only the finger that owns the pad counts: no second finger, whatever it
 * does, may start a scroll, a click or a drag.
 */
static VOID
ElanGiveUpToFirstFinger(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ ULONG Now,
    _In_ PCSTR Why
    )
{
    Device->ExtraIgnored = TRUE;
    Device->PrimaryContact = ElanOldestLive(Device, Now);
    Device->TwoFinger = FALSE;
    Device->TwoFingerWheeled = FALSE;
    Device->ScrollAccum = 0;
    Device->InertiaNotches = 0;

    DbgPrint("ELAN1200: %s: from here only finger %ld counts, the others stay"
             " silent until they have all lifted\n",
             Why, Device->PrimaryContact + 1);
}

static VOID
ElanQueueClick(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    ElanQueueAction(Device, 0, 0, MOUSE_LEFT_BUTTON_DOWN, 0);
    ElanQueueAction(Device, 0, 0, MOUSE_LEFT_BUTTON_UP, 0);
}

/* The click from a tap is held back for TapHoldMs. A tap that turns into a
 * grab must not reach Windows as a click: two of those in a row are a double
 * click, and a double click on a title bar maximises the window before the
 * drag has even started. With the click still in hand we can simply drop it.
 */
static VOID
ElanServicePendingTap(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ ULONG Now
    )
{
    if (!Device->PendingTap || Device->DragCandidate)
    {
        return;     /* v67: a second tap is down, it decides about both */
    }
    if (Device->TapHoldMs != 0 &&
        (ULONG)(Now - Device->PendingTapMs) < Device->TapHoldMs)
    {
        return;
    }

    Device->PendingTap = FALSE;
    ElanQueueClick(Device);
}

/* --- pointer --------------------------------------------------------------
 *
 * Every unit the finger moves ends up on the screen, whatever its speed:
 *
 *     position -> ElanPastTremor -> gain -> Backlog -> smoothing -> Ready -> mouse
 *
 * Backlog and Ready are hundredths of a pixel and only lose what they pass on.
 * Up to v67 steps of one or two units were thrown away, and the smoothing
 * rounded every report down: at 6 mm/s the pointer covered half of its way, and
 * below 3 mm/s it did not move at all.
 */

/* A resting finger is reported a unit or two around its place. The anchor stays
 * put while the finger is within that distance and is dragged along, at that
 * distance, when it leaves. So the tremor is gone and slow movement is not: once
 * it has started, every unit counts.
 */
static LONG
ElanPastTremor(
    LONG Position,
    _Inout_ PLONG Anchor
    )
{
    LONG step = Position - *Anchor;

    if (step > ELAN_TREMOR)
    {
        step -= ELAN_TREMOR;
    }
    else if (step < -ELAN_TREMOR)
    {
        step += ELAN_TREMOR;
    }
    else
    {
        step = 0;
    }

    *Anchor += step;
    return step;
}

static VOID
ElanMovePointer(
    _Inout_ PELAN1200_DEVICE Device,
    LONG DeltaX,
    LONG DeltaY
    )
{
    Device->BacklogX += DeltaX * (LONG)Device->Sensitivity;
    Device->BacklogY += DeltaY * (LONG)Device->Sensitivity;
}

/* Takes a percentage of the backlog, and returns the whole pixels it makes. */
static LONG
ElanSmoothStep(
    _Inout_ PLONG Backlog,
    _Inout_ PLONG Ready,
    LONG Percent,
    LONG MaxStep
    )
{
    LONG part = *Backlog * Percent / 100;
    LONG pixels;

    *Backlog -= part;
    *Ready += part;
    pixels = *Ready / 100;
    *Ready -= pixels * 100;

    return pixels > MaxStep ? MaxStep : (pixels < -MaxStep ? -MaxStep : pixels);
}

/* Once per poll. It goes on for a few polls after the finger stops or lifts,
 * until the pointer is where the finger left it.
 */
static VOID
ElanServicePointer(
    _Inout_ PELAN1200_DEVICE Device,
    LONG Percent
    )
{
    LONG x = ElanSmoothStep(&Device->BacklogX, &Device->ReadyX, Percent,
                            (LONG)Device->MaxStep);
    LONG y = ElanSmoothStep(&Device->BacklogY, &Device->ReadyY, Percent,
                            (LONG)Device->MaxStep);

    if (x == 0 && y == 0)
    {
        return;
    }

    /* While a single finger is down and no button is held, the travel is also
     * remembered. If the contact turns out to be a tap the pointer is put
     * back where it was, so a click never lands a few pixels away from where
     * it was aimed. That is the "too sensitive when clicking" feeling.
     */
    if (Device->FingerDown && !Device->Dragging && Device->HeldButtons == 0)
    {
        Device->TapAccX += x;
        Device->TapAccY += y;
    }

    ElanInjectMouse(Device, x, y, 0, 0);
}

/* A second tap that moves or stays down: the button goes down and stays down.
 *
 * v72: it goes down where the pointer was left, which is on the thing to grab,
 * and what the finger has moved to get here comes after. Up to v71 it came
 * before, 3.5 mm or some 55 pixels, and the press missed a title bar whenever
 * the drag went up or down.
 *
 * If the click of the first tap is still in hand it is dropped, and Windows sees
 * a single press. If it has already gone out, a press in the same place would be
 * a double click and maximise the window: a few pixels aside, it is not.
 */
static VOID
ElanStartGrab(
    _Inout_ PELAN1200_DEVICE Device,
    LONG DeltaX,
    LONG DeltaY
    )
{
    LONG x = DeltaX * (LONG)Device->Sensitivity / 100;
    LONG y = DeltaY * (LONG)Device->Sensitivity / 100;
    LONG asideX = 0;
    LONG asideY = 0;

    if (!Device->PendingTap)
    {
        if ((x < 0 ? -x : x) >= (y < 0 ? -y : y))
        {
            asideX = x < 0 ? -ELAN_GRAB_ASIDE : ELAN_GRAB_ASIDE;
        }
        else
        {
            asideY = y < 0 ? -ELAN_GRAB_ASIDE : ELAN_GRAB_ASIDE;
        }
    }

    DbgPrint("ELAN1200: grab after %lu ms, moved %ld,%ld units, first click %s\n",
             ElanNowMs() - Device->TouchDownMs, DeltaX, DeltaY,
             Device->PendingTap ? "dropped" : "already sent");

    Device->DragCandidate = FALSE;
    Device->PendingTap = FALSE;
    Device->LastTapMs = 0;
    Device->Dragging = TRUE;
    Device->DragFingerSeen = TRUE;
    Device->DragTravel = 0;
    Device->SlopHeld = FALSE;

    ElanQueueAction(Device, asideX, asideY, MOUSE_LEFT_BUTTON_DOWN, 0);
    if (x != asideX || y != asideY)
    {
        ElanQueueAction(Device, x - asideX, y - asideY, 0, 0);
    }
}

/* A flick of two fingers keeps the page moving for a moment, one notch at a
 * time, each one a little later than the last until it stops.
 */
static VOID
ElanServiceInertia(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    if (Device->InertiaNotches == 0)
    {
        return;
    }

    if (++Device->InertiaCount < Device->InertiaGap)
    {
        return;
    }

    Device->InertiaCount = 0;
    ElanQueueAction(Device, 0, 0, MOUSE_WHEEL, Device->InertiaSign * 120);
    Device->InertiaNotches--;
    Device->InertiaGap++;
}

/* Turns the touch reports into pointer movement, scrolling and clicks.
 *
 * The pad sends one frame per contact, each with its own contact id in the
 * top nibble of the flags byte, so one finger and two fingers look the same
 * in any single frame. A gesture therefore only exists as the state of both
 * contacts seen together.
 */
static VOID
ElanHandleTouch(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ ULONG now,                     /* milliseconds */
    _In_ UCHAR Flags,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ const UCHAR *Frame
    )
{
    BOOLEAN tip = (BOOLEAN)((Flags & 0x02) != 0);
    ULONG contact = (ULONG)(Flags >> 4);
    LONG dx;
    LONG dy;
    LONG ax;
    LONG ay;
    LONG prevX;
    LONG prevY;
    LONG stepX = 0;
    LONG stepY = 0;
    BOOLEAN hadContact;
    BOOLEAN buttonsHeld;
    BOOLEAN both;
    BOOLEAN live0;
    BOOLEAN live1;
    BOOLEAN liveOther;

    /* v57: a third finger never takes part in anything, however close it is,
     * and it ends whatever the first two were doing. From that moment the pad
     * belongs to the finger that was there first: the rest are ignored until
     * they have all lifted, and then they are new fingers again.
     */
    if (contact > 1)
    {
        if (!Device->ExtraIgnored && !Device->ButtonUsed)
        {
            ElanGiveUpToFirstFinger(Device, now, "a third finger");
        }
        return;
    }

    /* Bytes twelve and thirteen of the report look like the width and height
     * of the contact: a fingertip sits around 15 to 50, and the values grow
     * at the edges. A palm is a much bigger shape, so this is the only thing
     * the pad tells us that can tell a palm from a finger.
     */
    if (Frame != NULL)
    {
        Device->ContactWidth = Frame[12];
        Device->ContactHeight = Frame[13];
        if (Frame[12] > Device->ContactMaxSize)
        {
            Device->ContactMaxSize = Frame[12];
        }
        if (Frame[13] > Device->ContactMaxSize)
        {
            Device->ContactMaxSize = Frame[13];
        }
    }

    /* v69: a thumb that presses the button is flat and as big as a palm */
    if (Device->PalmSize != 0 && !Device->ButtonUsed)
    {
        if (tip && !Device->PalmSeen &&
            (Device->ContactWidth >= Device->PalmSize ||
             Device->ContactHeight >= Device->PalmSize))
        {
            Device->PalmSeen = TRUE;
            Device->PalmMs = now;
            Device->PalmMove = 0;
            DbgPrint("ELAN1200: contact of %lu by %lu, too big to be a finger,"
                     " ignored until it lifts\n",
                     Device->ContactWidth, Device->ContactHeight);
        }

        if (Device->PalmSeen)
        {
            Device->PalmMs = now;   /* the latch lives as long as the palm is read */
            if (!tip)
            {
                Device->PalmSeen = FALSE;
                Device->ContactMaxSize = 0;
            }
            return;     /* a palm does not move the pointer and does not click */
        }

        /* v51: the same palm reads 116 to 153 tall in some frames and as a
         * normal finger in others, and in the log 31 those appearances are up
         * to 1.8 seconds apart. Ignoring one contact was a coin toss; the
         * latch now outlives the last palm-sized frame by PalmHoldMs.
         *
         * A pad that is off for a second after the hand lifts would be worse
         * than the palm, so a finger that really travels PalmBreak units
         * breaks the latch and gets the pad back at once.
         */
        if (Device->PalmHoldMs != 0 && Device->PalmMs != 0 &&
            (now - Device->PalmMs) < Device->PalmHoldMs)
        {
            if (tip && ElanContactLive(Device, contact, now))
            {
                dx = X - Device->ContactsX[contact];
                dy = Y - Device->ContactsY[contact];
                Device->PalmMove += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);

                if (Device->PalmMove >= (LONG)Device->PalmBreak)
                {
                    DbgPrint("ELAN1200: %ld units after the palm, that is a"
                             " finger: the pad is back\n", Device->PalmMove);

                    Device->PalmMs = 0;
                    Device->PalmMove = 0;
                    Device->ContactsX[contact] = X;
                    Device->ContactsY[contact] = Y;
                    Device->AnchorsX[contact] = X;
                    Device->AnchorsY[contact] = Y;
                }
            }
            else
            {
                Device->PalmMove = 0;
            }

            if (Device->PalmMs != 0)
            {
                return;
            }
        }
    }

    buttonsHeld = (BOOLEAN)(Device->HeldButtons != 0);

    prevX = Device->ContactsX[contact];
    prevY = Device->ContactsY[contact];
    hadContact = ElanContactLive(Device, contact, now);

    Device->ContactsX[contact] = X;
    Device->ContactsY[contact] = Y;
    Device->ContactsTip[contact] = tip;
    Device->ContactsMs[contact] = now;
    Device->ContactsSeen[contact] = TRUE;

    if (!hadContact)
    {
        Device->ContactsDownMs[contact] = now;      /* it has just landed */
        Device->AnchorsX[contact] = X;
        Device->AnchorsY[contact] = Y;
    }
    else if (tip)
    {
        stepX = ElanPastTremor(X, &Device->AnchorsX[contact]);
        stepY = ElanPastTremor(Y, &Device->AnchorsY[contact]);
    }

    live0 = ElanContactLive(Device, 0, now);
    live1 = ElanContactLive(Device, 1, now);
    liveOther = (contact == 0) ? live1 : live0;

    /* v68: a finger that has pressed the button is done clicking until it
     * lifts. What is left of the touch after letting go of the button lasts
     * about what a tap lasts, and used to count as one: a second click.
     */
    if (tip && !hadContact && !liveOther && !buttonsHeld)
    {
        Device->ButtonUsed = FALSE;
    }

    /* --- v57: the pad belongs to one finger ------------------------------
     * A second finger that lands more than half the width away, measured in
     * any direction, is not part of a gesture: it is somebody resting a hand
     * or holding the machine. It kills the pair, the pair never starts a
     * right click from that distance, and from then on only the finger that
     * was already down moves the pointer.
     */
    if (Device->ExtraIgnored && !live0 && !live1)
    {
        Device->ExtraIgnored = FALSE;       /* every finger is off: clean slate */
        Device->PrimaryContact = -1;
    }

    if (!Device->ExtraIgnored && !Device->ButtonUsed &&
        live0 && live1 && ElanPairWiderThanHalf(Device))
    {
        ElanGiveUpToFirstFinger(Device, now,
                                "second finger more than half a pad away");
    }

    if (Device->ExtraIgnored)
    {
        if ((LONG)contact != Device->PrimaryContact)
        {
            Device->TwoFinger = FALSE;
            Device->ScrollAccum = 0;
            return;         /* this finger does not exist */
        }
        liveOther = FALSE;  /* the finger that owns the pad is on its own */
    }

    if (liveOther)
    {
        /* a second finger was in on this: whatever it was, it was no tap */
        Device->TapOnlyOne = FALSE;
    }

    /* --- drag mode -------------------------------------------------------
     * A button is down, either the physical one or the one a second tap left
     * held. Gestures are off: no scrolling, no second click, and any finger
     * on the pad moves the pointer while the button stays down.
     *
     * v69: and it stays that way while the finger that pressed is still there.
     * It landed to press, so what the other one does is pointing, not scrolling.
     */
    if (buttonsHeld || Device->Dragging || (Device->ButtonUsed && liveOther))
    {
        Device->TwoFinger = FALSE;
        Device->ScrollAccum = 0;
        Device->FingerDown = FALSE;
        Device->DragCandidate = FALSE;
        Device->PendingTap = FALSE;     /* this is a grab: the click is off */

        if (Device->Dragging && tip)
        {
            Device->DragFingerSeen = TRUE;
        }

        if (tip && hadContact)
        {
            dx = X - prevX;
            dy = Y - prevY;

            if (dx != 0 || dy != 0)
            {
                Device->DragTravel += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);

                /* v51: pressing the button makes the finger flatten and the
                 * pad reports a few tens of units of travel that nobody asked
                 * for. The log 31 measures it: 38 units at the 90th percentile
                 * and 47 at the worst, while a real drag is thousands. So the
                 * travel up to ButtonSlop is not for the pointer. It is not
                 * paid back either: that was a jump at the start of each drag.
                 * Only for the finger that presses: the others are not pushing.
                 */
                if (buttonsHeld && Device->SlopHeld && contact == Device->Presser)
                {
                    Device->SlopX += dx;
                    Device->SlopY += dy;

                    Device->SlopHeld = (BOOLEAN)(
                        (Device->SlopX < 0 ? -Device->SlopX : Device->SlopX) +
                        (Device->SlopY < 0 ? -Device->SlopY : Device->SlopY) <
                        (LONG)Device->ButtonSlop);
                }
                else
                {
                    ElanMovePointer(Device, stepX, stepY);
                }
            }
        }

        /* The drag ends when no contact is left, judged by the clock and not
         * by the last frame the pad sent about it.
         */
        if (Device->Dragging && Device->DragFingerSeen && !live0 && !live1)
        {
            Device->Dragging = FALSE;
            Device->DragFingerSeen = FALSE;
            DbgPrint("ELAN1200: grab released after %ld units of travel\n",
                     Device->DragTravel);
            Device->DragTravel = 0;
            ElanQueueAction(Device, 0, 0, MOUSE_LEFT_BUTTON_UP, 0);
        }
        return;
    }

    /* v57: with a latched finger the pad is a one-finger pad, whatever the
     * other contact is doing out there.
     */
    both = (BOOLEAN)(live0 && live1 && !Device->ExtraIgnored);

    if (both)
    {
        if (Device->DragCandidate || Device->PendingTap)
        {
            DbgPrint("ELAN1200: two fingers now, candidate %s, tap held %s\n",
                     Device->DragCandidate ? "dropped" : "none",
                     Device->PendingTap ? "dropped" : "none");
        }
        Device->FingerDown = FALSE;
        Device->TapOnlyOne = FALSE;
        Device->DragCandidate = FALSE;
        Device->PendingTap = FALSE;

        if (!Device->TwoFinger)
        {
            Device->TwoFinger = TRUE;
            Device->TwoFingerStartMs = now;
            Device->TwoFingerMoved = 0;
            Device->TwoFingerWheeled = FALSE;
            Device->PairSpread2 = 0;
            Device->GestureNotches = 0;
            Device->InertiaNotches = 0;
            Device->ScrollAccum = 0;
            Device->LastAverageX = (Device->ContactsX[0] + Device->ContactsX[1]) / 2;
            Device->LastAverageY = (Device->ContactsY[0] + Device->ContactsY[1]) / 2;
            return;
        }

        {
            LONG sdx = Device->ContactsX[0] - Device->ContactsX[1];
            LONG sdy = Device->ContactsY[0] - Device->ContactsY[1];
            LONG d2 = sdx * sdx + sdy * sdy;

            if (d2 > Device->PairSpread2)
            {
                Device->PairSpread2 = d2;       /* the widest it has been */
            }
        }

        ax = (Device->ContactsX[0] + Device->ContactsX[1]) / 2;
        ay = (Device->ContactsY[0] + Device->ContactsY[1]) / 2;
        dx = ax - Device->LastAverageX;
        dy = ay - Device->LastAverageY;
        Device->LastAverageX = ax;
        Device->LastAverageY = ay;

        Device->TwoFingerMoved += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);

        if ((dy < 0 ? -dy : dy) >= (dx < 0 ? -dx : dx))
        {
            Device->ScrollAccum -= dy;      /* finger up, wheel the other way */

            while (Device->ScrollAccum >= ELAN_SCROLL_NOTCH)
            {
                ElanQueueAction(Device, 0, 0, MOUSE_WHEEL,
                                Device->NaturalScroll ? -120 : 120);
                Device->ScrollAccum -= ELAN_SCROLL_NOTCH;
                Device->TwoFingerWheeled = TRUE;
                Device->GestureNotches++;
                Device->ScrollSign = Device->NaturalScroll ? -1 : 1;
                Device->LastWheelMs = now;
            }
            while (Device->ScrollAccum <= -ELAN_SCROLL_NOTCH)
            {
                ElanQueueAction(Device, 0, 0, MOUSE_WHEEL,
                                Device->NaturalScroll ? 120 : -120);
                Device->ScrollAccum += ELAN_SCROLL_NOTCH;
                Device->TwoFingerWheeled = TRUE;
                Device->GestureNotches++;
                Device->ScrollSign = Device->NaturalScroll ? 1 : -1;
                Device->LastWheelMs = now;
            }
        }
        else
        {
            Device->ScrollAccum = 0;
        }
        return;
    }

    /* --- the finger is not on the pad ------------------------------------ */
    if (!tip)
    {
        Device->TopIgnored = FALSE;

        if (Device->TwoFinger && !live0 && !live1)
        {
            ULONG duration = now - Device->TwoFingerStartMs;

            Device->TwoFinger = FALSE;

            /* A flick keeps going for a moment. How far depends on how fast
             * the two fingers were moving, so a slow drag stops dead and a
             * quick flick coasts a few notches.
             */
            if (Device->InertiaOn && Device->TwoFingerWheeled)
            {
                ULONG rate = (duration > 0)
                             ? (Device->GestureNotches * 1000) / duration
                             : 0;
                ULONG coast = rate / 6;

                if (coast > 10)
                {
                    coast = 10;
                }
                if (coast >= 2)
                {
                    Device->InertiaNotches = coast;
                    Device->InertiaGap = 2;
                    Device->InertiaCount = 0;
                    Device->InertiaSign = Device->ScrollSign;
                    DbgPrint("ELAN1200: coasting %lu notch(es), %lu per second\n",
                             coast, rate);
                }
            }

            /* A short scroll that ends quickly used to leave a right click
             * behind. If the gesture moved the wheel at all, it was a scroll
             * and nothing else.
             */
            /* v57: and only if the two fingers stayed closer than half the
             * width of the pad the whole time. Two hands, one on each side,
             * are not a right click.
             */
            if (duration >= 40 && duration < 250 && Device->TwoFingerMoved < 60 &&
                !Device->TwoFingerWheeled && !Device->ButtonUsed &&
                Device->PairSpread2 < ElanPairLimit2(Device))
            {
                ElanQueueAction(Device, 0, 0, MOUSE_RIGHT_BUTTON_DOWN, 0);
                ElanQueueAction(Device, 0, 0, MOUSE_RIGHT_BUTTON_UP, 0);
            }
        }

        if (Device->DragCandidate)
        {
            /* The second tap lifted without moving: that is a double click,
             * and the click held back from the first tap goes out first.
             */
            DbgPrint("ELAN1200: second tap lifted after %lu ms -> double click\n",
                     now - Device->TouchDownMs);
            Device->DragCandidate = FALSE;

            /* v52: and the chain stops here. Leaving the time set made the
             * very next tap a new grab candidate, so three quick clicks in
             * the same place ended in a drag: the log 32 has one 88 ms after
             * a double click.
             */
            Device->LastTapMs = 0;

            if (Device->PendingTap)
            {
                Device->PendingTap = FALSE;
                ElanQueueClick(Device);
            }
            ElanQueueClick(Device);
            return;
        }

        if (Device->FingerDown)
        {
            ULONG duration = now - Device->TouchDownMs;
            BOOLEAN tap;

            Device->FingerDown = FALSE;

            tap = (BOOLEAN)(Device->TapOnlyOne &&
                            duration >= Device->TapMinMs &&
                            duration <= Device->TapMaxMs &&
                            Device->TouchMoved <= (LONG)Device->TapMaxMove &&
                            Device->HeldButtons == 0 &&
                            !liveOther &&
                            (Device->LastWheelMs == 0 ||
                             (now - Device->LastWheelMs) > ELAN_TAP_SETTLE_MS));

            DbgPrint("ELAN1200: touch %lu ms, moved %ld, size up to %lu,"
                     " at %lu%%,%lu%%, one finger %s -> %s\n",
                     duration, Device->TouchMoved, Device->ContactMaxSize,
                     (ULONG)((X * 100) / ELAN_PAD_WIDTH),
                     (ULONG)((Y * 100) / ELAN_PAD_HEIGHT),
                     Device->TapOnlyOne ? "yes" : "no",
                     tap ? "tap" : "not a tap");
            Device->ContactMaxSize = 0;

            if (tap)
            {
                Device->LastTapX = X;
                Device->LastTapY = Y;

                if (Device->TapAccX != 0 || Device->TapAccY != 0)
                {
                    DbgPrint("ELAN1200: tap, pointer put back %ld,%ld\n",
                             Device->TapAccX, Device->TapAccY);
                    ElanInjectMouse(Device, -Device->TapAccX, -Device->TapAccY, 0, 0);
                }
                ElanForgetMotion(Device);
                Device->PendingTap = TRUE;
                Device->PendingTapMs = now;

                /* v73: two short strokes in a row, to move the pointer a
                 * little, were a tap and a drag. Real taps hardly slide. Those
                 * that do still click, but the next touch only moves.
                 */
                dx = X - Device->TouchDownX;
                dy = Y - Device->TouchDownY;
                Device->LastTapMs =
                    (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) < ELAN_GRAB_SLIDE ? now : 0;
                ElanServicePendingTap(Device, now);
            }
            else
            {
                Device->LastTapMs = 0;      /* that was a move, not a tap */
            }
        }
        return;
    }

    if (Device->TwoFinger)
    {
        return;         /* one finger left over from a gesture: not a move */
    }

    /* The hand resting high on the pad is what moves the pointer while
     * typing, and the pad gives nothing that tells a palm from a finger: the
     * size bytes saturate at 85 for a fingertip and for a fist alike. So this
     * is geometry instead of shape. A contact that lands in the top band and
     * arrives alone is not a finger the user meant to use, and it is ignored
     * until it lifts: no pointer, no click, no grab.
     */
    if (Device->TopGuard != 0 &&
        !Device->FingerDown &&
        !Device->TopIgnored &&
        !liveOther &&
        (ULONG)((Y * 100) / ELAN_PAD_HEIGHT) < Device->TopGuard)
    {
        Device->TopIgnored = TRUE;
        DbgPrint("ELAN1200: contact at %lu%% of the height, top band, ignored\n",
                 (ULONG)((Y * 100) / ELAN_PAD_HEIGHT));
        return;
    }

    if (Device->TopIgnored)
    {
        return;
    }

    /* --- a second tap, and the decision waits on what the finger does ---- */
    if (Device->DragCandidate)
    {
        ULONG held = now - Device->TouchDownMs;

        dx = X - Device->TouchDownX;
        dy = Y - Device->TouchDownY;

        if ((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) >= (LONG)Device->DragStartMove)
        {
            ElanStartGrab(Device, dx, dy);
        }
        else if (held >= Device->DragWindowMs)
        {
            /* v72: a finger that stays down is holding, not clicking. This was
             * a double click, and whoever took a moment to move, or moved
             * slowly, never got a grab. What it drifted meanwhile is dropped.
             */
            ElanStartGrab(Device, 0, 0);
        }
        return;
    }

    if (!Device->FingerDown)
    {
        /* A tap is still in hand: this contact may be the start of a grab, so
         * nothing is sent until it moves or stays still long enough.
         */
        dx = X - Device->LastTapX;
        dy = Y - Device->LastTapY;

        if (Device->LastTapMs != 0 &&
            (now - Device->LastTapMs) < Device->DoubleTapMs &&
            (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) <= (LONG)Device->DoubleTapArea)
        {
            Device->DragCandidate = TRUE;
            Device->TouchDownMs = now;
            Device->TouchDownX = X;
            Device->TouchDownY = Y;
            DbgPrint("ELAN1200: second tap after %lu ms, %ld units away, waiting\n",
                     now - Device->LastTapMs,
                     (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy));
            return;
        }

        Device->InertiaNotches = 0;     /* a finger on the pad stops the coast */
        ElanForgetMotion(Device);

        if (Device->PendingTap)
        {
            Device->PendingTap = FALSE;     /* before this touch moves the pointer */
            ElanQueueClick(Device);
        }

        Device->FingerDown = TRUE;
        Device->TouchDownMs = now;
        Device->TouchDownX = X;
        Device->TouchDownY = Y;
        Device->TouchMoved = 0;
        Device->TapOnlyOne = (BOOLEAN)!Device->ButtonUsed;
        return;
    }

    if (hadContact)
    {
        dx = X - prevX;
        dy = Y - prevY;
        Device->TouchMoved += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
    }
    ElanMovePointer(Device, stepX, stepY);
}

/* --- entry points ---------------------------------------------------------- */

/* The pad does not always send the last frame, the one with the tip up, and
 * taps, double clicks and the end of a grab were only ever decided on that
 * frame. When a contact goes silent the lift is made up here, dated at its last
 * real frame, so a tap keeps its real duration. Linux does the same thing for
 * the same reason (hid-multitouch, MT_QUIRK_STICKY_FINGERS).
 */
static VOID
ElanLiftSilentContacts(
    PELAN1200_DEVICE Device,
    ULONG Now
    )
{
    ULONG i;

    for (i = 0; i < 2; i++)
    {
        if (Device->ContactsSeen[i] && Device->ContactsTip[i] &&
            !ElanContactLive(Device, i, Now))
        {
            ElanHandleTouch(Device, Device->ContactsMs[i], (UCHAR)(i << 4),
                            Device->ContactsX[i], Device->ContactsY[i], NULL);
        }
    }
}

/* One touch report, as it came off the bus: 2 bytes of length, report id, flags
 * (tip in bit 1, contact id in the top nibble), x, y, scan time, contact count,
 * button, width, height.
 */
VOID
ElanTouchFrame(
    PELAN1200_DEVICE Device,
    const UCHAR *Frame
    )
{
    ULONG now = ElanNowMs();

    /* before the new finger, or it would inherit the touch of the old one */
    ElanLiftSilentContacts(Device, now);

    ElanHandleButtons(Device, now, Frame);
    ElanHandleTouch(Device, now, Frame[3],
                    Frame[4] | (Frame[5] << 8), Frame[6] | (Frame[7] << 8), Frame);
}

/* Once per poll, with or without a report. */
VOID
ElanTouchTick(
    PELAN1200_DEVICE Device
    )
{
    ULONG now = ElanNowMs();

    ElanLiftSilentContacts(Device, now);
    ElanServicePointer(Device, 100 - (LONG)Device->Smooth);
    ElanServicePendingTap(Device, now);
    ElanServiceInertia(Device);
    ElanFlushOneAction(Device);
}

/* Polling has stopped: let go of whatever button Windows believes is pressed
 * and forget every finger. The only routine here that runs below DISPATCH_LEVEL.
 */
VOID
ElanTouchReset(
    PELAN1200_DEVICE Device
    )
{
    KIRQL irql;

    if (Device->Dragging || Device->HeldButtons != 0)
    {
        KeRaiseIrql(DISPATCH_LEVEL, &irql);
        ElanInjectMouse(Device, 0, 0,
                        Device->HeldKind ? MOUSE_RIGHT_BUTTON_UP
                                         : MOUSE_LEFT_BUTTON_UP, 0);
        KeLowerIrql(irql);
    }

    RtlZeroMemory(&Device->ActionCount,
                  sizeof(*Device) - FIELD_OFFSET(ELAN1200_DEVICE, ActionCount));
}
