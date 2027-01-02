/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the calls and the object requests that are handed to an apartment through its window and its thread
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A call to an object of a single-threaded apartment runs in the thread of that apartment, which COM reaches with a
 * message to the window of the apartment. The same goes for the request that creates an object of a class of another
 * threading model in a host apartment. Here the ordinary uses of both still work:
 * - a call from another apartment of this process, and from another process, to an object of a single-threaded
 *   apartment; the cross-process call also from inside a sent message (an input-synchronized method);
 * - a call from another process that is in the message queue of the apartment's thread when the thread leaves the
 *   apartment: the object is not called, the caller gets a failure, and the thread goes on reading its messages;
 * - the creation of an object of an apartment-threaded class from a free-threaded apartment, and of a
 *   free-threaded class from a single-threaded apartment. The class is registered by the test with ole32.dll as its
 *   server, which has no such class: the request has run in the host apartment when COM returns the error of
 *   DllGetClassObject (CLASS_E_CLASSNOTAVAILABLE).
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winuser.h>
#include <objbase.h>
#include <oleidl.h>
#include <stdio.h>

#define TEST_HWND       ((HWND)(ULONG_PTR)0x5678)
#define WAIT_MS         30000
#define MSG_SENT_CALL   (WM_APP + 1)

static const GUID CLSID_HostApartment =
    {0x6e4f2a10, 0x3c0b, 0x4d7a, {0x8e, 0x21, 0x5b, 0x70, 0x1c, 0x9d, 0x42, 0xa1}};
static const GUID CLSID_HostFree =
    {0x6e4f2a11, 0x3c0b, 0x4d7a, {0x8e, 0x21, 0x5b, 0x70, 0x1c, 0x9d, 0x42, 0xa1}};
#define KEY_APARTMENT L"CLSID\\{6E4F2A10-3C0B-4D7A-8E21-5B701C9D42A1}"
#define KEY_FREE      L"CLSID\\{6E4F2A11-3C0B-4D7A-8E21-5B701C9D42A1}"

static LONG g_refs, g_calls;

static HRESULT WINAPI Object_QueryInterface(IOleWindow *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IOleWindow))
    {
        *ppv = iface;
        IOleWindow_AddRef(iface);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Object_AddRef(IOleWindow *iface)
{
    return InterlockedIncrement(&g_refs);
}

static ULONG WINAPI Object_Release(IOleWindow *iface)
{
    return InterlockedDecrement(&g_refs);
}

static HRESULT WINAPI Object_GetWindow(IOleWindow *iface, HWND *hwnd)
{
    InterlockedIncrement(&g_calls);
    *hwnd = TEST_HWND;
    return S_OK;
}

/* the thread to which ContextSensitiveHelp posts a message before it returns, or 0 */
static volatile LONG g_post_tid;

static HRESULT WINAPI Object_ContextSensitiveHelp(IOleWindow *iface, BOOL enter)
{
    DWORD Tid = (DWORD)g_post_tid;

    if (enter && Tid)
    {
        /* the caller is waiting for this call: a message for its thread makes COM ask its message filter */
        PostThreadMessageW(Tid, WM_NULL, 0, 0);
        Sleep(300);
        return S_OK;
    }
    return E_NOTIMPL;
}

static IOleWindowVtbl Object_Vtbl =
{
    Object_QueryInterface,
    Object_AddRef,
    Object_Release,
    Object_GetWindow,
    Object_ContextSensitiveHelp,
};

static IOleWindow g_object = { &Object_Vtbl };

/* Pumps until the object has no reference left (the client released its proxy) or Ms passed */
static void PumpUntilReleased(DWORD Ms)
{
    DWORD Start = GetTickCount();
    MSG Msg;

    while (GetTickCount() - Start < Ms)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        if (!g_refs)
            break;
        MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
    }
}

/* ---- another process: the server of an object of its single-threaded apartment ---- */

