/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls with valid arguments of the window manager that take memory of the caller: class menu names,
 *              SetMenuInfo and SetMenuItemInfo, GetClassName and GetClipboardFormatName, the control info calls
 *
 * One child process per row (see usermemoryrow.h). The checks are what a valid caller gets back.
 */

#include "precomp.h"
#include "../include/usermemoryrow.h"
#define CHECK UM_CHECK
#define ROW_PASS UM_ROW_PASS

static LRESULT CALLBACK ProcW(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK ProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static int RowClassMenuNameW(void)
{
    static const int lens[] = { 1, 300 };
    WCHAR text[301], cls[32];
    WNDCLASSEXW wc, info;
    HWND hwnd;
    ATOM atom;
    LONG_PTR got;
    int i;

    for (i = 0; i < 300; i++) text[i] = L'a' + (i % 26);

    for (i = 0; i < 2; i++)
    {
        text[lens[i]] = 0;
        swprintf(cls, ARRAYSIZE(cls), L"PfbMnW%d", i);
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ProcW;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls;
        wc.lpszMenuName = text;
        atom = RegisterClassExW(&wc);
        CHECK(atom != 0);
        text[lens[i]] = L'a' + (lens[i] % 26);

        hwnd = CreateWindowExW(0, cls, L"x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
        CHECK(hwnd != NULL);
        memset(&info, 0, sizeof(info));
        info.cbSize = sizeof(info);
        CHECK(GetClassInfoExW(wc.hInstance, cls, &info));
        got = (LONG_PTR)info.lpszMenuName;
        CHECK(got != 0 && !IS_INTRESOURCE(got));
        text[lens[i]] = 0;
        CHECK(!wcscmp((const WCHAR *)got, text));
        text[lens[i]] = L'a' + (lens[i] % 26);
        DestroyWindow(hwnd);
        CHECK(UnregisterClassW(cls, wc.hInstance));
    }

    /* a resource id */
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"PfbMnWId";
    wc.lpszMenuName = MAKEINTRESOURCEW(100);
    CHECK(RegisterClassExW(&wc) != 0);
    hwnd = CreateWindowExW(0, L"PfbMnWId", L"x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    CHECK(hwnd != NULL);
    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    CHECK(GetClassInfoExW(wc.hInstance, L"PfbMnWId", &info));
    got = (LONG_PTR)info.lpszMenuName;
    CHECK(got == 100);
    DestroyWindow(hwnd);
    CHECK(UnregisterClassW(L"PfbMnWId", wc.hInstance));
    return ROW_PASS;
}

static int RowClassMenuNameA(void)
{
    /* user32 converts the menu name of an ANSI class into a buffer of 256 characters */
    static const int lens[] = { 1, 255 };
    char text[301], cls[32];
    WNDCLASSEXA wc, info;
    HWND hwnd;
    LONG_PTR got;
    int i;

    for (i = 0; i < 300; i++) text[i] = 'a' + (i % 26);

    for (i = 0; i < 2; i++)
    {
        text[lens[i]] = 0;
        sprintf(cls, "PfbMnA%d", i);
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ProcA;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.lpszClassName = cls;
        wc.lpszMenuName = text;
        CHECK(RegisterClassExA(&wc) != 0);
        text[lens[i]] = 'a' + (lens[i] % 26);

        hwnd = CreateWindowExA(0, cls, "x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
        CHECK(hwnd != NULL);
        memset(&info, 0, sizeof(info));
        info.cbSize = sizeof(info);
        CHECK(GetClassInfoExA(wc.hInstance, cls, &info));
        got = (LONG_PTR)info.lpszMenuName;
        CHECK(got != 0 && !IS_INTRESOURCE(got));
        text[lens[i]] = 0;
        CHECK(!strcmp((const char *)got, text));
        text[lens[i]] = 'a' + (lens[i] % 26);
        DestroyWindow(hwnd);
        CHECK(UnregisterClassA(cls, wc.hInstance));
    }

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ProcA;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "PfbMnAId";
    wc.lpszMenuName = MAKEINTRESOURCEA(100);
    CHECK(RegisterClassExA(&wc) != 0);
    hwnd = CreateWindowExA(0, "PfbMnAId", "x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    CHECK(hwnd != NULL);
    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    CHECK(GetClassInfoExA(wc.hInstance, "PfbMnAId", &info));
    got = (LONG_PTR)info.lpszMenuName;
    CHECK(got == 100);
    DestroyWindow(hwnd);
    CHECK(UnregisterClassA("PfbMnAId", wc.hInstance));
    return ROW_PASS;
}

static int RowMenuInfo(void)
{
    MENUINFO mi;
    MENUITEMINFOW mii;
    HMENU hMenu = CreateMenu();
    UINT small_size = FIELD_OFFSET(MENUITEMINFOW, hbmpItem);

    CHECK(hMenu != NULL);

    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    mi.fMask = MIM_STYLE | MIM_HELPID | MIM_MAXHEIGHT;
    mi.dwStyle = MNS_NOCHECK;
    mi.dwContextHelpID = 0x1234;
    mi.cyMax = 50;
    CHECK(SetMenuInfo(hMenu, &mi));

    memset(&mi, 0xCC, sizeof(mi));
    mi.cbSize = sizeof(mi);
    mi.fMask = MIM_STYLE | MIM_HELPID | MIM_MAXHEIGHT;
    CHECK(GetMenuInfo(hMenu, &mi));
    CHECK(mi.dwStyle == MNS_NOCHECK);
    CHECK(mi.dwContextHelpID == 0x1234);
    CHECK(mi.cyMax == 50);

    memset(&mii, 0, sizeof(mii));
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_ID | MIIM_STRING | MIIM_STATE;
    mii.wID = 10;
    mii.dwTypeData = (WCHAR *)L"item";
    mii.cch = 4;
    CHECK(InsertMenuItemW(hMenu, 0, TRUE, &mii));

    /* both documented sizes */
    memset(&mii, 0, sizeof(mii));
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_ID | MIIM_STATE;
    mii.wID = 11;
    mii.fState = MFS_CHECKED;
    CHECK(SetMenuItemInfoW(hMenu, 10, FALSE, &mii));

    memset(&mii, 0xCC, sizeof(mii));
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_ID | MIIM_STATE;
    CHECK(GetMenuItemInfoW(hMenu, 11, FALSE, &mii));
    CHECK(mii.wID == 11 && (mii.fState & MFS_CHECKED));

    memset(&mii, 0, sizeof(mii));
    mii.cbSize = small_size;
    mii.fMask = MIIM_ID | MIIM_STATE;
    mii.wID = 12;
    mii.fState = MFS_GRAYED;
    CHECK(SetMenuItemInfoW(hMenu, 11, FALSE, &mii));

    memset(&mii, 0xCC, sizeof(mii));
    mii.cbSize = small_size;
    mii.fMask = MIIM_ID | MIIM_STATE;
    CHECK(GetMenuItemInfoW(hMenu, 12, FALSE, &mii));
    CHECK(mii.wID == 12 && (mii.fState & MFS_GRAYED));

    DestroyMenu(hMenu);
    return ROW_PASS;
}

static int RowAtomNames(void)
{
    WCHAR buf[1024], name[40];
    char bufA[1024];
    UINT fmt;
    int len;
    HWND hwnd = CreateWindowExW(0, L"BUTTON", L"x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);

    CHECK(hwnd != NULL);

    /* class name: exact fit, one less, large */
    memset(buf, 0xCC, sizeof(buf));
    CHECK(GetClassNameW(hwnd, buf, 7) == 6);
    CHECK(!_wcsicmp(buf, L"BUTTON"));
    memset(buf, 0xCC, sizeof(buf));
    CHECK(GetClassNameW(hwnd, buf, 6) == 5);
    CHECK(!_wcsnicmp(buf, L"BUTTO", 6) && buf[5] == 0);
    memset(buf, 0xCC, sizeof(buf));
    CHECK(GetClassNameW(hwnd, buf, 1024) == 6);
    CHECK(!_wcsicmp(buf, L"BUTTON"));
    memset(bufA, 0xCC, sizeof(bufA));
    CHECK(GetClassNameA(hwnd, bufA, 7) == 6);
    CHECK(!_stricmp(bufA, "BUTTON"));
    CHECK(GetClassNameA(hwnd, bufA, 1024) == 6);

    /* clipboard format names */
    wcscpy(name, L"PfbFormatNameOfTwentyEightCh");
    len = (int)wcslen(name);
    fmt = RegisterClipboardFormatW(name);
    CHECK(fmt >= 0xC000);

    memset(buf, 0xCC, sizeof(buf));
    CHECK(GetClipboardFormatNameW(fmt, buf, len + 1) == len);
    CHECK(!wcscmp(buf, name));
    memset(buf, 0xCC, sizeof(buf));
    CHECK(GetClipboardFormatNameW(fmt, buf, len) == len - 1);
    CHECK(!wcsncmp(buf, name, len - 1) && buf[len - 1] == 0);
    memset(buf, 0xCC, sizeof(buf));
    CHECK(GetClipboardFormatNameW(fmt, buf, 1024) == len);
    CHECK(!wcscmp(buf, name));
    memset(bufA, 0xCC, sizeof(bufA));
    CHECK(GetClipboardFormatNameA(fmt, bufA, 1024) == len);
    CHECK(bufA[0] == 'P' && bufA[len] == 0);

    DestroyWindow(hwnd);
    return ROW_PASS;
}

static int RowControlInfoB(void)
{
    HWND list, combo, simple;
    COMBOBOXINFO cbi;
    HINSTANCE hInst = GetModuleHandleW(NULL);

    list = CreateWindowExW(0, L"LISTBOX", NULL, WS_POPUP | WS_VISIBLE | LBS_NOINTEGRALHEIGHT, 0, 0, 100, 100, NULL, NULL, hInst, NULL);
    combo = CreateWindowExW(0, L"COMBOBOX", NULL, WS_POPUP | WS_VISIBLE | CBS_DROPDOWNLIST, 0, 0, 100, 100, NULL, NULL, hInst, NULL);
    simple = CreateWindowExW(0, L"COMBOBOX", NULL, WS_POPUP | WS_VISIBLE | CBS_SIMPLE, 0, 0, 100, 100, NULL, NULL, hInst, NULL);
    CHECK(list && combo && simple);

    CHECK(GetListBoxInfo(list) != 0);

    memset(&cbi, 0, sizeof(cbi));
    cbi.cbSize = sizeof(cbi);
    CHECK(GetComboBoxInfo(combo, &cbi));
    CHECK(cbi.hwndCombo == combo && cbi.hwndList != NULL);

    memset(&cbi, 0, sizeof(cbi));
    cbi.cbSize = sizeof(cbi);
    CHECK(GetComboBoxInfo(simple, &cbi));
    CHECK(cbi.hwndCombo == simple && cbi.hwndList != NULL && cbi.hwndItem != NULL);

    DestroyWindow(list);
    DestroyWindow(combo);
    DestroyWindow(simple);
    return ROW_PASS;
}

static const USERMEMORY_ROW g_Rows[] =
{
    { "class_menu_name_w", RowClassMenuNameW },
    { "class_menu_name_a", RowClassMenuNameA },
    { "menu_info", RowMenuInfo },
    { "atom_names", RowAtomNames },
    { "control_info_b", RowControlInfoB },
};

USERMEMORY_MAIN(ProbeFollowupsB)
