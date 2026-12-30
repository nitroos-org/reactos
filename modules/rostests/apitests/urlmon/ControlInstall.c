/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A package with a control that is not signed is offered to the user only when the zones allow it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#define CONST_VTABLE
#include <apitest.h>

#include <winsock2.h>
#include <winreg.h>
#include <ole2.h>
#include <urlmon.h>
#include <stdio.h>

/* A cabinet with one file that is not compressed, an INF with nothing to install */
static const char s_Inf[] = "[version]\r\nsignature=\"$CHICAGO$\"\r\nAdvancedINF=2.0\r\n";
static BYTE s_Cabinet[512];
static DWORD s_CabinetSize;

static SOCKET s_Listener;
static unsigned short s_Port;
static LONG s_Requests;

static void Put(const void *Data, DWORD Size)
{
    memcpy(s_Cabinet + s_CabinetSize, Data, Size);
    s_CabinetSize += Size;
}

static void Put16(WORD Value)
{
    Put(&Value, sizeof(Value));
}

static void Put32(DWORD Value)
{
    Put(&Value, sizeof(Value));
}

static void BuildCabinet(void)
{
    static const char Name[] = "control.inf";
    const DWORD InfSize = sizeof(s_Inf) - 1;
    const DWORD FileOffset = 36 + 8, DataOffset = FileOffset + 16 + sizeof(Name);

    /* header */
    Put("MSCF", 4);
    Put32(0);
    Put32(DataOffset + 8 + InfSize);
    Put32(0);
    Put32(FileOffset);
    Put32(0);
    Put16(0x0103);
    Put16(1);                   /* folders */
    Put16(1);                   /* files */
    Put16(0);
    Put16(1);
    Put16(0);
    /* folder */
    Put32(DataOffset);
    Put16(1);
    Put16(0);                   /* not compressed */
    /* file */
    Put32(InfSize);
    Put32(0);
    Put16(0);
    Put16((46 << 9) | (1 << 5) | 1);
    Put16(0);
    Put16(FILE_ATTRIBUTE_ARCHIVE);
    Put(Name, sizeof(Name));
    /* data, with no checksum */
    Put32(0);
    Put16((WORD)InfSize);
    Put16((WORD)InfSize);
    Put(s_Inf, InfSize);
}

static DWORD WINAPI ServerThread(LPVOID Param)
{
    for (;;)
    {
        SOCKET Client = accept(s_Listener, NULL, NULL);
        char Request[2048] = "", Head[256];
        int Length = 0, Received;

        if (Client == INVALID_SOCKET)
            return 0;
        while (Length < (int)sizeof(Request) - 1 && !strstr(Request, "\r\n\r\n"))
        {
            Received = recv(Client, Request + Length, sizeof(Request) - 1 - Length, 0);
            if (Received <= 0)
                break;
            Length += Received;
            Request[Length] = 0;
        }
        InterlockedIncrement(&s_Requests);
        Length = sprintf(Head, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %lu\r\n"
                         "Connection: close\r\n\r\n", s_CabinetSize);
        send(Client, Head, Length, 0);
        send(Client, (const char *)s_Cabinet, s_CabinetSize, 0);
        shutdown(Client, SD_SEND);
        closesocket(Client);
    }
}

static BOOL StartServer(void)
{
    WSADATA Data;
    struct sockaddr_in Addr = {0};
    int Length = sizeof(Addr);
    HANDLE Thread;

    if (WSAStartup(MAKEWORD(2, 2), &Data) != 0)
        return FALSE;
    s_Listener = socket(AF_INET, SOCK_STREAM, 0);
    if (s_Listener == INVALID_SOCKET)
        return FALSE;
    Addr.sin_family = AF_INET;
    Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s_Listener, (struct sockaddr *)&Addr, sizeof(Addr)) != 0 || listen(s_Listener, 8) != 0 ||
        getsockname(s_Listener, (struct sockaddr *)&Addr, &Length) != 0)
        return FALSE;
    s_Port = ntohs(Addr.sin_port);
    Thread = CreateThread(NULL, 0, ServerThread, NULL, 0, NULL);
    if (!Thread)
        return FALSE;
    CloseHandle(Thread);
    return TRUE;
}

