/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Named Pipe File System (NPFS) wait for a pipe (WaitNamedPipe, FSCTL_PIPE_WAIT) in each state of the pipe:
 *              - the name does not exist: the wait fails at once, the file is not found,
 *              - an instance listens: the wait succeeds at once,
 *              - every instance is connected: the wait lasts for the time that was asked for (the default time of the
 *                pipe, or the one of the call) and then times out; it ends with success when an instance is made, or
 *                when a connected one is disconnected and listens again,
 *              - clients that find the pipe busy and wait are all let in as instances are made, none is sent away.
 */

#include <apitest.h>
#include <stdio.h>

#define PIPE_NAME           "\\\\.\\pipe\\NpfsWaitStatesApiTest"
#define PIPE_NAME_MISSING   "\\\\.\\pipe\\NpfsWaitStatesApiTestMissing"
#define DEFAULT_WAIT_MS     500

static HANDLE
MakeInstance(void)
{
    return CreateNamedPipeA(PIPE_NAME, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
                            256, 256, DEFAULT_WAIT_MS, NULL);
}

/* the instance listens (the call pends or tells that a client is there already) */
static void
Listen(HANDLE Pipe, OVERLAPPED *Ov)
{
    ZeroMemory(Ov, sizeof(*Ov));
    Ov->hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    ConnectNamedPipe(Pipe, Ov);
}

typedef struct
{
    DWORD Timeout;
    BOOL Result;
    DWORD Error;
    DWORD Elapsed;
} WAIT_JOB;

static DWORD WINAPI
WaitThread(PVOID Param)
{
    WAIT_JOB *Job = Param;
    DWORD Start = GetTickCount();

    Job->Result = WaitNamedPipeA(PIPE_NAME, Job->Timeout);
    Job->Error = GetLastError();
    Job->Elapsed = GetTickCount() - Start;
    return 0;
}

static HANDLE
StartWait(WAIT_JOB *Job, DWORD Timeout)
{
    Job->Timeout = Timeout;
    Job->Result = 2;
    Job->Elapsed = 0;
    return CreateThread(NULL, 0, WaitThread, Job, 0, NULL);
}

static void
WaitFinish(HANDLE Thread)
{
    WaitForSingleObject(Thread, 10000);
    CloseHandle(Thread);
}

static void
TestMissingAndListening(void)
{
    HANDLE Server;
    OVERLAPPED Ov;
    WAIT_JOB Job;
    DWORD Start;

    Start = GetTickCount();
    SetLastError(0);
    ok(!WaitNamedPipeA(PIPE_NAME_MISSING, NMPWAIT_USE_DEFAULT_WAIT), "waiting for a pipe that does not exist succeeded\n");
    ok(GetLastError() == ERROR_FILE_NOT_FOUND, "missing pipe: error %lu\n", GetLastError());
    ok(GetTickCount() - Start < 200, "waiting for a pipe that does not exist took %lu ms\n", GetTickCount() - Start);

    Server = MakeInstance();
    ok(Server != INVALID_HANDLE_VALUE, "cannot make the pipe: %lu\n", GetLastError());
    if (Server == INVALID_HANDLE_VALUE)
        return;
    Listen(Server, &Ov);
    WaitFinish(StartWait(&Job, NMPWAIT_USE_DEFAULT_WAIT));
    ok(Job.Result == TRUE, "waiting for a listening pipe: %d, error %lu\n", Job.Result, Job.Error);
    ok(Job.Elapsed < 200, "waiting for a listening pipe took %lu ms\n", Job.Elapsed);
    CloseHandle(Ov.hEvent);
    CloseHandle(Server);
}

