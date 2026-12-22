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

/* Three of the routines used to hand the controller back to Plug and Play are
 * exported by the kernel but not declared by this WDK: ntifs.h has the first
 * one and the other two are in no header here at all. The prototypes are the
 * documented ones from the WDK headers of the same version.
 */
NTKERNELAPI
NTSTATUS
IoEnumerateDeviceObjectList(
    _In_ PDRIVER_OBJECT DriverObject,
    PDEVICE_OBJECT *DeviceObjectList,
    _In_ ULONG DeviceObjectListSize,
    _Out_ PULONG ActualNumberDeviceObjects
    );

extern POBJECT_TYPE *IoDriverObjectType;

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

/* Declared here because none of the headers we build against carry them.
 * All of these are exported by ntoskrnl and have been since Windows 2000.
 */
NTKERNELAPI
NTSTATUS
ObReferenceObjectByName(
    _In_ PUNICODE_STRING ObjectName,
    _In_ ULONG Attributes,
    PVOID PassedAccessState,
    ACCESS_MASK DesiredAccess,
    _In_ PVOID ObjectType,
    _In_ KPROCESSOR_MODE AccessMode,
    PVOID ParseContext,
    _Out_ PVOID *Object
    );

NTSYSAPI
NTSTATUS
NTAPI
ZwOpenDirectoryObject(
    _Out_ PHANDLE DirectoryHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ POBJECT_ATTRIBUTES ObjectAttributes
    );

NTSYSAPI
NTSTATUS
NTAPI
ZwQueryDirectoryObject(
    _In_ HANDLE DirectoryHandle,
    PVOID Buffer,
    _In_ ULONG Length,
    _In_ BOOLEAN ReturnSingleEntry,
    _In_ BOOLEAN RestartScan,
    _Inout_ PULONG Context,
    PULONG ReturnLength
    );

typedef struct _ELAN_DIRECTORY_INFORMATION {
    UNICODE_STRING Name;
    UNICODE_STRING TypeName;
} ELAN_DIRECTORY_INFORMATION, *PELAN_DIRECTORY_INFORMATION;

#define ELAN_DIRECTORY_QUERY 0x0001

/* Lives in ntifs.h, which a WDM-only build does not include. The routine has
 * been exported by ntoskrnl since Windows 2000.
 */
NTKERNELAPI
PDEVICE_OBJECT
IoGetDeviceAttachmentBaseRef(
    _In_ PDEVICE_OBJECT DeviceObject
    );

/* The reference that keeps mouclass's device object alive. Released only at
 * unload: the pointer below is called from the poll DPC for hours.
 */
static PFILE_OBJECT g_MouseClassFileObject = NULL;

static NTSTATUS
ElanCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    );

static VOID
ElanUnload(
    _In_ PDRIVER_OBJECT DriverObject
    );

static VOID
ElanStopConfigThread(
    _Inout_ PELAN1200_DEVICE Device
    );

static VOID
ElanRecover(
    _Inout_ PELAN1200_DEVICE Device
    );

static VOID
ElanTryBringUp(
    _Inout_ PELAN1200_DEVICE Device
    );

static VOID
ElanSetDefaults(
    _Inout_ PELAN1200_DEVICE Device
    );

static NTSTATUS
ElanPadToTouchpad(
    _Inout_ PELAN1200_DEVICE Device
    );

static NTSTATUS
ElanEnterTouchpadMode(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ ULONG Step
    );

static VOID
ElanDumpReportDescriptor(
    _Inout_ PELAN1200_DEVICE Device
    );

static VOID
ElanStartPolling(
    _Inout_ PELAN1200_DEVICE Device
    );

static VOID
ElanPollDpc(
    _In_ PKDPC Dpc,
    _In_ PVOID Context,
    _In_opt_ PVOID Arg1,
    _In_opt_ PVOID Arg2
    );

static NTSTATUS
ElanStartConfigThread(
    _Inout_ PELAN1200_DEVICE Device
    );

static NTSTATUS
ElanConnectMouseClass(
    _Inout_ PELAN1200_DEVICE Device
    );

static VOID
ElanFindKeyboardClass(
    VOID
    );

static VOID
ElanSweepSystem(
    _Inout_ PVOID *BestDevice,
    _Inout_ PVOID *BestService,
    _Inout_ PVOID *AltDevice,
    _Inout_ PVOID *AltService
    );


static VOID
ElanRemoveKeyboardHook(
    VOID
    );

static VOID
ElanDelayMs(
    _In_ ULONG Milliseconds
    );

static ULONG
ElanUptimeSeconds(VOID);

static ULONG
ElanProbeBurst(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ ULONG Count,
    _In_ ULONG DelayMs,
    const char *Label
    );

/* Reads the input register Count times as fast as the bus allows and reports
 * how many of those reads actually carried a report. A pad that has gone
 * quiet says so in one line instead of a thousand.
 */
/* Same as ElanBurstReads but prints the whole frame and counts how many
 * different frames come back. One single frame repeated is not a stream, it
 * is a stale register, and the difference matters: v21 got twenty of twenty
 * reads with id 0x03 and the same two bytes, which is either a pad sending
 * something nobody declared or a register that never advances.
 */
static ULONG
ElanProbeBurst(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ ULONG Count,
    _In_ ULONG DelayMs,
    const char *Label
    )
{
    UCHAR buffer[ELAN_MAX_INPUT_LEN];
    UCHAR previous[ELAN_MAX_INPUT_LEN];
    NTSTATUS status;
    ULONG good = 0;
    ULONG distinct = 0;
    ULONG i;

    RtlZeroMemory(previous, sizeof(previous));

    for (i = 0; i < Count; i++)
    {
        RtlZeroMemory(buffer, sizeof(buffer));

        status = ElanReadInput(Device, buffer, sizeof(buffer));
        if (!NT_SUCCESS(status))
        {
            DbgPrint("ELAN1200: %s read %lu failed 0x%08lx\n", Label, i, status);
            continue;
        }

        good++;

        if (RtlCompareMemory(buffer, previous, sizeof(buffer)) != sizeof(buffer))
        {
            distinct++;
            RtlCopyMemory(previous, buffer, sizeof(buffer));

            if (distinct <= 20)
            {
                DbgPrint("ELAN1200: %s new frame %lu: %02x %02x %02x %02x %02x %02x %02x %02x"
                         " %02x %02x %02x %02x %02x %02x %02x %02x\n",
                         Label, distinct,
                         buffer[0], buffer[1], buffer[2], buffer[3],
                         buffer[4], buffer[5], buffer[6], buffer[7],
                         buffer[8], buffer[9], buffer[10], buffer[11],
                         buffer[12], buffer[13], buffer[14], buffer[15]);
            }
        }

        Device->LastReportId = buffer[2];
        if (buffer[2] == ELAN_REPORT_TOUCH)
        {
            InterlockedIncrement(&Device->TouchReports);
        }
        else if (buffer[2] == ELAN_REPORT_MOUSE)
        {
            InterlockedIncrement(&Device->MouseReports);
        }

        if (DelayMs != 0)
        {
            ElanDelayMs(DelayMs);
        }
    }

    DbgPrint("ELAN1200: %s: %lu reads, %lu distinct frames, id 0x%02x,"
             " %ld mouse / %ld touch so far\n",
             Label, good, distinct, Device->LastReportId,
             Device->MouseReports, Device->TouchReports);
    return good;
}

static ULONG
ElanBurstReads(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ ULONG Count,
    _In_ ULONG DelayMs,
    const char *Label
    )
{
    UCHAR buffer[ELAN_MAX_INPUT_LEN];
    NTSTATUS status;
    ULONG good = 0;
    ULONG i;
    USHORT length;

    for (i = 0; i < Count; i++)
    {
        RtlZeroMemory(buffer, sizeof(buffer));

        status = ElanReadInput(Device, buffer, sizeof(buffer));
        if (!NT_SUCCESS(status))
        {
            continue;
        }

        length = (USHORT)(buffer[0] | (buffer[1] << 8));
        if (length < 3 || length > sizeof(buffer))
        {
            continue;
        }

        if (good < 3)
        {
            DbgPrint("ELAN1200: %s id=0x%02x len=%u data=%02x %02x %02x %02x\n",
                     Label, buffer[2], length,
                     buffer[3], buffer[4], buffer[5], buffer[6]);
        }

        Device->LastReportId = buffer[2];
        good++;

        if (DelayMs != 0)
        {
            ElanDelayMs(DelayMs);
        }
    }

    DbgPrint("ELAN1200: %s: %ld of %ld reads carried a report\n",
             Label, good, Count);
    return good;
}

static NTSTATUS
ElanBringUp(
    _Inout_ PELAN1200_DEVICE Device,
    _In_opt_ PCM_RESOURCE_LIST ResourcesTranslated
    );

static VOID
ElanLegacyStop(
    VOID
    );

/* M0c: mode "servicio a pelo". When the service key carries LegacyMode=1 the
 * driver does not wait for PnP: it takes the controller by PCI address and
 * starts polling right from DriverEntry. That removes the INF, the driver
 * ranking, the ACPI enumeration and Device Manager from the picture, which is
 * exactly where the PnP route kept getting stuck.
 */
static PELAN1200_DEVICE g_LegacyDevice = NULL;

/* A kernel image is loaded at a free range of kernel address space, not at its
 * preferred base, so it has to carry relocation data. Code alone is position
 * independent on x64 and would leave the relocation table empty, so keep one
 * function pointer in .data on purpose: that is what makes the linker emit a
 * .reloc section (without it the loader rejects the image).
 */
PDRIVER_UNLOAD g_ElanUnloadRoutine = ElanUnload;

static BOOLEAN
ElanLegacyRequested(
    _In_opt_ PUNICODE_STRING RegistryPath
    )
{
    UNICODE_STRING valueName;
    OBJECT_ATTRIBUTES attributes;
    HANDLE key = NULL;
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    ULONG length = 0;
    NTSTATUS status;
    BOOLEAN legacy = FALSE;

    if (RegistryPath == NULL)
    {
        return FALSE;
    }

    InitializeObjectAttributes(&attributes,
                               RegistryPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    status = ZwOpenKey(&key, KEY_READ, &attributes);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: cannot open service key 0x%08lx\n", status);
        return FALSE;
    }

    RtlInitUnicodeString(&valueName, L"LegacyMode");
    status = ZwQueryValueKey(key,
                             &valueName,
                             KeyValuePartialInformation,
                             buffer,
                             sizeof(buffer),
                             &length);
    if (NT_SUCCESS(status))
    {
        PKEY_VALUE_PARTIAL_INFORMATION info =
            (PKEY_VALUE_PARTIAL_INFORMATION)buffer;

        if (info->Type == REG_DWORD && info->DataLength >= sizeof(ULONG))
        {
            legacy = (*(PULONG)info->Data) != 0;
        }
    }

    ZwClose(key);
    DbgPrint("ELAN1200: LegacyMode = %s\n", legacy ? "yes" : "no");
    return legacy;
}

/* Take the controller by PCI address and start. I2C1 (00:15.1) first, then
 * I2C0 (00:15.0): whichever answers is the one with the pad.
 */
