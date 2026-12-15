/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     The data of a synchronous TransmitFile over the loopback is readable by the peer when TransmitFile
 *              returns
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A synchronous TransmitFile of head and tail buffers, and of a small file, on one end of a loopback connection; the
 * peer is non-blocking and does one recv right after TransmitFile returns. The ws2_32 winetest sock test reads its
 * TransmitFile data the same way. Windows 10 22H2: the data is there every time (measured, x64 and x86).
 */

#include "ws2_32.h"
#include <mswsock.h>

#define ROUNDS    1000
#define FILE_SIZE 1024

static LPFN_TRANSMITFILE pTransmitFile;

/* One non-blocking recv must return all Expect bytes; anything else is a miss. The rest is drained before the next
 * round so that every round starts empty */
static BOOL ReadAtOnce(SOCKET Peer, const char *Expect, int Length)
{
    char Buffer[FILE_SIZE + 64];
    int Result = recv(Peer, Buffer, sizeof(Buffer), 0), Have = Result > 0 ? Result : 0;
    BOOL Whole = (Result == Length && memcmp(Buffer, Expect, Length) == 0);
    u_long Off = 0, On = 1;

    if (Have < Length)
    {
        ioctlsocket(Peer, FIONBIO, &Off);
        while (Have < Length && (Result = recv(Peer, Buffer + Have, Length - Have, 0)) > 0)
            Have += Result;
        ioctlsocket(Peer, FIONBIO, &On);
    }
    return Whole;
}

START_TEST(transmitdelivered)
{
    WSADATA Data;
    GUID Guid = WSAID_TRANSMITFILE;
    DWORD Returned = 0;
    SOCKET Listener, Sender, Peer;
    struct sockaddr_in Address;
    int Length = sizeof(Address), i, BufferMiss = 0, FileMiss = 0, Failed = 0;
    u_long On = 1;
    char Head[] = "transmitdelivered head", Tail[] = "transmitdelivered tail", Both[64];
    static char Content[FILE_SIZE];
    WCHAR TempPath[MAX_PATH], Path[MAX_PATH];
    HANDLE File;
    TRANSMIT_FILE_BUFFERS Buffers;

    if (WSAStartup(MAKEWORD(2, 2), &Data) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }
    Listener = socket(AF_INET, SOCK_STREAM, 0);
    Sender = socket(AF_INET, SOCK_STREAM, 0);
    if (WSAIoctl(Sender, SIO_GET_EXTENSION_FUNCTION_POINTER, &Guid, sizeof(Guid), &pTransmitFile,
                 sizeof(pTransmitFile), &Returned, NULL, NULL) != 0 || !pTransmitFile)
    {
        skip("no TransmitFile\n");
        closesocket(Sender);
        closesocket(Listener);
        WSACleanup();
        return;
    }

    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok(bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind failed\n");
    ok(getsockname(Listener, (struct sockaddr *)&Address, &Length) == 0, "getsockname failed\n");
    ok(listen(Listener, 1) == 0, "listen failed\n");
    ok(connect(Sender, (struct sockaddr *)&Address, sizeof(Address)) == 0, "connect failed\n");
    Peer = accept(Listener, NULL, NULL);
    ok(Peer != INVALID_SOCKET, "accept failed\n");
    if (Peer == INVALID_SOCKET)
    {
        closesocket(Sender);
        closesocket(Listener);
        WSACleanup();
        return;
    }
    ioctlsocket(Peer, FIONBIO, &On);

    for (i = 0; i < FILE_SIZE; i++)
        Content[i] = (char)('a' + i % 26);
    GetTempPathW(MAX_PATH, TempPath);
    GetTempFileNameW(TempPath, L"tfd", 0, Path);
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
        ok(WriteFile(File, Content, FILE_SIZE, &Returned, NULL) && Returned == FILE_SIZE, "WriteFile failed\n");

    Buffers.Head = Head;
    Buffers.HeadLength = sizeof(Head);
    Buffers.Tail = Tail;
    Buffers.TailLength = sizeof(Tail);
    memcpy(Both, Head, sizeof(Head));
    memcpy(Both + sizeof(Head), Tail, sizeof(Tail));

    for (i = 0; i < ROUNDS; i++)
    {
        if (!pTransmitFile(Sender, NULL, 0, 0, NULL, &Buffers, 0))
            Failed++;
        else if (!ReadAtOnce(Peer, Both, sizeof(Head) + sizeof(Tail)))
            BufferMiss++;

        if (File == INVALID_HANDLE_VALUE)
            continue;
        SetFilePointer(File, 0, NULL, FILE_BEGIN);
        if (!pTransmitFile(Sender, File, 0, 0, NULL, NULL, 0))
            Failed++;
        else if (!ReadAtOnce(Peer, Content, FILE_SIZE))
            FileMiss++;
    }

    trace("head and tail buffers: %d of %d not readable at once; %d byte file: %d of %d\n", BufferMiss, ROUNDS,
          FILE_SIZE, FileMiss, ROUNDS);
    ok(Failed == 0, "TransmitFile failed %d times\n", Failed);
    ok(BufferMiss == 0, "head and tail buffers: %d of %d were not readable when TransmitFile returned\n", BufferMiss,
       ROUNDS);
    ok(FileMiss == 0, "%d byte file: %d of %d were not readable when TransmitFile returned\n", FILE_SIZE, FileMiss,
       ROUNDS);

    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    closesocket(Peer);
    closesocket(Sender);
    closesocket(Listener);
    WSACleanup();
}
