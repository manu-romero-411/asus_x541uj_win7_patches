/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (C) 2026 Manuel Jesus Romero Mateos
 *
 * elan1200.h -- ELAN1200 I2C-HID touchpad driver for Windows 7
 *
 * See elan1200.c for the full notice and for how the pieces fit together.
 * Values in this file were measured on an ASUS X541UJ, see ../docs/.
 */
#ifndef ELAN1200_H
#define ELAN1200_H

#include <ntddk.h>
#include <ntddmou.h>
#include <kbdmou.h>

#define ELAN_VERSION            "v73"   /* this string has to show up in the log */
#define ELAN1200_TAG            'neLE'

/* The release build is the same source with ELAN_QUIET: every DbgPrint is dead
 * code, so the compiler drops the calls and the format strings with them.
 */
#ifdef ELAN_QUIET
#define DbgPrint(...)           do { if (0) (DbgPrint)(__VA_ARGS__); } while (0)
#endif

/* --- the pad (docs/01, docs/04) ------------------------------------------ */
#define ELAN_I2C_ADDR           0x15
#define ELAN_HID_DESC_REG       0x0001
#define ELAN_COMMAND_REG        0x0005
#define ELAN_DATA_REG           0x0006
#define ELAN_HID_DESC_LEN       30
#define ELAN_MAX_INPUT_LEN      16      /* 2-byte length + report ID + payload */

#define ELAN_PAD_WIDTH          3200
#define ELAN_PAD_HEIGHT         2198

/* Command bytes on the wire are not 16-bit opcodes. Each command is one byte
 * holding (report type << 4) | report id, followed by the opcode byte.
 * SET_POWER carries the power state in the report id field.
 */
#define HIDI2C_CMD_GET_REPORT   0x02
#define HIDI2C_CMD_SET_REPORT   0x03
#define HIDI2C_CMD_SET_POWER    0x08
#define HIDI2C_TYPE_FEATURE     3
#define HIDI2C_POWER_ON         0x00
#define HIDI2C_POWER_SLEEP      0x01

#define ELAN_REPORT_MOUSE       0x01
#define ELAN_REPORT_TOUCH       0x04

#define ELAN_FEATURE_MODE       0x03
#define ELAN_MODE_TOUCHPAD      0x03    /* 0 is mouse */

/* --- LPSS private registers, inside BAR0 --------------------------------- */
#define LPSS_PRIV_RESETS        0x204
#define LPSS_PRIV_RESETS_ON     0x7     /* linux: FUNC(0x3) | IDMA(4) */

/* SCL timing for a 120 MHz LPSS clock, standard mode (~107 kHz):
 * HCNT 520 + LCNT 600 = 1120 clocks per bit period.
 */
#define ELAN_SCL_HCNT           0x208
#define ELAN_SCL_LCNT           0x258
#define ELAN_SDA_HOLD           0x40

/* --- DesignWare I2C registers, BAR0 relative (docs/05) ------------------- */
#define DW_IC_CON               0x00
#define DW_IC_TAR               0x04
#define DW_IC_DATA_CMD          0x10
#define DW_IC_FS_SCL_HCNT       0x1C
#define DW_IC_FS_SCL_LCNT       0x20
#define DW_IC_INTR_MASK         0x30
#define DW_IC_RX_TL             0x38
#define DW_IC_TX_TL             0x3C
#define DW_IC_CLR_INTR          0x40
#define DW_IC_CLR_TX_ABRT       0x54
#define DW_IC_ENABLE            0x6C
#define DW_IC_STATUS            0x70
#define DW_IC_TXFLR             0x74
#define DW_IC_RXFLR             0x78
#define DW_IC_SDA_HOLD          0x7C
#define DW_IC_TX_ABRT_SOURCE    0x80
#define DW_IC_ENABLE_STATUS     0x9C
#define DW_IC_COMP_TYPE         0xFC

#define DW_IC_COMP_TYPE_VALUE   0x44570140
#define DW_IC_ENABLE_ABORT      0x00000002

#define DW_IC_CON_MASTER            0x00000001
#define DW_IC_CON_SPEED_STANDARD    0x00000002
#define DW_IC_CON_RESTART_EN        0x00000020
#define DW_IC_CON_SLAVE_DISABLE     0x00000040

