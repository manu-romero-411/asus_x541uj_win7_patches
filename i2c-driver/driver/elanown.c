/* elanown.c -- v60
 *
 * The smallest driver that can exist, and the one that was missing.
 *
 * What the logs say: the LPSS I2C block at 00:15.1 (8086:9d61) is awake for
 * about a hundred milliseconds after something makes it wake - the last time
 * it was a restart of the device from Plug and Play, at 39.52 in the log 39 -
 * and then it is off again: every register reads zero, TXFLR zero, RFNE never
 * comes. No driver in Windows 7 claims that device (Intel's Serial IO driver
 * does not exist for this chip), and a device with no function driver is not
 * the power policy owner of anything: nothing keeps it in D0, so the platform
 * switches it off.
 *
 * This driver claims it and does nothing else. It never asks for D1, D2 or D3,
 * so nothing ever tells ACPI to run _PS3 on the block while the machine is
 * awake. It does not map the BAR, does not use interrupts, does not start a
 * single thread, and does not touch one register: the driver that reads the
 * touchpad (elan1200.sys) keeps doing that exactly as before, and keeps
 * working even if this one is not installed.
 *
 * On a system sleep the power IRPs are passed straight down, so _PS3 runs and
 * the machine sleeps properly, and on resume the D0 goes down the same way and
 * the block comes back with _PS0. That is the whole idea.
 *
 * v61: the image is signed with the test certificate before it goes in the
 * zip. Not for loading - elan1200.sys has always loaded unsigned on this
 * machine - but because this one is installed through SetupAPI (pnputil) and
 * not through NtLoadDriver, and SetupAPI looks at the signature of the package
 * before it binds anything. An unsigned package is the shortest explanation
 * for the code 28 that the device showed after the first try.
 */

#include <ntddk.h>

#define OWN_TAG     'nwOE'
#define OWN_VERSION "v61"

typedef struct _OWN_DEVICE_EXTENSION
{
    PDEVICE_OBJECT LowerDevice;
    ULONG          Started;
} OWN_DEVICE_EXTENSION, *POWN_DEVICE_EXTENSION;

/* --- pass-through --------------------------------------------------------- */

static NTSTATUS
OwnDispatchNothing(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp
    )
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_DEVICE_REQUEST;
}

/* --- power ---------------------------------------------------------------- */

/* Everything goes down the way it came, untouched. No PoRequestPowerIrp, no
 * PoSetPowerState of our own: the state of the device is whatever the power
 * manager says, and between sleeps it stays in D0 because nobody asks for
 * anything else.
 */
static NTSTATUS
OwnDispatchPower(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp
    )
{
    POWN_DEVICE_EXTENSION ext = (POWN_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION irpSp = IoGetCurrentIrpStackLocation(Irp);

    if (ext->LowerDevice == NULL)
    {
        Irp->IoStatus.Status = STATUS_DEVICE_NOT_READY;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_DEVICE_NOT_READY;
    }

    if (irpSp->MinorFunction == IRP_MN_SET_POWER &&
        irpSp->Parameters.Power.Type == SystemPowerState)
    {
        if (irpSp->Parameters.Power.State.SystemState != PowerSystemWorking)
        {
            DbgPrint("ELAN1200OWN: %s: the machine is going to sleep, letting"
                     " the block go\n", OWN_VERSION);
        }
        else
        {
            DbgPrint("ELAN1200OWN: %s: awake again, the block is kept on from"
                     " now on\n", OWN_VERSION);
        }
    }

    PoStartNextPowerIrp(Irp);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    return PoCallDriver(ext->LowerDevice, Irp);
}

/* --- plug and play -------------------------------------------------------- */

static NTSTATUS
OwnDispatchPnp(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp
    )
{
    POWN_DEVICE_EXTENSION ext = (POWN_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION irpSp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    switch (irpSp->MinorFunction)
    {
    case IRP_MN_START_DEVICE:

        ext->Started = 1;
        DbgPrint("ELAN1200OWN: %s: the device is ours, it stays in D0 and"
                 " nobody switches it off\n", OWN_VERSION);
        status = STATUS_SUCCESS;
        break;

    case IRP_MN_REMOVE_DEVICE:

        DbgPrint("ELAN1200OWN: %s: the device is no longer ours\n",
                 OWN_VERSION);

        if (ext->LowerDevice != NULL)
        {
            IoDetachDevice(ext->LowerDevice);
            ext->LowerDevice = NULL;
        }

        IoDeleteDevice(DeviceObject);

        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;

    default:

        status = STATUS_SUCCESS;
        break;
    }

    UNREFERENCED_PARAMETER(status);

    if (ext->LowerDevice == NULL)
    {
        Irp->IoStatus.Status = STATUS_DEVICE_NOT_READY;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_DEVICE_NOT_READY;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(ext->LowerDevice, Irp);
}

/* --- add device ----------------------------------------------------------- */

static NTSTATUS
OwnAddDevice(
    PDRIVER_OBJECT DriverObject,
    PDEVICE_OBJECT PhysicalDeviceObject
    )
{
    PDEVICE_OBJECT fdo = NULL;
    POWN_DEVICE_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject,
                            sizeof(OWN_DEVICE_EXTENSION),
                            NULL,
                            FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &fdo);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200OWN: cannot create the device 0x%08lx\n", status);
        return status;
    }

    ext = (POWN_DEVICE_EXTENSION)fdo->DeviceExtension;
    RtlZeroMemory(ext, sizeof(OWN_DEVICE_EXTENSION));

    ext->LowerDevice = IoAttachDeviceToDeviceStack(fdo, PhysicalDeviceObject);
    if (ext->LowerDevice == NULL)
    {
        DbgPrint("ELAN1200OWN: nothing below this device\n");
        IoDeleteDevice(fdo);
        return STATUS_NO_SUCH_DEVICE;
    }

    fdo->Flags &= ~DO_DEVICE_INITIALIZING;

    DbgPrint("ELAN1200OWN: %s attached, waiting for the start\n", OWN_VERSION);
    return STATUS_SUCCESS;
}

/* --- entry ---------------------------------------------------------------- */

NTSTATUS
DriverEntry(
    PDRIVER_OBJECT DriverObject,
    PUNICODE_STRING RegistryPath
    )
{
    ULONG i;

    UNREFERENCED_PARAMETER(RegistryPath);

    /* Not one path out of here returns an error: a driver that refuses to load
     * leaves the device with a yellow mark and nothing gained.
     */
    DriverObject->DriverExtension->AddDevice = OwnAddDevice;

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
    {
        DriverObject->MajorFunction[i] = OwnDispatchNothing;
    }

    DriverObject->MajorFunction[IRP_MJ_PNP] = OwnDispatchPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = OwnDispatchPower;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = OwnDispatchNothing;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = OwnDispatchNothing;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = OwnDispatchNothing;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = OwnDispatchNothing;

    DbgPrint("ELAN1200OWN: ***** %s: the block 8086:9d61 gets an owner, so it"
             " stays powered\n", OWN_VERSION);

    return STATUS_SUCCESS;
}
