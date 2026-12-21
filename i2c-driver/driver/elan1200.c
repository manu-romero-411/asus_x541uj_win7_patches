/* elan1200.c -- ELAN1200 I2C-HID touchpad driver for Windows 7
 *
 * M0/M1/M3 skeleton:
 *   - binds ACPI\ELAN1200 (the node already exists on this machine)
 *   - maps the DesignWare I2C controller and initialises it for 400 kHz
 *   - hooks the touchpad interrupt (ACPI Interrupt() resource, level, low)
 *   - reads the HID descriptor and the report descriptor, logs them
 *   - reads input reports in the DPC and logs report IDs
 *
 * Not implemented yet: HID minidriver registration (M4), power management (M6).
 * See ../docs/06-windows7-driver-design.md for the plan.
 */

#include "elan1200.h"

static NTSTATUS
ElanAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject
    );

static NTSTATUS
ElanPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    );

static NTSTATUS
ElanPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    );

static NTSTATUS
ElanCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    );

static VOID
ElanUnload(
    _In_ PDRIVER_OBJECT DriverObject
    );

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
{
    UNREFERENCED_PARAMETER(RegistryPath);

    DbgPrint("ELAN1200: DriverEntry\n");

    DriverObject->MajorFunction[IRP_MJ_CREATE]         = ElanCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = ElanCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP]        = ElanCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = ElanCreateClose;
    DriverObject->MajorFunction[IRP_MJ_PNP]            = ElanPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]          = ElanPower;
    DriverObject->DriverExtension->AddDevice           = ElanAddDevice;
    DriverObject->DriverUnload                         = ElanUnload;

    return STATUS_SUCCESS;
}

static NTSTATUS
ElanAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject
    )
{
    NTSTATUS status;
    PDEVICE_OBJECT deviceObject = NULL;
    PELAN1200_DEVICE device;

    status = IoCreateDevice(DriverObject,
                            sizeof(ELAN1200_DEVICE),
                            NULL,
                            FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &deviceObject);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: IoCreateDevice failed 0x%08lx\n", status);
        return status;
    }

    deviceObject->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;

    device = (PELAN1200_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(ELAN1200_DEVICE));
    device->Self = deviceObject;
    device->PhysicalDeviceObject = PhysicalDeviceObject;

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, PhysicalDeviceObject);
    if (device->LowerDevice == NULL)
    {
        IoDeleteDevice(deviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    DbgPrint("ELAN1200: AddDevice, PDO %p lower %p\n",
             PhysicalDeviceObject, device->LowerDevice);
    return STATUS_SUCCESS;
}

/* StartDevice runs at PASSIVE_LEVEL, so sleeps are allowed; KeStallExecutionProcessor
 * above ~50 microseconds is not.
 */
static VOID
ElanDelayMs(
    _In_ ULONG Milliseconds
    )
{
    LARGE_INTEGER interval;

    interval.QuadPart = -((LONGLONG)Milliseconds * 10000);
    KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

/* --- interrupt --- */

static BOOLEAN
ElanIsr(
    _In_ PKINTERRUPT Interrupt,
    _In_ PVOID Context
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)Context;

    UNREFERENCED_PARAMETER(Interrupt);

    InterlockedIncrement(&device->IrqCount);
    KeInsertQueueDpc(&device->ReportDpc, NULL, NULL);
    return TRUE;
}

static VOID
ElanReportDpc(
    _In_ PKDPC Dpc,
    _In_ PVOID Context,
    _In_opt_ PVOID Arg1,
    _In_opt_ PVOID Arg2
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)Context;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    ElanReadInputReport(device);
}

/* Read one input report. This is also what deasserts the level-triggered
 * interrupt: the pad holds the line until the report has been read.
 */
VOID
ElanReadInputReport(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    UCHAR buffer[ELAN_MAX_INPUT_LEN];
    NTSTATUS status;
    USHORT length;

    RtlZeroMemory(buffer, sizeof(buffer));

    status = ElanReadRegister(Device, ELAN_INPUT_REG, buffer, sizeof(buffer));
    if (!NT_SUCCESS(status))
    {
        return;
    }

    length = (USHORT)(buffer[0] | (buffer[1] << 8));
    if (length < 3 || length > sizeof(buffer))
    {
        return;     /* padding frame or transient */
    }

    Device->LastReportId = buffer[2];
    RtlCopyMemory(Device->LastReport, buffer, sizeof(buffer));

    if ((InterlockedIncrement(&Device->ReportCount) % 50) == 1)
    {
        DbgPrint("ELAN1200: irq=%ld reports=%ld id=0x%02x len=%u"
                 " data=%02x %02x %02x %02x %02x %02x %02x %02x\n",
                 Device->IrqCount, Device->ReportCount, buffer[2], length,
                 buffer[2], buffer[3], buffer[4], buffer[5],
                 buffer[6], buffer[7], buffer[8], buffer[9]);
    }
}

