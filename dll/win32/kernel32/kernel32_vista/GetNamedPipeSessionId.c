/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The session ids of the ends of a named pipe and the computer name of its client
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * Like GetNamedPipeClientProcessId, the functions ask the pipe for a connection attribute by name. The
 * request holds a name and the answer is a number or a short name: no pointer travels in either buffer.
 */

#include "k32_vista.h"
#include <ndk/exfuncs.h>

#define FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE CTL_CODE(FILE_DEVICE_NAMED_PIPE, 12, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* The longest client computer name the pipe file system keeps, in characters with the terminator */
#define PIPE_CLIENT_COMPUTER_NAME_MAX 17

static
NTSTATUS
QueryPipeAttribute(HANDLE Pipe, PCSTR Name, ULONG NameSize, PVOID Output, ULONG OutputSize)
{
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE Event;
    NTSTATUS Status;

    /* the request is answered at once; a private event is for a handle that says pending all the same */
    Status = NtCreateEvent(&Event, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE);
    if (NT_SUCCESS(Status))
    {
        Status = NtFsControlFile(NonConsoleHandle(Pipe), Event, NULL, NULL, &IoStatusBlock,
                                 FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE, (PVOID)Name, NameSize, Output, OutputSize);
        if (Status == STATUS_PENDING)
        {
            Status = NtWaitForSingleObject(Event, FALSE, NULL);
            if (NT_SUCCESS(Status))
                Status = IoStatusBlock.Status;
        }
        NtClose(Event);
    }
    return Status;
}

static
BOOL
GetPipeAttribute(HANDLE Pipe, PCSTR Name, ULONG NameSize, PVOID Output, ULONG OutputSize)
{
    NTSTATUS Status = QueryPipeAttribute(Pipe, Name, NameSize, Output, OutputSize);

    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }
    return TRUE;
}

/***********************************************************************
 *           GetNamedPipeClientSessionId  (KERNEL32.@)
 *
 * The result pointer is not checked: the value is stored through it after the query succeeded.
 */
BOOL
WINAPI
GetNamedPipeClientSessionId(HANDLE Pipe, PULONG ClientSessionId)
{
    ULONG Value;

    if (!GetPipeAttribute(Pipe, "ClientSessionId", sizeof("ClientSessionId"), &Value, sizeof(Value)))
        return FALSE;
    *ClientSessionId = Value;
    return TRUE;
}

/***********************************************************************
 *           GetNamedPipeServerSessionId  (KERNEL32.@)
 */
BOOL
WINAPI
GetNamedPipeServerSessionId(HANDLE Pipe, PULONG ServerSessionId)
{
    if (!ServerSessionId)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    return GetPipeAttribute(Pipe, "ServerSessionId", sizeof("ServerSessionId"), ServerSessionId, sizeof(*ServerSessionId));
}

/* The name of the client in Name (terminated); FALSE with the last error set when there is none. A pipe
 * whose client was opened on this machine has no name: ERROR_PIPE_LOCAL. */
static
BOOL
GetClientComputerName(HANDLE Pipe, WCHAR Name[PIPE_CLIENT_COMPUTER_NAME_MAX])
{
    NTSTATUS Status;

    RtlZeroMemory(Name, PIPE_CLIENT_COMPUTER_NAME_MAX * sizeof(WCHAR));
    Status = QueryPipeAttribute(Pipe, "ClientComputerName", sizeof("ClientComputerName"),
                                Name, PIPE_CLIENT_COMPUTER_NAME_MAX * sizeof(WCHAR));
    if (!NT_SUCCESS(Status))
    {
        SetLastError(Status == STATUS_NOT_FOUND ? ERROR_PIPE_LOCAL : RtlNtStatusToDosError(Status));
        return FALSE;
    }
    Name[PIPE_CLIENT_COMPUTER_NAME_MAX - 1] = UNICODE_NULL;
    return TRUE;
}

/***********************************************************************
 *           GetNamedPipeClientComputerNameW  (KERNEL32.@)
 *
 * ClientComputerNameLength is the size of the buffer in bytes. The pipe is asked first, whatever the buffer
 * and its size; the buffer is written only for a name that fits.
 */
BOOL
WINAPI
GetNamedPipeClientComputerNameW(HANDLE Pipe, LPWSTR ClientComputerName, ULONG ClientComputerNameLength)
{
    WCHAR Name[PIPE_CLIENT_COMPUTER_NAME_MAX];
    SIZE_T Size;

    if (!GetClientComputerName(Pipe, Name))
        return FALSE;

    Size = (wcslen(Name) + 1) * sizeof(WCHAR);
    if (!ClientComputerName || ClientComputerNameLength < Size)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    RtlCopyMemory(ClientComputerName, Name, Size);
    return TRUE;
}

/***********************************************************************
 *           GetNamedPipeClientComputerNameA  (KERNEL32.@)
 *
 * ClientComputerNameLength is the size of the buffer in bytes. A size of 0 is refused before the pipe is
 * asked. The name is converted with the ANSI code page; a name that does not fit gives
 * ERROR_INSUFFICIENT_BUFFER and nothing is written beyond the buffer.
 */
BOOL
WINAPI
GetNamedPipeClientComputerNameA(HANDLE Pipe, LPSTR ClientComputerName, ULONG ClientComputerNameLength)
{
    WCHAR Name[PIPE_CLIENT_COMPUTER_NAME_MAX];
    int Length;

    if (ClientComputerNameLength == 0)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    if (!GetClientComputerName(Pipe, Name))
        return FALSE;

    if (!ClientComputerName)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    Length = WideCharToMultiByte(CP_ACP, 0, Name, -1, ClientComputerName,
                                 (int)min(ClientComputerNameLength, (ULONG)MAXLONG), NULL, NULL);
    if (Length == 0)
    {
        if (GetLastError() == ERROR_SUCCESS)
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    return TRUE;
}