/* Waits, without reading a message, until one is in the queue of this thread */
static void WaitForPostedMessage(void)
{
    DWORD Start = GetTickCount();

    while (!(HIWORD(GetQueueStatus(QS_POSTMESSAGE)) & QS_POSTMESSAGE))
    {
        if (GetTickCount() - Start > WAIT_MS)
            ExitProcess(0x81);
        Sleep(10);
    }
}

static void Server(BOOL Leave)
{
    LARGE_INTEGER Zero = { { 0 } };
    ULARGE_INTEGER Size;
    IStream *Stream;
    HGLOBAL Global;
    BYTE *Data;
    char Hex[2048];
    DWORD i, Len = 0, Done;
    MSG Msg;

    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)) ||
        FAILED(CreateStreamOnHGlobal(NULL, TRUE, &Stream)) ||
        FAILED(CoMarshalInterface(Stream, &IID_IOleWindow, (IUnknown *)&g_object, MSHCTX_LOCAL, NULL, MSHLFLAGS_NORMAL)) ||
        FAILED(IStream_Seek(Stream, Zero, STREAM_SEEK_CUR, &Size)) ||
        FAILED(GetHGlobalFromStream(Stream, &Global)) || Size.QuadPart * 2 + 2 > sizeof(Hex))
    {
        ExitProcess(0x80);
    }
    Data = GlobalLock(Global);
    for (i = 0; i < Size.LowPart; i++)
        Len += sprintf(Hex + Len, "%02x", Data[i]);
    GlobalUnlock(Global);
    Hex[Len++] = '\n';
    while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&Msg);
    if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), Hex, Len, &Done, NULL))
        ExitProcess(0x80);

    if (Leave)
    {
        /* the first call of the client is queued for this thread, which leaves its apartment before it reads it */
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
        WaitForPostedMessage();
        CoUninitialize();
    }

    /* serves the calls until the client has released its proxy; the exit code is the number of calls it served */
    PumpUntilReleased(WAIT_MS);
    ExitProcess(g_calls);
}

static BOOL ReadLine(HANDLE Pipe, char *Line, DWORD Max)
{
    DWORD Len = 0, Read;

    while (Len < Max - 1 && ReadFile(Pipe, Line + Len, 1, &Read, NULL) && Read && Line[Len] != '\n')
        Len++;
    Line[Len] = 0;
    return Len > 0;
}

/* ---- the client side: calls from this process ---- */

static HRESULT UnmarshalHex(const char *Hex, IOleWindow **Out)
{
    IStream *Stream;
    HGLOBAL Global;
    BYTE *Data;
    DWORD i, Len = (DWORD)strlen(Hex) / 2;
    HRESULT hr;

    Global = GlobalAlloc(GMEM_MOVEABLE, Len ? Len : 1);
    Data = GlobalLock(Global);
    for (i = 0; i < Len; i++)
    {
        unsigned int Byte = 0;

        sscanf(Hex + i * 2, "%2x", &Byte);
        Data[i] = (BYTE)Byte;
    }
    GlobalUnlock(Global);
    hr = CreateStreamOnHGlobal(Global, TRUE, &Stream);
    if (FAILED(hr))
        return hr;
    hr = CoUnmarshalInterface(Stream, &IID_IOleWindow, (void **)Out);
    IStream_Release(Stream);
    return hr;
}

static IOleWindow *g_proxy;
static HRESULT g_sent_hr = E_FAIL;
static HWND g_sent_window;
static volatile LONG g_sent_done;

static LRESULT CALLBACK ClientProc(HWND Hwnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == MSG_SENT_CALL)
    {
        /* a call made while a message sent by another thread is handled: GetWindow is input-synchronized */
        g_sent_hr = IOleWindow_GetWindow(g_proxy, &g_sent_window);
        return 1;
    }
    return DefWindowProcW(Hwnd, Msg, wParam, lParam);
}

static DWORD WINAPI SenderThread(LPVOID Param)
{
    SendMessageW((HWND)Param, MSG_SENT_CALL, 0, 0);
    InterlockedExchange(&g_sent_done, 1);
    return 0;
}

