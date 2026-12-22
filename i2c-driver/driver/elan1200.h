/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (C) 2026 Manuel Jesus Romero Mateos
 *
 * See elan1200.c for the full notice.
 */

/* elan1200.h -- ELAN1200 I2C-HID touchpad driver for Windows 7
 *
 * Stage: M0 skeleton. Binds ACPI\ELAN1200, maps the DesignWare I2C controller,
 * initialises it, hooks the touchpad interrupt and reads input reports.
 * The HID minidriver registration (M4) is not implemented yet.
 *
 * Values in this file were measured on an ASUS F541UJ. See docs/ for details.
 */
#ifndef _ELAN1200_H_
#define _ELAN1200_H_

#include <ntddk.h>
#include <wdm.h>
#include <ntimage.h>
#include <ntddmou.h>
#include <kbdmou.h>

/* A production build carries no diagnostics at all: with ELAN_QUIET every
 * DbgPrint disappears at compile time, and with it the hundred and eighty
 * format strings that otherwise sit in the binary for anyone to read. The
 * debug build is the same source without the define.
 */
#ifdef ELAN_QUIET
#define DbgPrint(...) do { } while (0)
#endif

/* --- SAL compatibility -------------------------------------------------
 * WDK 7.1 (and VS2008's sal.h) only ship SAL 1.0: __in / __out / __inout.
 * The _In_ / _Inout_ spellings arrive with WDK 8 + VS2012. Define the newer
 * names as no-ops when the toolchain does not provide them, so the same
 * sources build with WDK 7.1 and with a modern WDK.
 */
#ifndef _In_
#define _In_
#endif
#ifndef _In_opt_
#define _In_opt_
#endif
#ifndef _Inout_
#define _Inout_
#endif
#ifndef _Out_
#define _Out_
#endif
#ifndef _In_reads_bytes_
#define _In_reads_bytes_(size)
#endif
#ifndef _Out_writes_bytes_
#define _Out_writes_bytes_(size)
#endif
#ifndef _Out_writes_bytes_opt_
#define _Out_writes_bytes_opt_(size)
#endif

/* --- NTSTATUS compatibility -------------------------------------------
 * STATUS_DEVICE_HARDWARE_ERROR (0xC0000185) is the modern spelling of
 * STATUS_IO_DEVICE_ERROR, which is the name WDK 7.1's ntstatus.h carries.
 */
#ifndef STATUS_DEVICE_HARDWARE_ERROR
#define STATUS_DEVICE_HARDWARE_ERROR STATUS_IO_DEVICE_ERROR
#endif

#define ELAN1200_TAG            'neLE'

/* --- identity / resources (docs/01, docs/04) --- */
#define ELAN_I2C_ADDR           0x15
#define ELAN_HID_DESC_REG       0x0001
#define ELAN_REPORT_DESC_REG    0x0002
#define ELAN_INPUT_REG          0x0003
#define ELAN_COMMAND_REG        0x0005
#define ELAN_DATA_REG           0x0006
#define ELAN_HID_DESC_LEN       30
#define ELAN_MAX_INPUT_LEN      16      /* 2-byte length + report ID + payload */
#define ELAN_RPT_DESC_LEN       356

/* Command bytes on the wire are not 16-bit opcodes. Each command is one
 * byte holding (report type << 4) | report id, followed by the opcode
 * byte, plus the report id as a third byte only when it does not fit in
 * four bits. SET_POWER carries the power state in the report id field.
 */
#define HIDI2C_CMD_RESET        0x01
#define HIDI2C_CMD_GET_REPORT   0x02
#define HIDI2C_CMD_SET_REPORT   0x03
#define HIDI2C_CMD_GET_IDLE     0x04
#define HIDI2C_CMD_SET_IDLE     0x05
#define HIDI2C_CMD_GET_PROTOCOL 0x06
#define HIDI2C_CMD_SET_PROTOCOL 0x07
#define HIDI2C_CMD_SET_POWER    0x08

