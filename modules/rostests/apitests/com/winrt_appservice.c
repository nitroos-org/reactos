/*
 * PROJECT:         ReactOS API Tests
 * LICENSE:         LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:         Tests for the Windows.ApplicationModel.AppService.AppServiceConnection WinRT class
 * COPYRIGHT:       Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The class has to activate, take the names of an app service and a package family, and answer OpenAsync
 * with an operation that has completed with the documented status AppNotInstalled when the package is not
 * installed: the program that asked (the Adobe Acrobat Reader uninstaller helper) then goes on instead of
 * waiting for an answer. No package is installed on a test system.
 */

#include "com_apitest.h"

typedef struct IObj IObj;
struct IObj
{
    void **lpVtbl;
};

#define METHOD(obj, index, type) ((type)((obj)->lpVtbl[index]))
typedef HRESULT (STDMETHODCALLTYPE *PQUERYINTERFACE)(IObj *, REFIID, void **);
typedef ULONG (STDMETHODCALLTYPE *PRELEASE)(IObj *);
typedef HRESULT (STDMETHODCALLTYPE *PGETRUNTIMECLASSNAME)(IObj *, PVOID *);
typedef HRESULT (STDMETHODCALLTYPE *PGETTRUSTLEVEL)(IObj *, int *);
typedef HRESULT (STDMETHODCALLTYPE *PACTIVATEINSTANCE)(IObj *, IObj **);
typedef HRESULT (STDMETHODCALLTYPE *PGETSTRING)(IObj *, PVOID *);
typedef HRESULT (STDMETHODCALLTYPE *PPUTSTRING)(IObj *, PVOID);
typedef HRESULT (STDMETHODCALLTYPE *POPEN)(IObj *, IObj **);
typedef HRESULT (STDMETHODCALLTYPE *POPENREMOTE)(IObj *, void *, IObj **);
typedef HRESULT (STDMETHODCALLTYPE *PSEND)(IObj *, PVOID, IObj **);
typedef HRESULT (STDMETHODCALLTYPE *PADDHANDLER)(IObj *, PVOID, INT64 *);
typedef HRESULT (STDMETHODCALLTYPE *PREMOVEHANDLER)(IObj *, INT64);
typedef HRESULT (STDMETHODCALLTYPE *PGETRESULTS)(IObj *, int *);
typedef HRESULT (STDMETHODCALLTYPE *PGETSTATUS)(IObj *, int *);
typedef HRESULT (STDMETHODCALLTYPE *PCLOSE)(IObj *);