/* Starts this program as a server and gives its first line: the marshal data of its object */
static BOOL StartServer(const char *Exe, const char *Mode, PROCESS_INFORMATION *Pi, HANDLE *OutRead, char *Hex, DWORD Max)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    STARTUPINFOA Si = { sizeof(Si) };
    HANDLE OutWrite;
    char CommandLine[MAX_PATH + 64];

    if (!CreatePipe(OutRead, &OutWrite, &Sa, 0))
    {
        skip("CreatePipe failed: %lu\n", GetLastError());
        return FALSE;
    }
    SetHandleInformation(*OutRead, HANDLE_FLAG_INHERIT, 0);
    Si.dwFlags = STARTF_USESTDHANDLES;
    Si.hStdOutput = OutWrite;
    Si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    Si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    sprintf(CommandLine, "\"%s\" ApartmentWindowCalls %s", Exe, Mode);
    if (!CreateProcessA(Exe, CommandLine, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &Si, Pi))
    {
        skip("CreateProcessA failed: %lu\n", GetLastError());
        CloseHandle(*OutRead);
        CloseHandle(OutWrite);
        return FALSE;
    }
    CloseHandle(OutWrite);
    ok(ReadLine(*OutRead, Hex, Max), "no marshal data from the server\n");
    return TRUE;
}

/* The exit code of the server: the number of calls it served */
static DWORD EndServer(PROCESS_INFORMATION *Pi, HANDLE OutRead)
{
    DWORD Code = ~0u;

    CloseHandle(OutRead);
    if (WaitForSingleObject(Pi->hProcess, WAIT_MS + 10000) != WAIT_OBJECT_0)
        TerminateProcess(Pi->hProcess, 0xff);
    GetExitCodeProcess(Pi->hProcess, &Code);
    CloseHandle(Pi->hThread);
    CloseHandle(Pi->hProcess);
    return Code;
}

static void CrossProcessCells(const char *Exe, HWND Window)
{
    PROCESS_INFORMATION Pi;
    HANDLE OutRead, Thread;
    char Hex[2048];
    DWORD Code;
    HWND Result = NULL;
    HRESULT hr;

    if (!StartServer(Exe, "server", &Pi, &OutRead, Hex, sizeof(Hex)))
        return;
    g_proxy = NULL;
    hr = UnmarshalHex(Hex, &g_proxy);
    ok(hr == S_OK, "CoUnmarshalInterface returned %08lx\n", hr);
    if (hr == S_OK)
    {
        /* an ordinary call to an object of the single-threaded apartment of another process */
        hr = IOleWindow_GetWindow(g_proxy, &Result);
        ok(hr == S_OK, "cross-process call returned %08lx\n", hr);
        ok(Result == TEST_HWND, "cross-process call gave the window %p\n", Result);

        /* the same call inside a message that another thread of this process sent: the call is marked as made
           from a sent message, and the server runs it all the same */
        Thread = CreateThread(NULL, 0, SenderThread, Window, 0, NULL);
        if (Thread)
        {
            DWORD Start = GetTickCount();
            MSG Msg;

            while (!g_sent_done && GetTickCount() - Start < WAIT_MS)
            {
                MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
                while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                    DispatchMessageW(&Msg);
            }
            WaitForSingleObject(Thread, 5000);
            CloseHandle(Thread);
        }
        ok(g_sent_done, "the message of the other thread was not handled\n");
        ok(g_sent_hr == S_OK, "call from a sent message returned %08lx\n", g_sent_hr);
        ok(g_sent_window == TEST_HWND, "call from a sent message gave the window %p\n", g_sent_window);
        IOleWindow_Release(g_proxy);
        g_proxy = NULL;
    }
    Code = EndServer(&Pi, OutRead);
    ok(Code == 2, "the server served %lu calls, expected 2\n", Code);
}

