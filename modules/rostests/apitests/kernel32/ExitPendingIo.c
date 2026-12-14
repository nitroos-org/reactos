/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Threads and processes that end with requests of several kinds in flight
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A thread leaves at once a pipe read and a directory notification with an event, a socket receive with an event,
 * and a pipe read and a socket receive that only a completion port reports, then ends. The requests with an event
 * are cancelled; the port-only ones stay pending and complete through the port with their data (see also
 * IocpThreadExit). A process ends with a pipe read and a directory notification with an event and a port-only pipe
 * read in it: it ends in time, and its reads did not consume data written afterwards. Each case runs several rounds.
 *
 * The expectations were measured on Windows 10 22H2 with x86 code under WoW64; x64: VERIFY ON ORACLE.
 */

#include "precomp.h"
#include <winsock2.h>

#define ST_PENDING      0x00000103UL
#define ST_CANCELLED    0xC0000120UL

#define KEY_PIPE        0x51
#define KEY_SOCK        0x52
#define DATA            "exit-data!"
#define DATA_LEN        10
#define ROUNDS          5
#define CHILD_EXIT      0x5E

typedef SOCKET (WSAAPI *FN_WSASocketW)(int, int, int, LPWSAPROTOCOL_INFOW, GROUP, DWORD);
typedef int (WSAAPI *FN_bind)(SOCKET, const struct sockaddr *, int);
typedef int (WSAAPI *FN_listen)(SOCKET, int);
typedef int (WSAAPI *FN_getsockname)(SOCKET, struct sockaddr *, int *);
typedef int (WSAAPI *FN_connect)(SOCKET, const struct sockaddr *, int);
typedef SOCKET (WSAAPI *FN_accept)(SOCKET, struct sockaddr *, int *);
typedef int (WSAAPI *FN_send)(SOCKET, const char *, int, int);
typedef int (WSAAPI *FN_closesocket)(SOCKET);
typedef int (WSAAPI *FN_WSARecv)(SOCKET, LPWSABUF, DWORD, LPDWORD, LPDWORD, LPWSAOVERLAPPED,
                                 LPWSAOVERLAPPED_COMPLETION_ROUTINE);
typedef int (WSAAPI *FN_WSAGetLastError)(void);

static struct
{
    FN_WSASocketW WSASocketW;
    FN_bind bind;
    FN_listen listen;
    FN_getsockname getsockname;
    FN_connect connect;
    FN_accept accept;
    FN_send send;
    FN_closesocket closesocket;
    FN_WSARecv WSARecv;
    FN_WSAGetLastError WSAGetLastError;
} Ws;

static int PipeCount;

static
BOOL
LoadWinsock(VOID)
{
    HMODULE Ws2 = LoadLibraryW(L"ws2_32.dll");
    int (WSAAPI *pWSAStartup)(WORD, LPWSADATA);
    WSADATA WsaData;

    if (!Ws2)
        return FALSE;
    pWSAStartup = (PVOID)GetProcAddress(Ws2, "WSAStartup");
    Ws.WSASocketW = (FN_WSASocketW)GetProcAddress(Ws2, "WSASocketW");
    Ws.bind = (FN_bind)GetProcAddress(Ws2, "bind");
    Ws.listen = (FN_listen)GetProcAddress(Ws2, "listen");
    Ws.getsockname = (FN_getsockname)GetProcAddress(Ws2, "getsockname");
    Ws.connect = (FN_connect)GetProcAddress(Ws2, "connect");
    Ws.accept = (FN_accept)GetProcAddress(Ws2, "accept");
    Ws.send = (FN_send)GetProcAddress(Ws2, "send");
    Ws.closesocket = (FN_closesocket)GetProcAddress(Ws2, "closesocket");
    Ws.WSARecv = (FN_WSARecv)GetProcAddress(Ws2, "WSARecv");
    Ws.WSAGetLastError = (FN_WSAGetLastError)GetProcAddress(Ws2, "WSAGetLastError");
    if (!pWSAStartup || !Ws.WSASocketW || !Ws.bind || !Ws.listen || !Ws.getsockname || !Ws.connect ||
        !Ws.accept || !Ws.send || !Ws.closesocket || !Ws.WSARecv ||
        !Ws.WSAGetLastError)
        return FALSE;
    return pWSAStartup(MAKEWORD(2, 2), &WsaData) == 0;
}

