/*
 * PROJECT:     NitroOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console servers and clients that come and go, killed at random points
 *
 * Runs only when CONDRV_STRESS_SECONDS is set. Eight worker processes loop
 * for that long: a server here and a client process ended under it, a
 * server process ended under clients here, and both ended at once. Every
 * process must end and every request must come back; the driver's pool
 * (by tag) must be what it was before.
 */

#include "precomp.h"
#include <stdio.h>
#include <winreg.h>
#include <ndk/exfuncs.h>

#define STRESS_WORKERS  8
#define STRESS_WAIT     15000

static char *StressExe;

static
ULONG
StressRandom(
    _Inout_ PULONG Seed)
{
    *Seed = *Seed * 1103515245 + 12345;
    return (*Seed >> 16) & 0x7fff;
}

static
NTSTATUS
StressOpen(
    _In_ PCWSTR Name,
    _In_opt_ HANDLE Root,
    _In_ ACCESS_MASK Access,
    _In_ ULONG Options,
    _In_ BOOLEAN Inherit,
    _In_opt_ PVOID Ea,
    _In_ ULONG EaLength,
    _Out_ PHANDLE Handle)
{
    UNICODE_STRING String;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;

    *Handle = NULL;
    RtlInitUnicodeString(&String, Name);
    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE | (Inherit ? OBJ_INHERIT : 0), Root, NULL);
    return NtCreateFile(Handle, Access | SYNCHRONIZE, &Attributes, &IoStatus, NULL, 0,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, Options, Ea, EaLength);
}

static
HANDLE
StressSpawn(
    _In_ PCSTR Role,
    _In_ HANDLE Handle)
{
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    char Command[MAX_PATH + 64];

    sprintf(Command, "\"%s\" Stress %s %Ix", StressExe, Role, (ULONG_PTR)Handle);
    if (!CreateProcessA(NULL, Command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Process))
        return NULL;
    CloseHandle(Process.hThread);
    return Process.hProcess;
}

/* Answers messages for a while; now and then keeps one without an answer */
static
VOID
StressServe(
    _In_ HANDLE Server,
    _In_ ULONG Milliseconds,
    _Inout_ PULONG Seed)
{
    static const CD_CONNECTION_INFORMATION Info = { 0x100, 0x200, 0x300 };
    UCHAR Data[64], Reply[16];
    TEST_MESSAGE Message;
    ULONG Start = GetTickCount();
    ULONG_PTR Information;
    NTSTATUS Status;

    memset(Reply, 0x5a, sizeof(Reply));
    while (Milliseconds == INFINITE || GetTickCount() - Start < Milliseconds)
    {
        PLUID Id = &Message.Descriptor.Identifier;
        ULONG Size;

        Status = CdtReadIo(Server, NULL, &Message, sizeof(Message), 50, &Information);
        if (Status == STATUS_PIPE_DISCONNECTED)
        {
            /* No client right now */
            Sleep(10);
            continue;
        }
        if (!NT_SUCCESS(Status))
            continue;

        if (StressRandom(Seed) % 8 == 0)
            continue;

        switch (Message.Descriptor.Function)
        {
            case CONSOLE_IO_CONNECT:
                CdtComplete(Server, Id, STATUS_SUCCESS, sizeof(Info), (PVOID)&Info, sizeof(Info), 0);
                break;

            case CONSOLE_IO_CREATE_OBJECT:
                CdtComplete(Server, Id, STATUS_SUCCESS, 0x77, NULL, 0, 0);
                break;

            case CONSOLE_IO_RAW_WRITE:
                Size = min(Message.Descriptor.InputSize, sizeof(Data));
                CdtTransfer(Server, IOCTL_CONDRV_READ_INPUT, Id, Data, Size, 0);
                CdtComplete(Server, Id, STATUS_SUCCESS, Message.Descriptor.InputSize, NULL, 0, 0);
                break;

            case CONSOLE_IO_RAW_READ:
            case CONSOLE_IO_USER_DEFINED:
                Size = min(Message.Descriptor.InputSize, sizeof(Data));
                CdtTransfer(Server, IOCTL_CONDRV_READ_INPUT, Id, Data, Size, 0);
                Size = min(Message.Descriptor.OutputSize, sizeof(Reply));
                CdtTransfer(Server, IOCTL_CONDRV_WRITE_OUTPUT, Id, Reply, Size, 0);
                CdtComplete(Server, Id, STATUS_SUCCESS, Size, NULL, 0, 0);
                break;

            default:
                CdtComplete(Server, Id, STATUS_SUCCESS, 0, NULL, 0, 0);
                break;
        }
    }
}