/* The thread of the object leaves its apartment while the call is in its message queue, and then reads the message */
static void LeftApartmentCell(const char *Exe)
{
    PROCESS_INFORMATION Pi;
    HANDLE OutRead;
    IOleWindow *Proxy = NULL;
    char Hex[2048];
    DWORD Code;
    HWND Result = NULL;
    HRESULT hr;

    if (!StartServer(Exe, "leave", &Pi, &OutRead, Hex, sizeof(Hex)))
        return;
    hr = UnmarshalHex(Hex, &Proxy);
    ok(hr == S_OK, "CoUnmarshalInterface returned %08lx\n", hr);
    if (hr == S_OK)
    {
        hr = IOleWindow_GetWindow(Proxy, &Result);
        ok(FAILED(hr), "the call to the apartment that was left returned %08lx\n", hr);
        trace("the call to the apartment that was left returned %08lx\n", hr);
        IOleWindow_Release(Proxy);
    }
    Code = EndServer(&Pi, OutRead);
    ok(Code == 0, "the server that left its apartment ended with %08lx, expected 0 calls\n", Code);
}

/* ---- a call from another apartment of this process ---- */

/* a message filter that cancels every call that is pending when a message arrives */
static HRESULT WINAPI Filter_QueryInterface(IMessageFilter *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IMessageFilter))
    {
        *ppv = iface;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Filter_AddRef(IMessageFilter *iface)
{
    return 2;
}

static ULONG WINAPI Filter_Release(IMessageFilter *iface)
{
    return 1;
}

static DWORD WINAPI Filter_HandleInComingCall(IMessageFilter *iface, DWORD CallType, HTASK Caller, DWORD TickCount,
                                              LPINTERFACEINFO Info)
{
    return SERVERCALL_ISHANDLED;
}

static DWORD WINAPI Filter_RetryRejectedCall(IMessageFilter *iface, HTASK Callee, DWORD TickCount, DWORD RejectType)
{
    return (DWORD)-1;
}

static DWORD WINAPI Filter_MessagePending(IMessageFilter *iface, HTASK Callee, DWORD TickCount, DWORD PendingType)
{
    return PENDINGMSG_CANCELCALL;
}

static IMessageFilterVtbl Filter_Vtbl =
{
    Filter_QueryInterface,
    Filter_AddRef,
    Filter_Release,
    Filter_HandleInComingCall,
    Filter_RetryRejectedCall,
    Filter_MessagePending,
};

static IMessageFilter g_filter = { &Filter_Vtbl };

struct sta_thread
{
    HANDLE ready;
    IStream *stream;
    HRESULT hr;
    volatile LONG quit;
};

static DWORD WINAPI StaThread(LPVOID Param)
{
    struct sta_thread *Sta = Param;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    Sta->hr = CoMarshalInterThreadInterfaceInStream(&IID_IOleWindow, (IUnknown *)&g_object, &Sta->stream);
    SetEvent(Sta->ready);
    while (!Sta->quit)
    {
        MSG Msg;

        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
    }
    CoUninitialize();
    return 0;
}

static void SameProcessCell(void)
{
    struct sta_thread Sta = { 0 };
    IOleWindow *Proxy = NULL;
    HANDLE Thread;
    HWND Result = NULL;
    HRESULT hr;

    Sta.ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, StaThread, &Sta, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        return;
    ok(WaitForSingleObject(Sta.ready, WAIT_MS) == WAIT_OBJECT_0, "the apartment thread did not start\n");
    ok(Sta.hr == S_OK, "CoMarshalInterThreadInterfaceInStream returned %08lx\n", Sta.hr);
    if (Sta.hr == S_OK)
    {
        hr = CoGetInterfaceAndReleaseStream(Sta.stream, &IID_IOleWindow, (void **)&Proxy);
        ok(hr == S_OK, "CoGetInterfaceAndReleaseStream returned %08lx\n", hr);
        if (hr == S_OK)
        {
            hr = IOleWindow_GetWindow(Proxy, &Result);
            ok(hr == S_OK, "call to another apartment returned %08lx\n", hr);
            ok(Result == TEST_HWND, "call to another apartment gave the window %p\n", Result);
            IOleWindow_Release(Proxy);
        }
    }
    InterlockedExchange(&Sta.quit, 1);
    PostThreadMessageW(GetThreadId(Thread), WM_NULL, 0, 0);
    WaitForSingleObject(Thread, WAIT_MS);
    CloseHandle(Thread);
    CloseHandle(Sta.ready);
}

/* ---- the creation of an object in a host apartment ---- */

static BOOL Register(const WCHAR *Key, const WCHAR *Model)
{
    HKEY Clsid, Server;
    LONG ret = RegCreateKeyExW(HKEY_CLASSES_ROOT, Key, 0, NULL, 0, KEY_WRITE, NULL, &Clsid, NULL);

    if (ret != ERROR_SUCCESS)
        return FALSE;
    ret = RegCreateKeyExW(Clsid, L"InprocServer32", 0, NULL, 0, KEY_WRITE, NULL, &Server, NULL);
    RegCloseKey(Clsid);
    if (ret != ERROR_SUCCESS)
        return FALSE;
    RegSetValueExW(Server, NULL, 0, REG_SZ, (const BYTE *)L"ole32.dll", sizeof(L"ole32.dll"));
    RegSetValueExW(Server, L"ThreadingModel", 0, REG_SZ, (const BYTE *)Model, (lstrlenW(Model) + 1) * sizeof(WCHAR));
    RegCloseKey(Server);
    return TRUE;
}

static void Unregister(const WCHAR *Key)
{
    WCHAR Sub[128];

    lstrcpyW(Sub, Key);
    lstrcatW(Sub, L"\\InprocServer32");
    RegDeleteKeyW(HKEY_CLASSES_ROOT, Sub);
    RegDeleteKeyW(HKEY_CLASSES_ROOT, Key);
}

/* the caller: an apartment with a message filter that cancels a pending call, calling the object of the other apartment */
struct filter_caller
{
    IStream *stream;
    HANDLE done;
    HRESULT first, second;
    HWND window;
};

static DWORD WINAPI FilterCaller(LPVOID Param)
{
    struct filter_caller *Caller = Param;
    IMessageFilter *Old = NULL;
    IOleWindow *Proxy = NULL;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    CoRegisterMessageFilter(&g_filter, &Old);
    if (CoGetInterfaceAndReleaseStream(Caller->stream, &IID_IOleWindow, (void **)&Proxy) == S_OK)
    {
        InterlockedExchange(&g_post_tid, GetCurrentThreadId());
        Caller->first = IOleWindow_ContextSensitiveHelp(Proxy, TRUE);
        InterlockedExchange(&g_post_tid, 0);
        Caller->second = IOleWindow_GetWindow(Proxy, &Caller->window);
        IOleWindow_Release(Proxy);
    }
    CoRegisterMessageFilter(NULL, NULL);
    CoUninitialize();
    SetEvent(Caller->done);
    return 0;
}

static void FilterCell(void)
{
    /* the blocks stay allocated when the caller does not end: its thread still writes into them */
    struct filter_caller *Caller = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Caller));
    struct sta_thread *Sta = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Sta));
    HANDLE StaHandle, CallerHandle;
    BOOL Ended;

    ok(Caller && Sta, "no memory\n");
    if (!Caller || !Sta)
        return;
    Caller->first = Caller->second = E_FAIL;
    Caller->done = CreateEventW(NULL, FALSE, FALSE, NULL);
    Sta->ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    StaHandle = CreateThread(NULL, 0, StaThread, Sta, 0, NULL);
    ok(StaHandle != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!StaHandle)
        return;
    ok(WaitForSingleObject(Sta->ready, WAIT_MS) == WAIT_OBJECT_0, "the apartment thread did not start\n");
    if (Sta->hr == S_OK)
    {
        Caller->stream = Sta->stream;
        CallerHandle = CreateThread(NULL, 0, FilterCaller, Caller, 0, NULL);
        ok(CallerHandle != NULL, "CreateThread failed: %lu\n", GetLastError());
        if (CallerHandle)
        {
            Ended = WaitForSingleObject(Caller->done, 20000) == WAIT_OBJECT_0;
            ok(Ended, "a call that the message filter canceled did not return\n");
            CloseHandle(CallerHandle);
            if (Ended)
            {
                ok(Caller->second == S_OK, "the call after it returned %08lx\n", Caller->second);
                ok(Caller->window == TEST_HWND, "the call after it gave the window %p\n", Caller->window);
            }
        }
    }
    InterlockedExchange(&Sta->quit, 1);
    PostThreadMessageW(GetThreadId(StaHandle), WM_NULL, 0, 0);
    WaitForSingleObject(StaHandle, WAIT_MS);
    CloseHandle(StaHandle);
}

