/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (C) 2026 Manuel Jesus Romero Mateos
 *
 * dwi2c.c -- DesignWare I2C master + HID over I2C
 *
 * Polled transfers only: no DMA, no controller interrupts, no SpbCx.
 * Reference: docs/05-designware-i2c.md and docs/04-i2c-hid-protocol.md
 */

#include "elan1200.h"

#define DW_TIMEOUT_US   10000
#define DW_POLL_STEP    1
#define DW_WAKE_MS      500     /* how long the block may take to answer */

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

/* One transaction, from START to STOP: either TxLen bytes out or RxLen bytes
 * in. There is no write-then-read with a repeated start; the one v66 had put
 * the RESTART in front of the last address byte instead of the first read, so
 * the pad never understood it, and nothing here needs it.
 */
static NTSTATUS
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

    DwWrite(Device, DW_IC_TAR, Device->SlaveAddress);

    /* --- transmit --- */
    for (i = 0; i < TxLen; i++)
    {
        ULONG command = TxBuffer[i];

        if (RxLen == 0 && i == TxLen - 1)
        {
            command |= DW_IC_DATA_CMD_STOP;
        }

        status = DwWaitStatus(Device, DW_IC_STATUS_TFNF, TRUE);
        if (!NT_SUCCESS(status))
        {
            DbgPrint("ELAN1200: TX FIFO timeout at byte %lu of %lu,"
                     " TXFLR %lu RXFLR %lu, the controller is stuck\n",
                     i, TxLen, DwRead(Device, DW_IC_TXFLR),
                     DwRead(Device, DW_IC_RXFLR));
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
            DbgPrint("ELAN1200: RX timeout at byte %lu of %lu\n", i, RxLen);
            DwAbortTransfer(Device);
            return status;
        }

        RxBuffer[i] = (UCHAR)DwRead(Device, DW_IC_DATA_CMD);
    }

    status = DwWaitStatus(Device, DW_IC_STATUS_MST_ACTIVITY, FALSE);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: the controller never went idle, STATUS 0x%08lx\n",
                 DwRead(Device, DW_IC_STATUS));
        DwAbortTransfer(Device);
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

/* From a block that has just been given power to an enabled I2C master.
 *
 * A D3 -> D0 trip leaves the LPSS wrapper holding the DesignWare core in reset,
 * and until that is lifted every register reads zero or all ones. Linux does
 * the same in drivers/mfd/intel-lpss.c before the I2C driver may touch it.
 */
NTSTATUS
ElanControllerInit(
    PELAN1200_DEVICE Device
    )
{
    ULONG type;
    ULONG waited = 0;

    DwWrite(Device, LPSS_PRIV_RESETS, 0);
    KeStallExecutionProcessor(50);
    DwWrite(Device, LPSS_PRIV_RESETS, LPSS_PRIV_RESETS_ON);
    KeStallExecutionProcessor(50);

    while ((type = DwRead(Device, DW_IC_COMP_TYPE)) != DW_IC_COMP_TYPE_VALUE)
    {
        if (waited >= DW_WAKE_MS)
        {
            DbgPrint("ELAN1200: IC_COMP_TYPE 0x%08lx, resets 0x%08lx: the"
                     " block has no power\n",
                     type, DwRead(Device, LPSS_PRIV_RESETS));
            return STATUS_IO_DEVICE_ERROR;
        }
        ElanDelayMs(10);
        waited += 10;
    }

    DwAbortTransfer(Device);        /* whatever it was in, out of it */
    DwWrite(Device, DW_IC_ENABLE, 0);
    DwRead(Device, DW_IC_CLR_INTR);

    /* Standard mode, about 107 kHz on a 120 MHz LPSS clock. The fast-mode
     * dividers tried first (0x48/0x9c, about 526 kHz) are above the 400 kHz
     * limit of the pad and garbled every answer.
     */
    DwWrite(Device, DW_IC_CON,
            DW_IC_CON_MASTER | DW_IC_CON_SPEED_STANDARD |
            DW_IC_CON_RESTART_EN | DW_IC_CON_SLAVE_DISABLE);
    DwWrite(Device, DW_IC_TAR, Device->SlaveAddress);
    DwWrite(Device, DW_IC_FS_SCL_HCNT, ELAN_SCL_HCNT);
    DwWrite(Device, DW_IC_FS_SCL_LCNT, ELAN_SCL_LCNT);
    DwWrite(Device, DW_IC_SDA_HOLD, ELAN_SDA_HOLD);
    DwWrite(Device, DW_IC_RX_TL, 0);
    DwWrite(Device, DW_IC_TX_TL, 0);
    DwWrite(Device, DW_IC_INTR_MASK, 0);

    DwWrite(Device, DW_IC_ENABLE, 1);
    KeStallExecutionProcessor(10);

    if ((DwRead(Device, DW_IC_ENABLE_STATUS) & 1) == 0)
    {
        DbgPrint("ELAN1200: controller did not enable\n");
        return STATUS_IO_DEVICE_ERROR;
    }

    DbgPrint("ELAN1200: controller up after %lu ms\n", waited);
    return STATUS_SUCCESS;
}

/* --- HID over I2C ---------------------------------------------------------- */