/* Connects through Reference and makes console requests until the time is up or the console is gone */
static
VOID
StressClient(
    _In_ HANDLE Reference,
    _In_ ULONG Milliseconds,
    _Inout_ PULONG Seed)
{
    static const char ServerMsg[] = "stress-client";
    HANDLE Connection = NULL, Output = NULL, Input = NULL, Async = NULL, Event;
    ULONG Start = GetTickCount(), EaLength;
    LARGE_INTEGER Offset = { { 0, 0 } };
    IO_STATUS_BLOCK IoStatus, Cancel;
    UCHAR Buffer[32];
    PVOID Ea;
    NTSTATUS Status;

    Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    Ea = CdtMakeEa(CD_SERVER_EA_NAME, ServerMsg, sizeof(ServerMsg), &EaLength);
    Status = StressOpen(L"\\Connect", Reference, GENERIC_READ | GENERIC_WRITE, 0, FALSE, Ea, EaLength, &Connection);
    HeapFree(GetProcessHeap(), 0, Ea);
    if (!NT_SUCCESS(Status))
        goto Done;
    StressOpen(L"\\Output", Connection, GENERIC_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, FALSE, NULL, 0, &Output);
    StressOpen(L"\\Input", Connection, GENERIC_READ, FILE_SYNCHRONOUS_IO_NONALERT, FALSE, NULL, 0, &Input);
    StressOpen(L"\\Input", Connection, GENERIC_READ, 0, FALSE, NULL, 0, &Async);
    if (!Output || !Input || !Async)
        goto Done;

    while (Milliseconds == INFINITE || GetTickCount() - Start < Milliseconds)
    {
        switch (StressRandom(Seed) % 6)
        {
            case 0:
                Status = NtWriteFile(Output, NULL, NULL, NULL, &IoStatus, "stress-write", 12, NULL, NULL);
                break;

            case 1:
                Status = NtReadFile(Input, NULL, NULL, NULL, &IoStatus, Buffer, 8, NULL, NULL);
                break;

            case 2:
            {
                struct { CD_USER_DEFINED_IO Io; CD_IO_BUFFER More[1]; } Call;
                ULONG Header[2] = { 0x01000001, 4 };

                Call.Io.Client = Output;
                Call.Io.InputCount = 1;
                Call.Io.OutputCount = 1;
                Call.Io.Buffers[0].Buffer = Header;
                Call.Io.Buffers[0].Size = sizeof(Header);
                Call.More[0].Buffer = Buffer;
                Call.More[0].Size = sizeof(Buffer);
                Status = CdtIoctl(Connection, IOCTL_CONDRV_ISSUE_USER_IO, &Call, sizeof(Call), NULL, 0, NULL);
                break;
            }

            case 3:
                ResetEvent(Event);
                IoStatus.Status = STATUS_PENDING;
                Status = NtReadFile(Async, Event, NULL, NULL, &IoStatus, Buffer, sizeof(Buffer), &Offset, NULL);
                if (Status == STATUS_PENDING)
                {
                    Sleep(StressRandom(Seed) % 20);
                    NtCancelIoFile(Async, &Cancel);
                    if (WaitForSingleObject(Event, STRESS_WAIT) != WAIT_OBJECT_0)
                    {
                        ok(0, "a cancelled read did not come back\n");
                        goto Done;
                    }
                    Status = IoStatus.Status;
                }
                break;

            case 4:
            {
                HANDLE Object;
                Status = StressOpen(L"\\CurrentOut", Connection, GENERIC_READ | GENERIC_WRITE,
                                    FILE_SYNCHRONOUS_IO_NONALERT, FALSE, NULL, 0, &Object);
                if (NT_SUCCESS(Status))
                    NtClose(Object);
                break;
            }

            default:
                Status = NtFlushBuffersFile(Output, &IoStatus);
                break;
        }

        if (Status == STATUS_PIPE_DISCONNECTED)
            break;
    }

Done:
    if (Async)
        NtClose(Async);
    if (Input)
        NtClose(Input);
    if (Output)
        NtClose(Output);
    if (Connection)
        NtClose(Connection);
    CloseHandle(Event);
}

