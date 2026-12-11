/*
 * PROJECT:         ReactOS API Tests
 * LICENSE:         LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:         Tests for the Windows.System.Launcher WinRT class (LaunchUriAsync)
 * COPYRIGHT:       Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "com_apitest.h"
#include <winreg.h>
#include <winnls.h>
#include <shellapi.h>
#include <shlwapi.h>

typedef struct ILauncher ILauncher;
typedef struct IFakeUri IFakeUri;
typedef struct IOp IOp;
typedef struct IInfo IInfo;
typedef struct IHandler IHandler;

typedef struct
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ILauncher *This, REFIID iid, void **out);
    ULONG (STDMETHODCALLTYPE *AddRef)(ILauncher *This);
    ULONG (STDMETHODCALLTYPE *Release)(ILauncher *This);
    HRESULT (STDMETHODCALLTYPE *GetIids)(ILauncher *This, ULONG *count, IID **iids);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(ILauncher *This, PVOID *name);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(ILauncher *This, int *level);
    HRESULT (STDMETHODCALLTYPE *LaunchFileAsync)(ILauncher *This, void *file, IOp **op);
    HRESULT (STDMETHODCALLTYPE *LaunchFileWithOptionsAsync)(ILauncher *This, void *file, void *options, IOp **op);
    HRESULT (STDMETHODCALLTYPE *LaunchUriAsync)(ILauncher *This, IFakeUri *uri, IOp **op);
    HRESULT (STDMETHODCALLTYPE *LaunchUriWithOptionsAsync)(ILauncher *This, IFakeUri *uri, void *options, IOp **op);
} LauncherVtbl;
struct ILauncher { const LauncherVtbl *lpVtbl; };

typedef struct
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IOp *This, REFIID iid, void **out);
    ULONG (STDMETHODCALLTYPE *AddRef)(IOp *This);
    ULONG (STDMETHODCALLTYPE *Release)(IOp *This);
    HRESULT (STDMETHODCALLTYPE *GetIids)(IOp *This, ULONG *count, IID **iids);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(IOp *This, PVOID *name);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(IOp *This, int *level);
    HRESULT (STDMETHODCALLTYPE *put_Completed)(IOp *This, IHandler *handler);
    HRESULT (STDMETHODCALLTYPE *get_Completed)(IOp *This, IHandler **handler);
    HRESULT (STDMETHODCALLTYPE *GetResults)(IOp *This, BOOLEAN *result);
} OpVtbl;
struct IOp { const OpVtbl *lpVtbl; };

typedef struct
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IInfo *This, REFIID iid, void **out);
    ULONG (STDMETHODCALLTYPE *AddRef)(IInfo *This);
    ULONG (STDMETHODCALLTYPE *Release)(IInfo *This);
    HRESULT (STDMETHODCALLTYPE *GetIids)(IInfo *This, ULONG *count, IID **iids);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(IInfo *This, PVOID *name);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(IInfo *This, int *level);
    HRESULT (STDMETHODCALLTYPE *get_Id)(IInfo *This, UINT32 *id);
    HRESULT (STDMETHODCALLTYPE *get_Status)(IInfo *This, int *status);
    HRESULT (STDMETHODCALLTYPE *get_ErrorCode)(IInfo *This, HRESULT *code);
    HRESULT (STDMETHODCALLTYPE *Cancel)(IInfo *This);
    HRESULT (STDMETHODCALLTYPE *Close)(IInfo *This);
} InfoVtbl;
struct IInfo { const InfoVtbl *lpVtbl; };

typedef struct
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IHandler *This, REFIID iid, void **out);
    ULONG (STDMETHODCALLTYPE *AddRef)(IHandler *This);
    ULONG (STDMETHODCALLTYPE *Release)(IHandler *This);
    HRESULT (STDMETHODCALLTYPE *Invoke)(IHandler *This, IOp *op, int status);
} HandlerVtbl;
struct IHandler { const HandlerVtbl *lpVtbl; };

/* IUriRuntimeClass: AbsoluteUri is the first member after IInspectable; the rest is not used */
typedef struct
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IFakeUri *This, REFIID iid, void **out);
    ULONG (STDMETHODCALLTYPE *AddRef)(IFakeUri *This);
    ULONG (STDMETHODCALLTYPE *Release)(IFakeUri *This);
    HRESULT (STDMETHODCALLTYPE *GetIids)(IFakeUri *This, ULONG *count, IID **iids);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(IFakeUri *This, PVOID *name);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(IFakeUri *This, int *level);
    HRESULT (STDMETHODCALLTYPE *get_AbsoluteUri)(IFakeUri *This, PVOID *value);
    void *others[16];
} FakeUriVtbl;
struct IFakeUri { const FakeUriVtbl *lpVtbl; };

