/* dwi2c.c -- DesignWare I2C master + HID-over-I2C register access
 *
 * Polled transfers only: no DMA, no controller interrupts, no SpbCx.
 * Reference: docs/05-designware-i2c.md and docs/04-i2c-hid-protocol.md
 */

#include "elan1200.h"

#define DW_TIMEOUT_US   10000
#define DW_POLL_STEP    1

static __inline ULONG
DwRead(
    _In_ PELAN1200_DEVICE Device,
    _In_ ULONG Offset
    )
{
    return READ_REGISTER_ULONG((PULONG)((PUCHAR)Device->Bar0 + Offset));
}

static __inline VOID
DwWrite(
    _In_ PELAN1200_DEVICE Device,
    _In_ ULONG Offset,
    _In_ ULONG Value
    )
{
    WRITE_REGISTER_ULONG((PULONG)((PUCHAR)Device->Bar0 + Offset), Value);
}

/* Poll IC_STATUS until every bit in Mask is set, or unchanged expectations fail. */
static NTSTATUS
DwWaitStatus(
    _In_ PELAN1200_DEVICE Device,
    _In_ ULONG Mask,
    _In_ BOOLEAN WantSet
    )
{
    ULONG elapsed = 0;

    while (elapsed < DW_TIMEOUT_US)
    {
        ULONG status = DwRead(Device, DW_IC_STATUS);

        if (WantSet ? ((status & Mask) == Mask) : ((status & Mask) == 0))
        {
            return STATUS_SUCCESS;
        }

        KeStallExecutionProcessor(DW_POLL_STEP);
        elapsed += DW_POLL_STEP;
    }

    return STATUS_IO_TIMEOUT;
}


/* ------------------------------------------------------- PCI config space
 *
 * HalGetBusDataByOffset is not supported on 64-bit Windows: on the target it
 * returns a short count (2) and no access happens at all, which is why the
 * legacy bring-up kept reporting "PCI config read failed". Configuration
 * mechanism #1 (0xCF8/0xCFC) does answer for bus 0 on every Intel chipset, and
 * the LPSS I2C controllers are always on bus 0.
 *
 * clang does not inline __inl/__outl for the Windows x64 target, so the two
 * instructions come from pio_x64.s (the MSVC/WDK path uses the intrinsics).
 */
#define ELAN_PCI_CFG_ADDRESS    0x0CF8
#define ELAN_PCI_CFG_DATA       0x0CFC
#define ELAN_PCI_CFG_ENABLE     0x80000000UL

#if defined(__clang__)
unsigned long ElanPortInLong(unsigned short Port);
void ElanPortOutLong(unsigned short Port, unsigned long Value);
#define ELAN_PORT_IN(Port)              ElanPortInLong(Port)
#define ELAN_PORT_OUT(Port, Value)      ElanPortOutLong((Port), (Value))
#else
#include <intrin.h>
#define ELAN_PORT_IN(Port)              __indword(Port)
#define ELAN_PORT_OUT(Port, Value)      __outdword((Port), (Value))
#endif

static ULONG
ElanPciCfgReadDword(
    _In_ ULONG DevFn,
    _In_ ULONG Offset
    )
{
    ELAN_PORT_OUT(ELAN_PCI_CFG_ADDRESS,
                  ELAN_PCI_CFG_ENABLE | (ELAN_PCI_BUS << 16) |
                  (DevFn << 8) | (Offset & 0xFC));
    return (ULONG)ELAN_PORT_IN(ELAN_PCI_CFG_DATA);
}

static VOID
ElanPciCfgWriteDword(
    _In_ ULONG DevFn,
    _In_ ULONG Offset,
    _In_ ULONG Value
    )
{
    ELAN_PORT_OUT(ELAN_PCI_CFG_ADDRESS,
                  ELAN_PCI_CFG_ENABLE | (ELAN_PCI_BUS << 16) |
                  (DevFn << 8) | (Offset & 0xFC));
    ELAN_PORT_OUT(ELAN_PCI_CFG_DATA, Value);
}

