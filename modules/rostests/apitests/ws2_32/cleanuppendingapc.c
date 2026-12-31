/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A thread that waits alertably after the last WSACleanup, with a completion of a socket still queued to it,
 *              goes on running
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A worker thread starts the connect of a nonblocking socket, or a receive with a completion routine, and does not wait
 * alertably. Another thread closes the sockets and drops the last reference with WSACleanup; then the worker waits
 * alertably. Whether a completion routine of the program still runs then is not checked. Each case runs in a process of
 * its own.
 */

#include "ws2_32.h"

typedef struct _CASE
{
    BOOL Receive;
    SOCKET Listener, Client, Server;
    HANDLE Started, Go;
    int Failed;
} CASE;

static LONG WINAPI
QuitWithCode(EXCEPTION_POINTERS *Info)
{
    ExitProcess(Info->ExceptionRecord->ExceptionCode);
}

static void CALLBACK
RecvDone(DWORD Error, DWORD Bytes, LPWSAOVERLAPPED Overlapped, DWORD Flags)
{
    trace("completion routine: error %lu, %lu bytes\n", Error, Bytes);
}

static DWORD WINAPI
Issuer(LPVOID Parameter)
{
    static WSAOVERLAPPED Overlapped;
    static char Buffer[16];
    static WSABUF Buf = { sizeof(Buffer), Buffer };
    CASE *Case = Parameter;
    struct sockaddr_in Address = { 0 };
    int Length = sizeof(Address), Ret;
    u_long NonBlocking = 1;
    DWORD Flags = 0;

    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(Case->Listener, (struct sockaddr *)&Address, sizeof(Address)) || listen(Case->Listener, 1) ||
        getsockname(Case->Listener, (struct sockaddr *)&Address, &Length))
    {
        Case->Failed = 1;
    }
    else if (!Case->Receive)
    {
        if (ioctlsocket(Case->Client, FIONBIO, &NonBlocking) ||
            connect(Case->Client, (struct sockaddr *)&Address, sizeof(Address)) != SOCKET_ERROR ||
            WSAGetLastError() != WSAEWOULDBLOCK)
        {
            Case->Failed = 2;
        }
    }
    else if (connect(Case->Client, (struct sockaddr *)&Address, sizeof(Address)) ||
             (Case->Server = accept(Case->Listener, NULL, NULL)) == INVALID_SOCKET)
    {
        Case->Failed = 3;
    }
    else
    {
        Ret = WSARecv(Case->Client, &Buf, 1, NULL, &Flags, &Overlapped, RecvDone);
        if (Ret != SOCKET_ERROR || WSAGetLastError() != WSA_IO_PENDING)
            Case->Failed = 4;
    }

    SetEvent(Case->Started);
    WaitForSingleObject(Case->Go, INFINITE); /* not alertable */
    SleepEx(500, TRUE);
    return 0;
}

/* A new WSAStartup after all of that: a connection over loopback carries a byte */
static BOOL
WorksAgain(void)
{
    struct sockaddr_in Address = { 0 };
    int Length = sizeof(Address);
    SOCKET Listener, Client, Server;
    WSADATA Data;
    char Byte = 0;
    BOOL Ret;

    if (WSAStartup(MAKEWORD(2, 2), &Data) != 0)
        return FALSE;
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Ret = !bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) && !listen(Listener, 1) &&
          !getsockname(Listener, (struct sockaddr *)&Address, &Length) &&
          !connect(Client, (struct sockaddr *)&Address, sizeof(Address));
    Server = Ret ? accept(Listener, NULL, NULL) : INVALID_SOCKET;
    Ret = Ret && send(Client, "x", 1, 0) == 1 && recv(Server, &Byte, 1, 0) == 1 && Byte == 'x';
    closesocket(Server);
    closesocket(Client);
    closesocket(Listener);
    WSACleanup();
    return Ret;
}

/* Returns 0 when the whole case ran; otherwise the step that could not be set up */
static int
RunCase(const char *Name)
{
    CASE Case = { 0 };
    WSADATA Data;
    HANDLE Thread;

    if (WSAStartup(MAKEWORD(2, 2), &Data) != 0)
        return 10;
    Case.Receive = !strcmp(Name, "recv");
    Case.Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Case.Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Case.Server = INVALID_SOCKET;
    Case.Started = CreateEventW(NULL, TRUE, FALSE, NULL);
    Case.Go = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (Case.Listener == INVALID_SOCKET || Case.Client == INVALID_SOCKET || !Case.Started || !Case.Go)
        return 11;
    Thread = CreateThread(NULL, 0, Issuer, &Case, 0, NULL);
    if (!Thread || WaitForSingleObject(Case.Started, 10000) != WAIT_OBJECT_0)
        return 12;
    if (Case.Failed)
        return Case.Failed;

    Sleep(500); /* the connect ends and queues its completion to the worker */
    closesocket(Case.Client);
    if (Case.Server != INVALID_SOCKET)
        closesocket(Case.Server);
    closesocket(Case.Listener);
    if (WSACleanup())
        return 13;
    /* also the references others in this process hold: only the last one unloads the provider */
    while (!WSACleanup())
        ;

    SetEvent(Case.Go);
    if (WaitForSingleObject(Thread, 10000) != WAIT_OBJECT_0)
        return 14;
    if (!WorksAgain())
        return 15;
    return 0;
}

START_TEST(cleanuppendingapc)
{
    static const char *Cases[] = { "connect", "recv" };
    char **Argv, Command[MAX_PATH + 64], Path[MAX_PATH];
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    DWORD Code;
    int Argc, i;

    Argc = winetest_get_mainargs(&Argv);
    if (Argc >= 3)
    {
        SetUnhandledExceptionFilter(QuitWithCode);
        ExitProcess(RunCase(Argv[2]));
    }

    GetModuleFileNameA(NULL, Path, sizeof(Path));
    for (i = 0; i < _countof(Cases); i++)
    {
        sprintf(Command, "\"%s\" cleanuppendingapc %s", Path, Cases[i]);
        if (!CreateProcessA(NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
        {
            ok(0, "CreateProcess failed, %lu\n", GetLastError());
            continue;
        }
        if (WaitForSingleObject(Process.hProcess, 30000) != WAIT_OBJECT_0)
        {
            ok(0, "%s: the process did not end\n", Cases[i]);
            TerminateProcess(Process.hProcess, 100);
        }
        else
        {
            GetExitCodeProcess(Process.hProcess, &Code);
            ok(Code == 0, "%s: exit code 0x%08lx\n", Cases[i], Code);
        }
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }
}