struct host_thread
{
    DWORD model;
    const GUID *clsid;
    HRESULT hr;
};

static DWORD WINAPI HostThread(LPVOID Param)
{
    struct host_thread *Host = Param;
    IUnknown *Unk = (IUnknown *)(ULONG_PTR)1;

    CoInitializeEx(NULL, Host->model);
    Host->hr = CoGetClassObject(Host->clsid, CLSCTX_INPROC_SERVER, NULL, &IID_IUnknown, (void **)&Unk);
    if (Host->hr == S_OK)
        IUnknown_Release(Unk);
    CoUninitialize();
    return 0;
}

static void HostCell(const char *What, DWORD Model, const GUID *Clsid)
{
    /* the thread writes into this block: when the request does not end, the block stays allocated */
    struct host_thread *Host = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Host));
    HANDLE Thread;

    ok(Host != NULL, "no memory\n");
    if (!Host)
        return;
    Host->model = Model;
    Host->clsid = Clsid;
    Host->hr = E_FAIL;
    Thread = CreateThread(NULL, 0, HostThread, Host, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
    {
        HeapFree(GetProcessHeap(), 0, Host);
        return;
    }
    if (WaitForSingleObject(Thread, WAIT_MS) != WAIT_OBJECT_0)
    {
        ok(0, "%s: the request did not end\n", What);
        CloseHandle(Thread);
        return;
    }
    CloseHandle(Thread);
    ok(Host->hr == CLASS_E_CLASSNOTAVAILABLE, "%s: CoGetClassObject returned %08lx\n", What, Host->hr);
    HeapFree(GetProcessHeap(), 0, Host);
}