static NTSTATUS
ElanLegacyStart(
    VOID
    )
{
    static const UCHAR candidates[2] = { ELAN_PCI_DEVFN, (UCHAR)((0x15 << 3) | 0x0) };
    PELAN1200_DEVICE keep_device = NULL;
    ULONG i;

    /* Say what is really there instead of assuming: the LPSS block spans
     * several functions of device 0x15 and it is worth knowing what answered.
     */
    for (i = 0; i < 8; i++)
    {
        ULONG id = ElanPciReadId((0x15 << 3) | i);

        if (id != 0)
        {
            DbgPrint("ELAN1200: pci 00:15.%lu = %04lx:%04lx\n",
                     i, id & 0xFFFF, id >> 16);
        }
    }

    for (i = 0; i < RTL_NUMBER_OF(candidates); i++)
    {
        PELAN1200_DEVICE device;
        NTSTATUS status;

        device = (PELAN1200_DEVICE)ExAllocatePoolWithTag(NonPagedPool,
                                                         sizeof(ELAN1200_DEVICE),
                                                         ELAN1200_TAG);
        if (device == NULL)
        {
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        RtlZeroMemory(device, sizeof(ELAN1200_DEVICE));
        device->PairSpread    = 50;         /* v57: the pair rule needs a value
                                             * before the pad has ever answered */
        device->ResumeRestart = 1;          /* and the resume fix does too */
        device->PciDevFn      = candidates[i];
        device->PciVendorId   = ELAN_PCI_VENDOR;
        device->PciDeviceId   = (i == 0) ? ELAN_PCI_DEVICE : ELAN_PCI_DEVICE_ALT;
        device->SlaveAddress  = ELAN_I2C_ADDR;
        device->ControllerMode = TRUE;      /* no ACPI child, no interrupt */

        DbgPrint("ELAN1200: legacy bring-up on 00:%02x.%x\n",
                 (candidates[i] >> 3) & 0x1F, candidates[i] & 0x7);

        status = ElanMapController(device);
        if (NT_SUCCESS(status))
        {
            status = ElanBringUp(device, NULL);
        }

        if (NT_SUCCESS(status))
        {
            g_LegacyDevice = device;
            DbgPrint("ELAN1200: legacy mode running\n");
            return STATUS_SUCCESS;
        }

        DbgPrint("ELAN1200: 00:%02x.%x failed 0x%08lx\n",
                 (candidates[i] >> 3) & 0x1F, candidates[i] & 0x7, status);
        ElanUnmapController(device);

        if (!keep_device)
        {
            /* v54: the first candidate is kept even when the hardware is not
             * there. "sc start" failing with 1167 left the machine with no
             * driver and no way back: this way the service is loaded, the
             * mouse class is connected, and the settings thread keeps trying
             * to bring the block up every two seconds.
             */
            keep_device = device;
        }
        else
        {
            ExFreePoolWithTag(device, ELAN1200_TAG);
        }
    }

    if (keep_device == NULL)
    {
        DbgPrint("ELAN1200: no controller answered in legacy mode\n");
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    keep_device->NeedsBringUp = TRUE;
    keep_device->Started = TRUE;
    ElanSetDefaults(keep_device);       /* v59: sane values before it answers */
    g_LegacyDevice = keep_device;

    DbgPrint("ELAN1200: ============================================\n");
    DbgPrint("ELAN1200: el controlador no contesta, pero el driver queda cargado\n");
    DbgPrint("ELAN1200: lo intentara otra vez cada 2 segundos, media hora\n");
    DbgPrint("ELAN1200: ============================================\n");

    ElanStartConfigThread(keep_device);
    ElanConnectMouseClass(keep_device);
    ElanFindKeyboardClass();

    return STATUS_SUCCESS;
}

static VOID
ElanLegacyStop(
    VOID
    )
{
    if (g_LegacyDevice == NULL)
    {
        return;
    }

    g_LegacyDevice->Started = FALSE;

    ElanRemoveKeyboardHook();

    /* Everything that runs on its own has to be gone before the structure is
     * freed: the settings thread first, then the poll DPC. v40 freed the
     * device with a settings work item still queued, and stopping the driver
     * took the machine down.
     */
    ElanStopConfigThread(g_LegacyDevice);

    KeCancelTimer(&g_LegacyDevice->PollTimer);
    KeFlushQueuedDpcs();
    KeCancelTimer(&g_LegacyDevice->PollTimer);
    KeFlushQueuedDpcs();

    ElanUnmapController(g_LegacyDevice);
    ExFreePoolWithTag(g_LegacyDevice, ELAN1200_TAG);
    g_LegacyDevice = NULL;
    DbgPrint("ELAN1200: legacy mode stopped\n");
}

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
{
    UNREFERENCED_PARAMETER(RegistryPath);

    NTSTATUS status;

    DbgPrint("ELAN1200: DriverEntry\n");

    DriverObject->MajorFunction[IRP_MJ_CREATE]         = ElanCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = ElanCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP]        = ElanCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = ElanCreateClose;
    DriverObject->DriverUnload                         = g_ElanUnloadRoutine;

    if (ElanLegacyRequested(RegistryPath))
    {
        /* Legacy service: AddDevice must stay NULL.
         *
         * The I/O manager decides whether an image is a WDM function driver
         * by looking at AddDevice. If it is set and no device ever attaches to
         * the driver - which is exactly the case when it is started with
         * "sc start" and nothing is bound to it - it unloads the image right
         * after DriverEntry returns and NtLoadDriver comes back with
         * STATUS_SERVICE_DISABLED (0xC000026C). "sc start" prints that as
         * error 1058, whose text is "the service cannot be started ... or
         * because it has no enabled devices associated with it": the driver
         * did run, did everything right, and was thrown away.
         */
        status = ElanLegacyStart();
        DbgPrint("ELAN1200: DriverEntry returning 0x%08lx\n", status);
        return status;
    }

    DriverObject->MajorFunction[IRP_MJ_PNP]  = ElanPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = ElanPower;
    DriverObject->DriverExtension->AddDevice = ElanAddDevice;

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
static ULONG
ElanUptimeSeconds(VOID)
{
    LARGE_INTEGER counter;
    LARGE_INTEGER frequency;

    /* KeQueryTickCount returned 0 on every line in v20, so it is useless here
     * for stamping the log. The performance counter is monotonic and its
     * frequency is known, which is all this needs.
     */
    counter = KeQueryPerformanceCounter(&frequency);
    if (frequency.QuadPart == 0)
    {
        return 0;
    }
    return (ULONG)(counter.QuadPart / frequency.QuadPart);
}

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

/* --- M4: find the mouse class service -------------------------------------
 * The documented route is closed to a legacy driver. IOCTL_INTERNAL_MOUSE_CONNECT
 * travels downwards: mouclass sends it to its port driver, and the port keeps
 * the answer. Sending it upwards gets STATUS_SHARING_VIOLATION ("already
 * connected to my port"), which is exactly what v30 and v31 got.
 *
 * What is left is to pick up the answer where the port driver stored it. The
 * port keeps a CONNECT_DATA copy in its device extension, as a pair
 * (class device object, class service). That pair is recognisable without
 * knowing a single offset:
 *
 *   - the first pointer must point at a real DEVICE_OBJECT
 *   - that object must have a real DRIVER_OBJECT
 *   - the second pointer must land inside that driver's own loaded image
 *
 * A pair that satisfies all three is a service routine and the device it
 * queues into. Nothing is called until the three checks pass.
 */
static BOOLEAN
ElanProbeRange(
    _In_ PVOID Address,
    _In_ ULONG Length
    )
{
    PUCHAR start = (PUCHAR)Address;
    PUCHAR end = start + Length - 1;

    if ((ULONG_PTR)Address < 0xFFFF800000000000ULL)
    {
        return FALSE;       /* user space, or a number that only looks like a pointer */
    }
    if ((ULONG_PTR)start > (ULONG_PTR)end)
    {
        return FALSE;       /* wrapped, so not an address at all */
    }
    return (BOOLEAN)(MmIsAddressValid(start) && MmIsAddressValid(end));
}

/* A name that has any business being in the mouse path. Used to keep the
 * whole-system sweep from ever calling into an unrelated driver that happens
 * to hold two pointers that look plausible.
 */
static BOOLEAN
ElanLooksInputDriver(
    _In_ PUNICODE_STRING DriverName
    )
{
    static const char *Keywords[] = {
        "mou", "i8042", "hid", "termdd", "rdp", "elan", "syn", "touch", "kbd"
    };
    char name[64];
    ULONG i;
    ULONG c;
    ULONG length;

    if (DriverName->Buffer == NULL || DriverName->Length == 0)
    {
        return FALSE;
    }

    length = DriverName->Length / sizeof(WCHAR);
    if (length > sizeof(name) - 1)
    {
        length = sizeof(name) - 1;
    }
    for (i = 0; i < length; i++)
    {
        WCHAR ch = DriverName->Buffer[i];
        name[i] = (char)((ch >= L'A' && ch <= L'Z') ? (ch - L'A' + 'a') : ch);
    }
    name[length] = 0;

    for (i = 0; i < sizeof(Keywords) / sizeof(Keywords[0]); i++)
    {
        for (c = 0; c + length >= 3 && c < length; c++)
        {
            /* plain substring test, no CRT in a driver */
            ULONG k = 0;
            while (Keywords[i][k] != 0 && (c + k) < length &&
                   name[c + k] == Keywords[i][k])
            {
                k++;
            }
            if (Keywords[i][k] == 0)
            {
                return TRUE;
            }
        }
    }
    return FALSE;
}

/* "\Driver\" is eight characters, so the name starts at +8. Comparing from
 * the start of the buffer would match every driver in the system. And it is
 * compared without caring about case: the keyboard class driver is registered
 * as kbdclass on plenty of systems and a case sensitive compare quietly never
 * matched, which is why the typing guard did nothing at all in v44.
 */
static BOOLEAN
ElanDriverNameIs(
    _In_ PUNICODE_STRING Name,
    _In_ PCWSTR Base
    )
{
    UNICODE_STRING wanted;
    UNICODE_STRING tail;

    RtlInitUnicodeString(&wanted, Base);

    if (Name->Buffer == NULL ||
        Name->Length < (8 * sizeof(WCHAR)) + wanted.Length)
    {
        return FALSE;
    }

    tail.Buffer = Name->Buffer + 8;
    tail.Length = wanted.Length;
    tail.MaximumLength = wanted.Length;

    return RtlEqualUnicodeString(&tail, &wanted, TRUE);
}

static BOOLEAN
ElanValidateService(
    _In_ PVOID DeviceCandidate,
    _In_ PVOID ServiceCandidate,
    _Out_ PUNICODE_STRING DriverName,
    _Out_ PBOOLEAN IsMouseClass,
    _Out_ PBOOLEAN IsKeyboardClass
    )
{
    PDEVICE_OBJECT device = (PDEVICE_OBJECT)DeviceCandidate;
    PDRIVER_OBJECT driver;

    *IsMouseClass = FALSE;
    *IsKeyboardClass = FALSE;

    if (!ElanProbeRange(DeviceCandidate, sizeof(DEVICE_OBJECT)))
    {
        return FALSE;
    }
    if (device->Type != IO_TYPE_DEVICE || device->Size != sizeof(DEVICE_OBJECT))
    {
        return FALSE;
    }

    driver = device->DriverObject;
    if (!ElanProbeRange(driver, sizeof(DRIVER_OBJECT)))
    {
        return FALSE;
    }
    if (driver->Type != IO_TYPE_DRIVER)
    {
        return FALSE;
    }
    if (driver->DriverStart == NULL || driver->DriverSize == 0)
    {
        return FALSE;
    }
    if (!ElanProbeRange(driver->DriverStart, 0x20))
    {
        return FALSE;
    }

    /* The service routine must live in the image of the driver that owns the
     * device, otherwise the pair is a coincidence and calling it would be a
     * jump into nowhere.
     */
    if ((ULONG_PTR)ServiceCandidate < (ULONG_PTR)driver->DriverStart ||
        (ULONG_PTR)ServiceCandidate >=
            (ULONG_PTR)driver->DriverStart + driver->DriverSize)
    {
        return FALSE;
    }

    *DriverName = driver->DriverName;

    /* "\Driver\" is eight characters, so the name starts at +8. Comparing
     * from the start of the buffer would match every driver in the system.
     */
    *IsMouseClass = ElanDriverNameIs(&driver->DriverName, L"MouClass");
    *IsKeyboardClass = ElanDriverNameIs(&driver->DriverName, L"KbdClass");

    return TRUE;
}

/* Extensions already swept, so one extension is never swept twice. */
static PVOID g_SweptExtension[192];
static ULONG g_SweptCount;

/* Keyboard activity. The pad is meant to go quiet while somebody types, and
 * the only place a keypress can be seen from here is the keyboard class
 * service: the same (device, service) pair as the mouse, only for KbdClass.
 * We put our own function in that slot, note the time, and pass the call
 * straight on. The pointer is put back when the driver stops, so nothing
 * survives a reboot.
 */
static volatile LONG g_LastKeyTick;
static PVOID         g_KbdSlot;
static PVOID         g_KbdOriginal;

/* The images and the two driver objects of the PS/2 input stack, picked up
 * while walking the drivers. Needed for the second pass, below.
 */
static PVOID         g_KbdImageBase;
static ULONG         g_KbdImageSize;
static PVOID         g_I8042ImageBase;
static ULONG         g_I8042ImageSize;
static PDRIVER_OBJECT g_KbdDriver;
static PDRIVER_OBJECT g_I8042Driver;

static BOOLEAN
ElanFirstSweep(
    _In_ PVOID Extension
    )
{
    ULONG i;

    for (i = 0; i < g_SweptCount; i++)
    {
        if (g_SweptExtension[i] == Extension)
        {
            return FALSE;
        }
    }
    if (g_SweptCount < 192)
    {
        g_SweptExtension[g_SweptCount++] = Extension;
    }
    return TRUE;
}

/* Sweeps one device extension looking for a (device, service) pair that
 * validates. v32 stopped at 0x400 bytes and found nothing: i8042prt keeps
 * its connect data far deeper than that, so the sweep now runs to 0x4000 and
 * stops at the first page that is not mapped.
 */
static VOID
ElanSweepExtension(
    _In_ PVOID Extension,
    _In_ const char *Who,
    _Inout_ PVOID *BestDevice,
    _Inout_ PVOID *BestService,
    _Inout_ PVOID *AltDevice,
    _Inout_ PVOID *AltService
    )
{
    PUCHAR ext = (PUCHAR)Extension;
    ULONG offset;
    ULONG validated = 0;

    if (ext == NULL || !ElanFirstSweep(ext))
    {
        return;
    }

    for (offset = 0; offset + 2 * sizeof(PVOID) <= 0x4000; offset += sizeof(PVOID))
    {
        PUCHAR here = ext + offset;
        PVOID first;
        PVOID second;
        UNICODE_STRING driverName;
        BOOLEAN isMouseClass;
        BOOLEAN isKeyboardClass;
        PVOID device = NULL;
        PVOID service = NULL;
        PVOID slot = NULL;

        if (!MmIsAddressValid(here) ||
            !MmIsAddressValid(here + 2 * sizeof(PVOID) - 1))
        {
            break;      /* end of the mapped part of the extension */
        }

        first = *(PVOID *)here;
        second = *(PVOID *)(here + sizeof(PVOID));

        if (ElanValidateService(first, second, &driverName, &isMouseClass,
                                &isKeyboardClass))
        {
            device = first;
            service = second;
            slot = here + sizeof(PVOID);
        }
        else if (ElanValidateService(second, first, &driverName, &isMouseClass,
                                     &isKeyboardClass))
        {
            device = second;
            service = first;
            slot = here;
        }

        if (device != NULL)
        {
            validated++;

            if (isKeyboardClass && g_KbdSlot == NULL)
            {
                g_KbdSlot = slot;
                g_KbdOriginal = service;
                DbgPrint("ELAN1200: KbdClass connect data in %s +0x%lx:"
                         " device %p, service %p\n", Who, offset, device, service);
            }

            if (isMouseClass && *BestDevice == NULL)
            {
                *BestDevice = device;
                *BestService = service;
                DbgPrint("ELAN1200: MouClass connect data in %s +0x%lx:"
                         " device %p, service %p\n",
                         Who, offset, device, service);
            }
            else if (!isMouseClass && !isKeyboardClass && *AltDevice == NULL &&
                     ElanLooksInputDriver(&driverName))
            {
                *AltDevice = device;
                *AltService = service;
                DbgPrint("ELAN1200: %wZ connect data in %s +0x%lx:"
                         " device %p, service %p\n",
                         &driverName, Who, offset, device, service);
            }
        }
    }

    DbgPrint("ELAN1200: swept %s up to 0x%lx, %ld pair(s) validated\n",
             Who, offset, validated);
}

static VOID
ElanSweepDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ const char *Who,
    _Inout_ PVOID *BestDevice,
    _Inout_ PVOID *BestService,
    _Inout_ PVOID *AltDevice,
    _Inout_ PVOID *AltService
    )
{
    if (DeviceObject == NULL || !ElanProbeRange(DeviceObject, sizeof(DEVICE_OBJECT)))
    {
        return;
    }
    ElanSweepExtension(DeviceObject->DeviceExtension, Who,
                       BestDevice, BestService, AltDevice, AltService);
}

/* Every device that belongs to a driver, walked through the driver's own
 * device list. This is how the port device is reached even when it is not
 * the bottom of PointerClass0's stack.
 */
static VOID
ElanSweepDriver(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ const char *Who,
    _Inout_ PVOID *BestDevice,
    _Inout_ PVOID *BestService,
    _Inout_ PVOID *AltDevice,
    _Inout_ PVOID *AltService
    )
{
    PDEVICE_OBJECT device;
    ULONG count = 0;

    if (!ElanProbeRange(DriverObject, sizeof(DRIVER_OBJECT)))
    {
        return;
    }

    device = DriverObject->DeviceObject;
    while (device != NULL && count < 16)
    {
        if (!ElanProbeRange(device, sizeof(DEVICE_OBJECT)))
        {
            break;
        }
        ElanSweepDevice(device, Who, BestDevice, BestService, AltDevice, AltService);
        device = device->NextDevice;
        count++;
    }

    if (ElanDriverNameIs(&DriverObject->DriverName, L"kbdclass"))
    {
        g_KbdDriver = DriverObject;
        g_KbdImageBase = DriverObject->DriverStart;
        g_KbdImageSize = DriverObject->DriverSize;
    }
    else if (ElanDriverNameIs(&DriverObject->DriverName, L"i8042prt"))
    {
        g_I8042Driver = DriverObject;
        g_I8042ImageBase = DriverObject->DriverStart;
        g_I8042ImageSize = DriverObject->DriverSize;
    }

    /* Only the drivers in the input path are worth a line each: the sweep
     * covers a hundred and fifteen of them and the rest are noise.
     */
    if (ElanLooksInputDriver(&DriverObject->DriverName))
    {
        DbgPrint("ELAN1200: %s is %wZ with %lu device(s)\n",
                 Who, &DriverObject->DriverName, count);
    }
    else
    {
        DbgPrint("ELAN1200: %s has %lu device(s)\n", Who, count);
    }
}

/* Walks \Driver and sweeps every device of every driver in the system.
 * The port that answered mouclass is not always reachable by walking down
 * from PointerClass0 - on this machine the bottom of that stack is a PnP
 * manager PDO - so the only honest answer is to look everywhere.
 */
/* --- M4 step two: the class service routine, identified by its image -------
 * There is no port driver on this laptop, so no CONNECT_DATA exists anywhere
 * to pick up (v34 swept 115 drivers and found nothing). The only remaining
 * way in is to call MouseClassServiceCallback ourselves, and mouclass.sys
 * does not export it.
 *
 * So it is taken from Microsoft's public symbols, where a function is stored
 * as an RVA inside one exact build of the image. The RVA is only ever used
 * when the loaded image matches the build it came from, down to the
 * timestamp and the size. A mismatch means the entry does not apply and
 * nothing is called.
 */
typedef struct _ELAN_MOUSECLASS_BUILD {
    ULONG TimeDateStamp;
    ULONG SizeOfImage;
    ULONG ServiceRva;
} ELAN_MOUSECLASS_BUILD;

static const ELAN_MOUSECLASS_BUILD g_MouseClassBuilds[] = {
    /* TimeDateStamp, SizeOfImage, RVA of MouseClassServiceCallback.
     * Filled in from the identity this driver reports and the matching
     * public symbols. Until then there is no entry and nothing is called.
     */
    /* Windows 7 SP1 x64, the build this laptop runs (reported by v35):
     * image 6.1.7601, timestamp 0x4a5bc116, size 0xf000, pdb guid
     * 99914d35-0273-4f94-9aa3-f7971a52095f age 1, taken from Microsoft's
     * public symbols. MouseClassServiceCallback sits at .text + 0x1858.
     */
    { 0x4A5BC116, 0xF000, 0x2858 },
    { 0, 0, 0 }
};

/* Every keypress ends up here, because this pointer is where KbdClass says
 * where its service lives. The time is noted and the call goes on untouched:
 * nothing is filtered, nothing is delayed.
 */
static VOID
ElanKeyboardService(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PVOID InputDataStart,
    _In_ PVOID InputDataEnd,
    _In_ PULONG InputDataConsumed
    )
{
    typedef VOID (*ELAN_KBD_SERVICE)(PDEVICE_OBJECT, PVOID, PVOID, PULONG);
    ELAN_KBD_SERVICE original = (ELAN_KBD_SERVICE)g_KbdOriginal;

    InterlockedExchange(&g_LastKeyTick,
                        (LONG)(KeQueryInterruptTime() / 10000));

    if (original != NULL)
    {
        original(DeviceObject, InputDataStart, InputDataEnd, InputDataConsumed);
    }
}

/* The first sweep wants a pair where the device belongs to the same driver as
 * the service, which is what found the mouse's connect data. The keyboard's
 * is stored the other way round: the port device with a pointer into
 * kbdclass, so that rule never matches and the typing guard stayed off (v44
 * and v45 both logged "no KbdClass service found"). This pass accepts either
 * shape, as long as the device is one of the two input drivers and the
 * pointer lands inside kbdclass's own image.
 */
static BOOLEAN
ElanIsKbdService(
    _In_ PVOID Candidate
    )
{
    if (g_KbdImageBase == NULL || g_KbdImageSize == 0)
    {
        return FALSE;
    }
    return (ULONG_PTR)Candidate > (ULONG_PTR)g_KbdImageBase &&
           (ULONG_PTR)Candidate < (ULONG_PTR)g_KbdImageBase + g_KbdImageSize;
}

static BOOLEAN
ElanIsInputStackDevice(
    _In_ PVOID Candidate
    )
{
    PDEVICE_OBJECT device = (PDEVICE_OBJECT)Candidate;
    PDRIVER_OBJECT driver;

    if (!ElanProbeRange(Candidate, sizeof(DEVICE_OBJECT)))
    {
        return FALSE;
    }
    if (device->Type != IO_TYPE_DEVICE || device->Size != sizeof(DEVICE_OBJECT))
    {
        return FALSE;
    }

    driver = device->DriverObject;
    if (!ElanProbeRange(driver, sizeof(DRIVER_OBJECT)) || driver->Type != IO_TYPE_DRIVER)
    {
        return FALSE;
    }

    return (BOOLEAN)((PVOID)driver->DriverStart == g_KbdImageBase ||
                     (PVOID)driver->DriverStart == g_I8042ImageBase);
}

static VOID
ElanScanExtensionForKeyboard(
    _In_ PVOID Extension,
    _In_ const char *Who
    )
{
    PUCHAR ext = (PUCHAR)Extension;
    ULONG offset;

    if (ext == NULL)
    {
        return;
    }

    for (offset = 0; offset + 2 * sizeof(PVOID) <= 0x4000; offset += sizeof(PVOID))
    {
        PUCHAR here = ext + offset;
        PVOID first;
        PVOID second;

        if (g_KbdSlot != NULL)
        {
            return;
        }
        if (!MmIsAddressValid(here) ||
            !MmIsAddressValid(here + 2 * sizeof(PVOID) - 1))
        {
            break;
        }

        first = *(PVOID *)here;
        second = *(PVOID *)(here + sizeof(PVOID));

        if (ElanIsInputStackDevice(first) && ElanIsKbdService(second))
        {
            g_KbdSlot = here + sizeof(PVOID);
            g_KbdOriginal = second;
            DbgPrint("ELAN1200: keyboard service in %s +0x%lx: device %p, service %p\n",
                     Who, offset, first, second);
            return;
        }
        if (ElanIsInputStackDevice(second) && ElanIsKbdService(first))
        {
            g_KbdSlot = here;
            g_KbdOriginal = first;
            DbgPrint("ELAN1200: keyboard service in %s +0x%lx: device %p, service %p\n",
                     Who, offset, second, first);
            return;
        }
    }
}

static VOID
ElanScanDriverForKeyboard(
    _In_ PDRIVER_OBJECT Driver,
    _In_ const char *Who
    )
{
    PDEVICE_OBJECT device;
    ULONG count = 0;

    if (Driver == NULL || !ElanProbeRange(Driver, sizeof(DRIVER_OBJECT)))
    {
        return;
    }

    for (device = Driver->DeviceObject; device != NULL && count < 16;
         device = device->NextDevice)
    {
        if (!ElanProbeRange(device, sizeof(DEVICE_OBJECT)))
        {
            break;
        }
        ElanScanExtensionForKeyboard(device->DeviceExtension, Who);

        if (device->AttachedDevice != NULL &&
            ElanProbeRange(device->AttachedDevice, sizeof(DEVICE_OBJECT)))
        {
            ElanScanExtensionForKeyboard(device->AttachedDevice->DeviceExtension, Who);
        }
        count++;
    }
}

static VOID
ElanInstallKeyboardHook(
    VOID
    );
static VOID
ElanInstallKeyboardHook(
    VOID
    )
{
    if (g_KbdSlot == NULL || g_KbdOriginal == NULL)
    {
        DbgPrint("ELAN1200: no KbdClass service found, the typing guard is off\n");
        return;
    }

    if (*(PVOID *)g_KbdSlot != g_KbdOriginal)
    {
        DbgPrint("ELAN1200: the keyboard slot holds something else, left alone\n");
        return;
    }

    *((PVOID *)g_KbdSlot) = (PVOID)ElanKeyboardService;
    DbgPrint("ELAN1200: watching the keyboard, service %p -> %p\n",
             g_KbdOriginal, ElanKeyboardService);
}

static VOID
ElanRemoveKeyboardHook(
    VOID
    )
{
    if (g_KbdSlot == NULL)
    {
        return;
    }

    /* Put the original back only if ours is still there: if anything else
     * changed the slot, it is not ours to undo.
     */
    if (*(PVOID *)g_KbdSlot == (PVOID)ElanKeyboardService)
    {
        *((PVOID *)g_KbdSlot) = g_KbdOriginal;
        DbgPrint("ELAN1200: keyboard service put back\n");
    }
    else
    {
        DbgPrint("ELAN1200: keyboard slot changed by someone else, not touching\n");
    }

    g_KbdSlot = NULL;
}

/* The mouse class service is found by its RVA in this build, so the sweep
 * that walks every driver never runs on this machine. The keyboard still has
 * to be found the hard way, once, and only if there is no slot yet.
 */
static VOID
ElanFindKeyboardClass(
    VOID
    )
{
    PVOID bestDevice = NULL;
    PVOID bestService = NULL;
    PVOID altDevice = NULL;
    PVOID altService = NULL;

    if (g_KbdSlot != NULL)
    {
        return;
    }

    DbgPrint("ELAN1200: --- looking for the keyboard service ---\n");
    ElanSweepSystem(&bestDevice, &bestService, &altDevice, &altService);

    if (g_KbdSlot == NULL)
    {
        DbgPrint("ELAN1200: --- second pass over the ps/2 stacks ---\n");
        ElanScanDriverForKeyboard(g_I8042Driver, "i8042prt");
        ElanScanDriverForKeyboard(g_KbdDriver, "kbdclass");
    }

    ElanInstallKeyboardHook();
}

static VOID
ElanReportMouseClassImage(
    _In_ PDEVICE_OBJECT ClassDevice,
    _Inout_ PELAN1200_DEVICE Device
    )
{
    PDRIVER_OBJECT driver;
    PUCHAR base;
    PIMAGE_DOS_HEADER dos;
    PIMAGE_NT_HEADERS64 nt;
    PIMAGE_DATA_DIRECTORY exportDirectory;
    ULONG i;

    if (ClassDevice == NULL || !ElanProbeRange(ClassDevice, sizeof(DEVICE_OBJECT)))
    {
        return;
    }

    driver = ClassDevice->DriverObject;
    if (driver == NULL || driver->DriverStart == NULL || driver->DriverSize == 0)
    {
        DbgPrint("ELAN1200: the class driver reports no image\n");
        return;
    }

    base = (PUCHAR)driver->DriverStart;
    if (!ElanProbeRange(base, 0x200))
    {
        DbgPrint("ELAN1200: class image headers are not readable\n");
        return;
    }

    dos = (PIMAGE_DOS_HEADER)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    {
        DbgPrint("ELAN1200: class image has no DOS header\n");
        return;
    }

    nt = (PIMAGE_NT_HEADERS64)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
    {
        DbgPrint("ELAN1200: class image is not a PE32+\n");
        return;
    }

    DbgPrint("ELAN1200: class image at %p, size 0x%lx, timestamp 0x%08lx,"
             " checksum 0x%lx, %u section(s)\n",
             base, nt->OptionalHeader.SizeOfImage,
             nt->FileHeader.TimeDateStamp,
             nt->OptionalHeader.CheckSum,
             nt->FileHeader.NumberOfSections);

    for (i = 0; i < nt->FileHeader.NumberOfSections && i < 8; i++)
    {
        PIMAGE_SECTION_HEADER section =
            IMAGE_FIRST_SECTION(nt) + i;

        if (!ElanProbeRange(section, sizeof(IMAGE_SECTION_HEADER)))
        {
            break;
        }
        DbgPrint("ELAN1200:   section %.8s base 0x%lx size 0x%lx\n",
                 section->Name,
                 section->VirtualAddress,
                 section->Misc.VirtualSize);
    }

    /* The debug directory carries the CodeView record, and that record holds
     * the exact identity of the matching PDB: its name, its GUID and its age.
     * With those three the public symbol file can be fetched by anybody, and
     * the RVA of a private routine can be read out of it.
     */
    if (nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG].VirtualAddress != 0)
    {
        PIMAGE_DEBUG_DIRECTORY debug = (PIMAGE_DEBUG_DIRECTORY)
            (base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG].VirtualAddress);
        ULONG count = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG].Size /
                      sizeof(IMAGE_DEBUG_DIRECTORY);

        for (i = 0; i < count && i < 8; i++)
        {
            PUCHAR record;

            if (!ElanProbeRange(&debug[i], sizeof(IMAGE_DEBUG_DIRECTORY)))
            {
                break;
            }
            if (debug[i].Type != IMAGE_DEBUG_TYPE_CODEVIEW)
            {
                continue;
            }

            record = base + debug[i].AddressOfRawData;
            if (!ElanProbeRange(record, 32))
            {
                continue;
            }

            if (record[0] == 'R' && record[1] == 'S' && record[2] == 'D' && record[3] == 'S')
            {
                ULONG *guid = (ULONG *)(record + 4);
                ULONG age = *(ULONG *)(record + 20);

                DbgPrint("ELAN1200: pdb %s guid %08lx%08lx%08lx%08lx age %lu\n",
                         (char *)(record + 24), guid[0], guid[1], guid[2], guid[3], age);
            }
            else
            {
                DbgPrint("ELAN1200: debug record is not RSDS (%.4s)\n", record);
            }
        }
    }

    exportDirectory = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (exportDirectory->VirtualAddress != 0 &&
        ElanProbeRange(base + exportDirectory->VirtualAddress,
                       sizeof(IMAGE_EXPORT_DIRECTORY)))
    {
        PIMAGE_EXPORT_DIRECTORY exports =
            (PIMAGE_EXPORT_DIRECTORY)(base + exportDirectory->VirtualAddress);
        DbgPrint("ELAN1200: class image exports %lu name(s)\n",
                 exports->NumberOfNames);
    }
    else
    {
        DbgPrint("ELAN1200: class image has no exports at all\n");
    }

    /* Is this build one we have symbols for? */
    for (i = 0; i < sizeof(g_MouseClassBuilds) / sizeof(g_MouseClassBuilds[0]); i++)
    {
        if (g_MouseClassBuilds[i].TimeDateStamp == 0)
        {
            break;
        }
        if (g_MouseClassBuilds[i].TimeDateStamp == nt->FileHeader.TimeDateStamp &&
            g_MouseClassBuilds[i].SizeOfImage == nt->OptionalHeader.SizeOfImage)
        {
            UCHAR prologue = base[g_MouseClassBuilds[i].ServiceRva];

            /* 0xCC is padding between functions and 0x00 is not code. If the
             * first byte looks like either, the RVA does not point at a
             * function here and nothing gets called.
             */
            if (prologue == 0xCC || prologue == 0x00)
            {
                DbgPrint("ELAN1200: service RVA 0x%lx starts with 0x%02x, refused\n",
                         g_MouseClassBuilds[i].ServiceRva, prologue);
                return;
            }

            Device->ClassDeviceObject = ClassDevice;
            Device->ClassService = base + g_MouseClassBuilds[i].ServiceRva;
            Device->MouseConnected = TRUE;
            Device->ClassServiceRva = g_MouseClassBuilds[i].ServiceRva;
            DbgPrint("ELAN1200: build matches, class service at %p (rva 0x%lx)\n",
                     Device->ClassService, Device->ClassServiceRva);
            return;
        }
    }

    DbgPrint("ELAN1200: no symbol entry for this build yet, nothing called\n");
}

