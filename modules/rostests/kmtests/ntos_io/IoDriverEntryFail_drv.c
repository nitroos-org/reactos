/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoDriverEntryFail test driver: a driver whose DriverEntry fails
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * DriverEntry counts its runs in the value RunCount of its own service key (read by IoDriverEntryFail_user.c)
 * and fails. A driver that fails its DriverEntry is not left loaded, so the next start must run it again.
 */

#include <ntddk.h>

#define TAG_PATH 'FEoI'

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    PWSTR Path;
    ULONG Count = 0;
    NTSTATUS Status;
    RTL_QUERY_REGISTRY_TABLE Query[2];

    UNREFERENCED_PARAMETER(DriverObject);

    /* The string the I/O manager passes is not guaranteed to end with a NUL */
    Path = ExAllocatePoolWithTag(PagedPool, RegistryPath->Length + sizeof(WCHAR), TAG_PATH);
    if (!Path)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(Path, RegistryPath->Buffer, RegistryPath->Length);
    Path[RegistryPath->Length / sizeof(WCHAR)] = UNICODE_NULL;

    RtlZeroMemory(Query, sizeof(Query));
    Query[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    Query[0].Name = L"RunCount";
    Query[0].EntryContext = &Count;
    Status = RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE, Path, Query, NULL, NULL);
    if (!NT_SUCCESS(Status))
        Count = 0;

    Count++;
    Status = RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, Path, L"RunCount", REG_DWORD, &Count, sizeof(Count));
    DbgPrint("IoDriverEntryFail: run %lu (registry write 0x%lx)\n", Count, Status);

    ExFreePoolWithTag(Path, TAG_PATH);

    /* The driver does not stay loaded */
    return STATUS_UNSUCCESSFUL;
}
