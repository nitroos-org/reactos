/*
 * PROJECT:         ReactOS EventLog Service
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            base/services/eventlog/logport.c
 * PURPOSE:         LPC Port Interface support
 * COPYRIGHT:       Copyright 2002 Eric Kohl
 *                  Copyright 2005 Saveliy Tretiakov
 */

/* INCLUDES *****************************************************************/

#include "eventlog.h"
#include <ndk/lpcfuncs.h>
#include <iolog/iolog.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS ******************************************************************/

static HANDLE ConnectPortHandle = NULL;
static HANDLE MessagePortHandle = NULL;
extern BOOL onLiveCD;

/* The kernel sends its error log packets from a system worker thread. */
#define SYSTEM_PROCESS_ID   4

/* FUNCTIONS ****************************************************************/

/*
 * Check that every offset, length and count in an error log datagram lies
 * inside the data that was received. DataLength is the number of bytes that
 * follow the PORT_MESSAGE header.
 */
static BOOLEAN
IsValidErrorMessage(
    _In_ PELF_API_MSG Message,
    _In_ ULONG DataLength,
    _Out_ PULONG NumberOfStrings)
{
    const ULONG Prefix = FIELD_OFFSET(ELF_API_MSG, IoErrorMessage) -
                         FIELD_OFFSET(ELF_API_MSG, Unknown[0]);
    const ULONG HeaderLength = FIELD_OFFSET(IO_ERROR_LOG_MESSAGE, EntryData.DumpData);
    PIO_ERROR_LOG_MESSAGE ErrorMessage = &Message->IoErrorMessage;
    ULONG MsgLength, Offset, Length, i;
    PWCHAR Chars;

    if (DataLength > PORT_MAXIMUM_MESSAGE_LENGTH - sizeof(PORT_MESSAGE))
        return FALSE;
    if (DataLength < Prefix + HeaderLength)
        return FALSE;
    MsgLength = DataLength - Prefix;

    /* Dump data */
    if (ErrorMessage->EntryData.DumpDataSize > MsgLength - HeaderLength)
        return FALSE;

    /* Driver name (the length counts the terminating NULL) */
    Length = ErrorMessage->DriverNameLength;
    if (Length > sizeof(UNICODE_NULL))
    {
        Offset = ErrorMessage->DriverNameOffset;
        if ((Length & 1) || (Offset & 1) || Offset > MsgLength || Length > MsgLength - Offset)
            return FALSE;
        Chars = (PWCHAR)((ULONG_PTR)ErrorMessage + Offset);
        if (Chars[Length / sizeof(WCHAR) - 1] != UNICODE_NULL)
            return FALSE;
    }

    /* Strings: the kernel cuts the strings of a packet that does not fit, so only the strings that end with a
       NULL inside the message are counted */
    *NumberOfStrings = 0;
    if (ErrorMessage->EntryData.NumberOfStrings != 0)
    {
        Offset = ErrorMessage->EntryData.StringOffset;
        if ((Offset & 1) || Offset > MsgLength)
            return FALSE;
        Length = (MsgLength - Offset) / sizeof(WCHAR); /* characters left */
        Chars = (PWCHAR)((ULONG_PTR)ErrorMessage + Offset);
        for (i = 0; i < ErrorMessage->EntryData.NumberOfStrings; i++)
        {
            ULONG n = 0;
            while (n < Length && Chars[n] != UNICODE_NULL)
                n++;
            if (n == Length)
                break;
            n++;
            Chars += n;
            Length -= n;
            (*NumberOfStrings)++;
        }
    }

    return TRUE;
}

NTSTATUS WINAPI PortThreadRoutine(PVOID Param)
{
    NTSTATUS Status;

    Status = InitLogPort();
    if (!NT_SUCCESS(Status))
        return Status;

    for (;;)
    {
        Status = AcceptLogPortClient();
        if (!NT_SUCCESS(Status))
            break;

        /* Returns success when the client has closed its end of the connection */
        Status = ProcessPortMessage();

        /* A communication port without a client is not received on again: close it and listen for the next one */
        NtClose(MessagePortHandle);
        MessagePortHandle = NULL;

        if (!NT_SUCCESS(Status))
            break;
    }

    NtClose(ConnectPortHandle);
    ConnectPortHandle = NULL;

    return Status;
}

