/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A ReadConsole request that ends before the fields its wait function reads, waits and is then
 *              completed: the server answers and keeps running, and the reply is that of a whole request with
 *              zero in those fields
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <apitest.h>
#include <ndk/ntndk.h>
#include <wingdi.h>
#include <wincon.h>
#define VK_RETURN 0x0D
#define KL_NAMELENGTH 9
#include <reactos/wincon_undoc.h>
#include <reactos/subsys/csr/csrmsg.h>
#include <reactos/subsys/win/conmsg.h>
#include <stdio.h>
#include <string.h>

typedef struct _RAW
{
    HANDLE Port;
    HANDLE Input;
    BOOL Short;
    NTSTATUS Sent;
    CONSOLE_API_MESSAGE Reply;
} RAW;

/* the connection of the process to the subsystem server: the Port handle that answers a whole request of an API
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
        /* the first port is the one: a later one is not sent anything */
        return (NT_SUCCESS(Status) && Message.Status == STATUS_ILLEGAL_FUNCTION) ? (HANDLE)(ULONG_PTR)Handle : NULL;
    }
    return NULL;
}

static DWORD WINAPI RawReadThread(PVOID Param)
{
    RAW *Raw = Param;
    CONSOLE_API_MESSAGE Request;
    ULONG Length;

    /* what is not sent is 0xCC here: the server must not see it */
    memset(&Request, 0xCC, sizeof(Request));
    memset(&Request.Header, 0, sizeof(Request.Header));
    Request.CsrCaptureData = NULL;
    Request.ApiNumber = CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepReadConsole);
    Request.Status = 0;
    Request.Reserved = 0;
    memset(&Request.Data.ReadConsoleRequest, 0, sizeof(Request.Data.ReadConsoleRequest));
    Request.Data.ReadConsoleRequest.ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    Request.Data.ReadConsoleRequest.InputHandle = Raw->Input;


    if (Raw->Short)
        Length = FIELD_OFFSET(CONSOLE_API_MESSAGE, Data.ReadConsoleRequest.NumBytes) + sizeof(ULONG);
    else
        Length = FIELD_OFFSET(CONSOLE_API_MESSAGE, Data) + sizeof(CONSOLE_READCONSOLE);
    Request.Header.u1.s1.TotalLength = (CSHORT)Length;
    Request.Header.u1.s1.DataLength = (CSHORT)(Length - sizeof(PORT_MESSAGE));

    memset(&Raw->Reply, 0, sizeof(Raw->Reply));
    Raw->Sent = NtRequestWaitReplyPort(Raw->Port, &Request.Header, &Raw->Reply.Header);
    return 0;
}

/* a line read that took no bytes leaves its line end for the next read: take it */
static void Drain(HANDLE In)
{
    INPUT_RECORD Record[2];
    WCHAR Buffer[16];
    DWORD Written, Count, i;

    for (i = 0; i < 2; i++)
    {
        memset(Record, 0, sizeof(Record));
        Record[0].EventType = KEY_EVENT;
        Record[0].Event.KeyEvent.bKeyDown = TRUE;
        Record[0].Event.KeyEvent.wRepeatCount = 1;
        Record[0].Event.KeyEvent.wVirtualKeyCode = VK_RETURN;
        Record[0].Event.KeyEvent.uChar.UnicodeChar = L'\r';
        Record[1] = Record[0];
        Record[1].Event.KeyEvent.bKeyDown = FALSE;
        WriteConsoleInputW(In, Record, 2, &Written);
        ReadConsoleW(In, Buffer, ARRAYSIZE(Buffer), &Count, NULL);
        FlushConsoleInputBuffer(In);
    }
}