static VOID
ElanSweepSystem(
    _Inout_ PVOID *BestDevice,
    _Inout_ PVOID *BestService,
    _Inout_ PVOID *AltDevice,
    _Inout_ PVOID *AltService
    )
{
    UNICODE_STRING typeName;
    UNICODE_STRING directoryName;
    POBJECT_TYPE *objectTypePointer;
    POBJECT_TYPE driverType;
    OBJECT_ATTRIBUTES attributes;
    HANDLE directory = NULL;
    UCHAR buffer[512];
    PELAN_DIRECTORY_INFORMATION entry = (PELAN_DIRECTORY_INFORMATION)buffer;
    ULONG context = 0;
    ULONG returned;
    ULONG drivers = 0;
    WCHAR fullName[128];
    UNICODE_STRING full;
    NTSTATUS status;

    RtlInitUnicodeString(&typeName, L"IoDriverObjectType");
    objectTypePointer = (POBJECT_TYPE *)MmGetSystemRoutineAddress(&typeName);
    if (objectTypePointer == NULL || *objectTypePointer == NULL)
    {
        DbgPrint("ELAN1200: IoDriverObjectType not found, no system sweep\n");
        return;
    }
    driverType = *objectTypePointer;

    RtlInitUnicodeString(&directoryName, L"\\Driver");
    InitializeObjectAttributes(&attributes, &directoryName,
                               OBJ_CASE_INSENSITIVE, NULL, NULL);

    status = ZwOpenDirectoryObject(&directory, ELAN_DIRECTORY_QUERY, &attributes);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: cannot open \\Driver 0x%08lx, no system sweep\n", status);
        return;
    }

    full.Buffer = fullName;
    full.MaximumLength = sizeof(fullName);

    for (;;)
    {
        PDRIVER_OBJECT driver;

        status = ZwQueryDirectoryObject(directory, buffer, sizeof(buffer),
                                        TRUE, FALSE, &context, &returned);
        if (!NT_SUCCESS(status))
        {
            break;      /* STATUS_NO_MORE_ENTRIES, or the end of the road */
        }

        if (entry->Name.Buffer == NULL || entry->Name.Length == 0 ||
            entry->Name.Length > 120)
        {
            continue;
        }

        RtlCopyMemory(&fullName[8], entry->Name.Buffer, entry->Name.Length);
        RtlCopyMemory(fullName, L"\\Driver\\", 16);
        full.Length = (USHORT)(entry->Name.Length + 16);

        status = ObReferenceObjectByName(&full, OBJ_CASE_INSENSITIVE, NULL, 0,
                                         driverType, KernelMode, NULL,
                                         (PVOID *)&driver);
        if (!NT_SUCCESS(status))
        {
            continue;
        }

        if (ElanProbeRange(driver, sizeof(DRIVER_OBJECT)) &&
            driver->Type == IO_TYPE_DRIVER)
        {
            drivers++;
            ElanSweepDriver(driver, "a system driver",
                            BestDevice, BestService, AltDevice, AltService);
        }

        ObDereferenceObject(driver);

        if (*BestDevice != NULL)
        {
            break;      /* found the real thing, no need to keep looking */
        }
    }

    ZwClose(directory);
    DbgPrint("ELAN1200: system sweep looked at %lu drivers\n", drivers);
}

static NTSTATUS
ElanConnectMouseClass(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    UNICODE_STRING name;
    PFILE_OBJECT fileObject = NULL;
    PDEVICE_OBJECT classDevice = NULL;
    PDEVICE_OBJECT baseDevice;
    PDEVICE_OBJECT up;
    PVOID bestDevice = NULL;
    PVOID bestService = NULL;
    PVOID altDevice = NULL;
    PVOID altService = NULL;
    UNICODE_STRING foundName;
    NTSTATUS status;

    RtlInitUnicodeString(&name, L"\\Device\\PointerClass0");

    status = IoGetDeviceObjectPointer(&name, FILE_READ_DATA,
                                      &fileObject, &classDevice);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: no PointerClass0 0x%08lx\n", status);
        return status;
    }

    baseDevice = IoGetDeviceAttachmentBaseRef(classDevice);
    if (baseDevice == NULL)
    {
        baseDevice = classDevice;
    }

    ElanReportMouseClassImage(classDevice, Device);
    if (Device->MouseConnected)
    {
        g_MouseClassFileObject = fileObject;
        return STATUS_SUCCESS;
    }

    DbgPrint("ELAN1200: class device %p (%wZ), base device %p (%wZ)\n",
             classDevice, &classDevice->DriverObject->DriverName,
             baseDevice, &baseDevice->DriverObject->DriverName);

    /* The class device, anything filtering above it, and the bottom of the
     * stack. Then every device of both drivers, in case the port device is a
     * sibling and not the base.
     */
    ElanSweepDevice(classDevice, "the class device",
                    &bestDevice, &bestService, &altDevice, &altService);

    for (up = classDevice->AttachedDevice;
         up != NULL && ElanProbeRange(up, sizeof(DEVICE_OBJECT));
         up = up->AttachedDevice)
    {
        ElanSweepDevice(up, "a filter above the class",
                        &bestDevice, &bestService, &altDevice, &altService);
    }

    ElanSweepDevice(baseDevice, "the base device",
                    &bestDevice, &bestService, &altDevice, &altService);

    ElanSweepDriver(classDevice->DriverObject, "the class driver",
                    &bestDevice, &bestService, &altDevice, &altService);

    /* The port that answered mouclass is somewhere below it, and the bottom
     * of this stack is a PnP manager PDO, so walking down does not reach it.
     * Sweep everything instead.
     */
    if (bestDevice == NULL)
    {
        ElanSweepSystem(&bestDevice, &bestService, &altDevice, &altService);
    }

    if (baseDevice != classDevice)
    {
        ObDereferenceObject(baseDevice);
    }

    if (bestDevice == NULL && altDevice != NULL)
    {
        bestDevice = altDevice;
        bestService = altService;
        DbgPrint("ELAN1200: no MouClass pair, using another driver's service\n");
    }

    if (bestDevice == NULL)
    {
        DbgPrint("ELAN1200: no connect data anywhere, the pointer stays still\n");
        ObDereferenceObject(fileObject);
        return STATUS_NOT_FOUND;
    }

    Device->ClassDeviceObject = (PDEVICE_OBJECT)bestDevice;
    Device->ClassService = bestService;
    Device->MouseConnected = TRUE;
    g_MouseClassFileObject = fileObject;    /* released at unload, not now */

    UNREFERENCED_PARAMETER(foundName);
    DbgPrint("ELAN1200: mouse class ready: device %p, service %p\n",
             bestDevice, bestService);
    return STATUS_SUCCESS;
}

#define ELAN_SCROLL_NOTCH   60      /* pad units per wheel notch */
#define ELAN_RECOVER_AFTER  50      /* reads in a row that mean "dead" */
/* v57: three failures in a row are enough to stop reading. A hundred reads a
 * second of a block that is not answering gets nobody anywhere; the log 37 has
 * seven thousand of them and not one useful line.
 */
#define ELAN_READ_FAIL_STOP 3
#define ELAN_VERSION        "v66"   /* this string has to show up in the log */

/* --- output queue ---------------------------------------------------------
 * v37 sent a click as down and up in the same call, and a scroll as several
 * notches in the same call. Firefox and Task Manager take that; Explorer
 * does not, because it needs to see a press, breathe, and see a release.
 * One queued action leaves per poll tick.
 */
static VOID
ElanQueueAction(
    _Inout_ PELAN1200_DEVICE Device,
    LONG DeltaX,
    LONG DeltaY,
    USHORT Buttons,
    LONG Extra
    )
{
    if (Device->ActionCount >= 8)
    {
        return;         /* drop rather than flood a class queue */
    }

    Device->ActionDx[Device->ActionCount] = DeltaX;
    Device->ActionDy[Device->ActionCount] = DeltaY;
    Device->ActionButtons[Device->ActionCount] = Buttons;
    Device->ActionData[Device->ActionCount] = Extra;
    Device->ActionCount++;
}

static VOID
ElanFlushOneAction(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    ULONG i;

    if (Device->ActionCount == 0)
    {
        return;
    }

    ElanInjectMouseEx(Device, Device->ActionDx[0], Device->ActionDy[0],
                      Device->ActionButtons[0], Device->ActionData[0]);

    for (i = 1; i < Device->ActionCount; i++)
    {
        Device->ActionDx[i - 1] = Device->ActionDx[i];
        Device->ActionDy[i - 1] = Device->ActionDy[i];
        Device->ActionButtons[i - 1] = Device->ActionButtons[i];
        Device->ActionData[i - 1] = Device->ActionData[i];
    }
    Device->ActionCount--;
}

/* Pointer gain, in percent, read from
 * HKLM\SYSTEM\CurrentControlSet\Services\elan1200\Parameters\Sensitivity
 * so it can be tuned without rebuilding the driver.
 */
/* Reads both settings. Called from a passive worker, never from the DPC:
 * registry access is not allowed at DISPATCH_LEVEL.
 */
static BOOLEAN
ElanReadDword(
    _In_ PCWSTR Name,
    _Inout_ PULONG Value
    )
{
    RTL_QUERY_REGISTRY_TABLE table[2];
    ULONG value = *Value;

    RtlZeroMemory(table, sizeof(table));
    table[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    table[0].Name = (PWSTR)Name;
    table[0].EntryContext = &value;
    table[0].DefaultType = REG_DWORD;
    table[0].DefaultData = &value;
    table[0].DefaultLength = sizeof(ULONG);

    if (!NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES,
                                           L"elan1200\\Parameters",
                                           table, NULL, NULL)))
    {
        return FALSE;
    }

    *Value = value;
    return TRUE;
}

/* Re-read at passive level, so changing the registry takes effect on its own
 * within a couple of seconds.
 */
