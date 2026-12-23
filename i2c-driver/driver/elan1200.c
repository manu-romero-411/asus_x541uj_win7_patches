/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * elan1200.c -- ELAN1200 I2C-HID touchpad driver for Windows 7
 *
 * Copyright (C) 2026 Manuel Jesus Romero Mateos
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version. It is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General
 * Public License for more details: https://www.gnu.org/licenses/gpl-3.0.txt
 *
 * The device stack, top to bottom:
 *
 *     mouclass.sys    class filter of every device of class Mouse. It hands us
 *                     its service callback (IOCTL_INTERNAL_MOUSE_CONNECT) and
 *                     it is the power policy owner: on a sleep it asks for D3,
 *                     on a resume it asks for D0.
 *     elan1200.sys    this driver, the function driver of PCI 8086:9D61
 *     acpi.sys        runs _PS0 / _PS3 of \_SB.PCI0.I2C1 on those requests
 *     pci.sys         owns the BAR and restores config space on D0
 *
 * That is why nothing in here looks for mouclass, touches PCI config space or
 * guesses that the machine has been asleep: being in the right stack brings
 * all three for free. See docs/07-suspend-resume.md.
 */

#include "elan1200.h"

#define ELAN_POLL_MS            10
#define ELAN_CLOCK_TICK         50000   /* 5 ms, in units of 100 ns */
#define ELAN_READ_FAIL_STOP     3       /* failed reads in a row: set up again */
#define ELAN_MOUSE_STREAK_MAX   100     /* a second of mouse reports: wrong mode */

DRIVER_INITIALIZE DriverEntry;

VOID
ElanDelayMs(
    ULONG Milliseconds
    )
{
    LARGE_INTEGER interval;

    interval.QuadPart = -((LONGLONG)Milliseconds * 10000);
    KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

/* --- polling --------------------------------------------------------------- */

/* The next poll, counted from the start of this one and not from its end: the
 * pad measures the finger every 10 ms, and any other rhythm turns a steady
 * movement into long and short steps.
 */
static VOID
ElanArmPoll(
    PELAN1200_DEVICE Device,
    ULONGLONG Started
    )
{
    LARGE_INTEGER due;

    due.QuadPart = (LONGLONG)(KeQueryInterruptTime() - Started) -
                   (LONGLONG)ELAN_POLL_MS * 10000;
    if (due.QuadPart >= 0)
    {
        due.QuadPart = -1;              /* late already: at the next tick */
    }
    KeSetTimer(&Device->PollTimer, due, &Device->PollDpc);
}

/* Something is wrong with the pad: stop reading and let the worker, which runs
 * at passive level and can sleep, set it up again.
 */
static VOID
ElanAskForBringUp(
    PELAN1200_DEVICE Device,
    PCSTR Why
    )
{
    DbgPrint("ELAN1200: %s: setting the pad up again\n", Why);
    InterlockedExchange(&Device->Polling, 0);
    InterlockedExchange(&Device->NeedsBringUp, 1);
    KeSetEvent(&Device->WorkerEvent, IO_NO_INCREMENT, FALSE);
}

static VOID
ElanReadReport(
    PELAN1200_DEVICE Device
    )
{
    UCHAR buffer[ELAN_MAX_INPUT_LEN];
    USHORT length;

    RtlZeroMemory(buffer, sizeof(buffer));

    if (!NT_SUCCESS(ElanReadInput(Device, buffer, sizeof(buffer))))
    {
        if (++Device->FailStreak >= ELAN_READ_FAIL_STOP)
        {
            ElanAskForBringUp(Device, "the controller stopped answering");
        }
        return;
    }
    Device->FailStreak = 0;

    length = (USHORT)(buffer[0] | (buffer[1] << 8));
    if (length < 3 || length > sizeof(buffer))
    {
        /* length 0 is a pad with nothing to say; the rest is start-up noise */
        if (length != 0 && Device->OddFrames++ < 5)
        {
            DbgPrint("ELAN1200: odd input frame %02x %02x %02x %02x\n",
                     buffer[0], buffer[1], buffer[2], buffer[3]);
        }
        return;
    }

    if (Device->ReportCount++ < 20 || (Device->ReportCount % 500) == 0)
    {
        DbgPrint("ELAN1200: report %lu: id 0x%02x flags %02x x %u y %u"
                 " contacts %u buttons %02x size %ux%u\n",
                 Device->ReportCount, buffer[2], buffer[3],
                 buffer[4] | (buffer[5] << 8), buffer[6] | (buffer[7] << 8),
                 buffer[10], buffer[11], buffer[12], buffer[13]);
    }

    if (buffer[2] == ELAN_REPORT_TOUCH && length >= 15)
    {
        Device->MouseStreak = 0;
        ElanTouchFrame(Device, buffer);
    }
    else if (buffer[2] == ELAN_REPORT_MOUSE &&
             ++Device->MouseStreak >= ELAN_MOUSE_STREAK_MAX)
    {
        ElanAskForBringUp(Device, "the pad is answering as a mouse");
    }
}

static KDEFERRED_ROUTINE ElanPollDpc;

static VOID NTAPI
ElanPollDpc(
    PKDPC Dpc,
    PVOID Context,
    PVOID Argument1,
    PVOID Argument2
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)Context;
    ULONGLONG started = KeQueryInterruptTime();

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);

    if (!device->Polling)
    {
        return;
    }

    ElanReadReport(device);
    ElanTouchTick(device);

    if (device->Polling)
    {
        ElanArmPoll(device, started);
    }
}