/* A listening socket on 127.0.0.1; its port in *Port */
static
SOCKET
Listen(_Out_ PUSHORT Port)
{
    struct sockaddr_in Addr;
    int Len = sizeof(Addr);
    SOCKET Listener;

    Listener = Ws.WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED);
    if (Listener == INVALID_SOCKET)
        return INVALID_SOCKET;
    memset(&Addr, 0, sizeof(Addr));
    Addr.sin_family = AF_INET;
    Addr.sin_addr.s_addr = 0x0100007f;
    if (Ws.bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) ||
        Ws.listen(Listener, 4) ||
        Ws.getsockname(Listener, (struct sockaddr *)&Addr, &Len))
    {
        Ws.closesocket(Listener);
        return INVALID_SOCKET;
    }
    *Port = Addr.sin_port;
    return Listener;
}

static
SOCKET
Connect(_In_ USHORT Port)
{
    struct sockaddr_in Addr;
    SOCKET Sock;

    Sock = Ws.WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED);
    if (Sock == INVALID_SOCKET)
        return INVALID_SOCKET;
    memset(&Addr, 0, sizeof(Addr));
    Addr.sin_family = AF_INET;
    Addr.sin_addr.s_addr = 0x0100007f;
    Addr.sin_port = Port;
    if (Ws.connect(Sock, (struct sockaddr *)&Addr, sizeof(Addr)))
    {
        Ws.closesocket(Sock);
        return INVALID_SOCKET;
    }
    return Sock;
}

/* A connected pair on 127.0.0.1 */
static
BOOL
SocketPair(_Out_ SOCKET *Local, _Out_ SOCKET *Peer)
{
    SOCKET Listener;
    USHORT Port;

    *Local = *Peer = INVALID_SOCKET;
    Listener = Listen(&Port);
    if (Listener == INVALID_SOCKET)
        return FALSE;
    *Peer = Connect(Port);
    if (*Peer != INVALID_SOCKET)
        *Local = Ws.accept(Listener, NULL, NULL);
    Ws.closesocket(Listener);
    if (*Local == INVALID_SOCKET)
    {
        if (*Peer != INVALID_SOCKET)
            Ws.closesocket(*Peer);
        *Peer = INVALID_SOCKET;
        return FALSE;
    }
    return TRUE;
}

static
BOOL
CreatePipePair(_Out_ PHANDLE Server, _Out_ PHANDLE Client, _In_ BOOL InheritClient)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    WCHAR Name[64];

    StringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"\\\\.\\pipe\\rostest_exitpendingio_%lu_%d",
                     GetCurrentProcessId(), PipeCount++);
    *Server = CreateNamedPipeW(Name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_WAIT,
                               1, 4096, 4096, 0, NULL);
    if (*Server == INVALID_HANDLE_VALUE)
        return FALSE;
    *Client = CreateFileW(Name, GENERIC_READ | GENERIC_WRITE, 0, InheritClient ? &Sa : NULL,
                          OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (*Client == INVALID_HANDLE_VALUE)
    {
        CloseHandle(*Server);
        return FALSE;
    }
    return TRUE;
}

static
VOID
WritePipe(_In_ HANDLE Pipe)
{
    OVERLAPPED WriteOv = { 0 };
    DWORD Written = 0;

    WriteOv.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!WriteFile(Pipe, DATA, DATA_LEN, &Written, &WriteOv))
        GetOverlappedResult(Pipe, &WriteOv, &Written, TRUE);
    ok(Written == DATA_LEN, "Wrote %lu bytes\n", Written);
    CloseHandle(WriteOv.hEvent);
}

static
DWORD
PipeBytesLeft(_In_ HANDLE Pipe)
{
    DWORD Available = 0xdeadbeef;

    ok(PeekNamedPipe(Pipe, NULL, 0, NULL, &Available, NULL), "PeekNamedPipe failed: %lu\n", GetLastError());
    return Available;
}

