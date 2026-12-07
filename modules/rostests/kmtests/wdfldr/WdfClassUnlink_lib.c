/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WdfClassUnlink class library: a class extension of the class "KmtUnl" that really binds clients
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A driver that registers itself as the class library of "KmtUnl" (service KmtUnl0101) the way a class
 * extension does. Each client that binds gets a small block of pool, freed when it unbinds. The numbers of
 * binds, unbinds and blocks still held are written to the service key of the class library after every call,
 * where WdfClassUnlink_user.c reads them.
 *
 * It is a plain kernel driver, not a KMDF driver: the I/O manager unloads (ZwUnloadDriver, which the loader
 * calls when the last client has unbound) only drivers of that kind, and the loader has to be able to unload
 * the class again for the test to bind a client a hundred times.
 */

#include <ntddk.h>
#include <windef.h>
#include <ntstrsafe.h>
#include <fxldr.h>
#include <wdf.h>

#define KMT_UNL_TAG 'lUmK'

static PDEVICE_OBJECT ControlDevice;
static PWSTR ServiceKey;
static LONG Binds, Unbinds, Held;

static
VOID
Publish(VOID)
{
    ULONG Value;

    if (!ServiceKey)
        return;

    Value = (ULONG)Binds;
    RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, ServiceKey, L"Binds", REG_DWORD, &Value, sizeof(Value));
    Value = (ULONG)Unbinds;
    RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, ServiceKey, L"Unbinds", REG_DWORD, &Value, sizeof(Value));
    Value = (ULONG)Held;
    RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, ServiceKey, L"Held", REG_DWORD, &Value, sizeof(Value));
}

static
NTSTATUS
NTAPI
KmtClassLoad(VOID)
{
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
KmtClassUnload(VOID)
{
}

static
NTSTATUS
NTAPI
KmtClassBindClient(
    _In_ PWDF_CLASS_BIND_INFO ClassBindInfo,
    _Out_ PWDF_COMPONENT_GLOBALS *Globals)
{
    PVOID *Slot = (PVOID *)ClassBindInfo->ClassBindInfo;
    PVOID Block;

    UNREFERENCED_PARAMETER(Globals);

    if (Slot == NULL)
        return STATUS_INVALID_PARAMETER;
    *Slot = NULL;

    Block = ExAllocatePoolWithTag(NonPagedPool, 64, KMT_UNL_TAG);
    if (Block == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    *Slot = Block;
    InterlockedIncrement(&Binds);
    InterlockedIncrement(&Held);
    Publish();
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
KmtClassUnbindClient(
    _In_ PWDF_CLASS_BIND_INFO ClassBindInfo,
    _In_ PWDF_COMPONENT_GLOBALS *Globals)
{
    PVOID *Slot = (PVOID *)ClassBindInfo->ClassBindInfo;

    UNREFERENCED_PARAMETER(Globals);

    DbgPrint("WdfClassUnlink: class library unbind\n");
    InterlockedIncrement(&Unbinds);
    if (Slot != NULL && *Slot != NULL)
    {
        ExFreePoolWithTag(*Slot, KMT_UNL_TAG);
        *Slot = NULL;
        InterlockedDecrement(&Held);
    }
    Publish();
}

static WDF_CLASS_LIBRARY_INFO ClassLibraryInfo =
{
    sizeof(ClassLibraryInfo),
    { 1, 1, 0 },
    KmtClassLoad,
    KmtClassUnload,
    KmtClassBindClient,
    KmtClassUnbindClient
};

static
NTSTATUS
NTAPI
KmtDispatchCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
KmtDriverUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);

    DbgPrint("WdfClassUnlink: class library unload\n");
    if (ControlDevice != NULL)
    {
        IoDeleteDevice(ControlDevice);
        ControlDevice = NULL;
    }
    if (ServiceKey != NULL)
    {
        ExFreePoolWithTag(ServiceKey, KMT_UNL_TAG);
        ServiceKey = NULL;
    }
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING DeviceName = RTL_CONSTANT_STRING(L"\\Device\\KmtUnlCls");
    NTSTATUS Status;

    Binds = Unbinds = Held = 0;

    /* The string the I/O manager passes is not guaranteed to end with a NUL */
    ServiceKey = ExAllocatePoolWithTag(PagedPool, RegistryPath->Length + sizeof(WCHAR), KMT_UNL_TAG);
    if (ServiceKey == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(ServiceKey, RegistryPath->Buffer, RegistryPath->Length);
    ServiceKey[RegistryPath->Length / sizeof(WCHAR)] = UNICODE_NULL;

    /* The loader opens a device of the class library by name */
    Status = IoCreateDevice(DriverObject, 0, &DeviceName, FILE_DEVICE_UNKNOWN, 0, FALSE, &ControlDevice);
    if (!NT_SUCCESS(Status))
        goto Fail;
    ControlDevice->Flags &= ~DO_DEVICE_INITIALIZING;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = KmtDispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = KmtDispatchCreateClose;
    DriverObject->DriverUnload = KmtDriverUnload;

    Status = WdfRegisterClassLibrary(&ClassLibraryInfo, RegistryPath, &DeviceName);
    if (!NT_SUCCESS(Status))
    {
        IoDeleteDevice(ControlDevice);
        ControlDevice = NULL;
        goto Fail;
    }

    Publish();
    return STATUS_SUCCESS;

Fail:
    ExFreePoolWithTag(ServiceKey, KMT_UNL_TAG);
    ServiceKey = NULL;
    return Status;
}