static const GUID IID_IActivationFactoryTest = {0x00000035, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID IID_IAsyncInfoTest = {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID IID_IAppServiceConnectionTest = {0x9dd474a2, 0x871f, 0x4d52, {0x89, 0xa9, 0x9e, 0x09, 0x05, 0x31, 0xbd, 0x27}};
static const GUID IID_IAppServiceConnection2Test = {0x8bdfcd5f, 0x2302, 0x4fbd, {0x80, 0x61, 0x52, 0x51, 0x1c, 0x2f, 0x8b, 0xf9}};
static const GUID IID_IClosableTest = {0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}};
/* IAsyncOperation<AppServiceConnectionStatus> */
static const GUID IID_IAsyncOperationStatusTest = {0x0d0e6663, 0x2639, 0x5a9a, {0x9c, 0xbc, 0x30, 0xd7, 0xd4, 0xce, 0x53, 0x3b}};

typedef HRESULT (WINAPI *PRO_GET_ACTIVATION_FACTORY)(PVOID, REFIID, void **);
typedef HRESULT (WINAPI *PWINDOWS_CREATE_STRING)(LPCWSTR, UINT32, PVOID *);
typedef HRESULT (WINAPI *PWINDOWS_DELETE_STRING)(PVOID);
typedef LPCWSTR (WINAPI *PWINDOWS_GET_STRING_RAW_BUFFER)(PVOID, UINT32 *);

static PWINDOWS_CREATE_STRING pWindowsCreateString;
static PWINDOWS_DELETE_STRING pWindowsDeleteString;
static PWINDOWS_GET_STRING_RAW_BUFFER pWindowsGetStringRawBuffer;

static PVOID make_string(LPCWSTR str)
{
    PVOID h = NULL;
    HRESULT hr = pWindowsCreateString(str, lstrlenW(str), &h);
    ok(hr == S_OK, "WindowsCreateString returned 0x%08lx\n", hr);
    return h;
}

static void test_string_property(IObj *conn, int get_index, int put_index, LPCWSTR value, const char *what)
{
    PVOID text = NULL, set;
    LPCWSTR raw;
    HRESULT hr;

    hr = METHOD(conn, get_index, PGETSTRING)(conn, &text);
    ok(hr == S_OK, "get %s returned 0x%08lx\n", what, hr);
    raw = pWindowsGetStringRawBuffer(text, NULL);
    ok(raw && !*raw, "%s is not empty at first: %ls\n", what, raw ? raw : L"(null)");
    pWindowsDeleteString(text);

    set = make_string(value);
    hr = METHOD(conn, put_index, PPUTSTRING)(conn, set);
    ok(hr == S_OK, "put %s returned 0x%08lx\n", what, hr);
    pWindowsDeleteString(set);

    text = NULL;
    hr = METHOD(conn, get_index, PGETSTRING)(conn, &text);
    ok(hr == S_OK, "get %s returned 0x%08lx\n", what, hr);
    raw = pWindowsGetStringRawBuffer(text, NULL);
    ok(raw && !wcscmp(raw, value), "%s is %ls\n", what, raw ? raw : L"(null)");
    pWindowsDeleteString(text);
}

static void test_open(IObj *operation, int expected)
{
    IObj *info = NULL;
    int status = -1, result = -1;
    HRESULT hr;

    /* IAsyncInfo: completed (AsyncStatus 1) without an error */
    hr = METHOD(operation, 0, PQUERYINTERFACE)(operation, &IID_IAsyncInfoTest, (void **)&info);
    ok(hr == S_OK, "operation QI(IAsyncInfo) returned 0x%08lx\n", hr);
    if (info)
    {
        hr = METHOD(info, 7, PGETSTATUS)(info, &status);
        ok(hr == S_OK, "IAsyncInfo::Status returned 0x%08lx\n", hr);
        ok(status == 1, "operation status %d, not completed\n", status);
        METHOD(info, 2, PRELEASE)(info);
    }

    /* IAsyncOperation<T>: put_Completed 6, get_Completed 7, GetResults 8 */
    hr = METHOD(operation, 8, PGETRESULTS)(operation, &result);
    ok(hr == S_OK, "GetResults returned 0x%08lx\n", hr);
    ok(result == expected, "the connection status is %d, expected %d\n", result, expected);
}

START_TEST(winrt_appservice)
{
    static const WCHAR ClassName[] = L"Windows.ApplicationModel.AppService.AppServiceConnection";
    HMODULE hCombase = LoadLibraryW(L"combase.dll");
    PRO_GET_ACTIVATION_FACTORY pRoGetActivationFactory;
    IObj *Factory = NULL, *Instance = NULL, *Connection = NULL, *Connection2 = NULL, *Closable = NULL;
    IObj *Operation = NULL, *Other = NULL;
    PVOID Class = NULL;
    INT64 Token = 0, Token2 = 0;
    int Trust = -1;
    HRESULT hr;

    if (!hCombase)
    {
        skip("No combase.dll\n");
        return;
    }
    pRoGetActivationFactory = (PRO_GET_ACTIVATION_FACTORY)GetProcAddress(hCombase, "RoGetActivationFactory");
    pWindowsCreateString = (PWINDOWS_CREATE_STRING)GetProcAddress(hCombase, "WindowsCreateString");
    pWindowsDeleteString = (PWINDOWS_DELETE_STRING)GetProcAddress(hCombase, "WindowsDeleteString");
    pWindowsGetStringRawBuffer = (PWINDOWS_GET_STRING_RAW_BUFFER)GetProcAddress(hCombase, "WindowsGetStringRawBuffer");
    if (!pRoGetActivationFactory || !pWindowsCreateString || !pWindowsDeleteString || !pWindowsGetStringRawBuffer)
    {
        skip("No WinRT activation\n");
        return;
    }

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%08lx\n", hr);
    Class = make_string(ClassName);

    hr = pRoGetActivationFactory(Class, &IID_IActivationFactoryTest, (void **)&Factory);
    ok(hr == S_OK, "RoGetActivationFactory returned 0x%08lx\n", hr);
    if (hr != S_OK || !Factory)
        goto done;

    hr = METHOD(Factory, 6, PACTIVATEINSTANCE)(Factory, &Instance);
    ok(hr == S_OK, "ActivateInstance returned 0x%08lx\n", hr);
    METHOD(Factory, 2, PRELEASE)(Factory);
    if (hr != S_OK || !Instance)
        goto done;

    {
        PVOID name = NULL;
        LPCWSTR raw;

        hr = METHOD(Instance, 4, PGETRUNTIMECLASSNAME)(Instance, &name);
        ok(hr == S_OK, "GetRuntimeClassName returned 0x%08lx\n", hr);
        raw = pWindowsGetStringRawBuffer(name, NULL);
        ok(raw && !wcscmp(raw, ClassName), "class name %ls\n", raw ? raw : L"(null)");
        pWindowsDeleteString(name);
    }
    hr = METHOD(Instance, 5, PGETTRUSTLEVEL)(Instance, &Trust);
    ok(hr == S_OK, "GetTrustLevel returned 0x%08lx\n", hr);

    hr = METHOD(Instance, 0, PQUERYINTERFACE)(Instance, &IID_IAppServiceConnectionTest, (void **)&Connection);
    ok(hr == S_OK, "instance QI(IAppServiceConnection) returned 0x%08lx\n", hr);
    hr = METHOD(Instance, 0, PQUERYINTERFACE)(Instance, &IID_IAppServiceConnection2Test, (void **)&Connection2);
    ok(hr == S_OK, "instance QI(IAppServiceConnection2) returned 0x%08lx\n", hr);
    hr = METHOD(Instance, 0, PQUERYINTERFACE)(Instance, &IID_IClosableTest, (void **)&Closable);
    ok(hr == S_OK, "instance QI(IClosable) returned 0x%08lx\n", hr);
    METHOD(Instance, 2, PRELEASE)(Instance);
    if (!Connection)
        goto done;

    /* IAppServiceConnection: get_AppServiceName 6, put 7, get_PackageFamilyName 8, put 9, OpenAsync 10,
       SendMessageAsync 11, add_RequestReceived 12, remove 13, add_ServiceClosed 14, remove 15 */
    test_string_property(Connection, 6, 7, L"com.example.service", "AppServiceName");
    test_string_property(Connection, 8, 9, L"Example.Package_0123456789abc", "PackageFamilyName");

    hr = METHOD(Connection, 12, PADDHANDLER)(Connection, NULL, &Token);
    ok(hr == S_OK, "add_RequestReceived returned 0x%08lx\n", hr);
    hr = METHOD(Connection, 14, PADDHANDLER)(Connection, NULL, &Token2);
    ok(hr == S_OK, "add_ServiceClosed returned 0x%08lx\n", hr);
    ok(Token != Token2, "the two event tokens are the same\n");
    hr = METHOD(Connection, 13, PREMOVEHANDLER)(Connection, Token);
    ok(hr == S_OK, "remove_RequestReceived returned 0x%08lx\n", hr);
    hr = METHOD(Connection, 15, PREMOVEHANDLER)(Connection, Token2);
    ok(hr == S_OK, "remove_ServiceClosed returned 0x%08lx\n", hr);

    /* the package is not installed: the open has completed with AppNotInstalled (1), at once */
    hr = METHOD(Connection, 10, POPEN)(Connection, &Operation);
    ok(hr == S_OK, "OpenAsync returned 0x%08lx\n", hr);
    if (hr == S_OK && Operation)
    {
        test_open(Operation, 1);
        METHOD(Operation, 2, PRELEASE)(Operation);
        Operation = NULL;
    }

    /* a connection that was never opened takes no message */
    Operation = (IObj *)(ULONG_PTR)1;
    hr = METHOD(Connection, 11, PSEND)(Connection, NULL, &Operation);
    ok(hr == (HRESULT)0x8000000E, "SendMessageAsync returned 0x%08lx\n", hr);
    ok(Operation == NULL, "SendMessageAsync returned an operation %p\n", Operation);
    Operation = NULL;

    if (Connection2)
    {
        /* IAppServiceConnection2: OpenRemoteAsync 6, get_User 7, put_User 8 */
        hr = METHOD(Connection2, 6, POPENREMOTE)(Connection2, NULL, &Operation);
        ok(hr == S_OK, "OpenRemoteAsync returned 0x%08lx\n", hr);
        if (hr == S_OK && Operation)
        {
            test_open(Operation, 5);
            METHOD(Operation, 2, PRELEASE)(Operation);
            Operation = NULL;
        }
        hr = METHOD(Connection2, 7, PGETSTRING)(Connection2, (PVOID *)&Other);
        ok(hr == S_OK, "get_User returned 0x%08lx\n", hr);
        ok(Other == NULL, "a user that was never set: %p\n", Other);
        Other = NULL;
    }

    if (Closable)
    {
        hr = METHOD(Closable, 6, PCLOSE)(Closable);
        ok(hr == S_OK, "Close returned 0x%08lx\n", hr);
    }

done:
    if (Closable)
        METHOD(Closable, 2, PRELEASE)(Closable);
    if (Connection2)
        METHOD(Connection2, 2, PRELEASE)(Connection2);
    if (Connection)
        METHOD(Connection, 2, PRELEASE)(Connection);
    if (Class)
        pWindowsDeleteString(Class);
    CoUninitialize();
}