/* A fresh empty directory under %TEMP% */
static
HANDLE
OpenNewDirectory(_Out_writes_(MAX_PATH) PWSTR Path)
{
    WCHAR Temp[MAX_PATH];
    HANDLE Dir;

    GetTempPathW(RTL_NUMBER_OF(Temp), Temp);
    StringCchPrintfW(Path, MAX_PATH, L"%lsexitpendingio_%lu_%d", Temp, GetCurrentProcessId(), PipeCount++);
    if (!CreateDirectoryW(Path, NULL))
        return INVALID_HANDLE_VALUE;
    Dir = CreateFileW(Path, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
    if (Dir == INVALID_HANDLE_VALUE)
        RemoveDirectoryW(Path);
    return Dir;
}

/*
 * The requests one thread leaves behind. The ones with an event: a pipe read, a directory notification, a socket
 * receive. The port-only ones: a pipe read and a socket receive.
 */
typedef struct _ISSUE
{
    HANDLE PipeEvent;
    HANDLE PipePort;
    HANDLE Dir;
    SOCKET SockEvent;
    SOCKET SockPort;
    OVERLAPPED Ov[5];
    CHAR Buffer[5][64];
    DWORD DirBuffer[128];
    DWORD Error[5];
} ISSUE, *PISSUE;

enum { RQ_PIPE_EVENT, RQ_DIR_EVENT, RQ_SOCK_EVENT, RQ_PIPE_PORT, RQ_SOCK_PORT, RQ_COUNT };
static const char * const RqName[RQ_COUNT] = { "pipe, event", "directory, event", "socket, event",
                                               "pipe, port", "socket, port" };

static
DWORD
WINAPI
IssuerThread(_In_ LPVOID Param)
{
    PISSUE Issue = Param;
    WSABUF Buf;
    DWORD Flags;
    int i;

    for (i = 0; i < RQ_COUNT; i++)
        Issue->Error[i] = ERROR_SUCCESS;

    if (Issue->PipeEvent && !ReadFile(Issue->PipeEvent, Issue->Buffer[RQ_PIPE_EVENT], 64, NULL,
                                      &Issue->Ov[RQ_PIPE_EVENT]))
        Issue->Error[RQ_PIPE_EVENT] = GetLastError();
    /* An overlapped ReadDirectoryChangesW returns TRUE also when the notification is pending (Windows 10) */
    if (Issue->Dir)
    {
        if (ReadDirectoryChangesW(Issue->Dir, Issue->DirBuffer, sizeof(Issue->DirBuffer), FALSE,
                                  FILE_NOTIFY_CHANGE_FILE_NAME, NULL, &Issue->Ov[RQ_DIR_EVENT], NULL))
            Issue->Error[RQ_DIR_EVENT] = ((ULONG)Issue->Ov[RQ_DIR_EVENT].Internal == ST_PENDING) ? ERROR_IO_PENDING
                                                                                                : ERROR_SUCCESS;
        else
            Issue->Error[RQ_DIR_EVENT] = GetLastError();
    }
    if (Issue->SockEvent != INVALID_SOCKET)
    {
        Buf.len = 64;
        Buf.buf = Issue->Buffer[RQ_SOCK_EVENT];
        Flags = 0;
        if (Ws.WSARecv(Issue->SockEvent, &Buf, 1, NULL, &Flags, &Issue->Ov[RQ_SOCK_EVENT], NULL))
            Issue->Error[RQ_SOCK_EVENT] = Ws.WSAGetLastError();
    }
    if (Issue->PipePort && !ReadFile(Issue->PipePort, Issue->Buffer[RQ_PIPE_PORT], 64, NULL,
                                     &Issue->Ov[RQ_PIPE_PORT]))
        Issue->Error[RQ_PIPE_PORT] = GetLastError();
    if (Issue->SockPort != INVALID_SOCKET)
    {
        Buf.len = 64;
        Buf.buf = Issue->Buffer[RQ_SOCK_PORT];
        Flags = 0;
        if (Ws.WSARecv(Issue->SockPort, &Buf, 1, NULL, &Flags, &Issue->Ov[RQ_SOCK_PORT], NULL))
            Issue->Error[RQ_SOCK_PORT] = Ws.WSAGetLastError();
    }
    return 0;
}

/* In the child: the issuing thread stays, so that its requests end with the process and not with it */
static
DWORD
WINAPI
ChildIssuerThread(_In_ LPVOID Param)
{
    IssuerThread(Param);
    Sleep(INFINITE);
    return 0;
}

/* A port packet for Key with DATA */
static
VOID
CheckPacket(_In_ ULONG Round, _In_ const char *Label, _In_ HANDLE Port, _In_ ULONG_PTR Key, _In_ PISSUE Issue,
            _In_ int Rq)
{
    LPOVERLAPPED Overlapped = NULL;
    ULONG_PTR GotKey = 0;
    DWORD Bytes = 0;
    BOOL Ret;

    Ret = GetQueuedCompletionStatus(Port, &Bytes, &GotKey, &Overlapped, 5000);
    ok(Ret, "round %lu, %s: no packet (%lu)\n", Round, Label, GetLastError());
    if (!Overlapped)
        return;
    ok(GotKey == Key, "round %lu, %s: key 0x%Ix\n", Round, Label, GotKey);
    ok(Overlapped == &Issue->Ov[Rq], "round %lu, %s: overlapped %p, expected %p\n", Round, Label, Overlapped,
       &Issue->Ov[Rq]);
    ok(Bytes == DATA_LEN, "round %lu, %s: %lu bytes\n", Round, Label, Bytes);
    ok(!memcmp(Issue->Buffer[Rq], DATA, DATA_LEN), "round %lu, %s: buffer is '%.10s'\n", Round, Label,
       Issue->Buffer[Rq]);
}

/* One thread leaves all five requests and ends */
static
VOID
TestThreadExit(_In_ ULONG Round)
{
    HANDLE PipeEventServer, PipePortServer, Thread, Port;
    SOCKET SockEventPeer, SockPortPeer;
    WCHAR DirPath[MAX_PATH];
    LPOVERLAPPED Overlapped;
    ULONG_PTR Key;
    DWORD Bytes, Start, Elapsed;
    PISSUE Issue;
    int i;

    Issue = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Issue));
    if (!Issue)
    {
        skip("round %lu: out of memory\n", Round);
        return;
    }
    if (!CreatePipePair(&PipeEventServer, &Issue->PipeEvent, FALSE) ||
        !CreatePipePair(&PipePortServer, &Issue->PipePort, FALSE))
    {
        skip("round %lu: pipe creation failed: %lu\n", Round, GetLastError());
        HeapFree(GetProcessHeap(), 0, Issue);
        return;
    }
    Issue->Dir = OpenNewDirectory(DirPath);
    ok(Issue->Dir != INVALID_HANDLE_VALUE, "round %lu: directory: %lu\n", Round, GetLastError());
    if (Issue->Dir == INVALID_HANDLE_VALUE)
        Issue->Dir = NULL;
    ok(SocketPair(&Issue->SockEvent, &SockEventPeer), "round %lu: socket pair failed\n", Round);
    ok(SocketPair(&Issue->SockPort, &SockPortPeer), "round %lu: socket pair failed\n", Round);

    Port = CreateIoCompletionPort(Issue->PipePort, NULL, KEY_PIPE, 0);
    ok(Port != NULL, "round %lu: CreateIoCompletionPort failed: %lu\n", Round, GetLastError());
    if (Issue->SockPort != INVALID_SOCKET)
        ok(CreateIoCompletionPort((HANDLE)Issue->SockPort, Port, KEY_SOCK, 0) == Port,
           "round %lu: CreateIoCompletionPort (socket) failed: %lu\n", Round, GetLastError());
    for (i = RQ_PIPE_EVENT; i <= RQ_SOCK_EVENT; i++)
        Issue->Ov[i].hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);

    Thread = CreateThread(NULL, 0, IssuerThread, Issue, 0, NULL);
    ok(Thread != NULL, "round %lu: CreateThread failed: %lu\n", Round, GetLastError());
    if (Thread)
    {
        Start = GetTickCount();
        ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "round %lu: the thread did not end\n", Round);
        Elapsed = GetTickCount() - Start;
        ok(Elapsed < 5000, "round %lu: the thread took %lu ms to end\n", Round, Elapsed);
        CloseHandle(Thread);

        for (i = 0; i < RQ_COUNT; i++)
        {
            if ((i == RQ_DIR_EVENT && !Issue->Dir) ||
                (i == RQ_SOCK_EVENT && Issue->SockEvent == INVALID_SOCKET) ||
                (i == RQ_SOCK_PORT && Issue->SockPort == INVALID_SOCKET))
                continue;
            ok(Issue->Error[i] == ERROR_IO_PENDING, "round %lu, %s: error %lu\n", Round, RqName[i],
               Issue->Error[i]);
        }

        /* The requests with an event were cancelled with the thread */
        for (i = RQ_PIPE_EVENT; i <= RQ_SOCK_EVENT; i++)
        {
            if (Issue->Error[i] != ERROR_IO_PENDING)
                continue;
            ok(WaitForSingleObject(Issue->Ov[i].hEvent, 5000) == WAIT_OBJECT_0, "round %lu, %s: not completed\n",
               Round, RqName[i]);
            ok((ULONG)Issue->Ov[i].Internal == ST_CANCELLED, "round %lu, %s: status 0x%lx\n", Round, RqName[i],
               (ULONG)Issue->Ov[i].Internal);
        }

        /* The port-only ones are still pending, and nothing was reported */
        for (i = RQ_PIPE_PORT; i <= RQ_SOCK_PORT; i++)
        {
            if (Issue->Error[i] != ERROR_IO_PENDING)
                continue;
            ok((ULONG)Issue->Ov[i].Internal == ST_PENDING, "round %lu, %s: status 0x%lx\n", Round, RqName[i],
               (ULONG)Issue->Ov[i].Internal);
        }
        Overlapped = NULL;
        ok(!GetQueuedCompletionStatus(Port, &Bytes, &Key, &Overlapped, 200) && !Overlapped,
           "round %lu: a packet %p before any data\n", Round, Overlapped);

        /* Data completes them through the port */
        if (Issue->Error[RQ_PIPE_PORT] == ERROR_IO_PENDING)
        {
            WritePipe(PipePortServer);
            CheckPacket(Round, RqName[RQ_PIPE_PORT], Port, KEY_PIPE, Issue, RQ_PIPE_PORT);
        }
        if (Issue->Error[RQ_SOCK_PORT] == ERROR_IO_PENDING)
        {
            ok(Ws.send(SockPortPeer, DATA, DATA_LEN, 0) == DATA_LEN, "round %lu: send failed\n", Round);
            CheckPacket(Round, RqName[RQ_SOCK_PORT], Port, KEY_SOCK, Issue, RQ_SOCK_PORT);
        }

        /* The cancelled reads consumed nothing */
        WritePipe(PipeEventServer);
        Sleep(50);
        ok(PipeBytesLeft(Issue->PipeEvent) == DATA_LEN, "round %lu: the cancelled pipe read took data\n", Round);
    }

    for (i = RQ_PIPE_EVENT; i <= RQ_SOCK_EVENT; i++)
        CloseHandle(Issue->Ov[i].hEvent);
    if (Port)
        CloseHandle(Port);
    if (Issue->SockEvent != INVALID_SOCKET)
    {
        Ws.closesocket(Issue->SockEvent);
        Ws.closesocket(SockEventPeer);
    }
    if (Issue->SockPort != INVALID_SOCKET)
    {
        Ws.closesocket(Issue->SockPort);
        Ws.closesocket(SockPortPeer);
    }
    if (Issue->Dir)
    {
        CloseHandle(Issue->Dir);
        RemoveDirectoryW(DirPath);
    }
    CloseHandle(Issue->PipeEvent);
    CloseHandle(Issue->PipePort);
    CloseHandle(PipeEventServer);
    CloseHandle(PipePortServer);
    HeapFree(GetProcessHeap(), 0, Issue);
}

