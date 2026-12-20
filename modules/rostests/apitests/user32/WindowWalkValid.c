/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:         Walks over windows that call window procedures: creating a child under a live parent,
 *                  arranging icons, destroying a window that has owned windows and children, and the end-session
 *                  query sent to a window and its children
 * COPYRIGHT:       Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Only valid sequences: no window is destroyed by a procedure that runs inside one of the walks.
 */

#include "precomp.h"

#ifndef WM_CLIENTSHUTDOWN
#define WM_CLIENTSHUTDOWN 0x3B
#endif
#define TEST_MCS_QUERYENDSESSION 2
#define TEST_MCSR_GOODFORSHUTDOWN 1

static const WCHAR g_class[] = L"WindowWalkValid";
static int g_destroy, g_ncdestroy, g_query;

static LRESULT CALLBACK WalkProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_DESTROY:
            g_destroy++;
            break;
        case WM_NCDESTROY:
            g_ncdestroy++;
            break;
        case WM_QUERYENDSESSION:
            g_query++;
            return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND Make(DWORD ex, DWORD style, int x, int y, int w, int h, HWND parent)
{
    return CreateWindowExW(ex, g_class, L"", style, x, y, w, h, parent, NULL, GetModuleHandleW(NULL), NULL);
}

static void Pump(void)
{
    MSG Msg;

    while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&Msg);
}

static void TestCreateUnderParent(void)
{
    HWND top, c1, c2, c3;

    top = Make(0, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 400, 300, NULL);
    ok(top != NULL, "top-level window not created\n");
    if (!top)
        return;
    c1 = Make(0, WS_CHILD | WS_VISIBLE, 0, 0, 50, 50, top);
    c2 = Make(0, WS_CHILD | WS_VISIBLE, 60, 0, 50, 50, top);
    c3 = Make(0, WS_CHILD | WS_VISIBLE, 0, 0, 20, 20, c1);
    ok(c1 && c2 && c3, "children not created\n");
    ok(GetParent(c1) == top, "parent of the first child is %p, expected %p\n", GetParent(c1), top);
    ok(GetParent(c2) == top, "parent of the second child is %p, expected %p\n", GetParent(c2), top);
    ok(GetParent(c3) == c1, "parent of the grandchild is %p, expected %p\n", GetParent(c3), c1);
    /* a child that is created later is at the bottom of its siblings */
    ok(GetWindow(top, GW_CHILD) == c1, "first child is %p, expected %p\n", GetWindow(top, GW_CHILD), c1);
    ok(GetWindow(c1, GW_HWNDNEXT) == c2, "next sibling is %p, expected %p\n", GetWindow(c1, GW_HWNDNEXT), c2);
    ok(GetWindow(c2, GW_HWNDNEXT) == NULL, "second child has a next sibling\n");
    DestroyWindow(top);
    ok(!IsWindow(c1) && !IsWindow(c2) && !IsWindow(c3), "children outlived their parent\n");
}

static void TestArrangeIcons(void)
{
    HWND top, c[4];
    RECT rc[4];
    int i, h;

    top = Make(0, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 600, 400, NULL);
    ok(top != NULL, "top-level window not created\n");
    if (!top)
        return;
    for (i = 0; i < 4; i++)
    {
        c[i] = Make(0, WS_CHILD | WS_VISIBLE | (i == 2 ? 0 : WS_MINIMIZE), 10 + i * 20, 10, 100, 80, top);
        ok(c[i] != NULL, "child %d not created\n", i);
    }
    h = ArrangeIconicWindows(top);
    trace("ArrangeIconicWindows returned %d\n", h);
    for (i = 0; i < 4; i++)
        if (c[i])
            GetWindowRect(c[i], &rc[i]);
    /* the three minimized children are on one row and apart; the normal one is not moved */
    ok(rc[0].top == rc[1].top && rc[1].top == rc[3].top, "icons are not on one row: %ld %ld %ld\n", rc[0].top, rc[1].top, rc[3].top);
    ok(rc[0].left != rc[1].left && rc[1].left != rc[3].left && rc[0].left != rc[3].left, "icons overlap\n");
    ok(rc[2].right - rc[2].left == 100 && rc[2].bottom - rc[2].top == 80, "the normal child changed size\n");
    for (i = 0; i < 4; i++)
        if (c[i])
            trace("child %d is %s: %ld,%ld\n", i, i == 2 ? "normal" : "icon", rc[i].left - rc[0].left, rc[i].top - rc[0].top);
    Pump();
    DestroyWindow(top);
}

static void TestDestroyWithOwned(void)
{
    HWND owner, o1, o2, ch;

    owner = Make(0, WS_OVERLAPPEDWINDOW, 100, 100, 300, 200, NULL);
    o1 = Make(0, WS_POPUP, 120, 120, 100, 100, owner);
    o2 = Make(0, WS_POPUP, 140, 140, 100, 100, owner);
    ch = Make(0, WS_CHILD, 0, 0, 20, 20, owner);
    ok(owner && o1 && o2 && ch, "windows not created\n");
    ok(GetWindow(o1, GW_OWNER) == owner && GetWindow(o2, GW_OWNER) == owner, "owner not set\n");
    g_destroy = g_ncdestroy = 0;
    DestroyWindow(owner);
    ok(!IsWindow(owner) && !IsWindow(o1) && !IsWindow(o2) && !IsWindow(ch), "a window of the group is left\n");
    ok(g_destroy == 4, "WM_DESTROY was received %d times, expected 4\n", g_destroy);
    ok(g_ncdestroy == 4, "WM_NCDESTROY was received %d times, expected 4\n", g_ncdestroy);
}

static void TestEndSessionQuery(void)
{
    HWND top, c1, c2;
    LRESULT r;

    top = Make(0, WS_OVERLAPPEDWINDOW, 100, 100, 300, 200, NULL);
    c1 = Make(0, WS_CHILD, 0, 0, 20, 20, top);
    c2 = Make(0, WS_CHILD, 30, 0, 20, 20, top);
    ok(top && c1 && c2, "windows not created\n");
    g_query = 0;
    /* a query only: no session is ended, the windows only answer the question */
    r = SendMessageW(top, WM_CLIENTSHUTDOWN, TEST_MCS_QUERYENDSESSION, 0);
    ok(r == TEST_MCSR_GOODFORSHUTDOWN, "the query was answered with %Id\n", r);
    ok(g_query == 3, "WM_QUERYENDSESSION was received %d times, expected 3 (two children and the window)\n", g_query);
    ok(IsWindow(top) && IsWindow(c1) && IsWindow(c2), "a window was destroyed by the query\n");
    DestroyWindow(top);
}

START_TEST(WindowWalkValid)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = WalkProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = g_class;
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed\n");

    TestCreateUnderParent();
    TestArrangeIcons();
    TestDestroyWithOwned();
    TestEndSessionQuery();

    UnregisterClassW(g_class, GetModuleHandleW(NULL));
}