static VOID
ElanStartPolling(
    PELAN1200_DEVICE Device
    )
{
    Device->FailStreak = 0;
    Device->MouseStreak = 0;

    /* Timers expire on clock ticks, and by default those are 15.6 ms apart: a
     * 10 ms timer would read the pad 64 times a second and miss a third of it.
     */
    ExSetTimerResolution(ELAN_CLOCK_TICK, TRUE);
    Device->FastClock = TRUE;

    InterlockedExchange(&Device->Polling, 1);
    ElanArmPoll(Device, KeQueryInterruptTime());
}

/* On return no poll DPC is running or queued. A DPC that was past its first
 * check when Polling was cleared may have armed the timer once more, hence the
 * second round.
 */
static VOID
ElanStopPolling(
    PELAN1200_DEVICE Device
    )
{
    ULONG round;

    InterlockedExchange(&Device->Polling, 0);

    for (round = 0; round < 2; round++)
    {
        KeCancelTimer(&Device->PollTimer);
        KeFlushQueuedDpcs();
    }

    if (Device->FastClock)
    {
        ExSetTimerResolution(0, FALSE);
        Device->FastClock = FALSE;
    }

    ElanTouchReset(Device);
}

/* --- bring-up -------------------------------------------------------------- */

/* From "the function is in D0" to "touch reports are flowing". The one path for
 * a cold start, a resume and a pad that got lost, because in the three cases
 * the hardware is the same: LPSS block in reset, pad in any state.
 *
 * Called by the worker with HwLock held.
 */
static NTSTATUS
ElanBringUp(
    PELAN1200_DEVICE Device
    )
{
    UCHAR mode = 0;
    NTSTATUS status;

    ElanStopPolling(Device);

    status = ElanControllerInit(Device);
    if (!NT_SUCCESS(status))
    {
        return status;
    }

    if (Device->BringUpTries > 1)
    {
        /* something went wrong the first time: free the bus, sleep the pad */
        ElanBusRecovery(Device);
        ElanSetPower(Device, HIDI2C_POWER_SLEEP);
        ElanDelayMs(300);
    }

    status = ElanSetPower(Device, HIDI2C_POWER_ON);
    if (NT_SUCCESS(status))
    {
        ElanDelayMs(60);
        status = ElanFindPad(Device);
    }

    /* surface and button switches on, button type clickpad, and last the mode */
    if (NT_SUCCESS(status))
    {
        status = ElanSetFeature(Device, 0x05, 0x03);
    }
    if (NT_SUCCESS(status))
    {
        ElanDelayMs(60);
        status = ElanSetFeature(Device, 0x07, 0x00);
    }
    if (NT_SUCCESS(status))
    {
        ElanDelayMs(60);
        status = ElanSetFeature(Device, ELAN_FEATURE_MODE, ELAN_MODE_TOUCHPAD);
    }
    if (NT_SUCCESS(status))
    {
        ElanDelayMs(60);
        status = ElanGetFeature(Device, ELAN_FEATURE_MODE, &mode);
    }

    /* A pad that is still waking up acknowledges everything and does nothing,
     * so ask it. If it insists on another answer, poll it anyway: a pointer
     * that may work is better than being right about the mode.
     */
    if (NT_SUCCESS(status) && mode != ELAN_MODE_TOUCHPAD && Device->BringUpTries < 4)
    {
        status = STATUS_DEVICE_NOT_READY;
    }
    if (NT_SUCCESS(status))
    {
        ElanStartPolling(Device);
    }
    return status;
}

static KSTART_ROUTINE ElanWorker;