#define HIDI2C_TYPE_NONE        0
#define HIDI2C_TYPE_INPUT       1
#define HIDI2C_TYPE_OUTPUT      2
#define HIDI2C_TYPE_FEATURE     3
#define HIDI2C_POWER_ON         0x0000
#define HIDI2C_POWER_SLEEP      0x0001

/* Report ids taken from the pad's own report descriptor. The touch report is
 * 14 bytes (id 0x04 plus 13); 0x0d is a four-byte feature report, so a frame
 * carrying 0x0d can only be an answer to a command, never a finger position.
 */
#define ELAN_REPORT_TOUCH       0x0004
#define ELAN_REPORT_MOUSE       0x01
#define ELAN_REPORT_FEATURE_0D  0x000D
#define ELAN_RESPONSE_BUF       16

/* --- PCI location of the I2C controller (Sunrise Point-LP / Kaby Lake LPSS) ---
 * The driver installs on the controller itself (PCI\VEN_8086&DEV_9D61), not on
 * the ACPI touchpad node: on Windows 7 nothing enumerates the ACPI children of
 * the LPSS controller, so the touchpad node never exists. Owning the controller
 * also removes any dependency on the Intel Serial IO driver.
 */
#define ELAN_PCI_VENDOR         0x8086
#define ELAN_PCI_DEVICE         0x9D61      /* I2C1, 00:15.1 - the touchpad */
#define ELAN_PCI_DEVICE_ALT     0x9D60      /* I2C0, 00:15.0 - usually empty */
#define ELAN_PCI_BUS            0
#define ELAN_PCI_DEVFN          ((0x15 << 3) | 0x1)   /* 00:15.1 */

/* LPSS private register window (Intel vendor block inside BAR0) */
#define LPSS_PRIV_BASE          0x200
#define LPSS_PRIV_RESETS        0x204
#define LPSS_PRIV_CAPS          0x2FC
#define LPSS_PRIV_RESETS_FUNC_IDMA  0x7   /* linux: FUNC(0x3) | IDMA(4) */

/* Slave addresses probed on start (ELAN uses 0x15 or 0x2C depending on model) */
#define ELAN_I2C_ADDR_ALT       0x2C

/* SCL timing for a 120 MHz LPSS clock, standard mode (~107 kHz).
 * HCNT 520 + LCNT 600 = 1120 clocks per bit period.
 */
#define ELAN_SCL_HCNT           0x208
#define ELAN_SCL_LCNT           0x258
#define ELAN_SDA_HOLD           0x40

/* How the 16-bit register address is put on the wire before a read. The
 * HID-over-I2C spec says little-endian, but the pad on this board answers a
 * different question to the standard frame, so every candidate is tried and
 * the one that returns the descriptor header (1E 00) is the one kept.
 */
#define ELAN_FRAME_LE16         0
#define ELAN_FRAME_BE16         1
#define ELAN_FRAME_BYTE         2
#define ELAN_FRAME_NONE         3
#define ELAN_FRAME_LE16_STOP    4   /* write with stop, then a separate read */

/* --- DesignWare I2C registers, BAR0 relative (docs/05) --- */
#define DW_IC_CON               0x00
#define DW_IC_TAR               0x04
#define DW_IC_DATA_CMD          0x10
#define DW_IC_FS_SCL_HCNT       0x1C
#define DW_IC_FS_SCL_LCNT       0x20
#define DW_IC_INTR_MASK         0x30
#define DW_IC_RAW_INTR_STAT     0x34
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
#define DW_IC_COMP_PARAM_1      0xF4
#define DW_IC_COMP_VERSION      0xF8
#define DW_IC_COMP_TYPE         0xFC

#define DW_IC_COMP_TYPE_VALUE   0x44570140

/* v58: IC_ENABLE bit 1 asks a DesignWare controller to abandon the transfer
 * it is in, flush both FIFOs and go idle. Without it a controller that is
 * left mid-transfer keeps its transmit FIFO full for ever: TFNF never comes
 * back, every write times out at byte zero and the block looks dead.
 */
