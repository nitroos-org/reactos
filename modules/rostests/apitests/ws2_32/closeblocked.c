/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A call blocked on a socket that another thread closes, cancels or shuts down
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ws2_32.h"

/*
 * Measured on Windows 10: closesocket from another thread ends a blocked recv at once with WSAECONNABORTED and a
 * blocked accept with WSAEINTR; CancelIoEx ends a blocked recv at once with WSAEINTR; shutdown(SD_BOTH) does not end
 * a blocked recv. Then the stress: blocked calls whose sockets other threads close, while more threads keep the
 * process heap busy (a freed socket's memory is reused at once). Every call has to end, the process has to stay
 * alive, and its handles must not grow.
 */

#define CB_ROUNDS_DEFAULT 150
#define CB_CHURN_THREADS 2

static SOCKET CbListener;
static USHORT CbPort;
static volatile LONG CbStop;

typedef struct _CB_CALL
{
    SOCKET Socket;
    int Kind;               /* 0 recv, 1 send, 2 accept */
    volatile LONG Started;
    int Ret;
    int Error;
} CB_CALL, *PCB_CALL;

static char CbSendBuffer[256 * 1024];

static SOCKET CbListen(USHORT *Port)
{
    struct sockaddr_in Addr = { 0 };
    int Length = sizeof(Addr);
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

    Addr.sin_family = AF_INET;
    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (s == INVALID_SOCKET ||
        bind(s, (struct sockaddr *)&Addr, sizeof(Addr)) ||
        listen(s, SOMAXCONN) ||
        getsockname(s, (struct sockaddr *)&Addr, &Length))
    {
        if (s != INVALID_SOCKET) closesocket(s);
        return INVALID_SOCKET;
    }
    *Port = ntohs(Addr.sin_port);
    return s;
}

static SOCKET CbConnect(DWORD Flags)
{
    struct sockaddr_in Addr = { 0 };
    SOCKET s = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, Flags);

    Addr.sin_family = AF_INET;
    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Addr.sin_port = htons(CbPort);
    if (s != INVALID_SOCKET && connect(s, (struct sockaddr *)&Addr, sizeof(Addr)))
    {
        closesocket(s);
        s = INVALID_SOCKET;
    }
    return s;
}

/* The server ends: accepted and kept without reading, so a receive waits and a send fills the buffers */
#define CB_PEERS 512
static SOCKET CbPeers[CB_PEERS];
static volatile LONG CbPeerCount;

static DWORD WINAPI CbAcceptor(PVOID Param)
{
    for (;;)
    {
        SOCKET s = accept(CbListener, NULL, NULL);
        LONG n;

        if (s == INVALID_SOCKET)
            return 0;
        n = InterlockedIncrement(&CbPeerCount) - 1;
        if (n < CB_PEERS) CbPeers[n] = s; else closesocket(s);
    }
}

static void CbClosePeers(void)
{
    LONG i, n;

    Sleep(100);
    n = InterlockedExchange(&CbPeerCount, 0);
    for (i = 0; i < n && i < CB_PEERS; i++)
        closesocket(CbPeers[i]);
}

static DWORD WINAPI CbBlockedCall(PVOID Param)
{
    PCB_CALL Call = Param;
    char Buffer[64];

    InterlockedExchange(&Call->Started, 1);
    switch (Call->Kind)
    {
        case 0:
            Call->Ret = recv(Call->Socket, Buffer, sizeof(Buffer), 0);
            break;
        case 1:
            do
                Call->Ret = send(Call->Socket, CbSendBuffer, sizeof(CbSendBuffer), 0);
            while (Call->Ret > 0);
            break;
        case 2:
        {
            SOCKET s = accept(Call->Socket, NULL, NULL);
            Call->Ret = (s == INVALID_SOCKET) ? SOCKET_ERROR : 0;
            if (s != INVALID_SOCKET) closesocket(s);
            break;
        }
    }
    Call->Error = (Call->Ret == SOCKET_ERROR) ? WSAGetLastError() : 0;
    return 0;
}