/*
 * Child: a thread leaves a pipe read and a directory notification with an event and a port-only pipe read (on the
 * inherited pipe ends), then the process ends with them in flight. Exit code CHILD_EXIT when every request was
 * pending.
 */
static
VOID
ChildProcess(_In_ HANDLE PipeEvent, _In_ HANDLE PipePort, _In_ PCSTR DirPath)
{
    HANDLE Thread, Port;
    PISSUE Issue;
    BOOL AllPending;
    int i;

    Issue = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Issue));
    if (!Issue)
        ExitProcess(1);
    Issue->PipeEvent = PipeEvent;
    Issue->PipePort = PipePort;
    Issue->SockEvent = INVALID_SOCKET;
    Issue->SockPort = INVALID_SOCKET;
    Issue->Dir = CreateFileA(DirPath, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
    if (Issue->Dir == INVALID_HANDLE_VALUE)
        ExitProcess(2);
    Port = CreateIoCompletionPort(PipePort, NULL, KEY_PIPE, 0);
    Issue->Ov[RQ_PIPE_EVENT].hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Issue->Ov[RQ_DIR_EVENT].hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);

    Thread = CreateThread(NULL, 0, ChildIssuerThread, Issue, CREATE_SUSPENDED, NULL);
    if (!Thread || !Port)
        ExitProcess(3);
    /* the issuing thread stays alive: the requests end with the process */
    ResumeThread(Thread);
    while ((ULONG)Issue->Ov[RQ_PIPE_PORT].Internal == 0 && Issue->Error[RQ_PIPE_PORT] == ERROR_SUCCESS)
        Sleep(1);
    Sleep(20);

    AllPending = TRUE;
    for (i = 0; i < RQ_COUNT; i++)
    {
        if (i == RQ_SOCK_EVENT || i == RQ_SOCK_PORT)
            continue;
        if (Issue->Error[i] != ERROR_IO_PENDING || (ULONG)Issue->Ov[i].Internal != ST_PENDING)
            AllPending = FALSE;
    }
    ExitProcess(AllPending ? CHILD_EXIT : 4);
}