NTSTATUS InitLogPort(VOID)
{
    NTSTATUS Status;
    UNICODE_STRING PortName = RTL_CONSTANT_STRING(ELF_PORT_NAME);
    OBJECT_ATTRIBUTES ObjectAttributes;

    ConnectPortHandle = NULL;
    MessagePortHandle = NULL;

    InitializeObjectAttributes(&ObjectAttributes, &PortName, 0, NULL, NULL);

    Status = NtCreatePort(&ConnectPortHandle,
                          &ObjectAttributes,
                          0,
                          PORT_MAXIMUM_MESSAGE_LENGTH, // IO_ERROR_LOG_MESSAGE_LENGTH,
                          2 * PAGE_SIZE);
    if (!NT_SUCCESS(Status))
        DPRINT1("NtCreatePort() failed (Status %lx)\n", Status);

    return Status;
}

/* Waits for the kernel to connect. MessagePortHandle is the connection on success. */
NTSTATUS AcceptLogPortClient(VOID)
{
    NTSTATUS Status;
    PORT_MESSAGE Request;
    HANDLE RefusedPortHandle;

    for (;;)
    {
        Status = NtListenPort(ConnectPortHandle, &Request);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("NtListenPort() failed (Status %lx)\n", Status);
            return Status;
        }

        /* Only the kernel (System process) reports driver errors on this port */
        if (Request.ClientId.UniqueProcess != (HANDLE)(ULONG_PTR)SYSTEM_PROCESS_ID)
        {
            DPRINT1("Refusing a connection from process %p\n", Request.ClientId.UniqueProcess);
            Status = NtAcceptConnectPort(&RefusedPortHandle, ConnectPortHandle,
                                         &Request, FALSE, NULL, NULL);
            if (!NT_SUCCESS(Status))
            {
                /* The client is gone already; the port stays open for the kernel */
                DPRINT1("NtAcceptConnectPort(FALSE) failed (Status %lx)\n", Status);
            }
            continue;
        }

        Status = NtAcceptConnectPort(&MessagePortHandle, ConnectPortHandle,
                                     &Request, TRUE, NULL, NULL);
        if (!NT_SUCCESS(Status))
        {
            /* The client is gone already; wait for the next one */
            DPRINT1("NtAcceptConnectPort() failed (Status %lx)\n", Status);
            MessagePortHandle = NULL;
            continue;
        }

        Status = NtCompleteConnectPort(MessagePortHandle);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("NtCompleteConnectPort() failed (Status %lx)\n", Status);
            NtClose(MessagePortHandle);
            MessagePortHandle = NULL;
            continue;
        }

        return STATUS_SUCCESS;
    }
}

