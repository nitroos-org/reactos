/*
 * PROJECT:     ReactOS Win32 Base API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     User-mode scheduling (UMS)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * 64-bit programs look these functions up at run time and give up when one is missing.
 * User-mode scheduling itself is not available: every call fails with
 * ERROR_NOT_SUPPORTED, as it does on Windows 11.
 */

#include <k32.h>

#ifdef _WIN64

static
BOOL
UmsNotSupported(VOID)
{
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL
WINAPI
CreateUmsCompletionList(PVOID *UmsCompletionList)
{
    return UmsNotSupported();
}

BOOL
WINAPI
CreateUmsThreadContext(PVOID *UmsThread)
{
    return UmsNotSupported();
}

BOOL
WINAPI
DeleteUmsCompletionList(PVOID UmsCompletionList)
{
    return UmsNotSupported();
}

BOOL
WINAPI
DeleteUmsThreadContext(PVOID UmsThread)
{
    return UmsNotSupported();
}

BOOL
WINAPI
DequeueUmsCompletionListItems(PVOID UmsCompletionList, DWORD WaitTimeOut, PVOID *UmsThreadList)
{
    return UmsNotSupported();
}

BOOL
WINAPI
EnterUmsSchedulingMode(PVOID SchedulerStartupInfo)
{
    return UmsNotSupported();
}

BOOL
WINAPI
ExecuteUmsThread(PVOID UmsThread)
{
    return UmsNotSupported();
}

PVOID
WINAPI
GetCurrentUmsThread(VOID)
{
    UmsNotSupported();
    return NULL;
}

PVOID
WINAPI
GetNextUmsListItem(PVOID UmsContext)
{
    UmsNotSupported();
    return NULL;
}

BOOL
WINAPI
GetUmsCompletionListEvent(PVOID UmsCompletionList, PHANDLE UmsCompletionEvent)
{
    return UmsNotSupported();
}

BOOL
WINAPI
GetUmsSystemThreadInformation(HANDLE ThreadHandle, PVOID SystemThreadInfo)
{
    return UmsNotSupported();
}

BOOL
WINAPI
QueryUmsThreadInformation(PVOID UmsThread, ULONG UmsThreadInfoClass, PVOID UmsThreadInformation,
                          ULONG UmsThreadInformationLength, PULONG ReturnLength)
{
    return UmsNotSupported();
}

BOOL
WINAPI
SetUmsThreadInformation(PVOID UmsThread, ULONG UmsThreadInfoClass, PVOID UmsThreadInformation,
                        ULONG UmsThreadInformationLength)
{
    return UmsNotSupported();
}

BOOL
WINAPI
UmsThreadYield(PVOID SchedulerParam)
{
    return UmsNotSupported();
}

#endif /* _WIN64 */