static
VOID
TestProcessExit(_In_ ULONG Round, _In_ const char *Self)
{
    STARTUPINFOA StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    HANDLE PipeEventServer, PipeEventClient, PipePortServer, PipePortClient;
    CHAR CommandLine[2 * MAX_PATH + 96];
    CHAR DirPath[MAX_PATH], Temp[MAX_PATH];
    DWORD ExitCode = 0xdeadbeef, Start, Elapsed;

    if (!CreatePipePair(&PipeEventServer, &PipeEventClient, TRUE) ||
        !CreatePipePair(&PipePortServer, &PipePortClient, TRUE))
    {
        skip("round %lu: pipe creation failed: %lu\n", Round, GetLastError());
        return;
    }

    /* the child watches a directory of its own; it is removed once the child is gone */
    GetTempPathA(RTL_NUMBER_OF(Temp), Temp);
    StringCchPrintfA(DirPath, RTL_NUMBER_OF(DirPath), "%sexitpendingio_%lu_p%lu", Temp, GetCurrentProcessId(), Round);
    CreateDirectoryA(DirPath, NULL);

    StringCchPrintfA(CommandLine, RTL_NUMBER_OF(CommandLine), "\"%s\" ExitPendingIo child %Iu %Iu \"%s\"", Self,
                     (ULONG_PTR)PipeEventClient, (ULONG_PTR)PipePortClient, DirPath);
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        skip("round %lu: CreateProcess failed: %lu\n", Round, GetLastError());
        RemoveDirectoryA(DirPath);
        CloseHandle(PipeEventServer);
        CloseHandle(PipeEventClient);
        CloseHandle(PipePortServer);
        CloseHandle(PipePortClient);
        return;
    }
    Start = GetTickCount();

    ok(WaitForSingleObject(ProcessInfo.hProcess, 30000) == WAIT_OBJECT_0, "round %lu: the child did not end\n",
       Round);
    Elapsed = GetTickCount() - Start;
    ok(Elapsed < 10000, "round %lu: the child took %lu ms\n", Round, Elapsed);
    GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);
    ok(ExitCode == CHILD_EXIT, "round %lu: child exit code %lu\n", Round, ExitCode);

    /* The child's reads ended with it: data written now stays in the pipes */
    WritePipe(PipeEventServer);
    WritePipe(PipePortServer);
    Sleep(50);
    ok(PipeBytesLeft(PipeEventClient) == DATA_LEN, "round %lu: data of the event pipe was consumed\n", Round);
    ok(PipeBytesLeft(PipePortClient) == DATA_LEN, "round %lu: data of the port pipe was consumed\n", Round);

    ok(RemoveDirectoryA(DirPath), "round %lu: RemoveDirectory failed: %lu\n", Round, GetLastError());
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
    CloseHandle(PipeEventServer);
    CloseHandle(PipeEventClient);
    CloseHandle(PipePortServer);
    CloseHandle(PipePortClient);
}

START_TEST(ExitPendingIo)
{
    char **Argv;
    int Argc;
    ULONG Round;

    Argc = winetest_get_mainargs(&Argv);
    if (Argc >= 6 && !strcmp(Argv[2], "child"))
    {
        ChildProcess((HANDLE)(ULONG_PTR)_strtoui64(Argv[3], NULL, 10),
                     (HANDLE)(ULONG_PTR)_strtoui64(Argv[4], NULL, 10), Argv[5]);
        return;
    }

    for (Round = 0; Round < ROUNDS; Round++)
        TestProcessExit(Round, Argv[0]);

    if (!LoadWinsock())
    {
        skip("ws2_32 is not available\n");
        return;
    }
    for (Round = 0; Round < ROUNDS; Round++)
        TestThreadExit(Round);
}
