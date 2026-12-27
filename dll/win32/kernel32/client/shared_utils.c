/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS system libraries
 * FILE:            dll/win32/kernel32/client/utils_shared.c
 * PURPOSE:         Utility functions shared with kernel32_vista
 * PROGRAMMER:      Thomas Faber
*/

/* INCLUDES *******************************************************************/

#include <k32.h>
#include <strsafe.h>

#define NDEBUG
#include <debug.h>

/*
* @implemented
*/
DWORD
WINAPI
BaseSetLastNTError(IN NTSTATUS Status)
{
    DWORD dwErrCode;

    /* Convert from NT to Win32, then set */
    dwErrCode = RtlNtStatusToDosError(Status);
    SetLastError(dwErrCode);
    return dwErrCode;
}

/*
 * TRUE for a live console handle, and for a dead one that is a standard handle
 * of the program. Every other value of that form is left to the kernel, where a
 * handle with its two low bits set is the same handle. The standard handles are
 * compared first: they are the ones that programs write to all the time, and
 * the console server need not be asked for them.
 */
BOOL
WINAPI
BasepIsConsoleHandle(IN HANDLE Handle)
{
    PRTL_USER_PROCESS_PARAMETERS Ppb = NtCurrentPeb()->ProcessParameters;

    if (!IsConsoleHandle(Handle))
        return FALSE;

    return Handle == Ppb->StandardInput || Handle == Ppb->StandardOutput || Handle == Ppb->StandardError ||
           VerifyConsoleIoHandle(Handle);
}

/*
 * The value to give the kernel for a handle that a caller passed in, where a
 * console handle has no meaning: NULL, which names nothing, for a console
 * handle. Without its two low bits the value of a dead one is that of whatever
 * handle was opened since.
 */
HANDLE
WINAPI
NonConsoleHandle(IN HANDLE Handle)
{
    return BasepIsConsoleHandle(Handle) ? NULL : Handle;
}
