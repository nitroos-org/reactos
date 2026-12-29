/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The HTML engine Setup installs: the WebBrowser control loads a local page and runs its script
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#define COBJMACROS
#include <ole2.h>
#include <exdisp.h>
#include <mshtml.h>
#include <shlwapi.h>

/* Setup installs the engine into the system directory; without it the control would ask to download one and wait for a click */
static BOOL engine_present(void)
{
    WCHAR path[MAX_PATH];
    BOOL res;

    /* mshtml takes the engine by its VERSION file; a removal may leave xul.dll without it */
    GetSystemDirectoryW(path, ARRAYSIZE(path));
    PathAppendW(path, L"gecko\\2.47.4\\wine_gecko\\VERSION");
    res = GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
    if (res)
    {
        PathRemoveFileSpecW(path);
        PathAppendW(path, L"xul.dll");
        res = GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
    }
    ok(res, "no HTML engine: %S is not there\n", path);
    return res;
}

/* The engine's place must not follow the environment: point %SystemRoot% of this process at a directory without one */
static void redirect_systemroot(const WCHAR *temp, WCHAR *dir)
{
    wcscpy(dir, temp);
    PathAppendW(dir, L"gko-noroot");
    CreateDirectoryW(dir, NULL);
    ok(SetEnvironmentVariableW(L"SystemRoot", dir), "SetEnvironmentVariable: %lu\n", GetLastError());
    ok(SetEnvironmentVariableW(L"windir", dir), "SetEnvironmentVariable: %lu\n", GetLastError());
}

static void check_engine_module(void)
{
    WCHAR path[MAX_PATH], sys[MAX_PATH];
    HMODULE xul = GetModuleHandleW(L"xul.dll");

    ok(xul != NULL, "the engine is not loaded\n");
    if (!xul)
        return;
    GetModuleFileNameW(xul, path, ARRAYSIZE(path));
    GetSystemDirectoryW(sys, ARRAYSIZE(sys));
    PathAppendW(sys, L"gecko");
    ok(!_wcsnicmp(path, sys, wcslen(sys)), "the engine was loaded from %S\n", path);
}

static void pump(void)
{
    MSG msg;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    Sleep(50);
}

static void check_page(IWebBrowser2 *browser, const WCHAR *file)
{
    IDispatch *disp = NULL;
    IHTMLDocument3 *doc = NULL;
    IHTMLElement *element = NULL;
    READYSTATE state = READYSTATE_UNINITIALIZED;
    VARIANT url, empty;
    BSTR str, text = NULL;
    DWORD start;
    HRESULT hr;

    VariantInit(&empty);
    V_VT(&url) = VT_BSTR;
    V_BSTR(&url) = SysAllocString(file);
    hr = IWebBrowser2_Navigate2(browser, &url, &empty, &empty, &empty, &empty);
    ok(hr == S_OK, "Navigate2: 0x%08lx\n", hr);
    VariantClear(&url);

    /* the script of the page changes the element; wait for that and not only for the load */
    start = GetTickCount();
    while (GetTickCount() - start < 30000)
    {
        pump();
        IWebBrowser2_get_ReadyState(browser, &state);
        if (state != READYSTATE_COMPLETE)
            continue;
        if (!disp && FAILED(IWebBrowser2_get_Document(browser, &disp)))
            continue;
        if (!disp)
            continue;
        if (!doc && FAILED(IDispatch_QueryInterface(disp, &IID_IHTMLDocument3, (void **)&doc)))
            break;
        str = SysAllocString(L"d");
        hr = IHTMLDocument3_getElementById(doc, str, &element);
        SysFreeString(str);
        if (SUCCEEDED(hr) && element)
        {
            IHTMLElement_get_innerText(element, &text);
            IHTMLElement_Release(element);
            element = NULL;
            if (text && !wcscmp(text, L"script ran"))
                break;
            SysFreeString(text);
            text = NULL;
        }
    }

    ok(state == READYSTATE_COMPLETE, "ReadyState %d\n", state);
    ok(doc != NULL, "no HTML document\n");
    ok(text && !wcscmp(text, L"script ran"), "element text %S\n", text ? text : L"(none)");

    SysFreeString(text);
    if (doc)
        IHTMLDocument3_Release(doc);
    if (disp)
        IDispatch_Release(disp);
}

START_TEST(GeckoControl)
{
    static const char page[] =
        "<html><body><div id=d>before</div>"
        "<script>document.getElementById('d').innerHTML='script ran';</script></body></html>";
    typedef BOOL (WINAPI *AXINIT)(void);
    typedef HRESULT (WINAPI *AXGETCONTROL)(HWND, IUnknown **);
    AXINIT init;
    AXGETCONTROL get_control;
    IUnknown *unk = NULL;
    IWebBrowser2 *browser = NULL;
    WCHAR dir[MAX_PATH], file[MAX_PATH], noroot[MAX_PATH];
    HMODULE atl;
    HANDLE handle;
    DWORD written;
    HWND hwnd;
    HRESULT hr;

    if (!engine_present())
        return;

    GetTempPathW(ARRAYSIZE(dir), dir);
    GetTempFileNameW(dir, L"gko", 0, file);
    DeleteFileW(file);
    PathAddExtensionW(file, L".htm");
    handle = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(handle != INVALID_HANDLE_VALUE, "CreateFile: %lu\n", GetLastError());
    if (handle == INVALID_HANDLE_VALUE)
        return;
    WriteFile(handle, page, sizeof(page) - 1, &written, NULL);
    CloseHandle(handle);

    redirect_systemroot(dir, noroot);

    hr = OleInitialize(NULL);
    ok(hr == S_OK, "OleInitialize: 0x%08lx\n", hr);

    atl = LoadLibraryW(L"atl.dll");
    init = (AXINIT)GetProcAddress(atl, "AtlAxWinInit");
    get_control = (AXGETCONTROL)GetProcAddress(atl, "AtlAxGetControl");
    ok(init && get_control, "no control hosting in atl.dll\n");
    if (init && get_control)
    {
        init();
        /* CLSID_WebBrowser */
        hwnd = CreateWindowExW(0, L"AtlAxWin", L"{8856F961-340A-11D0-A96B-00C04FD705A2}",
                               WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 400, 300, NULL, NULL, NULL, NULL);
        ok(hwnd != NULL, "CreateWindow: %lu\n", GetLastError());
        hr = get_control(hwnd, &unk);
        ok(hr == S_OK && unk, "AtlAxGetControl: 0x%08lx\n", hr);
        if (unk)
        {
            hr = IUnknown_QueryInterface(unk, &IID_IWebBrowser2, (void **)&browser);
            ok(hr == S_OK, "IWebBrowser2: 0x%08lx\n", hr);
            IUnknown_Release(unk);
        }
        if (browser)
        {
            check_page(browser, file);
            check_engine_module();
            IWebBrowser2_Release(browser);
        }
        if (hwnd)
            DestroyWindow(hwnd);
    }

    OleUninitialize();
    DeleteFileW(file);
    RemoveDirectoryW(noroot);
}