#define DW_IC_ENABLE_ABORT      0x00000002

/* IC_CON bits */
#define DW_IC_CON_MASTER            0x00000001
#define DW_IC_CON_SPEED_STANDARD    0x00000002
#define DW_IC_CON_SPEED_FAST        0x00000004
#define DW_IC_CON_RESTART_EN        0x00000020
#define DW_IC_CON_SLAVE_DISABLE     0x00000040

/* IC_STATUS bits */
#define DW_IC_STATUS_TFNF           0x00000002
#define DW_IC_STATUS_TFE            0x00000004
#define DW_IC_STATUS_RFNE           0x00000008
#define DW_IC_STATUS_MST_ACTIVITY   0x00000020

/* IC_DATA_CMD bits */
#define DW_IC_DATA_CMD_READ         0x00000100
#define DW_IC_DATA_CMD_STOP         0x00000200
#define DW_IC_DATA_CMD_RESTART      0x00000400

typedef struct _ELAN1200_DEVICE
{
    PDEVICE_OBJECT      Self;
    PDEVICE_OBJECT      PhysicalDeviceObject;
    PDEVICE_OBJECT      LowerDevice;
    BOOLEAN             Started;
    BOOLEAN             ControllerMapped;

    /* PCI identity of the controller we are bound to */
    USHORT              PciVendorId;
    USHORT              PciDeviceId;
    UCHAR               PciDevFn;           /* 00:15.1 = I2C1 (0xA9) */
    BOOLEAN             ControllerMode;     /* TRUE when bound to the PCI device */

    /* DesignWare controller */
    PVOID               Bar0;
    ULONG               Bar0Length;
    PHYSICAL_ADDRESS    Bar0Physical;
    BOOLEAN             Bar0FromPnp;

    /* I2C slave in use (probed at start) */
    USHORT              SlaveAddress;
    UCHAR               RegisterFrame;      /* ELAN_FRAME_xxx */
    BOOLEAN             Quiet;              /* no per-byte error spam */

    /* interrupt */
    PKINTERRUPT         Interrupt;
    KIRQL               IrqLevel;
    KAFFINITY           IrqAffinity;
    KINTERRUPT_MODE     IrqMode;
    KINTERRUPT_POLARITY IrqPolarity;
    BOOLEAN             IrqConnected;
    volatile LONG       IrqCount;
    volatile LONG       ReportCount;
    volatile LONG       ReadErrors;
    volatile LONG       AbortCount;
    KDPC                ReportDpc;
    ULONG               LastReportId;
    ULONG               ReportChanges;
    volatile LONG       TouchReports;
    volatile LONG       MouseReports;

    /* mouse class connection: this is what turns the pad into a pointer */
    PDEVICE_OBJECT      ClassDeviceObject;
    PVOID               ClassService;
    BOOLEAN             MouseConnected;
    ULONG               ClassServiceRva;
    volatile LONG       Injected;
    volatile LONG       WheelNotches;
    volatile LONG       RightClicks;
    volatile LONG       Clicks;
    LONG                TouchX;
    LONG                TouchY;
    LONG                TouchMoved;
    ULONG               TouchDownMs;
    BOOLEAN             FingerDown;
    UCHAR               LastButtons;

    /* Two contacts are reported as two separate frames, one per contact id,
     * so a gesture needs both of them tracked at once.
     */
    LONG                ContactsX[2];
    LONG                ContactsY[2];
    BOOLEAN             ContactsTip[2];
    BOOLEAN             ContactsSeen[2];
    ULONG               ContactsMs[2];
    ULONG               ContactsDownMs[2];  /* when each one landed */
    BOOLEAN             TwoFinger;
    BOOLEAN             TwoFingerWheeled;  /* this gesture scrolled: not a click */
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
    ULONG               PairSpread;         /* percent of the width, 50 */

    /* Buttons and wheel go out one per poll tick, 10 ms apart. Explorer
     * ignores a press and a release that arrive in the same instant, and two
     * wheel notches in one batch read as one.
     */
    LONG                ActionDx[8];
    LONG                ActionDy[8];
    USHORT              ActionButtons[8];
    LONG                ActionData[8];
    ULONG               ActionCount;
    ULONG               Sensitivity;
    ULONG               NaturalScroll;
    UCHAR               HeldButtons;

    /* tap and drag: the second quick tap leaves the button held until the
     * finger lifts again
     */
    ULONG               LastTapMs;
    BOOLEAN             Dragging;
    BOOLEAN             DragFingerSeen;
    BOOLEAN             PendingTap;         /* click held back, see TapHoldMs */
    ULONG               PendingTapMs;
    BOOLEAN             DragCandidate;      /* second tap, decision pending */
    ULONG               CandidateMs;
    LONG                CandidateX;
    LONG                CandidateY;
    BOOLEAN             TapOnlyOne;         /* no second finger during the tap */
    ULONG               LastWheelMs;
    UCHAR               HeldKind;           /* 0 left, 1 right */
    ULONG               RightZone;          /* percent; 100 disables */
    ULONG               TapHoldMs;          /* 0 sends the click at once */
    ULONG               TapMinMs;           /* a brush is shorter than this */
    ULONG               TapMaxMs;
    ULONG               TapMaxMove;         /* pad units, about a millimetre */
    ULONG               TypingGuardMs;      /* pad asleep after a keypress */
    ULONG               InertiaOn;
    LONG                ScrollSign;         /* direction of the last notch */
    ULONG               GestureNotches;
    ULONG               InertiaNotches;
    ULONG               InertiaGap;
    ULONG               InertiaCount;
    LONG                InertiaSign;
    LONG                RemX;               /* sub pixel remainder, see the gain */
    LONG                RemY;
    LONG                FiltX;              /* smoothed delta, sixteenths */
    LONG                FiltY;
    ULONG               Smooth;
    ULONG               DoubleTapMs;         /* speed: how close in time */
    ULONG               DoubleTapArea;       /* area: how close on the pad */
    LONG                LastTapX;
    LONG                LastTapY;
    ULONG               PalmSize;            /* 0 = off, see the log */
    ULONG               ContactWidth;
    ULONG               ContactHeight;
    ULONG               ContactMaxSize;
    BOOLEAN             PalmSeen;
    ULONG               DragWindowMs;       /* how long a second tap may stay down */
    ULONG               DragStartMove;      /* and how far it must move to grab */
    ULONG               MaxStep;            /* largest move per report */
    ULONG               ButtonSlop;         /* movement ignored while a button is down */
    LONG                SlopX;
    LONG                SlopY;
    BOOLEAN             SlopPassed;
    ULONG               PalmHoldMs;         /* how long the palm latch outlives it */
    ULONG               PalmBreak;          /* and how far a finger must move to end it */
    ULONG               PalmMs;
    LONG                PalmMove;
    LONG                DragTravel;          /* how far the grab has travelled */
    LONG                FailStreak;           /* reads in a row that failed */
    BOOLEAN             RecoverRequested;
    BOOLEAN             NeedsBringUp;         /* loaded without the hardware */
    ULONG               BringUpTries;
    BOOLEAN             TimersReady;
    ULONG               LastTouchMs;          /* last report 0x04 seen */
    ULONG               LastOtherMs;          /* last report that was not 0x04 */
    ULONG               ModeFixTries;
    ULONG               Diagnose;             /* run the old probing stages */
    ULONG               ReportDescLength;      /* from the HID descriptor */
    BOOLEAN             PollHold;              /* reading stopped: block dead */
    ULONG               WakeWaitMs;            /* how long the block may take */
    ULONG               LastKickMs;            /* how long the last PCI cycle took */
    ULONG               LastWallMs;            /* to notice a sleep in the loop */
    ULONG               BringUpVerdict;
    ULONG               ResumeRestart;         /* ask PnP to restart 00:15.1 */
    ULONG               RestartTries;
    ULONG               VerdictShown;
    ULONG               RecoverTries;
    ULONG               TopGuard;           /* percent of the height to distrust */
    BOOLEAN             TopIgnored;
    LONG                TapAccX;            /* pointer travel during a tap */
    LONG                TapAccY;
    ULONG               ButtonBand;         /* bottom strip that holds the buttons */
    ULONG               ButtonFrameDumps;

    /* settings are re-read every couple of seconds from a passive worker, so
     * a change in the registry applies without stopping the driver
     */
    KEVENT              ConfigEvent;
    PKTHREAD            ConfigThread;
    BOOLEAN             ConfigStop;
    volatile LONG       ConfigReads;
    UCHAR               LastReport[ELAN_MAX_INPUT_LEN];

    /* polled fallback */
    KTIMER              PollTimer;
    KDPC                PollDpc;
    BOOLEAN             PollingMode;
} ELAN1200_DEVICE, *PELAN1200_DEVICE;

