/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Alt, F10 and mnemonics on a horizontal menu band (the menu of a folder window)
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The test window hosts the band as the folder window does: the message loop offers every message to
 * IInputObject::TranslateAcceleratorIO, the window procedure to IMenuBand::TranslateMenuMessage. An edit control has the
 * focus. The keys of a case are sent with SendInput from a timer, which also runs in the message loop of an open popup.
 * Expected is what the same keys do in a window with the same menu as its window menu (SetMenu); every case runs there too.
 * The popups of the band are first system popups, then shell menus (IShellMenu), as Favorites is in a folder window.
 * Needs a desktop that accepts input.
 */

#include "shelltest.h"

#include <shlwapi.h>
#include <shellutils.h>
#include <unknownbase.h>
#include <shlguid_undoc.h>

#ifndef SMC_EXEC
#define SMC_EXEC 4   /* as sdk/include/reactos/undocshell.h */
#endif

#define ALT    0x100    /* with Alt held down */
#define STEP   120      /* ms between two keys */

#define ID_FILE 10
#define ID_EDIT 20
#define ID_HELP 30

static IMenuBand *g_menuBand;
static IInputObject *g_inputObject;
static HWND g_hwndEdit;
static HMENU g_hmenu;
static BOOL g_shellPopups; /* the popups of the band are shell menus */

static const WORD *g_keys;
static UINT g_keyCount, g_keyIndex;
static BOOL g_done;
static char g_log[256];

static void Log(const char *what)
{
    if (strlen(g_log) + strlen(what) + 2 < sizeof(g_log))
    {
        if (g_log[0])
            strcat(g_log, " ");
        strcat(g_log, what);
    }
}

static void Key(INPUT *in, WORD vk, BOOL up)
{
    ZeroMemory(in, sizeof(*in));
    in->type = INPUT_KEYBOARD;
    in->ki.wVk = vk;
    in->ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    in->ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
}

