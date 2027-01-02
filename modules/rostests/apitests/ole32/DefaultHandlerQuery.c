/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test which interfaces of its object the OLE default handler gives out
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A copy of this program is a local server with an object that has in-place interfaces and a private interface. The
 * table has what Windows 10 gives for each interface before the object runs, while it runs and after it was closed.
 */

#define COBJMACROS
#define INITGUID
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winreg.h>
#include <ole2.h>
#include <olectl.h>
#include <strsafe.h>
#include "embedded_object.h"

#define CLASS_KEY L"Software\\Classes\\CLSID\\{6D1F4C52-0A7E-4B0B-9A51-2F5E1C77903D}"

enum { BEFORE_RUN, RUNNING, CLOSED, STATES };

static const char *const StateNames[STATES] = { "before OleRun", "after OleRun", "after Close" };

static const struct
{
    const char *Name;
    const IID *Iid;
    HRESULT Expected[STATES];
    BOOL RunsInServer; /* AskProcess can call a method of it */
} Queries[] =
{
    { "IOleInPlaceObject", &IID_IOleInPlaceObject, { E_NOINTERFACE, S_OK, CO_E_OBJNOTCONNECTED }, TRUE },
    { "IOleWindow", &IID_IOleWindow, { E_NOINTERFACE, S_OK, CO_E_OBJNOTCONNECTED }, TRUE },
    { "IOleInPlaceActiveObject", &IID_IOleInPlaceActiveObject, { E_NOINTERFACE, S_OK, CO_E_OBJNOTCONNECTED }, TRUE },
    { "IDispatch", &IID_IDispatch, { E_NOINTERFACE, S_OK, CO_E_OBJNOTCONNECTED }, TRUE },
    { "private interface", &IID_IObjectPrivate, { E_NOINTERFACE, E_NOINTERFACE, CO_E_OBJNOTCONNECTED }, FALSE },
    { "IOleControl", &IID_IOleControl, { E_NOINTERFACE, E_NOINTERFACE, CO_E_OBJNOTCONNECTED }, FALSE },
    { "IOleObject", &IID_IOleObject, { S_OK, S_OK, S_OK }, FALSE },
    { "IMarshal", &IID_IMarshal, { S_OK, S_OK, S_OK }, FALSE },
    { "IMultiQI", &IID_IMultiQI, { S_OK, S_OK, S_OK }, FALSE },
    { "IClientSecurity", &IID_IClientSecurity, { E_NOINTERFACE, E_NOINTERFACE, E_NOINTERFACE }, FALSE },
};

static void CheckInterfaces(UINT State, IUnknown *Handler, DWORD Server)
{
    IUnknown *Iface, *Identity;
    HRESULT hr;
    DWORD Pid;
    UINT i;

    for (i = 0; i < _countof(Queries); i++)
    {
        winetest_push_context("%s, %s", StateNames[State], Queries[i].Name);
        Iface = (IUnknown *)(ULONG_PTR)0xdeadbeef;
        hr = IUnknown_QueryInterface(Handler, Queries[i].Iid, (void **)&Iface);
        ok(hr == Queries[i].Expected[State], "got 0x%lx, expected 0x%lx\n", hr, Queries[i].Expected[State]);
        if (FAILED(hr))
        {
            ok(Iface == NULL, "got pointer %p\n", Iface);
            winetest_pop_context();
            continue;
        }

        if (Queries[i].RunsInServer)
        {
            Pid = 0;
            hr = AskProcess(Queries[i].Iid, Iface, &Pid);
            ok(hr == S_REACHED, "the call returned 0x%lx\n", hr);
            ok(Pid == Server, "the call ran in process %lu, not in %lu\n", Pid, Server);
        }

        Identity = NULL;
        hr = IUnknown_QueryInterface(Iface, &IID_IUnknown, (void **)&Identity);
        ok(hr == S_OK, "IUnknown: 0x%lx\n", hr);
        ok(Identity == Handler, "IUnknown is %p, not that of the handler %p\n", Identity, Handler);
        if (Identity)
            IUnknown_Release(Identity);
        IUnknown_Release(Iface);
        winetest_pop_context();
    }
}