/* --- dwi2c.c --- */
VOID
ElanBusRecovery(
    _Inout_ PELAN1200_DEVICE Device
    );

NTSTATUS
ElanSetReport(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ UCHAR ReportType,
    _In_ UCHAR ReportId,
    PUCHAR Data,
    _In_ ULONG DataLength,
    _In_ ULONG Style
    );

NTSTATUS
ElanSendCommand(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ UCHAR Opcode,
    _In_ UCHAR ReportType,
    _In_ UCHAR ReportId
    );

VOID
ElanReadCommandResponse(
    _Inout_ PELAN1200_DEVICE Device,
    const char *What
    );

VOID
ElanScanBus(
    _Inout_ PELAN1200_DEVICE Device
    );

ULONG
ElanPciReadId(
    _In_ ULONG DevFn
    );

NTSTATUS
ElanPciKick(
    _In_ ULONG DevFn
    );

NTSTATUS
ElanMapController(
    _Inout_ PELAN1200_DEVICE Device
    );

NTSTATUS
ElanProbeAddresses(
    _Inout_ PELAN1200_DEVICE Device
    );

VOID
ElanUnmapController(
    _Inout_ PELAN1200_DEVICE Device
    );

BOOLEAN
ElanFastWake(
    _Inout_ PELAN1200_DEVICE Device
    );

