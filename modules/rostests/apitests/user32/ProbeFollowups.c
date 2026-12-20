/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls with valid arguments of the window manager that take memory of the caller: class names,
 *              menu item texts, the control info calls, display devices and two system parameters
 *
 * One child process per row (see usermemoryrow.h). The checks are what a valid caller gets back.
 */

#include "precomp.h"
#include "../include/usermemoryrow.h"
#define CHECK UM_CHECK
#define ROW_PASS UM_ROW_PASS

static int RowClassName(void)
{
    WCHAR buf[64];
    char bufA[64];
    HWND hwnd = CreateWindowExW(0, L"BUTTON", L"x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);

    CHECK(hwnd != NULL);
    memset(buf, 0xCC, sizeof(buf));
    CHECK(GetClassNameW(hwnd, buf, ARRAYSIZE(buf)) == 6);
    CHECK(!_wcsicmp(buf, L"BUTTON"));
    CHECK(GetClassNameA(hwnd, bufA, sizeof(bufA)) == 6);
    CHECK(!_stricmp(bufA, "BUTTON"));
    memset(buf, 0xCC, sizeof(buf));
    CHECK(GetClassNameW(hwnd, buf, 4) == 3);
    CHECK(!_wcsnicmp(buf, L"BUT", 4));
    CHECK(RealGetWindowClassW(hwnd, buf, ARRAYSIZE(buf)) == 6);
    CHECK(!_wcsicmp(buf, L"BUTTON"));
    DestroyWindow(hwnd);
    return ROW_PASS;
}

static int CheckText(HMENU hMenu, UINT id, const WCHAR *expect, int len)
{
    WCHAR out[400];
    MENUITEMINFOW mii = { sizeof(mii) };

    memset(out, 0xCC, sizeof(out));
    if (GetMenuStringW(hMenu, id, out, ARRAYSIZE(out), MF_BYCOMMAND) != len) return __LINE__;
    if (wcscmp(out, expect)) return __LINE__;
    mii.fMask = MIIM_STRING;
    mii.dwTypeData = out;
    mii.cch = ARRAYSIZE(out);
    if (!GetMenuItemInfoW(hMenu, id, FALSE, &mii) || mii.cch != (UINT)len || wcscmp(out, expect)) return __LINE__;
    return 0;
}

static int RowMenuText(void)
{
    static const int lens[] = { 0, 1, 300 };
    WCHAR text[301];
    MENUITEMINFOW mii;
    HMENU hMenu = CreateMenu();
    int i;

    CHECK(hMenu != NULL);
    for (i = 0; i < 300; i++) text[i] = L'a' + (i % 26);

    for (i = 0; i < 3; i++)
    {
        int len = lens[i];

        text[len] = 0;
        memset(&mii, 0, sizeof(mii));
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_ID | MIIM_STRING;
        mii.wID = 100 + i;
        mii.dwTypeData = text;
        mii.cch = len;
        CHECK(InsertMenuItemW(hMenu, i, TRUE, &mii));
        CHECK(CheckText(hMenu, 100 + i, text, len) == 0);
        text[len] = L'a' + (len % 26);

        /* set another text on the same item */
        memset(&mii, 0, sizeof(mii));
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_STRING;
        mii.dwTypeData = (WCHAR *)L"changed";
        mii.cch = 7;
        CHECK(SetMenuItemInfoW(hMenu, 100 + i, FALSE, &mii));
        CHECK(CheckText(hMenu, 100 + i, L"changed", 7) == 0);
    }

    /* ANSI */
    CHECK(InsertMenuA(hMenu, 10, MF_BYPOSITION | MF_STRING, 200, "ansi text"));
    CHECK(CheckText(hMenu, 200, L"ansi text", 9) == 0);

    /* a bitmap item and an owner draw item keep their kind */
    {
        HBITMAP hbm = CreateBitmap(4, 4, 1, 1, NULL);
        CHECK(hbm != NULL);
        memset(&mii, 0, sizeof(mii));
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_ID | MIIM_BITMAP;
        mii.wID = 300;
        mii.hbmpItem = hbm;
        CHECK(InsertMenuItemW(hMenu, 11, TRUE, &mii));
        memset(&mii, 0, sizeof(mii));
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_ID | MIIM_FTYPE | MIIM_BITMAP;
        CHECK(GetMenuItemInfoW(hMenu, 300, FALSE, &mii));
        CHECK(mii.hbmpItem == hbm);

        memset(&mii, 0, sizeof(mii));
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_ID | MIIM_FTYPE | MIIM_DATA;
        mii.fType = MFT_OWNERDRAW;
        mii.wID = 301;
        mii.dwItemData = 0x1234;
        CHECK(InsertMenuItemW(hMenu, 12, TRUE, &mii));
        memset(&mii, 0, sizeof(mii));
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_FTYPE | MIIM_DATA;
        CHECK(GetMenuItemInfoW(hMenu, 301, FALSE, &mii));
        CHECK((mii.fType & MFT_OWNERDRAW) && mii.dwItemData == 0x1234);
    }
    DestroyMenu(hMenu);
    return ROW_PASS;
}

static int RowSpiBool(void)
{
    UINT act[2] = { SPI_GETWINARRANGING, SPI_GETDOCKMOVING };
    int i;

    for (i = 0; i < 2; i++)
    {
        BOOL a = 0x55555555, b = 0x55555555;

        CHECK(SystemParametersInfoW(act[i], 0, &a, 0));
        CHECK(a == TRUE || a == FALSE);
        CHECK(SystemParametersInfoW(act[i], 0, &b, 0));
        CHECK(a == b);
    }
    return ROW_PASS;
}

static int RowDisplayDevices(void)
{
    DISPLAY_DEVICEW dd;
    DWORD n = 0;

    memset(&dd, 0xCC, sizeof(dd));
    dd.cb = sizeof(dd);
    CHECK(EnumDisplayDevicesW(NULL, 0, &dd, 0));
    CHECK(dd.cb == sizeof(dd));
    CHECK(dd.DeviceName[0] != 0);
    while (EnumDisplayDevicesW(NULL, n, &dd, 0))
    {
        CHECK(dd.cb == sizeof(dd));
        dd.cb = sizeof(dd);
        n++;
        CHECK(n < 64);
    }
    CHECK(n >= 1);
    dd.cb = sizeof(dd);
    CHECK(EnumDisplayDevicesW(NULL, 0, &dd, 0));
    return ROW_PASS;
}

static int RowControlInfo(void)
{
    HWND list, combo;
    COMBOBOXINFO cbi;

    list = CreateWindowExW(0, L"LISTBOX", NULL, WS_POPUP | WS_VISIBLE, 0, 0, 100, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    combo = CreateWindowExW(0, L"COMBOBOX", NULL, WS_POPUP | WS_VISIBLE | CBS_DROPDOWN, 0, 0, 100, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    CHECK(list && combo);

    CHECK(GetListBoxInfo(list) != 0);

    memset(&cbi, 0, sizeof(cbi));
    cbi.cbSize = sizeof(cbi);
    CHECK(GetComboBoxInfo(combo, &cbi));
    CHECK(cbi.hwndCombo == combo);
    CHECK(cbi.hwndList != NULL);
    CHECK(!IsRectEmpty(&cbi.rcButton));

    DestroyWindow(list);
    DestroyWindow(combo);
    return ROW_PASS;
}

static const USERMEMORY_ROW g_Rows[] =
{
    { "class_name", RowClassName },
    { "menu_text", RowMenuText },
    { "spi_bool", RowSpiBool },
    { "display_devices", RowDisplayDevices },
    { "control_info", RowControlInfo },
};

USERMEMORY_MAIN(ProbeFollowups)
