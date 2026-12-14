/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     A process whose thread sent overlapped and ended ends without closing its socket: the peer, which reads
 *              only after the process is gone, gets every byte and then the orderly end of the stream.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values are what Windows 10 22H2 does with a thread that sends and ends (measured over 127.0.0.1).
 */

#include "ws2_32.h"
#include <winuser.h>

#define CHUNK       65536
#define TOTAL       (2u * 1024 * 1024 - CHUNK)
#define READ_WAIT   30000

typedef struct _CHILD_SENDER
{
    SOCKET Socket;
    ULONG Sent;
    int Error;
} CHILD_SENDER;

static UCHAR Data[TOTAL];

/* 64 KB overlapped sends, each waited for; the thread ends right after the last one */
static DWORD WINAPI ChildSenderThread(LPVOID Context)
{
    CHILD_SENDER *Sender = Context;
    WSAOVERLAPPED Overlapped;

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = WSACreateEvent();
    while (Sender->Sent < TOTAL)
    {
        WSABUF Buffer;
        DWORD Sent = 0, Flags = 0;

        Buffer.len = min(CHUNK, TOTAL - Sender->Sent);
        Buffer.buf = (char *)Data + Sender->Sent;
        WSAResetEvent(Overlapped.hEvent);
        if (WSASend(Sender->Socket, &Buffer, 1, &Sent, 0, &Overlapped, NULL) == SOCKET_ERROR)
        {
            if (WSAGetLastError() != WSA_IO_PENDING ||
                !WSAGetOverlappedResult(Sender->Socket, &Overlapped, &Sent, TRUE, &Flags))
            {
                Sender->Error = WSAGetLastError();
                break;
            }
        }
        if (Sent == 0)
        {
            Sender->Error = -1;
            break;
        }
        Sender->Sent += Sent;
    }
    WSACloseEvent(Overlapped.hEvent);
    return 0;
}

static void Prepare(void)
{
    ULONG i;

    for (i = 0; i < TOTAL; i++)
        Data[i] = (UCHAR)(i % 251);
}

/* The child connects to the port, sends from a thread and ends the process when the thread is gone */
START_TEST(sendprocessexitchild)
{
    WSADATA WsaData;
    struct sockaddr_in Address;
    CHILD_SENDER Sender;
    HANDLE Thread;
    int Argc;
    char **Argv;

    Argc = winetest_get_mainargs(&Argv);
    if (Argc < 3 || WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
        ExitProcess(4);
    Prepare();

    ZeroMemory(&Sender, sizeof(Sender));
    Sender.Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Address.sin_port = htons((USHORT)atoi(Argv[2]));
    if (connect(Sender.Socket, (struct sockaddr *)&Address, sizeof(Address)) != 0)
        ExitProcess(2);
    Thread = CreateThread(NULL, 0, ChildSenderThread, &Sender, 0, NULL);
    WaitForSingleObject(Thread, INFINITE);
    /* No close: the end of the process closes the socket */
    ExitProcess(Sender.Error == 0 && Sender.Sent == TOTAL ? 0 : 3);
}

START_TEST(sendprocessexit)
{
    static UCHAR Buffer[CHUNK];
    WSADATA WsaData;
    struct sockaddr_in Address;
    int Length = sizeof(Address), End = -2;
    SOCKET Listener, Peer;
    WCHAR Image[MAX_PATH], Command[MAX_PATH + 64];
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    DWORD Code = 99, Timeout = READ_WAIT;
    ULONG Received = 0, Mismatch = MAXULONG;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }

    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) != 0 || listen(Listener, 1) != 0 ||
        getsockname(Listener, (struct sockaddr *)&Address, &Length) != 0)
    {
        skip("no listener\n");
        closesocket(Listener);
        WSACleanup();
        return;
    }

    GetModuleFileNameW(NULL, Image, RTL_NUMBER_OF(Image));
    wsprintfW(Command, L"\"%s\" sendprocessexitchild %u", Image, ntohs(Address.sin_port));
    if (!CreateProcessW(NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        ok(0, "CreateProcess failed: %lu\n", GetLastError());
        closesocket(Listener);
        WSACleanup();
        return;
    }
    Peer = accept(Listener, NULL, NULL);
    closesocket(Listener);
    ok(Peer != INVALID_SOCKET, "accept failed: %d\n", WSAGetLastError());

    /* The peer reads nothing until the child is gone */
    ok(WaitForSingleObject(Pi.hProcess, 60000) == WAIT_OBJECT_0, "the child did not end\n");
    GetExitCodeProcess(Pi.hProcess, &Code);
    ok(Code == 0, "the child ended with %lu\n", Code);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);

    if (Peer != INVALID_SOCKET)
    {
        setsockopt(Peer, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
        for (;;)
        {
            int Result = recv(Peer, (char *)Buffer, sizeof(Buffer), 0), i;

            if (Result <= 0)
            {
                End = Result == 0 ? 0 : WSAGetLastError();
                break;
            }
            for (i = 0; i < Result && Mismatch == MAXULONG; i++)
            {
                if (Buffer[i] != (UCHAR)((Received + i) % 251))
                    Mismatch = Received + i;
            }
            Received += Result;
        }
        ok(Received == TOTAL, "the peer got %lu of %lu bytes\n", Received, TOTAL);
        ok(Mismatch == MAXULONG, "byte %lu is not what was sent\n", Mismatch);
        ok(End == 0, "the stream did not end in order, error %d\n", End);
        closesocket(Peer);
    }
    WSACleanup();
}