BOOLEAN
ElanControllerAnswers(
    _Inout_ PELAN1200_DEVICE Device
    );

NTSTATUS
ElanControllerInit(
    _Inout_ PELAN1200_DEVICE Device
    );

NTSTATUS
ElanI2cTransfer(
    _Inout_ PELAN1200_DEVICE Device,
    _In_reads_bytes_(TxLen) PUCHAR TxBuffer,
    _In_ ULONG TxLen,
    _Out_writes_bytes_opt_(RxLen) PUCHAR RxBuffer,
    _In_ ULONG RxLen
    );

VOID
ElanInjectMouseEx(
    _Inout_ PELAN1200_DEVICE Device,
    LONG DeltaX,
    LONG DeltaY,
    USHORT Buttons,
    LONG Extra
    );

VOID
ElanInjectMouse(
    _Inout_ PELAN1200_DEVICE Device,
    LONG DeltaX,
    LONG DeltaY,
    USHORT Buttons
    );

NTSTATUS
ElanReadInput(
    _Inout_ PELAN1200_DEVICE Device,
    _Out_writes_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length
    );

NTSTATUS
ElanReadRegister(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ USHORT Register,
    _Out_writes_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length
    );

NTSTATUS
ElanWriteRegister(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ USHORT Register,
    _In_reads_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length
    );

/* --- elan1200.c --- */
VOID
ElanReadInputReport(
    _Inout_ PELAN1200_DEVICE Device
    );

#endif /* _ELAN1200_H_ */