typedef struct _STRESS_THREAD
{
    HANDLE Reference;
    ULONG Milliseconds;
    ULONG Seed;
} STRESS_THREAD, *PSTRESS_THREAD;

static
DWORD
WINAPI
StressClientThread(
    _In_ LPVOID Parameter)
{
    PSTRESS_THREAD Thread = Parameter;
    StressClient(Thread->Reference, Thread->Milliseconds, &Thread->Seed);
    return 0;
}

static
BOOLEAN
StressEnded(
    _In_ HANDLE Process,
    _In_ PCSTR What)
{
    BOOLEAN Ended = (WaitForSingleObject(Process, STRESS_WAIT) == WAIT_OBJECT_0);
    ok(Ended, "%s did not end\n", What);
    CloseHandle(Process);
    return Ended;
}

/* A server here; its client process is ended while it works */
static
VOID
StressKillClient(
    _In_ ULONG Milliseconds,
    _Inout_ PULONG Seed)
{
    TEST_SERVER Server;
    HANDLE Reference, Client;

    if (!NT_SUCCESS(CdtStartServer(&Server)))
    {
        ok(0, "no server\n");
        return;
    }
    if (!NT_SUCCESS(StressOpen(L"\\Reference", Server.Server, GENERIC_READ | GENERIC_WRITE,
                               FILE_SYNCHRONOUS_IO_NONALERT, TRUE, NULL, 0, &Reference)))
    {
        CdtStopServer(&Server);
        ok(0, "no reference\n");
        return;
    }
    Client = StressSpawn("client", Reference);
    NtClose(Reference);
    if (!Client)
    {
        CdtStopServer(&Server);
        ok(0, "no client process\n");
        return;
    }

    StressServe(Server.Server, Milliseconds, Seed);
    TerminateProcess(Client, 1);
    /* The client's disconnect and whatever it still had queued */
    StressServe(Server.Server, 100, Seed);
    CdtStopServer(&Server);
    StressEnded(Client, "a client process");
}

/* A server process ended under two client threads of this process */
static
VOID
StressKillServer(
    _In_ ULONG Milliseconds,
    _Inout_ PULONG Seed)
{
    STRESS_THREAD Threads[2];
    HANDLE Handles[2] = { NULL, NULL };
    HANDLE ServerHandle, Reference, Server;
    ULONG i;

    if (!NT_SUCCESS(StressOpen(L"\\Device\\ConDrv\\Server", NULL, GENERIC_ALL, 0, TRUE, NULL, 0, &ServerHandle)))
    {
        ok(0, "no server\n");
        return;
    }
    StressOpen(L"\\Reference", ServerHandle, GENERIC_READ | GENERIC_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, FALSE,
               NULL, 0, &Reference);
    Server = StressSpawn("server", ServerHandle);
    NtClose(ServerHandle);
    if (!Server || !Reference)
    {
        ok(0, "no server process\n");
        if (Server)
        {
            TerminateProcess(Server, 1);
            CloseHandle(Server);
        }
        if (Reference)
            NtClose(Reference);
        return;
    }

    for (i = 0; i < ARRAYSIZE(Threads); i++)
    {
        Threads[i].Reference = Reference;
        Threads[i].Milliseconds = 2 * Milliseconds;
        Threads[i].Seed = StressRandom(Seed);
        Handles[i] = CreateThread(NULL, 0, StressClientThread, &Threads[i], 0, NULL);
    }

    Sleep(Milliseconds);
    TerminateProcess(Server, 1);
    StressEnded(Server, "a server process");

    /* Every request of the clients comes back once the server is gone */
    for (i = 0; i < ARRAYSIZE(Handles); i++)
    {
        if (!Handles[i])
            continue;
        ok(WaitForSingleObject(Handles[i], STRESS_WAIT) == WAIT_OBJECT_0, "a client thread is still waiting\n");
        CloseHandle(Handles[i]);
    }
    NtClose(Reference);
}

