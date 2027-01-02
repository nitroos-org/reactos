/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for GetUpdateRgn and GetUpdateRect of a window that is destroyed while it is erased for them
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define WM_DESTROYCHILD (WM_APP + 1)

typedef enum
{
    DESTROY_NOTHING,
    DESTROY_SELF,       /* the window destroys itself */
    DESTROY_BY_PARENT,  /* the parent destroys the child that asks for it */
    DESTROY_PARENT      /* the child destroys its parent, and goes with it */
} DESTROY_HOW;

static DESTROY_HOW g_How;
static UINT g_uMsgAt;       /* the message in which the window is destroyed */
static HWND g_hWatch;       /* the window asked for its update region */
static UINT g_cErase, g_cDestroy;

static LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (hWnd == g_hWatch)
    {
        if (uMsg == WM_ERASEBKGND)
            g_cErase++;
        if (uMsg == WM_DESTROY)
            g_cDestroy++;

        if (uMsg == g_uMsgAt)
        {
            switch (g_How)
            {
                case DESTROY_SELF:
                    DestroyWindow(hWnd);
                    return 1;
                case DESTROY_BY_PARENT:
                    SendMessageW(GetParent(hWnd), WM_DESTROYCHILD, 0, (LPARAM)hWnd);
                    return 1;
                case DESTROY_PARENT:
                    DestroyWindow(GetParent(hWnd));
                    return 1;
                case DESTROY_NOTHING:
                    break;
            }
        }
    }

    if (uMsg == WM_DESTROYCHILD)
        return DestroyWindow((HWND)lParam);

    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static void Test_One(const char *Name, BOOL bChild, DESTROY_HOW How, UINT uMsgAt, BOOL bRect)
{
    HWND hTop, hWnd;
    HRGN hRgn;
    RECT rc;
    INT Type;
    BOOL Ret, bGone = (How != DESTROY_NOTHING);

    g_How = DESTROY_NOTHING;
    g_hWatch = NULL;
    hTop = CreateWindowExW(WS_EX_TOPMOST, L"GetUpdateRgnDestroy", L"", WS_POPUP | WS_CAPTION | WS_VISIBLE,
                           50, 50, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hTop != NULL, "%s: no window, error %lu\n", Name, GetLastError());
    hWnd = hTop;
    if (bChild)
    {
        hWnd = CreateWindowExW(0, L"GetUpdateRgnDestroy", L"", WS_CHILD | WS_BORDER | WS_VISIBLE,
                               10, 10, 100, 80, hTop, NULL, GetModuleHandleW(NULL), NULL);
        ok(hWnd != NULL, "%s: no child, error %lu\n", Name, GetLastError());
    }
    hRgn = CreateRectRgn(1, 2, 3, 4);
    if (!hTop || !hWnd || !hRgn)
    {
        skip("%s: nothing to test with\n", Name);
        if (hRgn) DeleteObject(hRgn);
        if (hTop) DestroyWindow(hTop);
        return;
    }

    UpdateWindow(hTop);
    RedrawWindow(hTop, NULL, NULL, RDW_VALIDATE | RDW_ALLCHILDREN);
    RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME);

    g_cErase = g_cDestroy = 0;
    g_hWatch = hWnd;
    g_uMsgAt = uMsgAt;
    g_How = How;

    if (bRect)
    {
        SetRect(&rc, 1, 2, 3, 4);
        Ret = GetUpdateRect(hWnd, &rc, TRUE);
        if (bGone)
        {
            ok(Ret == FALSE, "%s: GetUpdateRect returned %d\n", Name, Ret);
            ok(rc.left == 0 && rc.top == 0 && rc.right == 0 && rc.bottom == 0,
               "%s: rectangle %s\n", Name, wine_dbgstr_rect(&rc));
        }
        else
        {
            ok(Ret == TRUE, "%s: GetUpdateRect returned %d\n", Name, Ret);
            ok(!IsRectEmpty(&rc), "%s: rectangle %s\n", Name, wine_dbgstr_rect(&rc));
        }
    }
    else
    {
        Type = GetUpdateRgn(hWnd, hRgn, TRUE);
        if (bGone)
        {
            ok(Type == NULLREGION, "%s: GetUpdateRgn returned %d\n", Name, Type);
            Type = GetRgnBox(hRgn, &rc);
            ok(Type == NULLREGION, "%s: the region is of type %d, %s\n", Name, Type, wine_dbgstr_rect(&rc));
        }
        else
        {
            ok(Type == SIMPLEREGION, "%s: GetUpdateRgn returned %d\n", Name, Type);
            Type = GetRgnBox(hRgn, &rc);
            ok(Type == SIMPLEREGION, "%s: the region is of type %d, %s\n", Name, Type, wine_dbgstr_rect(&rc));
        }
    }

    g_How = DESTROY_NOTHING;
    g_hWatch = NULL;
    ok(g_cErase == (bGone && uMsgAt == WM_NCPAINT ? 0 : 1), "%s: %u WM_ERASEBKGND\n", Name, g_cErase);
    ok(g_cDestroy == (bGone ? 1 : 0), "%s: %u WM_DESTROY\n", Name, g_cDestroy);
    ok(IsWindow(hWnd) == !bGone, "%s: IsWindow is %d\n", Name, IsWindow(hWnd));
    ok(IsWindow(hTop) == !(How == DESTROY_PARENT || (!bChild && bGone)), "%s: IsWindow of the parent is %d\n",
       Name, IsWindow(hTop));

    DeleteObject(hRgn);
    if (IsWindow(hTop))
        DestroyWindow(hTop);
}

START_TEST(GetUpdateRgnDestroy)
{
    WNDCLASSW wc = { 0 };
    INT i;

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"GetUpdateRgnDestroy";
    if (!RegisterClassW(&wc))
    {
        ok(FALSE, "RegisterClassW failed, error %lu\n", GetLastError());
        return;
    }

    for (i = 0; i < 2; i++)
    {
        BOOL bRect = (i == 1);

        Test_One(bRect ? "rect, stays" : "rgn, stays", FALSE, DESTROY_NOTHING, 0, bRect);
        Test_One(bRect ? "rect, child stays" : "rgn, child stays", TRUE, DESTROY_NOTHING, 0, bRect);
        Test_One(bRect ? "rect, self in erase" : "rgn, self in erase", FALSE, DESTROY_SELF, WM_ERASEBKGND, bRect);
        Test_One(bRect ? "rect, self in ncpaint" : "rgn, self in ncpaint", FALSE, DESTROY_SELF, WM_NCPAINT, bRect);
        Test_One(bRect ? "rect, child by parent in erase" : "rgn, child by parent in erase",
                 TRUE, DESTROY_BY_PARENT, WM_ERASEBKGND, bRect);
        Test_One(bRect ? "rect, child by parent in ncpaint" : "rgn, child by parent in ncpaint",
                 TRUE, DESTROY_BY_PARENT, WM_NCPAINT, bRect);
        Test_One(bRect ? "rect, child with parent in erase" : "rgn, child with parent in erase",
                 TRUE, DESTROY_PARENT, WM_ERASEBKGND, bRect);
    }

    UnregisterClassW(L"GetUpdateRgnDestroy", GetModuleHandleW(NULL));
}
