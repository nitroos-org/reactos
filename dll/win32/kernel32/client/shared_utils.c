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
 * The value to give the kernel for a handle that a caller passed in, where a
 * console handle has no meaning: NULL, which names nothing, for a live console
 * handle and for a dead one that is a standard handle of the program. Without
 * its two low bits the value of a dead console handle is that of whatever
 * handle was opened since. Every other value goes to the kernel as it is, since
 * a handle with its low bits set is the same handle there.
 */
HANDLE
WINAPI
NonConsoleHandle(IN HANDLE Handle)
{
    PRTL_USER_PROCESS_PARAMETERS Ppb = NtCurrentPeb()->ProcessParameters;

    if (!IsConsoleHandle(Handle))
        return Handle;

    if (Handle == Ppb->StandardInput || Handle == Ppb->StandardOutput || Handle == Ppb->StandardError ||
        VerifyConsoleIoHandle(Handle))
    {
        return NULL;
    }

    return Handle;
}
