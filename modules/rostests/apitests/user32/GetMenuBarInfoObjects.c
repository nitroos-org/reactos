/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     GetMenuBarInfo for the menu bar and the system menu, also of a window that was minimized when it was
 *              created and has no system menu object yet (asking for it creates it)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The values were measured on Windows 10. The geometry depends on the theme, so the rows check relations.
 */

#include "precomp.h"

#define NO_ERROR_SET 0xdeadbeef

static LRESULT CALLBACK host_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND make_window(DWORD style, HMENU menu, HWND parent)
{
    return CreateWindowExW(0, L"GetMenuBarInfoHost", L"t", style, 40, 40, 400, 300, parent, menu,
                           GetModuleHandleW(NULL), NULL);
}

static HMENU make_menu(void)
{
    HMENU menu = CreateMenu();

    AppendMenuW(menu, MF_STRING, 1, L"&File");
    AppendMenuW(menu, MF_STRING, 2, L"&Edit");
    return menu;
}

/* the call fails; err is the last error it sets, or NO_ERROR_SET when it leaves the last error alone */
static void check_fails(const char *what, HWND hwnd, LONG obj, LONG item, DWORD err)
{
    MENUBARINFO mbi = { sizeof(mbi) };
    DWORD error;
    BOOL ret;

    SetLastError(NO_ERROR_SET);
    ret = GetMenuBarInfo(hwnd, obj, item, &mbi);
    error = GetLastError();
    ok(!ret, "%s: object %ld item %ld: GetMenuBarInfo succeeded\n", what, obj, item);
    ok(error == err, "%s: object %ld item %ld: error %lu, expected %lu\n", what, obj, item, error, err);
}

/* the call succeeds; the bar is a rectangle of the window (or empty), the menu is set, nothing has the focus */
/* BAR_ANY: the rectangle is not compared (the system menu bar is 22x22 at the top left on Windows, an empty rectangle here) */
enum { BAR_INSIDE, BAR_EMPTY, BAR_ANY };

static BOOL check_bar(const char *what, HWND hwnd, LONG obj, LONG item, int mode, RECT *bar)
{
    MENUBARINFO mbi;
    RECT wr;
    BOOL ret;

    memset(&mbi, 0xcc, sizeof(mbi));
    mbi.cbSize = sizeof(mbi);
    ret = GetMenuBarInfo(hwnd, obj, item, &mbi);
    ok(ret, "%s: object %ld item %ld: GetMenuBarInfo failed, error %lu\n", what, obj, item, GetLastError());
    if (!ret)
        return FALSE;
    GetWindowRect(hwnd, &wr);
    ok(mbi.hMenu != NULL, "%s: object %ld item %ld: no menu\n", what, obj, item);
    ok(mbi.hwndMenu == NULL, "%s: object %ld item %ld: hwndMenu %p\n", what, obj, item, mbi.hwndMenu);
    ok(!mbi.fBarFocused && !mbi.fFocused, "%s: object %ld item %ld: focus flags %d %d\n", what, obj, item,
       mbi.fBarFocused, mbi.fFocused);
    if (mode == BAR_EMPTY)
        ok(mbi.rcBar.right == mbi.rcBar.left && mbi.rcBar.bottom == mbi.rcBar.top,
           "%s: object %ld item %ld: bar %s is not empty\n", what, obj, item, wine_dbgstr_rect(&mbi.rcBar));
    else if (mode == BAR_INSIDE)
        ok(mbi.rcBar.left >= wr.left && mbi.rcBar.right <= wr.right && mbi.rcBar.top >= wr.top &&
           mbi.rcBar.bottom <= wr.bottom && mbi.rcBar.right > mbi.rcBar.left && mbi.rcBar.bottom > mbi.rcBar.top,
           "%s: object %ld item %ld: bar %s is not inside the window %s\n", what, obj, item,
           wine_dbgstr_rect(&mbi.rcBar), wine_dbgstr_rect(&wr));
    *bar = mbi.rcBar;
    return TRUE;
}

static void check_menu_window(const char *what, HWND hwnd, BOOL minimized)
{
    RECT bar, item1, item2, sys, sys1;

    /* the menu bar: the whole bar, then one item; the items follow each other */
    if (check_bar(what, hwnd, OBJID_MENU, 0, minimized ? BAR_EMPTY : BAR_INSIDE, &bar) && !minimized)
    {
        check_bar(what, hwnd, OBJID_MENU, 1, BAR_INSIDE, &item1);
        check_bar(what, hwnd, OBJID_MENU, 2, BAR_INSIDE, &item2);
        ok(item1.right == item2.left && item1.top == item2.top && item1.bottom == item2.bottom,
           "%s: menu items %s and %s do not follow each other\n", what, wine_dbgstr_rect(&item1), wine_dbgstr_rect(&item2));
        ok(item1.left >= bar.left && item2.right <= bar.right && item1.top >= bar.top && item1.bottom <= bar.bottom,
           "%s: menu items are not inside the bar %s\n", what, wine_dbgstr_rect(&bar));
    }
    else if (minimized)
    {
        check_bar(what, hwnd, OBJID_MENU, 1, BAR_EMPTY, &item1);
        check_bar(what, hwnd, OBJID_MENU, 2, BAR_EMPTY, &item2);
    }
    check_fails(what, hwnd, OBJID_MENU, 99, NO_ERROR_SET);

    /* the system menu: the item number does not matter */
    check_bar(what, hwnd, OBJID_SYSMENU, 0, BAR_ANY, &sys);
    check_bar(what, hwnd, OBJID_SYSMENU, 1, BAR_ANY, &sys1);
}

