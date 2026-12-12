/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What ends an alertable wait whose object is already signaled: a queued user APC and an alert come first
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2, 20 repetitions per row: with a user APC queued, an alertable wait returns
 * WAIT_IO_COMPLETION for a signaled manual-reset or auto-reset event, a semaphore, a free mutex and an expired timer,
 * through WaitForSingleObjectEx, WaitForMultipleObjectsEx (any and all), SignalObjectAndWait and NtWaitForSingleObject,
 * and the object keeps its state. With the thread alerted, NtWaitForSingleObject returns STATUS_ALERTED on a signaled
 * object (also with an APC queued); the Win32 waits go on to take the object. A non-alertable wait takes the object.
 * GetQueuedCompletionStatusEx with a packet ready: a thread that is not yet associated with the port gets
 * WAIT_IO_COMPLETION, an associated thread gets the packet.
 */

#include "precomp.h"

typedef NTSTATUS (NTAPI *FN_NtAlertThread)(HANDLE);
typedef NTSTATUS (NTAPI *FN_NtTestAlert)(VOID);
typedef BOOL (WINAPI *FN_GetQueuedCompletionStatusEx)(HANDLE, LPOVERLAPPED_ENTRY, ULONG, PULONG, DWORD, BOOL);
static FN_NtAlertThread pNtAlertThread;
static FN_NtTestAlert pNtTestAlert;
static FN_GetQueuedCompletionStatusEx pGetQueuedCompletionStatusEx;
static LONG ApcCount;

static VOID CALLBACK Apc(ULONG_PTR Parameter)
{
    UNREFERENCED_PARAMETER(Parameter);
    InterlockedIncrement(&ApcCount);
}

enum { MANUAL_EVENT, AUTO_EVENT, SEMAPHORE, MUTEX, TIMER, KIND_COUNT };
static const char *KindName[] = { "manual event", "auto event", "semaphore", "mutex", "timer" };

static HANDLE MakeSignaled(int Kind)
{
    LARGE_INTEGER Due;
    HANDLE Handle;

    switch (Kind)
    {
        case MANUAL_EVENT: return CreateEventW(NULL, TRUE, TRUE, NULL);
        case AUTO_EVENT: return CreateEventW(NULL, FALSE, TRUE, NULL);
        case SEMAPHORE: return CreateSemaphoreW(NULL, 1, 1, NULL);
        case MUTEX: return CreateMutexW(NULL, FALSE, NULL);
        default:
            Handle = CreateWaitableTimerW(NULL, TRUE, NULL);
            Due.QuadPart = -1;
            SetWaitableTimer(Handle, &Due, 0, NULL, NULL, FALSE);
            WaitForSingleObject(Handle, 1000);
            return Handle;
    }
}

/* Whether the object is still signaled: the APC must not have consumed it */
static BOOL StillSignaled(HANDLE Handle)
{
    return WaitForSingleObject(Handle, 0) == WAIT_OBJECT_0;
}

static void TestApcFirst(void)
{
    HANDLE Handle, Second, Other;
    HANDLE Pair[2];
    DWORD Result;
    int Kind, Form;

    for (Kind = 0; Kind < KIND_COUNT; Kind++)
    for (Form = 0; Form < 5; Form++)
    {
        Handle = MakeSignaled(Kind);
        Second = MakeSignaled(Kind);
        Other = CreateEventW(NULL, FALSE, FALSE, NULL);
        ApcCount = 0;
        QueueUserAPC(Apc, GetCurrentThread(), 0);
        switch (Form)
        {
            case 0: Result = WaitForSingleObjectEx(Handle, 0, TRUE); break;
            case 1: Result = WaitForMultipleObjectsEx(1, &Handle, FALSE, 0, TRUE); break;
            case 2: Pair[0] = Handle; Pair[1] = Second; Result = WaitForMultipleObjectsEx(2, Pair, TRUE, 2, TRUE); break;
            case 3: Result = SignalObjectAndWait(Other, Handle, 2, TRUE); break;
            default: Result = (DWORD)NtWaitForSingleObject(Handle, TRUE, NULL); break;
        }
        ok(Result == WAIT_IO_COMPLETION, "%s, form %d: result 0x%lx\n", KindName[Kind], Form, Result);
        ok(ApcCount == 1, "%s, form %d: APC ran %ld times\n", KindName[Kind], Form, ApcCount);
        ok(StillSignaled(Handle), "%s, form %d: the object was taken\n", KindName[Kind], Form);
        SleepEx(0, TRUE);
        CloseHandle(Other);
        CloseHandle(Second);
        CloseHandle(Handle);
    }

    /* A wait that is not alertable takes the object; the APC stays queued */
    Handle = MakeSignaled(AUTO_EVENT);
    ApcCount = 0;
    QueueUserAPC(Apc, GetCurrentThread(), 0);
    Result = WaitForSingleObjectEx(Handle, 0, FALSE);
    ok(Result == WAIT_OBJECT_0, "not alertable: result 0x%lx\n", Result);
    ok(ApcCount == 0, "not alertable: APC ran\n");
    SleepEx(0, TRUE);
    ok(ApcCount == 1, "not alertable: APC ran %ld times after SleepEx\n", ApcCount);
    CloseHandle(Handle);
}

