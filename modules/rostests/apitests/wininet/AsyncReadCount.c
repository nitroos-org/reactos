/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The byte count of an asynchronous read is the worker's, however early the worker is done
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The server is a listener on 127.0.0.1. It sends the page only when wininet has found nothing to read and has queued the
 * read. The order of the two threads is not left to chance: wininet's import of QueueUserWorkItem goes through the test,
 * which can hold the calling thread until the read has completed. Not run on Windows.
 */

#include <apitest.h>

#include <winsock2.h>
#include <wininet.h>
#include <stdio.h>

#define PAGE "0123456789abcdefghij"
#define PAGE_SIZE_TEXT 20
#define UNTOUCHED 0x55555555

typedef enum
{
    READ_FILE,
    READ_FILE_EX_A,
    READ_FILE_EX_W,
    QUERY_AVAILABLE
} CALL;

typedef BOOL (WINAPI *QUEUE_USER_WORK_ITEM)(LPTHREAD_START_ROUTINE, PVOID, ULONG);

static QUEUE_USER_WORK_ITEM g_Queue;
static HANDLE g_SendBody, g_Completed;
static BOOL g_Hold;
static LONG g_Held;
static DWORD g_Error;

/* The call that queues the worker comes back when the read is over */
static BOOL WINAPI QueueAndWait(LPTHREAD_START_ROUTINE Function, PVOID Context, ULONG Flags)
{
    BOOL Ret = g_Queue(Function, Context, Flags);

    if (g_Hold && Ret)
    {
        InterlockedIncrement(&g_Held);
        SetEvent(g_SendBody);
        ok(WaitForSingleObject(g_Completed, 10000) == WAIT_OBJECT_0, "The read does not end\n");
    }
    return Ret;
}

/* Replaces every import slot of Module that holds From with To; returns how many */
static ULONG PatchImports(HMODULE Module, PVOID From, PVOID To)
{
    PBYTE Base = (PBYTE)Module;
    PIMAGE_NT_HEADERS Nt = (PIMAGE_NT_HEADERS)(Base + ((PIMAGE_DOS_HEADER)Base)->e_lfanew);
    PIMAGE_DATA_DIRECTORY Dir = &Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    PIMAGE_IMPORT_DESCRIPTOR Import;
    ULONG Count = 0;
    DWORD Old;
    PVOID *Slot;

    if (!Dir->VirtualAddress)
        return 0;
    for (Import = (PIMAGE_IMPORT_DESCRIPTOR)(Base + Dir->VirtualAddress); Import->Name && Import->FirstThunk; Import++)
    {
        for (Slot = (PVOID *)(Base + Import->FirstThunk); *Slot; Slot++)
        {
            if (*Slot != From || !VirtualProtect(Slot, sizeof(*Slot), PAGE_READWRITE, &Old))
                continue;
            *Slot = To;
            VirtualProtect(Slot, sizeof(*Slot), Old, &Old);
            Count++;
        }
    }
    return Count;
}

/* One connection: the headers at once, the page when it is asked for */
static DWORD WINAPI Server(void *Argument)
{
    static const char Headers[] = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 20\r\nConnection: close\r\n\r\n";
    SOCKET Listener = (SOCKET)Argument, Socket;
    char Request[2048] = "";
    DWORD Timeout = 10000;
    int Length = 0;

    Socket = accept(Listener, NULL, NULL);
    if (Socket == INVALID_SOCKET)
        return 0;
    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    while (Length < (int)sizeof(Request) - 1 && !strstr(Request, "\r\n\r\n") && recv(Socket, Request + Length, 1, 0) == 1)
        Request[++Length] = 0;
    send(Socket, Headers, sizeof(Headers) - 1, 0);
    ok(WaitForSingleObject(g_SendBody, 10000) == WAIT_OBJECT_0, "The page is not asked for\n");
    send(Socket, PAGE, PAGE_SIZE_TEXT, 0);
    shutdown(Socket, SD_SEND);
    while (recv(Socket, Request, sizeof(Request), 0) > 0);
    closesocket(Socket);
    return 0;
}

static void CALLBACK StatusCallback(HINTERNET Handle, DWORD_PTR Context, DWORD Status, void *Info, DWORD Size)
{
    INTERNET_ASYNC_RESULT *Result = Info;

    if (Status != INTERNET_STATUS_REQUEST_COMPLETE)
        return;
    g_Error = Result->dwResult ? ERROR_SUCCESS : Result->dwError;
    SetEvent(g_Completed);
}