static VOID
ElanPollDpc(
    _In_ PKDPC Dpc,
    _In_ PVOID Context,
    _In_opt_ PVOID Arg1,
    _In_opt_ PVOID Arg2
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)Context;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (device->Started)
    {
        ElanReadInputReport(device);
        KeSetTimer(&device->PollTimer,
                   RtlConvertLongToLargeInteger(-10 * 1000 * 10),   /* 10 ms */
                   &device->PollDpc);
    }
}

static NTSTATUS
ElanConnectInterrupt(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ PCM_RESOURCE_LIST ResourcesTranslated
    )
{
    NTSTATUS status = STATUS_DEVICE_HARDWARE_ERROR;
    ULONG i;
    ULONG j;

    if (ResourcesTranslated == NULL)
    {
        return status;
    }

    for (i = 0; i < ResourcesTranslated->Count; i++)
    {
        PCM_FULL_RESOURCE_DESCRIPTOR full = &ResourcesTranslated->List[i];

        for (j = 0; j < full->PartialResourceList.Count; j++)
        {
            PCM_PARTIAL_RESOURCE_DESCRIPTOR part =
                &full->PartialResourceList.PartialDescriptors[j];

            if (part->Type != CmResourceTypeInterrupt)
            {
                continue;
            }

            Device->IrqLevel    = (KIRQL)part->u.Interrupt.Level;
            Device->IrqAffinity = part->u.Interrupt.Affinity;
            Device->IrqMode     = (part->Flags & CM_RESOURCE_INTERRUPT_LATCHED)
                                      ? Latched : LevelSensitive;
            Device->IrqPolarity = (part->Flags & CM_RESOURCE_INTERRUPT_LATCHED)
                                      ? InterruptPolarityUnknown
                                      : InterruptActiveLow;

            DbgPrint("ELAN1200: interrupt vector %lu level %lu mode %s polarity %s\n",
                     part->u.Interrupt.Vector, part->u.Interrupt.Level,
                     Device->IrqMode == Latched ? "latched" : "level",
                     Device->IrqPolarity == InterruptActiveLow ? "active-low" : "other");

            KeInitializeDpc(&Device->ReportDpc, ElanReportDpc, Device);

            status = IoConnectInterrupt(&Device->Interrupt,
                                        ElanIsr,
                                        Device,
                                        NULL,
                                        part->u.Interrupt.Vector,
                                        Device->IrqLevel,
                                        Device->IrqLevel,
                                        Device->IrqMode,
                                        Device->IrqPolarity,
                                        Device->IrqAffinity,
                                        FALSE);
            if (!NT_SUCCESS(status))
            {
                DbgPrint("ELAN1200: IoConnectInterrupt failed 0x%08lx\n", status);
                return status;
            }

            Device->IrqConnected = TRUE;
            return STATUS_SUCCESS;
        }
    }

    DbgPrint("ELAN1200: no interrupt resource in the translated list\n");
    return status;
}

/* --- start / stop --- */