/* Starts the call in a thread and returns once it is blocked (it has not ended after Wait ms) */
static HANDLE CbStart(PCB_CALL Call, DWORD Wait)
{
    HANDLE Thread = CreateThread(NULL, 0, CbBlockedCall, Call, 0, NULL);

    if (!Thread)
        return NULL;
    while (!Call->Started)
        Sleep(1);
    Sleep(Wait);
    return Thread;
}

static void CbWindowsRows(void)
{
    BOOL (WINAPI *pCancelIoEx)(HANDLE, LPOVERLAPPED) =
        (PVOID)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CancelIoEx");
    CB_CALL Call;
    HANDLE Thread;
    USHORT Port;
    DWORD Start, Result;

    /* closesocket ends a blocked recv at once: WSAECONNABORTED */
    ZeroMemory(&Call, sizeof(Call));
    Call.Socket = CbConnect(0);
    ok(Call.Socket != INVALID_SOCKET, "connect failed: %d\n", WSAGetLastError());
    if (Call.Socket == INVALID_SOCKET) return;
    Thread = CbStart(&Call, 200);
    ok(WaitForSingleObject(Thread, 0) == WAIT_TIMEOUT, "recv did not block\n");
    Start = GetTickCount();
    ok(closesocket(Call.Socket) == 0, "closesocket failed: %d\n", WSAGetLastError());
    Result = WaitForSingleObject(Thread, 5000);
    ok(Result == WAIT_OBJECT_0, "recv did not end after closesocket\n");
    if (Result == WAIT_OBJECT_0)
    {
        ok(GetTickCount() - Start < 2000, "recv ended after %lu ms\n", GetTickCount() - Start);
        ok(Call.Ret == SOCKET_ERROR, "recv returned %d\n", Call.Ret);
        ok(Call.Error == WSAECONNABORTED, "recv error %d, expected WSAECONNABORTED\n", Call.Error);
    }
    CloseHandle(Thread);

    /* shutdown(SD_BOTH) does not end a blocked recv; closesocket then does */
    ZeroMemory(&Call, sizeof(Call));
    Call.Socket = CbConnect(0);
    ok(Call.Socket != INVALID_SOCKET, "connect failed: %d\n", WSAGetLastError());
    if (Call.Socket == INVALID_SOCKET) return;
    Thread = CbStart(&Call, 200);
    ok(shutdown(Call.Socket, SD_BOTH) == 0, "shutdown failed: %d\n", WSAGetLastError());
    ok(WaitForSingleObject(Thread, 1000) == WAIT_TIMEOUT, "shutdown(SD_BOTH) ended the blocked recv: %d error %d\n",
       Call.Ret, Call.Error);
    closesocket(Call.Socket);
    ok(WaitForSingleObject(Thread, 5000) == WAIT_OBJECT_0, "recv did not end after closesocket\n");
    CloseHandle(Thread);

    /* CancelIoEx ends a blocked recv at once: WSAEINTR */
    if (pCancelIoEx)
    {
        ZeroMemory(&Call, sizeof(Call));
        Call.Socket = CbConnect(0);
        ok(Call.Socket != INVALID_SOCKET, "connect failed: %d\n", WSAGetLastError());
        if (Call.Socket == INVALID_SOCKET) return;
        Thread = CbStart(&Call, 200);
        Start = GetTickCount();
        ok(pCancelIoEx((HANDLE)Call.Socket, NULL), "CancelIoEx failed: %lu\n", GetLastError());
        Result = WaitForSingleObject(Thread, 5000);
        ok(Result == WAIT_OBJECT_0, "recv did not end after CancelIoEx\n");
        if (Result == WAIT_OBJECT_0)
        {
            ok(GetTickCount() - Start < 2000, "recv ended after %lu ms\n", GetTickCount() - Start);
            ok(Call.Ret == SOCKET_ERROR, "recv returned %d\n", Call.Ret);
            ok(Call.Error == WSAEINTR, "recv error %d, expected WSAEINTR\n", Call.Error);
        }
        closesocket(Call.Socket);
        WaitForSingleObject(Thread, 5000);
        CloseHandle(Thread);
    }

    /* closesocket ends a blocked accept: WSAEINTR */
    ZeroMemory(&Call, sizeof(Call));
    Call.Kind = 2;
    Call.Socket = CbListen(&Port);
    ok(Call.Socket != INVALID_SOCKET, "listen failed: %d\n", WSAGetLastError());
    if (Call.Socket == INVALID_SOCKET) return;
    Thread = CbStart(&Call, 200);
    ok(WaitForSingleObject(Thread, 0) == WAIT_TIMEOUT, "accept did not block\n");
    closesocket(Call.Socket);
    Result = WaitForSingleObject(Thread, 5000);
    ok(Result == WAIT_OBJECT_0, "accept did not end after closesocket\n");
    if (Result == WAIT_OBJECT_0)
    {
        ok(Call.Ret == SOCKET_ERROR, "accept returned %d\n", Call.Ret);
        ok(Call.Error == WSAEINTR, "accept error %d, expected WSAEINTR\n", Call.Error);
    }
    CloseHandle(Thread);

    /* A blocked send (the peer does not read): it ends; what it returns is not measured on Windows */
    ZeroMemory(&Call, sizeof(Call));
    Call.Kind = 1;
    Call.Socket = CbConnect(0);
    ok(Call.Socket != INVALID_SOCKET, "connect failed: %d\n", WSAGetLastError());
    if (Call.Socket == INVALID_SOCKET) return;
    Thread = CbStart(&Call, 300);
    closesocket(Call.Socket);
    Result = WaitForSingleObject(Thread, 5000);
    ok(Result == WAIT_OBJECT_0, "send did not end after closesocket\n");
    if (Result == WAIT_OBJECT_0)
        trace("blocked send after closesocket: %d error %d\n", Call.Ret, Call.Error);
    CloseHandle(Thread);
    CbClosePeers();
}

