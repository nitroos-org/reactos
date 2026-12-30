/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The subsystem server does not run an API function for a datagram of another process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <apitest.h>
#include <ndk/ntndk.h>
#include <reactos/subsys/csr/csrmsg.h>
#include <reactos/subsys/win/basemsg.h>
#include <stdio.h>
#include <string.h>

#define DATAGRAMS 64

/* Each request for the number of a temporary file takes the next one of a counter that all processes share.
   The request has no pointer in it. */
static void SetUpRequest(CSR_API_MESSAGE *Message)
{
    memset(Message, 0, sizeof(*Message));
    Message->Header.u1.s1.TotalLength = sizeof(BASE_API_MESSAGE);
    Message->Header.u1.s1.DataLength = sizeof(BASE_API_MESSAGE) - sizeof(PORT_MESSAGE);
    Message->ApiNumber = CSR_CREATE_API_NUMBER(BASESRV_SERVERDLL_INDEX, BasepGetTempFile);
}

static BOOL NextNumber(HANDLE Port, ULONG *Number)
{
    CSR_API_MESSAGE Message;
    NTSTATUS Status;

    SetUpRequest(&Message);
    Status = NtRequestWaitReplyPort(Port, &Message.Header, &Message.Header);
    if (!NT_SUCCESS(Status))
        return FALSE;
    *Number = ((PBASE_API_MESSAGE)&Message)->Data.GetTempFileRequest.UniqueID;
    /* the function returns the number as its status too */
    return (ULONG)Message.Status == *Number;
}

/* the handle of the process's connection to the server: the one port handle that answers a request of an API
   number no server DLL has with STATUS_ILLEGAL_FUNCTION */
static HANDLE FindApiPort(void)
{
    ULONG Handle;

    for (Handle = 4; Handle < 0x4000; Handle += 4)
    {
        BYTE Buffer[512];
        POBJECT_TYPE_INFORMATION Type = (POBJECT_TYPE_INFORMATION)Buffer;
        CSR_API_MESSAGE Message;
        NTSTATUS Status;

        if (!NT_SUCCESS(NtQueryObject((HANDLE)(ULONG_PTR)Handle, ObjectTypeInformation, Buffer, sizeof(Buffer), NULL)))
            continue;
        if (Type->TypeName.Length != 4 * sizeof(WCHAR) || _wcsnicmp(Type->TypeName.Buffer, L"Port", 4))
            continue;

        memset(&Message, 0, sizeof(Message));
        Message.Header.u1.s1.TotalLength = FIELD_OFFSET(CSR_API_MESSAGE, Data);
        Message.Header.u1.s1.DataLength = FIELD_OFFSET(CSR_API_MESSAGE, Data) - sizeof(PORT_MESSAGE);
        Message.ApiNumber = CSR_CREATE_API_NUMBER(0x7f, 0);
        Status = NtRequestWaitReplyPort((HANDLE)(ULONG_PTR)Handle, &Message.Header, &Message.Header);
        if (NT_SUCCESS(Status) && Message.Status == STATUS_ILLEGAL_FUNCTION)
            return (HANDLE)(ULONG_PTR)Handle;
    }
    return NULL;
}

static LONG s_Sent;

static ULONG NTAPI SendDatagrams(PVOID Port)
{
    CSR_API_MESSAGE Message;
    ULONG i;

    for (i = 0; i < DATAGRAMS; i++)
    {
        SetUpRequest(&Message);
        if (NT_SUCCESS(NtRequestPort(Port, &Message.Header)))
            InterlockedIncrement(&s_Sent);
    }
    RtlExitUserThread(0);
    return 0;
}

/* How far the counter goes on between two requests, with the datagrams in between */
static void TestThread(HANDLE Port, BOOL Known)
{
    ULONG Before = 0, After = 0, Steps;
    HANDLE Thread = NULL;
    NTSTATUS Status;

    s_Sent = 0;
    ok(NextNumber(Port, &Before), "the first request failed\n");

    if (Known)
        Thread = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)SendDatagrams, Port, 0, NULL);
    else
    {
        /* made without kernel32: nothing announces it to the server */
        Status = RtlCreateUserThread(NtCurrentProcess(), NULL, FALSE, 0, 0, 0,
                                     (PTHREAD_START_ROUTINE)SendDatagrams, Port, &Thread, NULL);
        ok(NT_SUCCESS(Status), "RtlCreateUserThread: 0x%lx\n", Status);
    }
    ok(Thread != NULL, "no thread\n");
    if (!Thread)
        return;
    ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "the thread did not end\n");
    CloseHandle(Thread);
    ok(s_Sent == DATAGRAMS, "%ld datagrams sent\n", s_Sent);

    /* the server may still be busy with them */
    Sleep(500);
    ok(NextNumber(Port, &After), "the second request failed\n");
    Steps = (After - Before) & 0xFFFF;
    /* another process may ask for a number at the same time */
    ok(Steps >= 1 && Steps < DATAGRAMS / 2, "%s thread: the counter went from %lu to %lu\n",
       Known ? "known" : "unknown", Before, After);
}

START_TEST(ForeignDatagram)
{
    HANDLE Port = FindApiPort();
    ULONG First = 0, Second = 0;

    if (!Port)
    {
        skip("the connection to the subsystem server was not found\n");
        return;
    }

    /* requests are served, each takes a number */
    ok(NextNumber(Port, &First) && NextNumber(Port, &Second), "a request failed\n");
    ok(((Second - First) & 0xFFFF) >= 1, "the counter stays at %lu\n", First);

    TestThread(Port, TRUE);
    TestThread(Port, FALSE);
}
