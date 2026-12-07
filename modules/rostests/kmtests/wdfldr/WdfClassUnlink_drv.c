/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WdfClassUnlink test driver: a client of the KMDF library that binds to the class "KmtUnl"
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * DriverEntry binds to the KMDF library and then to the class library of WdfClassUnlink_lib.c the way usbxhci
 * binds to ucx01000, records the status of the bind in BindStatus of its service key and returns success. When
 * the driver unloads it unbinds. The value Mode of the same key selects the order of the unbinds:
 *   0  the class first, then the library (what the framework stub of a KMDF driver such as usbxhci does:
 *      EvtDriverUnload unbinds the class, FxDriverUnload then the library)
 *   1  the library first, then the class (the order a class unlink must also survive: the library's record of
 *      this client is freed before the class unbinds)
 *
 * It is a plain kernel driver that does the binds of the framework stub (wdfdriverentry) itself: a KMDF driver
 * image is flagged as a WDM driver, which the I/O manager does not stop on request, and the test starts and
 * stops this driver a hundred times.
 */

#include <ntddk.h>
#include <windef.h>
#include <fxldr.h>
#include <wdf.h>

static const WDFFUNC *KmtWdfFunctions;
static PWDF_DRIVER_GLOBALS KmtDriverGlobals;
static WDF_BIND_INFO KmtBindInfo =
{
    .Size = sizeof(KmtBindInfo),
    .Component = L"KmdfLibrary",
    .Version.Major = __WDF_MAJOR_VERSION,
    .Version.Minor = __WDF_MINOR_VERSION,
    .Version.Build = __WDF_BUILD_NUMBER,
    .FuncCount = WdfFunctionTableNumEntries,
    .FuncTable = (WDFFUNC *)&KmtWdfFunctions
};

static VOID(NTAPI *ClassFunctions[1])(VOID);
static WDF_CLASS_BIND_INFO ClassBindInfo;
static PVOID ClassGlobals;
static ULONG Mode;
static UNICODE_STRING ServicePath;

static
VOID
NTAPI
ClientUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    if (DriverObject->DeviceObject != NULL)
        IoDeleteDevice(DriverObject->DeviceObject);

    DbgPrint("WdfClassUnlink: unload, mode %lu\n", Mode);
    if (Mode == 1)
    {
        /* The library first: its record of this client goes away before the class unbinds */
        WdfVersionUnbind(&ServicePath, &KmtBindInfo, (PWDF_COMPONENT_GLOBALS)KmtDriverGlobals);
        DbgPrint("WdfClassUnlink: library unbound\n");
        WdfVersionUnbindClass(&KmtBindInfo, (PWDF_COMPONENT_GLOBALS)KmtDriverGlobals, &ClassBindInfo);
        DbgPrint("WdfClassUnlink: class unbound\n");
    }
    else
    {
        WdfVersionUnbindClass(&KmtBindInfo, (PWDF_COMPONENT_GLOBALS)KmtDriverGlobals, &ClassBindInfo);
        DbgPrint("WdfClassUnlink: class unbound\n");
        WdfVersionUnbind(&ServicePath, &KmtBindInfo, (PWDF_COMPONENT_GLOBALS)KmtDriverGlobals);
        DbgPrint("WdfClassUnlink: library unbound\n");
    }
    ExFreePoolWithTag(ServicePath.Buffer, 'nUmK');
    ServicePath.Buffer = NULL;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    RTL_QUERY_REGISTRY_TABLE Table[2];
    PDEVICE_OBJECT Device;
    PWSTR Path;
    NTSTATUS Status;
    ULONG Value = 0;

    /* The string the I/O manager passes is not guaranteed to end with a NUL */
    Path = ExAllocatePoolWithTag(PagedPool, RegistryPath->Length + sizeof(WCHAR), 'nUmK');
    if (!Path)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(Path, RegistryPath->Buffer, RegistryPath->Length);
    Path[RegistryPath->Length / sizeof(WCHAR)] = UNICODE_NULL;
    RtlInitUnicodeString(&ServicePath, Path);

    Mode = 0;
    RtlZeroMemory(Table, sizeof(Table));
    Table[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    Table[0].Name = L"Mode";
    Table[0].EntryContext = &Value;
    if (NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE, Path, Table, NULL, NULL)))
        Mode = Value;

    Status = WdfVersionBind(DriverObject, RegistryPath, &KmtBindInfo, (PWDF_COMPONENT_GLOBALS *)&KmtDriverGlobals);
    if (!NT_SUCCESS(Status))
        goto Fail;

    RtlZeroMemory(&ClassBindInfo, sizeof(ClassBindInfo));
    ClassBindInfo.Size = sizeof(ClassBindInfo);
    ClassBindInfo.ClassName = (PWCHAR)L"KmtUnl";
    ClassBindInfo.Version.Major = 1;
    ClassBindInfo.Version.Minor = 1;
    ClassBindInfo.FunctionTable = ClassFunctions;
    ClassBindInfo.FunctionTableCount = RTL_NUMBER_OF(ClassFunctions);
    ClassBindInfo.ClassBindInfo = &ClassGlobals;

    Status = WdfVersionBindClass(&KmtBindInfo, (PWDF_COMPONENT_GLOBALS *)KmtDriverGlobals, &ClassBindInfo);
    Value = (ULONG)Status;
    RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, Path, L"BindStatus", REG_DWORD, &Value, sizeof(Value));
    DbgPrint("WdfClassUnlink: bind returned 0x%lx, mode %lu\n", Value, Mode);
    if (!NT_SUCCESS(Status))
    {
        /* The framework unbinds a class after a failed bind too, and that must be harmless */
        WdfVersionUnbindClass(&KmtBindInfo, (PWDF_COMPONENT_GLOBALS)KmtDriverGlobals, &ClassBindInfo);
        goto FailUnbind;
    }

    /* The I/O manager stops a driver on request only when it made a device object in DriverEntry */
    Status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &Device);
    if (!NT_SUCCESS(Status))
    {
        WdfVersionUnbindClass(&KmtBindInfo, (PWDF_COMPONENT_GLOBALS)KmtDriverGlobals, &ClassBindInfo);
        goto FailUnbind;
    }
    Device->Flags &= ~DO_DEVICE_INITIALIZING;

    DriverObject->DriverUnload = ClientUnload;
    return STATUS_SUCCESS;

FailUnbind:
    WdfVersionUnbind(RegistryPath, &KmtBindInfo, (PWDF_COMPONENT_GLOBALS)KmtDriverGlobals);
Fail:
    ExFreePoolWithTag(Path, 'nUmK');
    ServicePath.Buffer = NULL;
    return Status;
}
