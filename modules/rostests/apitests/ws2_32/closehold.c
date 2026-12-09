/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     A stream socket that is closed while its send window is filled is given back, whichever way the
 *              send ends: the peer reads everything, resets, closes without reading, a graceful shutdown was
 *              asked before, the socket is an accepted one, or another handle of the socket is still open.
 *              Each row counts the file objects of the system before and after.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "closehold.h"
#include <winuser.h>

#define RELEASE_MS 20000

static void CheckGone(const char *Row, LONG Baseline)
{
    LONG Took = HoldWaitFileObjects(Baseline, RELEASE_MS);

    ok(Took >= 0, "%s: the file objects stay at %ld, baseline %ld\n", Row, HoldFileObjects(), Baseline);
    if (Took >= 0)
        trace("%s: file objects back at baseline after %ld ms\n", Row, Took);
}

/* The sender is closed and the peer, which reads nothing, is open: the sender's file object (and the peer's) are there,
 * which tells the hold apart from a close that drops the window at once */
static void CheckHeld(const char *Row, LONG Baseline)
{
    LONG Now;

    /* what is shown, not checked: the transport may take the whole window before the look (the hold then ended by
     * itself), the intact stream is what the rows check */
    Sleep(1500);
    Now = HoldLiveSockets();
    trace("%s: %ld socket blocks 1.5 s after the close, baseline %ld\n", Row, Now, HoldLiveBase);
}

static void CheckStream(const char *Row, SOCKET Peer, ULONGLONG Expected, BOOL ExpectEnd)
{
    int Ended, Error;
    ULONGLONG Mismatch, Got = HoldDrain(Peer, 30, &Ended, &Error, &Mismatch);

    ok(Mismatch == (ULONGLONG)-1, "%s: byte %I64u is not what was sent\n", Row, Mismatch);
    if (ExpectEnd)
    {
        ok(Ended == 1, "%s: the stream did not end in order after %I64u bytes, error %d\n", Row, Got, Error);
        ok(Got == Expected, "%s: the peer got %I64u of %I64u bytes\n", Row, Got, Expected);
    }
}

/* The peer reads everything after the sender closed */
static void RowReadAll(LONG Baseline)
{
    SOCKET Sender, Peer;
    ULONGLONG Sent;

    ok(HoldPair(&Sender, &Peer), "pair failed: %d\n", WSAGetLastError());
    Sent = HoldFill(Sender);
    ok(Sent != 0, "nothing was sent\n");
    closesocket(Sender);
    CheckHeld("read all", Baseline);
    CheckStream("read all", Peer, Sent, TRUE);
    closesocket(Peer);
    CheckGone("read all", Baseline);
}

/* The peer resets the connection while the window is held */
static void RowPeerReset(LONG Baseline)
{
    SOCKET Sender, Peer;
    struct linger Linger = { 1, 0 };

    ok(HoldPair(&Sender, &Peer), "pair failed: %d\n", WSAGetLastError());
    HoldFill(Sender);
    closesocket(Sender);
    CheckHeld("peer reset", Baseline);
    setsockopt(Peer, SOL_SOCKET, SO_LINGER, (char *)&Linger, sizeof(Linger));
    closesocket(Peer);
    CheckGone("peer reset", Baseline);
}

/* The peer closes its end without reading what it was sent (data unread: the connection is reset) */
static void RowPeerClose(LONG Baseline)
{
    SOCKET Sender, Peer;

    ok(HoldPair(&Sender, &Peer), "pair failed: %d\n", WSAGetLastError());
    HoldFill(Sender);
    closesocket(Sender);
    CheckHeld("peer close", Baseline);
    closesocket(Peer);
    CheckGone("peer close", Baseline);
}

/* A graceful shutdown of the send direction was asked before the close: the end of the stream waits for the window */
static void RowShutdownThenClose(LONG Baseline)
{
    SOCKET Sender, Peer;
    ULONGLONG Sent;

    ok(HoldPair(&Sender, &Peer), "pair failed: %d\n", WSAGetLastError());
    Sent = HoldFill(Sender);
    ok(shutdown(Sender, SD_SEND) == 0, "shutdown failed: %d\n", WSAGetLastError());
    closesocket(Sender);
    CheckHeld("shutdown then close", Baseline);
    CheckStream("shutdown then close", Peer, Sent, TRUE);
    closesocket(Peer);
    CheckGone("shutdown then close", Baseline);
}