static NTSTATUS
ElanStartDevice(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ PCM_RESOURCE_LIST ResourcesTranslated
    )
{
    NTSTATUS status;
    UCHAR hidDescriptor[ELAN_HID_DESC_LEN];
    UCHAR reportDescriptor[8];
    USHORT reportDescLength;
    USHORT reportDescRegister;

    status = ElanMapController(Device);
    if (!NT_SUCCESS(status))
    {
        return status;
    }

    status = ElanControllerInit(Device);
    if (!NT_SUCCESS(status))
    {
        return status;
    }

    /* --- M1: HID descriptor --- */
    status = ElanReadRegister(Device, ELAN_HID_DESC_REG,
                              hidDescriptor, sizeof(hidDescriptor));
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: HID descriptor read failed 0x%08lx\n", status);
        return status;
    }

    if (hidDescriptor[0] != 0x1E || hidDescriptor[1] != 0x00)
    {
        DbgPrint("ELAN1200: HID descriptor invalid (%02x %02x %02x %02x)\n",
                 hidDescriptor[0], hidDescriptor[1],
                 hidDescriptor[2], hidDescriptor[3]);
        return STATUS_DEVICE_DATA_ERROR;
    }

    reportDescLength   = (USHORT)(hidDescriptor[4] | (hidDescriptor[5] << 8));
    reportDescRegister = (USHORT)(hidDescriptor[6] | (hidDescriptor[7] << 8));

    DbgPrint("ELAN1200: HID descriptor ok: report desc %u bytes at 0x%04x"
             ", input 0x%04x, max input %u, cmd 0x%04x, data 0x%04x"
             ", vid %04x pid %04x ver %04x\n",
             reportDescLength, reportDescRegister,
             (USHORT)(hidDescriptor[8]  | (hidDescriptor[9]  << 8)),
             (USHORT)(hidDescriptor[10] | (hidDescriptor[11] << 8)),
             (USHORT)(hidDescriptor[16] | (hidDescriptor[17] << 8)),
             (USHORT)(hidDescriptor[18] | (hidDescriptor[19] << 8)),
             (USHORT)(hidDescriptor[20] | (hidDescriptor[21] << 8)),
             (USHORT)(hidDescriptor[22] | (hidDescriptor[23] << 8)),
             (USHORT)(hidDescriptor[24] | (hidDescriptor[25] << 8)));

    /* --- M2: first bytes of the report descriptor --- */
    status = ElanReadRegister(Device, reportDescRegister,
                              reportDescriptor, sizeof(reportDescriptor));
    if (NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: report descriptor starts %02x %02x %02x %02x %02x %02x"
                 " (expect 05 01 09 02 a1 01)\n",
                 reportDescriptor[0], reportDescriptor[1], reportDescriptor[2],
                 reportDescriptor[3], reportDescriptor[4], reportDescriptor[5]);
    }

    /* --- power the pad on and reset it --- */
    ElanSendCommand(Device, HIDI2C_CMD_SET_POWER, TRUE, HIDI2C_POWER_ON);
    ElanDelayMs(100);
    ElanSendCommand(Device, HIDI2C_CMD_RESET, FALSE, 0);
    ElanDelayMs(200);

    /* --- M3: interrupt, or the polling fallback --- */
    Device->Started = TRUE;
    status = ElanConnectInterrupt(Device, ResourcesTranslated);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: falling back to polling\n");
        Device->PollingMode = TRUE;
        KeInitializeTimer(&Device->PollTimer);
        KeInitializeDpc(&Device->PollDpc, ElanPollDpc, Device);
        KeSetTimer(&Device->PollTimer,
                   RtlConvertLongToLargeInteger(-10 * 1000 * 10),
                   &Device->PollDpc);
    }

    DbgPrint("ELAN1200: started\n");
    return STATUS_SUCCESS;
}

static VOID
ElanStopDevice(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    Device->Started = FALSE;

    if (Device->PollingMode)
    {
        KeCancelTimer(&Device->PollTimer);
        Device->PollingMode = FALSE;
    }

    if (Device->IrqConnected)
    {
        IoDisconnectInterrupt(Device->Interrupt);
        Device->IrqConnected = FALSE;
    }

    ElanUnmapController(Device);

    DbgPrint("ELAN1200: stopped, irq %ld reports %ld\n",
             Device->IrqCount, Device->ReportCount);
}

/* --- dispatch --- */

static NTSTATUS
ElanCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    )
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS
ElanPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);

    switch (stack->MinorFunction)
    {
    case IRP_MN_START_DEVICE:
        ElanStartDevice(device,
                        stack->Parameters.StartDevice.AllocatedResourcesTranslated);
        break;

    case IRP_MN_STOP_DEVICE:
        ElanStopDevice(device);
        break;

    case IRP_MN_REMOVE_DEVICE:
        ElanStopDevice(device);
        IoSkipCurrentIrpStackLocation(Irp);
        IoCallDriver(device->LowerDevice, Irp);
        IoDetachDevice(device->LowerDevice);
        IoDeleteDevice(device->Self);
        return STATUS_SUCCESS;

    default:
        break;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(device->LowerDevice, Irp);
}

static NTSTATUS
ElanPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(device->LowerDevice, Irp);
}

static VOID
ElanUnload(
    _In_ PDRIVER_OBJECT DriverObject
    )
{
    UNREFERENCED_PARAMETER(DriverObject);
    DbgPrint("ELAN1200: DriverUnload\n");
}