#define DW_IC_STATUS_TFNF           0x00000002
#define DW_IC_STATUS_RFNE           0x00000008
#define DW_IC_STATUS_MST_ACTIVITY   0x00000020

#define DW_IC_DATA_CMD_READ         0x00000100
#define DW_IC_DATA_CMD_STOP         0x00000200

typedef struct _ELAN1200_DEVICE
{
    PDEVICE_OBJECT      Self;
    PDEVICE_OBJECT      LowerDevice;
    IO_REMOVE_LOCK      RemoveLock;

    /* the controller */
    PVOID               Bar0;
    ULONG               Bar0Length;
    USHORT              SlaveAddress;
    volatile LONG       AbortCount;

    /* Who may touch the hardware. Everything at passive level - bring-up and
     * power down - holds HwLock and stops the poll DPC first, so the I2C
     * controller always has exactly one user.
     */
    KMUTEX              HwLock;
    volatile LONG       Powered;            /* the function is in D0 */
    volatile LONG       NeedsBringUp;       /* the pad has to be set up again */
    ULONG               BringUpTries;

    /* worker thread: settings, bring-up and its retries */
    PKTHREAD            Worker;
    KEVENT              WorkerEvent;
    volatile LONG       WorkerStop;

    /* polling: the pad's interrupt is a line Windows 7 never routes */
    KTIMER              PollTimer;
    KDPC                PollDpc;
    volatile LONG       Polling;
    BOOLEAN             FastClock;          /* we asked for a finer clock tick */
    ULONG               FailStreak;         /* reads in a row that failed */
    ULONG               MouseStreak;        /* mouse reports with no touch one */
    ULONG               ReportCount;
    ULONG               OddFrames;

    /* handed over by mouclass, which sits right above this device */
    CONNECT_DATA        MouseClass;

    /* settings, see g_Settings in settings.c */
    ULONG               Sensitivity;
    ULONG               NaturalScroll;
    ULONG               Smooth;
    ULONG               MaxStep;
    ULONG               ButtonSlop;         /* movement ignored while a button is down */
    ULONG               PalmSize;           /* 0 = off */
    ULONG               PalmHoldMs;         /* how long the palm latch outlives it */
    ULONG               PalmBreak;          /* and how far a finger must move to end it */
    ULONG               TopGuard;           /* percent of the height to distrust */
    ULONG               RightZone;          /* percent; 100 disables */
    ULONG               ButtonBand;         /* bottom strip that holds the buttons */
    ULONG               TapHoldMs;          /* 0 sends the click at once */
    ULONG               TapMinMs;           /* a brush is shorter than this */
    ULONG               TapMaxMs;
    ULONG               TapMaxMove;         /* pad units, about 31 per millimetre */
    ULONG               DoubleTapMs;        /* a second touch this soon after a tap */
    ULONG               DoubleTapArea;      /* and this close to it may drag */
    ULONG               DragWindowMs;       /* a second tap that stays down this long grabs */
    ULONG               DragStartMove;      /* and so does one that moves this far */
    ULONG               InertiaOn;
    ULONG               PairSpread;         /* percent of the width */

    /* --- gesture state ---------------------------------------------------
     * Everything from here to the end is forgotten in one go when polling
     * stops (ElanTouchReset): a finger that was down before a sleep is not
     * down after it.
     */
    ULONG               ActionCount;
    LONG                ActionDx[8];
    LONG                ActionDy[8];
    USHORT              ActionButtons[8];
    LONG                ActionData[8];

    LONG                TouchMoved;
    ULONG               TouchDownMs;
    BOOLEAN             FingerDown;
    BOOLEAN             ButtonUsed;         /* this touch pressed the button: no tap */

    /* Two contacts are reported as two separate frames, one per contact id,
     * so a gesture needs both of them tracked at once.
     */
    LONG                ContactsX[2];
    LONG                ContactsY[2];
    LONG                AnchorsX[2];        /* the same, without the tremor */
    LONG                AnchorsY[2];
    BOOLEAN             ContactsTip[2];
    BOOLEAN             ContactsSeen[2];
    ULONG               ContactsMs[2];
    ULONG               ContactsDownMs[2];  /* when each one landed */
    BOOLEAN             TwoFinger;
    BOOLEAN             TwoFingerWheeled;   /* this gesture scrolled: not a click */
    ULONG               TwoFingerStartMs;
    LONG                TwoFingerMoved;
    LONG                ScrollAccum;
    LONG                LastAverageX;
    LONG                LastAverageY;

    /* v57: the pad belongs to one finger as soon as a second one lands far
     * away, or a third one lands at all. PrimaryContact is that finger and
     * everything else stays silent until they have all lifted.
     */
    LONG                PrimaryContact;
    BOOLEAN             ExtraIgnored;
    LONG                PairSpread2;        /* widest gap seen, squared */

    UCHAR               HeldButtons;
    UCHAR               HeldKind;           /* 0 left, 1 right */
    ULONG               Presser;            /* the finger on the button */
    LONG                SlopX;
    LONG                SlopY;
    BOOLEAN             SlopHeld;           /* pressed, and the finger has not moved yet */

    /* tap and drag: the second quick tap leaves the button held until the
     * finger lifts again
     */
    ULONG               LastTapMs;
    LONG                LastTapX;
    LONG                LastTapY;
    BOOLEAN             Dragging;
    BOOLEAN             DragFingerSeen;
    LONG                DragTravel;         /* how far the grab has travelled */
    BOOLEAN             PendingTap;         /* click held back, see TapHoldMs */
    ULONG               PendingTapMs;
    BOOLEAN             DragCandidate;      /* second tap, decision pending */
    LONG                TouchDownX;         /* where the touch landed */
    LONG                TouchDownY;
    BOOLEAN             TapOnlyOne;         /* no second finger during the tap */
    LONG                TapAccX;            /* pointer travel during a tap */
    LONG                TapAccY;

    ULONG               LastWheelMs;
    LONG                ScrollSign;         /* direction of the last notch */
    ULONG               GestureNotches;
    ULONG               InertiaNotches;
    ULONG               InertiaGap;
    ULONG               InertiaCount;
    LONG                InertiaSign;

    /* hundredths of a pixel, see ElanMovePointer */
    LONG                BacklogX;           /* moved by the finger, not smoothed yet */
    LONG                BacklogY;
    LONG                ReadyX;             /* smoothed, waiting to be a whole pixel */
    LONG                ReadyY;

    ULONG               ContactWidth;
    ULONG               ContactHeight;
    ULONG               ContactMaxSize;
    BOOLEAN             PalmSeen;
    ULONG               PalmMs;
    LONG                PalmMove;
    BOOLEAN             TopIgnored;
} ELAN1200_DEVICE, *PELAN1200_DEVICE;

