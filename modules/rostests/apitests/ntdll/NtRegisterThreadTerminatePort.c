/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for NtRegisterThreadTerminatePort: the port's reference and message when the thread ends
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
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

/*
 * The process rounds run in a child process (this program with "child PREFIX"): a thread that
 * registered a termination port ends itself; with the PsDbgExitReentryProcess name a Debug
 * kernel ends the child's process from inside that exit (NtTerminateProcess on the current
 * process, the call of ExitProcess and of the unhandled exception filter). The call returns
 * there, so it must leave the process object with the references it found: the parent
 * compares the child's process object with that of a child that ended normally.
 */
#define CHILD_DONE 0x600D

static
int
RunChild(
    _In_ PCSTR Prefix)
{
    WCHAR NameBuffer[64];
    TEST_CONTEXT Context;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE ConnectionPort, ServerPort, Thread;
    TEST_MESSAGE Message;

    RtlZeroMemory(&Context, sizeof(Context));
    StringCchPrintfW(NameBuffer, RTL_NUMBER_OF(NameBuffer), L"\\%S%lu", Prefix, GetCurrentProcessId());
    RtlInitUnicodeString(&Context.Name, NameBuffer);

    if (!NT_SUCCESS(NtCreateEvent(&Context.RegisteredEvent, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE)))
        return 1;
    InitializeObjectAttributes(&ObjectAttributes, &Context.Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(NtCreatePort(&ConnectionPort, &ObjectAttributes, 0, sizeof(TEST_MESSAGE), 0)))
        return 2;
    if (!NT_SUCCESS(RtlCreateUserThread(NtCurrentProcess(), NULL, FALSE, 0, 0, 0, ClientThread, &Context,
                                        &Thread, NULL)))
        return 3;
    RtlZeroMemory(&Message, sizeof(Message));
    if (!NT_SUCCESS(NtListenPort(ConnectionPort, &Message.Header)))
        return 4;
    if (!NT_SUCCESS(NtAcceptConnectPort(&ServerPort, NULL, &Message.Header, TRUE, NULL, NULL)))
        return 5;
    if (!NT_SUCCESS(NtCompleteConnectPort(ServerPort)))
        return 6;

    /* With the marker name the process ends from inside the exit of the thread, this thread too */
    if (WaitForSingleObject(Thread, TEST_WAIT_MS) != WAIT_OBJECT_0)
        return 7;
    if (!NT_SUCCESS(Context.ConnectStatus) || !NT_SUCCESS(Context.RegisterStatus))
        return 8;
    return CHILD_DONE;
}

static
VOID
WaitForStableCount(
    _In_ HANDLE Handle,
    _Out_ PULONG Count)
{
    ULONG Last = 0, Now, Same = 0, Tries;

    /* The thread objects and CSR's handle go a little after the process ended */
    *Count = 0;
    for (Tries = 0; Tries < 100; Tries++)
    {
        if (!GetPointerCount(Handle, &Now))
            return;
        if (Tries && (Now == Last))
        {
            if (++Same >= 10)
                break;
        }
        else
        {
            Same = 0;
        }
        Last = Now;
        Sleep(100);
    }
    *Count = Last;
}

static
VOID
TestTerminateProcessFromExit(
    _In_ PCSTR Prefix,
    _In_ DWORD ExpectedExitCode,
    _Out_opt_ PULONG FinalCount)
{
    WCHAR FileName[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 96];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    DWORD ExitCode = 0xFFFFFFFF;
    ULONG Count;

    if (FinalCount)
        *FinalCount = 0;
    GetModuleFileNameW(NULL, FileName, _countof(FileName));
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" NtRegisterThreadTerminatePort child %S",
                    FileName, Prefix);
    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    if (!CreateProcessW(FileName, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        ok(0, "%s: CreateProcess failed with %lu\n", Prefix, GetLastError());
        return;
    }
    CloseHandle(ProcessInfo.hThread);
    if (WaitForSingleObject(ProcessInfo.hProcess, 30000) != WAIT_OBJECT_0)
    {
        ok(0, "%s: the child did not end\n", Prefix);
        TerminateProcess(ProcessInfo.hProcess, 0xDEAD);
        WaitForSingleObject(ProcessInfo.hProcess, 10000);
    }
    GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);
    if (ExpectedExitCode == CHILD_DONE)
    {
        ok(ExitCode == CHILD_DONE, "%s: child exit code 0x%lx\n", Prefix, ExitCode);
    }
    else
    {
        /* A Debug kernel ends the child from inside the exit with its status; a Release kernel has
           no marker names, and the child ends normally */
        ok((ExitCode == ExpectedExitCode) || (ExitCode == CHILD_DONE), "%s: child exit code 0x%lx\n",
           Prefix, ExitCode);
        trace("%s: child exit code 0x%lx (%s)\n", Prefix, ExitCode,
              (ExitCode == ExpectedExitCode) ? "ended from inside the exit of a thread" : "ended normally");
    }

    /* Only this handle's reference is left once the child's threads are gone */
    WaitForStableCount(ProcessInfo.hProcess, &Count);
    ok(Count >= 1, "%s: %lu references on the ended process with a handle open\n", Prefix, Count);
    if (FinalCount)
        *FinalCount = Count;
    CloseHandle(ProcessInfo.hProcess);
}

START_TEST(NtRegisterThreadTerminatePort)
{
    char **argv;
    int argc;
    ULONG Normal, FromExit;

    argc = winetest_get_mainargs(&argv);
    if ((argc >= 4) && !strcmp(argv[2], "child"))
    {
        ExitProcess(RunChild(argv[3]));
        return;
    }

    TestTerminatePort(L"NtdllApitestTerminatePort");
    TestTerminatePort(L"PsDbgExitReentry");

    TestTerminateProcessFromExit("NtdllApitestTerminatePort", CHILD_DONE, &Normal);
    TestTerminateProcessFromExit("PsDbgExitReentryProcess", 0x0EE7DEAD, &FromExit);
    ok(FromExit == Normal, "References on an ended process: %lu after a normal end, %lu after the end from inside "
       "the exit of a thread\n", Normal, FromExit);
}