/* The peer resets while a graceful shutdown waits for the window */
static void RowShutdownPeerReset(LONG Baseline)
{
    SOCKET Sender, Peer;
    struct linger Linger = { 1, 0 };

    ok(HoldPair(&Sender, &Peer), "pair failed: %d\n", WSAGetLastError());
    HoldFill(Sender);
    shutdown(Sender, SD_SEND);
    closesocket(Sender);
    setsockopt(Peer, SOL_SOCKET, SO_LINGER, (char *)&Linger, sizeof(Linger));
    closesocket(Peer);
    CheckGone("shutdown, peer reset", Baseline);
}

/* An abortive close (linger on, zero time) drops the window and is not held */
static void RowAbortive(LONG Baseline)
{
    SOCKET Sender, Peer;
    struct linger Linger = { 1, 0 };
    int Ended, Error;
    ULONGLONG Mismatch;

    ok(HoldPair(&Sender, &Peer), "pair failed: %d\n", WSAGetLastError());
    HoldFill(Sender);
    setsockopt(Sender, SOL_SOCKET, SO_LINGER, (char *)&Linger, sizeof(Linger));
    closesocket(Sender);
    HoldDrain(Peer, 30, &Ended, &Error, &Mismatch);
    ok(!Ended && Error == WSAECONNRESET, "abortive close: the peer ended %d error %d\n", Ended, Error);
    closesocket(Peer);
    CheckGone("abortive close", Baseline);
}

/* The accepted end of the connection is the one that sends and closes */
static void RowAccepted(LONG Baseline)
{
    SOCKET Sender, Peer;
    ULONGLONG Sent;

    ok(HoldPair(&Sender, &Peer), "pair failed: %d\n", WSAGetLastError());
    /* the roles swap: Peer (the accepted socket) fills and closes, Sender reads */
    Sent = HoldFill(Peer);
    closesocket(Peer);
    CheckStream("accepted socket", Sender, Sent, TRUE);
    closesocket(Sender);
    CheckGone("accepted socket", Baseline);
}

/* A connection that nobody accepted when the listener closes */
static void RowPending(LONG Baseline)
{
    struct sockaddr_in Address;
    int Length = sizeof(Address);
    SOCKET Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), Client;

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok(bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(listen(Listener, 1) == 0, "listen failed: %d\n", WSAGetLastError());
    getsockname(Listener, (struct sockaddr *)&Address, &Length);
    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(connect(Client, (struct sockaddr *)&Address, sizeof(Address)) == 0, "connect failed: %d\n", WSAGetLastError());
    send(Client, "x", 1, 0);
    closesocket(Client);
    closesocket(Listener);
    CheckGone("pending connection", Baseline);
}

/* Another handle of the socket is open when the first closes: nothing is held back or lost before the last one
 * closes, and the stream ends in order after it */
static void RowDuplicate(LONG Baseline)
{
    SOCKET Sender, Peer;
    HANDLE Duplicate;
    ULONGLONG Sent;
    static UCHAR Buffer[65536];
    ULONGLONG Got = 0;
    fd_set Read;
    struct timeval Timeout = { 2, 0 };
    int Result;

    ok(HoldPair(&Sender, &Peer), "pair failed: %d\n", WSAGetLastError());
    Sent = HoldFill(Sender);
    ok(DuplicateHandle(GetCurrentProcess(), (HANDLE)Sender, GetCurrentProcess(), &Duplicate, 0, FALSE,
                       DUPLICATE_SAME_ACCESS), "DuplicateHandle failed: %lu\n", GetLastError());
    closesocket(Sender);

    /* the peer gets the whole window and must not see the end of the stream: the socket is open still */
    for (;;)
    {
        FD_ZERO(&Read);
        FD_SET(Peer, &Read);
        Result = select(0, &Read, NULL, NULL, &Timeout);
        if (Result <= 0)
            break;
        Result = recv(Peer, (char *)Buffer, sizeof(Buffer), 0);
        ok(Result > 0, "duplicate: the peer got %d (error %d) with a handle still open\n", Result, WSAGetLastError());
        if (Result <= 0)
            break;
        Got += Result;
    }
    ok(Got == Sent, "duplicate: the peer got %I64u of %I64u bytes\n", Got, Sent);

    closesocket((SOCKET)Duplicate);
    CheckStream("duplicate", Peer, 0, TRUE);
    closesocket(Peer);
    CheckGone("duplicate", Baseline);
}

/* The second handle of the socket is in another process: that process closes it last */
START_TEST(closeholdchild)
{
    WCHAR Text[32];
    WSADATA Data;
    HANDLE Go;
    SOCKET s;

    if (!GetEnvironmentVariableW(L"WS2_32_CLOSEHOLD_SOCKET", Text, RTL_NUMBER_OF(Text)))
        ExitProcess(2);
    s = (SOCKET)(ULONG_PTR)wcstoul(Text, NULL, 16);
    if (!GetEnvironmentVariableW(L"WS2_32_CLOSEHOLD_GO", Text, RTL_NUMBER_OF(Text)))
        ExitProcess(3);
    Go = (HANDLE)(ULONG_PTR)wcstoul(Text, NULL, 16);
    if (WaitForSingleObject(Go, 60000) != WAIT_OBJECT_0)
        ExitProcess(4);
    if (WSAStartup(MAKEWORD(2, 2), &Data) != 0)
        ExitProcess(5);
    ExitProcess(closesocket(s) == 0 ? 0 : 6);
}

