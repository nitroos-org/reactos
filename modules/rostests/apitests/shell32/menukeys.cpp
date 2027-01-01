/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Letter keys and the mouse pointer in a shell menu (CMenuBand + CMenuDeskBar hosted in a test window)
 *
 * The menu is shown like test_CShellMenu_with_DeskBar does; characters are sent with SendInput while the thread pumps messages.
 * The callback records SMC_EXEC (the item that was executed). Needs a desktop that accepts input (the logged-on session).
 */

#include "shelltest.h"

#include <shlwapi.h>
#include <unknownbase.h>
#include <shlguid_undoc.h>

#ifndef SMC_EXEC
#define SMC_EXEC 4   /* as sdk/include/reactos/undocshell.h */
#endif

class CKeyCallback : public CUnknownBase<IShellMenuCallback>
{
protected:
    const QITAB* GetQITab()
    {
        static const QITAB tab[] = {{ &IID_IShellMenuCallback, OFFSETOFCLASS(IShellMenuCallback, CKeyCallback) }, {0}};
        return tab;
    }

public:
    int m_exec;       // id of the last executed item, 0 = none
    int m_execCount;

    CKeyCallback() : CUnknownBase(true, 0), m_exec(0), m_execCount(0) { }

    HRESULT STDMETHODCALLTYPE CallbackSM(LPSMDATA psmd, UINT uMsg, WPARAM wParam, LPARAM lParam)
    {
        if (uMsg == SMC_EXEC)
        {
            m_exec = psmd ? (int)psmd->uId : -1;
            m_execCount++;
            return S_OK;
        }
        return S_FALSE;
    }
};

class CKeySite : public CUnknownBase<IOleWindow>
{
protected:
    HWND m_hwnd;
    const QITAB* GetQITab()
    {
        static const QITAB tab[] = {{ &IID_IOleWindow, OFFSETOFCLASS(IOleWindow, CKeySite) }, {0}};
        return tab;
    }

public:
    CKeySite(HWND hwnd) : CUnknownBase(true, 0), m_hwnd(hwnd) { }
    HRESULT STDMETHODCALLTYPE GetWindow(HWND *phwnd) { *phwnd = m_hwnd; return S_OK; }
    HRESULT STDMETHODCALLTYPE ContextSensitiveHelp(BOOL fEnterMode) { return S_OK; }
};

static void Pump(DWORD ms)
{
    DWORD t = GetTickCount();
    MSG msg;
    while (GetTickCount() - t < ms)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
}

