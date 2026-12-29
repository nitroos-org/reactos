/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     A socket made from the protocol information of WSADuplicateSocket after the source closed its own
 *              socket: it works, a child can inherit it, accept works on it, and its close ends the endpoint
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values are what Windows 10 22H2 does. The child is this program, started with the test name
 * duplicateclosechild and the socket handle in the environment; it reports through its exit code (a bit per failed
 * check). Loopback only.
 */

#include "ws2_32.h"
#include <winuser.h>

#define CHILD_STARTUP     0x01
#define CHILD_GETPEERNAME 0x02
#define CHILD_SEND        0x04
#define CHILD_RECV        0x08
#define CHILD_CLOSE       0x10

START_TEST(duplicateclosechild)
{
    WCHAR Text[32];
    WSADATA Data;
    SOCKET s;
    struct sockaddr_in Peer;
    int Length = sizeof(Peer);
    char Buffer[16];
    DWORD Failed = 0;

    if (!GetEnvironmentVariableW(L"WS2_32_DUPLICATE_SOCKET", Text, RTL_NUMBER_OF(Text)) ||
        WSAStartup(MAKEWORD(2, 2), &Data) != 0)
    {
        ExitProcess(CHILD_STARTUP);
    }
    s = (SOCKET)(ULONG_PTR)wcstoul(Text, NULL, 16);

    if (getpeername(s, (struct sockaddr *)&Peer, &Length) != 0)
        Failed |= CHILD_GETPEERNAME;
    if (send(s, "hello", 5, 0) != 5)
        Failed |= CHILD_SEND;
    if (recv(s, Buffer, sizeof(Buffer), 0) != 1 || Buffer[0] != 'x')
        Failed |= CHILD_RECV;
    if (closesocket(s) != 0)
        Failed |= CHILD_CLOSE;
    WSACleanup();
    ExitProcess(Failed);
}

static void LoopbackAddress(struct sockaddr_in *Addr)
{
    ZeroMemory(Addr, sizeof(*Addr));
    Addr->sin_family = AF_INET;
    Addr->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
}

/* A connected pair. The peer's receives end after 10 s. No child inherits the peer */
static BOOL ConnectedPair(SOCKET *Peer, SOCKET *Source)
{
    struct sockaddr_in Addr;
    int Length = sizeof(Addr), Timeout = 10000;
    SOCKET Listener;

    LoopbackAddress(&Addr);
    Listener = socket(AF_INET, SOCK_STREAM, 0);
    *Peer = socket(AF_INET, SOCK_STREAM, 0);
    *Source = INVALID_SOCKET;
    if (bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) == 0 &&
        getsockname(Listener, (struct sockaddr *)&Addr, &Length) == 0 &&
        listen(Listener, 1) == 0 &&
        connect(*Peer, (struct sockaddr *)&Addr, sizeof(Addr)) == 0)
    {
        *Source = accept(Listener, NULL, NULL);
    }
    ok(*Source != INVALID_SOCKET, "no connection: %d\n", WSAGetLastError());
    closesocket(Listener);
    setsockopt(*Peer, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));
    SetHandleInformation((HANDLE)*Peer, HANDLE_FLAG_INHERIT, 0);
    return *Source != INVALID_SOCKET;
}

static void Duplicate(SOCKET s, WSAPROTOCOL_INFOW *Info)
{
    ZeroMemory(Info, sizeof(*Info));
    ok(WSADuplicateSocketW(s, GetCurrentProcessId(), Info) == 0, "WSADuplicateSocket failed: %d\n", WSAGetLastError());
}

static SOCKET Create(WSAPROTOCOL_INFOW *Info)
{
    SOCKET s = WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, Info, 0, WSA_FLAG_OVERLAPPED);

    ok(s != INVALID_SOCKET, "WSASocket failed: %d\n", WSAGetLastError());
    return s;
}

#define CLOSE(s) ok(closesocket(s) == 0, "closesocket failed: %d\n", WSAGetLastError())