NTSTATUS ProcessPortMessage(VOID)
{
    NTSTATUS Status;
    PLOGFILE SystemLog = NULL;
    UCHAR Buffer[PORT_MAXIMUM_MESSAGE_LENGTH]; // IO_ERROR_LOG_MESSAGE_LENGTH
    PELF_API_MSG Message = (PELF_API_MSG)Buffer;
    PIO_ERROR_LOG_MESSAGE ErrorMessage;
    PEVENTLOGRECORD LogBuffer;
    SIZE_T RecSize;
    ULONG Time, NumberOfStrings;
    USHORT EventType;
    UNICODE_STRING SourceName, ComputerName;
    DWORD dwComputerNameLength;
    WCHAR szComputerName[MAX_COMPUTERNAME_LENGTH + 1];

    DPRINT("ProcessPortMessage() called\n");

    SystemLog = LogfListItemByName(L"System");

    while (TRUE)
    {
        Status = NtReplyWaitReceivePort(MessagePortHandle,
                                        NULL,
                                        NULL,
                                        &Message->Header);

        /* A client that closed its port before this call leaves no LPC_PORT_CLOSED message to receive here */
        if (Status == STATUS_PORT_DISCONNECTED)
        {
            DPRINT("Port disconnected\n");
            return STATUS_SUCCESS;
        }

        if (!NT_SUCCESS(Status))
        {
            DPRINT1("NtReplyWaitReceivePort() failed (Status %lx)\n", Status);
            break;
        }

        DPRINT("Received message\n");

        if (Message->Header.u2.s2.Type == LPC_PORT_CLOSED)
        {
            DPRINT("Port closed\n");
            return STATUS_SUCCESS;
        }

        if (Message->Header.u2.s2.Type == LPC_REQUEST)
        {
            DPRINT("Received request\n");
        }
        else if (Message->Header.u2.s2.Type == LPC_CONNECTION_REQUEST)
        {
            /* A receive on the communication port takes these too: there is one client at a time, and the
             * sender of a second request waits until it is answered */
            HANDLE RefusedPortHandle;

            DPRINT1("Refusing a second connection, from process %p\n", Message->Header.ClientId.UniqueProcess);
            Status = NtAcceptConnectPort(&RefusedPortHandle, ConnectPortHandle,
                                         &Message->Header, FALSE, NULL, NULL);
            if (!NT_SUCCESS(Status))
                DPRINT1("NtAcceptConnectPort(FALSE) failed (Status %lx)\n", Status);
        }
        else if (Message->Header.u2.s2.Type == LPC_DATAGRAM)
        {
            DPRINT("Received datagram (0x%x, 0x%x)\n",
                   Message->Unknown[0], Message->Unknown[1]);
            ErrorMessage = &Message->IoErrorMessage;

            // ASSERT(ErrorMessage->Type == IO_TYPE_ERROR_MESSAGE);

            /* Ignore a datagram whose fields do not fit what was received */
            if (!IsValidErrorMessage(Message, Message->Header.u1.s1.DataLength, &NumberOfStrings))
            {
                DPRINT1("Dropping a malformed error log datagram\n");
                continue;
            }

            RtlInitEmptyUnicodeString(&SourceName, NULL, 0);
            if (ErrorMessage->DriverNameLength > sizeof(UNICODE_NULL)) // DriverNameLength counts NULL-terminator
            {
                SourceName.Buffer = (PWSTR)((ULONG_PTR)ErrorMessage + ErrorMessage->DriverNameOffset);
                SourceName.MaximumLength = ErrorMessage->DriverNameLength;
                SourceName.Length = SourceName.MaximumLength - sizeof(UNICODE_NULL);
            }

            dwComputerNameLength = ARRAYSIZE(szComputerName);
            if (!GetComputerNameW(szComputerName, &dwComputerNameLength))
                szComputerName[0] = L'\0';

            RtlInitUnicodeString(&ComputerName, szComputerName);

            RtlTimeToSecondsSince1970(&ErrorMessage->TimeStamp, &Time);

            /* Set the event type based on the error code severity */
            EventType = (USHORT)(ErrorMessage->EntryData.ErrorCode >> 30);
            if (EventType == STATUS_SEVERITY_SUCCESS)
            {
                EventType = EVENTLOG_SUCCESS;
            }
            else if (EventType == STATUS_SEVERITY_INFORMATIONAL) // NT_INFORMATION
            {
                EventType = EVENTLOG_INFORMATION_TYPE;
            }
            else if (EventType == STATUS_SEVERITY_WARNING)       // NT_WARNING
            {
                EventType = EVENTLOG_WARNING_TYPE;
            }
            else if (EventType == STATUS_SEVERITY_ERROR)         // NT_ERROR
            {
                EventType = EVENTLOG_ERROR_TYPE;
            }
            else
            {
                /* Unknown severity, set to error */
                EventType = EVENTLOG_ERROR_TYPE;
            }

            /*
             * The data being saved consists of the IO_ERROR_LOG_PACKET structure
             * header, plus the additional raw data from the driver.
             */
            LogBuffer = LogfAllocAndBuildNewRecord(
                            &RecSize,
                            Time,
                            EventType,
                            ErrorMessage->EntryData.EventCategory,
                            ErrorMessage->EntryData.ErrorCode,
                            &SourceName,
                            &ComputerName,
                            0,
                            NULL,
                            NumberOfStrings,
                            (NumberOfStrings != 0)
                                ? (PWSTR)((ULONG_PTR)ErrorMessage +
                                          ErrorMessage->EntryData.StringOffset)
                                : NULL,
                            FIELD_OFFSET(IO_ERROR_LOG_PACKET, DumpData) +
                                ErrorMessage->EntryData.DumpDataSize,
                            (PVOID)&ErrorMessage->EntryData);
            if (LogBuffer == NULL)
            {
                DPRINT1("LogfAllocAndBuildNewRecord failed!\n");
                // return STATUS_NO_MEMORY;
                continue;
            }

            if (!onLiveCD && SystemLog)
            {
                Status = LogfWriteRecord(SystemLog, LogBuffer, RecSize);
                if (!NT_SUCCESS(Status))
                {
                    DPRINT1("ERROR writing to event log `%S' (Status 0x%08lx)\n",
                            SystemLog->LogName, Status);
                }
            }
            else
            {
                DPRINT1("\n--- EVENTLOG RECORD ---\n");
                PRINT_RECORD(LogBuffer);
                DPRINT1("\n");
            }

            LogfFreeRecord(LogBuffer);
        }
    }

    return Status;
}