/* A server process and a client process, ended at once */
static
VOID
StressKillBoth(
    _In_ ULONG Milliseconds)
{
    HANDLE ServerHandle, Reference = NULL, Server, Client = NULL;

    if (!NT_SUCCESS(StressOpen(L"\\Device\\ConDrv\\Server", NULL, GENERIC_ALL, 0, TRUE, NULL, 0, &ServerHandle)))
    {
        ok(0, "no server\n");
        return;
    }
    Server = StressSpawn("server", ServerHandle);
    SetHandleInformation(ServerHandle, HANDLE_FLAG_INHERIT, 0);
    StressOpen(L"\\Reference", ServerHandle, GENERIC_READ | GENERIC_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, TRUE,
               NULL, 0, &Reference);
    NtClose(ServerHandle);
    if (Reference)
    {
        Client = StressSpawn("client", Reference);
        NtClose(Reference);
    }

    Sleep(Milliseconds);
    if (Server)
        TerminateProcess(Server, 1);
    if (Client)
        TerminateProcess(Client, 1);
    if (Server)
        StressEnded(Server, "a server process");
    if (Client)
        StressEnded(Client, "a client process");
    ok(Server && Client, "processes missing\n");
}

static
VOID
StressWorker(
    _In_ ULONG Number,
    _In_ ULONG Seconds)
{
    ULONG Seed = GetTickCount() ^ (Number * 7919), Start = GetTickCount(), Rounds = 0;

    while (GetTickCount() - Start < Seconds * 1000)
    {
        ULONG Milliseconds = 100 + StressRandom(&Seed) % 700;

        switch (Rounds++ % 3)
        {
            case 0: StressKillClient(Milliseconds, &Seed); break;
            case 1: StressKillServer(Milliseconds, &Seed); break;
            default: StressKillBoth(Milliseconds); break;
        }
    }
    trace("worker %lu: %lu rounds\n", Number, Rounds);
}

/* Allocations of the driver's tags that are not freed */
static
BOOLEAN
StressPoolCount(
    _Out_ PLONG Files,
    _Out_ PLONG Messages)
{
    PSYSTEM_POOLTAG_INFORMATION Info;
    ULONG Size = 0x40000, i;
    NTSTATUS Status;

    *Files = *Messages = 0;
    for (;;)
    {
        Info = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Info)
            return FALSE;
        Status = NtQuerySystemInformation(SystemPoolTagInformation, Info, Size, NULL);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            break;
        HeapFree(GetProcessHeap(), 0, Info);
        Size *= 2;
    }
    if (!NT_SUCCESS(Status))
    {
        HeapFree(GetProcessHeap(), 0, Info);
        return FALSE;
    }

    for (i = 0; i < Info->Count; i++)
    {
        PSYSTEM_POOLTAG Tag = &Info->TagInfo[i];
        LONG Live = (LONG)(Tag->NonPagedAllocs - Tag->NonPagedFrees);

        if (!memcmp(Tag->Tag, "CnDv", 4))
            *Files += Live;
        else if (!memcmp(Tag->Tag, "CnDm", 4))
            *Messages += Live;
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return TRUE;
}