static void SendKey(WORD key)
{
    INPUT in[4];
    UINT n = 0;
    WORD vk = key & 0xFF;

    if (key & ALT)
        Key(&in[n++], VK_MENU, FALSE);
    Key(&in[n++], vk, FALSE);
    Key(&in[n++], vk, TRUE);
    if (key & ALT)
        Key(&in[n++], VK_MENU, TRUE);
    SendInput(n, in, sizeof(INPUT));
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    char text[32];

    if (g_menuBand)
    {
        MSG m = { hwnd, msg, wParam, lParam };
        LRESULT ret = 0;
        if (g_menuBand->TranslateMenuMessage(&m, &ret) == S_OK)
            return ret;
    }

    switch (msg)
    {
    case WM_TIMER:
        if (g_keyIndex < g_keyCount)
            SendKey(g_keys[g_keyIndex++]);
        else
            g_done = TRUE;
        return 0;

    case WM_INITMENUPOPUP:
        for (int i = 0; i < GetMenuItemCount(g_hmenu); i++)
        {
            if ((HMENU)wParam == GetSubMenu(g_hmenu, i))
            {
                sprintf(text, "open%d", i);
                Log(text);
            }
        }
        break;

    case WM_COMMAND:
        if (!lParam)
        {
            sprintf(text, "cmd%d", LOWORD(wParam));
            Log(text);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static HMENU MakeMenu(void)
{
    static const struct { UINT id; LPCWSTR name; LPCWSTR first; LPCWSTR second; } bar[] =
    {
        { ID_FILE, L"&File", L"&New",  L"&Open" },
        { ID_EDIT, L"&Edit", L"&Undo", L"&Copy" },
        { ID_HELP, L"&Help", L"&Topics", L"&About" },
    };
    HMENU hmenu = CreateMenu();

    for (UINT i = 0; i < _countof(bar); i++)
    {
        HMENU popup = CreatePopupMenu();
        AppendMenuW(popup, MF_STRING, bar[i].id + 1, bar[i].first);
        AppendMenuW(popup, MF_STRING, bar[i].id + 2, bar[i].second);

        MENUITEMINFOW info = { sizeof(info) };
        info.fMask = MIIM_ID | MIIM_SUBMENU | MIIM_STRING;
        info.wID = bar[i].id;
        info.hSubMenu = popup;
        info.dwTypeData = const_cast<LPWSTR>(bar[i].name);
        InsertMenuItemW(hmenu, i, TRUE, &info);
    }
    return hmenu;
}

class CBarCallback : public CUnknownBase<IShellMenuCallback>
{
protected:
    const QITAB* GetQITab()
    {
        static const QITAB tab[] = {{ &IID_IShellMenuCallback, OFFSETOFCLASS(IShellMenuCallback, CBarCallback) }, {0}};
        return tab;
    }

public:
    CBarCallback() : CUnknownBase(true, 0) { }

    HRESULT STDMETHODCALLTYPE CallbackSM(LPSMDATA psmd, UINT uMsg, WPARAM wParam, LPARAM lParam)
    {
        char text[32];

        if (uMsg == SMC_GETINFO)
        {
            SMINFO *info = reinterpret_cast<SMINFO *>(lParam);
            info->iIcon = -1;
            if (!g_shellPopups)
                info->dwFlags |= SMIF_TRACKPOPUP;
            return S_OK;
        }
        if (uMsg == SMC_GETOBJECT && g_shellPopups && IsEqualIID(*reinterpret_cast<IID *>(wParam), IID_IShellMenu))
        {
            UINT index = psmd->uId / 10 - 1;
            CComPtr<IShellMenu> popup;
            HRESULT hr = CoCreateInstance(CLSID_MenuBand, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARG(IShellMenu, &popup));
            if (FAILED(hr))
                return hr;
            popup->Initialize(new CBarCallback(), psmd->uId, ANCESTORDEFAULT, SMINIT_VERTICAL);
            hr = popup->SetMenu(GetSubMenu(g_hmenu, index), psmd->hwnd, SMSET_DONTOWN);
            if (FAILED(hr))
                return hr;
            sprintf(text, "open%u", index);
            Log(text);
            *reinterpret_cast<IShellMenu **>(lParam) = popup.Detach();
            return S_OK;
        }
        if (uMsg == SMC_EXEC)
        {
            sprintf(text, "cmd%u", psmd->uId);
            Log(text);
            return S_OK;
        }
        return S_FALSE;
    }
};

class CBarSite : public CUnknownBase<IOleWindow>
{
protected:
    HWND m_hwnd;
    const QITAB* GetQITab()
    {
        static const QITAB tab[] = {{ &IID_IOleWindow, OFFSETOFCLASS(IOleWindow, CBarSite) }, {0}};
        return tab;
    }

public:
    CBarSite(HWND hwnd) : CUnknownBase(true, 0), m_hwnd(hwnd) { }
    HRESULT STDMETHODCALLTYPE GetWindow(HWND *phwnd) { *phwnd = m_hwnd; return S_OK; }
    HRESULT STDMETHODCALLTYPE ContextSensitiveHelp(BOOL fEnterMode) { return S_OK; }
};

static void RunCase(HWND hwnd, const char *where, const char *what, const WORD *keys, UINT keyCount, const char *expected)
{
    MSG msg;
    WCHAR typed[32];
    DWORD start = GetTickCount();

    SetWindowTextW(g_hwndEdit, L"");
    SetFocus(g_hwndEdit);
    g_log[0] = 0;
    g_keys = keys;
    g_keyCount = keyCount;
    g_keyIndex = 0;
    g_done = FALSE;
    SetTimer(hwnd, 1, STEP, NULL);
    while (!g_done && GetTickCount() - start < 10000 && GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        if (g_inputObject && g_inputObject->TranslateAcceleratorIO(&msg) == S_OK)
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    KillTimer(hwnd, 1);

    GetWindowTextW(g_hwndEdit, typed, _countof(typed));
    if (typed[0])
    {
        char text[40];
        sprintf(text, "typed:%S", typed);
        Log(text);
    }
    ok(g_done, "%s, %s: the keys were not all sent\n", where, what);
    ok(!strcmp(g_log, expected), "%s, %s: '%s', expected '%s'\n", where, what, g_log, expected);
    ok(GetFocus() == g_hwndEdit, "%s, %s: the focus is at %p, not in the edit control\n", where, what, GetFocus());
}

static const struct
{
    const char *what;
    WORD keys[6];
    const char *expected;
} g_cases[] =
{
    { "Alt+F, Enter",                   { ALT | 'F', VK_RETURN },                       "open0 cmd11" },
    { "Alt+H, Down, Enter",             { ALT | 'H', VK_DOWN, VK_RETURN },              "open2 cmd32" },
    { "Alt+X, x: no such menu",         { ALT | 'X', 'X' },                             "typed:x" },
    { "F10, Down, Enter",               { VK_F10, VK_DOWN, VK_RETURN },                 "open0 cmd11" },
    { "Alt, Right, Down, Enter",        { VK_MENU, VK_RIGHT, VK_DOWN, VK_RETURN },      "open1 cmd21" },
    { "Alt, Left, Enter, Enter",        { VK_MENU, VK_LEFT, VK_RETURN, VK_RETURN },     "open2 cmd31" },
    { "Alt, E, C",                      { VK_MENU, 'E', 'C' },                          "open1 cmd22" },
    { "Alt, x, Escape: not typed",      { VK_MENU, 'X', VK_ESCAPE },                    "" },
    { "Alt, Escape, f: typed",          { VK_MENU, VK_ESCAPE, 'F' },                    "typed:f" },
    { "Alt, Alt, f: typed",             { VK_MENU, VK_MENU, 'F' },                      "typed:f" },
    { "F10, F10, f: typed",             { VK_F10, VK_F10, 'F' },                        "typed:f" },
    { "Alt+F, Right, Enter",            { ALT | 'F', VK_RIGHT, VK_RETURN },             "open0 open1 cmd21" },
    { "Alt+F, Left, Enter",             { ALT | 'F', VK_LEFT, VK_RETURN },              "open0 open2 cmd31" },
    { "Alt+F, Escape, Right, Down, Enter", { ALT | 'F', VK_ESCAPE, VK_RIGHT, VK_DOWN, VK_RETURN }, "open0 open1 cmd21" },
    { "Alt+F, Escape, Escape, f: typed", { ALT | 'F', VK_ESCAPE, VK_ESCAPE, 'F' },      "open0 typed:f" },
    { "Alt+F, Alt, f: typed",           { ALT | 'F', VK_MENU, 'F' },                    "open0 typed:f" },
    { "Alt+F, F10, f: typed",           { ALT | 'F', VK_F10, 'F' },                     "open0 typed:f" },
    { "f, e: typed",                    { 'F', 'E' },                                   "typed:fe" },
};

static void RunCases(HWND hwnd, const char *where)
{
    for (UINT i = 0; i < _countof(g_cases); i++)
    {
        UINT n = 0;
        while (n < _countof(g_cases[i].keys) && g_cases[i].keys[n])
            n++;
        RunCase(hwnd, where, g_cases[i].what, g_cases[i].keys, n, g_cases[i].expected);
    }
}

static HWND MakeWindow(HMENU hmenu)
{
    /* No WS_SYSMENU: without a menu bar Alt and F10 have nothing to open */
    HWND hwnd = CreateWindowExW(0, L"menubarkeys", L"menubarkeys", WS_POPUP | WS_CAPTION, 200, 200, 400, 200,
                                NULL, hmenu, GetModuleHandleW(NULL), NULL);
    g_hwndEdit = CreateWindowExW(0, L"EDIT", NULL, WS_CHILD | WS_VISIBLE, 0, 60, 300, 30,
                                 hwnd, NULL, GetModuleHandleW(NULL), NULL);
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    UpdateWindow(hwnd);
    return hwnd;
}

/* The same menu in a menu band */
static void TestBand(const char *where)
{
    HWND hwnd, hwndBar = NULL;
    HRESULT hr;

    g_hmenu = MakeMenu();
    hwnd = MakeWindow(NULL);

    CComPtr<IShellMenu> shellMenu;
    CComPtr<IMenuBand> menuBand;
    CComPtr<IInputObject> inputObject;
    CComPtr<IDockingWindow> dock;
    hr = CoCreateInstance(CLSID_MenuBand, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARG(IShellMenu, &shellMenu));
    ok(hr == S_OK, "CLSID_MenuBand: 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    hr = shellMenu->Initialize(new CBarCallback(), (UINT)-1, ANCESTORDEFAULT, SMINIT_HORIZONTAL | SMINIT_TOPLEVEL);
    ok(hr == S_OK, "Initialize: 0x%lx\n", hr);
    hr = shellMenu->SetMenu(g_hmenu, hwnd, SMSET_DONTOWN);
    ok(hr == S_OK, "SetMenu: 0x%lx\n", hr);
    IUnknown_SetSite(shellMenu, new CBarSite(hwnd));
    hr = shellMenu->QueryInterface(IID_PPV_ARG(IMenuBand, &menuBand));
    ok(hr == S_OK, "IMenuBand: 0x%lx\n", hr);
    hr = shellMenu->QueryInterface(IID_PPV_ARG(IInputObject, &inputObject));
    ok(hr == S_OK, "IInputObject: 0x%lx\n", hr);
    hr = shellMenu->QueryInterface(IID_PPV_ARG(IDockingWindow, &dock));
    ok(hr == S_OK, "IDockingWindow: 0x%lx\n", hr);
    if (!menuBand || !inputObject || !dock)
        return;
    hr = dock->GetWindow(&hwndBar);
    ok(hr == S_OK && hwndBar, "GetWindow: 0x%lx, %p\n", hr, hwndBar);
    SetWindowPos(hwndBar, NULL, 0, 0, 380, 25, SWP_NOZORDER | SWP_NOACTIVATE);
    hr = dock->ShowDW(TRUE);
    ok(hr == S_OK, "ShowDW: 0x%lx\n", hr);

    g_menuBand = menuBand;
    g_inputObject = inputObject;
    RunCases(hwnd, where);
    g_menuBand = NULL;
    g_inputObject = NULL;

    hr = dock->ShowDW(FALSE);
    ok(hr == S_OK, "ShowDW: 0x%lx\n", hr);
    hr = dock->CloseDW(0);
    ok(hr == S_OK, "CloseDW: 0x%lx\n", hr);
    DestroyWindow(hwnd);
}

START_TEST(menubarkeys)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"menubarkeys";
    RegisterClassW(&wc);
    SetCursorPos(5, 5);

    /* The reference: a window menu */
    g_hmenu = MakeMenu();
    hwnd = MakeWindow(g_hmenu);
    if (GetForegroundWindow() != hwnd)
    {
        skip("The test window does not get the foreground\n");
        return;
    }
    RunCases(hwnd, "window menu");
    DestroyWindow(hwnd);

    TestBand("menu band");
    g_shellPopups = TRUE;
    TestBand("menu band, shell menus");
}