/* ILauncherStatics */
static const GUID IID_ILauncher =
    {0x277151c3, 0x9e3e, 0x42f6, {0x91, 0xa4, 0x5d, 0xfd, 0xeb, 0x23, 0x24, 0x51}};
static const GUID IID_IInfoTest =
    {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID IID_IActivationFactoryTest =
    {0x00000035, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

typedef HRESULT (WINAPI *PRO_GET_ACTIVATION_FACTORY)(PVOID, REFIID, void **);
typedef HRESULT (WINAPI *PWINDOWS_CREATE_STRING)(LPCWSTR, UINT32, PVOID *);
typedef HRESULT (WINAPI *PWINDOWS_DELETE_STRING)(PVOID);

static PWINDOWS_CREATE_STRING pWindowsCreateString;
static PWINDOWS_DELETE_STRING pWindowsDeleteString;

static WCHAR g_uri[70000];
static UINT g_uri_length;

static HRESULT STDMETHODCALLTYPE fake_QueryInterface(IFakeUri *This, REFIID iid, void **out)
{
    *out = This;
    return S_OK;
}
static ULONG STDMETHODCALLTYPE fake_AddRef(IFakeUri *This) { return 2; }
static ULONG STDMETHODCALLTYPE fake_Release(IFakeUri *This) { return 1; }
static HRESULT STDMETHODCALLTYPE fake_get_AbsoluteUri(IFakeUri *This, PVOID *value)
{
    return pWindowsCreateString(g_uri, g_uri_length, value);
}

static const FakeUriVtbl fake_vtbl =
{
    fake_QueryInterface, fake_AddRef, fake_Release, NULL, NULL, NULL, fake_get_AbsoluteUri, { 0 }
};
static IFakeUri fake_uri = { &fake_vtbl };

static int handler_calls;
static int handler_status = -1;
static HRESULT STDMETHODCALLTYPE h_QueryInterface(IHandler *This, REFIID iid, void **out)
{
    *out = This;
    return S_OK;
}
static ULONG STDMETHODCALLTYPE h_AddRef(IHandler *This) { return 2; }
static ULONG STDMETHODCALLTYPE h_Release(IHandler *This) { return 1; }
static HRESULT STDMETHODCALLTYPE h_Invoke(IHandler *This, IOp *op, int status)
{
    handler_calls++;
    handler_status = status;
    return S_OK;
}
static const HandlerVtbl handler_vtbl = { h_QueryInterface, h_AddRef, h_Release, h_Invoke };
static IHandler handler = { &handler_vtbl };

static WCHAR out_path[MAX_PATH];

static void init_out_path(void)
{
    GetTempPathW(ARRAYSIZE(out_path), out_path);
    lstrcatW(out_path, L"winrt_launcher_helper.txt");
}

/* The protocol handler: records its command line, as the shell passed it */
START_TEST(winrt_launcher_helper)
{
    HANDLE file;
    DWORD written;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    WCHAR text[4096];
    char utf8[16384];
    int length;

    init_out_path();
    if (!argv)
        return;
    /* argv[0] is the program, argv[1] the test name, argv[2] the URI */
    _snwprintf(text, ARRAYSIZE(text), L"%d\n%.3000ls\n", argc, argc > 2 ? argv[2] : L"");
    length = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, sizeof(utf8), NULL, NULL);
    file = CreateFileW(out_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE)
    {
        WriteFile(file, utf8, length > 0 ? length - 1 : 0, &written, NULL);
        CloseHandle(file);
    }
    LocalFree(argv);
}

static void register_scheme(const WCHAR *scheme, BOOL protocol)
{
    WCHAR path[MAX_PATH], exe[MAX_PATH], command[2 * MAX_PATH + 64];
    HKEY key;

    GetModuleFileNameW(NULL, exe, ARRAYSIZE(exe));
    _snwprintf(command, ARRAYSIZE(command), L"\"%ls\" winrt_launcher_helper \"%%1\"", exe);
    _snwprintf(path, ARRAYSIZE(path), L"SOFTWARE\\Classes\\%ls", scheme);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(key, NULL, 0, REG_SZ, (const BYTE *)L"URL:test", sizeof(L"URL:test"));
        if (protocol)
            RegSetValueExW(key, L"URL Protocol", 0, REG_SZ, (const BYTE *)L"", sizeof(WCHAR));
        RegCloseKey(key);
    }
    _snwprintf(path, ARRAYSIZE(path), L"SOFTWARE\\Classes\\%ls\\shell\\open\\command", scheme);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(key, NULL, 0, REG_SZ, (const BYTE *)command, (lstrlenW(command) + 1) * sizeof(WCHAR));
        RegCloseKey(key);
    }
}