START_TEST(Stress)
{
    HANDLE Workers[STRESS_WORKERS];
    LONG Files[3], Messages[3];
    BOOLEAN Counted;
    char Value[16];
    char **argv;
    ULONG Seconds, i, Seed = GetTickCount();
    int argc;

    argc = winetest_get_mainargs(&argv);
    StressExe = argv[0];
    if (argc >= 4 && !strcmp(argv[2], "server"))
    {
        StressServe((HANDLE)(ULONG_PTR)strtoul(argv[3], NULL, 16), INFINITE, &Seed);
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "client"))
    {
        StressClient((HANDLE)(ULONG_PTR)strtoul(argv[3], NULL, 16), INFINITE, &Seed);
        return;
    }
    if (argc >= 5 && !strcmp(argv[2], "worker"))
    {
        StressWorker(strtoul(argv[3], NULL, 10), strtoul(argv[4], NULL, 10));
        return;
    }

    if (!GetEnvironmentVariableA("CONDRV_STRESS_SECONDS", Value, sizeof(Value)) || !(Seconds = atoi(Value)))
    {
        skip("set CONDRV_STRESS_SECONDS to run\n");
        return;
    }

    Counted = StressPoolCount(&Files[0], &Messages[0]);
    ok(Counted, "no pool tag information\n");

    for (i = 0; i < STRESS_WORKERS; i++)
    {
        STARTUPINFOA Startup = { sizeof(Startup) };
        PROCESS_INFORMATION Process;
        char Command[MAX_PATH + 64];

        sprintf(Command, "\"%s\" Stress worker %lu %lu", argv[0], i, Seconds);
        Workers[i] = NULL;
        if (CreateProcessA(NULL, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Process))
        {
            CloseHandle(Process.hThread);
            Workers[i] = Process.hProcess;
        }
        ok(Workers[i] != NULL, "worker %lu: %lu\n", i, GetLastError());
    }

    /* Halfway: while consoles live the count is not empty (special pool allocations are not counted) */
    Sleep(Seconds * 500);
    if (Counted && StressPoolCount(&Files[2], &Messages[2]))
    {
        HKEY Key;
        BOOLEAN SpecialPool = FALSE;

        if (!RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management",
                           0, KEY_QUERY_VALUE, &Key))
        {
            SpecialPool = !RegQueryValueExA(Key, "SpecialPoolTags", NULL, NULL, NULL, NULL);
            RegCloseKey(Key);
        }
        trace("driver pool halfway: %ld objects, %ld messages%s\n", Files[2], Messages[2],
              SpecialPool ? " (special pool on: not counted)" : "");
        if (!SpecialPool)
            ok(Files[2] > Files[0], "no driver objects counted halfway (%ld)\n", Files[2]);
    }

    for (i = 0; i < STRESS_WORKERS; i++)
    {
        DWORD ExitCode = 0xdead;

        if (!Workers[i])
            continue;
        if (WaitForSingleObject(Workers[i], Seconds * 1000 + 5 * 60 * 1000) != WAIT_OBJECT_0)
        {
            ok(0, "worker %lu did not end\n", i);
            TerminateProcess(Workers[i], 1);
        }
        GetExitCodeProcess(Workers[i], &ExitCode);
        ok(ExitCode == 0, "worker %lu: %lu failures\n", i, ExitCode);
        CloseHandle(Workers[i]);
    }

    /* Ended processes are run down by now; give the last closes a moment */
    Sleep(3000);
    if (Counted && StressPoolCount(&Files[1], &Messages[1]))
    {
        trace("driver pool before: %ld objects, %ld messages; after: %ld objects, %ld messages\n",
              Files[0], Messages[0], Files[1], Messages[1]);
        ok(Files[1] == Files[0], "objects: %ld before, %ld after\n", Files[0], Files[1]);
        ok(Messages[1] == Messages[0], "messages: %ld before, %ld after\n", Messages[0], Messages[1]);
    }
}