static void test_objects(void)
{
    static const LONG other[] = { OBJID_WINDOW, OBJID_TITLEBAR, OBJID_VSCROLL };
    MENUBARINFO mbi = { sizeof(mbi) };
    HWND top, child;
    HMENU menu;
    DWORD error;
    RECT rc;
    BOOL ret;
    int i;

    menu = make_menu();
    top = make_window(WS_OVERLAPPEDWINDOW | WS_VISIBLE, menu, NULL);
    check_menu_window("window with a menu", top, FALSE);
    check_fails("window with a menu", top, OBJID_CLIENT, 0, ERROR_INVALID_MENU_HANDLE);
    for (i = 0; i < ARRAY_SIZE(other); i++)
        check_fails("window with a menu", top, other[i], 0, NO_ERROR_SET);
    DestroyWindow(top);

    /* a window that is minimized when it is created has no system menu object yet: this call creates it */
    menu = make_menu();
    top = make_window(WS_OVERLAPPEDWINDOW | WS_MINIMIZE, menu, NULL);
    check_bar("minimized window", top, OBJID_SYSMENU, 0, BAR_ANY, &rc);
    check_menu_window("minimized window with a menu", top, TRUE);
    DestroyWindow(top);

    top = make_window(WS_OVERLAPPEDWINDOW | WS_MINIMIZE, NULL, NULL);
    check_bar("minimized window without a menu", top, OBJID_SYSMENU, 1, BAR_ANY, &rc);
    check_fails("minimized window without a menu", top, OBJID_MENU, 0, NO_ERROR_SET);
    DestroyWindow(top);

    /* no menu: the menu bar fails, the system menu is there; a hidden window is the same */
    top = make_window(WS_OVERLAPPEDWINDOW, NULL, NULL);
    check_fails("window without a menu", top, OBJID_MENU, 0, NO_ERROR_SET);
    check_fails("window without a menu", top, OBJID_MENU, 1, NO_ERROR_SET);
    check_bar("hidden window", top, OBJID_SYSMENU, 0, BAR_ANY, &rc);
    child = make_window(WS_CHILD | WS_VISIBLE | WS_CAPTION | WS_SYSMENU, NULL, top);
    check_fails("child window", child, OBJID_MENU, 0, NO_ERROR_SET);
    check_bar("child window", child, OBJID_SYSMENU, 0, BAR_ANY, &rc);
    DestroyWindow(child);
    DestroyWindow(top);

    /* no system menu: a popup window, a caption without WS_SYSMENU */
    top = make_window(WS_POPUP | WS_VISIBLE, NULL, NULL);
    check_fails("popup window", top, OBJID_SYSMENU, 0, NO_ERROR_SET);
    DestroyWindow(top);
    top = make_window(WS_OVERLAPPED | WS_CAPTION | WS_VISIBLE, NULL, NULL);
    check_fails("window without WS_SYSMENU", top, OBJID_SYSMENU, 0, NO_ERROR_SET);

    /* the arguments */
    mbi.cbSize = 0;
    SetLastError(NO_ERROR_SET);
    ret = GetMenuBarInfo(top, OBJID_SYSMENU, 0, &mbi);
    error = GetLastError();
    ok(!ret && error == ERROR_INVALID_PARAMETER, "cbSize 0: ret %d error %lu\n", ret, error);
    mbi.cbSize = sizeof(mbi) + 4;
    SetLastError(NO_ERROR_SET);
    ret = GetMenuBarInfo(top, OBJID_SYSMENU, 0, &mbi);
    error = GetLastError();
    ok(!ret && error == ERROR_INVALID_PARAMETER, "cbSize too large: ret %d error %lu\n", ret, error);
    mbi.cbSize = sizeof(mbi);
    SetLastError(NO_ERROR_SET);
    ret = GetMenuBarInfo((HWND)(ULONG_PTR)0x1234, OBJID_MENU, 0, &mbi);
    error = GetLastError();
    ok(!ret && error == ERROR_INVALID_WINDOW_HANDLE, "invalid window: ret %d error %lu\n", ret, error);
    SetLastError(NO_ERROR_SET);
    ret = GetMenuBarInfo(top, OBJID_MENU, 0, NULL);
    error = GetLastError();
    ok(!ret && error == ERROR_NOACCESS, "no buffer: ret %d error %lu\n", ret, error);
    DestroyWindow(top);
}

START_TEST(GetMenuBarInfoObjects)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = host_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"GetMenuBarInfoHost";
    RegisterClassW(&wc);
    test_objects();
}
