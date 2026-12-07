/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WdfClassBind test driver: a KMDF client that binds to class extensions that cannot be loaded
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * DriverEntry binds three times and records what each bind returned in values of its own service key
 * (BindStatus1..3, read by WdfClassBind_user.c):
 *   1. the class "KmtNoClass": its service, KmtNoClass0101, exists and has an image that does not exist;
 *   2. the class "KmtNoSvc": there is no service for it at all;
 *   3. the class of 1 again, after the first bind has failed.
 * Every bind must fail. DriverEntry itself returns a failure, so the driver is not left loaded.
 */

#include <ntddk.h>
#include <windef.h>
#include <fxldr.h>
#include <wdf.h>

/* Owned by wdfdriverentry */
extern WDF_BIND_INFO BindInfo;
extern PWDF_DRIVER_GLOBALS WdfDriverGlobals;

static VOID(NTAPI *ClassFunctions[1])(VOID);

static
NTSTATUS
BindClass(
    _In_ PWCHAR ClassName)
{
    WDF_CLASS_BIND_INFO ClassBindInfo;
    PVOID ClassGlobals = NULL;
    NTSTATUS Status;

    RtlZeroMemory(&ClassBindInfo, sizeof(ClassBindInfo));
    ClassBindInfo.Size = sizeof(ClassBindInfo);
    ClassBindInfo.ClassName = ClassName;
    ClassBindInfo.Version.Major = 1;
    ClassBindInfo.Version.Minor = 1;
    ClassBindInfo.FunctionTable = ClassFunctions;
    ClassBindInfo.FunctionTableCount = RTL_NUMBER_OF(ClassFunctions);
    ClassBindInfo.ClassBindInfo = &ClassGlobals;

    Status = WdfVersionBindClass(&BindInfo, (PWDF_COMPONENT_GLOBALS *)WdfDriverGlobals, &ClassBindInfo);
    /*
     * A bind that worked (not expected: there is no such class library) is undone here. After a failed bind
     * there is nothing to undo, and the same call must be harmless: the unbind of a class that was never bound.
     */
    WdfVersionUnbindClass(&BindInfo, (PWDF_COMPONENT_GLOBALS)WdfDriverGlobals, &ClassBindInfo);

    return Status;
}

static
VOID
Record(
    _In_ PCWSTR RegistryPath,
    _In_ PCWSTR ValueName,
    _In_ NTSTATUS Status)
{
    ULONG Value = (ULONG)Status;
    NTSTATUS WriteStatus;

    DbgPrint("WdfClassBind: %ls = 0x%lx\n", ValueName, Value);
    WriteStatus = RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, RegistryPath, ValueName, REG_DWORD, &Value, sizeof(Value));
    if (!NT_SUCCESS(WriteStatus))
        DbgPrint("WdfClassBind: writing %ls failed with 0x%lx\n", ValueName, WriteStatus);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    PWSTR Path;

    UNREFERENCED_PARAMETER(DriverObject);

    /* The string the I/O manager passes is not guaranteed to end with a NUL */
    Path = ExAllocatePoolWithTag(PagedPool, RegistryPath->Length + sizeof(WCHAR), 'bCdW');
    if (!Path)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(Path, RegistryPath->Buffer, RegistryPath->Length);
    Path[RegistryPath->Length / sizeof(WCHAR)] = UNICODE_NULL;

    Record(Path, L"BindStatus1", BindClass((PWCHAR)L"KmtNoClass"));
    Record(Path, L"BindStatus2", BindClass((PWCHAR)L"KmtNoSvc"));
    Record(Path, L"BindStatus3", BindClass((PWCHAR)L"KmtNoClass"));

    ExFreePoolWithTag(Path, 'bCdW');

    /* The driver has done its work, and does not stay loaded */
    return STATUS_UNSUCCESSFUL;
}
