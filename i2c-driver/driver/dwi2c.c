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

/* v58: take the controller out of whatever it is in.
 *
 * The log 38 has the shape of this bug: reads work, then the very next write
 * times out at byte zero because the transmit FIFO never drains, and from
 * there the whole block answers with zeros. The DesignWare controller cannot
 * be disabled while it thinks a transfer is going on - IC_ENABLE 0 is simply
 * ignored - so the only thing that ends it is the abort bit, which flushes
 * both FIFOs and sends the STOP that frees the bus. This part is version
 * 1.21, well above the 1.11 that introduced it.
 */
static VOID
DwAbortTransfer(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    ULONG guard;

    DwWrite(Device, DW_IC_ENABLE, DW_IC_ENABLE_ABORT);

    for (guard = 0; guard < 200; guard++)       /* up to 10 ms */
    {
        if ((DwRead(Device, DW_IC_STATUS) & DW_IC_STATUS_MST_ACTIVITY) == 0)
        {
            break;
        }
        KeStallExecutionProcessor(50);
    }

    DwRead(Device, DW_IC_CLR_TX_ABRT);
    DwRead(Device, DW_IC_CLR_INTR);
    DwWrite(Device, DW_IC_ENABLE, 0);
    DwRead(Device, DW_IC_CLR_INTR);
    DwWrite(Device, DW_IC_ENABLE, 1);
}

/* v59: waiting a second and a bit for the platform to really switch the block
 * off is a sleep, not a spin: the caller is the settings thread at passive
 * level and there is no reason for the machine to feel it. Everything that
 * calls ElanPciKick runs from that thread, never from a DPC.
 */