static VOID
ElanRefreshSettings(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ BOOLEAN Announce
    )
{
    ULONG value;

    value = Device->Sensitivity;
    if (ElanReadDword(L"Sensitivity", &value) && value >= 5 && value <= 400)
    {
        if (value != Device->Sensitivity && Announce)
        {
            DbgPrint("ELAN1200: sensitivity %lu -> %lu percent\n",
                     Device->Sensitivity, value);
        }
        Device->Sensitivity = value;
    }

    value = Device->NaturalScroll;
    if (ElanReadDword(L"NaturalScroll", &value))
    {
        ULONG natural = (value != 0);

        if (natural != Device->NaturalScroll && Announce)
        {
            DbgPrint("ELAN1200: natural scrolling %s -> %s\n",
                     Device->NaturalScroll ? "on" : "off",
                     natural ? "on" : "off");
        }
        Device->NaturalScroll = natural;
    }

    value = Device->RightZone;
    if (ElanReadDword(L"RightZone", &value) && value >= 40 && value <= 100)
    {
        if (value != Device->RightZone && Announce)
        {
            DbgPrint("ELAN1200: right click zone %lu -> %lu percent\n",
                     Device->RightZone, value);
        }
        Device->RightZone = value;
    }

    value = Device->DragWindowMs;
    if (ElanReadDword(L"DragWindowMs", &value) && value >= 100 && value <= 1500)
    {
        if (value != Device->DragWindowMs && Announce)
        {
            DbgPrint("ELAN1200: grab window %lu -> %lu ms\n",
                     Device->DragWindowMs, value);
        }
        Device->DragWindowMs = value;
    }

    value = Device->DragStartMove;
    if (ElanReadDword(L"DragStartMove", &value) && value >= 10 && value <= 600)
    {
        if (value != Device->DragStartMove && Announce)
        {
            DbgPrint("ELAN1200: grab distance %lu -> %lu units\n",
                     Device->DragStartMove, value);
        }
        Device->DragStartMove = value;
    }

    value = Device->MaxStep;
    if (ElanReadDword(L"MaxStep", &value) && value >= 20 && value <= 4000)
    {
        if (value != Device->MaxStep && Announce)
        {
            DbgPrint("ELAN1200: top speed %lu -> %lu units per report\n",
                     Device->MaxStep, value);
        }
        Device->MaxStep = value;
    }

    value = Device->Diagnose;
    if (ElanReadDword(L"Diagnose", &value) && value <= 1)
    {
        Device->Diagnose = value;
    }

    value = Device->ButtonSlop;
    if (ElanReadDword(L"ButtonSlop", &value) && value <= 600)
    {
        if (value != Device->ButtonSlop && Announce)
        {
            DbgPrint("ELAN1200: button slop %lu -> %lu units\n",
                     Device->ButtonSlop, value);
        }
        Device->ButtonSlop = value;
    }

    value = Device->PalmHoldMs;
    if (ElanReadDword(L"PalmHoldMs", &value) && value <= 5000)
    {
        if (value != Device->PalmHoldMs && Announce)
        {
            DbgPrint("ELAN1200: palm latch %lu -> %lu ms\n",
                     Device->PalmHoldMs, value);
        }
        Device->PalmHoldMs = value;
    }

    value = Device->PalmBreak;
    if (ElanReadDword(L"PalmBreak", &value) && value >= 40 && value <= 2000)
    {
        if (value != Device->PalmBreak && Announce)
        {
            DbgPrint("ELAN1200: palm break %lu -> %lu units\n",
                     Device->PalmBreak, value);
        }
        Device->PalmBreak = value;
    }

    value = Device->TopGuard;
    if (ElanReadDword(L"TopGuard", &value) && value <= 60)
    {
        if (value != Device->TopGuard && Announce)
        {
            DbgPrint("ELAN1200: top band %lu -> %lu%% (0 = off)\n",
                     Device->TopGuard, value);
        }
        Device->TopGuard = value;
    }

    value = Device->PairSpread;
    if (ElanReadDword(L"PairSpread", &value) && value >= 5 && value <= 100)
    {
        if (value != Device->PairSpread && Announce)
        {
            DbgPrint("ELAN1200: pair spread %lu -> %lu%% of the width\n",
                     Device->PairSpread, value);
        }
        Device->PairSpread = value;
    }

    value = Device->ResumeRestart;
    if (ElanReadDword(L"ResumeRestart", &value) && value <= 1)
    {
        if (value != Device->ResumeRestart && Announce)
        {
            DbgPrint("ELAN1200: resume restart %lu -> %lu (1 = ask PnP to"
                     " restart the controller after a bad resume)\n",
                     Device->ResumeRestart, value);
        }
        Device->ResumeRestart = value;
    }

    value = Device->DoubleTapMs;
    if (ElanReadDword(L"DoubleTapMs", &value) && value >= 100 && value <= 1500)
    {
        if (value != Device->DoubleTapMs && Announce)
        {
            DbgPrint("ELAN1200: double tap window %lu -> %lu ms\n",
                     Device->DoubleTapMs, value);
        }
        Device->DoubleTapMs = value;
    }

    value = Device->DoubleTapArea;
    if (ElanReadDword(L"DoubleTapArea", &value) && value >= 20 && value <= 2000)
    {
        if (value != Device->DoubleTapArea && Announce)
        {
            DbgPrint("ELAN1200: double tap area %lu -> %lu units\n",
                     Device->DoubleTapArea, value);
        }
        Device->DoubleTapArea = value;
    }

    value = Device->PalmSize;
    if (ElanReadDword(L"PalmSize", &value) && value <= 300)
    {
        if (value != Device->PalmSize && Announce)
        {
            DbgPrint("ELAN1200: palm size %lu -> %lu (0 = off)\n",
                     Device->PalmSize, value);
        }
        Device->PalmSize = value;
    }

    value = Device->Smooth;
    if (ElanReadDword(L"Smooth", &value) && value <= 90)
    {
        if (value != Device->Smooth && Announce)
        {
            DbgPrint("ELAN1200: smoothing %lu -> %lu percent\n",
                     Device->Smooth, value);
        }
        Device->Smooth = value;
    }

    value = Device->ButtonBand;
    if (ElanReadDword(L"ButtonBand", &value) && value >= 50 && value <= 100)
    {
        if (value != Device->ButtonBand && Announce)
        {
            DbgPrint("ELAN1200: button band from %lu -> %lu percent\n",
                     Device->ButtonBand, value);
        }
        Device->ButtonBand = value;
    }

    value = Device->TapMaxMs;
    if (ElanReadDword(L"TapMaxMs", &value) && value >= 60 && value <= 1000)
    {
        if (value != Device->TapMaxMs && Announce)
        {
            DbgPrint("ELAN1200: tap window up to %lu -> %lu ms\n",
                     Device->TapMaxMs, value);
        }
        Device->TapMaxMs = value;
    }

    value = Device->TapMinMs;
    if (ElanReadDword(L"TapMinMs", &value) && value <= 200)
    {
        if (value != Device->TapMinMs && Announce)
        {
            DbgPrint("ELAN1200: tap window from %lu -> %lu ms\n",
                     Device->TapMinMs, value);
        }
        Device->TapMinMs = value;
    }

    value = Device->TapMaxMove;
    if (ElanReadDword(L"TapMaxMove", &value) && value >= 5 && value <= 300)
    {
        if (value != Device->TapMaxMove && Announce)
        {
            DbgPrint("ELAN1200: tap tolerance %lu -> %lu units\n",
                     Device->TapMaxMove, value);
        }
        Device->TapMaxMove = value;
    }

    value = Device->TypingGuardMs;
    if (ElanReadDword(L"TypingGuardMs", &value) && value <= 2000)
    {
        if (value != Device->TypingGuardMs && Announce)
        {
            DbgPrint("ELAN1200: typing guard %lu -> %lu ms\n",
                     Device->TypingGuardMs, value);
        }
        Device->TypingGuardMs = value;
    }

    value = Device->InertiaOn;
    if (ElanReadDword(L"Inertia", &value))
    {
        ULONG on = (value != 0);

        if (on != Device->InertiaOn && Announce)
        {
            DbgPrint("ELAN1200: scroll inertia %s -> %s\n",
                     Device->InertiaOn ? "on" : "off", on ? "on" : "off");
        }
        Device->InertiaOn = on;
        if (!on)
        {
            Device->InertiaNotches = 0;
        }
    }

    value = Device->TapHoldMs;
    if (ElanReadDword(L"TapHoldMs", &value) && value <= 400)
    {
        if (value != Device->TapHoldMs && Announce)
        {
            DbgPrint("ELAN1200: tap hold %lu -> %lu ms\n",
                     Device->TapHoldMs, value);
        }
        Device->TapHoldMs = value;
    }

    if (Announce && Device->ConfigReads == 0)
    {
        DbgPrint("ELAN1200: settings in force: sensitivity %lu, smooth %lu, natural %lu,"
                 " right zone %lu, tap %lu..%lu ms / %lu units, tap hold %lu ms,"
                 " typing %lu ms, inertia %lu\n",
                 Device->Sensitivity, Device->Smooth, Device->NaturalScroll,
                 Device->RightZone,
                 Device->TapMinMs, Device->TapMaxMs, Device->TapMaxMove,
                 Device->TapHoldMs, Device->TypingGuardMs, Device->InertiaOn);
        DbgPrint("ELAN1200: pair spread %lu%% of the width, resume restart %lu\n",
                 Device->PairSpread, Device->ResumeRestart);
    }

    InterlockedIncrement(&Device->ConfigReads);
}

/* Re-reads the settings every two seconds from a system thread.
 *
 * v40 used a work item for this and freed it with IoFreeWorkItem in the stop
 * path without knowing whether it was queued or running. Stopping the driver
 * with the work item in flight is a bugcheck, and that is what took the
 * machine down. A thread can be stopped and waited for, so it cannot outlive
 * the device.
 */
static VOID
ElanConfigThread(
    _In_ PVOID Context
    )
{
    PELAN1200_DEVICE device = (PELAN1200_DEVICE)Context;
    LARGE_INTEGER timeout;

    for (;;)
    {
        timeout.QuadPart = -20000000LL;     /* two seconds */

        KeWaitForSingleObject(&device->ConfigEvent, Executive, KernelMode,
                              FALSE, &timeout);

        if (device->ConfigStop)
        {
            break;
        }
        if (device->NeedsBringUp)
        {
            ElanTryBringUp(device);
        }
        else if ((device->RecoverRequested || device->PollHold) &&
                 device->Started)
        {
            ElanRecover(device);
        }
        else if (device->Started && device->ModeFixTries < 20)
        {
            /* v55: the pad is talking, but not in touchpad mode. Two seconds
             * without a single 0x04 while other reports do arrive means it is
             * answering as a mouse, so put it back in touchpad mode. This is
             * the path that would have saved the machine in the log 34
             * without a restart.
             */
            ULONG now = (ULONG)(KeQueryInterruptTime() / 10000);

            /* v66: and only when the pad really is sending mouse reports. A
             * pad that says nothing at all is not a pad in mouse mode, and
             * rewriting the mode there only interrupts a stream that works.
             */
            if (device->LastOtherMs != 0 &&
                device->LastReportId == ELAN_REPORT_MOUSE &&
                (now - device->LastOtherMs) < 3000 &&
                (device->LastTouchMs == 0 || (now - device->LastTouchMs) > 2000))
            {
                device->ModeFixTries++;
                DbgPrint("ELAN1200: the pad is answering as a mouse, not as a"
                         " touchpad: writing the mode again (%lu of 20)\n",
                         device->ModeFixTries);

                if (device->ModeFixTries == 1)
                {
                    ElanDumpReportDescriptor(device);
                }

                ElanEnterTouchpadMode(device, device->ModeFixTries);
                device->LastOtherMs = 0;
                device->LastTouchMs = now;
            }
        }

        if (device->Started)
        {
            ElanRefreshSettings(device, TRUE);
        }
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* v57: the last thing that can be tried from here.
 *
 * The log 37 is blunt about what a resume leaves behind: every register of the
 * LPSS block reads zero, the PCI function still answers in config space, and
 * no amount of D3hot cycling brings the block back. A block like that is not
 * powered, and nothing in this driver can power it: on this machine no driver
 * claims 8086:9d61, so when the machine wakes up nobody sends it a D0 and the
 * ACPI power resource behind it stays off.
 *
 * What does bring such a device back is what Device Manager does when a device
 * is disabled and enabled again: the device is thrown away and started from
 * scratch. There is no supported call for that from outside the stack, but
 * PnP will re-evaluate a device when it is told its state is invalid, and for
 * a fresh start of the function that is a power-on. The PDO is found by
 * asking the PCI driver for its device objects and matching the address.
 *
 * It is one call, it returns at once, and ResumeRestart=0 in the registry
 * turns it off.
 */
static BOOLEAN
ElanRestartControllerDevice(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    UNICODE_STRING name;
    PDRIVER_OBJECT pciDriver = NULL;
    PDEVICE_OBJECT *list = NULL;
    ULONG needed = 0;
    ULONG count = 0;
    ULONG i;
    ULONG wanted;
    BOOLEAN done = FALSE;
    NTSTATUS status;

    wanted = (((ULONG)Device->PciDevFn >> 3) << 8) | ((ULONG)Device->PciDevFn & 7);

    RtlInitUnicodeString(&name, L"\\Driver\\pci");
    status = ObReferenceObjectByName(&name, OBJ_CASE_INSENSITIVE, NULL, 0,
                                     *IoDriverObjectType, KernelMode, NULL,
                                     (PVOID *)&pciDriver);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: restart: no \\Driver\\pci 0x%08lx\n", status);
        return FALSE;
    }

    /* v62: this call is SUPPOSED to fail - it is asked how much room the list
     * needs and answers STATUS_INFO_LENGTH_MISMATCH. Treating that as an error
     * is why nothing ever happened here: the restart was never even tried in
     * the logs 39, 41 and 42, which is where the whole idea of waking the
     * block from inside the driver went missing.
     */
    /* v63: this WDK does not answer the sizing call with INFO_LENGTH_MISMATCH,
     * it answers STATUS_BUFFER_TOO_SMALL (0xC0000023) - that is what the log 43
     * printed, "cannot list the pci devices 0xc0000023, 25 needed". Both are
     * "tell me how much room you want", so both are accepted, and the list is
     * sized again if it grew between the two calls.
     */
    status = IoEnumerateDeviceObjectList(pciDriver, NULL, 0, &needed);
    if (status == STATUS_INFO_LENGTH_MISMATCH ||
        status == STATUS_BUFFER_TOO_SMALL)
    {
        status = STATUS_SUCCESS;
    }

    if (!NT_SUCCESS(status) || needed == 0)
    {
        DbgPrint("ELAN1200: restart: cannot list the pci devices 0x%08lx,"
                 " %lu needed\n", status, needed);
        ObDereferenceObject(pciDriver);
        return FALSE;
    }

    for (i = 0; i < 4 && list == NULL && needed > 0; i++)
    {
        list = (PDEVICE_OBJECT *)ExAllocatePoolWithTag(NonPagedPool,
                                                       needed * sizeof(PDEVICE_OBJECT),
                                                       ELAN1200_TAG);
        if (list == NULL)
        {
            break;
        }

        count = 0;
        status = IoEnumerateDeviceObjectList(pciDriver, list,
                                             needed * sizeof(PDEVICE_OBJECT),
                                             &count);
        if (NT_SUCCESS(status))
        {
            break;
        }

        ExFreePoolWithTag(list, ELAN1200_TAG);
        list = NULL;

        if (status != STATUS_BUFFER_TOO_SMALL)
        {
            break;
        }

        needed = count + 8;
    }

    if (list == NULL)
    {
        DbgPrint("ELAN1200: restart: the pci device list will not fit"
                 " 0x%08lx\n", status);
        ObDereferenceObject(pciDriver);
        return FALSE;
    }

    DbgPrint("ELAN1200: restart: pci has %lu device objects, looking for %04lx\n",
             count, wanted);

    for (i = 0; i < count; i++)
    {
        ULONG address = 0;
        ULONG length = 0;

        if (!NT_SUCCESS(IoGetDeviceProperty(list[i], DevicePropertyAddress,
                                            sizeof(address), &address, &length)))
        {
            continue;
        }

        if ((address & 0xFFFF) != wanted)
        {
            if (done == FALSE)
            {
                /* only while nothing has matched: it is what we need to see if
                 * the address is not where we think it is
                 */
                DbgPrint("ELAN1200: restart: saw device %p at address %04lx\n",
                         list[i], address & 0xFFFF);
            }
            continue;
        }

        DbgPrint("ELAN1200: restart: telling PnP that device %p at %04lx is"
                 " not well, so it starts it again\n", list[i], address);
        IoInvalidateDeviceState(list[i]);
        done = TRUE;
    }

    for (i = 0; i < count; i++)
    {
        ObDereferenceObject(list[i]);
    }
    ExFreePoolWithTag(list, ELAN1200_TAG);
    ObDereferenceObject(pciDriver);

    DbgPrint("ELAN1200: restart: %s\n",
             done ? "asked, give it a second or two" : "no device matched");
    return done;
}

/* v53: bring the controller back from the dead.
 *
 * Runs at passive level, from the settings thread, because everything it does
 * sleeps: a PCI power cycle, an I2C reset, a pad power-on. The polling DPC is
 * stopped first so nothing touches the registers while they are unmapped and
 * mapped again.
 *
 * The order matters: the block itself first (PCI), then the mapping, then the
 * controller, then the pad. If the block does not answer at the PCI level
 * there is no point going further, and the log says so.
 */
static VOID
ElanRecover(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    NTSTATUS status;

    Device->RecoverRequested = FALSE;

    if (Device->RecoverTries >= 15)
    {
        if (Device->VerdictShown == 0)
        {
            Device->VerdictShown = 1;
            DbgPrint("ELAN1200: ============================================\n");
            DbgPrint("ELAN1200: el bloque I2C sigue apagado: sus registros leen 0\n");
            DbgPrint("ELAN1200: y ningun ciclo de PCI lo enciende. Windows no tiene\n");
            DbgPrint("ELAN1200: driver para 8086:9d61, asi que al reanudar nadie le\n");
            DbgPrint("ELAN1200: pide que se encienda. Un apagado completo lo arregla;\n");
            DbgPrint("ELAN1200: el driver arranca solo en cuanto el bloque contesta.\n");
            DbgPrint("ELAN1200: ============================================\n");
        }
        return;
    }
    Device->RecoverTries++;

    DbgPrint("ELAN1200: --- recovery attempt %lu (%ld reads failed) ---\n",
             Device->RecoverTries, Device->FailStreak);

    /* the DPC must not read the pad while the mapping changes */
    Device->Started = FALSE;
    KeCancelTimer(&Device->PollTimer);
    KeFlushQueuedDpcs();
    KeCancelTimer(&Device->PollTimer);

    /* v62: try the device restart here too, before the PCI cycle. This is the
     * path taken when the block dies in the middle of a session, which is what
     * happened at 776 seconds in the log 40.
     */
    if (Device->ResumeRestart != 0 && Device->RestartTries < 400)
    {
        Device->RestartTries++;

        if (ElanRestartControllerDevice(Device))
        {
            if (ElanFastWake(Device))
            {
                Device->RecoverTries = 0;
                return;
            }
        }
    }

    Device->WakeWaitMs = (Device->RecoverTries == 1) ? 3000 : 300;

    if (Device->RecoverTries == 1 || (Device->RecoverTries % 4) == 0)
    {
        status = ElanPciKick(Device->PciDevFn);
        if (!NT_SUCCESS(status))
        {
            DbgPrint("ELAN1200: recovery: the PCI block does not answer 0x%08lx\n",
                     status);
            goto restart_polling;
        }
    }
    else
    {
        DbgPrint("ELAN1200: recovery: no PCI cycle this time, just a look\n");
    }

    ElanUnmapController(Device);

    status = ElanMapController(Device);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: recovery: cannot map the controller 0x%08lx\n",
                 status);
        goto restart_polling;
    }

    status = ElanControllerInit(Device);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: recovery: the controller does not answer 0x%08lx,"
                 " the block has no power\n", status);
        goto restart_polling;
    }

    KeStallExecutionProcessor(50000);       /* the pad needs a moment */

    status = ElanProbeAddresses(Device);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: recovery: nobody answers on the bus 0x%08lx\n",
                 status);
        goto restart_polling;
    }

    status = ElanSendCommand(Device, HIDI2C_CMD_SET_POWER,
                             HIDI2C_TYPE_NONE, HIDI2C_POWER_ON);
    ElanDelayMs(60);

    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: recovery: the pad does not power on 0x%08lx\n",
                 status);
        goto restart_polling;
    }

    status = ElanEnterTouchpadMode(Device, 1);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: recovery: the pad does not take the mode 0x%08lx,"
                 " cleaning the bus and trying again\n", status);
        ElanBusRecovery(Device);
        goto restart_polling;
    }

    Device->FailStreak = 0;
    Device->ReadErrors = 0;
    Device->RecoverTries = 0;
    Device->RestartTries = 0;
    Device->VerdictShown = 0;
    DbgPrint("ELAN1200: recovered: the controller and the pad answer again\n");

    Device->PollHold = FALSE;
    Device->Started = TRUE;
    KeSetTimer(&Device->PollTimer,
               RtlConvertLongToLargeInteger(-10 * 1000 * 10),
               &Device->PollDpc);
    return;