/* Reading a register as two transactions: write its address, stop, read. It is
 * what every answer in the logs of the real pad came from.
 */
static NTSTATUS
ElanReadRegister(
    PELAN1200_DEVICE Device,
    USHORT Register,
    PUCHAR Buffer,
    ULONG Length
    )
{
    UCHAR address[2];
    NTSTATUS status;

    address[0] = (UCHAR)(Register & 0xFF);
    address[1] = (UCHAR)(Register >> 8);

    status = ElanI2cTransfer(Device, address, sizeof(address), NULL, 0);
    if (NT_SUCCESS(status))
    {
        KeStallExecutionProcessor(500);
        status = ElanI2cTransfer(Device, NULL, 0, Buffer, Length);
    }
    return status;
}

/* The HID descriptor proves that there is a pad and that it understands us. */
NTSTATUS
ElanFindPad(
    PELAN1200_DEVICE Device
    )
{
    UCHAR descriptor[ELAN_HID_DESC_LEN];
    NTSTATUS status;

    RtlZeroMemory(descriptor, sizeof(descriptor));

    status = ElanReadRegister(Device, ELAN_HID_DESC_REG,
                              descriptor, sizeof(descriptor));
    if (NT_SUCCESS(status) &&
        (descriptor[0] != ELAN_HID_DESC_LEN || descriptor[1] != 0))
    {
        status = STATUS_DEVICE_NOT_CONNECTED;
    }

    DbgPrint("ELAN1200: pad %02x%02x:%02x%02x -> 0x%08lx\n",
             descriptor[21], descriptor[20], descriptor[23], descriptor[22],
             status);
    return status;
}

/* An input report is a bare read: address, read bit, bytes. No register in
 * front. That is what a working Linux session does, 987 reads in eight seconds
 * and not one write; asking for the input register instead gets one report and
 * then silence.
 */
NTSTATUS
ElanReadInput(
    PELAN1200_DEVICE Device,
    PUCHAR Buffer,
    ULONG Length
    )
{
    return ElanI2cTransfer(Device, NULL, 0, Buffer, Length);
}

NTSTATUS
ElanSetPower(
    PELAN1200_DEVICE Device,
    UCHAR State
    )
{
    UCHAR frame[4];
    NTSTATUS status;

    frame[0] = ELAN_COMMAND_REG & 0xFF;
    frame[1] = ELAN_COMMAND_REG >> 8;
    frame[2] = State;
    frame[3] = HIDI2C_CMD_SET_POWER;

    status = ElanI2cTransfer(Device, frame, sizeof(frame), NULL, 0);
    DbgPrint("ELAN1200: SET_POWER(%s) -> 0x%08lx\n",
             State == HIDI2C_POWER_ON ? "on" : "sleep", status);
    return status;
}

/* SET_REPORT of a two byte feature report, in one write: command register,
 * command, data register, and the report behind its own length, which counts
 * itself and the report id.
 */
NTSTATUS
ElanSetFeature(
    PELAN1200_DEVICE Device,
    UCHAR ReportId,
    UCHAR Value
    )
{
    UCHAR frame[11];
    NTSTATUS status;

    frame[0] = ELAN_COMMAND_REG & 0xFF;
    frame[1] = ELAN_COMMAND_REG >> 8;
    frame[2] = (UCHAR)((HIDI2C_TYPE_FEATURE << 4) | ReportId);
    frame[3] = HIDI2C_CMD_SET_REPORT;
    frame[4] = ELAN_DATA_REG & 0xFF;
    frame[5] = ELAN_DATA_REG >> 8;
    frame[6] = 5;
    frame[7] = 0;
    frame[8] = ReportId;
    frame[9] = Value;
    frame[10] = 0;

    status = ElanI2cTransfer(Device, frame, sizeof(frame), NULL, 0);
    DbgPrint("ELAN1200: feature 0x%02x = %02x -> 0x%08lx\n",
             ReportId, Value, status);
    return status;
}

/* GET_REPORT: the pad leaves the answer in the data register, framed the same
 * way as above.
 */
NTSTATUS
ElanGetFeature(
    PELAN1200_DEVICE Device,
    UCHAR ReportId,
    PUCHAR Value
    )
{
    UCHAR frame[4];
    UCHAR answer[5];
    NTSTATUS status;

    frame[0] = ELAN_COMMAND_REG & 0xFF;
    frame[1] = ELAN_COMMAND_REG >> 8;
    frame[2] = (UCHAR)((HIDI2C_TYPE_FEATURE << 4) | ReportId);
    frame[3] = HIDI2C_CMD_GET_REPORT;
    RtlZeroMemory(answer, sizeof(answer));

    status = ElanI2cTransfer(Device, frame, sizeof(frame), NULL, 0);
    if (NT_SUCCESS(status))
    {
        ElanDelayMs(60);
        status = ElanReadRegister(Device, ELAN_DATA_REG, answer, sizeof(answer));
    }

    *Value = answer[3];
    DbgPrint("ELAN1200: feature 0x%02x is %02x %02x %02x %02x %02x -> 0x%08lx\n",
             ReportId, answer[0], answer[1], answer[2], answer[3], answer[4],
             status);
    return status;
}