static VOID NTAPI
ElanWorker(
    PVOID Context
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)Context;
    LARGE_INTEGER timeout;
    NTSTATUS status;

    for (;;)
    {
        KeWaitForSingleObject(&device->HwLock, Executive, KernelMode, FALSE, NULL);

        if (device->Powered && InterlockedExchange(&device->NeedsBringUp, 0))
        {
            device->BringUpTries++;
            status = ElanBringUp(device);

            if (NT_SUCCESS(status))
            {
                DbgPrint("ELAN1200: %s: touchpad running after %lu attempt(s)\n",
                         ELAN_VERSION, device->BringUpTries);
                device->BringUpTries = 0;
            }
            else
            {
                DbgPrint("ELAN1200: attempt %lu failed 0x%08lx\n",
                         device->BringUpTries, status);
                InterlockedExchange(&device->NeedsBringUp, 1);
            }
        }

        KeReleaseMutex(&device->HwLock, FALSE);

        /* Two seconds between looks at the registry; while the pad is missing,
         * ten quick attempts first. There is no last attempt.
         */
        timeout.QuadPart = (device->Powered && device->NeedsBringUp &&
                            device->BringUpTries < 10) ? -2000000LL : -20000000LL;
        KeWaitForSingleObject(&device->WorkerEvent, Executive, KernelMode,
                              FALSE, &timeout);

        if (device->WorkerStop)
        {
            break;
        }

        ElanRefreshSettings(device);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* --- start and stop -------------------------------------------------------- */

static NTSTATUS
ElanStartDevice(
    PELAN1200_DEVICE Device,
    PCM_RESOURCE_LIST Resources
    )
{
    PCM_PARTIAL_RESOURCE_LIST list;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR memory = NULL;
    HANDLE thread;
    ULONG i;
    NTSTATUS status;

    if (Resources == NULL || Resources->Count == 0)
    {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    list = &Resources->List[0].PartialResourceList;
    for (i = 0; i < list->Count && memory == NULL; i++)
    {
        if (list->PartialDescriptors[i].Type == CmResourceTypeMemory)
        {
            memory = &list->PartialDescriptors[i];
        }
    }

    if (memory == NULL || memory->u.Memory.Length < 0x1000)
    {
        DbgPrint("ELAN1200: no usable memory window in the resources\n");
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    Device->Bar0Length = memory->u.Memory.Length;
    Device->Bar0 = MmMapIoSpace(memory->u.Memory.Start, Device->Bar0Length,
                                MmNonCached);
    if (Device->Bar0 == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    DbgPrint("ELAN1200: ***** ELAN1200 %s *****, BAR0 0x%I64x\n",
             ELAN_VERSION, memory->u.Memory.Start.QuadPart);

    ElanDefaultSettings(Device);
    ElanRefreshSettings(Device);

    Device->BringUpTries = 0;
    Device->NeedsBringUp = 1;
    Device->Powered = 1;                /* PnP starts a device in D0 */
    Device->WorkerStop = 0;

    status = PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                  ElanWorker, Device);
    if (NT_SUCCESS(status))
    {
        ObReferenceObjectByHandle(thread, THREAD_ALL_ACCESS, NULL, KernelMode,
                                  (PVOID *)&Device->Worker, NULL);
        ZwClose(thread);
    }
    else
    {
        MmUnmapIoSpace(Device->Bar0, Device->Bar0Length);
        Device->Bar0 = NULL;
    }
    return status;
}

/* Safe to call twice: a removal can come after a stop. */
static VOID
ElanStopDevice(
    PELAN1200_DEVICE Device
    )
{
    if (Device->Worker != NULL)
    {
        InterlockedExchange(&Device->WorkerStop, 1);
        KeSetEvent(&Device->WorkerEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Device->Worker, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Device->Worker);
        Device->Worker = NULL;
    }

    ElanStopPolling(Device);

    if (Device->Bar0 != NULL)
    {
        MmUnmapIoSpace(Device->Bar0, Device->Bar0Length);
        Device->Bar0 = NULL;
    }
}

/* --- dispatch -------------------------------------------------------------- */

static NTSTATUS
ElanComplete(
    PIRP Irp,
    NTSTATUS Status
    )
{
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static DRIVER_DISPATCH ElanPassDown;
static DRIVER_DISPATCH ElanCreateClose;
static DRIVER_DISPATCH ElanInternalControl;
static DRIVER_DISPATCH ElanPnp;
static DRIVER_DISPATCH ElanPower;

static NTSTATUS NTAPI
ElanPassDown(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(device->LowerDevice, Irp);
}

/* mouclass sends the open down the stack to enable the port. */
static NTSTATUS NTAPI
ElanCreateClose(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp
    )
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Information = 0;
    return ElanComplete(Irp, STATUS_SUCCESS);
}

/* The documented contract between a mouse port driver and mouclass. */
static NTSTATUS NTAPI
ElanInternalControl(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    PMOUSE_ATTRIBUTES attributes;

    Irp->IoStatus.Information = 0;

    switch (stack->Parameters.DeviceIoControl.IoControlCode)
    {
    case IOCTL_INTERNAL_MOUSE_CONNECT:

        if (device->MouseClass.ClassService != NULL)
        {
            return ElanComplete(Irp, STATUS_SHARING_VIOLATION);
        }
        if (stack->Parameters.DeviceIoControl.InputBufferLength <
            sizeof(CONNECT_DATA))
        {
            return ElanComplete(Irp, STATUS_INVALID_PARAMETER);
        }

        device->MouseClass =
            *(PCONNECT_DATA)stack->Parameters.DeviceIoControl.Type3InputBuffer;
        DbgPrint("ELAN1200: mouclass connected\n");
        return ElanComplete(Irp, STATUS_SUCCESS);

    case IOCTL_MOUSE_QUERY_ATTRIBUTES:

        if (stack->Parameters.DeviceIoControl.OutputBufferLength <
            sizeof(MOUSE_ATTRIBUTES))
        {
            return ElanComplete(Irp, STATUS_BUFFER_TOO_SMALL);
        }

        attributes = (PMOUSE_ATTRIBUTES)Irp->AssociatedIrp.SystemBuffer;
        attributes->MouseIdentifier = WHEELMOUSE_HID_HARDWARE | HORIZONTAL_WHEEL_PRESENT;
        attributes->NumberOfButtons = 3;
        attributes->SampleRate = 1000 / ELAN_POLL_MS;
        attributes->InputDataQueueLength = 1;
        Irp->IoStatus.Information = sizeof(MOUSE_ATTRIBUTES);
        return ElanComplete(Irp, STATUS_SUCCESS);

    default:
        return ElanPassDown(DeviceObject, Irp);
    }
}

static NTSTATUS NTAPI
ElanPnp(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    switch (stack->MinorFunction)
    {
    case IRP_MN_START_DEVICE:

        /* the bus first: only then is there a BAR to look at */
        if (!IoForwardIrpSynchronously(device->LowerDevice, Irp))
        {
            return ElanComplete(Irp, STATUS_UNSUCCESSFUL);
        }

        status = Irp->IoStatus.Status;
        if (NT_SUCCESS(status))
        {
            status = ElanStartDevice(
                device, stack->Parameters.StartDevice.AllocatedResourcesTranslated);
        }
        return ElanComplete(Irp, status);

    case IRP_MN_STOP_DEVICE:
    case IRP_MN_SURPRISE_REMOVAL:

        ElanStopDevice(device);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        return ElanPassDown(DeviceObject, Irp);

    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:

        Irp->IoStatus.Status = STATUS_SUCCESS;
        return ElanPassDown(DeviceObject, Irp);

    case IRP_MN_REMOVE_DEVICE:

        ElanStopDevice(device);
        IoAcquireRemoveLock(&device->RemoveLock, Irp);
        IoReleaseRemoveLockAndWait(&device->RemoveLock, Irp);

        Irp->IoStatus.Status = STATUS_SUCCESS;
        status = ElanPassDown(DeviceObject, Irp);
        IoDetachDevice(device->LowerDevice);
        IoDeleteDevice(DeviceObject);
        return status;

    default:
        return ElanPassDown(DeviceObject, Irp);
    }
}

/* --- power ----------------------------------------------------------------- */

/* The stack below has finished: _PS0 has run, config space is restored and the
 * registers can be read again. This may be DISPATCH_LEVEL, so it only leaves a
 * note for the worker.
 */
static IO_COMPLETION_ROUTINE ElanPoweredUp;

static NTSTATUS NTAPI
ElanPoweredUp(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp,
    PVOID Context
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)Context;
    POWER_STATE state;

    if (NT_SUCCESS(Irp->IoStatus.Status))
    {
        state.DeviceState = PowerDeviceD0;
        PoSetPowerState(DeviceObject, DevicePowerState, state);

        DbgPrint("ELAN1200: back in D0\n");
        device->BringUpTries = 0;
        InterlockedExchange(&device->NeedsBringUp, 1);
        InterlockedExchange(&device->Powered, 1);
        KeSetEvent(&device->WorkerEvent, IO_NO_INCREMENT, FALSE);
    }

    PoStartNextPowerIrp(Irp);
    IoReleaseRemoveLock(&device->RemoveLock, Irp);
    return STATUS_CONTINUE_COMPLETION;
}

/* Before the block loses power: nobody reading, no button left pressed, and the
 * pad told to sleep. Power IRPs arrive at PASSIVE_LEVEL (DO_POWER_PAGABLE), so
 * waiting for the worker to let go of the hardware is allowed.
 */
static VOID
ElanPowerDown(
    PELAN1200_DEVICE Device
    )
{
    LONG wasPowered = InterlockedExchange(&Device->Powered, 0);

    KeWaitForSingleObject(&Device->HwLock, Executive, KernelMode, FALSE, NULL);
    ElanStopPolling(Device);
    if (wasPowered && Device->Bar0 != NULL)
    {
        ElanSetPower(Device, HIDI2C_POWER_SLEEP);
    }
    KeReleaseMutex(&Device->HwLock, FALSE);

    DbgPrint("ELAN1200: the pad is asleep, letting the block go\n");
}

/* Only device power matters here. mouclass turns the system states into device
 * states, so system power IRPs just go through.
 */
static NTSTATUS NTAPI
ElanPower(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    status = IoAcquireRemoveLock(&device->RemoveLock, Irp);
    if (!NT_SUCCESS(status))
    {
        PoStartNextPowerIrp(Irp);
        return ElanComplete(Irp, status);
    }

    if (stack->MinorFunction == IRP_MN_SET_POWER &&
        stack->Parameters.Power.Type == DevicePowerState)
    {
        if (stack->Parameters.Power.State.DeviceState == PowerDeviceD0)
        {
            IoMarkIrpPending(Irp);
            IoCopyCurrentIrpStackLocationToNext(Irp);
            IoSetCompletionRoutine(Irp, ElanPoweredUp, device, TRUE, TRUE, TRUE);
            PoCallDriver(device->LowerDevice, Irp);
            return STATUS_PENDING;
        }

        ElanPowerDown(device);
        PoSetPowerState(DeviceObject, DevicePowerState,
                        stack->Parameters.Power.State);
    }

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    status = PoCallDriver(device->LowerDevice, Irp);
    IoReleaseRemoveLock(&device->RemoveLock, Irp);
    return status;
}

/* --- driver ---------------------------------------------------------------- */

static DRIVER_ADD_DEVICE ElanAddDevice;
static DRIVER_UNLOAD ElanUnload;

static NTSTATUS NTAPI
ElanAddDevice(
    PDRIVER_OBJECT DriverObject,
    PDEVICE_OBJECT PhysicalDeviceObject
    )
{
    PDEVICE_OBJECT deviceObject;
    PELAN1200_DEVICE device;
    POWER_STATE state;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(ELAN1200_DEVICE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE,
                            &deviceObject);
    if (!NT_SUCCESS(status))
    {
        return status;
    }

    device = (PELAN1200_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(ELAN1200_DEVICE));
    device->Self = deviceObject;
    device->SlaveAddress = ELAN_I2C_ADDR;

    IoInitializeRemoveLock(&device->RemoveLock, ELAN1200_TAG, 0, 0);
    KeInitializeMutex(&device->HwLock, 0);
    KeInitializeEvent(&device->WorkerEvent, SynchronizationEvent, FALSE);
    KeInitializeTimer(&device->PollTimer);
    KeInitializeDpc(&device->PollDpc, ElanPollDpc, device);

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject,
                                                      PhysicalDeviceObject);
    if (device->LowerDevice == NULL)
    {
        IoDeleteDevice(deviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }

    state.DeviceState = PowerDeviceD0;
    PoSetPowerState(deviceObject, DevicePowerState, state);

    deviceObject->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID NTAPI
ElanUnload(
    PDRIVER_OBJECT DriverObject
    )
{
    UNREFERENCED_PARAMETER(DriverObject);
    DbgPrint("ELAN1200: unloaded\n");
}

NTSTATUS NTAPI
DriverEntry(
    PDRIVER_OBJECT DriverObject,
    PUNICODE_STRING RegistryPath
    )
{
    ULONG i;

    UNREFERENCED_PARAMETER(RegistryPath);

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
    {
        DriverObject->MajorFunction[i] = ElanPassDown;
    }

    DriverObject->MajorFunction[IRP_MJ_CREATE] = ElanCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ElanCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = ElanCreateClose;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = ElanInternalControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = ElanPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = ElanPower;
    DriverObject->DriverExtension->AddDevice = ElanAddDevice;
    DriverObject->DriverUnload = ElanUnload;

    return STATUS_SUCCESS;
}