static void unregister_scheme(const WCHAR *scheme)
{
    WCHAR path[MAX_PATH];

    _snwprintf(path, ARRAYSIZE(path), L"SOFTWARE\\Classes\\%ls", scheme);
    SHDeleteKeyW(HKEY_LOCAL_MACHINE, path);
}

/* Launches g_uri; returns the HRESULT, *result is the operation's result (-1: no operation) */
static HRESULT launch(ILauncher *launcher, int *result, IOp **keep)
{
    IOp *op = (IOp *)(ULONG_PTR)0x1234;
    BOOLEAN value = 0x55;
    HRESULT hr;

    *result = -1;
    hr = launcher->lpVtbl->LaunchUriAsync(launcher, &fake_uri, &op);
    if (FAILED(hr))
    {
        ok(op == NULL, "operation is %p after failure\n", op);
        return hr;
    }
    ok(op != NULL, "no operation\n");
    if (!op)
        return hr;
    if (op->lpVtbl->GetResults(op, &value) == S_OK)
        *result = value;
    if (keep)
        *keep = op;
    else
        op->lpVtbl->Release(op);
    return hr;
}

static void set_uri(const WCHAR *text)
{
    g_uri_length = lstrlenW(text);
    lstrcpyW(g_uri, text);
}

/* Looks for the helper's file up to tries times, 100 ms apart; returns whether its text is there */
static BOOL wait_for_helper(char *text, DWORD size, int tries)
{
    int i;

    for (i = 0; i < tries; i++)
    {
        HANDLE file;

        if (i)
            Sleep(100);
        file = CreateFileW(out_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (file != INVALID_HANDLE_VALUE)
        {
            DWORD read = 0;
            BOOL ok_read = ReadFile(file, text, size - 1, &read, NULL);
            CloseHandle(file);
            if (ok_read && read && strchr(text, '\n') && strchr(strchr(text, '\n') + 1, '\n'))
            {
                text[read] = 0;
                return TRUE;
            }
        }
    }
    return FALSE;
}

static void expect_refused(ILauncher *launcher, const WCHAR *uri, const char *what)
{
    int result;
    char text[4200];
    HRESULT hr;

    DeleteFileW(out_path);
    set_uri(uri);
    hr = launch(launcher, &result, NULL);
    ok(hr == S_OK, "%s: LaunchUriAsync returned 0x%08lx\n", what, hr);
    ok(result == 0, "%s: result %d, expected FALSE\n", what, result);
    /* a handler that was started would have written its file within a moment (the launch itself is synchronous):
       one look after half a second, not the ten seconds that a launch that is expected is given */
    Sleep(500);
    ok(!wait_for_helper(text, sizeof(text), 1), "%s: the handler ran: %s\n", what, text);
}

/* The URI must reach the handler as the one argument, unchanged */
static void expect_launched(ILauncher *launcher, const WCHAR *uri, const char *expected, const char *what)
{
    int result;
    char text[4200], want[4200];
    HRESULT hr;

    DeleteFileW(out_path);
    set_uri(uri);
    hr = launch(launcher, &result, NULL);
    ok(hr == S_OK, "%s: LaunchUriAsync returned 0x%08lx\n", what, hr);
    ok(result == 1, "%s: result %d, expected TRUE\n", what, result);
    if (!wait_for_helper(text, sizeof(text), 100))
    {
        ok(0, "%s: the handler did not run\n", what);
        return;
    }
    sprintf(want, "3\n%s\n", expected);
    ok(!strcmp(text, want), "%s: handler saw %s, expected %s\n", what, wine_dbgstr_a(text), wine_dbgstr_a(want));
}

START_TEST(winrt_launcher)
{
    static const WCHAR ClassName[] = L"Windows.System.Launcher";
    HMODULE hCombase = LoadLibraryW(L"combase.dll");
    PRO_GET_ACTIVATION_FACTORY pRoGetActivationFactory;
    PVOID Class = NULL;
    ILauncher *Launcher = NULL;
    IUnknown *Factory = NULL;
    IOp *op = NULL;
    IInfo *info = NULL;
    IHandler *got = NULL;
    BOOLEAN value;
    UINT32 id = 0;
    int status = -1, result, i;
    HRESULT hr, code = E_FAIL;
    WCHAR big[3000];

    /* Unbuffered: a runner that kills the test on a time limit must still see
     * every check that ran (stdout redirected to a file is fully buffered). */
    setvbuf(stdout, NULL, _IONBF, 0);

    if (!hCombase)
    {
        skip("No combase.dll\n");
        return;
    }
    pRoGetActivationFactory = (PRO_GET_ACTIVATION_FACTORY)GetProcAddress(hCombase, "RoGetActivationFactory");
    pWindowsCreateString = (PWINDOWS_CREATE_STRING)GetProcAddress(hCombase, "WindowsCreateString");
    pWindowsDeleteString = (PWINDOWS_DELETE_STRING)GetProcAddress(hCombase, "WindowsDeleteString");
    if (!pRoGetActivationFactory || !pWindowsCreateString || !pWindowsDeleteString)
    {
        skip("No WinRT activation\n");
        return;
    }

    init_out_path();
    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%08lx\n", hr);
    hr = pWindowsCreateString(ClassName, ARRAYSIZE(ClassName) - 1, &Class);
    ok(hr == S_OK, "WindowsCreateString returned 0x%08lx\n", hr);

    hr = pRoGetActivationFactory(Class, &IID_ILauncher, (void **)&Launcher);
    ok(hr == S_OK, "RoGetActivationFactory returned 0x%08lx\n", hr);
    if (hr != S_OK || !Launcher)
        goto done;

    /* the class is static: no instances */
    hr = Launcher->lpVtbl->QueryInterface(Launcher, &IID_IActivationFactoryTest, (void **)&Factory);
    ok(hr == S_OK, "QueryInterface(IActivationFactory) returned 0x%08lx\n", hr);
    if (Factory)
    {
        PVOID Instance = (PVOID)(ULONG_PTR)0x1234;
        HRESULT (STDMETHODCALLTYPE *ActivateInstance)(IUnknown *, PVOID *) =
            ((HRESULT (STDMETHODCALLTYPE **)(IUnknown *, PVOID *))*(void ***)Factory)[6];
        hr = ActivateInstance(Factory, &Instance);
        ok(hr == E_NOTIMPL, "ActivateInstance returned 0x%08lx\n", hr);
        Factory->lpVtbl->Release(Factory);
    }

    unregister_scheme(L"nitrolaunch1");
    unregister_scheme(L"nitrolaunch3");
    unregister_scheme(L"nitrolaunch9");
    register_scheme(L"nitrolaunch1", TRUE);
    register_scheme(L"nitrolaunch3", FALSE);

    /* NULL arguments */
    op = (IOp *)(ULONG_PTR)0x1234;
    hr = Launcher->lpVtbl->LaunchUriAsync(Launcher, NULL, &op);
    ok(hr == E_INVALIDARG, "LaunchUriAsync(NULL) returned 0x%08lx\n", hr);
    ok(op == NULL, "operation is %p\n", op);
    hr = Launcher->lpVtbl->LaunchUriAsync(Launcher, &fake_uri, NULL);
    ok(hr == E_POINTER, "LaunchUriAsync(NULL op) returned 0x%08lx\n", hr);

    /* a registered handler: it runs and gets the URI as one argument */
    expect_launched(Launcher, L"nitrolaunch1:login?code=abc123", "nitrolaunch1:login?code=abc123", "registered scheme");
    expect_launched(Launcher, L"NitroLaunch1:Upper", "NitroLaunch1:Upper", "scheme in other case");
    expect_launched(Launcher, L"nitrolaunch1:a%22b%20c%25%31", "nitrolaunch1:a%22b%20c%25%31", "percent escapes stay literal");
    expect_launched(Launcher, L"nitrolaunch1:%1%2%*", "nitrolaunch1:%1%2%*", "format-like text stays literal");
    expect_launched(Launcher, L"nitrolaunch1:a&b=c;d", "nitrolaunch1:a&b=c;d", "metacharacters of a URL");

    /* a long URI below the bound */
    lstrcpyW(big, L"nitrolaunch1:");
    for (i = lstrlenW(big); i < 1900; i++)
        big[i] = L'a' + (i % 20);
    big[1900] = 0;
    {
        char expected[4200];
        for (i = 0; big[i]; i++)
            expected[i] = (char)big[i];
        expected[i] = 0;
        expect_launched(Launcher, big, expected, "1900 characters");
    }

    /* no handler, no start */
    expect_refused(Launcher, L"nitrolaunch9:abc", "unregistered scheme");
    expect_refused(Launcher, L"nitrolaunch3:abc", "key without URL Protocol");

    /* things that are not a protocol URI */
    expect_refused(Launcher, L"file:///C:/ReactOS/system32/cmd.exe", "file: to an exe");
    expect_refused(Launcher, L"FILE:///C:/x.bat", "FILE: to a bat");
    expect_refused(Launcher, L"file:///C:/x.lnk", "file: to a lnk");
    expect_refused(Launcher, L"C:\\ReactOS\\system32\\cmd.exe", "drive path");
    expect_refused(Launcher, L"cmd.exe", "bare program");
    expect_refused(Launcher, L"\\\\server\\share\\x.exe", "UNC path");
    expect_refused(Launcher, L"", "empty string");
    expect_refused(Launcher, L":abc", "empty scheme");
    expect_refused(Launcher, L"1http:abc", "scheme starting with a digit");

    /* raw characters that could split or close the handler's command line */
    expect_refused(Launcher, L"nitrolaunch1:a\" b", "raw quote and space");
    expect_refused(Launcher, L"nitrolaunch1:a b", "raw space");
    expect_refused(Launcher, L"nitrolaunch1:a\"", "raw quote");
    expect_refused(Launcher, L"nitrolaunch1:a\tb", "raw tab");
    expect_refused(Launcher, L"nitrolaunch1:a\r\nb", "raw line break");
    expect_refused(Launcher, L"nitrolaunch1:a|b", "raw pipe");

    /* bounded length */
    for (i = 0; i < 3000 - 1; i++)
        big[i] = L'a';
    lstrcpyW(big, L"nitrolaunch1:");
    big[13] = L'a';
    big[2999] = 0;
    expect_refused(Launcher, big, "2999 characters");
    {
        static WCHAR huge[65536 + 16];
        lstrcpyW(huge, L"nitrolaunch1:");
        for (i = 13; i < 65536; i++)
            huge[i] = L'a' + (i % 20);
        huge[65536] = 0;
        expect_refused(Launcher, huge, "64 KiB");
    }

    /* the operation: complete, Cancel and Close are harmless, the handler is called */
    DeleteFileW(out_path);
    set_uri(L"nitrolaunch9:none");
    hr = launch(Launcher, &result, &op);
    ok(hr == S_OK && op, "launch returned 0x%08lx\n", hr);
    if (op)
    {
        hr = op->lpVtbl->QueryInterface(op, &IID_IInfoTest, (void **)&info);
        ok(hr == S_OK, "QueryInterface(IAsyncInfo) returned 0x%08lx\n", hr);
        if (info)
        {
            hr = info->lpVtbl->get_Id(info, &id);
            ok(hr == S_OK && id, "get_Id returned 0x%08lx, id %lu\n", hr, (unsigned long)id);
            hr = info->lpVtbl->get_Status(info, &status);
            ok(hr == S_OK && status == 1, "get_Status returned 0x%08lx, status %d\n", hr, status);
            hr = info->lpVtbl->get_ErrorCode(info, &code);
            ok(hr == S_OK && code == S_OK, "get_ErrorCode returned 0x%08lx, code 0x%08lx\n", hr, code);
            hr = info->lpVtbl->Cancel(info);
            ok(hr == S_OK, "Cancel returned 0x%08lx\n", hr);
            hr = info->lpVtbl->get_Status(info, &status);
            ok(hr == S_OK && status == 1, "status after Cancel: 0x%08lx, %d\n", hr, status);
        }
        hr = op->lpVtbl->get_Completed(op, &got);
        ok(hr == S_OK && got == NULL, "get_Completed returned 0x%08lx, handler %p\n", hr, got);
        handler_calls = 0;
        hr = op->lpVtbl->put_Completed(op, &handler);
        ok(hr == S_OK, "put_Completed returned 0x%08lx\n", hr);
        ok(handler_calls == 1 && handler_status == 1, "handler called %d times, status %d\n", handler_calls, handler_status);
        hr = op->lpVtbl->put_Completed(op, &handler);
        ok(FAILED(hr), "second put_Completed returned 0x%08lx\n", hr);
        value = 0x55;
        hr = op->lpVtbl->GetResults(op, &value);
        ok(hr == S_OK && value == 0, "GetResults returned 0x%08lx, value %d\n", hr, value);
        if (info)
        {
            hr = info->lpVtbl->Close(info);
            ok(hr == S_OK, "Close returned 0x%08lx\n", hr);
            hr = info->lpVtbl->Close(info);
            ok(hr == S_OK, "second Close returned 0x%08lx\n", hr);
            info->lpVtbl->Release(info);
        }
        op->lpVtbl->Release(op);
    }

    /* the variants that are not implemented fail cleanly */
    op = (IOp *)(ULONG_PTR)0x1234;
    hr = Launcher->lpVtbl->LaunchFileAsync(Launcher, NULL, &op);
    ok(hr == E_NOTIMPL && op == NULL, "LaunchFileAsync returned 0x%08lx, op %p\n", hr, op);

    unregister_scheme(L"nitrolaunch1");
    unregister_scheme(L"nitrolaunch3");
    DeleteFileW(out_path);
    Launcher->lpVtbl->Release(Launcher);

done:
    if (Class)
        pWindowsDeleteString(Class);
    CoUninitialize();
}