restart_polling:

    /* v57: reading stays on hold, and every fourth attempt hands the device
     * back to PnP in the hope that a fresh start powers the block.
     */
    if (Device->ResumeRestart != 0 &&
        (Device->RecoverTries % 4) == 0 &&
        Device->RestartTries < 2)
    {
        Device->RestartTries++;
        ElanRestartControllerDevice(Device);
    }

    Device->Started = TRUE;     /* so the settings thread keeps trying */
}

/* v54: the hardware side of the bring-up, on its own, so it can be retried.
 *
 * Returns success only if the controller answers, someone is on the bus and
 * the pad takes power. It does not touch the mouse class, the settings thread
 * or the poll timer: those are set up once, whether or not the hardware is
 * there, so that "sc start" never fails with 1167 again and the driver can
 * keep knocking on a block that came back dead from sleep.
 */
static NTSTATUS
ElanHardwareBringUp(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ BOOLEAN FullKick
    )
{
    NTSTATUS status;

    /* v58: the PCI power cycle is the expensive part and the only thing here
     * that can freeze the machine for seconds when the platform has the block
     * switched off (log 38, 5.7 s between two lines of it). So it is done on
     * the first knock and then once every thirty; the rest of the time the
     * attempt is a config read, a mapping and a read of the controller id,
     * which costs nothing and cannot stall.
     */
    if (FullKick)
    {
        Device->WakeWaitMs = 3000;      /* the block may take seconds to wake */

        status = ElanPciKick(Device->PciDevFn);
        if (!NT_SUCCESS(status))
        {
            DbgPrint("ELAN1200: bring-up: the PCI block does not answer 0x%08lx\n",
                     status);
            return status;
        }
    }
    else
    {
        Device->WakeWaitMs = 200;       /* just a look, no waiting around */
    }

    ElanUnmapController(Device);

    status = ElanMapController(Device);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: bring-up: cannot map the controller 0x%08lx\n",
                 status);
        return status;
    }

    status = ElanControllerInit(Device);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: bring-up: the controller does not answer 0x%08lx\n",
                 status);
        return status;
    }

    KeStallExecutionProcessor(50000);

    status = ElanProbeAddresses(Device);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: bring-up: nobody answers on the bus 0x%08lx\n",
                 status);
        return status;
    }

    status = ElanSendCommand(Device, HIDI2C_CMD_SET_POWER,
                             HIDI2C_TYPE_NONE, HIDI2C_POWER_ON);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: bring-up: the pad does not power on 0x%08lx\n",
                 status);
        return status;
    }

    ElanDelayMs(60);

    return STATUS_SUCCESS;
}

/* The pad has to be told it is a touchpad. Idempotent: if it is already in
 * that mode nothing changes.
 */
static NTSTATUS
ElanPadToTouchpad(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    UCHAR mode[2];

    mode[0] = 0x03;
    mode[1] = 0x00;

    return ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x03, mode, 2, 0);
}

/* v56: there is more than one way to ask the pad to be a touchpad, and if the
 * first one does not take, the others are one line each. Step 1 is the full
 * sequence this driver has always written.
 */
static NTSTATUS
ElanEnterTouchpadMode(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ ULONG Step
    )
{
    UCHAR switches[2];
    UCHAR buttonType[2];
    UCHAR mode[2];
    NTSTATUS status;

    switches[0] = 0x03;
    switches[1] = 0x00;
    buttonType[0] = 0x00;
    buttonType[1] = 0x00;
    mode[0] = 0x03;
    mode[1] = 0x00;

    /* v64: every step is written down with its status and with whatever the
     * pad left in the data register, because in the log 44 the pad was alive
     * and answering - as a mouse - and the five retries of the old code turned
     * into nothing without a single number to look at.
     */
    switch (Step)
    {
    case 1:             /* switches, button type, mode: the full sequence */
        status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x05, switches, 2, 0);
        DbgPrint("ELAN1200: mode 1: switches 0x%08lx\n", status);
        ElanDelayMs(60);
        status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x07, buttonType, 2, 0);
        DbgPrint("ELAN1200: mode 1: button type 0x%08lx\n", status);
        ElanDelayMs(60);
        status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x03, mode, 2, 0);
        DbgPrint("ELAN1200: mode 1: mode 0x%08lx\n", status);
        break;

    case 2:             /* the mode on its own */
        status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x03, mode, 2, 0);
        DbgPrint("ELAN1200: mode 2: mode alone 0x%08lx\n", status);
        break;

    case 3:             /* switches and mode, no button type */
        status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x05, switches, 2, 0);
        DbgPrint("ELAN1200: mode 3: switches 0x%08lx\n", status);
        ElanDelayMs(80);
        status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x03, mode, 2, 0);
        DbgPrint("ELAN1200: mode 3: mode 0x%08lx\n", status);
        break;

    default:            /* cold: power cycle the pad, then the mode */
        status = ElanSendCommand(Device, HIDI2C_CMD_SET_POWER, HIDI2C_TYPE_NONE,
                                 HIDI2C_POWER_SLEEP);
        DbgPrint("ELAN1200: mode %lu: power off 0x%08lx\n", Step, status);
        ElanDelayMs(300);
        status = ElanSendCommand(Device, HIDI2C_CMD_SET_POWER, HIDI2C_TYPE_NONE,
                                 HIDI2C_POWER_ON);
        DbgPrint("ELAN1200: mode %lu: power on 0x%08lx\n", Step, status);
        ElanDelayMs(400);           /* v64: the pad is slower than we were */
        status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x03, mode, 2, 0);
        DbgPrint("ELAN1200: mode %lu: mode 0x%08lx\n", Step, status);
        break;
    }

    ElanReadCommandResponse(Device, "  what the pad left in the data register");

    ElanDelayMs(120);
    return status;
}

/* v56: if the pad keeps answering with another report id, the report
 * descriptor says what that report means. 356 bytes, in lines of 32, once.
 */
static VOID
ElanDumpReportDescriptor(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    ULONG length = Device->ReportDescLength;
    UCHAR *buffer;
    ULONG offset;
    ULONG i;
    char line[3 * 32 + 1];
    static const char hex[] = "0123456789abcdef";

    if (length == 0 || length > 512)
    {
        length = 256;
    }

    buffer = (UCHAR *)ExAllocatePoolWithTag(NonPagedPool, length, ELAN1200_TAG);
    if (buffer == NULL)
    {
        return;
    }

    RtlZeroMemory(buffer, length);

    DbgPrint("ELAN1200: --- report descriptor, %lu bytes, so a report that is"
             " not 0x04 can be understood ---\n", length);

    if (NT_SUCCESS(ElanReadRegister(Device, ELAN_REPORT_DESC_REG, buffer, length)))
    {
        for (offset = 0; offset < length; offset += 32)
        {
            ULONG n = length - offset;

            if (n > 32)
            {
                n = 32;
            }

            for (i = 0; i < n; i++)
            {
                line[i * 3 + 0] = hex[buffer[offset + i] >> 4];
                line[i * 3 + 1] = hex[buffer[offset + i] & 0xF];
                line[i * 3 + 2] = ' ';
            }
            line[3 * n - 1] = 0;

            DbgPrint("ELAN1200:   %04lx: %s\n", offset, line);
        }
    }
    else
    {
        DbgPrint("ELAN1200:   cannot read it back\n");
    }

    ExFreePoolWithTag(buffer, ELAN1200_TAG);
}

/* v59: the defaults used to be set inside ElanBringUp, which only runs when
 * the pad answers on the very first try. The log 39 shows what that costs:
 *
 *     settings in force: sensitivity 0, smooth 0, natural 0, right zone 0,
 *     tap 0..0 ms / 0 units ...
 *
 * On a machine where the block came back later, the driver would have been
 * moving the pointer by dx * 0 and clamping every step to zero: the pad would
 * work and the pointer would still not move, which is the same symptom we
 * have been chasing for ten versions.
 */
static VOID
ElanSetDefaults(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    Device->NaturalScroll = 1;
    Device->Sensitivity = 65;
    Device->Smooth = 40;
    Device->MaxStep = 400;
    Device->ButtonSlop = 60;
    Device->Diagnose = 0;
    Device->PalmHoldMs = 1200;
    Device->PalmBreak = 300;
    Device->DragWindowMs = 450;     /* ELAN_DRAG_WINDOW_MS, see below */
    Device->DragStartMove = 110;    /* ELAN_DRAG_START_MOVE */
    Device->TopGuard = 15;
    Device->DoubleTapMs = 600;
    Device->DoubleTapArea = 300;
    Device->PalmSize = 110;
    Device->RightZone = 50;
    Device->ButtonBand = 85;
    Device->TapHoldMs = 150;
    Device->TapMinMs = 45;
    Device->TapMaxMs = 320;
    Device->TapMaxMove = 55;
    Device->TypingGuardMs = 200;
    Device->InertiaOn = 1;
    Device->PairSpread = 50;
    if (Device->ResumeRestart == 0)
    {
        Device->ResumeRestart = 1;
    }
}

static VOID
ElanStartPolling(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    if (!Device->TimersReady)
    {
        KeInitializeTimer(&Device->PollTimer);
        KeInitializeDpc(&Device->PollDpc, ElanPollDpc, Device);
        Device->TimersReady = TRUE;
    }

    if (!Device->PollingMode)
    {
        DbgPrint("ELAN1200: polling every 10 ms (controller mode)\n");
        Device->PollingMode = TRUE;
        KeSetTimer(&Device->PollTimer,
                   RtlConvertLongToLargeInteger(-10 * 1000 * 10),
                   &Device->PollDpc);
    }
}

/* v54: keep trying to bring the hardware up from the settings thread, which
 * runs at passive level. Two minutes of attempts every two seconds and then
 * one line saying it has stopped, because there is no point hammering a block
 * that is not coming back without a power cycle.
 */
/* v62: right after asking PnP to start the device again, the block is awake
 * for a very short while. In the log 39 it was alive at 39.591 - the HID
 * descriptor came back - and dead at 39.726. A hundred and thirty-five
 * milliseconds, and the driver of that day spent them printing and reading a
 * descriptor before it even tried to write the touchpad mode.
 *
 * So here there is no printing worth the time and no descriptor: map, wait for
 * the controller id, and the very first thing that goes out on the bus is the
 * mode. If it goes in, polling starts at once, because it is the polling that
 * keeps the block up - the log 40 held it for 766 seconds doing exactly that.
 */
static BOOLEAN
ElanFastWake(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    ULONG waited = 0;
    NTSTATUS status;

    ElanUnmapController(Device);

    status = ElanMapController(Device);
    if (!NT_SUCCESS(status))
    {
        return FALSE;
    }

    /* three seconds, because PnP does the restart in its own time: the window
     * that matters is the one after it, and it is only a few milliseconds wide
     */
    while (waited < 3000)
    {
        if (ElanControllerAnswers(Device))
        {
            break;
        }
        ElanDelayMs(5);
        waited += 5;
    }

    if (!ElanControllerAnswers(Device))
    {
        DbgPrint("ELAN1200: fast: the controller never answered in %lu ms\n",
                 waited);
        return FALSE;
    }

    DbgPrint("ELAN1200: fast: the controller answered after %lu ms, writing"
             " the mode at once\n", waited);

    status = ElanEnterTouchpadMode(Device, 1);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: fast: the mode did not go in 0x%08lx\n", status);
        return FALSE;
    }

    Device->NeedsBringUp = FALSE;
    Device->BringUpTries = 0;
    Device->FailStreak = 0;
    Device->ReadErrors = 0;
    Device->PollHold = FALSE;
    Device->Started = TRUE;
    ElanStartPolling(Device);

    DbgPrint("ELAN1200: ============================================\n");
    DbgPrint("ELAN1200: el bloque volvio y el panel acepto el modo.\n");
    DbgPrint("ELAN1200: polling every 10 ms (controller mode)\n");
    DbgPrint("ELAN1200: ============================================\n");
    return TRUE;
}

static VOID
ElanTryBringUp(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    NTSTATUS status;
    BOOLEAN kick;
    ULONG tries;

    if (Device->BringUpTries >= 900)
    {
        if (Device->BringUpVerdict == 0)
        {
            Device->BringUpVerdict = 1;
            DbgPrint("ELAN1200: ============================================\n");
            DbgPrint("ELAN1200: media hora llamando y el bloque no contesta.\n");
            DbgPrint("ELAN1200: Sigue sin alimentacion: Windows no tiene driver\n");
            DbgPrint("ELAN1200: para 8086:9d61 y nadie lo enciende al reanudar.\n");
            DbgPrint("ELAN1200: Prueba a deshabilitar y habilitar el dispositivo\n");
            DbgPrint("ELAN1200: 8086:9D61 en el Administrador de dispositivos.\n");
            DbgPrint("ELAN1200: ============================================\n");
        }
        return;
    }

    Device->BringUpTries++;

    /* v58: the PCI cycle on the first knock and then once every thirty. The
     * other twenty-nine are a look at the controller id, which is free. And
     * the whole thing now runs for half an hour instead of two minutes,
     * because in the log 38 the block came back on its own after 55 seconds
     * and this driver had already stopped knocking.
     */
    kick = (BOOLEAN)(Device->BringUpTries == 1 ||
                     (Device->BringUpTries % 30) == 0);

    if (kick || (Device->BringUpTries % 30) == 1)
    {
        DbgPrint("ELAN1200: --- hardware attempt %lu%s ---\n",
                 Device->BringUpTries,
                 kick ? ", full PCI cycle" : ", knocking only");
    }

    /* v62: the device restart is the only thing that has ever woken this
     * block, and it is now tried every third knock, each one followed at once
     * by the fast wake. Three knocks are six seconds, which is what a person
     * does by hand in the Device Manager.
     */
    if (Device->ResumeRestart != 0 &&
        (Device->BringUpTries % 3) == 1 &&
        Device->RestartTries < 400)
    {
        Device->RestartTries++;

        if (ElanRestartControllerDevice(Device))
        {
            if (ElanFastWake(Device))
            {
                return;
            }
        }
    }

    status = ElanHardwareBringUp(Device, kick);
    if (!NT_SUCCESS(status))
    {
        return;
    }

    status = ElanEnterTouchpadMode(Device, 1);

    /* v58/v59: the write that timed out in the logs leaves the controller
     * with a full FIFO, and the block itself needs a moment after power-on.
     * Clean the bus and try twice more before calling the pad absent.
     */
    for (tries = 0; !NT_SUCCESS(status) && tries < 2; tries++)
    {
        DbgPrint("ELAN1200: touchpad mode -> 0x%08lx, cleaning the bus and"
                 " trying again\n", status);
        ElanBusRecovery(Device);
        ElanDelayMs(20);
        status = ElanEnterTouchpadMode(Device, 1);
    }

    DbgPrint("ELAN1200: touchpad mode -> 0x%08lx\n", status);

    if (!NT_SUCCESS(status))
    {
        /* v58: this is the lie that v54 told. "Hardware is up, mode write
         * refused" and then a poll loop that had nothing to read: the pad
         * never took the mode, so the hardware is NOT up. Clean the bus and
         * keep knocking.
         */
        DbgPrint("ELAN1200: the block answers but the pad does not take the"
                 " mode: not up yet\n");
        return;
    }

    Device->NeedsBringUp = FALSE;
    Device->BringUpTries = 0;
    Device->FailStreak = 0;
    Device->ReadErrors = 0;
    Device->PollHold = FALSE;
    Device->Started = TRUE;
    ElanStartPolling(Device);

    DbgPrint("ELAN1200: hardware is up: touchpad mode set\n");
}

static NTSTATUS
ElanStartConfigThread(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    HANDLE handle = NULL;
    NTSTATUS status;

    KeInitializeEvent(&Device->ConfigEvent, NotificationEvent, FALSE);
    Device->ConfigStop = FALSE;
    Device->ConfigThread = NULL;

    status = PsCreateSystemThread(&handle, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                  ElanConfigThread, Device);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: no config thread 0x%08lx, settings need a restart\n",
                 status);
        return status;
    }

    status = ObReferenceObjectByHandle(handle, THREAD_ALL_ACCESS, NULL,
                                       KernelMode,
                                       (PVOID *)&Device->ConfigThread, NULL);
    ZwClose(handle);

    if (!NT_SUCCESS(status))
    {
        Device->ConfigThread = NULL;
        return status;
    }
    return STATUS_SUCCESS;
}

