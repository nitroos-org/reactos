/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:         HiliteMenuItem by command on a menu bar: an id the menu does not have hilites nothing, an id inside a
 *                  popup hilites the bar item that holds the popup, unhiliting leaves no item hilited
 * COPYRIGHT:       Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected states are the ones Windows 10 (19045) shows for this sequence, 32 and 64 bit.
 */

#include "precomp.h"

static const WCHAR g_Class[] = L"HiliteMenuItemCommandClass";

static void Pump(void)
{
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
}

/* Expected: bit n set = bar item at position n hilited; bit 4 = first popup item, bit 5 = second popup item */
static void Check(int Line, const char *Case, HMENU hBar, HMENU hSub, UINT Expected)
{
    UINT State = 0, i;

    for (i = 0; i < 4; i++)
        if (GetMenuState(hBar, i, MF_BYPOSITION) & MF_HILITE)
            State |= 1 << i;
    for (i = 0; i < 2; i++)
        if (GetMenuState(hSub, i, MF_BYPOSITION) & MF_HILITE)
            State |= 1 << (4 + i);
    ok_(__FILE__, Line)(State == Expected, "%s: hilited items 0x%02x, expected 0x%02x\n", Case, State, Expected);
}

static void Hilite(int Line, const char *Case, HWND hwnd, HMENU hBar, HMENU hSub, UINT Item, UINT Flags, UINT Expected)
{
    BOOL Ret;

    SetLastError(0xdeadbeef);
    Ret = HiliteMenuItem(hwnd, hBar, Item, Flags);
    ok_(__FILE__, Line)(Ret == TRUE, "%s: HiliteMenuItem returned %d, error %lu\n", Case, Ret, GetLastError());
    Pump();
    Check(Line, Case, hBar, hSub, Expected);
}

static void ClearAll(HWND hwnd, HMENU hBar)
{
    UINT i;

    for (i = 0; i < 4; i++)
        HiliteMenuItem(hwnd, hBar, i, MF_BYPOSITION | MF_UNHILITE);
    Pump();
}

START_TEST(HiliteMenuItemCommand)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    HMENU hBar, hSub;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = g_Class;
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    hwnd = CreateWindowExW(0, g_Class, L"menu", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 10, 10, 300, 200,
                           NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd)
        return;

    hSub = CreatePopupMenu();
    AppendMenuW(hSub, MF_STRING, 600, L"S600");
    AppendMenuW(hSub, MF_STRING, 601, L"S601");
    hBar = CreateMenu();
    AppendMenuW(hBar, MF_STRING, 1, L"Id1");
    AppendMenuW(hBar, MF_STRING, 500, L"Id500");
    AppendMenuW(hBar, MF_STRING, 2, L"Id2");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hSub, L"Sub");
    SetMenu(hwnd, hBar);
    DrawMenuBar(hwnd);
    Pump();
    Check(__LINE__, "start", hBar, hSub, 0);

    Hilite(__LINE__, "500 by command", hwnd, hBar, hSub, 500, MF_BYCOMMAND | MF_HILITE, 0x02);
    Hilite(__LINE__, "500 unhilited by command", hwnd, hBar, hSub, 500, MF_BYCOMMAND | MF_UNHILITE, 0);
    ClearAll(hwnd, hBar);
    Hilite(__LINE__, "1 by command", hwnd, hBar, hSub, 1, MF_BYCOMMAND | MF_HILITE, 0x01);
    ClearAll(hwnd, hBar);
    Hilite(__LINE__, "2 by command", hwnd, hBar, hSub, 2, MF_BYCOMMAND | MF_HILITE, 0x04);
    ClearAll(hwnd, hBar);
    Hilite(__LINE__, "absent 777 by command", hwnd, hBar, hSub, 777, MF_BYCOMMAND | MF_HILITE, 0);
    ClearAll(hwnd, hBar);
    Hilite(__LINE__, "601 in the popup by command", hwnd, hBar, hSub, 601, MF_BYCOMMAND | MF_HILITE, 0x08);
    ClearAll(hwnd, hBar);
    Hilite(__LINE__, "position 1", hwnd, hBar, hSub, 1, MF_BYPOSITION | MF_HILITE, 0x02);
    ClearAll(hwnd, hBar);
    Check(__LINE__, "end", hBar, hSub, 0);

    DestroyWindow(hwnd);
    Pump();
    UnregisterClassW(g_Class, GetModuleHandleW(NULL));
}
