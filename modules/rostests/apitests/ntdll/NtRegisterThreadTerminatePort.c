/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for NtRegisterThreadTerminatePort: the port's reference and message when the thread ends
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@e2b.dev>
 *
 * A thread that registered a termination port holds a reference on the port until it ends;
 * its exit sends the port one LPC_CLIENT_DIED message and drops the reference. The second
 * round uses a port name that a Debug kernel recognizes (PsDbgExitReentry...): it ends the
 * thread once more during its exit, right after the termination ports were notified, as user
 * code called back from the rest of the exit does when it ends the thread or its process. The
 * exit must not start again: the port keeps its count, gets one message, and the thread keeps
 * its exit status. On a Release kernel both rounds are the same.
 */

#include "precomp.h"

#define TEST_EXIT_STATUS ((NTSTATUS)0x12345678)
#define TEST_WAIT_MS 10000
#define TEST_MARKER 0x4b52414d

typedef struct _TEST_MESSAGE
{
    PORT_MESSAGE Header;
    UCHAR Data[32];
} TEST_MESSAGE, *PTEST_MESSAGE;

typedef struct _TEST_CONTEXT
{
    UNICODE_STRING Name;
    HANDLE RegisteredEvent;
    HANDLE ClientPort;
    NTSTATUS ConnectStatus;
    NTSTATUS RegisterStatus;
    ULONG CountBefore;
    ULONG CountRegistered;
} TEST_CONTEXT, *PTEST_CONTEXT;

static
BOOLEAN
GetPointerCount(
    _In_ HANDLE Handle,
    _Out_ PULONG Count)
{
    OBJECT_BASIC_INFORMATION Info;

    if (!NT_SUCCESS(NtQueryObject(Handle, ObjectBasicInformation, &Info, sizeof(Info), NULL)))
        return FALSE;
    *Count = Info.PointerCount;
    return TRUE;
}

static
ULONG
NTAPI
ClientThread(
    _In_ PVOID Parameter)
{
    PTEST_CONTEXT Context = Parameter;
    SECURITY_QUALITY_OF_SERVICE SecurityQos;

    SecurityQos.Length = sizeof(SecurityQos);
    SecurityQos.ImpersonationLevel = SecurityIdentification;
    SecurityQos.EffectiveOnly = TRUE;
    SecurityQos.ContextTrackingMode = SECURITY_STATIC_TRACKING;

    Context->ConnectStatus = NtConnectPort(&Context->ClientPort, &Context->Name, &SecurityQos,
                                           NULL, NULL, NULL, NULL, NULL);
    if (NT_SUCCESS(Context->ConnectStatus))
    {
        GetPointerCount(Context->ClientPort, &Context->CountBefore);
        Context->RegisterStatus = NtRegisterThreadTerminatePort(Context->ClientPort);
        GetPointerCount(Context->ClientPort, &Context->CountRegistered);
    }
    NtSetEvent(Context->RegisteredEvent, NULL);

    /* The thread ends itself, as ExitThread does after the DLLs were told */
    NtTerminateThread(NtCurrentThread(), TEST_EXIT_STATUS);
    return (ULONG)STATUS_UNSUCCESSFUL;
}