static VOID
ElanStopConfigThread(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    if (Device->ConfigThread == NULL)
    {
        return;
    }

    Device->ConfigStop = TRUE;
    KeSetEvent(&Device->ConfigEvent, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(Device->ConfigThread, Executive, KernelMode,
                          FALSE, NULL);
    ObDereferenceObject(Device->ConfigThread);
    Device->ConfigThread = NULL;
}

/* Natural scrolling: the content follows the fingers, so a finger moving up
 * pushes the page up, which is a wheel notch downwards. Windows calls that
 * inverted, everybody else calls it natural; it is 1 by default here.
 */
VOID
ElanInjectMouseEx(
    _Inout_ PELAN1200_DEVICE Device,
    LONG DeltaX,
    LONG DeltaY,
    USHORT Buttons,
    LONG Extra
    )
{
    MOUSE_INPUT_DATA data;
    PDEVICE_OBJECT classDevice = Device->ClassDeviceObject;
    ULONG consumed = 0;

    if (!Device->MouseConnected || Device->ClassService == NULL ||
        classDevice == NULL)
    {
        return;
    }

    RtlZeroMemory(&data, sizeof(data));
    data.UnitId = 0;
    data.Flags = MOUSE_MOVE_RELATIVE;
    data.ButtonFlags = Buttons;
    data.ButtonData = (ULONG)Extra;      /* wheel delta lives here */
    data.LastX = DeltaX;
    data.LastY = DeltaY;

    /* The class service wants DISPATCH_LEVEL, which is where the poll DPC
     * already runs, so there is nothing to raise.
     */
    ((VOID (*)(PDEVICE_OBJECT, PMOUSE_INPUT_DATA, PMOUSE_INPUT_DATA, PULONG))
     Device->ClassService)(classDevice, &data, &data + 1, &consumed);

    if (InterlockedIncrement(&Device->Injected) == 1)
    {
        DbgPrint("ELAN1200: first injection accepted: dx %ld dy %ld buttons 0x%04x\n",
                 DeltaX, DeltaY, Buttons);
    }
}

VOID
ElanInjectMouse(
    _Inout_ PELAN1200_DEVICE Device,
    LONG DeltaX,
    LONG DeltaY,
    USHORT Buttons
    )
{
    ElanInjectMouseEx(Device, DeltaX, DeltaY, Buttons, 0);
}

/* buffer[11] is the Button usage of the touchpad report. It sat at zero in
 * every frame captured so far, which is exactly what a byte that is waiting
 * for a physical click looks like.
 */
/* The right physical button showed 0x03 three times in the v37 session and
 * never once in the v38 session, so it reports only under some conditions.
 * Every change, and every frame that arrives with a button held, is dumped
 * until we know what those conditions are.
 */
static VOID
ElanDumpFrame(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ const UCHAR *Frame
    )
{
    if (Device->ButtonFrameDumps >= 60)
    {
        return;
    }
    Device->ButtonFrameDumps++;

    DbgPrint("ELAN1200: button frame %02x %02x %02x %02x %02x %02x %02x %02x"
             " %02x %02x %02x %02x %02x %02x %02x %02x\n",
             Frame[0], Frame[1], Frame[2], Frame[3], Frame[4], Frame[5],
             Frame[6], Frame[7], Frame[8], Frame[9], Frame[10], Frame[11],
             Frame[12], Frame[13], Frame[14], Frame[15]);
}

#define ELAN_PAD_WIDTH          3200
#define ELAN_PAD_HEIGHT         2198
#define ELAN_CONTACT_STALE_MS   120     /* no frame for this long = finger gone */
/* The real taps in the logs run 55 to 132 ms and move under thirty pad
 * units, and the ones that were thrown away sat just outside the old window:
 * a slow tap of 297 ms and 55 units. So the window opens upwards, and closes
 * downwards instead, because the accidental ones are brushes of two or three
 * frames. All three are in the registry, see TapMinMs.
 */
#define ELAN_TAP_SETTLE_MS      200     /* no tap right after a wheel notch */
/* v49: a second tap only becomes a grab if it moves soon enough and far
 * enough. v48 asked for 25 units (0.8 mm) and let the candidate wait for ever,
 * so a second click held down for a second and then twitched by a millimetre
 * still turned into a drag. The original Asus driver asks 1.5 mm and 450 ms,
 * and both are registry values now.
 */
#define ELAN_DRAG_START_MOVE    110     /* 3.5 mm: a soft click slides 1,5 */
#define ELAN_DRAG_WINDOW_MS     450

/* TRUE while somebody is typing: the pad is ignored for a moment after the
 * last key, so a thumb brushing the surface between two words does nothing.
 */
static BOOLEAN
ElanTypingRecently(
    _In_ PELAN1200_DEVICE Device,
    _In_ ULONG Now
    )
{
    LONG last;

    if (Device->TypingGuardMs == 0)
    {
        return FALSE;
    }

    last = InterlockedCompareExchange(&g_LastKeyTick, 0, 0);
    if (last == 0)
    {
        return FALSE;
    }

    return (ULONG)(Now - (ULONG)last) < Device->TypingGuardMs;
}

static BOOLEAN
ElanContactLive(
    _In_ PELAN1200_DEVICE Device,
    _In_ ULONG Index,
    _In_ ULONG Now
    );

static VOID
ElanHandleButtons(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ UCHAR Buttons,
    _In_ const UCHAR *Frame
    )
{
    BOOLEAN pressed = (BOOLEAN)((Buttons & 0x01) != 0);
    BOOLEAN right = (BOOLEAN)((Buttons & 0x02) != 0);
    BOOLEAN wasPressed = (BOOLEAN)((Device->HeldButtons & 0x01) != 0);
    BOOLEAN wasRight = (BOOLEAN)((Device->HeldButtons & 0x02) != 0);

    if (Buttons != Device->HeldButtons)
    {
        Device->SlopX = 0;          /* a new press starts its own slop */
        Device->SlopY = 0;
        Device->SlopPassed = FALSE;

        DbgPrint("ELAN1200: physical buttons 0x%02x -> 0x%02x (tip %s)\n",
                 Device->HeldButtons, Buttons,
                 (Frame[3] & 0x02) ? "down" : "up");
        ElanDumpFrame(Device, Frame);
    }
    else if (Buttons != 0 && (Device->ReportCount % 40) == 0)
    {
        ElanDumpFrame(Device, Frame);      /* held: what is the pad saying? */
    }

    if (Buttons == Device->HeldButtons)
    {
        return;
    }

    /* Bit 0 says a button is down, bit 1 would say it is the one on the
     * right, but this pad has a single switch under the whole surface and
     * never sets that bit. The zone decides instead, which is what every
     * clickpad does in software: press on the right and it is a right click.
     */
    if (pressed && !wasPressed)
    {
        ULONG now = (ULONG)(KeQueryInterruptTime() / 10000);
        LONG x = -1;
        LONG y = -1;
        UCHAR kind = right ? 1 : 0;

        if (!right && Device->RightZone < 100)
        {
            if (ElanContactLive(Device, 0, now))
            {
                x = Device->ContactsX[0];
                y = Device->ContactsY[0];
            }
            if (ElanContactLive(Device, 1, now) &&
                (x < 0 || Device->ContactsMs[1] >= Device->ContactsMs[0]))
            {
                x = Device->ContactsX[1];
                y = Device->ContactsY[1];
            }

            /* The pad has its button areas drawn on it: the bottom strip,
             * split in the middle. A press up in the surface is a left click
             * wherever it lands, which is what the drawing says.
             */
            if (x >= 0 &&
                (Device->ButtonBand >= 100 ||
                 ((ULONG)y * 100) / ELAN_PAD_HEIGHT >= Device->ButtonBand) &&
                ((ULONG)x * 100) / ELAN_PAD_WIDTH >= Device->RightZone)
            {
                kind = 1;
            }
        }

        Device->HeldKind = kind;
        Device->InertiaNotches = 0;
        Device->RemX = 0;
        Device->RemY = 0;
        Device->LastTapMs = 0;
        Device->PendingTap = FALSE;
        Device->DragCandidate = FALSE;
        Device->FingerDown = FALSE;

        DbgPrint("ELAN1200: physical press at %ld,%ld of %d,%d -> %s click\n",
                 x, y, ELAN_PAD_WIDTH, ELAN_PAD_HEIGHT,
                 kind ? "right" : "left");

        ElanQueueAction(Device, 0, 0,
                        kind ? MOUSE_RIGHT_BUTTON_DOWN : MOUSE_LEFT_BUTTON_DOWN, 0);
    }
    else if (!pressed && wasPressed)
    {
        ElanQueueAction(Device, 0, 0,
                        Device->HeldKind ? MOUSE_RIGHT_BUTTON_UP : MOUSE_LEFT_BUTTON_UP, 0);
        Device->HeldKind = 0;
    }
    else if (pressed && wasPressed && right != wasRight)
    {
        if (wasRight)
        {
            ElanQueueAction(Device, 0, 0, MOUSE_RIGHT_BUTTON_UP, 0);
            ElanQueueAction(Device, 0, 0, MOUSE_LEFT_BUTTON_DOWN, 0);
        }
        else
        {
            ElanQueueAction(Device, 0, 0, MOUSE_LEFT_BUTTON_UP, 0);
            ElanQueueAction(Device, 0, 0, MOUSE_RIGHT_BUTTON_DOWN, 0);
        }
    }

    Device->HeldButtons = Buttons;
}

/* Turns the touch reports into pointer movement, scrolling and clicks.
 *
 * The pad sends one frame per contact, each with its own contact id in the
 * top nibble of the flags byte, so one finger and two fingers look the same
 * in any single frame. A gesture therefore only exists as the state of both
 * contacts seen together.
 */
/* A contact only exists while its frames keep coming. The pad does not always
 * send a last frame with the tip up: it just stops talking about that contact.
 * Trusting the last frame instead of the clock left a phantom second finger
 * behind, which kept the drag button held after the finger was long gone.
 */
static BOOLEAN
ElanContactLive(
    _In_ PELAN1200_DEVICE Device,
    _In_ ULONG Index,
    _In_ ULONG Now
    )
{
    if (!Device->ContactsSeen[Index] || !Device->ContactsTip[Index])
    {
        return FALSE;
    }
    return (ULONG)(Now - Device->ContactsMs[Index]) < ELAN_CONTACT_STALE_MS;
}

/* v57: how far apart the two fingers may sit and still be a pair.
 *
 * The rule is half the width of the pad, in any direction, so the two
 * contacts are compared by the straight line between them: squares, added,
 * compared with the square of the limit. Nothing is squared that does not fit
 * in a LONG, and there is no square root to take.
 */
static LONG
ElanPairLimit2(
    _In_ PELAN1200_DEVICE Device
    )
{
    ULONG percent = Device->PairSpread;
    LONG limit;

    if (percent < 5 || percent > 100)
    {
        percent = 50;
    }

    limit = (LONG)(((LONG)ELAN_PAD_WIDTH * (LONG)percent) / 100);
    return limit * limit;
}

static BOOLEAN
ElanPairWiderThanHalf(
    _In_ PELAN1200_DEVICE Device
    )
{
    LONG dx = Device->ContactsX[0] - Device->ContactsX[1];
    LONG dy = Device->ContactsY[0] - Device->ContactsY[1];

    return (BOOLEAN)((dx * dx + dy * dy) >= ElanPairLimit2(Device));
}

/* The finger that was there first owns the pad. With two contacts it is the
 * one that landed earlier; with only one live it is that one.
 */
static LONG
ElanOldestLive(
    _In_ PELAN1200_DEVICE Device,
    _In_ ULONG Now
    )
{
    BOOLEAN live0 = ElanContactLive(Device, 0, Now);
    BOOLEAN live1 = ElanContactLive(Device, 1, Now);

    if (live0 && live1)
    {
        return (Device->ContactsDownMs[0] <= Device->ContactsDownMs[1]) ? 0 : 1;
    }
    if (live0)
    {
        return 0;
    }
    if (live1)
    {
        return 1;
    }
    return 0;
}

/* Only the finger that owns the pad counts: no second finger, whatever it
 * does, may start a scroll, a click or a drag.
 */
static VOID
ElanGiveUpToFirstFinger(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ ULONG Now,
    _In_ PCSTR Why
    )
{
    Device->ExtraIgnored = TRUE;
    Device->PrimaryContact = ElanOldestLive(Device, Now);
    Device->TwoFinger = FALSE;
    Device->TwoFingerWheeled = FALSE;
    Device->ScrollAccum = 0;
    Device->InertiaNotches = 0;

    DbgPrint("ELAN1200: %s: from here only finger %ld counts, the others stay"
             " silent until they have all lifted\n",
             Why, Device->PrimaryContact + 1);
}

static VOID
ElanQueueClick(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    ElanQueueAction(Device, 0, 0, MOUSE_LEFT_BUTTON_DOWN, 0);
    ElanQueueAction(Device, 0, 0, MOUSE_LEFT_BUTTON_UP, 0);
    InterlockedIncrement(&Device->Clicks);
}

/* The click from a tap is held back for TapHoldMs. A tap that turns into a
 * grab must not reach Windows as a click: two of those in a row are a double
 * click, and a double click on a title bar maximises the window before the
 * drag has even started. With the click still in hand we can simply drop it.
 */
static VOID
ElanServicePendingTap(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ ULONG Now
    )
{
    if (!Device->PendingTap)
    {
        return;
    }
    if (Device->TapHoldMs != 0 &&
        (ULONG)(Now - Device->PendingTapMs) < Device->TapHoldMs)
    {
        return;
    }

    Device->PendingTap = FALSE;
    ElanQueueClick(Device);
}

/* Applies the gain and the per report clamp, then moves the pointer.
 *
 * Two things made the cursor feel nervous even at half gain. One: the pad
 * quantises, so at half gain every other step of one unit vanished and the
 * rest arrived in jerks - the leftover is kept in a remainder now, so the
 * motion is proportional. Two: while the finger rests the pad still reports
 * a unit or two of noise, a hundred times a second, and that is a cursor
 * trembling under the finger. Steps of one or two units are held in the
 * remainder instead of being sent, so slow real movement still arrives but
 * the tremor does not.
 */
static VOID
ElanMovePointer(
    _Inout_ PELAN1200_DEVICE Device,
    LONG DeltaX,
    LONG DeltaY
    )
{
    LONG outX;
    LONG outY;

    if (DeltaX > 2 || DeltaX < -2 || DeltaY > 2 || DeltaY < -2)
    {
        Device->RemX += DeltaX * (LONG)Device->Sensitivity;
        Device->RemY += DeltaY * (LONG)Device->Sensitivity;
    }

    outX = Device->RemX / 100;
    outY = Device->RemY / 100;
    Device->RemX -= outX * 100;
    Device->RemY -= outY * 100;

    if (outX == 0 && outY == 0)
    {
        return;
    }

    /* v50: this clamp was the speed limit nobody had measured. The pad
     * reports about seventy times a second, so capping a step at 48 units
     * capped the finger at 3500 units/s: 115 mm/s, a third of the speed a
     * normal swipe reaches. Everything faster arrived clipped, which is
     * exactly what "the pointer goes slower than it should" feels like.
     */
    if (outX >  (LONG)Device->MaxStep) outX =  (LONG)Device->MaxStep;
    if (outX < -(LONG)Device->MaxStep) outX = -(LONG)Device->MaxStep;
    if (outY >  (LONG)Device->MaxStep) outY =  (LONG)Device->MaxStep;
    if (outY < -(LONG)Device->MaxStep) outY = -(LONG)Device->MaxStep;

    /* A touchpad is not a mouse: it reports a hundred times a second and the
     * finger never moves in a straight line, so the raw steps read as a
     * twitchy pointer even when the gain is low. A precision touchpad in
     * Windows 10 is smooth for exactly this reason: the position is filtered
     * before it is turned into a move. This is that filter, an exponential
     * average of the step, held in sixteenths of a pixel so nothing is lost.
     */
    if (Device->Smooth != 0)
    {
        LONG alpha = (LONG)(100 - (Device->Smooth > 90 ? 90 : Device->Smooth));

        Device->FiltX += ((outX * 16) - Device->FiltX) * alpha / 100;
        Device->FiltY += ((outY * 16) - Device->FiltY) * alpha / 100;
        outX = Device->FiltX / 16;
        outY = Device->FiltY / 16;
    }

    /* While a single finger is down and no button is held, the travel is also
     * remembered. If the contact turns out to be a tap the pointer is put
     * back where it was, so a click never lands a few pixels away from where
     * it was aimed. That is the "too sensitive when clicking" feeling.
     */
    if (Device->FingerDown && !Device->Dragging && Device->HeldButtons == 0)
    {
        Device->TapAccX += outX;
        Device->TapAccY += outY;
    }

    ElanInjectMouse(Device, outX, outY, 0);
}

/* A flick of two fingers keeps the page moving for a moment, one notch at a
 * time, each one a little later than the last until it stops.
 */
static VOID
ElanServiceInertia(
    _Inout_ PELAN1200_DEVICE Device
    )
{
    if (Device->InertiaNotches == 0)
    {
        return;
    }

    if (++Device->InertiaCount < Device->InertiaGap)
    {
        return;
    }

    Device->InertiaCount = 0;
    ElanQueueAction(Device, 0, 0, MOUSE_WHEEL, Device->InertiaSign * 120);
    InterlockedIncrement(&Device->WheelNotches);
    Device->InertiaNotches--;
    Device->InertiaGap++;
}

/* Turns the touch reports into pointer movement, scrolling and clicks.
 *
 * The pad sends one frame per contact, each with its own contact id in the
 * top nibble of the flags byte, so one finger and two fingers look the same
 * in any single frame. A gesture therefore only exists as the state of both
 * contacts seen together.
 */
static VOID
ElanHandleTouch(
    _Inout_ PELAN1200_DEVICE Device,
    _In_ UCHAR Flags,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ const UCHAR *Frame
    )
{
    BOOLEAN tip = (BOOLEAN)((Flags & 0x02) != 0);
    ULONG contact = (ULONG)(Flags >> 4);
    ULONG now;
    LONG dx;
    LONG dy;
    LONG ax;
    LONG ay;
    LONG prevX;
    LONG prevY;
    BOOLEAN hadContact;
    BOOLEAN buttonsHeld;
    BOOLEAN both;
    BOOLEAN live0;
    BOOLEAN live1;
    BOOLEAN liveOther;

    now = (ULONG)(KeQueryInterruptTime() / 10000);   /* milliseconds */

    /* v57: a third finger never takes part in anything, however close it is,
     * and it ends whatever the first two were doing. From that moment the pad
     * belongs to the finger that was there first: the rest are ignored until
     * they have all lifted, and then they are new fingers again.
     */
    if (contact > 1)
    {
        if (!Device->ExtraIgnored)
        {
            ElanGiveUpToFirstFinger(Device, now, "a third finger");
        }
        return;
    }

    /* Bytes twelve and thirteen of the report look like the width and height
     * of the contact: a fingertip sits around 15 to 50, and the values grow
     * at the edges. A palm is a much bigger shape, so this is the only thing
     * the pad tells us that can tell a palm from a finger.
     */
    if (Frame != NULL)
    {
        Device->ContactWidth = Frame[12];
        Device->ContactHeight = Frame[13];
        if (Frame[12] > Device->ContactMaxSize)
        {
            Device->ContactMaxSize = Frame[12];
        }
        if (Frame[13] > Device->ContactMaxSize)
        {
            Device->ContactMaxSize = Frame[13];
        }
    }

    if (Device->PalmSize != 0)
    {
        if (tip && !Device->PalmSeen &&
            (Device->ContactWidth >= Device->PalmSize ||
             Device->ContactHeight >= Device->PalmSize))
        {
            Device->PalmSeen = TRUE;
            Device->PalmMs = now;
            Device->PalmMove = 0;
            DbgPrint("ELAN1200: contact of %lu by %lu, too big to be a finger,"
                     " ignored until it lifts\n",
                     Device->ContactWidth, Device->ContactHeight);
        }

        if (Device->PalmSeen)
        {
            Device->PalmMs = now;   /* the latch lives as long as the palm is read */
            if (!tip)
            {
                Device->PalmSeen = FALSE;
                Device->ContactMaxSize = 0;
            }
            return;     /* a palm does not move the pointer and does not click */
        }

        /* v51: the same palm reads 116 to 153 tall in some frames and as a
         * normal finger in others, and in the log 31 those appearances are up
         * to 1.8 seconds apart. Ignoring one contact was a coin toss; the
         * latch now outlives the last palm-sized frame by PalmHoldMs.
         *
         * A pad that is off for a second after the hand lifts would be worse
         * than the palm, so a finger that really travels PalmBreak units
         * breaks the latch and gets the pad back at once.
         */
        if (Device->PalmHoldMs != 0 && Device->PalmMs != 0 &&
            (now - Device->PalmMs) < Device->PalmHoldMs)
        {
            if (tip && ElanContactLive(Device, contact, now))
            {
                dx = X - Device->ContactsX[contact];
                dy = Y - Device->ContactsY[contact];
                Device->PalmMove += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);

                if (Device->PalmMove >= (LONG)Device->PalmBreak)
                {
                    DbgPrint("ELAN1200: %ld units after the palm, that is a"
                             " finger: the pad is back\n", Device->PalmMove);

                    Device->PalmMs = 0;
                    Device->PalmMove = 0;
                    Device->ContactsX[contact] = X;
                    Device->ContactsY[contact] = Y;
                }
            }
            else
            {
                Device->PalmMove = 0;
            }

            if (Device->PalmMs != 0)
            {
                return;
            }
        }
    }

    /* Typing wins. The contact times are left alone on purpose, so a finger
     * that was on the pad before the keypress goes stale and whatever it was
     * doing ends by itself instead of hanging.
     */
    if (ElanTypingRecently(Device, now))
    {
        return;
    }

    buttonsHeld = (BOOLEAN)(Device->HeldButtons != 0);

    prevX = Device->ContactsX[contact];
    prevY = Device->ContactsY[contact];
    hadContact = ElanContactLive(Device, contact, now);

    Device->ContactsX[contact] = X;
    Device->ContactsY[contact] = Y;
    Device->ContactsTip[contact] = tip;
    Device->ContactsMs[contact] = now;
    Device->ContactsSeen[contact] = TRUE;

    if (tip && !hadContact)
    {
        Device->ContactsDownMs[contact] = now;      /* it has just landed */
    }

    live0 = ElanContactLive(Device, 0, now);
    live1 = ElanContactLive(Device, 1, now);
    liveOther = (contact == 0) ? live1 : live0;

    /* --- v57: the pad belongs to one finger ------------------------------
     * A second finger that lands more than half the width away, measured in
     * any direction, is not part of a gesture: it is somebody resting a hand
     * or holding the machine. It kills the pair, the pair never starts a
     * right click from that distance, and from then on only the finger that
     * was already down moves the pointer.
     */
    if (Device->ExtraIgnored && !live0 && !live1)
    {
        Device->ExtraIgnored = FALSE;       /* every finger is off: clean slate */
        Device->PrimaryContact = -1;
    }

    if (!Device->ExtraIgnored && live0 && live1 && ElanPairWiderThanHalf(Device))
    {
        ElanGiveUpToFirstFinger(Device, now,
                                "second finger more than half a pad away");
    }

    if (Device->ExtraIgnored)
    {
        if ((LONG)contact != Device->PrimaryContact)
        {
            Device->TwoFinger = FALSE;
            Device->ScrollAccum = 0;
            return;         /* this finger does not exist */
        }
        liveOther = FALSE;  /* the finger that owns the pad is on its own */
    }

    if (liveOther)
    {
        /* a second finger was in on this: whatever it was, it was no tap */
        Device->TapOnlyOne = FALSE;
    }

    /* --- drag mode -------------------------------------------------------
     * A button is down, either the physical one or the one a second tap left
     * held. Gestures are off: no scrolling, no second click, and any finger
     * on the pad moves the pointer while the button stays down.
     */
    if (buttonsHeld || Device->Dragging)
    {
        Device->TwoFinger = FALSE;
        Device->ScrollAccum = 0;
        Device->FingerDown = FALSE;
        Device->DragCandidate = FALSE;
        Device->PendingTap = FALSE;     /* this is a grab: the click is off */

        if (Device->Dragging && tip)
        {
            Device->DragFingerSeen = TRUE;
        }

        if (tip && hadContact)
        {
            dx = X - prevX;
            dy = Y - prevY;

            if (dx != 0 || dy != 0)
            {
                Device->DragTravel += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);

                /* v51: pressing the button makes the finger flatten and the
                 * pad reports a few tens of units of travel that nobody asked
                 * for. The log 31 measures it: 38 units at the 90th percentile
                 * and 47 at the worst, while a real drag is thousands. So the
                 * travel is held back until it passes ButtonSlop, and then it
                 * all goes at once, so a drag still loses nothing.
                 */
                if (Device->ButtonSlop != 0 && !Device->SlopPassed)
                {
                    Device->SlopX += dx;
                    Device->SlopY += dy;

                    if ((Device->SlopX < 0 ? -Device->SlopX : Device->SlopX) +
                        (Device->SlopY < 0 ? -Device->SlopY : Device->SlopY) >=
                        (LONG)Device->ButtonSlop)
                    {
                        ElanMovePointer(Device, Device->SlopX, Device->SlopY);
                        Device->SlopX = 0;
                        Device->SlopY = 0;
                        Device->SlopPassed = TRUE;
                    }
                }
                else
                {
                    ElanMovePointer(Device, dx, dy);
                }
            }
        }

        /* The drag ends when no contact is left, judged by the clock and not
         * by the last frame the pad sent about it.
         */
        if (Device->Dragging && Device->DragFingerSeen && !live0 && !live1)
        {
            Device->Dragging = FALSE;
            Device->DragFingerSeen = FALSE;
            DbgPrint("ELAN1200: grab released after %ld units of travel\n",
                     Device->DragTravel);
            Device->DragTravel = 0;
            ElanQueueAction(Device, 0, 0, MOUSE_LEFT_BUTTON_UP, 0);
        }
        return;
    }

    /* v57: with a latched finger the pad is a one-finger pad, whatever the
     * other contact is doing out there.
     */
    both = (BOOLEAN)(live0 && live1 && !Device->ExtraIgnored);

    if (both)
    {
        if (Device->DragCandidate || Device->PendingTap)
        {
            DbgPrint("ELAN1200: two fingers now, candidate %s, tap held %s\n",
                     Device->DragCandidate ? "dropped" : "none",
                     Device->PendingTap ? "dropped" : "none");
        }
        Device->FingerDown = FALSE;
        Device->TapOnlyOne = FALSE;
        Device->DragCandidate = FALSE;
        Device->PendingTap = FALSE;

        if (!Device->TwoFinger)
        {
            Device->TwoFinger = TRUE;
            Device->TwoFingerStartMs = now;
            Device->TwoFingerMoved = 0;
            Device->TwoFingerWheeled = FALSE;
            Device->PairSpread2 = 0;
            Device->GestureNotches = 0;
            Device->InertiaNotches = 0;
            Device->ScrollAccum = 0;
            Device->LastAverageX = (Device->ContactsX[0] + Device->ContactsX[1]) / 2;
            Device->LastAverageY = (Device->ContactsY[0] + Device->ContactsY[1]) / 2;
            return;
        }

        {
            LONG sdx = Device->ContactsX[0] - Device->ContactsX[1];
            LONG sdy = Device->ContactsY[0] - Device->ContactsY[1];
            LONG d2 = sdx * sdx + sdy * sdy;

            if (d2 > Device->PairSpread2)
            {
                Device->PairSpread2 = d2;       /* the widest it has been */
            }
        }

        ax = (Device->ContactsX[0] + Device->ContactsX[1]) / 2;
        ay = (Device->ContactsY[0] + Device->ContactsY[1]) / 2;
        dx = ax - Device->LastAverageX;
        dy = ay - Device->LastAverageY;
        Device->LastAverageX = ax;
        Device->LastAverageY = ay;

        Device->TwoFingerMoved += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);

        if ((dy < 0 ? -dy : dy) >= (dx < 0 ? -dx : dx))
        {
            Device->ScrollAccum -= dy;      /* finger up, wheel the other way */

            while (Device->ScrollAccum >= ELAN_SCROLL_NOTCH)
            {
                ElanQueueAction(Device, 0, 0, MOUSE_WHEEL,
                                Device->NaturalScroll ? -120 : 120);
                Device->ScrollAccum -= ELAN_SCROLL_NOTCH;
                InterlockedIncrement(&Device->WheelNotches);
                Device->TwoFingerWheeled = TRUE;
                Device->GestureNotches++;
                Device->ScrollSign = Device->NaturalScroll ? -1 : 1;
                Device->LastWheelMs = now;
            }
            while (Device->ScrollAccum <= -ELAN_SCROLL_NOTCH)
            {
                ElanQueueAction(Device, 0, 0, MOUSE_WHEEL,
                                Device->NaturalScroll ? 120 : -120);
                Device->ScrollAccum += ELAN_SCROLL_NOTCH;
                InterlockedIncrement(&Device->WheelNotches);
                Device->TwoFingerWheeled = TRUE;
                Device->GestureNotches++;
                Device->ScrollSign = Device->NaturalScroll ? 1 : -1;
                Device->LastWheelMs = now;
            }
        }
        else
        {
            Device->ScrollAccum = 0;
        }
        return;
    }

    /* --- the finger is not on the pad ------------------------------------ */
    if (!tip)
    {
        Device->TopIgnored = FALSE;

        if (Device->TwoFinger && !live0 && !live1)
        {
            ULONG duration = now - Device->TwoFingerStartMs;

            Device->TwoFinger = FALSE;

            /* A flick keeps going for a moment. How far depends on how fast
             * the two fingers were moving, so a slow drag stops dead and a
             * quick flick coasts a few notches.
             */
            if (Device->InertiaOn && Device->TwoFingerWheeled)
            {
                ULONG rate = (duration > 0)
                             ? (Device->GestureNotches * 1000) / duration
                             : 0;
                ULONG coast = rate / 6;

                if (coast > 10)
                {
                    coast = 10;
                }
                if (coast >= 2)
                {
                    Device->InertiaNotches = coast;
                    Device->InertiaGap = 2;
                    Device->InertiaCount = 0;
                    Device->InertiaSign = Device->ScrollSign;
                    DbgPrint("ELAN1200: coasting %lu notch(es), %lu per second\n",
                             coast, rate);
                }
            }

            /* A short scroll that ends quickly used to leave a right click
             * behind. If the gesture moved the wheel at all, it was a scroll
             * and nothing else.
             */
            /* v57: and only if the two fingers stayed closer than half the
             * width of the pad the whole time. Two hands, one on each side,
             * are not a right click.
             */
            if (duration >= 40 && duration < 250 && Device->TwoFingerMoved < 60 &&
                !Device->TwoFingerWheeled &&
                Device->PairSpread2 < ElanPairLimit2(Device))
            {
                ElanQueueAction(Device, 0, 0, MOUSE_RIGHT_BUTTON_DOWN, 0);
                ElanQueueAction(Device, 0, 0, MOUSE_RIGHT_BUTTON_UP, 0);
                InterlockedIncrement(&Device->RightClicks);
            }
        }

        if (Device->DragCandidate)
        {
            /* The second tap lifted without moving: that is a double click,
             * and the click held back from the first tap goes out first.
             */
            DbgPrint("ELAN1200: second tap lifted after %lu ms -> double click\n",
                     now - Device->CandidateMs);
            Device->DragCandidate = FALSE;

            /* v52: and the chain stops here. Leaving the time set made the
             * very next tap a new grab candidate, so three quick clicks in
             * the same place ended in a drag: the log 32 has one 88 ms after
             * a double click.
             */
            Device->LastTapMs = 0;

            if (Device->PendingTap)
            {
                Device->PendingTap = FALSE;
                ElanQueueClick(Device);
            }
            ElanQueueClick(Device);
            return;
        }

        if (Device->FingerDown)
        {
            ULONG duration = now - Device->TouchDownMs;
            BOOLEAN tap;

            Device->FingerDown = FALSE;

            tap = (BOOLEAN)(Device->TapOnlyOne &&
                            duration >= Device->TapMinMs &&
                            duration <= Device->TapMaxMs &&
                            Device->TouchMoved <= (LONG)Device->TapMaxMove &&
                            Device->HeldButtons == 0 &&
                            !liveOther &&
                            (Device->LastWheelMs == 0 ||
                             (now - Device->LastWheelMs) > ELAN_TAP_SETTLE_MS));

            DbgPrint("ELAN1200: touch %lu ms, moved %ld, size up to %lu,"
                     " at %lu%%,%lu%%, one finger %s -> %s\n",
                     duration, Device->TouchMoved, Device->ContactMaxSize,
                     (ULONG)((Device->TouchX * 100) / ELAN_PAD_WIDTH),
                     (ULONG)((Device->TouchY * 100) / ELAN_PAD_HEIGHT),
                     Device->TapOnlyOne ? "yes" : "no",
                     tap ? "tap" : "not a tap");
            Device->ContactMaxSize = 0;

            if (tap)
            {
                Device->LastTapX = X;
                Device->LastTapY = Y;

                if (Device->TapAccX != 0 || Device->TapAccY != 0)
                {
                    DbgPrint("ELAN1200: tap, pointer put back %ld,%ld\n",
                             Device->TapAccX, Device->TapAccY);
                    ElanInjectMouse(Device, -Device->TapAccX, -Device->TapAccY, 0);
                }
                Device->TapAccX = 0;
                Device->TapAccY = 0;
                Device->PendingTap = TRUE;
                Device->PendingTapMs = now;
                Device->LastTapMs = now;
                ElanServicePendingTap(Device, now);
            }
            else
            {
                Device->LastTapMs = 0;      /* that was a move, not a tap */
            }
        }
        return;
    }

    if (Device->TwoFinger)
    {
        return;         /* one finger left over from a gesture: not a move */
    }

    /* The hand resting high on the pad is what moves the pointer while
     * typing, and the pad gives nothing that tells a palm from a finger: the
     * size bytes saturate at 85 for a fingertip and for a fist alike. So this
     * is geometry instead of shape. A contact that lands in the top band and
     * arrives alone is not a finger the user meant to use, and it is ignored
     * until it lifts: no pointer, no click, no grab.
     */
    if (Device->TopGuard != 0 &&
        !Device->FingerDown &&
        !Device->TopIgnored &&
        !liveOther &&
        (ULONG)((Y * 100) / ELAN_PAD_HEIGHT) < Device->TopGuard)
    {
        Device->TopIgnored = TRUE;
        DbgPrint("ELAN1200: contact at %lu%% of the height, top band, ignored\n",
                 (ULONG)((Y * 100) / ELAN_PAD_HEIGHT));
        return;
    }

    if (Device->TopIgnored)
    {
        return;
    }

    /* --- a second tap, and the decision waits on what the finger does ---- */
    if (Device->DragCandidate)
    {
        ULONG held = now - Device->CandidateMs;

        dx = X - Device->CandidateX;
        dy = Y - Device->CandidateY;

        if (held >= Device->DragWindowMs)
        {
            /* Too long down to be the start of a drag: it is a click, and it
             * stays a click. The finger can keep moving the pointer.
             */
            DbgPrint("ELAN1200: %lu ms down, past the %lu ms grab window -> click\n",
                     held, Device->DragWindowMs);

            Device->DragCandidate = FALSE;
            Device->PendingTap = FALSE;
            Device->LastTapMs = 0;
            ElanQueueClick(Device);

            Device->FingerDown = TRUE;
            Device->TapOnlyOne = FALSE;
            Device->TouchDownMs = now;
            Device->TouchMoved = 0;
            Device->TouchX = X;
            Device->TouchY = Y;
            Device->FiltX = 0;
            Device->FiltY = 0;
            Device->TapAccX = 0;
            Device->TapAccY = 0;
            Device->InertiaNotches = 0;
            Device->RemX = 0;
            Device->RemY = 0;
            return;
        }

        if ((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) >= (LONG)Device->DragStartMove)
        {
            DbgPrint("ELAN1200: grab after %lu ms, moved %ld units\n",
                     now - Device->CandidateMs,
                     (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy));

            /* Move the pointer BEFORE pressing.
             *
             * Windows only calls the second press a double click if it lands
             * within a few pixels of the first one. By the time a second tap
             * has meant "grab" the finger has moved, so the pointer is
             * already outside that box and Explorer sees a press, not a
             * double click: the window is grabbed instead of maximised, and
             * a maximised window is what ended up snapped to an edge.
             *
             * When the grab comes from holding still there is no movement to
             * send, so a few pixels of nudge do the same job.
             */
            ElanMovePointer(Device, dx, dy);

            Device->RemX = 0;
            Device->RemY = 0;
            Device->CandidateX = X;
            Device->CandidateY = Y;
            Device->DragCandidate = FALSE;
            Device->Dragging = TRUE;
            Device->DragFingerSeen = TRUE;
            Device->DragTravel = 0;
            Device->LastTapMs = 0;
            Device->PendingTap = FALSE;     /* the grab wins over the click */
            ElanQueueAction(Device, 0, 0, MOUSE_LEFT_BUTTON_DOWN, 0);

            /* the finger is already where it is: drag from here, no jump */
            Device->ContactsX[contact] = X;
            Device->ContactsY[contact] = Y;
        }
        return;
    }

    if (!Device->FingerDown)
    {
        /* A tap is still in hand: this contact may be the start of a grab, so
         * nothing is sent until it moves or stays still long enough.
         */
        dx = X - Device->LastTapX;
        dy = Y - Device->LastTapY;

        if (Device->LastTapMs != 0 &&
            (now - Device->LastTapMs) < Device->DoubleTapMs &&
            (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) <= (LONG)Device->DoubleTapArea)
        {
            Device->DragCandidate = TRUE;
            Device->CandidateMs = now;
            Device->CandidateX = X;
            Device->CandidateY = Y;
            DbgPrint("ELAN1200: second tap after %lu ms, %ld units away, waiting\n",
                     now - Device->LastTapMs,
                     (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy));
            return;
        }

        Device->InertiaNotches = 0;     /* a finger on the pad stops the coast */
        Device->RemX = 0;
        Device->RemY = 0;

        Device->FingerDown = TRUE;
        Device->FiltX = 0;
        Device->FiltY = 0;
        Device->TapAccX = 0;
        Device->TapAccY = 0;
        Device->TouchDownMs = now;
        Device->TouchMoved = 0;
        Device->TouchX = X;
        Device->TouchY = Y;
        Device->TapOnlyOne = TRUE;
        return;
    }

    dx = X - Device->TouchX;
    dy = Y - Device->TouchY;
    Device->TouchX = X;
    Device->TouchY = Y;

    if (dx == 0 && dy == 0)
    {
        return;
    }

    Device->TouchMoved += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
    ElanMovePointer(Device, dx, dy);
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
    BOOLEAN changed;

    RtlZeroMemory(buffer, sizeof(buffer));

    status = ElanReadInput(Device, buffer, sizeof(buffer));
    if (!NT_SUCCESS(status))
    {
        /* Silent failures hid a whole session of nothing at all in v13. */
        InterlockedIncrement(&Device->ReadErrors);
        Device->FailStreak++;

        if (Device->ReadErrors <= 5 || (Device->ReadErrors % 1000) == 0)
        {
            DbgPrint("ELAN1200: input read failed 0x%08lx (%ld so far)\n",
                     status, Device->ReadErrors);
        }

        /* v53: after a resume from sleep the block can come back dead, and
         * there is no power IRP in this mode to be told about it: the log 33
         * shows five thousand failed reads in a row and nothing else. Fifty
         * in a row is half a second of a dead controller, so ask the settings
         * thread - which runs at passive level - to try to bring it back.
         * Doing it here is not an option: this runs in a DPC.
         */
        if (Device->FailStreak >= ELAN_READ_FAIL_STOP && !Device->RecoverRequested)
        {
            Device->RecoverRequested = TRUE;
            Device->PollHold = TRUE;
            DbgPrint("ELAN1200: %ld reads failed in a row, the controller looks"
                     " gone: reading stops here, the settings thread takes over\n",
                     Device->FailStreak);
        }
        return;
    }

    Device->FailStreak = 0;
    Device->RecoverTries = 0;

    length = (USHORT)(buffer[0] | (buffer[1] << 8));
    if (length < 3 || length > sizeof(buffer))
    {
        /* v19 flooded: 400 idle "len=0" lines in a few seconds buried
         * everything else. Five of them and then one every five hundred.
         */
        if (Device->ReadErrors < 5 || (Device->ReadErrors % 500) == 0)
        {
            InterlockedIncrement(&Device->ReadErrors);
            DbgPrint("ELAN1200: odd input frame len=%u raw %02x %02x %02x %02x %02x %02x %02x %02x\n",
                     length, buffer[0], buffer[1], buffer[2], buffer[3],
                     buffer[4], buffer[5], buffer[6], buffer[7]);
        }
        return;     /* padding frame or transient */
    }

    /* This pad replays its last report when the host reads it and nothing
     * new has happened, so counting real changes is the only way to see
     * whether the finger is moving. Printing every change would flood
     * the log at 100 Hz, hence one in twenty five.
     */
    changed = (BOOLEAN)(RtlCompareMemory(buffer, Device->LastReport,
                                         sizeof(buffer)) != sizeof(buffer));
    if (changed)
    {
        InterlockedIncrement(&Device->ReportChanges);
    }
    Device->LastReportId = buffer[2];

    /* v55: keep an eye on what the pad is actually sending. A pad in mouse
     * mode sends report 0x01 and never 0x04, and that used to be invisible.
     */
    /* v66: the report id lives in buffer[2], right after the two byte length
     * prefix. v55 to v65 tested buffer[0], which is the low byte of that length
     * and never 0x04, so every touch report was filed as "some other report":
     * LastTouchMs stayed at zero and the settings thread decided two seconds
     * later that the pad was in mouse mode and rewrote the mode on top of a
     * perfectly good touch stream. The log 45 is exactly that: thirty five
     * touch reports with real coordinates, the first injection accepted, and
     * then "the pad is answering as a mouse (1 of 20)" out of nowhere.
     */
    if (buffer[2] == ELAN_REPORT_TOUCH)
    {
        Device->LastTouchMs = (ULONG)(KeQueryInterruptTime() / 10000);
    }
    else
    {
        Device->LastOtherMs = (ULONG)(KeQueryInterruptTime() / 10000);
    }

    if (buffer[2] == ELAN_REPORT_TOUCH && length >= 15)
    {
        LONG x = (LONG)(buffer[4] | (buffer[5] << 8));
        LONG y = (LONG)(buffer[6] | (buffer[7] << 8));

        /* TouchReports used to be counted only inside the bursts, so the
         * heartbeat showed a number that stopped moving while the pad was
         * still streaming. Both counters now run.
         */
        InterlockedIncrement(&Device->TouchReports);
        if ((buffer[3] & 0x02) != 0)
        {
            InterlockedIncrement(&Device->MouseReports);
        }
        ElanHandleButtons(Device, buffer[11], buffer);
        ElanHandleTouch(Device, buffer[3], x, y, buffer);
    }

    RtlCopyMemory(Device->LastReport, buffer, sizeof(buffer));

    InterlockedIncrement(&Device->ReportCount);

    /* Every three hundred reports, one line. Without it a silent loop and a
     * loop that is injecting look exactly the same in a log.
     */
    if ((Device->ReportCount % 300) == 0)
    {
        DbgPrint("ELAN1200: loop reports=%ld touch=%ld injected=%ld clicks=%ld"
                 " wheel=%ld rclick=%ld buttons=0x%02x finger=%ld\n",
                 Device->ReportCount, Device->TouchReports, Device->Injected,
                 Device->Clicks, Device->WheelNotches, Device->RightClicks,
                 Device->LastButtons, (LONG)Device->FingerDown);
    }

    if (Device->ReportCount <= 40 ||
        (Device->ReportCount % 100) == 0 ||
        (changed && (Device->ReportChanges % 25) == 0))
    {
        DbgPrint("ELAN1200: irq=%ld reports=%ld changes=%ld id=0x%02x len=%u"
                 " data=%02x %02x %02x %02x %02x %02x %02x %02x"
                 " | raw %02x %02x %02x %02x %02x %02x\n",
                 Device->IrqCount, Device->ReportCount, Device->ReportChanges,
                 buffer[2], length,
                 buffer[2], buffer[3], buffer[4], buffer[5],
                 buffer[6], buffer[7], buffer[8], buffer[9],
                 buffer[10], buffer[11], buffer[12], buffer[13],
                 buffer[14], buffer[15]);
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

    if (device->Started && !device->PollHold)
    {
        /* v59: is this the first tick after a sleep?
         *
         * The clock the system keeps for wall time does jump by the length of
         * the sleep, and this loop is meant to tick every ten milliseconds. A
         * jump of more than a second and a half is a resume, and right then
         * the block is in exactly the state that has been seen to come back -
         * D3hot, decode off - so hand it to the settings thread at once
         * instead of reading a dead register a few times first.
         */
        {
            LARGE_INTEGER now;
            ULONG wall;

            KeQuerySystemTime(&now);
            wall = (ULONG)(now.QuadPart / 10000);        /* milliseconds */

            if (device->LastWallMs != 0)
            {
                ULONG gap = wall - device->LastWallMs;

                if (gap > 1500)
                {
                    DbgPrint("ELAN1200: the machine was asleep for %lu ms:"
                             " handing the block to the settings thread\n", gap);

                    device->FailStreak = ELAN_READ_FAIL_STOP;
                    device->RecoverTries = 0;
                    device->RecoverRequested = TRUE;
                    device->PollHold = TRUE;
                    device->LastWallMs = wall;
                    return;             /* timer not rearmed: the thread takes over */
                }
            }

            device->LastWallMs = wall;
        }

        /* every 10 ms, so a click held back for TapHoldMs leaves on time even
         * when the pad is silent
         */
        ElanServicePendingTap(device, (ULONG)(KeQueryInterruptTime() / 10000));
        ElanServiceInertia(device);
        ElanReadInputReport(device);
        ElanFlushOneAction(device);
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

    ElanCollectResources(Device, ResourcesTranslated);
    DbgPrint("ELAN1200: mode %s\n",
             Device->ControllerMode ? "controller (PCI)" : "acpi child");

    status = ElanMapController(Device);
    if (!NT_SUCCESS(status))
    {
        return status;
    }

    return ElanBringUp(Device, ResourcesTranslated);
}

/* Everything after the controller is mapped: identify the silicon, find the
 * pad on the bus, read its descriptors, power it up and start reading reports.
 * Shared by the PnP path and by the legacy-service path (M0c).
 */
static NTSTATUS
ElanBringUp(
    _Inout_ PELAN1200_DEVICE Device,
    _In_opt_ PCM_RESOURCE_LIST ResourcesTranslated
    )
{
    NTSTATUS status;
    UCHAR hidDescriptor[ELAN_HID_DESC_LEN];
    UCHAR reportDescriptor[8];
    USHORT reportDescLength;
    USHORT reportDescRegister;

    status = ElanControllerInit(Device);
    if (!NT_SUCCESS(status))
    {
        DbgPrint("ELAN1200: controller init failed 0x%08lx\n", status);
        ElanUnmapController(Device);
        return status;
    }

    /* The pad is powered by the LPSS reset we just deasserted and needs a
     * moment before it answers like a HID device.
     */
    KeStallExecutionProcessor(50000);       /* 50 ms */

    /* What is really on this bus: one line per address that acknowledges. */
    ElanScanBus(Device);
    KeStallExecutionProcessor(5000);

    /* --- M0b: is the pad really behind this controller? --- */
    status = ElanProbeAddresses(Device);
    if (!NT_SUCCESS(status))
    {
        KeStallExecutionProcessor(100000);  /* 100 ms and once more */
        status = ElanProbeAddresses(Device);
    }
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
    Device->ReportDescLength = reportDescLength;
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

    ElanSetDefaults(Device);

    /* v50: the pad is 3200 units across, about 103 mm, so one unit is 0.032
     * mm. At 100 the cursor moves one pixel per unit: 31 pixels per mm, the
     * same as a touchpad under Linux at speed 1. 65 sits between the old 35
     * and that. A fingertip reads 68 to 86 in the size bytes and the biggest
     * contact ever seen is 215, so PalmSize 110 is above every finger.
     */

    DbgPrint("ELAN1200: ***** ELAN1200 %s, built %s %s *****\n",
             ELAN_VERSION, __DATE__, __TIME__);
    DbgPrint("ELAN1200: defaults sensitivity %lu, smooth %lu, top speed %lu,"
             " palm %lu, top band %lu, natural %lu, right zone %lu,"
             " tap hold %lu ms, typing %lu ms, inertia %lu\n",
             Device->Sensitivity, Device->Smooth, Device->MaxStep,
             Device->PalmSize, Device->TopGuard, Device->NaturalScroll,
             Device->RightZone, Device->TapHoldMs, Device->TypingGuardMs,
             Device->InertiaOn);
    ElanRefreshSettings(Device, FALSE);
    DbgPrint("ELAN1200: in use sensitivity %lu, smooth %lu, top speed %lu,"
             " palm %lu (latch %lu ms, break %lu), button slop %lu,"
             " top band %lu\n",
             Device->Sensitivity, Device->Smooth, Device->MaxStep,
             Device->PalmSize, Device->PalmHoldMs, Device->PalmBreak,
             Device->ButtonSlop, Device->TopGuard);

    ElanStartConfigThread(Device);

    DbgPrint("ELAN1200: --- M4: connect to the mouse class before anything else ---\n");
    ElanConnectMouseClass(Device);
    ElanFindKeyboardClass();

    /* --- v27: refuse to measure a pad that is already wedged ---
     * v26 measured nothing, and the log says why in its very first line:
     * stage 0, before any write of this run, returned 05 00 05 03 00 - the
     * switch report written by the previous run, still latched, and not one
     * mouse report in thirty reads. The machine had booted twelve seconds
     * earlier. So a reboot does not clear this pad: it keeps its state across
     * one, surface switch and all, and only loses power when the laptop is
     * switched off. Every round that starts without a real shutdown is
     * therefore measuring a wedged pad and telling us nothing.
     *
     * This round opens with a gate. It reads what the pad has stored, then
     * reads thirty times; if not a single mouse report comes back, the pad is
     * wedged and the driver writes nothing at all, because everything after
     * that point would be noise. If the gate passes, the round finally asks
     * the question v26 was meant to ask: does a digitizer that reports on
     * contact changes need a finger that arrives after the mode change.
     */
    {
        UCHAR mode[2];
        UCHAR switches[2];
        UCHAR buttonType[2];
        BOOLEAN healthy;
        BOOLEAN alreadyTouchpad;

        Device->TouchReports = 0;
        Device->MouseReports = 0;

        DbgPrint("ELAN1200: --- v27 entry state, read only ---\n");
        status = ElanSendCommand(Device, HIDI2C_CMD_GET_REPORT,
                                 HIDI2C_TYPE_FEATURE, 0x03);
        ElanDelayMs(60);
        ElanReadCommandResponse(Device, "  stored 0x03 on entry");
        status = ElanSendCommand(Device, HIDI2C_CMD_GET_REPORT,
                                 HIDI2C_TYPE_FEATURE, 0x05);
        ElanDelayMs(60);
        ElanReadCommandResponse(Device, "  stored 0x05 on entry");

        DbgPrint("ELAN1200: --- v27 gate: is the pad alive at all? ---\n");
        status = ElanSendCommand(Device, HIDI2C_CMD_SET_POWER,
                                 HIDI2C_TYPE_NONE, HIDI2C_POWER_ON);
        ElanDelayMs(100);
        ElanProbeBurst(Device, 30, 20, "gate");

        /* v38: a touch report is life too. Until now only mouse reports
         * counted, so a pad left in touchpad mode by the previous run looked
         * dead, the driver refused to start, and reloading it needed a full
         * power cycle. That is the whole reason for the power off ritual.
         */
        alreadyTouchpad = (BOOLEAN)(Device->TouchReports != 0);
        healthy = (BOOLEAN)(Device->MouseReports != 0 || Device->TouchReports != 0);

        /* One attempt to talk the pad back to life with power management
         * alone, before the power cycle ritual.
         */
        if (!healthy)
        {
            DbgPrint("ELAN1200: --- v39: gate failed, trying a soft reset ---\n");
            Device->TouchReports = 0;
            Device->MouseReports = 0;
            ElanSendCommand(Device, HIDI2C_CMD_SET_POWER, HIDI2C_TYPE_NONE,
                            HIDI2C_POWER_SLEEP);
            ElanDelayMs(250);
            ElanSendCommand(Device, HIDI2C_CMD_SET_POWER, HIDI2C_TYPE_NONE,
                            HIDI2C_POWER_ON);
            ElanDelayMs(200);
            ElanProbeBurst(Device, 40, 20, "gate after soft reset");
            alreadyTouchpad = (BOOLEAN)(Device->TouchReports != 0);
            healthy = (BOOLEAN)(Device->MouseReports != 0 ||
                                Device->TouchReports != 0);
            DbgPrint("ELAN1200: --- v39: after soft reset, %s ---\n",
                     healthy ? "the pad answers again" : "still silent");
        }

        if (!healthy)
        {
            /* v55: the gate saw nothing, and v54 turned that into "the pad is
             * already a touchpad, write nothing". It is not: a pad nobody is
             * touching says nothing at all, and the log 34 shows what that
             * cost - the pad stayed in mouse mode (report 0x01), the driver
             * waited for 0x04, and the pointer never moved.
             *
             * Silence proves nothing. The mode is written anyway: it is a HID
             * set report, idempotent, and the worst case is that it fails and
             * the failure is logged.
             */
            DbgPrint("ELAN1200: ============================================\n");
            DbgPrint("ELAN1200: el panel no dijo nada en la puerta de entrada\n");
            DbgPrint("ELAN1200: el silencio no prueba nada: se escribe el modo igual\n");
            DbgPrint("ELAN1200: ============================================\n");
            alreadyTouchpad = FALSE;
        }

        if (alreadyTouchpad)
        {
            DbgPrint("ELAN1200: --- v38: pad already in touchpad mode,"
                     " nothing written, resuming ---\n");
        }
        else
        {
        DbgPrint("ELAN1200: --- v29 stage 1: configure, then hand it to the loop ---\n");
        switches[0] = 0x03;
        switches[1] = 0x00;
        status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x05, switches, 2, 0);
        DbgPrint("ELAN1200: SET_REPORT(0x05 = 03 00) -> 0x%08lx\n", status);
        ElanDelayMs(60);

        buttonType[0] = 0x00;
        buttonType[1] = 0x00;
        status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x07, buttonType, 2, 0);
        DbgPrint("ELAN1200: SET_REPORT(0x07 = 00 00) -> 0x%08lx\n", status);
        ElanDelayMs(60);

        mode[0] = 0x03;
        mode[1] = 0x00;
        status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x03, mode, 2, 0);
        DbgPrint("ELAN1200: SET_REPORT(0x03 = 03 00) -> 0x%08lx\n", status);
        /* v56: a short probe, not two seconds of them. The long bursts were
         * for finding out how the pad behaves; on a normal start they only
         * delay the pointer.
         */
        ElanDelayMs(100);
        ElanProbeBurst(Device, 20, 5, "stage 1 touchpad");

        if (Device->Diagnose && Device->TouchReports == 0)
        {
            DbgPrint("ELAN1200: --- v27 stage 2: same but reading flat out ---\n");
            ElanProbeBurst(Device, 400, 0, "stage 2 tight loop");
        }

        /* v55: stages three and four were written to find out how this pad
         * answers, back in v27, and they end with the pad in touchscreen mode
         * or freshly powered back on. Running them on a normal start - which
         * is what happens now that the mode is written even when the gate
         * sees nothing - risks leaving a working pad in the wrong mode. They
         * only run if the registry asks for them.
         */
        if (Device->Diagnose && Device->TouchReports == 0)
        {
            DbgPrint("ELAN1200: --- v27 stage 3: input mode 02, the touchscreen one ---\n");
            mode[0] = 0x02;
            mode[1] = 0x00;
            status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x03, mode, 2, 0);
            DbgPrint("ELAN1200: SET_REPORT(0x03 = 02 00) -> 0x%08lx\n", status);
            ElanDelayMs(100);
            ElanProbeBurst(Device, 200, 20, "stage 3 mode 2");
        }

        if (Device->Diagnose && Device->TouchReports == 0)
        {
            DbgPrint("ELAN1200: --- v27 stage 4: sleep and wake, keep tapping ---\n");
            status = ElanSendCommand(Device, HIDI2C_CMD_SET_POWER,
                                     HIDI2C_TYPE_NONE, HIDI2C_POWER_SLEEP);
            ElanDelayMs(300);
            status = ElanSendCommand(Device, HIDI2C_CMD_SET_POWER,
                                     HIDI2C_TYPE_NONE, HIDI2C_POWER_ON);
            DbgPrint("ELAN1200: sleep and wake -> 0x%08lx\n", status);
            ElanDelayMs(200);
            mode[0] = 0x03;
            mode[1] = 0x00;
            ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x03, mode, 2, 0);
            ElanDelayMs(100);
            ElanProbeBurst(Device, 150, 20, "stage 4 after sleep");
        }

        /* v56: and this one goes behind the same switch, or it undoes
         * everything before it. The log 35 says exactly that: the mode was
         * written at 21.21 and stage 5 put the pad back to mouse at 24.04,
         * three seconds later, before the loop had read a single report.
         * A pad left in mouse mode sends report 0x01 and this driver only
         * understands 0x04, so the pointer never moves.
         */
        if (Device->Diagnose && Device->TouchReports == 0)
        {
            DbgPrint("ELAN1200: --- v27 stage 5: back to mouse, leave it usable ---\n");
            mode[0] = 0x00;
            mode[1] = 0x00;
            status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x03, mode, 2, 0);
            DbgPrint("ELAN1200: SET_REPORT(0x03 = 00 00) -> 0x%08lx\n", status);
            ElanDelayMs(60);
            switches[0] = 0x00;
            switches[1] = 0x00;
            status = ElanSetReport(Device, HIDI2C_TYPE_FEATURE, 0x05, switches, 2, 0);
            DbgPrint("ELAN1200: SET_REPORT(0x05 = 00 00) -> 0x%08lx\n", status);
            ElanDelayMs(80);
            ElanProbeBurst(Device, 40, 20, "stage 5 back to mouse");
        }
        else
        {
            DbgPrint("ELAN1200: --- v29: touchpad live, the pad stays in touchpad mode ---\n");
        }

        }

        DbgPrint("ELAN1200: --- verdict: %ld touch reports, %ld injected, %ld clicks ---\n",
                 Device->TouchReports, Device->Injected, Device->Clicks);
    }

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
        Device->TimersReady = FALSE;
        ElanStartPolling(Device);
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

    ElanRemoveKeyboardHook();
    ElanStopConfigThread(Device);

    if (Device->PollingMode)
    {
        /* Cancelling the timer does not wait for a DPC that is already
         * running or queued. Without this the poll DPC can read the pad after
         * the controller has been unmapped, and that is very likely why
         * reloading the driver used to leave the pad needing a power cycle.
         */
        /* A DPC that is already running re-arms the timer itself, so a
         * single cancel is not enough: cancel, wait for what is running, and
         * cancel again in case it put the timer back.
         */
        KeCancelTimer(&Device->PollTimer);
        KeFlushQueuedDpcs();
        KeCancelTimer(&Device->PollTimer);
        KeFlushQueuedDpcs();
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

    if (g_MouseClassFileObject != NULL)
    {
        ObDereferenceObject(g_MouseClassFileObject);
        g_MouseClassFileObject = NULL;
    }

    ElanLegacyStop();
}