/* Milliseconds since boot. Wraps every 49 days; every use is a difference. */
static __inline ULONG
ElanNowMs(VOID)
{
    return (ULONG)(KeQueryInterruptTime() / 10000);
}

/* --- elan1200.c --- */
VOID ElanDelayMs(ULONG Milliseconds);

/* --- dwi2c.c: the controller and HID over I2C --- */
NTSTATUS ElanControllerInit(PELAN1200_DEVICE Device);
VOID     ElanBusRecovery(PELAN1200_DEVICE Device);
NTSTATUS ElanFindPad(PELAN1200_DEVICE Device);
NTSTATUS ElanReadInput(PELAN1200_DEVICE Device, PUCHAR Buffer, ULONG Length);
NTSTATUS ElanSetPower(PELAN1200_DEVICE Device, UCHAR State);
NTSTATUS ElanSetFeature(PELAN1200_DEVICE Device, UCHAR ReportId, UCHAR Value);
NTSTATUS ElanGetFeature(PELAN1200_DEVICE Device, UCHAR ReportId, PUCHAR Value);

/* --- touch.c: reports in, mouse packets out --- */
VOID     ElanTouchFrame(PELAN1200_DEVICE Device, const UCHAR *Frame);
VOID     ElanTouchTick(PELAN1200_DEVICE Device);
VOID     ElanTouchReset(PELAN1200_DEVICE Device);

/* --- settings.c --- */
VOID     ElanDefaultSettings(PELAN1200_DEVICE Device);
VOID     ElanRefreshSettings(PELAN1200_DEVICE Device);

#endif /* ELAN1200_H */