/* Keeps the process heap busy: blocks of the sizes msafd uses, filled, freed and taken again */
static DWORD WINAPI CbChurn(PVOID Param)
{
    PVOID Blocks[64] = { 0 };
    ULONG i = (ULONG)(ULONG_PTR)Param * 7919;

    while (!CbStop)
    {
        ULONG k = i % 64;
        SIZE_T Size = 32 + (i * 37 % 64) * 16;

        if (Blocks[k]) HeapFree(GetProcessHeap(), 0, Blocks[k]);
        Blocks[k] = HeapAlloc(GetProcessHeap(), 0, Size);
        if (Blocks[k]) memset(Blocks[k], 0xff, Size);
        if (++i % 256 == 0) Sleep(0);
    }
    for (i = 0; i < 64; i++)
        if (Blocks[i]) HeapFree(GetProcessHeap(), 0, Blocks[i]);
    return 0;
}

static volatile LONG CbApcRuns;

static void CALLBACK CbRoutine(DWORD Error, DWORD Bytes, LPWSAOVERLAPPED Overlapped, DWORD Flags)
{
    InterlockedIncrement(&CbApcRuns);
}

static void CbStress(int Rounds)
{
    HANDLE Churn[CB_CHURN_THREADS];
    DWORD Handles0 = 0, Handles1 = 0;
    int Kind, i, NotEnded = 0, Ended = 0, Issued = 0;
    char Buffer[64];

    CbStop = 0;
    for (i = 0; i < CB_CHURN_THREADS; i++)
        Churn[i] = CreateThread(NULL, 0, CbChurn, (PVOID)(ULONG_PTR)(i + 1), 0, NULL);

    for (Kind = 0; Kind < 4; Kind++)
    {
        for (i = 0; i < Rounds && NotEnded < 3; i++)
        {
            CB_CALL Call = { 0 };
            HANDLE Thread;
            USHORT Port;

            if (i == Rounds / 4 && Kind == 0)
            {
                CbClosePeers();
                GetProcessHandleCount(GetCurrentProcess(), &Handles0);
            }
            if (Kind == 3)
            {
                /* An overlapped receive with a completion routine; the socket goes before the APC runs */
                WSAOVERLAPPED Overlapped = { 0 };
                WSABUF Buf = { sizeof(Buffer), Buffer };
                DWORD Flags = 0, Got = 0;
                SOCKET s = CbConnect(WSA_FLAG_OVERLAPPED);

                if (s == INVALID_SOCKET) continue;
                if (WSARecv(s, &Buf, 1, &Got, &Flags, &Overlapped, CbRoutine) == 0 ||
                    WSAGetLastError() == WSA_IO_PENDING)
                    Issued++;
                Sleep(i % 3);
                closesocket(s);
                Sleep(1 + i % 4);
                SleepEx(100, TRUE);
            }
            else
            {
                Call.Kind = Kind;
                Call.Socket = (Kind == 2) ? CbListen(&Port) : CbConnect(0);
                if (Call.Socket == INVALID_SOCKET) continue;
                Thread = CbStart(&Call, (Kind == 1 ? 30 : 5) + i % 7);
                if (!Thread) { closesocket(Call.Socket); continue; }
                closesocket(Call.Socket);
                if (WaitForSingleObject(Thread, 10000) == WAIT_TIMEOUT)
                {
                    NotEnded++;
                    ok(0, "kind %d round %d: the blocked call did not end after closesocket\n", Kind, i);
                }
                else
                    Ended++;
                CloseHandle(Thread);
            }
            if (i % 32 == 31)
                CbClosePeers();
        }
        CbClosePeers();
    }

    CbStop = 1;
    WaitForMultipleObjects(CB_CHURN_THREADS, Churn, TRUE, 10000);
    for (i = 0; i < CB_CHURN_THREADS; i++)
        CloseHandle(Churn[i]);
    SleepEx(200, TRUE);
    GetProcessHandleCount(GetCurrentProcess(), &Handles1);
    ok(NotEnded == 0, "%d blocked calls did not end\n", NotEnded);
    ok(CbApcRuns == Issued, "%ld completion routines ran for %d receives\n", CbApcRuns, Issued);
    /* Some slack: the threads of the stack and of the loader come and go */
    ok(Handles1 <= Handles0 + 16, "handles %lu -> %lu\n", Handles0, Handles1);
    trace("stress: %d calls ended, %d completion routines, handles %lu -> %lu\n", Ended, (int)CbApcRuns, Handles0,
          Handles1);
}

START_TEST(closeblocked)
{
    WSADATA Data;
    HANDLE Acceptor;
    char Value[16];
    int Rounds = CB_ROUNDS_DEFAULT;

    if (GetEnvironmentVariableA("CLOSEBLOCKED_ROUNDS", Value, sizeof(Value)))
        Rounds = atoi(Value);

    ok(WSAStartup(MAKEWORD(2, 2), &Data) == 0, "WSAStartup failed\n");
    CbListener = CbListen(&CbPort);
    ok(CbListener != INVALID_SOCKET, "listen failed: %d\n", WSAGetLastError());
    if (CbListener == INVALID_SOCKET)
        return;
    Acceptor = CreateThread(NULL, 0, CbAcceptor, NULL, 0, NULL);

    CbWindowsRows();
    CbStress(Rounds);

    closesocket(CbListener);
    WaitForSingleObject(Acceptor, 5000);
    CloseHandle(Acceptor);
    CbClosePeers();
    WSACleanup();
}
