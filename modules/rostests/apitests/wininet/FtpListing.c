/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for empty lines in an FTP directory listing
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <windows.h>
#include <wininet.h>
#include <stdio.h>
#include "winsock_loaded.h"

static const char Listing[] =
    "\r\n"
    "-rw-r--r--   1 owner    group         100 Jan  2  2020 first.txt\r\n"
    "\r\n"
    "   \t \r\n"
    "drwxr-xr-x   2 owner    group         512 Jan  2  2020 second\r\n"
    "\n"
    "07-13-03  08:55PM                  300 third.txt\r\n"
    "\r\n";

static SOCKET Listener, DataListener;

static SOCKET Listen(USHORT *Port)
{
    struct sockaddr_in Address;
    int Length = sizeof(Address);
    SOCKET Socket = socket(AF_INET, SOCK_STREAM, 0);

    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok(bind(Socket, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind: %d\n", WSAGetLastError());
    ok(listen(Socket, 5) == 0, "listen: %d\n", WSAGetLastError());
    getsockname(Socket, (struct sockaddr *)&Address, &Length);
    *Port = ntohs(Address.sin_port);
    return Socket;
}

static void Send(SOCKET Socket, const char *Text)
{
    send(Socket, Text, (int)strlen(Text), 0);
}

static DWORD WINAPI ServerThread(LPVOID Parameter)
{
    char Command[256], Answer[128];
    SOCKET Client, Data;
    USHORT Port;
    int Length;

    Client = accept(Listener, NULL, NULL);
    if (Client == INVALID_SOCKET)
        return 0;
    Send(Client, "220 ready\r\n");
    for (;;)
    {
        Length = 0;
        while (Length < (int)sizeof(Command) - 1 && recv(Client, Command + Length, 1, 0) == 1)
        {
            if (Command[Length++] == '\n')
                break;
        }
        Command[Length] = 0;
        if (!Length || !strncmp(Command, "QUIT", 4))
            break;

        if (!strncmp(Command, "USER", 4))
            Send(Client, "331 password\r\n");
        else if (!strncmp(Command, "PASS", 4))
            Send(Client, "230 logged on\r\n");
        else if (!strncmp(Command, "TYPE", 4))
            Send(Client, "200 ok\r\n");
        else if (!strncmp(Command, "PASV", 4))
        {
            DataListener = Listen(&Port);
            _snprintf(Answer, sizeof(Answer), "227 Entering Passive Mode (127,0,0,1,%u,%u)\r\n", Port >> 8, Port & 0xFF);
            Send(Client, Answer);
        }
        else if (!strncmp(Command, "LIST", 4))
        {
            Send(Client, "150 listing\r\n");
            Data = accept(DataListener, NULL, NULL);
            Send(Data, Listing);
            shutdown(Data, SD_SEND);
            closesocket(Data);
            closesocket(DataListener);
            Send(Client, "226 done\r\n");
        }
        else
            Send(Client, "502 not here\r\n");
    }
    closesocket(Client);
    return 0;
}

START_TEST(FtpListing)
{
    HINTERNET Session, Connect, Find;
    WIN32_FIND_DATAA FindData;
    HANDLE Thread;
    WSADATA Data;
    USHORT Port;

    if (!LoadWinsock())
    {
        skip("Winsock is not available\n");
        return;
    }
    WSAStartup(MAKEWORD(2, 2), &Data);
    Listener = Listen(&Port);
    Thread = CreateThread(NULL, 0, ServerThread, NULL, 0, NULL);

    Session = InternetOpenA("listing", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0);
    ok(Session != NULL, "InternetOpen: %lu\n", GetLastError());
    Connect = InternetConnectA(Session, "127.0.0.1", Port, "test", "test", INTERNET_SERVICE_FTP, INTERNET_FLAG_PASSIVE, 0);
    ok(Connect != NULL, "InternetConnect: %lu\n", GetLastError());

    memset(&FindData, 0, sizeof(FindData));
    Find = FtpFindFirstFileA(Connect, NULL, &FindData, INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE, 0);
    ok(Find != NULL, "FtpFindFirstFile: %lu\n", GetLastError());
    if (Find)
    {
        ok(!strcmp(FindData.cFileName, "first.txt") && FindData.nFileSizeLow == 100,
           "First: %s, %lu\n", FindData.cFileName, FindData.nFileSizeLow);
        ok(InternetFindNextFileA(Find, &FindData), "InternetFindNextFile: %lu\n", GetLastError());
        ok(!strcmp(FindData.cFileName, "second") && (FindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY),
           "Second: %s, 0x%lx\n", FindData.cFileName, FindData.dwFileAttributes);
        ok(InternetFindNextFileA(Find, &FindData), "InternetFindNextFile: %lu\n", GetLastError());
        ok(!strcmp(FindData.cFileName, "third.txt") && FindData.nFileSizeLow == 300,
           "Third: %s, %lu\n", FindData.cFileName, FindData.nFileSizeLow);
        ok(!InternetFindNextFileA(Find, &FindData) && GetLastError() == ERROR_NO_MORE_FILES,
           "After the last: %s, error %lu\n", FindData.cFileName, GetLastError());
        InternetCloseHandle(Find);
    }

    InternetCloseHandle(Connect);
    InternetCloseHandle(Session);
    closesocket(Listener);
    ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "The server did not end\n");
    CloseHandle(Thread);
    WSACleanup();
}
