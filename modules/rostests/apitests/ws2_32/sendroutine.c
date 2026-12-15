/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     A blocking send does not run the completion routine of another overlapped request of its thread
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A WSARecv with a completion routine is pending on one end of a loopback connection; the same thread sends the data
 * on the other end with a blocking send that fits the send buffer. The data completes the receive while the send
 * runs, but the routine is a user APC: it runs at the next alertable wait of the thread (the SleepEx), not inside the
 * send. Windows 10 22H2 (build 19045) and Windows Server 2022 run it in the SleepEx every time (measured: 0 of 3000
 * iterations otherwise, idle and with busy threads). This is the sequence of the ws2_32 winetest sock test that
 * checks "completion not called".
 */

#include "ws2_32.h"

#define ITERATIONS 400

static volatile LONG RoutineCalls;

static void CALLBACK RecvDone(DWORD Error, DWORD Bytes, LPWSAOVERLAPPED Overlapped, DWORD Flags)
{
    InterlockedIncrement(&RoutineCalls);
}

START_TEST(sendroutine)
{
    WSADATA Data;
    SOCKET Listener, Client, Server;
    struct sockaddr_in Address;
    int Length = sizeof(Address), i, Early = 0, Late = 0, Measured = 0;
    char Buffer[64];
    WSABUF Buf = { sizeof(Buffer), Buffer };

    ok(WSAStartup(MAKEWORD(2, 2), &Data) == 0, "WSAStartup failed\n");

    Listener = socket(AF_INET, SOCK_STREAM, 0);
    Client = socket(AF_INET, SOCK_STREAM, 0);
    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = inet_addr("127.0.0.1");
    ok(bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind failed\n");
    ok(getsockname(Listener, (struct sockaddr *)&Address, &Length) == 0, "getsockname failed\n");
    ok(listen(Listener, 1) == 0, "listen failed\n");
    ok(connect(Client, (struct sockaddr *)&Address, sizeof(Address)) == 0, "connect failed\n");
    Length = sizeof(Address);
    Server = accept(Listener, (struct sockaddr *)&Address, &Length);
    ok(Server != INVALID_SOCKET, "accept failed\n");
    if (Server == INVALID_SOCKET)
    {
        closesocket(Client);
        closesocket(Listener);
        WSACleanup();
        return;
    }

    for (i = 0; i < ITERATIONS; i++)
    {
        WSAOVERLAPPED Overlapped;
        DWORD Flags = 0, Result;
        int Status;

        memset(&Overlapped, 0, sizeof(Overlapped));
        Status = WSARecv(Server, &Buf, 1, NULL, &Flags, &Overlapped, RecvDone);
        if (Status != SOCKET_ERROR || WSAGetLastError() != WSA_IO_PENDING)
        {
            /* The data of an earlier iteration is still there: not the sequence to measure */
            SleepEx(0, TRUE);
            continue;
        }

        Measured++;
        RoutineCalls = 0;
        ok(send(Client, "test message", 13, 0) == 13, "send failed\n");
        if (RoutineCalls != 0)
            Early++;

        Result = SleepEx(2000, TRUE);
        if (Result != WAIT_IO_COMPLETION || RoutineCalls != 1)
            Late++;
    }

    ok(Measured > ITERATIONS / 2, "only %d of %d iterations had a pending receive\n", Measured, ITERATIONS);
    ok(Early == 0, "the completion routine ran inside the send in %d of %d iterations\n", Early, Measured);
    ok(Late == 0, "the alertable wait did not end with the completion routine in %d of %d iterations\n", Late,
       Measured);

    closesocket(Server);
    closesocket(Client);
    closesocket(Listener);
    WSACleanup();
}
