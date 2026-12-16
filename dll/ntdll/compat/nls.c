/*
 * PROJECT:     ReactOS NT User Mode Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NtGetNlsSectionPtr, which this system does not provide
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <ntdll.h>

#define NDEBUG
#include <debug.h>

/*
 * The code page tables are mapped by kernel32 from the sections that the base server makes and opens
 * (\NLS\NlsSectionCP<n>), with the access rules of those sections. This call does not map anything: it
 * clears both outputs and fails, so that a caller never gets a pointer and a size that were not set.
 * The outputs are written under SEH: they are the caller's pointers.
 */
NTSTATUS
NTAPI
NtGetNlsSectionPtr(
    _In_ ULONG SectionType,
    _In_ ULONG SectionData,
    _In_opt_ PVOID ContextData,
    _Out_ PVOID *SectionPointer,
    _Out_ PSIZE_T SectionSize)
{
    _SEH2_TRY
    {
        *SectionPointer = NULL;
        *SectionSize = 0;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    return STATUS_NOT_IMPLEMENTED;
}