/* One read that finds no data, with the worker done before the call returns (Hold) or started after it */
static void TestRead(CALL Call, BOOL Hold)
{
    struct sockaddr_in Address;
    int Size = sizeof(Address);
    SOCKET Listener;
    HANDLE Thread;
    HINTERNET Session, Connection, Request;
    INTERNET_BUFFERSA BuffersA;
    INTERNET_BUFFERSW BuffersW;
    char Data[100];
    DWORD Count = UNTOUCHED, Error;
    DWORD *Got = &Count;
    BOOL Ret;

    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Listener = socket(AF_INET, SOCK_STREAM, 0);
    if (Listener == INVALID_SOCKET || bind(Listener, (struct sockaddr *)&Address, sizeof(Address))
        || listen(Listener, 1) || getsockname(Listener, (struct sockaddr *)&Address, &Size))
    {
        ok(0, "no listener, %d\n", WSAGetLastError());
        return;
    }
    ResetEvent(g_SendBody);
    ResetEvent(g_Completed);
    g_Held = 0;
    Thread = CreateThread(NULL, 0, Server, (void *)Listener, 0, NULL);

    Session = InternetOpenA("test", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, INTERNET_FLAG_ASYNC);
    InternetSetStatusCallbackA(Session, StatusCallback);
    Connection = InternetConnectA(Session, "127.0.0.1", ntohs(Address.sin_port), NULL, NULL, INTERNET_SERVICE_HTTP, 0, 1);
    Request = HttpOpenRequestA(Connection, "GET", "/page", NULL, NULL, NULL, INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE
                               | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI, 1);
    ok(Request != NULL, "HttpOpenRequest: %lu\n", GetLastError());
    Ret = HttpSendRequestA(Request, NULL, 0, NULL, 0);
    ok(!Ret && GetLastError() == ERROR_IO_PENDING, "HttpSendRequest: %d, %lu\n", Ret, GetLastError());
    ok(WaitForSingleObject(g_Completed, 10000) == WAIT_OBJECT_0, "The send does not end\n");
    ok(g_Error == ERROR_SUCCESS, "HttpSendRequest: %lu\n", g_Error);

    ResetEvent(g_Completed);
    memset(Data, 0, sizeof(Data));
    g_Hold = Hold;
    SetLastError(0xdeadbeef);
    switch (Call)
    {
        case READ_FILE:
            Ret = InternetReadFile(Request, Data, sizeof(Data) - 1, &Count);
            break;
        case READ_FILE_EX_A:
            memset(&BuffersA, 0, sizeof(BuffersA));
            BuffersA.dwStructSize = sizeof(BuffersA);
            BuffersA.lpvBuffer = Data;
            BuffersA.dwBufferLength = sizeof(Data) - 1;
            Got = &BuffersA.dwBufferLength;
            Ret = InternetReadFileExA(Request, &BuffersA, 0, 1);
            break;
        case READ_FILE_EX_W:
            memset(&BuffersW, 0, sizeof(BuffersW));
            BuffersW.dwStructSize = sizeof(BuffersW);
            BuffersW.lpvBuffer = Data;
            BuffersW.dwBufferLength = sizeof(Data) - 1;
            Got = &BuffersW.dwBufferLength;
            Ret = InternetReadFileExW(Request, &BuffersW, 0, 1);
            break;
        default:
            Ret = InternetQueryDataAvailable(Request, &Count, 0, 0);
            break;
    }
    Error = GetLastError();
    g_Hold = FALSE;
    ok(!Ret && Error == ERROR_IO_PENDING, "%d, %lu\n", Ret, Error);
    if (Hold)
    {
        ok(g_Held == 1, "%ld workers\n", g_Held);
    }
    else
    {
        /* Nothing has been sent yet */
        ok(WaitForSingleObject(g_Completed, 0) == WAIT_TIMEOUT, "The read is over\n");
        if (Call == READ_FILE || Call == QUERY_AVAILABLE)
            ok(*Got == 0, "%lu bytes while the read goes on\n", *Got);
        SetEvent(g_SendBody);
        ok(WaitForSingleObject(g_Completed, 10000) == WAIT_OBJECT_0, "The read does not end\n");
    }
    ok(g_Error == ERROR_SUCCESS, "The read fails with %lu\n", g_Error);
    ok(*Got == PAGE_SIZE_TEXT, "%lu bytes\n", *Got);

    if (Call == QUERY_AVAILABLE)
    {
        Count = UNTOUCHED;
        ok(InternetReadFile(Request, Data, sizeof(Data) - 1, &Count), "InternetReadFile: %lu\n", GetLastError());
        ok(Count == PAGE_SIZE_TEXT, "%lu bytes read\n", Count);
    }
    ok(!strcmp(Data, PAGE), "The page is '%s'\n", Data);

    /* The end of the page needs no worker */
    Count = UNTOUCHED;
    ok(InternetReadFile(Request, Data, sizeof(Data) - 1, &Count), "InternetReadFile: %lu\n", GetLastError());
    ok(Count == 0, "%lu bytes after the end\n", Count);

    InternetCloseHandle(Request);
    InternetCloseHandle(Connection);
    InternetCloseHandle(Session);
    ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "The server does not end\n");
    CloseHandle(Thread);
    closesocket(Listener);
}

START_TEST(AsyncReadCount)
{
    static const char *const Names[] = { "InternetReadFile", "InternetReadFileExA", "InternetReadFileExW", "InternetQueryDataAvailable" };
    HMODULE Module = GetModuleHandleW(L"wininet.dll");
    WSADATA WsaData;
    UINT i;

    if (!is_reactos())
    {
        skip("Not run on Windows\n");
        return;
    }
    if (!Module)
        Module = LoadLibraryW(L"wininet.dll");
    g_Queue = (QUEUE_USER_WORK_ITEM)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "QueueUserWorkItem");
    g_SendBody = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_Completed = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Module || !g_Queue || WSAStartup(MAKEWORD(2, 2), &WsaData))
    {
        ok(0, "no wininet or no sockets\n");
        return;
    }
    ok(PatchImports(Module, g_Queue, QueueAndWait) == 1, "wininet does not import QueueUserWorkItem\n");

    for (i = 0; i < RTL_NUMBER_OF(Names); i++)
    {
        winetest_push_context("%s, the worker first", Names[i]);
        TestRead((CALL)i, TRUE);
        winetest_pop_context();
        winetest_push_context("%s, the call first", Names[i]);
        TestRead((CALL)i, FALSE);
        winetest_pop_context();
    }

    PatchImports(Module, QueueAndWait, g_Queue);
    WSACleanup();
}
