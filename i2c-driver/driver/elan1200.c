/* elan1200.c -- ELAN1200 I2C-HID touchpad driver for Windows 7
 *
 * M0b/M1/M3 skeleton:
 *   - binds the LPSS I2C controller itself (PCI\VEN_8086&DEV_9D61), because on
 *     Windows 7 nothing enumerates the ACPI touchpad node that hangs below it;
 *     in that mode the BAR comes from the translated resources of the PCI
 *     function and the pad IRQ (a GPIO line) is not available, so the reports
 *     are read by polling;
 *   - probes the I2C bus for the pad, reads the HID descriptor and the report
 *     descriptor, powers the pad on and resets it;
 *   - reads input reports and logs report IDs.
 *
 * The older layout (bind ACPI\ELAN1200 and use its Interrupt() resource) is
 * still supported by this code, but the INF in this folder now targets the
 * controller: that is the only configuration that exists on a stock Windows 7.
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

/* Ask the PDO who we are bound to, so the log says which controller this is.
 * The hardware id looks like PCI\VEN_8086&DEV_9D61&SUBSYS_18D01043&REV_21, so
 * the four hex digits after "DEV_" identify the controller (9D61 = I2C1).
 */
static VOID
ElanQueryPciIdentity(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    WCHAR buffer[256];
    ULONG length = 0;
    ULONG i;
    ULONG end;
    NTSTATUS status;

    status = IoGetDeviceProperty(Device->PhysicalDeviceObject,
                                 DevicePropertyHardwareID,
                                 sizeof(buffer),
                                 buffer,
                                 &length);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: no hardware id on the PDO (0x%08lx)\n", status);
        return;
    }

    buffer[RTL_NUMBER_OF(buffer) - 1] = L'\0';

    for (end = 0; end < RTL_NUMBER_OF(buffer) && buffer[end] != L'\0'; end++)
    {
        /* find the end of the first id */
    }

    DbgPrint("ELAN1200: PDO hardware id %ws\n", buffer);

    for (i = 0; i + 8 <= end; i++)
    {
        if (buffer[i]     == L'D' && buffer[i + 1] == L'E' &&
            buffer[i + 2] == L'V' && buffer[i + 3] == L'_')
        {
            USHORT value = 0;
            ULONG k;

            for (k = 0; k < 4; k++)
            {
                WCHAR ch = buffer[i + 4 + k];
                USHORT digit;

                if (ch >= L'0' && ch <= L'9')       digit = (USHORT)(ch - L'0');
                else if (ch >= L'A' && ch <= L'F')  digit = (USHORT)(ch - L'A' + 10);
                else if (ch >= L'a' && ch <= L'f')  digit = (USHORT)(ch - L'a' + 10);
                else break;

                value = (USHORT)((value << 4) | digit);
            }

            if (k == 4)
            {
                Device->PciDeviceId = value;
                break;
            }
        }
    }

    Device->PciVendorId = ELAN_PCI_VENDOR;

    if (Device->PciDeviceId == ELAN_PCI_DEVICE)
    {
        DbgPrint("ELAN1200: controller %04x:%04x (I2C1, the one with the pad)\n",
                 Device->PciVendorId, Device->PciDeviceId);
    }
    else if (Device->PciDeviceId == ELAN_PCI_DEVICE_ALT)
    {
        DbgPrint("ELAN1200: controller %04x:%04x (I2C0, usually empty)\n",
                 Device->PciVendorId, Device->PciDeviceId);
    }
    else
    {
        DbgPrint("ELAN1200: controller %04x:%04x (unexpected)\n",
                 Device->PciVendorId, Device->PciDeviceId);
    }
}

/* Pull the memory window of the controller out of the translated resources. */
static VOID
ElanCollectResources(
    _Inout_ PELAN1200_DEVICE Device,
    _In_opt_ PCM_RESOURCE_LIST ResourcesTranslated
    )
{
    ULONG i;
    ULONG j;

    if (ResourcesTranslated == NULL)
    {
        DbgPrint("ELAN1200: no translated resource list\n");
        return;
    }

    for (i = 0; i < ResourcesTranslated->Count; i++)
    {
        PCM_FULL_RESOURCE_DESCRIPTOR full = &ResourcesTranslated->List[i];

        for (j = 0; j < full->PartialResourceList.Count; j++)
        {
            PCM_PARTIAL_RESOURCE_DESCRIPTOR part =
                &full->PartialResourceList.PartialDescriptors[j];

            switch (part->Type)
            {
            case CmResourceTypeMemory:
                DbgPrint("ELAN1200: resource memory 0x%I64x length 0x%lx\n",
                         part->u.Memory.Start.QuadPart, part->u.Memory.Length);
                if (!Device->Bar0FromPnp)
                {
                    Device->Bar0Physical = part->u.Memory.Start;
                    Device->Bar0Length   = part->u.Memory.Length;
                    Device->Bar0FromPnp  = TRUE;
                }
                break;

            case CmResourceTypeInterrupt:
                DbgPrint("ELAN1200: resource interrupt vector %lu level %lu\n",
                         part->u.Interrupt.Vector, part->u.Interrupt.Level);
                break;

            default:
                break;
            }
        }
    }

    Device->ControllerMode = Device->Bar0FromPnp;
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

    ElanQueryPciIdentity(device);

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

    ElanCollectResources(Device, ResourcesTranslated);
    DbgPrint("ELAN1200: mode %s\n",
             Device->ControllerMode ? "controller (PCI)" : "acpi child");

    status = ElanMapController(Device);
    if (!NT_SUCCESS(status))
    {
        return status;
    }

    status = ElanControllerInit(Device);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: controller init failed 0x%08lx\n", status);
        ElanUnmapController(Device);
        return status;
    }

    /* --- M0b: is the pad really behind this controller? --- */
    status = ElanProbeAddresses(Device);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: nobody answers on this controller, giving up"
                 " (this controller does not host the touchpad)\n");
        ElanUnmapController(Device);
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

    /* --- M3: interrupt, or the polling fallback ---
     * In controller mode the pad's data-ready line is a GPIO, not a PCI
     * interrupt: there is nothing sensible to connect, so poll at 100 Hz.
     */
    Device->Started = TRUE;
    status = STATUS_DEVICE_HARDWARE_ERROR;
    if (!Device->ControllerMode)
    {
        status = ElanConnectInterrupt(Device, ResourcesTranslated);
    }
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: polling every 10 ms (%s)\n",
                 Device->ControllerMode ? "controller mode" : "no interrupt");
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
