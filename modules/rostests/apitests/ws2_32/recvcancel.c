/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     A blocking recv() that CancelIoEx ends fails with WSAEINTR
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows 10 22H2 (measured, ticket NET-winsock-recv-ended-by-cancelioex-gives-995-not-10004): a thread blocked in
 * recv() on a connected stream socket returns SOCKET_ERROR with WSAEINTR (10004) at once when another thread calls
 * CancelIoEx(handle, NULL); the socket stays usable. An overlapped receive that is cancelled completes with
 * WSA_OPERATION_ABORTED (documented), which is what ReactOS did for both before.
 */

#include "ws2_32.h"

static BOOL (WINAPI *pCancelIoEx)(HANDLE, LPOVERLAPPED);

typedef struct _RECVARGS
{
    SOCKET Socket;
    int Result;
    int Error;
    char Byte;
} RECVARGS;

static DWORD WINAPI RecvThread(PVOID Param)
{
    RECVARGS *Args = Param;

    Args->Result = recv(Args->Socket, &Args->Byte, 1, 0);
    Args->Error = Args->Result == SOCKET_ERROR ? WSAGetLastError() : 0;
    return 0;
}

static void MakePair(SOCKET *Client, SOCKET *Server)
{
    SOCKET Listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in Addr;
    int Length = sizeof(Addr);

    ZeroMemory(&Addr, sizeof(Addr));
    Addr.sin_family = AF_INET;
    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok(bind(Listener, (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "bind failed\n");
    ok(getsockname(Listener, (struct sockaddr *)&Addr, &Length) == 0, "getsockname failed\n");
    ok(listen(Listener, 1) == 0, "listen failed\n");
    *Client = socket(AF_INET, SOCK_STREAM, 0);
    ok(connect(*Client, (struct sockaddr *)&Addr, sizeof(Addr)) == 0, "connect failed: %d\n", WSAGetLastError());
    *Server = accept(Listener, NULL, NULL);
    ok(*Server != INVALID_SOCKET, "accept failed\n");
    closesocket(Listener);
}

START_TEST(recvcancel)
{
    WSADATA Data;
    SOCKET Client, Server;
    RECVARGS Args;
    HANDLE Thread;
    DWORD Wait;
    char Byte = 'x', Got = 0;
    WSABUF Buf;
    WSAOVERLAPPED Overlapped;
    DWORD Flags = 0, Bytes = 0;
    int Result;

    pCancelIoEx = (PVOID)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CancelIoEx");
    if (!pCancelIoEx)
    {
        skip("CancelIoEx is not available\n");
        return;
    }

    ok(WSAStartup(MAKEWORD(2, 2), &Data) == 0, "WSAStartup failed\n");

    /* a blocking recv ended by CancelIoEx: WSAEINTR, and the socket still works */
    MakePair(&Client, &Server);
    ZeroMemory(&Args, sizeof(Args));
    Args.Socket = Server;
    Args.Result = 12345;
    Thread = CreateThread(NULL, 0, RecvThread, &Args, 0, NULL);
    ok(Thread != NULL, "CreateThread failed\n");
    Sleep(300);
    ok(pCancelIoEx((HANDLE)Server, NULL), "CancelIoEx failed: %lu\n", GetLastError());
    Wait = WaitForSingleObject(Thread, 5000);
    ok(Wait == WAIT_OBJECT_0, "the blocked recv did not end: %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
    {
        closesocket(Client);
        closesocket(Server);
        WSACleanup();
        return;
    }
    CloseHandle(Thread);
    ok(Args.Result == SOCKET_ERROR, "recv returned %d\n", Args.Result);
    ok(Args.Error == WSAEINTR, "recv failed with %d, expected %d\n", Args.Error, WSAEINTR);

    ok(send(Client, &Byte, 1, 0) == 1, "send failed: %d\n", WSAGetLastError());
    Result = recv(Server, &Got, 1, 0);
    ok(Result == 1 && Got == 'x', "recv after the cancel returned %d (%d)\n", Result, WSAGetLastError());

    /* an overlapped receive that is cancelled completes with WSA_OPERATION_ABORTED */
    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Buf.buf = &Got;
    Buf.len = 1;
    Result = WSARecv(Server, &Buf, 1, &Bytes, &Flags, &Overlapped, NULL);
    ok(Result == SOCKET_ERROR && WSAGetLastError() == WSA_IO_PENDING, "WSARecv returned %d (%d)\n", Result, WSAGetLastError());
    Sleep(100);
    ok(pCancelIoEx((HANDLE)Server, &Overlapped), "CancelIoEx on the overlapped receive failed: %lu\n", GetLastError());
    Wait = WaitForSingleObject(Overlapped.hEvent, 5000);
    ok(Wait == WAIT_OBJECT_0, "the cancelled receive did not complete: %lu\n", Wait);
    Bytes = 0;
    Flags = 0;
    Result = WSAGetOverlappedResult(Server, &Overlapped, &Bytes, FALSE, &Flags);
    ok(!Result && WSAGetLastError() == WSA_OPERATION_ABORTED, "overlapped result %d, error %d\n", Result, WSAGetLastError());
    CloseHandle(Overlapped.hEvent);

    closesocket(Client);
    closesocket(Server);
    WSACleanup();
}