/* Vendor:device of a bus-0 slot, or 0 when nothing answers. Used by the legacy
 * path to print what is actually there instead of guessing.
 */
ULONG
ElanPciReadId(
    _In_ ULONG DevFn
    )
{
    ULONG id = ElanPciCfgReadDword(DevFn, 0x00);

    return (id == 0xFFFFFFFFUL) ? 0 : id;
}


/* Put the function back in D0.
 *
 * The machine has no driver bound to the I2C controllers, so Windows left them
 * powered down: the PCI command register read 0x0000 and every read inside
 * BAR0 returned 0xffffffff. Linux does the same thing through
 * pci_enable_device() -> pci_set_power_state(PCI_D0) before touching the
 * controller, so this walks the PCI capability list, finds the power
 * management capability and clears the PowerState field.
 */
#define ELAN_PCI_STATUS_CAPLIST 0x0010

static NTSTATUS
ElanPciPowerOn(
    _In_ ULONG DevFn
    )
{
    ULONG status;
    ULONG cap;
    ULONG guard;

    status = ElanPciCfgReadDword(DevFn, 0x04) >> 16;    /* status register */
    if ((status & ELAN_PCI_STATUS_CAPLIST) == 0)
    {
        DbgPrint("ELAN1200: no PCI capability list, cannot set D0\n");
        return STATUS_NOT_SUPPORTED;
    }

    cap = ElanPciCfgReadDword(DevFn, 0x34) & 0xFC;
    guard = 0;
    while (cap != 0 && guard++ < 32)
    {
        ULONG header = ElanPciCfgReadDword(DevFn, cap);

        if ((header & 0xFF) == 0x01)                    /* power management */
        {
            ULONG pmcsr_off = cap + 4;
            ULONG pmcsr = ElanPciCfgReadDword(DevFn, pmcsr_off);

            DbgPrint("ELAN1200: PM capability at 0x%02lx, PMCSR 0x%04lx\n",
                     cap, pmcsr & 0xFFFF);

            if ((pmcsr & 0x3) != 0)
            {
                ElanPciCfgWriteDword(DevFn, pmcsr_off, pmcsr & ~0x3UL);
                KeStallExecutionProcessor(10000);       /* 10 ms */
                pmcsr = ElanPciCfgReadDword(DevFn, pmcsr_off);
                DbgPrint("ELAN1200: PCI power state D%d -> D0, PMCSR now 0x%04lx\n",
                         (pmcsr & 0x3), pmcsr & 0xFFFF);
            }
            else
            {
                DbgPrint("ELAN1200: already in D0\n");
            }

            return STATUS_SUCCESS;
        }

        cap = (header >> 8) & 0xFC;
    }

    DbgPrint("ELAN1200: no power management capability in the list\n");
    return STATUS_NOT_SUPPORTED;
}

/* Bring the LPSS block out of reset.
 *
 * drivers/mfd/intel-lpss.c does this before the I2C driver is allowed to touch
 * the controller: write 0 to the reset register, then FUNC | IDMA. Until that
 * happens the DesignWare registers read back as 0xffffffff.
 */
static BOOLEAN
ElanLpssWake(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    ULONG before;
    ULONG after;
    ULONG caps;

    if (Device->Bar0Length < LPSS_PRIV_BASE + 0x100)
    {
        return FALSE;
    }

    before = DwRead(Device, LPSS_PRIV_RESETS);
    DwWrite(Device, LPSS_PRIV_RESETS, 0);
    KeStallExecutionProcessor(50);
    DwWrite(Device, LPSS_PRIV_RESETS, LPSS_PRIV_RESETS_FUNC_IDMA);
    KeStallExecutionProcessor(200);

    after = DwRead(Device, LPSS_PRIV_RESETS);
    caps  = DwRead(Device, LPSS_PRIV_CAPS);

    DbgPrint("ELAN1200: LPSS resets 0x%03x: 0x%08lx -> 0x%08lx, ctrl 0x%03x = 0x%08lx, caps 0x%03lx = 0x%08lx\n",
             LPSS_PRIV_RESETS, before, after,
             LPSS_PRIV_BASE, DwRead(Device, LPSS_PRIV_BASE),
             LPSS_PRIV_CAPS, caps);

    return (before != 0xFFFFFFFFUL);
}