/* The page: a callback with a window and, for some of the installations, a security manager */
static struct
{
    BOOL HasManager;
    DWORD Policy;
    LONG Asked;
    DWORD Action;
    BOOL Stopped;
    HRESULT Result;
    BOOL Installing;
} s_Page;

static HRESULT WINAPI Page_QueryInterface(IBindStatusCallback *iface, REFIID riid, void **ppv);
static ULONG WINAPI Page_AddRef(IBindStatusCallback *iface) { return 2; }
static ULONG WINAPI Page_Release(IBindStatusCallback *iface) { return 1; }
static HRESULT WINAPI Page_OnStartBinding(IBindStatusCallback *iface, DWORD r, IBinding *b) { return S_OK; }
static HRESULT WINAPI Page_GetPriority(IBindStatusCallback *iface, LONG *p) { return E_NOTIMPL; }
static HRESULT WINAPI Page_OnLowResource(IBindStatusCallback *iface, DWORD r) { return S_OK; }

static HRESULT WINAPI Page_OnProgress(IBindStatusCallback *iface, ULONG p, ULONG m, ULONG Status, LPCWSTR t)
{
    if (Status == BINDSTATUS_INSTALLINGCOMPONENTS)
        s_Page.Installing = TRUE;
    return S_OK;
}

static HRESULT WINAPI Page_OnStopBinding(IBindStatusCallback *iface, HRESULT hr, LPCWSTR Error)
{
    s_Page.Stopped = TRUE;
    s_Page.Result = hr;
    return S_OK;
}

static HRESULT WINAPI Page_GetBindInfo(IBindStatusCallback *iface, DWORD *Flags, BINDINFO *Info)
{
    *Flags = BINDF_ASYNCHRONOUS;
    return S_OK;
}

static HRESULT WINAPI Page_OnDataAvailable(IBindStatusCallback *iface, DWORD f, DWORD s, FORMATETC *e, STGMEDIUM *m)
{
    return S_OK;
}

static HRESULT WINAPI Page_OnObjectAvailable(IBindStatusCallback *iface, REFIID r, IUnknown *u) { return S_OK; }

static const IBindStatusCallbackVtbl PageVtbl =
{
    Page_QueryInterface, Page_AddRef, Page_Release, Page_OnStartBinding, Page_GetPriority, Page_OnLowResource,
    Page_OnProgress, Page_OnStopBinding, Page_GetBindInfo, Page_OnDataAvailable, Page_OnObjectAvailable
};
static IBindStatusCallback s_Callback = { &PageVtbl };

static HRESULT WINAPI Window_QueryInterface(IWindowForBindingUI *iface, REFIID riid, void **ppv)
{
    return Page_QueryInterface(&s_Callback, riid, ppv);
}

static ULONG WINAPI Window_AddRef(IWindowForBindingUI *iface) { return 2; }
static ULONG WINAPI Window_Release(IWindowForBindingUI *iface) { return 1; }

static HRESULT WINAPI Window_GetWindow(IWindowForBindingUI *iface, REFGUID Reason, HWND *Window)
{
    *Window = NULL;
    return S_OK;
}

static const IWindowForBindingUIVtbl WindowVtbl =
{
    Window_QueryInterface, Window_AddRef, Window_Release, Window_GetWindow
};
static IWindowForBindingUI s_Window = { &WindowVtbl };

static HRESULT WINAPI Manager_QueryInterface(IInternetHostSecurityManager *iface, REFIID riid, void **ppv)
{
    if (!IsEqualGUID(riid, &IID_IUnknown) && !IsEqualGUID(riid, &IID_IInternetHostSecurityManager))
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    *ppv = iface;
    return S_OK;
}

static ULONG WINAPI Manager_AddRef(IInternetHostSecurityManager *iface) { return 2; }
static ULONG WINAPI Manager_Release(IInternetHostSecurityManager *iface) { return 1; }

