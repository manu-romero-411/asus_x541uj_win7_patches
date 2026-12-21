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

/* Locate the controller through PCI config space and map BAR0.
 *
 * Reading config space directly keeps the M0 skeleton small. Once the driver
 * needs proper power management the BAR should come from the translated
 * resources of the PCI function instead.
 */
NTSTATUS
ElanMapController(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    PCI_COMMON_CONFIG config;
    ULONG bytesRead;
    ULONG bar0;
    PHYSICAL_ADDRESS phys;

    Device->ControllerMapped = FALSE;

    RtlZeroMemory(&config, sizeof(config));
    bytesRead = HalGetBusDataByOffset(
                    PCIConfiguration,
                    ELAN_PCI_BUS,
                    ELAN_PCI_DEVFN,
                    &config,
                    0,
                    sizeof(config));

    if (bytesRead < FIELD_OFFSET(PCI_COMMON_CONFIG, u.type0.BaseAddresses[0]) + sizeof(ULONG))
    {
        DbgPrint("ELAN1200: PCI config read failed (%lu bytes)\n", bytesRead);
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    if (config.VendorID != ELAN_PCI_VENDOR || config.DeviceID != ELAN_PCI_DEVICE)
    {
        DbgPrint("ELAN1200: unexpected PCI device %04x:%04x, wanted 8086:9d61\n",
                 config.VendorID, config.DeviceID);
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    bar0 = config.u.type0.BaseAddresses[0] & ~0xFUL;
    if (bar0 == 0 || bar0 == 0xFFFFFFFF)
    {
        DbgPrint("ELAN1200: BAR0 not assigned (0x%08lx)\n", bar0);
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    Device->Bar0Length = 0x1000;
    phys.QuadPart = (LONGLONG)bar0;

    Device->Bar0 = MmMapIoSpace(phys, Device->Bar0Length, MmNonCached);
    if (Device->Bar0 == NULL)
    {
        DbgPrint("ELAN1200: MmMapIoSpace(0x%08lx) failed\n", bar0);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Device->ControllerMapped = TRUE;
    DbgPrint("ELAN1200: BAR0 0x%08lx mapped at %p\n", bar0, Device->Bar0);
    return STATUS_SUCCESS;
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
        DbgPrint("ELAN1200: transfer aborted, TX_ABRT_SOURCE 0x%08lx\n", abort);
        DwRead(Device, DW_IC_CLR_TX_ABRT);
        return STATUS_IO_DEVICE_ERROR;
    }

    return STATUS_SUCCESS;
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