static void InitStorage(IUnknown *Handler, IStorage **Stg)
{
    IPersistStorage *Persist;
    ILockBytes *Lock;
    HRESULT hr;

    *Stg = NULL;
    hr = CreateILockBytesOnHGlobal(NULL, TRUE, &Lock);
    ok(hr == S_OK, "CreateILockBytesOnHGlobal: 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    hr = StgCreateDocfileOnILockBytes(Lock, STGM_CREATE | STGM_SHARE_EXCLUSIVE | STGM_READWRITE, 0, Stg);
    ok(hr == S_OK, "StgCreateDocfileOnILockBytes: 0x%lx\n", hr);
    ILockBytes_Release(Lock);
    hr = IUnknown_QueryInterface(Handler, &IID_IPersistStorage, (void **)&Persist);
    ok(hr == S_OK, "IPersistStorage: 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    hr = IPersistStorage_InitNew(Persist, *Stg);
    ok(hr == S_OK, "InitNew: 0x%lx\n", hr);
    IPersistStorage_Release(Persist);
}

static void TestLocalServer(DWORD Server)
{
    IUnknown *Handler;
    IOleObject *Ole;
    IStorage *Stg;
    HRESULT hr;

    hr = OleCreateDefaultHandler(&CLSID_EmbeddedObject, NULL, &IID_IUnknown, (void **)&Handler);
    ok(hr == S_OK, "OleCreateDefaultHandler: 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    InitStorage(Handler, &Stg);
    CheckInterfaces(BEFORE_RUN, Handler, Server);

    hr = OleRun(Handler);
    ok(hr == S_OK, "OleRun: 0x%lx\n", hr);
    if (hr == S_OK)
        CheckInterfaces(RUNNING, Handler, Server);

    hr = IUnknown_QueryInterface(Handler, &IID_IOleObject, (void **)&Ole);
    ok(hr == S_OK, "IOleObject: 0x%lx\n", hr);
    if (hr == S_OK)
    {
        hr = IOleObject_Close(Ole, OLECLOSE_NOSAVE);
        ok(hr == S_OK, "Close: 0x%lx\n", hr);
        ok(!OleIsRunning(Ole), "the object still runs after Close\n");
        CheckInterfaces(CLOSED, Handler, Server);
        IOleObject_Release(Ole);
    }
    IUnknown_Release(Handler);
    if (Stg)
        IStorage_Release(Stg);
}

START_TEST(DefaultHandlerQuery)
{
    WCHAR Exe[MAX_PATH], Cmd[MAX_PATH + 96], ReadyName[64], QuitName[64];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE Ready, Quit, Handles[2];
    DWORD Cookie = 0, Code = 0xFFFF;
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    HRESULT hr;
    HKEY Key;
    LONG Error;

    if (argc >= 4 && !strcmp(argv[2], "server"))
    {
        StringCchPrintfW(ReadyName, _countof(ReadyName), L"DefaultHandlerQueryReady%S", argv[3]);
        StringCchPrintfW(QuitName, _countof(QuitName), L"DefaultHandlerQueryQuit%S", argv[3]);
        Ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, ReadyName);
        Quit = OpenEventW(SYNCHRONIZE, FALSE, QuitName);
        ExitProcess(Ready && Quit ? EmbeddedServer(Ready, Quit) : 1);
    }

    GetModuleFileNameW(NULL, Exe, _countof(Exe));
    Error = RegCreateKeyExW(HKEY_CURRENT_USER, CLASS_KEY L"\\LocalServer32", 0, NULL, 0, KEY_WRITE, NULL, &Key, NULL);
    ok(Error == ERROR_SUCCESS, "the class was not registered: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
    {
        RegSetValueExW(Key, NULL, 0, REG_SZ, (const BYTE *)Exe, (wcslen(Exe) + 1) * sizeof(WCHAR));
        RegCloseKey(Key);
    }

    StringCchPrintfW(ReadyName, _countof(ReadyName), L"DefaultHandlerQueryReady%lu", GetCurrentProcessId());
    StringCchPrintfW(QuitName, _countof(QuitName), L"DefaultHandlerQueryQuit%lu", GetCurrentProcessId());
    Ready = CreateEventW(NULL, TRUE, FALSE, ReadyName);
    Quit = CreateEventW(NULL, TRUE, FALSE, QuitName);
    StringCchPrintfW(Cmd, _countof(Cmd), L"\"%s\" DefaultHandlerQuery server %lu", Exe, GetCurrentProcessId());
    if (!CreateProcessW(NULL, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("the server was not started: %lu\n", GetLastError());
    }
    else
    {
        Handles[0] = Ready;
        Handles[1] = pi.hProcess;
        hr = OleInitialize(NULL);
        ok(hr == S_OK, "OleInitialize: 0x%lx\n", hr);
        hr = RegisterPrivateInterface(&Cookie);
        ok(hr == S_OK, "the private interface was not registered: 0x%lx\n", hr);

        if (WaitForMultipleObjects(2, Handles, FALSE, 15000) == WAIT_OBJECT_0)
            TestLocalServer(pi.dwProcessId);
        else
            ok(0, "the server is not ready\n");

        SetEvent(Quit);
        ok(WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0, "the server did not end\n");
        GetExitCodeProcess(pi.hProcess, &Code);
        ok(Code == 0, "the server ended with %lu\n", Code);
        if (Cookie)
            CoRevokeClassObject(Cookie);
        OleUninitialize();
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    CloseHandle(Ready);
    CloseHandle(Quit);
    RegDeleteKeyW(HKEY_CURRENT_USER, CLASS_KEY L"\\LocalServer32");
    RegDeleteKeyW(HKEY_CURRENT_USER, CLASS_KEY);
}