static void
TestBusy(void)
{
    HANDLE Server, Client, Thread, Next;
    OVERLAPPED Ov, Ov2;
    WAIT_JOB Job;

    Server = MakeInstance();
    ok(Server != INVALID_HANDLE_VALUE, "cannot make the pipe: %lu\n", GetLastError());
    if (Server == INVALID_HANDLE_VALUE)
        return;
    Listen(Server, &Ov);
    Client = CreateFileA(PIPE_NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(Client != INVALID_HANDLE_VALUE, "cannot connect: %lu\n", GetLastError());
    if (Client == INVALID_HANDLE_VALUE)
        return;
    ok(WaitForSingleObject(Ov.hEvent, 2000) == WAIT_OBJECT_0, "the server end was not told of the client\n");

    /* every instance is connected: the pipe is busy */
    SetLastError(0);
    Next = CreateFileA(PIPE_NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(Next == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY, "busy pipe: %lu\n", GetLastError());

    /* the default time of the pipe, then a time out */
    Thread = StartWait(&Job, NMPWAIT_USE_DEFAULT_WAIT);
    WaitFinish(Thread);
    ok(Job.Result == FALSE, "default wait for a busy pipe: %d\n", Job.Result);
    ok(Job.Error == ERROR_SEM_TIMEOUT, "default wait for a busy pipe: error %lu\n", Job.Error);
    ok(Job.Elapsed >= DEFAULT_WAIT_MS - 100, "default wait for a busy pipe ended after %lu ms (pipe default %d)\n",
       Job.Elapsed, DEFAULT_WAIT_MS);
    ok(Job.Elapsed < DEFAULT_WAIT_MS + 1500, "default wait for a busy pipe ended after %lu ms\n", Job.Elapsed);

    /* the time of the call */
    Thread = StartWait(&Job, 100);
    WaitFinish(Thread);
    ok(Job.Result == FALSE && Job.Error == ERROR_SEM_TIMEOUT, "wait of 100 ms for a busy pipe: %d, error %lu\n", Job.Result, Job.Error);
    ok(Job.Elapsed >= 50 && Job.Elapsed < DEFAULT_WAIT_MS, "wait of 100 ms for a busy pipe ended after %lu ms\n", Job.Elapsed);

    /* an instance is made while the wait lasts */
    Thread = StartWait(&Job, NMPWAIT_USE_DEFAULT_WAIT);
    Sleep(100);
    Next = MakeInstance();
    ok(Next != INVALID_HANDLE_VALUE, "cannot make the next instance: %lu\n", GetLastError());
    WaitFinish(Thread);
    ok(Job.Result == TRUE, "wait ended by a new instance: %d, error %lu\n", Job.Result, Job.Error);
    ok(Job.Elapsed < DEFAULT_WAIT_MS - 100, "wait ended by a new instance took %lu ms\n", Job.Elapsed);

    /* the new instance is taken, and a connected one goes back to listen while the wait lasts */
    Listen(Next, &Ov2);
    CloseHandle(CreateFileA(PIPE_NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL));
    Thread = StartWait(&Job, NMPWAIT_USE_DEFAULT_WAIT);
    Sleep(100);
    CloseHandle(Client);
    ok(DisconnectNamedPipe(Server), "DisconnectNamedPipe: %lu\n", GetLastError());
    ResetEvent(Ov.hEvent);
    ConnectNamedPipe(Server, &Ov);
    WaitFinish(Thread);
    ok(Job.Result == TRUE, "wait ended by an instance that listens again: %d, error %lu\n", Job.Result, Job.Error);
    ok(Job.Elapsed < DEFAULT_WAIT_MS - 100, "wait ended by an instance that listens again took %lu ms\n", Job.Elapsed);

    CloseHandle(Ov.hEvent);
    CloseHandle(Ov2.hEvent);
    CloseHandle(Next);
    CloseHandle(Server);
}

/* clients that find the pipe busy wait, and each is let in as the server makes instances one after the other, one
 * connection kept by whoever serves it */
#define CLIENTS     8
#define ROUNDS      40

static volatile LONG g_Stop;
static LONG g_Served, g_WaitFailed, g_OpenFailed;
static DWORD g_FirstWaitError, g_FirstOpenError;

static DWORD WINAPI
ServerThread(PVOID Param)
{
    HANDLE Kept[CLIENTS * ROUNDS];
    int Count = 0, i;
    HANDLE Pipe = MakeInstance();

    SetEvent((HANDLE)Param);
    while (Pipe != INVALID_HANDLE_VALUE && !g_Stop && Count < ARRAYSIZE(Kept))
    {
        BOOL Ok = ConnectNamedPipe(Pipe, NULL) || GetLastError() == ERROR_PIPE_CONNECTED;

        if (!Ok && GetLastError() == ERROR_NO_DATA)
        {
            /* the client went away before it was accepted: listen again on this instance */
            DisconnectNamedPipe(Pipe);
            continue;
        }
        if (!Ok)
            break;
        Kept[Count++] = Pipe;
        InterlockedIncrement(&g_Served);
        Pipe = MakeInstance();
    }
    for (i = 0; i < Count; i++)
        CloseHandle(Kept[i]);
    if (Pipe != INVALID_HANDLE_VALUE)
        CloseHandle(Pipe);
    return 0;
}

static DWORD WINAPI
ClientThread(PVOID Param)
{
    int i;

    for (i = 0; i < ROUNDS; i++)
    {
        HANDLE File;

        for (;;)
        {
            File = CreateFileA(PIPE_NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
            if (File != INVALID_HANDLE_VALUE)
                break;
            if (GetLastError() != ERROR_PIPE_BUSY)
            {
                if (InterlockedIncrement(&g_OpenFailed) == 1)
                    g_FirstOpenError = GetLastError();
                break;
            }
            if (!WaitNamedPipeA(PIPE_NAME, NMPWAIT_USE_DEFAULT_WAIT))
            {
                if (InterlockedIncrement(&g_WaitFailed) == 1)
                    g_FirstWaitError = GetLastError();
                break;
            }
        }
        if (File != INVALID_HANDLE_VALUE)
        {
            Sleep(1);
            CloseHandle(File);
        }
    }
    return 0;
}

static void
TestManyWaiters(void)
{
    HANDLE Threads[CLIENTS], Server, Ready;
    int i;

    Ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    Server = CreateThread(NULL, 0, ServerThread, Ready, 0, NULL);
    ok(Server != NULL, "server thread\n");
    if (!Server || WaitForSingleObject(Ready, 5000) != WAIT_OBJECT_0)
        return;

    for (i = 0; i < CLIENTS; i++)
        Threads[i] = CreateThread(NULL, 0, ClientThread, NULL, 0, NULL);
    ok(WaitForMultipleObjects(CLIENTS, Threads, TRUE, 40000) == WAIT_OBJECT_0, "the clients did not finish\n");
    InterlockedExchange(&g_Stop, 1);

    ok(g_WaitFailed == 0, "%ld waits failed, the first with error %lu\n", g_WaitFailed, g_FirstWaitError);
    ok(g_OpenFailed == 0, "%ld opens failed, the first with error %lu\n", g_OpenFailed, g_FirstOpenError);
    ok(g_Served == CLIENTS * ROUNDS, "%ld connections served, expected %d\n", g_Served, CLIENTS * ROUNDS);
    for (i = 0; i < CLIENTS; i++)
        CloseHandle(Threads[i]);
    /* the server thread waits for a client that does not come: its end is the end of the process */
    TerminateThread(Server, 0);
    CloseHandle(Server);
}

START_TEST(NpfsWaitStates)
{
    TestMissingAndListening();
    TestBusy();
    TestManyWaiters();
}