/* Two duplicates, the source closed: each socket made from them works, the connection ends with the last one */
static void Test_TwoDuplicates(void)
{
    SOCKET Peer, Source, s;
    WSAPROTOCOL_INFOW Info[2];
    struct sockaddr_in Addr;
    char Buffer[16];
    int Length, i, Received;

    if (!ConnectedPair(&Peer, &Source))
        return;
    Duplicate(Source, &Info[0]);
    Duplicate(Source, &Info[1]);
    CLOSE(Source);
    for (i = 0; i < 2; i++)
    {
        s = Create(&Info[i]);
        Length = sizeof(Addr);
        ok(getpeername(s, (struct sockaddr *)&Addr, &Length) == 0, "%d: getpeername failed: %d\n", i, WSAGetLastError());
        ok(send(s, "abc", 3, 0) == 3, "%d: send failed: %d\n", i, WSAGetLastError());
        Received = recv(Peer, Buffer, sizeof(Buffer), 0);
        ok(Received == 3, "%d: the peer received %d: %d\n", i, Received, WSAGetLastError());
        CLOSE(s);
    }
    Received = recv(Peer, Buffer, sizeof(Buffer), 0);
    ok(Received == 0, "the connection did not end with its last socket: %d, %d\n", Received, WSAGetLastError());
    closesocket(Peer);
}

/* The new socket goes on to a child by inheritance */
static void Test_Child(void)
{
    SOCKET Peer, Source, s;
    WSAPROTOCOL_INFOW Info;
    WCHAR Image[MAX_PATH], Command[MAX_PATH + 64], Text[32];
    STARTUPINFOW Si;
    PROCESS_INFORMATION Pi;
    char Buffer[16];
    DWORD Exit = 0xdead;
    int Received;

    if (!ConnectedPair(&Peer, &Source))
        return;
    Duplicate(Source, &Info);
    CLOSE(Source);
    s = Create(&Info);

    GetModuleFileNameW(NULL, Image, RTL_NUMBER_OF(Image));
    wsprintfW(Command, L"\"%s\" duplicateclosechild", Image);
    wsprintfW(Text, L"%lx", (ULONG)(ULONG_PTR)s);
    SetEnvironmentVariableW(L"WS2_32_DUPLICATE_SOCKET", Text);
    ZeroMemory(&Si, sizeof(Si));
    Si.cb = sizeof(Si);
    if (!CreateProcessW(NULL, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Si, &Pi))
    {
        ok(FALSE, "CreateProcess failed: %lu\n", GetLastError());
        CLOSE(s);
    }
    else
    {
        CLOSE(s);
        Received = recv(Peer, Buffer, sizeof(Buffer), 0);
        ok(Received == 5 && !memcmp(Buffer, "hello", 5), "received %d from the child: %d\n", Received, WSAGetLastError());
        ok(send(Peer, "x", 1, 0) == 1, "send failed: %d\n", WSAGetLastError());
        ok(WaitForSingleObject(Pi.hProcess, 20000) == WAIT_OBJECT_0, "the child did not finish\n");
        GetExitCodeProcess(Pi.hProcess, &Exit);
        ok(Exit == 0, "the child's checks failed: 0x%lx (1 startup, 2 getpeername, 4 send, 8 recv, 0x10 closesocket)\n", Exit);
        Received = recv(Peer, Buffer, sizeof(Buffer), 0);
        ok(Received == 0, "the connection did not end with the child's socket: %d, %d\n", Received, WSAGetLastError());
        TerminateProcess(Pi.hProcess, 0);
        CloseHandle(Pi.hThread);
        CloseHandle(Pi.hProcess);
    }
    SetEnvironmentVariableW(L"WS2_32_DUPLICATE_SOCKET", NULL);
    closesocket(Peer);
}