static
VOID
TestTerminatePort(
    _In_ PCWSTR Prefix)
{
    WCHAR NameBuffer[64];
    TEST_CONTEXT Context;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE ConnectionPort = NULL, ServerPort = NULL, Thread = NULL;
    CLIENT_ID ClientId;
    TEST_MESSAGE Message;
    THREAD_BASIC_INFORMATION ThreadInfo;
    NTSTATUS Status;
    ULONG CountAfter = 0, Died = 0, Other = 0;

    RtlZeroMemory(&Context, sizeof(Context));
    StringCchPrintfW(NameBuffer, RTL_NUMBER_OF(NameBuffer), L"\\%s%lu", Prefix, GetCurrentProcessId());
    RtlInitUnicodeString(&Context.Name, NameBuffer);

    Status = NtCreateEvent(&Context.RegisteredEvent, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    InitializeObjectAttributes(&ObjectAttributes, &Context.Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreatePort(&ConnectionPort, &ObjectAttributes, 0, sizeof(TEST_MESSAGE), 0);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    /* Not a kernel32 thread: CSR's termination port would be on its list too */
    Status = RtlCreateUserThread(NtCurrentProcess(), NULL, FALSE, 0, 0, 0, ClientThread, &Context,
                                 &Thread, &ClientId);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    RtlZeroMemory(&Message, sizeof(Message));
    Status = NtListenPort(ConnectionPort, &Message.Header);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    Status = NtAcceptConnectPort(&ServerPort, NULL, &Message.Header, TRUE, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    Status = NtCompleteConnectPort(ServerPort);
    ok_hex(Status, STATUS_SUCCESS);

    ok(WaitForSingleObject(Context.RegisteredEvent, TEST_WAIT_MS) == WAIT_OBJECT_0, "The client did not register\n");
    ok(WaitForSingleObject(Thread, TEST_WAIT_MS) == WAIT_OBJECT_0, "The client thread did not end\n");
    ok_hex(Context.ConnectStatus, STATUS_SUCCESS);
    ok_hex(Context.RegisterStatus, STATUS_SUCCESS);
    if (!NT_SUCCESS(Context.ConnectStatus))
        goto Cleanup;

    /* The registration holds one reference until the thread ends */
    ok(Context.CountRegistered == Context.CountBefore + 1, "%S: %lu references before the registration, %lu with it\n",
       Prefix, Context.CountBefore, Context.CountRegistered);
    ok(GetPointerCount(Context.ClientPort, &CountAfter), "NtQueryObject failed\n");
    ok(CountAfter == Context.CountBefore, "%S: %lu references before the registration, %lu after the thread ended\n",
       Prefix, Context.CountBefore, CountAfter);

    /* One message, and the thread keeps the status it ended with */
    Status = NtQueryInformationThread(Thread, ThreadBasicInformation, &ThreadInfo, sizeof(ThreadInfo), NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
        ok_hex(ThreadInfo.ExitStatus, TEST_EXIT_STATUS);

    /* The queue is in order: a datagram sent now comes after every message of the exit */
    RtlZeroMemory(&Message, sizeof(Message));
    Message.Header.u1.s1.DataLength = sizeof(ULONG);
    Message.Header.u1.s1.TotalLength = sizeof(PORT_MESSAGE) + sizeof(ULONG);
    *(PULONG)Message.Data = TEST_MARKER;
    Status = NtRequestPort(Context.ClientPort, &Message.Header);
    ok_hex(Status, STATUS_SUCCESS);
    while (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&Message, sizeof(Message));
        Status = NtReplyWaitReceivePort(ConnectionPort, NULL, NULL, &Message.Header);
        ok_hex(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status))
            break;
        if ((LOBYTE(Message.Header.u2.s2.Type) == LPC_DATAGRAM) && (*(PULONG)Message.Data == TEST_MARKER))
            break;
        if ((LOBYTE(Message.Header.u2.s2.Type) == LPC_CLIENT_DIED) &&
            (Message.Header.ClientId.UniqueThread == ClientId.UniqueThread))
            Died++;
        else
            Other++;
        if (Died + Other > 16)
            break;
    }
    ok(Died == 1, "%S: %lu LPC_CLIENT_DIED messages for the thread\n", Prefix, Died);
    ok(Other == 0, "%S: %lu other messages\n", Prefix, Other);

Cleanup:
    if (Context.ClientPort)
        NtClose(Context.ClientPort);
    if (ServerPort)
        NtClose(ServerPort);
    if (ConnectionPort)
        NtClose(ConnectionPort);
    if (Thread)
        NtClose(Thread);
    NtClose(Context.RegisteredEvent);
}

START_TEST(NtRegisterThreadTerminatePort)
{
    TestTerminatePort(L"NtdllApitestTerminatePort");
    TestTerminatePort(L"PsDbgExitReentry");
}