static HRESULT WINAPI Manager_GetSecurityId(IInternetHostSecurityManager *iface, BYTE *Id, DWORD *Size, DWORD_PTR r)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI Manager_ProcessUrlAction(IInternetHostSecurityManager *iface, DWORD Action, BYTE *Policy,
                                               DWORD Size, BYTE *Context, DWORD ContextSize, DWORD Flags, DWORD r)
{
    s_Page.Asked++;
    s_Page.Action = Action;
    if (Size >= sizeof(DWORD))
        *(DWORD *)Policy = s_Page.Policy;
    return s_Page.Policy == URLPOLICY_ALLOW ? S_OK : S_FALSE;
}

static HRESULT WINAPI Manager_QueryCustomPolicy(IInternetHostSecurityManager *iface, REFGUID Key, BYTE **Policy,
                                                DWORD *Size, BYTE *Context, DWORD ContextSize, DWORD r)
{
    return E_NOTIMPL;
}

static const IInternetHostSecurityManagerVtbl ManagerVtbl =
{
    Manager_QueryInterface, Manager_AddRef, Manager_Release, Manager_GetSecurityId, Manager_ProcessUrlAction,
    Manager_QueryCustomPolicy
};
static IInternetHostSecurityManager s_Manager = { &ManagerVtbl };

static HRESULT WINAPI Provider_QueryInterface(IServiceProvider *iface, REFIID riid, void **ppv)
{
    return Page_QueryInterface(&s_Callback, riid, ppv);
}

static ULONG WINAPI Provider_AddRef(IServiceProvider *iface) { return 2; }
static ULONG WINAPI Provider_Release(IServiceProvider *iface) { return 1; }

static HRESULT WINAPI Provider_QueryService(IServiceProvider *iface, REFGUID Service, REFIID riid, void **ppv)
{
    if (s_Page.HasManager && IsEqualGUID(Service, &SID_SInternetHostSecurityManager))
        return Manager_QueryInterface(&s_Manager, riid, ppv);
    *ppv = NULL;
    return E_NOINTERFACE;
}

static const IServiceProviderVtbl ProviderVtbl =
{
    Provider_QueryInterface, Provider_AddRef, Provider_Release, Provider_QueryService
};
static IServiceProvider s_Provider = { &ProviderVtbl };

static HRESULT WINAPI Page_QueryInterface(IBindStatusCallback *iface, REFIID riid, void **ppv)
{
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IBindStatusCallback))
        *ppv = &s_Callback;
    else if (IsEqualGUID(riid, &IID_IWindowForBindingUI))
        *ppv = &s_Window;
    else if (IsEqualGUID(riid, &IID_IServiceProvider))
        *ppv = &s_Provider;
    else
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    return S_OK;
}

/* Cancels every box of the thread that installs */
static DWORD s_InstallThread;
static LONG s_Boxes, s_WatchEnd;

static BOOL CALLBACK CancelBox(HWND Window, LPARAM Last)
{
    WCHAR Class[16] = L"";

    GetClassNameW(Window, Class, ARRAYSIZE(Class));
    if (wcscmp(Class, L"#32770") || !IsWindowVisible(Window))
        return TRUE;
    if (*(HWND *)Last != Window)
    {
        *(HWND *)Last = Window;
        InterlockedIncrement(&s_Boxes);
    }
    PostMessageW(Window, WM_COMMAND, IDCANCEL, 0);
    return FALSE;
}

static DWORD WINAPI WatchThread(LPVOID Param)
{
    HWND Last = NULL;

    while (!s_WatchEnd)
    {
        EnumThreadWindows(s_InstallThread, CancelBox, (LPARAM)&Last);
        Sleep(50);
    }
    return 0;
}