/* A stream socket the source left new (0), bound (1) or listening (2), and one it keeps open (3, listening) */
static void Test_Listener(int Kind)
{
    SOCKET Source, s, Client, Accepted;
    WSAPROTOCOL_INFOW Info;
    struct sockaddr_in Addr;
    int Length = sizeof(Addr), Received;
    char Buffer[16];
    fd_set Set;
    struct timeval Time = {5, 0};
    DWORD Timeout = 5000;

    LoopbackAddress(&Addr);
    Source = socket(AF_INET, SOCK_STREAM, 0);
    if (Kind >= 1)
        ok(bind(Source, (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "%d: bind failed: %d\n", Kind, WSAGetLastError());
    if (Kind >= 2)
        ok(listen(Source, 2) == 0, "%d: listen failed: %d\n", Kind, WSAGetLastError());
    Duplicate(Source, &Info);
    if (Kind != 3)
        CLOSE(Source);
    s = Create(&Info);
    if (Kind == 0)
        ok(bind(s, (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "%d: bind failed: %d\n", Kind, WSAGetLastError());
    ok(getsockname(s, (struct sockaddr *)&Addr, &Length) == 0, "%d: getsockname failed: %d\n", Kind, WSAGetLastError());
    if (Kind < 2)
        ok(listen(s, 2) == 0, "%d: listen failed: %d\n", Kind, WSAGetLastError());

    Client = socket(AF_INET, SOCK_STREAM, 0);
    ok(connect(Client, (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "%d: connect failed: %d\n", Kind, WSAGetLastError());
    FD_ZERO(&Set);
    FD_SET(s, &Set);
    Received = select(0, &Set, NULL, NULL, &Time);
    ok(Received == 1, "%d: no connection to accept: %d, %d\n", Kind, Received, WSAGetLastError());
    if (Received == 1)
    {
        Accepted = accept(s, NULL, NULL);
        ok(Accepted != INVALID_SOCKET && Accepted != s, "%d: accept failed: %d\n", Kind, WSAGetLastError());
        if (Accepted != INVALID_SOCKET && Accepted != s)
        {
            setsockopt(Accepted, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));
            ok(send(Client, "abc", 3, 0) == 3, "%d: send failed: %d\n", Kind, WSAGetLastError());
            Received = recv(Accepted, Buffer, sizeof(Buffer), 0);
            ok(Received == 3, "%d: received %d: %d\n", Kind, Received, WSAGetLastError());
            CLOSE(Accepted);
        }
    }
    closesocket(Client);
    CLOSE(s);
    if (Kind == 3)
        CLOSE(Source);

    /* Nothing keeps the port */
    s = socket(AF_INET, SOCK_STREAM, 0);
    ok(connect(s, (struct sockaddr *)&Addr, sizeof(Addr)) == SOCKET_ERROR, "%d: the port still listens\n", Kind);
    closesocket(s);
}

/* A connected datagram socket keeps its peer; its port is free after the close */
static void Test_Datagram(void)
{
    SOCKET Peer, Source, s;
    WSAPROTOCOL_INFOW Info;
    struct sockaddr_in PeerAddr, Addr, Name;
    int Length = sizeof(PeerAddr), Received, Timeout = 5000;
    char Buffer[16];

    LoopbackAddress(&PeerAddr);
    LoopbackAddress(&Addr);
    Peer = socket(AF_INET, SOCK_DGRAM, 0);
    ok(bind(Peer, (struct sockaddr *)&PeerAddr, sizeof(PeerAddr)) == 0, "bind failed: %d\n", WSAGetLastError());
    getsockname(Peer, (struct sockaddr *)&PeerAddr, &Length);
    setsockopt(Peer, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));
    Source = socket(AF_INET, SOCK_DGRAM, 0);
    ok(bind(Source, (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(connect(Source, (struct sockaddr *)&PeerAddr, sizeof(PeerAddr)) == 0, "connect failed: %d\n", WSAGetLastError());
    Length = sizeof(Addr);
    getsockname(Source, (struct sockaddr *)&Addr, &Length);
    Duplicate(Source, &Info);
    CLOSE(Source);
    s = Create(&Info);
    Length = sizeof(Name);
    ZeroMemory(&Name, sizeof(Name));
    ok(getpeername(s, (struct sockaddr *)&Name, &Length) == 0, "getpeername failed: %d\n", WSAGetLastError());
    ok(Name.sin_port == PeerAddr.sin_port, "the peer has port %u, not %u\n", ntohs(Name.sin_port), ntohs(PeerAddr.sin_port));
    ok(send(s, "abc", 3, 0) == 3, "send failed: %d\n", WSAGetLastError());
    Received = recv(Peer, Buffer, sizeof(Buffer), 0);
    ok(Received == 3, "received %d: %d\n", Received, WSAGetLastError());
    CLOSE(s);
    s = socket(AF_INET, SOCK_DGRAM, 0);
    ok(bind(s, (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "the port is not free: %d\n", WSAGetLastError());
    closesocket(s);
    closesocket(Peer);
}

/* The source's connect is under way when it is duplicated and succeeds later: the port listens only then. The new
 * socket is made before that (Late FALSE) or after it, the source closed at once (Open FALSE) or at the end. The new
 * socket works, but getpeername knows the peer only when the source, still open, knew it at that time.
 * Own: the source makes no connect, the new socket does */
static void Test_ConnectUnderWay(BOOL Late, BOOL Open, BOOL Own)
{
    SOCKET Listener, Source, s = INVALID_SOCKET, Peer = INVALID_SOCKET;
    WSAPROTOCOL_INFOW Info;
    struct sockaddr_in Addr, Local;
    int Length = sizeof(Addr), Result, Error, Timeout = 5000;
    BOOL Known = Own || (Late && Open);
    ULONG NonBlocking = 1;
    char Buffer[16];
    fd_set Set;
    struct timeval Time = {8, 0};

    LoopbackAddress(&Addr);
    LoopbackAddress(&Local);
    Listener = socket(AF_INET, SOCK_STREAM, 0);
    ok(bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "bind failed: %d\n", WSAGetLastError());
    getsockname(Listener, (struct sockaddr *)&Addr, &Length);
    Source = socket(AF_INET, SOCK_STREAM, 0);
    ioctlsocket(Source, FIONBIO, &NonBlocking);
    if (Own)
        ok(bind(Source, (struct sockaddr *)&Local, sizeof(Local)) == 0, "bind failed: %d\n", WSAGetLastError());
    else
        ok(connect(Source, (struct sockaddr *)&Addr, sizeof(Addr)) == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK,
           "connect: error %d\n", WSAGetLastError());
    Duplicate(Source, &Info);
    if (!Open)
        CLOSE(Source);
    if (!Late)
        s = Create(&Info);
    if (Own)
        ok(connect(s, (struct sockaddr *)&Addr, sizeof(Addr)) == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK,
           "connect: error %d\n", WSAGetLastError());

    ok(listen(Listener, 1) == 0, "listen failed: %d\n", WSAGetLastError());
    FD_ZERO(&Set);
    FD_SET(Listener, &Set);
    if (select(0, &Set, NULL, NULL, &Time) == 1)
        Peer = accept(Listener, NULL, NULL);
    ok(Peer != INVALID_SOCKET, "%d %d %d: no connection\n", Late, Open, Own);
    setsockopt(Peer, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));
    Sleep(200);
    if (Late)
        s = Create(&Info);

    FD_ZERO(&Set);
    FD_SET(s, &Set);
    ok(select(0, NULL, &Set, NULL, &Time) == 1, "%d %d %d: the new socket is not writable\n", Late, Open, Own);
    Length = sizeof(Local);
    Result = getpeername(s, (struct sockaddr *)&Local, &Length);
    Error = Result ? WSAGetLastError() : 0;
    ok(Error == (Known ? 0 : WSAENOTCONN), "%d %d %d: getpeername gave error %d\n", Late, Open, Own, Error);
    ok(send(s, "abc", 3, 0) == 3, "%d %d %d: send failed: %d\n", Late, Open, Own, WSAGetLastError());
    Result = recv(Peer, Buffer, sizeof(Buffer), 0);
    ok(Result == 3, "%d %d %d: the peer received %d: %d\n", Late, Open, Own, Result, WSAGetLastError());
    CLOSE(s);
    if (Open)
        CLOSE(Source);
    Result = recv(Peer, Buffer, sizeof(Buffer), 0);
    ok(Result == 0, "%d %d %d: the connection did not end with its last socket: %d, %d\n", Late, Open, Own, Result,
       WSAGetLastError());
    closesocket(Peer);
    closesocket(Listener);
}

/* A non-blocking connect that succeeds while the source is open, and the source closed before the new socket is made.
 * Before: duplicated during the connect, not after it. Asked: select on the source notices the end of the connect */
static void Test_ConnectThenClose(BOOL Before, BOOL Asked)
{
    SOCKET Listener, Source, s, Peer;
    WSAPROTOCOL_INFOW Info;
    struct sockaddr_in Addr, Name;
    int Length = sizeof(Addr);
    ULONG NonBlocking = 1;
    fd_set Set;
    struct timeval Time = {8, 0};

    LoopbackAddress(&Addr);
    Listener = socket(AF_INET, SOCK_STREAM, 0);
    ok(bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "bind failed: %d\n", WSAGetLastError());
    getsockname(Listener, (struct sockaddr *)&Addr, &Length);
    if (!Before)
        ok(listen(Listener, 1) == 0, "listen failed: %d\n", WSAGetLastError());
    Source = socket(AF_INET, SOCK_STREAM, 0);
    ioctlsocket(Source, FIONBIO, &NonBlocking);
    connect(Source, (struct sockaddr *)&Addr, sizeof(Addr));
    if (Before)
    {
        Duplicate(Source, &Info);
        ok(listen(Listener, 1) == 0, "listen failed: %d\n", WSAGetLastError());
    }
    if (Asked)
    {
        FD_ZERO(&Set);
        FD_SET(Source, &Set);
        ok(select(0, NULL, &Set, NULL, &Time) == 1, "%d %d: the connect did not end\n", Before, Asked);
    }
    else
    {
        /* no wait in which the socket could notice */
        Sleep(4000);
    }
    if (!Before)
        Duplicate(Source, &Info);
    CLOSE(Source);
    s = Create(&Info);
    Length = sizeof(Name);
    ZeroMemory(&Name, sizeof(Name));
    ok(getpeername(s, (struct sockaddr *)&Name, &Length) == 0, "%d %d: getpeername failed: %d\n", Before, Asked, WSAGetLastError());
    ok(Name.sin_port == Addr.sin_port, "%d %d: the peer has port %u, not %u\n", Before, Asked, ntohs(Name.sin_port), ntohs(Addr.sin_port));
    Peer = accept(Listener, NULL, NULL);
    ok(Peer != INVALID_SOCKET, "%d %d: accept failed: %d\n", Before, Asked, WSAGetLastError());
    CLOSE(s);
    closesocket(Peer);
    closesocket(Listener);
}

/* A duplicate of a duplicate whose first source closed during its connect. Open: the first new socket is still there */
static void Test_SecondDuplicate(BOOL Open)
{
    SOCKET Listener, Source, First, s, Peer = INVALID_SOCKET;
    WSAPROTOCOL_INFOW Info, Second;
    struct sockaddr_in Addr, Name;
    int Length = sizeof(Addr), Result;
    ULONG NonBlocking = 1;
    fd_set Set;
    struct timeval Time = {8, 0};

    LoopbackAddress(&Addr);
    Listener = socket(AF_INET, SOCK_STREAM, 0);
    ok(bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "bind failed: %d\n", WSAGetLastError());
    getsockname(Listener, (struct sockaddr *)&Addr, &Length);
    Source = socket(AF_INET, SOCK_STREAM, 0);
    ioctlsocket(Source, FIONBIO, &NonBlocking);
    connect(Source, (struct sockaddr *)&Addr, sizeof(Addr));
    Duplicate(Source, &Info);
    CLOSE(Source);
    First = Create(&Info);
    Duplicate(First, &Second);
    ok(listen(Listener, 1) == 0, "listen failed: %d\n", WSAGetLastError());
    FD_ZERO(&Set);
    FD_SET(Listener, &Set);
    if (select(0, &Set, NULL, NULL, &Time) == 1)
        Peer = accept(Listener, NULL, NULL);
    ok(Peer != INVALID_SOCKET, "%d: no connection\n", Open);
    if (!Open)
        CLOSE(First);
    s = Create(&Second);
    Length = sizeof(Name);
    Result = getpeername(s, (struct sockaddr *)&Name, &Length);
    ok(Result == SOCKET_ERROR && WSAGetLastError() == WSAENOTCONN, "%d: getpeername returned %d, error %d\n", Open, Result, WSAGetLastError());
    if (Open)
        CLOSE(First);
    CLOSE(s);
    closesocket(Peer);
    closesocket(Listener);
}

START_TEST(duplicateclose)
{
    WSADATA Data;
    int Kind;

    ok(WSAStartup(MAKEWORD(2, 2), &Data) == 0, "WSAStartup failed\n");
    Test_TwoDuplicates();
    Test_Child();
    for (Kind = 0; Kind < 4; Kind++)
        Test_Listener(Kind);
    Test_Datagram();
    Test_ConnectUnderWay(FALSE, FALSE, FALSE);
    Test_ConnectUnderWay(TRUE, FALSE, FALSE);
    Test_ConnectUnderWay(FALSE, TRUE, FALSE);
    Test_ConnectUnderWay(TRUE, TRUE, FALSE);
    Test_ConnectUnderWay(FALSE, FALSE, TRUE);
    Test_ConnectThenClose(FALSE, TRUE);
    Test_ConnectThenClose(FALSE, FALSE);
    Test_ConnectThenClose(TRUE, FALSE);
    Test_ConnectThenClose(TRUE, TRUE);
    Test_SecondDuplicate(TRUE);
    Test_SecondDuplicate(FALSE);
    WSACleanup();
}