static void TestAlertFirst(void)
{
    HANDLE Handle;
    NTSTATUS Status;
    DWORD Result;
    int Kind;

    if (!pNtAlertThread || !pNtTestAlert)
    {
        skip("no NtAlertThread\n");
        return;
    }

    for (Kind = 0; Kind < KIND_COUNT; Kind++)
    {
        Handle = MakeSignaled(Kind);
        pNtAlertThread(GetCurrentThread());
        Status = NtWaitForSingleObject(Handle, TRUE, NULL);
        ok(Status == STATUS_ALERTED, "%s: status 0x%lx\n", KindName[Kind], Status);
        ok(StillSignaled(Handle), "%s: the object was taken\n", KindName[Kind]);

        /* An alert comes before a queued APC */
        ApcCount = 0;
        pNtAlertThread(GetCurrentThread());
        QueueUserAPC(Apc, GetCurrentThread(), 0);
        Status = NtWaitForSingleObject(Handle, TRUE, NULL);
        ok(Status == STATUS_ALERTED, "%s, alert and APC: status 0x%lx\n", KindName[Kind], Status);
        SleepEx(0, TRUE);
        pNtTestAlert();

        /* The Win32 wait goes on after the alert and takes the object (a fresh one: the checks above took
           the auto-reset event and the semaphore) */
        CloseHandle(Handle);
        Handle = MakeSignaled(Kind);
        pNtAlertThread(GetCurrentThread());
        Result = WaitForSingleObjectEx(Handle, 0, TRUE);
        ok(Result == WAIT_OBJECT_0, "%s, Win32 wait: result 0x%lx\n", KindName[Kind], Result);
        pNtTestAlert();
        CloseHandle(Handle);
    }
}

static void TestQueue(void)
{
    OVERLAPPED_ENTRY Entry;
    ULONG Removed;
    HANDLE Port;
    BOOL Ret;

    if (!pGetQueuedCompletionStatusEx)
    {
        skip("no GetQueuedCompletionStatusEx\n");
        return;
    }

    /* A thread that is not yet associated with the port */
    Port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    PostQueuedCompletionStatus(Port, 1, 2, NULL);
    ApcCount = 0;
    QueueUserAPC(Apc, GetCurrentThread(), 0);
    SetLastError(0xdeadbeef);
    Ret = pGetQueuedCompletionStatusEx(Port, &Entry, 1, &Removed, 0, TRUE);
    ok(!Ret && GetLastError() == WAIT_IO_COMPLETION, "new port: %d, error %lu\n", Ret, GetLastError());
    ok(ApcCount == 1, "new port: APC ran %ld times\n", ApcCount);

    /* Now associated: the packet comes first */
    Ret = pGetQueuedCompletionStatusEx(Port, &Entry, 1, &Removed, 0, FALSE);
    ok(Ret && Removed == 1, "taking the packet: %d, error %lu\n", Ret, GetLastError());
    PostQueuedCompletionStatus(Port, 1, 2, NULL);
    ApcCount = 0;
    QueueUserAPC(Apc, GetCurrentThread(), 0);
    Ret = pGetQueuedCompletionStatusEx(Port, &Entry, 1, &Removed, 0, TRUE);
    ok(Ret && Removed == 1, "associated: %d, error %lu\n", Ret, GetLastError());
    SleepEx(0, TRUE);
    ok(ApcCount == 1, "associated: APC ran %ld times\n", ApcCount);
    CloseHandle(Port);
}

START_TEST(AlertableWaitOrder)
{
    HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");

    pNtAlertThread = (FN_NtAlertThread)GetProcAddress(Ntdll, "NtAlertThread");
    pNtTestAlert = (FN_NtTestAlert)GetProcAddress(Ntdll, "NtTestAlert");
    pGetQueuedCompletionStatusEx = (FN_GetQueuedCompletionStatusEx)
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetQueuedCompletionStatusEx");

    TestApcFirst();
    TestAlertFirst();
    TestQueue();
}