static VOID
DwSleepMs(
    _In_ ULONG Milliseconds
    )
{
    LARGE_INTEGER interval;

    interval.QuadPart = -((LONGLONG)Milliseconds * 10000);
    KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

/* v62: does the block answer right now? One read of IC_COMP_TYPE, nothing
 * printed, nothing written - meant to be called in a tight loop after a
 * device restart, when the answer may only be there for a moment.
 */
BOOLEAN
ElanControllerAnswers(
    PELAN1200_DEVICE Device
    )
{
    if (!Device->ControllerMapped || Device->Bar0 == NULL)
    {
        return FALSE;
    }

    return (BOOLEAN)(DwRead(Device, DW_IC_COMP_TYPE) == DW_IC_COMP_TYPE_VALUE);
}

/* Nine clocks with nobody at the other end, which is what frees a slave that
 * was left holding SDA low in the middle of a byte. Done with the controller
 * itself: a write to an address that nobody claims still clocks out every bit
 * of the byte and the acknowledge, and it ends with a STOP.
 */
VOID
ElanBusRecovery(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    USHORT saved = Device->SlaveAddress;
    UCHAR byte = 0;
    ULONG round;

    if (!Device->ControllerMapped)
    {
        return;
    }

    DwAbortTransfer(Device);

    Device->SlaveAddress = 0x7F;        /* reserved: nothing answers there */

    for (round = 0; round < 3; round++)
    {
        (VOID)ElanI2cTransfer(Device, &byte, 1, NULL, 0);
        DwAbortTransfer(Device);
    }

    Device->SlaveAddress = saved;
    DwRead(Device, DW_IC_CLR_TX_ABRT);
    DwRead(Device, DW_IC_CLR_INTR);

    DbgPrint("ELAN1200: bus recovery done\n");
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

/* v53: after a resume from sleep the block can come back with its decode off
 * and its power state anywhere, and nothing in this driver is part of the
 * power path to be told about it. This puts the function through a full
 * D3hot -> D0 cycle, turns decode and bus master back on, and asks the BAR how
 * big it says it is now: if the number that comes back is nonsense, the block
 * is not answering and there is nothing more to do from here.
 *
 * Everything is written back exactly as it was found, so running it on a
 * healthy machine is a no-op apart from a power cycle of the function.
 */
NTSTATUS
ElanPciKick(
    _In_ ULONG DevFn
    )
{
    ULONG status;
    ULONG cmd;
    ULONG cap;
    ULONG guard;
    ULONG pmcsr_off = 0;
    ULONG pmcsr;
    ULONG bar0;
    ULONG bar1;
    ULONG probe;
    ULONG size0;
    ULONG size1;
    ULONG started;         /* wraps every 429 s; the subtraction below is
                            * unsigned 32-bit on purpose, so it wraps with it */

    started = KeQueryInterruptTime();

    cmd  = ElanPciCfgReadDword(DevFn, 0x04);
    bar0 = ElanPciCfgReadDword(DevFn, 0x10);
    bar1 = ElanPciCfgReadDword(DevFn, 0x14);
    DbgPrint("ELAN1200: recovery: command 0x%04lx, BAR0 0x%08lx 0x%08lx,"
             " id %08lx\n", cmd & 0xFFFF, bar0, bar1,
             ElanPciCfgReadDword(DevFn, 0x00));

    status = ElanPciCfgReadDword(DevFn, 0x04) >> 16;
    if ((status & ELAN_PCI_STATUS_CAPLIST) == 0)
    {
        DbgPrint("ELAN1200: recovery: no capability list\n");
        return STATUS_NOT_SUPPORTED;
    }

    cap = ElanPciCfgReadDword(DevFn, 0x34) & 0xFC;
    guard = 0;
    while (cap != 0 && guard++ < 32)
    {
        ULONG header = ElanPciCfgReadDword(DevFn, cap);

        if ((header & 0xFF) == 0x01)
        {
            pmcsr_off = cap + 4;
            break;
        }
        cap = (header >> 8) & 0xFC;
    }

    if (pmcsr_off == 0)
    {
        DbgPrint("ELAN1200: recovery: no power management capability\n");
        return STATUS_NOT_SUPPORTED;
    }

    /* --- mem decode off, then D3hot and back to D0 ----------------------- */
    ElanPciCfgWriteDword(DevFn, 0x04, cmd & ~0x0006UL);
    KeStallExecutionProcessor(1000);

    pmcsr = ElanPciCfgReadDword(DevFn, pmcsr_off);
    ElanPciCfgWriteDword(DevFn, pmcsr_off, (pmcsr & ~0x3UL) | 0x3);

    /* v59: the only time the block came back (log 39, 39.51) the device had
     * been sitting in D3hot for minutes, not for the hundred milliseconds
     * used here before. The platform has to really switch the block off for
     * the write that brings it back to D0 to run the power-on sequence, so
     * give it a second and a bit - asleep, not spinning.
     */
    DwSleepMs(1200);

    pmcsr = ElanPciCfgReadDword(DevFn, pmcsr_off);

    /* memory decode first, then D0: that is the order in which it worked */
    ElanPciCfgWriteDword(DevFn, 0x04, cmd | 0x0006UL);
    KeStallExecutionProcessor(1000);
    ElanPciCfgWriteDword(DevFn, pmcsr_off, pmcsr & ~0x3UL);
    DwSleepMs(100);
    pmcsr = ElanPciCfgReadDword(DevFn, pmcsr_off);

    /* --- what does the BAR say its size is now? -------------------------- */
    ElanPciCfgWriteDword(DevFn, 0x10, 0xFFFFFFFFUL);
    if (bar0 & 0x4)
    {
        ElanPciCfgWriteDword(DevFn, 0x14, 0xFFFFFFFFUL);
    }
    size0 = ElanPciCfgReadDword(DevFn, 0x10);
    size1 = ElanPciCfgReadDword(DevFn, 0x14);
    ElanPciCfgWriteDword(DevFn, 0x10, bar0);
    if (bar0 & 0x4)
    {
        ElanPciCfgWriteDword(DevFn, 0x14, bar1);
    }
    probe = ElanPciCfgReadDword(DevFn, 0x10);

    DbgPrint("ELAN1200: recovery: PMCSR 0x%04lx, BAR0 asks for %08lx"
             " (%lu bytes), BAR1 %08lx, restored 0x%08lx\n",
             pmcsr & 0xFFFF, size0, (~(size0 & ~0xFUL) + 1) & 0xFFFFFFF0UL,
             size1, probe);

    /* --- decode and bus master back on ----------------------------------- */
    cmd = ElanPciCfgReadDword(DevFn, 0x04);
    ElanPciCfgWriteDword(DevFn, 0x04, cmd | 0x0006UL);
    KeStallExecutionProcessor(1000);

    DbgPrint("ELAN1200: recovery: command 0x%04lx -> 0x%04lx\n",
             cmd & 0xFFFF, ElanPciCfgReadDword(DevFn, 0x04) & 0xFFFF);

    /* v58: config space of a device the platform has switched off can take
     * hundreds of milliseconds a go, and that is where the five second freeze
     * in the log 38 came from. It is timed and printed so it can be seen.
     */
    {
        ULONG took = (KeQueryInterruptTime() - started) / 10000;

        if (took > 100)
        {
            DbgPrint("ELAN1200: recovery: the PCI cycle took %lu ms\n", took);
        }
    }

    return ((size0 & 0xFFFFFFF0UL) == 0xFFFFFFF0UL) ?
           STATUS_DEVICE_HARDWARE_ERROR : STATUS_SUCCESS;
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

    /* v58: after a sleep the block can take SECONDS to come back.
     *
     * The log 38 has the proof: at 55.94 the PCI cycle went in and the next
     * line did not come out until 61.64, and by then the block answered -
     * resets 0x00000007, type 0x44570140, descriptor read fine. It had just
     * been switched on very slowly. Waiting twenty milliseconds and calling
     * that dead is what kept this driver from recovering on its own.
     */
    if (compType != DW_IC_COMP_TYPE_VALUE && compType != 0xFFFFFFFFUL)
    {
        ULONG waited = 0;
        ULONG limit = Device->WakeWaitMs;

        if (limit == 0)
        {
            limit = 3000;
        }

        while (waited < limit)
        {
            KeStallExecutionProcessor(20000);       /* 20 ms */
            waited += 20;
            compType = DwRead(Device, DW_IC_COMP_TYPE);

            if (compType == DW_IC_COMP_TYPE_VALUE)
            {
                DbgPrint("ELAN1200: the controller came back after %lu ms\n",
                         waited);
                break;
            }
        }
    }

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

    DwAbortTransfer(Device);    /* v58: whatever the block was in, out of it */
    DwWrite(Device, DW_IC_ENABLE, 0);
    DwRead(Device, DW_IC_CLR_INTR);

    /* Standard mode, about 107 kHz on a 120 MHz LPSS clock.
     *
     * The fast-mode dividers used before (0x48/0x9c -> about 526 kHz on the
     * same clock) are above the 400 kHz limit of the pad and produced a
     * deterministic four-byte answer that was not the descriptor. Slow down
     * first, then speed up once the protocol is known to work.
     */
    DwWrite(Device, DW_IC_CON,
            DW_IC_CON_MASTER | DW_IC_CON_SPEED_STANDARD |
            DW_IC_CON_RESTART_EN | DW_IC_CON_SLAVE_DISABLE);
    DwWrite(Device, DW_IC_TAR, ELAN_I2C_ADDR);
    DwWrite(Device, DW_IC_FS_SCL_HCNT, ELAN_SCL_HCNT);
    DwWrite(Device, DW_IC_FS_SCL_LCNT, ELAN_SCL_LCNT);
    DwWrite(Device, DW_IC_SDA_HOLD, ELAN_SDA_HOLD);
    DwWrite(Device, DW_IC_RX_TL, 0);
    DwWrite(Device, DW_IC_TX_TL, 0);
    DwWrite(Device, DW_IC_INTR_MASK, 0);

    DwWrite(Device, DW_IC_ENABLE, 1);
    KeStallExecutionProcessor(10);

    DbgPrint("ELAN1200: IC_CON 0x%08lx, SCL HCNT 0x%lx LCNT 0x%lx, SDA hold 0x%lx\n",
             DwRead(Device, DW_IC_CON),
             DwRead(Device, DW_IC_FS_SCL_HCNT),
             DwRead(Device, DW_IC_FS_SCL_LCNT),
             DwRead(Device, DW_IC_SDA_HOLD));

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
            if (!Device->Quiet)
            {
                DbgPrint("ELAN1200: TX FIFO timeout at byte %lu of %lu,"
                         " TXFLR %lu RXFLR %lu, the controller is stuck\n",
                         i, TxLen, DwRead(Device, DW_IC_TXFLR),
                         DwRead(Device, DW_IC_RXFLR));
            }
            DwAbortTransfer(Device);        /* v58: or it stays stuck */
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
            DwAbortTransfer(Device);
            return status;
        }

        DwWrite(Device, DW_IC_DATA_CMD, command);

        status = DwWaitStatus(Device, DW_IC_STATUS_RFNE, TRUE);
        if (!NT_SUCCESS(status))
        {
            if (!Device->Quiet)
            {
                DbgPrint("ELAN1200: RX timeout at byte %lu of %lu\n", i, RxLen);
            }
            DwAbortTransfer(Device);
            return status;
        }

        RxBuffer[i] = (UCHAR)DwRead(Device, DW_IC_DATA_CMD);
    }

    status = DwWaitStatus(Device, DW_IC_STATUS_MST_ACTIVITY, FALSE);
    if (!NT_SUCCESS(status))
    {
        if (!Device->Quiet)
        {
            DbgPrint("ELAN1200: the controller never went idle, STATUS 0x%08lx\n",
                     DwRead(Device, DW_IC_STATUS));
        }
        DwAbortTransfer(Device);
        return status;
    }

    abort = DwRead(Device, DW_IC_TX_ABRT_SOURCE);
    if (abort != 0)
    {
        /* Polling a device that has nothing to say produces NAKs; log the
         * first few and then one in a hundred so the log stays readable.
         */
        if (!Device->Quiet && (InterlockedIncrement(&Device->AbortCount) % 100) == 1)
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

/* Back to a known state between probes: a slave that was left mid-transaction
 * makes every following transfer fail, and the master keeps its own state.
 */
static VOID
ElanControllerReset(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    DwAbortTransfer(Device);        /* v58: IC_ENABLE 0 is ignored when busy */
    KeStallExecutionProcessor(500);
    DwWrite(Device, DW_IC_ENABLE, 1);
    KeStallExecutionProcessor(500);
}

/* Which addresses acknowledge on this bus. One byte read, no register write:
 * the answer to "is anybody home" and the only thing needed to tell a pad that
 * answers a different question from a bus with nothing on it.
 */
VOID
ElanScanBus(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    ULONG address;
    ULONG found = 0;
    UCHAR byte;

    Device->Quiet = TRUE;

    for (address = 0x08; address <= 0x77; address++)
    {
        Device->SlaveAddress  = (USHORT)address;
        Device->RegisterFrame = ELAN_FRAME_NONE;
        byte = 0;

        if (NT_SUCCESS(ElanI2cTransfer(Device, NULL, 0, &byte, 1)))
        {
            DbgPrint("ELAN1200: i2c 0x%02lx answers (0x%02x)\n", address, byte);
            found++;
        }
    }

    Device->Quiet = FALSE;
    Device->SlaveAddress  = ELAN_I2C_ADDR;
    Device->RegisterFrame = ELAN_FRAME_LE16;

    DbgPrint("ELAN1200: bus scan finished, %lu device(s) acknowledged\n", found);
}

static const char *
ElanFrameName(
    _In_ UCHAR Frame
    )
{
    switch (Frame)
    {
    case ELAN_FRAME_LE16: return "reg16 le";
    case ELAN_FRAME_BE16: return "reg16 be";
    case ELAN_FRAME_BYTE: return "reg8";
    case ELAN_FRAME_LE16_STOP: return "reg16 le+stop";
    default:              return "bare read";
    }
}

NTSTATUS
ElanProbeAddresses(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    static const USHORT addresses[] = { ELAN_I2C_ADDR, ELAN_I2C_ADDR_ALT };
    static const UCHAR  frames[]    = { ELAN_FRAME_LE16, ELAN_FRAME_LE16_STOP,
                                        ELAN_FRAME_BE16, ELAN_FRAME_BYTE,
                                        ELAN_FRAME_NONE };
    UCHAR probe[30];
    ULONG a;
    ULONG f;

    for (a = 0; a < RTL_NUMBER_OF(addresses); a++)
    {
        for (f = 0; f < RTL_NUMBER_OF(frames); f++)
        {
            NTSTATUS status;

            ElanControllerReset(Device);

            Device->SlaveAddress  = addresses[a];
            Device->RegisterFrame = frames[f];
            RtlZeroMemory(probe, sizeof(probe));

            status = ElanReadRegister(Device, ELAN_HID_DESC_REG,
                                      probe, sizeof(probe));

            if (NT_SUCCESS(status))
            {
                DbgPrint("ELAN1200: 0x%02x %s ->\n", addresses[a], ElanFrameName(frames[f]));
                DbgPrint("ELAN1200:    %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n",
                         probe[0], probe[1], probe[2], probe[3], probe[4],
                         probe[5], probe[6], probe[7], probe[8], probe[9],
                         probe[10], probe[11], probe[12], probe[13], probe[14]);
                DbgPrint("ELAN1200:    %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n",
                         probe[15], probe[16], probe[17], probe[18], probe[19],
                         probe[20], probe[21], probe[22], probe[23], probe[24],
                         probe[25], probe[26], probe[27], probe[28], probe[29]);

                if (probe[0] == 0x1E && probe[1] == 0x00)
                {
                    DbgPrint("ELAN1200: descriptor header found with %s at 0x%02x\n",
                             ElanFrameName(frames[f]), addresses[a]);
                    return STATUS_SUCCESS;
                }
            }
            else
            {
                DbgPrint("ELAN1200: 0x%02x %s -> no answer 0x%08lx\n",
                         addresses[a], ElanFrameName(frames[f]), status);
            }

            KeStallExecutionProcessor(5000);
        }
    }

    Device->SlaveAddress  = ELAN_I2C_ADDR;
    Device->RegisterFrame = ELAN_FRAME_LE16;
    return STATUS_DEVICE_NOT_CONNECTED;
}

/* HID over I2C gives the input report on a bare read: the transaction is the
 * pad address, a read bit, and the bytes. No register address goes in front.
 * The trace of a working Linux session says exactly that - 987 reads of 16
 * bytes on address 0x15 in eight seconds, all of them flagged as reads, and
 * not one write. Every input read our driver made until now started by
 * writing a two byte register address, which is the right way to reach the
 * command and data registers and the wrong way to collect input reports: the
 * pad answers with one report and then goes quiet, which is what we have been
 * seeing since v17.
 */
NTSTATUS
ElanReadInput(
    _Inout_ PELAN1200_DEVICE Device,
    _Out_writes_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length
    )
{
    return ElanI2cTransfer(Device, NULL, 0, Buffer, Length);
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

    switch (Device->RegisterFrame)
    {
    case ELAN_FRAME_BE16:
        reg[0] = (UCHAR)(Register >> 8);
        reg[1] = (UCHAR)(Register & 0xFF);
        return ElanI2cTransfer(Device, reg, 2, Buffer, Length);

    case ELAN_FRAME_BYTE:
        reg[0] = (UCHAR)(Register & 0xFF);
        return ElanI2cTransfer(Device, reg, 1, Buffer, Length);

    case ELAN_FRAME_NONE:
        return ElanI2cTransfer(Device, NULL, 0, Buffer, Length);

    case ELAN_FRAME_LE16_STOP:
    {
        NTSTATUS status;

        reg[0] = (UCHAR)(Register & 0xFF);
        reg[1] = (UCHAR)(Register >> 8);
        status = ElanI2cTransfer(Device, reg, 2, NULL, 0);
        if (!NT_SUCCESS(status))
        {
            return status;
        }
        KeStallExecutionProcessor(500);
        return ElanI2cTransfer(Device, NULL, 0, Buffer, Length);
    }

    default:
        reg[0] = (UCHAR)(Register & 0xFF);
        reg[1] = (UCHAR)(Register >> 8);
        return ElanI2cTransfer(Device, reg, sizeof(reg), Buffer, Length);
    }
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
    _In_ UCHAR Opcode,
    _In_ UCHAR ReportType,
    _In_ UCHAR ReportId
    )
{
    /* One write transaction: command register address, then the command.
     * The command itself is (report type << 4) | report id, then the opcode,
     * and a trailing report id byte when it does not fit in four bits.
     * Sending the opcode as a little-endian 16-bit value, as this driver used
     * to, makes the pad read report id 8 and opcode 0: nothing it knows.
     */
    UCHAR frame[2 + 3];
    ULONG length;

    frame[0] = (UCHAR)(ELAN_COMMAND_REG & 0xFF);
    frame[1] = (UCHAR)(ELAN_COMMAND_REG >> 8);

    if (ReportId < 0x0F)
    {
        frame[2] = (UCHAR)((ReportType << 4) | (ReportId & 0x0F));
        frame[3] = Opcode;
        length = 4;
    }
    else
    {
        frame[2] = (UCHAR)((ReportType << 4) | 0x0F);
        frame[3] = Opcode;
        frame[4] = ReportId;
        length = 5;
    }

    return ElanI2cTransfer(Device, frame, length, NULL, 0);
}

/* SET_REPORT is one write transaction: command register address, the command,
 * then the data register address and the report body. The body carries its own
 * overall length in the first two bytes, and that length counts those two
 * bytes as well, the way the HID over I2C stacks frame it.
 */
NTSTATUS
ElanSetReport(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ UCHAR ReportType,
    _In_ UCHAR ReportId,
    PUCHAR Data,
    _In_ ULONG DataLength,
    _In_ ULONG Style
    )
{
    /* The body of a SET_REPORT goes to the data register behind a two byte
     * length. Three layouts are in circulation for that body, and the pad only
     * accepts one of them:
     *   style 0: length counts itself, report id included   (what the Linux
     *            stack writes)
     *   style 1: length counts only the body and the id
     *   style 2: no report id in the body, length counts itself
     */
    UCHAR frame[2 + 2 + 2 + 2 + 1 + 8];
    USHORT stored;
    ULONG i;
    ULONG length;

    if (ReportId >= 0x0F || DataLength > 8 || Style > 2)
    {
        return STATUS_INVALID_PARAMETER;
    }

    frame[0] = (UCHAR)(ELAN_COMMAND_REG & 0xFF);
    frame[1] = (UCHAR)(ELAN_COMMAND_REG >> 8);
    frame[2] = (UCHAR)((ReportType << 4) | ReportId);
    frame[3] = HIDI2C_CMD_SET_REPORT;
    frame[4] = (UCHAR)(ELAN_DATA_REG & 0xFF);
    frame[5] = (UCHAR)(ELAN_DATA_REG >> 8);

    length = 6;

    switch (Style)
    {
    case 0:
        stored = (USHORT)(2 + 1 + DataLength);
        break;

    case 1:
        stored = (USHORT)(1 + DataLength);
        break;

    default:
        stored = (USHORT)(2 + DataLength);
        break;
    }

    frame[length++] = (UCHAR)(stored & 0xFF);
    frame[length++] = (UCHAR)(stored >> 8);

    if (Style != 2)
    {
        frame[length++] = ReportId;
    }

    for (i = 0; i < DataLength; i++)
    {
        frame[length++] = Data[i];
    }

    return ElanI2cTransfer(Device, frame, length, NULL, 0);
}

/* Whatever the pad answered to the last command lands in the data register,
 * prefixed, like input reports, with its own two-byte length.
 */
VOID
ElanReadCommandResponse(
    _Inout_ PELAN1200_DEVICE Device,
    const char *What
    )
{
    UCHAR buffer[ELAN_RESPONSE_BUF];
    USHORT length;
    NTSTATUS status;

    RtlZeroMemory(buffer, sizeof(buffer));

    status = ElanReadRegister(Device, ELAN_DATA_REG, buffer, sizeof(buffer));
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: %s -> no response (0x%08lx)\n", What, status);
        return;
    }

    length = (USHORT)(buffer[0] | (buffer[1] << 8));

    DbgPrint("ELAN1200: %s -> len %u: %02x %02x %02x %02x %02x %02x %02x %02x"
             " %02x %02x %02x %02x %02x %02x\n",
             What, length,
             buffer[0], buffer[1], buffer[2], buffer[3],
             buffer[4], buffer[5], buffer[6], buffer[7],
             buffer[8], buffer[9], buffer[10], buffer[11],
             buffer[12], buffer[13]);
}