static BOOL CallRaw(RAW *Raw, HANDLE In, BOOL Short)
{
    INPUT_RECORD Record[2];
    DWORD Written, Wait;
    HANDLE Thread;

    Raw->Short = Short;
    FlushConsoleInputBuffer(In);
    Thread = CreateThread(NULL, 0, RawReadThread, Raw, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        return FALSE;

    Wait = WaitForSingleObject(Thread, 500);
    trace("%s: wait %lu sent 0x%lx status 0x%lx bytes %lu\n", Short ? "short" : "whole", Wait, Raw->Sent, Raw->Reply.Status, Raw->Reply.Data.ReadConsoleRequest.NumBytes);
    ok(Wait == WAIT_TIMEOUT, "the %s request returned without input (sent 0x%lx, status 0x%lx)\n",
       Short ? "short" : "whole", Raw->Sent, Raw->Reply.Status);

    memset(Record, 0, sizeof(Record));
    Record[0].EventType = KEY_EVENT;
    Record[0].Event.KeyEvent.bKeyDown = TRUE;
    Record[0].Event.KeyEvent.wRepeatCount = 1;
    Record[0].Event.KeyEvent.wVirtualKeyCode = VK_RETURN;
    Record[0].Event.KeyEvent.wVirtualScanCode = 0;
    Record[0].Event.KeyEvent.uChar.UnicodeChar = L'\r';
    Record[1] = Record[0];
    Record[1].Event.KeyEvent.bKeyDown = FALSE;
    WriteConsoleInputW(In, Record, 2, &Written);

    Wait = WaitForSingleObject(Thread, 15000);
    ok(Wait == WAIT_OBJECT_0, "the %s request did not complete after input: %lu\n", Short ? "short" : "whole", Wait);
    CloseHandle(Thread);
    FlushConsoleInputBuffer(In);
    if (Wait == WAIT_OBJECT_0)
        Drain(In);
    return Wait == WAIT_OBJECT_0;
}

START_TEST(ShortWait)
{
    HANDLE In;
    DWORD OldMode;
    RAW Whole, Short;
    CSR_API_MESSAGE Ping;
    HANDLE Port = FindApiPort();
    NTSTATUS Status;

    In = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                     OPEN_EXISTING, 0, NULL);
    if (!Port || In == INVALID_HANDLE_VALUE)
    {
        skip("no connection to the subsystem server or no console (%lu)\n", GetLastError());
        if (In != INVALID_HANDLE_VALUE) CloseHandle(In);
        return;
    }
    GetConsoleMode(In, &OldMode);
    SetConsoleMode(In, ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT);

    memset(&Whole, 0, sizeof(Whole));
    memset(&Short, 0, sizeof(Short));
    Whole.Port = Short.Port = Port;
    Whole.Input = Short.Input = In;

    if (CallRaw(&Whole, In, FALSE) && CallRaw(&Short, In, TRUE))
    {
        ok(NT_SUCCESS(Whole.Sent) && NT_SUCCESS(Short.Sent), "sent 0x%lx and 0x%lx\n", Whole.Sent, Short.Sent);
        ok(Short.Reply.Status == Whole.Reply.Status, "the short request was answered with 0x%lx, the whole with 0x%lx\n",
           Short.Reply.Status, Whole.Reply.Status);
        ok(Short.Reply.Data.ReadConsoleRequest.NumBytes == Whole.Reply.Data.ReadConsoleRequest.NumBytes,
           "the short request returned %lu bytes, the whole %lu\n",
           Short.Reply.Data.ReadConsoleRequest.NumBytes, Whole.Reply.Data.ReadConsoleRequest.NumBytes);
    }

    /* the server still answers */
    memset(&Ping, 0, sizeof(Ping));
    Ping.Header.u1.s1.TotalLength = FIELD_OFFSET(CSR_API_MESSAGE, Data);
    Ping.Header.u1.s1.DataLength = FIELD_OFFSET(CSR_API_MESSAGE, Data) - sizeof(PORT_MESSAGE);
    Ping.ApiNumber = CSR_CREATE_API_NUMBER(0x7f, 0);
    Status = NtRequestWaitReplyPort(Port, &Ping.Header, &Ping.Header);
    ok(NT_SUCCESS(Status) && Ping.Status == STATUS_ILLEGAL_FUNCTION, "a request after them returned 0x%lx, answered 0x%lx\n",
       Status, Ping.Status);

    SetConsoleMode(In, OldMode);
    CloseHandle(In);
}