static void Install(const char *Name, BOOL HasManager, DWORD Policy, BOOL ExpectBox)
{
    DWORD Start = GetTickCount();
    LONG Requests = s_Requests;
    WCHAR Url[64];
    IBindCtx *Context;
    HRESULT hr;
    MSG Msg;

    winetest_push_context("%s", Name);
    memset(&s_Page, 0, sizeof(s_Page));
    s_Page.HasManager = HasManager;
    s_Page.Policy = Policy;
    s_Boxes = 0;

    /* a new address each time, for no answer from the cache */
    _snwprintf(Url, ARRAYSIZE(Url), L"http://127.0.0.1:%u/%lu/control.cab", s_Port, Start);
    hr = CreateAsyncBindCtx(0, &s_Callback, NULL, &Context);
    ok(hr == S_OK, "CreateAsyncBindCtx: 0x%08lx\n", hr);
    hr = AsyncInstallDistributionUnit(NULL, NULL, NULL, 0, 0, Url, Context, NULL, 0);
    ok(hr == MK_S_ASYNCHRONOUS, "AsyncInstallDistributionUnit: 0x%08lx\n", hr);
    IBindCtx_Release(Context);

    while (!s_Page.Stopped && GetTickCount() - Start < 10000)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
    }

    ok(s_Page.Stopped, "the installation did not end\n");
    ok(s_Requests == Requests + 1, "%ld requests\n", s_Requests - Requests);
    ok(!s_Page.Installing, "the package was unpacked\n");
    if (ExpectBox)
    {
        /* the box was cancelled */
        ok(s_Boxes == 1, "%ld boxes\n", s_Boxes);
        ok(s_Page.Result == S_OK, "result 0x%08lx\n", s_Page.Result);
    }
    else
    {
        ok(!s_Boxes, "%ld boxes\n", s_Boxes);
        ok(s_Page.Result == TRUST_E_NOSIGNATURE, "result 0x%08lx\n", s_Page.Result);
    }
    if (HasManager && s_Page.Asked)
        ok(s_Page.Action == URLACTION_DOWNLOAD_UNSIGNED_ACTIVEX, "action 0x%lx\n", s_Page.Action);
    if (HasManager && ExpectBox)
        ok(s_Page.Asked, "the page was not asked\n");
    winetest_pop_context();
}

START_TEST(ControlInstall)
{
    static const WCHAR ZoneKey[] =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings\\Zones\\3";
    DWORD Old = 0, Size = sizeof(Old), Value;
    BOOL HadValue;
    HANDLE Watch;
    HKEY Key;
    LONG Error;

    CoInitialize(NULL);
    BuildCabinet();
    if (!StartServer())
    {
        skip("no server\n");
        CoUninitialize();
        return;
    }

    /* The address 127.0.0.1 is in the Internet zone */
    Error = RegCreateKeyExW(HKEY_CURRENT_USER, ZoneKey, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &Key, NULL);
    ok(Error == ERROR_SUCCESS, "RegCreateKeyExW: %ld\n", Error);
    if (Error != ERROR_SUCCESS)
        return;
    HadValue = RegQueryValueExW(Key, L"1004", NULL, NULL, (BYTE *)&Old, &Size) == ERROR_SUCCESS;

    s_InstallThread = GetCurrentThreadId();
    Watch = CreateThread(NULL, 0, WatchThread, NULL, 0, NULL);

    Install("the setting of the system", FALSE, 0, FALSE);
    Install("the setting of the system, a page that allows it", TRUE, URLPOLICY_ALLOW, FALSE);

    Value = URLPOLICY_DISALLOW;
    RegSetValueExW(Key, L"1004", 0, REG_DWORD, (BYTE *)&Value, sizeof(Value));
    Install("disabled", FALSE, 0, FALSE);

    Value = URLPOLICY_QUERY;
    RegSetValueExW(Key, L"1004", 0, REG_DWORD, (BYTE *)&Value, sizeof(Value));
    Install("prompt", FALSE, 0, TRUE);
    Install("prompt, a page that forbids it", TRUE, URLPOLICY_DISALLOW, FALSE);

    Value = URLPOLICY_ALLOW;
    RegSetValueExW(Key, L"1004", 0, REG_DWORD, (BYTE *)&Value, sizeof(Value));
    Install("enabled", FALSE, 0, TRUE);
    Install("enabled, a page that allows it", TRUE, URLPOLICY_ALLOW, TRUE);
    Install("enabled, a page that forbids it", TRUE, URLPOLICY_DISALLOW, FALSE);

    if (HadValue)
        RegSetValueExW(Key, L"1004", 0, REG_DWORD, (BYTE *)&Old, sizeof(Old));
    else
        RegDeleteValueW(Key, L"1004");
    RegCloseKey(Key);

    InterlockedExchange(&s_WatchEnd, 1);
    WaitForSingleObject(Watch, 5000);
    CloseHandle(Watch);
    closesocket(s_Listener);
    CoUninitialize();
}
