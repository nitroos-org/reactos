/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which children ScrollWindowEx with SW_SCROLLCHILDREN moves, and what it tells them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The children that prcScroll touches are moved, the others stay; prcClip does not matter. WM_MOVE has the place in the
 * client area of the parent.
 *
 * The checks of pixels on the screen are our own contract, they were not measured on Windows: a moved child shows its
 * own color, and the place it has left shows the parent.
 */

#include "precomp.h"

#define PARENT_COLOR RGB(0, 160, 0)

#define A_MOVES 1
#define B_MOVES 2
#define C_MOVES 4
#define ALL_MOVE (A_MOVES | B_MOVES | C_MOVES)

/* The count, or the place, of WM_MOVE is not looked at: Windows sends some of them to a child that stays, or to none */
#define ANY_COUNT (-1)

typedef struct
{
    PCSTR pszWhat;
    INT dx, dy;
    const RECT *prcScroll, *prcClip;
    UINT Moves;     /* the children that move */
    INT cMove;      /* the WM_MOVE messages */
    BOOL bPlace;    /* look at the place in the last WM_MOVE */
    BOOL bPixels;   /* prcScroll and prcClip have the moved children in them as a whole: nothing old may be left */
} SCROLL_CASE;

/* A is from 60 to 140, B from 180 to 240, C from 320 to 360, all from 50 to 170 */
static const INT g_Top[3] = { 60, 180, 320 }, g_Height[3] = { 80, 60, 40 };
static const COLORREF g_Color[3] = { RGB(200, 0, 0), RGB(0, 0, 200), RGB(200, 200, 0) };
static HWND g_hParent, g_hChild[3], g_hInner;
static UINT g_cMove, g_cPos;
static LPARAM g_lMove;

static LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    COLORREF Color = PARENT_COLOR;
    UINT i;

    switch (uMsg)
    {
        case WM_ERASEBKGND:
            return 1;
        case WM_MOVE:
            g_cMove++;
            g_lMove = lParam;
            break;
        case WM_WINDOWPOSCHANGING:
        case WM_WINDOWPOSCHANGED:
            g_cPos++;
            break;
        case WM_PAINT:
            for (i = 0; i < _countof(g_hChild); i++)
            {
                if (hWnd == g_hChild[i] || (i == 0 && hWnd == g_hInner))
                    Color = g_Color[i];
            }
            BeginPaint(hWnd, &ps);
            SetBkColor(ps.hdc, Color);
            ExtTextOutW(ps.hdc, 0, 0, ETO_OPAQUE, &ps.rcPaint, NULL, 0, NULL);
            EndPaint(hWnd, &ps);
            return 0;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static VOID Pump(VOID)
{
    MSG Msg;

    while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&Msg);
}