START_TEST(ApartmentWindowCalls)
{
    WNDCLASSW Class = { 0 };
    char Exe[MAX_PATH], **Argv;
    HWND Window;
    HRESULT hr;

    if (winetest_get_mainargs(&Argv) >= 3 && (!strcmp(Argv[2], "server") || !strcmp(Argv[2], "leave")))
        Server(!strcmp(Argv[2], "leave"));

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "CoInitializeEx returned %08lx\n", hr);

    Class.lpfnWndProc = ClientProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"ApartmentWindowCalls";
    RegisterClassW(&Class);
    Window = CreateWindowExW(0, L"ApartmentWindowCalls", L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, NULL, NULL);
    ok(Window != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    GetModuleFileNameA(NULL, Exe, MAX_PATH);

    SameProcessCell();
    FilterCell();
    CrossProcessCells(Exe, Window);
    LeftApartmentCell(Exe);

    if (Register(KEY_APARTMENT, L"Apartment") && Register(KEY_FREE, L"Free"))
    {
        /* an apartment-threaded class asked for by a free-threaded apartment: the host apartment is a single-threaded
           one and gets the request through its window */
        HostCell("apartment-threaded class from the free-threaded apartment", COINIT_MULTITHREADED, &CLSID_HostApartment);
        /* a free-threaded class asked for by a single-threaded apartment: the host apartment is a free-threaded one
           and gets the request as a thread message */
        HostCell("free-threaded class from the single-threaded apartment", COINIT_APARTMENTTHREADED, &CLSID_HostFree);
    }
    else
        skip("the test classes could not be registered\n");
    Unregister(KEY_APARTMENT);
    Unregister(KEY_FREE);

    DestroyWindow(Window);
    CoUninitialize();
}