/* Map BAR0 of the DesignWare controller.
 *
 * Two ways in:
 *   - bound to the PCI device (M0b): the memory resource comes from
 *     IRP_MN_START_DEVICE, which is the supported route and the one the INF in
 *     this folder uses;
 *   - bound to an ACPI child (older M0 layout): read BAR0 from PCI config space,
 *     which keeps the skeleton independent of the parent stack.
 */
NTSTATUS
ElanMapController(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    PHYSICAL_ADDRESS phys;
    NTSTATUS status;

    Device->ControllerMapped = FALSE;

    if (Device->Bar0FromPnp)
    {
        if (Device->Bar0Length < 0x1000)
        {
            DbgPrint("ELAN1200: memory resource too small (%lu bytes)\n",
                     Device->Bar0Length);
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        }

        Device->Bar0 = MmMapIoSpace(Device->Bar0Physical,
                                    Device->Bar0Length,
                                    MmNonCached);
        if (Device->Bar0 == NULL)
        {
            DbgPrint("ELAN1200: MmMapIoSpace(0x%I64x, %lu) failed\n",
                     Device->Bar0Physical.QuadPart, Device->Bar0Length);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Device->ControllerMapped = TRUE;
        DbgPrint("ELAN1200: BAR0 0x%I64x (%lu bytes) mapped at %p [from PnP]\n",
                 Device->Bar0Physical.QuadPart, Device->Bar0Length, Device->Bar0);
        return STATUS_SUCCESS;
    }

    {
        ULONG id;
        ULONG command;
        ULONG bar0;

        Device->Bar0Length = 0x1000;

        id = ElanPciCfgReadDword(Device->PciDevFn, 0x00);
        if (id == 0 || id == 0xFFFFFFFFUL)
        {
            DbgPrint("ELAN1200: nothing at 00:%02x.%x (config read 0x%08lx)\n",
                     (Device->PciDevFn >> 3) & 0x1F, Device->PciDevFn & 0x7, id);
            return STATUS_DEVICE_NOT_CONNECTED;
        }

        DbgPrint("ELAN1200: PCI %04lx:%04lx at 00:%02x.%x\n",
                 id & 0xFFFF, id >> 16,
                 (Device->PciDevFn >> 3) & 0x1F, Device->PciDevFn & 0x7);

        if ((id & 0xFFFF) != ELAN_PCI_VENDOR)
        {
            DbgPrint("ELAN1200: unexpected PCI vendor %04lx at 00:%02x.%x\n",
                     id & 0xFFFF,
                     (Device->PciDevFn >> 3) & 0x1F, Device->PciDevFn & 0x7);
            return STATUS_DEVICE_NOT_CONNECTED;
        }

        if ((id >> 16) != Device->PciDeviceId)
        {
            DbgPrint("ELAN1200: device %04lx where %04lx was expected, carrying on\n",
                     id >> 16, Device->PciDeviceId);
        }

        /* Without memory decode set, every read of BAR0 returns all ones. */
        command = ElanPciCfgReadDword(Device->PciDevFn, 0x04);
        DbgPrint("ELAN1200: PCI command 0x%04lx, BAR0 0x%08lx\n",
                 command & 0xFFFF,
                 ElanPciCfgReadDword(Device->PciDevFn, 0x10));
        if ((command & 0x0006) != 0x0006)
        {
            ElanPciCfgWriteDword(Device->PciDevFn, 0x04, command | 0x0006);
            DbgPrint("ELAN1200: memory decode / bus master 0x%04lx -> 0x%04lx\n",
                     command & 0xFFFF,
                     ElanPciCfgReadDword(Device->PciDevFn, 0x04) & 0xFFFF);
        }

        (VOID)ElanPciPowerOn(Device->PciDevFn);

        bar0 = ElanPciCfgReadDword(Device->PciDevFn, 0x10) & ~0xFUL;
        if (bar0 == 0 || bar0 == 0xFFFFFFF0UL)
        {
            DbgPrint("ELAN1200: BAR0 not assigned (0x%08lx)\n", bar0);
            return STATUS_DEVICE_NOT_CONNECTED;
        }

        phys.QuadPart = (LONGLONG)bar0;

        Device->Bar0 = MmMapIoSpace(phys, Device->Bar0Length, MmNonCached);
        if (Device->Bar0 == NULL)
        {
            DbgPrint("ELAN1200: MmMapIoSpace(0x%08lx) failed\n", bar0);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Device->ControllerMapped = TRUE;
        DbgPrint("ELAN1200: BAR0 0x%08lx (%lu bytes) mapped at %p [from config space]\n",
                 bar0, Device->Bar0Length, Device->Bar0);

        (VOID)ElanLpssWake(Device);
    }

    status = STATUS_SUCCESS;
    return status;
}

VOID
ElanUnmapController(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    if (Device->ControllerMapped && Device->Bar0 != NULL)
    {
        DwWrite(Device, DW_IC_ENABLE, 0);
        MmUnmapIoSpace(Device->Bar0, Device->Bar0Length);
        Device->Bar0 = NULL;
        Device->ControllerMapped = FALSE;
    }
}

/* Program the controller for 400 kHz with a 120 MHz input clock.
 * Values are computed, not observed: verify by reading IC_COMP_TYPE back.
 */
NTSTATUS
ElanControllerInit(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    ULONG compType;
    ULONG compVersion;
    ULONG compParam;

    compType = DwRead(Device, DW_IC_COMP_TYPE);
    if (compType != DW_IC_COMP_TYPE_VALUE)
    {
        DbgPrint("ELAN1200: IC_COMP_TYPE = 0x%08lx, expected 0x%08lx\n",
                 compType, (ULONG)DW_IC_COMP_TYPE_VALUE);
        return STATUS_DEVICE_HARDWARE_ERROR;
    }

    compVersion = DwRead(Device, DW_IC_COMP_VERSION);
    compParam = DwRead(Device, DW_IC_COMP_PARAM_1);
    DbgPrint("ELAN1200: DesignWare type 0x%08lx version 0x%08lx param 0x%08lx"
             " (tx fifo %lu, rx fifo %lu)\n",
             compType, compVersion, compParam,
             ((compParam >> 16) & 0xFF) + 1, ((compParam >> 8) & 0xFF) + 1);

    /* Intel LPSS vendor block: on some BIOSes the controller is left with
     * clock gating or a pending reset, which makes every transfer fail with
     * TX_ABRT. Logged, not modified (yet).
     */
    if (Device->Bar0Length >= LPSS_PRIV_BASE + 8)
    {
        DbgPrint("ELAN1200: LPSS priv 0x%03x = 0x%08lx, resets 0x%03x = 0x%08lx\n",
                 LPSS_PRIV_BASE, DwRead(Device, LPSS_PRIV_BASE),
                 LPSS_PRIV_RESETS, DwRead(Device, LPSS_PRIV_RESETS));
        if (Device->Bar0Length >= 0x808)
        {
            DbgPrint("ELAN1200: LPSS also at 0x800 = 0x%08lx, 0x804 = 0x%08lx\n",
                     DwRead(Device, 0x800), DwRead(Device, 0x804));
        }
    }

    DwWrite(Device, DW_IC_ENABLE, 0);
    (VOID)DwWaitStatus(Device, DW_IC_STATUS_MST_ACTIVITY, FALSE);
    DwRead(Device, DW_IC_CLR_INTR);

    DwWrite(Device, DW_IC_CON,
            DW_IC_CON_MASTER | DW_IC_CON_SPEED_FAST |
            DW_IC_CON_RESTART_EN | DW_IC_CON_SLAVE_DISABLE);
    DwWrite(Device, DW_IC_TAR, ELAN_I2C_ADDR);
    DwWrite(Device, DW_IC_FS_SCL_HCNT, 0x48);
    DwWrite(Device, DW_IC_FS_SCL_LCNT, 0x9C);
    DwWrite(Device, DW_IC_SDA_HOLD, 0x1C);
    DwWrite(Device, DW_IC_RX_TL, 0);
    DwWrite(Device, DW_IC_TX_TL, 0);
    DwWrite(Device, DW_IC_INTR_MASK, 0);

    DwWrite(Device, DW_IC_ENABLE, 1);
    KeStallExecutionProcessor(10);

    if ((DwRead(Device, DW_IC_ENABLE_STATUS) & 1) == 0)
    {
        DbgPrint("ELAN1200: controller did not enable\n");
        return STATUS_DEVICE_HARDWARE_ERROR;
    }

    return STATUS_SUCCESS;
}

/* One combined transfer: transmit TxBuffer, then (optionally) receive RxLen
 * bytes. A single transaction, so the receive path uses repeated start.
 */
NTSTATUS
ElanI2cTransfer(
    _Inout_ PELAN1200_DEVICE Device,
    _In_reads_bytes_(TxLen) PUCHAR TxBuffer,
    _In_ ULONG TxLen,
    _Out_writes_bytes_opt_(RxLen) PUCHAR RxBuffer,
    _In_ ULONG RxLen
    )
{
    NTSTATUS status;
    ULONG i;
    ULONG abort;

    if (!Device->ControllerMapped)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    if (Device->SlaveAddress == 0)
    {
        Device->SlaveAddress = ELAN_I2C_ADDR;
    }

    DwWrite(Device, DW_IC_TAR, Device->SlaveAddress);

    /* --- transmit --- */
    for (i = 0; i < TxLen; i++)
    {
        ULONG command = TxBuffer[i];

        if (RxLen > 0 && (i == TxLen - 1))
        {
            command |= DW_IC_DATA_CMD_RESTART;     /* repeated start, no stop */
        }
        else if (RxLen == 0 && (i == TxLen - 1))
        {
            command |= DW_IC_DATA_CMD_STOP;
        }

        status = DwWaitStatus(Device, DW_IC_STATUS_TFNF, TRUE);
        if (!NT_SUCCESS(status))
        {
            DbgPrint("ELAN1200: TX FIFO timeout at byte %lu\n", i);
            return status;
        }

        DwWrite(Device, DW_IC_DATA_CMD, command);
    }

    /* --- receive --- */
    for (i = 0; i < RxLen; i++)
    {
        ULONG command = DW_IC_DATA_CMD_READ;

        if (i == RxLen - 1)
        {
            command |= DW_IC_DATA_CMD_STOP;
        }

        status = DwWaitStatus(Device, DW_IC_STATUS_TFNF, TRUE);
        if (!NT_SUCCESS(status))
        {
            return status;
        }

        DwWrite(Device, DW_IC_DATA_CMD, command);

        status = DwWaitStatus(Device, DW_IC_STATUS_RFNE, TRUE);
        if (!NT_SUCCESS(status))
        {
            DbgPrint("ELAN1200: RX timeout at byte %lu of %lu\n", i, RxLen);
            return status;
        }

        RxBuffer[i] = (UCHAR)DwRead(Device, DW_IC_DATA_CMD);
    }

    status = DwWaitStatus(Device, DW_IC_STATUS_MST_ACTIVITY, FALSE);
    if (!NT_SUCCESS(status))
    {
        return status;
    }

    abort = DwRead(Device, DW_IC_TX_ABRT_SOURCE);
    if (abort != 0)
    {
        /* Polling a device that has nothing to say produces NAKs; log the
         * first few and then one in a hundred so the log stays readable.
         */
        if ((InterlockedIncrement(&Device->AbortCount) % 100) == 1)
        {
            DbgPrint("ELAN1200: transfer aborted (%ld so far), TX_ABRT_SOURCE 0x%08lx\n",
                     Device->AbortCount, abort);
        }
        DwRead(Device, DW_IC_CLR_TX_ABRT);
        DwRead(Device, DW_IC_CLR_INTR);
        return STATUS_IO_DEVICE_ERROR;
    }

    return STATUS_SUCCESS;
}

/* Probe the addresses an ELAN touchpad may answer on. A read of the HID
 * descriptor register is the cheapest check that also verifies the frame
 * (0x1E 0x00 length header).
 */
NTSTATUS
ElanProbeAddresses(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    static const USHORT candidates[] = { ELAN_I2C_ADDR, ELAN_I2C_ADDR_ALT };
    UCHAR probe[4];
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(candidates); i++)
    {
        NTSTATUS status;

        Device->SlaveAddress = candidates[i];
        RtlZeroMemory(probe, sizeof(probe));

        status = ElanReadRegister(Device, ELAN_HID_DESC_REG, probe, sizeof(probe));
        if (NT_SUCCESS(status))
        {
            DbgPrint("ELAN1200: device answers at 0x%02x (%02x %02x %02x %02x)\n",
                     candidates[i], probe[0], probe[1], probe[2], probe[3]);

            if (probe[0] == 0x1E && probe[1] == 0x00)
            {
                return STATUS_SUCCESS;
            }
        }
        else
        {
            DbgPrint("ELAN1200: no answer at 0x%02x (0x%08lx)\n",
                     candidates[i], status);
        }
    }

    Device->SlaveAddress = ELAN_I2C_ADDR;
    return STATUS_DEVICE_NOT_CONNECTED;
}

NTSTATUS
ElanReadRegister(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ USHORT Register,
    _Out_writes_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length
    )
{
    UCHAR reg[2];

    reg[0] = (UCHAR)(Register & 0xFF);
    reg[1] = (UCHAR)(Register >> 8);

    return ElanI2cTransfer(Device, reg, sizeof(reg), Buffer, Length);
}

NTSTATUS
ElanWriteRegister(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ USHORT Register,
    _In_reads_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length
    )
{
    UCHAR frame[2 + 8];
    ULONG i;

    if (Length > sizeof(frame) - 2)
    {
        return STATUS_INVALID_PARAMETER;
    }

    frame[0] = (UCHAR)(Register & 0xFF);
    frame[1] = (UCHAR)(Register >> 8);
    for (i = 0; i < Length; i++)
    {
        frame[2 + i] = Buffer[i];
    }

    return ElanI2cTransfer(Device, frame, 2 + Length, NULL, 0);
}

/* HID-over-I2C command: the 2-byte opcode is written to the command register,
 * the 2-byte parameter (if any) to the data register (docs/04).
 */
NTSTATUS
ElanSendCommand(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ USHORT Opcode,
    _In_ BOOLEAN HasParameter,
    _In_ USHORT Parameter
    )
{
    UCHAR value[2];
    NTSTATUS status;

    value[0] = (UCHAR)(Opcode & 0xFF);
    value[1] = (UCHAR)(Opcode >> 8);

    status = ElanWriteRegister(Device, ELAN_COMMAND_REG, value, sizeof(value));
    if (!NT_SUCCESS(status) || !HasParameter)
    {
        return status;
    }

    value[0] = (UCHAR)(Parameter & 0xFF);
    value[1] = (UCHAR)(Parameter >> 8);

    return ElanWriteRegister(Device, ELAN_DATA_REG, value, sizeof(value));
}