static HWND Create(HWND hParent, DWORD ExStyle, INT x, INT y, INT cx, INT cy)
{
    HWND hWnd = CreateWindowExW(ExStyle, L"ScrollChildrenInRect", NULL, WS_VISIBLE | (hParent ? WS_CHILD : WS_POPUP),
                                x, y, cx, cy, hParent, NULL, NULL, NULL);

    ok(hWnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    return hWnd;
}

static VOID CheckPixel(PCSTR pszWhat, PCSTR pszWhere, UINT i, const RECT *prc, COLORREF Expected)
{
    HDC hDC = GetDC(NULL);
    COLORREF Color = GetPixel(hDC, (prc->left + prc->right) / 2, (prc->top + prc->bottom) / 2);

    ReleaseDC(NULL, hDC);
    ok(Color == Expected, "%s: %c, the pixel at its %s place is %06lx, expected %06lx\n", pszWhat, 'A' + i, pszWhere,
       Color, Expected);
}

static VOID TestScroll(const SCROLL_CASE *pCase)
{
    INT i, j;
    RECT rcOld[3], rcNew[3], rcInner, rcInnerNew, rcCommon;
    BOOL bCovered;

    g_hParent = Create(NULL, WS_EX_TOPMOST | WS_EX_TOOLWINDOW, 100, 100, 400, 400);
    for (i = 0; i < _countof(g_hChild); i++)
        g_hChild[i] = Create(g_hParent, 0, 50, g_Top[i], 120, g_Height[i]);
    g_hInner = Create(g_hChild[0], 0, 10, 10, 60, 40);
    RedrawWindow(g_hParent, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Pump();

    for (i = 0; i < _countof(g_hChild); i++)
        GetWindowRect(g_hChild[i], &rcOld[i]);
    GetWindowRect(g_hInner, &rcInner);
    g_cMove = g_cPos = 0;
    g_lMove = 0;
    ok(ScrollWindowEx(g_hParent, pCase->dx, pCase->dy, pCase->prcScroll, pCase->prcClip, NULL, NULL,
                      SW_SCROLLCHILDREN | SW_INVALIDATE) != ERROR, "%s: ScrollWindowEx failed\n", pCase->pszWhat);

    for (i = 0; i < _countof(g_hChild); i++)
    {
        BOOL bMoves = (pCase->Moves >> i) & 1;

        GetWindowRect(g_hChild[i], &rcNew[i]);
        ok(rcNew[i].left - rcOld[i].left == (bMoves ? pCase->dx : 0) && rcNew[i].top - rcOld[i].top == (bMoves ? pCase->dy : 0),
           "%s: %c went by %ld,%ld\n", pCase->pszWhat, 'A' + i, rcNew[i].left - rcOld[i].left, rcNew[i].top - rcOld[i].top);
    }
    GetWindowRect(g_hInner, &rcInnerNew);
    ok(rcInnerNew.left - rcInner.left == rcNew[0].left - rcOld[0].left &&
       rcInnerNew.top - rcInner.top == rcNew[0].top - rcOld[0].top, "%s: the window in A went by %ld,%ld\n",
       pCase->pszWhat, rcInnerNew.left - rcInner.left, rcInnerNew.top - rcInner.top);

    ok(g_cPos == 0, "%s: %u WM_WINDOWPOSCHANGING and WM_WINDOWPOSCHANGED\n", pCase->pszWhat, g_cPos);
    if (pCase->cMove != ANY_COUNT)
        ok(g_cMove == (UINT)pCase->cMove, "%s: %u WM_MOVE, expected %d\n", pCase->pszWhat, g_cMove, pCase->cMove);
    if (pCase->bPlace)
    {
        /* The last child that moves */
        for (i = 2; !((pCase->Moves >> i) & 1); i--)
            ;
        ok((SHORT)LOWORD(g_lMove) == 50 + pCase->dx && (SHORT)HIWORD(g_lMove) == g_Top[i] + pCase->dy,
           "%s: the last WM_MOVE has %d,%d, expected %d,%d\n", pCase->pszWhat, (SHORT)LOWORD(g_lMove),
           (SHORT)HIWORD(g_lMove), 50 + pCase->dx, g_Top[i] + pCase->dy);
    }

    if (pCase->bPixels)
    {
        Pump();
        for (i = 0; i < _countof(g_hChild); i++)
        {
            GetWindowRect(g_hChild[i], &rcNew[i]);
            CheckPixel(pCase->pszWhat, "new", i, &rcNew[i], g_Color[i]);

            /* What the children have left shows the parent */
            SubtractRect(&rcOld[i], &rcOld[i], &rcNew[i]);
            bCovered = EqualRect(&rcOld[i], &rcNew[i]) || IsRectEmpty(&rcOld[i]);
            for (j = 0; j < _countof(g_hChild); j++)
            {
                GetWindowRect(g_hChild[j], &rcNew[j]);
                bCovered |= IntersectRect(&rcCommon, &rcOld[i], &rcNew[j]);
            }
            if (!bCovered)
                CheckPixel(pCase->pszWhat, "old", i, &rcOld[i], PARENT_COLOR);
        }
    }
    DestroyWindow(g_hParent);
}

START_TEST(ScrollChildrenInRect)
{
    static const RECT rcMissC = { 0, 0, 400, 300 }, rcHalfB = { 0, 0, 400, 210 }, rcTouchB = { 0, 0, 400, 180 };
    static const RECT rcOnlyC = { 0, 310, 400, 400 };
    static const SCROLL_CASE Cases[] =
    {
        { "All", 0, -50, NULL, NULL, ALL_MOVE, 3, TRUE, TRUE },
        { "Without C", 0, -50, &rcMissC, NULL, A_MOVES | B_MOVES, 2, TRUE, TRUE },
        { "Half of B", 0, -50, &rcHalfB, NULL, A_MOVES | B_MOVES, ANY_COUNT, FALSE, FALSE },
        { "Up to the edge of B", 0, -50, &rcTouchB, NULL, A_MOVES, 1, TRUE, TRUE },
        { "Only C", 0, 20, &rcOnlyC, NULL, C_MOVES, 1, FALSE, TRUE },
        { "The clip rectangle without C", 0, -50, NULL, &rcMissC, ALL_MOVE, 3, TRUE, FALSE },
        { "Both rectangles without C", 0, -50, &rcMissC, &rcMissC, A_MOVES | B_MOVES, 2, TRUE, TRUE },
    };
    WNDCLASSW wc = { 0 };
    UINT i;

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"ScrollChildrenInRect";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    for (i = 0; i < _countof(Cases); i++)
        TestScroll(&Cases[i]);
}