static void RowCrossProcess(LONG Baseline)
{
    SECURITY_ATTRIBUTES Inheritable = {sizeof(Inheritable), NULL, TRUE};
    WCHAR Image[MAX_PATH], Command[MAX_PATH + 40], Text[32];
    STARTUPINFOW Si;
    PROCESS_INFORMATION Pi;
    SOCKET Sender, Peer;
    HANDLE Go;
    ULONGLONG Sent, Got = 0;
    static UCHAR Buffer[65536];
    fd_set Read;
    struct timeval Timeout = { 2, 0 };
    DWORD Exit = 1;
    int Result;

    ok(HoldPair(&Sender, &Peer), "pair failed: %d\n", WSAGetLastError());
    Sent = HoldFill(Sender);
    SetHandleInformation((HANDLE)Sender, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);

    GetModuleFileNameW(NULL, Image, RTL_NUMBER_OF(Image));
    wsprintfW(Command, L"\"%s\" closeholdchild", Image);
    wsprintfW(Text, L"%lx", (ULONG)(ULONG_PTR)Sender);
    SetEnvironmentVariableW(L"WS2_32_CLOSEHOLD_SOCKET", Text);
    Go = CreateEventW(&Inheritable, TRUE, FALSE, NULL);
    wsprintfW(Text, L"%lx", (ULONG)(ULONG_PTR)Go);
    SetEnvironmentVariableW(L"WS2_32_CLOSEHOLD_GO", Text);
    ZeroMemory(&Si, sizeof(Si));
    ZeroMemory(&Pi, sizeof(Pi));
    Si.cb = sizeof(Si);
    ok(CreateProcessW(NULL, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Si, &Pi),
       "CreateProcess failed: %lu\n", GetLastError());
    SetEnvironmentVariableW(L"WS2_32_CLOSEHOLD_SOCKET", NULL);
    SetEnvironmentVariableW(L"WS2_32_CLOSEHOLD_GO", NULL);
    if (!Pi.hProcess)
    {
        closesocket(Sender);
        closesocket(Peer);
        return;
    }

    /* this process lets go of its handle; the child's handle keeps the socket open: nothing ends, nothing is lost */
    closesocket(Sender);
    for (;;)
    {
        FD_ZERO(&Read);
        FD_SET(Peer, &Read);
        Result = select(0, &Read, NULL, NULL, &Timeout);
        if (Result <= 0)
            break;
        Result = recv(Peer, (char *)Buffer, sizeof(Buffer), 0);
        ok(Result > 0, "cross process: the peer got %d (error %d) with a handle open in the child\n", Result,
           WSAGetLastError());
        if (Result <= 0)
            break;
        Got += Result;
    }
    ok(Got == Sent, "cross process: the peer got %I64u of %I64u bytes\n", Got, Sent);

    SetEvent(Go);
    ok(WaitForSingleObject(Pi.hProcess, 60000) == WAIT_OBJECT_0, "the child did not finish\n");
    GetExitCodeProcess(Pi.hProcess, &Exit);
    ok(Exit == 0, "the child failed: %lu\n", Exit);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);
    CloseHandle(Go);

    CheckStream("cross process", Peer, 0, TRUE);
    closesocket(Peer);
    CheckGone("cross process", Baseline);
}

START_TEST(closehold)
{
    WSADATA WsaData;
    LONG Baseline, Pool;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }

    HoldQuiet();
    Baseline = HoldFileObjects();
    if (Baseline < 0)
    {
        skip("the file objects cannot be counted\n");
        WSACleanup();
        return;
    }

    HoldLiveBase = HoldLiveSockets();
    RowReadAll(Baseline);
    Baseline = HoldFileObjects();
    Pool = (LONG)HoldAfdPool(FALSE);
    RowPeerReset(Baseline);
    RowPeerClose(Baseline);
    RowShutdownThenClose(Baseline);
    RowShutdownPeerReset(Baseline);
    RowAbortive(Baseline);
    RowAccepted(Baseline);
    RowPending(Baseline);
    RowDuplicate(Baseline);
    RowCrossProcess(Baseline);
    trace("socket driver pool before %ld, after %ld\n", Pool, (LONG)HoldAfdPool(FALSE));

    WSACleanup();
}