static void SendKey(WORD vk)
{
    INPUT in[2] = { { 0 } };
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = vk;
    in[0].ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    in[1] = in[0];
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

#define LONGLEN 300
static WCHAR g_longText[LONGLEN + 1];

/* Items: 1 "&Alpha"  2 "Beta"  3 "Bravo"  4 "Zeta" + x up to LONGLEN characters  5 "&Quit" */
static HMENU MakeMenu()
{
    HMENU hmenu = CreatePopupMenu();
    AppendMenuW(hmenu, MF_STRING, 1, L"&Alpha");
    AppendMenuW(hmenu, MF_STRING, 2, L"Beta");
    AppendMenuW(hmenu, MF_STRING, 3, L"Bravo");
    wcscpy(g_longText, L"Zeta");
    for (int i = 4; i < LONGLEN; i++)
        g_longText[i] = L'x';
    g_longText[LONGLEN] = 0;
    AppendMenuW(hmenu, MF_STRING, 4, g_longText);
    AppendMenuW(hmenu, MF_STRING, 5, L"&Quit");
    return hmenu;
}

/* What is done to the bar after the keys and before the menu is closed */
typedef void (*TEARDOWN)(IMenuPopup *menuPopup);

/* The bar loses its site and is then told to close. Only that the calls return is checked. */
static void DetachSiteThenSelect(IMenuPopup *menuPopup)
{
    IUnknown_SetSite(menuPopup, NULL);
    menuPopup->OnSelect(MPOS_FULLCANCEL);
    menuPopup->OnSelect(MPOS_CANCELLEVEL);
    menuPopup->OnSelect(MPOS_EXECUTE);
}

/* The same without a client only */
static void DetachClientThenSelect(IMenuPopup *menuPopup)
{
    menuPopup->SetClient(NULL);
    menuPopup->OnSelect(MPOS_FULLCANCEL);
}

/* The menu is open and has the capture: the pointer is the arrow, also after the mouse has moved outside of the menu */
static void CheckPointer(IMenuPopup *menuPopup)
{
    HCURSOR hArrow = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    CURSORINFO info = { sizeof(info) };
    POINT pt;

    ok(GetCapture() != NULL, "the menu does not have the capture\n");
    ok(GetCursor() == hArrow, "the cursor of the thread is %p, expected the arrow %p\n", GetCursor(), hArrow);
    GetCursorPos(&pt);
    SetCursorPos(pt.x + 5, pt.y + 5);
    Pump(200);
    ok(GetCursorInfo(&info), "GetCursorInfo: %lu\n", GetLastError());
    ok(info.hCursor == hArrow, "the pointer is %p, expected the arrow %p\n", info.hCursor, hArrow);
}

/* show the menu, send the keys, return the callback state; returns FALSE if the menu could not be shown */
static BOOL RunCase(HWND hwndOwner, const WORD *keys, int nkeys, int *pExec, int *pCount, TEARDOWN teardown = NULL)
{
    HRESULT hr;
    IShellMenu *shellMenu = NULL;
    IMenuPopup *menuPopup = NULL;
    IBandSite *bandSite = NULL;
    CKeyCallback *callback = new CKeyCallback();
    CKeySite *site = new CKeySite(hwndOwner);
    HMENU hmenu = MakeMenu();
    POINTL p = { 20, 20 };

    hr = CoCreateInstance(CLSID_MenuBand, NULL, CLSCTX_INPROC_SERVER, IID_IShellMenu, reinterpret_cast<void **>(&shellMenu));
    ok(hr == S_OK, "CLSID_MenuBand: 0x%lx\n", hr);
    hr = CoCreateInstance(CLSID_MenuDeskBar, NULL, CLSCTX_INPROC_SERVER, IID_IMenuPopup, reinterpret_cast<void **>(&menuPopup));
    ok(hr == S_OK, "CLSID_MenuDeskBar: 0x%lx\n", hr);
    hr = CoCreateInstance(CLSID_MenuBandSite, NULL, CLSCTX_INPROC_SERVER, IID_IBandSite, reinterpret_cast<void **>(&bandSite));
    ok(hr == S_OK, "CLSID_MenuBandSite: 0x%lx\n", hr);
    if (!shellMenu || !menuPopup || !bandSite)
        return FALSE;

    hr = shellMenu->Initialize(callback, 0, ANCESTORDEFAULT, SMINIT_VERTICAL);
    ok(hr == S_OK, "Initialize: 0x%lx\n", hr);
    hr = shellMenu->SetMenu(hmenu, hwndOwner, SMSET_TOP);
    ok(hr == S_OK, "SetMenu: 0x%lx\n", hr);
    hr = menuPopup->SetClient(bandSite);
    ok(hr == S_OK, "SetClient: 0x%lx\n", hr);
    hr = bandSite->AddBand(shellMenu);
    ok(hr == S_OK, "AddBand: 0x%lx\n", hr);
    IUnknown_SetSite(menuPopup, site);

    hr = menuPopup->Popup(&p, NULL, MPPF_RIGHT);
    ok(SUCCEEDED(hr), "Popup: 0x%lx\n", hr);
    Pump(600);

    for (int i = 0; i < nkeys; i++)
    {
        SendKey(keys[i]);
        Pump(500);
    }

    *pExec = callback->m_exec;
    *pCount = callback->m_execCount;

    if (teardown)
        teardown(menuPopup);

    /* close the menu again; the objects are left to the process (releasing them while the menu loop is going down crashed in
     * an earlier version of this test) */
    SendKey(VK_ESCAPE);
    Pump(300);
    (void)hmenu;
    return TRUE;
}

START_TEST(menukeys)
{
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    HWND hwndOwner = CreateWindowExW(0, L"EDIT", L"menukeys", WS_VISIBLE | WS_POPUP, 300, 100, 200, 100,
                                     NULL, NULL, GetModuleHandle(NULL), NULL);
    ok(hwndOwner != NULL, "owner window\n");
    if (!hwndOwner)
        return;
    SetForegroundWindow(hwndOwner);
    Pump(300);

    struct { const char *what; WORD keys[2]; int nkeys; int exec; int count; } cases[] = {
        { "mnemonic A (&Alpha) executes item 1",                    { 'A' }, 1, 1, 1 },
        { "first letter Z: one match, the 300 character item",     { 'Z' }, 1, 4, 1 },
        { "mnemonic Q (&Quit) executes item 5",                     { 'Q' }, 1, 5, 1 },
        { "no match X: nothing executed",                           { 'X' }, 1, 0, 0 },
        { "B: two matches, only highlights",                        { 'B' }, 1, 0, 0 },
        { "B, Enter: the first match (Beta) runs",                  { 'B', VK_RETURN }, 2, 2, 1 },
        { "B, B, Enter: the second match (Bravo) runs",             { 'B', 'B' }, 2, 0, 0 },
    };
    for (size_t i = 0; i < _countof(cases); i++)
    {
        int exec = -2, count = -2;
        if (!RunCase(hwndOwner, cases[i].keys, cases[i].nkeys, &exec, &count))
        {
            skip("menu objects not available\n");
            break;
        }
        ok(exec == cases[i].exec && count == cases[i].count, "%s: executed %d (%d times), expected %d (%d)\n",
           cases[i].what, exec, count, cases[i].exec, cases[i].count);
    }

    {   /* B, B, Enter */
        WORD keys[3] = { 'B', 'B', VK_RETURN };
        int exec = -2, count = -2;
        if (RunCase(hwndOwner, keys, 3, &exec, &count))
            ok(exec == 3 && count == 1, "B, B, Enter: executed %d (%d times), expected item 3 (1)\n", exec, count);
    }

    {   /* a detached bar takes OnSelect: after an item was run, and with the menu still shown */
        WORD key = 'A';
        int exec = -2, count = -2;
        if (RunCase(hwndOwner, &key, 1, &exec, &count, DetachSiteThenSelect))
            ok(exec == 1 && count == 1, "run, then detach: executed %d (%d times)\n", exec, count);
        if (RunCase(hwndOwner, &key, 0, &exec, &count, DetachSiteThenSelect))
            ok(exec == 0 && count == 0, "shown, then detach: executed %d (%d times)\n", exec, count);
        if (RunCase(hwndOwner, &key, 1, &exec, &count, DetachClientThenSelect))
            ok(exec == 1 && count == 1, "run, then no client: executed %d (%d times)\n", exec, count);
        if (RunCase(hwndOwner, &key, 0, &exec, &count, DetachClientThenSelect))
            ok(exec == 0 && count == 0, "shown, then no client: executed %d (%d times)\n", exec, count);
    }

    {   /* whatever cursor the thread has when the menu opens: the hourglass is the one a new thread starts with */
        static const LPCWSTR cursors[] = { (LPCWSTR)IDC_WAIT, (LPCWSTR)IDC_IBEAM };
        WORD key = 0;
        int exec = -2, count = -2;
        POINT pt;

        GetCursorPos(&pt);
        for (size_t i = 0; i < _countof(cursors); i++)
        {
            SetCursorPos(600, 400);     /* not over the owner, not over the menu */
            Pump(200);
            SetCursor(LoadCursorW(NULL, cursors[i]));
            RunCase(hwndOwner, &key, 0, &exec, &count, CheckPointer);
        }
        SetCursorPos(pt.x, pt.y);
    }

    ok(IsWindow(hwndOwner), "the test process and its window are still alive\n");
    DestroyWindow(hwndOwner);
}
