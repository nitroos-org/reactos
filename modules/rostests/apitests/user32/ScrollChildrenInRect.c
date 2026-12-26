/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which children ScrollWindowEx with SW_SCROLLCHILDREN moves, and what it tells them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The children that prcScroll touches are moved, the others stay; prcClip does not matter. WM_MOVE has the place in the
 * client area of the parent. Without prcScroll every child gets it. With prcScroll, Windows 10 takes the rectangle of a
 * child after the scroll in the client area where the parent itself is (on the screen for a top-level parent), moves it
 * back by the distance, also that of a child that stayed, and sends the message if this meets prcScroll, which is in
 * client coordinates of the parent. So the place of the parent matters, and the children that get the message are not
 * always those that move. Every line is what Windows 10 did.
 *
 * After the paint messages a moved child shows its own color, and the place it has left shows the parent, as on
 * Windows 10.
 */

#include "precomp.h"

#define PARENT_COLOR RGB(0, 160, 0)

#define CHILD_A 1
#define CHILD_B 2
#define CHILD_C 4
#define ALL (CHILD_A | CHILD_B | CHILD_C)

typedef struct
{
    PCSTR pszWhat;
    INT dx, dy;
    const RECT *prcScroll, *prcClip;
    UINT Moves;     /* the children that move */
    UINT Told;      /* the children that get WM_MOVE, once */
    BOOL bPixels;   /* prcScroll and prcClip have the moved children in them as a whole: nothing old may be left */
} SCROLL_CASE;

/* A is from 60 to 140, B from 180 to 240, C from 320 to 360, all from 50 to 170 */
static const INT g_Top[3] = { 60, 180, 320 }, g_Height[3] = { 80, 60, 40 };
static const COLORREF g_Color[3] = { RGB(200, 0, 0), RGB(0, 0, 200), RGB(200, 200, 0) };
static HWND g_hParent, g_hChild[3], g_hInner;
static UINT g_cMove[3], g_cPos;
static LPARAM g_lMove[3];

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
            for (i = 0; i < _countof(g_hChild); i++)
            {
                if (hWnd == g_hChild[i])
                {
                    g_cMove[i]++;
                    g_lMove[i] = lParam;
                }
            }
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

static HWND Create(HWND hParent, DWORD ExStyle, DWORD Style, INT x, INT y, INT cx, INT cy)
{
    HWND hWnd = CreateWindowExW(ExStyle, L"ScrollChildrenInRect", NULL, WS_VISIBLE | Style | (hParent ? WS_CHILD : WS_POPUP),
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

/* hOuter: the window in which the parent is a child window, NULL for a top-level parent */
static VOID TestScroll(const SCROLL_CASE *pCase, HWND hOuter, INT xParent, INT yParent, DWORD Style)
{
    INT i, j;
    RECT rcOld[3], rcNew[3], rcInner, rcInnerNew, rcCommon;
    POINT ptClient = { 0, 0 };
    BOOL bCovered;

    g_hParent = Create(hOuter, hOuter ? 0 : WS_EX_TOPMOST | WS_EX_TOOLWINDOW, Style, xParent, yParent, 400, 400);
    if (Style & WS_CAPTION)
    {
        /* The place of the client area counts and the caption is not equally high everywhere. The lines below are right
           for a client area that starts 21 to 29 pixels below yParent. */
        MapWindowPoints(g_hParent, hOuter, &ptClient, 1);
        SetWindowPos(g_hParent, NULL, xParent, yParent + 25 - (ptClient.y - yParent), 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        ptClient.x = ptClient.y = 0;
    }
    for (i = 0; i < _countof(g_hChild); i++)
        g_hChild[i] = Create(g_hParent, 0, 0, 50, g_Top[i], 120, g_Height[i]);
    g_hInner = Create(g_hChild[0], 0, 0, 10, 10, 60, 40);
    ClientToScreen(g_hParent, &ptClient);
    RedrawWindow(g_hParent, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Pump();

    for (i = 0; i < _countof(g_hChild); i++)
        GetWindowRect(g_hChild[i], &rcOld[i]);
    GetWindowRect(g_hInner, &rcInner);
    ZeroMemory(g_cMove, sizeof(g_cMove));
    ZeroMemory(g_lMove, sizeof(g_lMove));
    g_cPos = 0;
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
    for (i = 0; i < _countof(g_hChild); i++)
    {
        UINT cMove = (pCase->Told >> i) & 1;

        ok(g_cMove[i] == cMove, "%s: %c got %u WM_MOVE, expected %u\n", pCase->pszWhat, 'A' + i, g_cMove[i], cMove);
        if (cMove && g_cMove[i])
        {
            INT x = rcNew[i].left - ptClient.x, y = rcNew[i].top - ptClient.y;

            ok((SHORT)LOWORD(g_lMove[i]) == x && (SHORT)HIWORD(g_lMove[i]) == y, "%s: the WM_MOVE of %c has %d,%d, expected %d,%d\n",
               pCase->pszWhat, 'A' + i, (SHORT)LOWORD(g_lMove[i]), (SHORT)HIWORD(g_lMove[i]), x, y);
        }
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

/* The parent at five places on the screen, as a plain popup and with a caption */
static VOID TestPlaces(VOID)
{
    static const POINT Places[] = { { 0, 0 }, { 100, 100 }, { 30, 170 }, { 300, 20 }, { 420, 300 } };
    static const struct
    {
        DWORD Style;
        INT dx, dy;
        RECT rcScroll;
        UINT Moves;
        UINT Told[_countof(Places)];
    } Cases[] =
    {
        { 0, 0, -50, { 0, 0, 400, 300 }, 3, { 3, 3, 1, 3, 0 } },
        { 0, 0, -50, { 0, 0, 400, 210 }, 3, { 3, 1, 0, 3, 0 } },
        { 0, 0, -50, { 0, 310, 400, 400 }, 4, { 4, 2, 1, 4, 0 } },
        { 0, 0, -50, { 0, 0, 120, 400 }, 7, { 7, 0, 3, 0, 0 } },
        { 0, 0, -50, { 0, 0, 400, 400 }, 7, { 7, 3, 3, 7, 0 } },
        { 0, 0, -50, { -1000, -1000, 5000, 5000 }, 7, { 7, 7, 7, 7, 7 } },
        { 0, 0, 20, { 0, 310, 400, 400 }, 4, { 4, 2, 2, 4, 0 } },
        { 0, 30, 0, { 0, 0, 120, 400 }, 7, { 7, 0, 3, 0, 0 } },
        { 0, 30, 0, { 0, 0, 400, 300 }, 3, { 3, 3, 1, 3, 0 } },
        { WS_CAPTION, 0, -50, { 0, 0, 400, 300 }, 3, { 3, 1, 1, 3, 0 } },
        { WS_CAPTION, 0, -50, { 0, 0, 400, 210 }, 3, { 3, 1, 0, 1, 0 } },
        { WS_CAPTION, 0, -50, { 0, 310, 400, 400 }, 4, { 6, 3, 1, 6, 0 } },
    };
    SCROLL_CASE Case = { 0 };
    CHAR szWhat[80];
    UINT i, j;

    for (i = 0; i < _countof(Cases); i++)
    {
        for (j = 0; j < _countof(Places); j++)
        {
            sprintf(szWhat, "case %u, parent at %ld,%ld", i, Places[j].x, Places[j].y);
            Case.pszWhat = szWhat;
            Case.dx = Cases[i].dx;
            Case.dy = Cases[i].dy;
            Case.prcScroll = &Cases[i].rcScroll;
            Case.Moves = Cases[i].Moves;
            Case.Told = Cases[i].Told[j];
            TestScroll(&Case, NULL, Places[j].x, Places[j].y, Cases[i].Style);
        }
    }
}

/* The parent as a child window at three places of a popup. The place of the popup on the screen does not matter. */
static VOID TestPlacesInPopup(VOID)
{
    static const POINT Popups[] = { { 0, 0 }, { 150, 70 } }, Places[] = { { 0, 0 }, { 120, 60 }, { 300, 200 } };
    static const struct
    {
        DWORD Style;
        INT dx, dy;
        RECT rcScroll;
        UINT Moves;
        UINT Told[_countof(Places)];
    } Cases[] =
    {
        { 0, 0, -50, { 0, 0, 400, 300 }, 3, { 3, 3, 1 } },
        { 0, 0, -50, { 0, 0, 400, 210 }, 3, { 3, 1, 0 } },
        { 0, 0, -50, { 0, 310, 400, 400 }, 4, { 4, 6, 1 } },
        { 0, 0, -50, { 0, 0, 120, 400 }, 7, { 7, 0, 0 } },
        { 0, 0, -50, { 0, 0, 400, 400 }, 7, { 7, 7, 3 } },
        { 0, 0, -50, { -1000, -1000, 5000, 5000 }, 7, { 7, 7, 7 } },
        { 0, 0, 20, { 0, 310, 400, 400 }, 4, { 4, 4, 3 } },
        { 0, 30, 0, { 0, 0, 120, 400 }, 7, { 7, 0, 0 } },
        { 0, 30, 0, { 0, 0, 400, 300 }, 3, { 3, 3, 1 } },
        { WS_CAPTION, 0, -50, { 0, 0, 400, 300 }, 3, { 3, 3, 1 } },
        { WS_CAPTION, 0, -50, { 0, 0, 400, 210 }, 3, { 3, 1, 0 } },
        { WS_CAPTION, 0, -50, { 0, 310, 400, 400 }, 4, { 6, 2, 1 } },
    };
    SCROLL_CASE Case = { 0 };
    CHAR szWhat[80];
    HWND hOuter;
    UINT i, j, k;

    for (k = 0; k < _countof(Popups); k++)
    {
        hOuter = Create(NULL, WS_EX_TOPMOST | WS_EX_TOOLWINDOW, 0, Popups[k].x, Popups[k].y, 760, 660);
        for (i = 0; i < _countof(Cases); i++)
        {
            for (j = 0; j < _countof(Places); j++)
            {
                sprintf(szWhat, "case %u, popup at %ld,%ld, parent at %ld,%ld", i, Popups[k].x, Popups[k].y, Places[j].x,
                        Places[j].y);
                Case.pszWhat = szWhat;
                Case.dx = Cases[i].dx;
                Case.dy = Cases[i].dy;
                Case.prcScroll = &Cases[i].rcScroll;
                Case.Moves = Cases[i].Moves;
                Case.Told = Cases[i].Told[j];
                TestScroll(&Case, hOuter, Places[j].x, Places[j].y, Cases[i].Style);
            }
        }
        DestroyWindow(hOuter);
    }
}

/* Distances for which the sums wrap around at 32 bits, in a popup at 150,70 and in a child window at 40,30 of it */
static VOID TestFarDistances(VOID)
{
    static const RECT rcScroll = { 0, 0, 300, 200 };
    static const INT Top[3] = { 20, 120, 250 };
    static const struct
    {
        INT dx, dy;
        UINT Told[2];   /* The popup is scrolled, the child window is scrolled */
    } Cases[] =
    {
        { 1073741823, 0, { 3, 3 } },
        { 0, 1073741823, { 3, 3 } },
        { 1073741824, 0, { 3, 3 } },
        { 0, 1073741824, { 3, 3 } },
        { -1073741824, 0, { 3, 3 } },
        { 0, -1073741824, { 3, 3 } },
        { 2147483392, 0, { 0, 0 } },
        { 0, 2147483392, { 3, 0 } },
        { INT_MAX, 0, { 0, 3 } },
        { 0, INT_MAX, { 0, 3 } },
        { -INT_MAX, 0, { 3, 3 } },
        { 0, -INT_MAX, { 3, 3 } },
        { INT_MIN, 0, { 3, 3 } },
        { 0, INT_MIN, { 3, 3 } },
    };
    HWND hOuter;
    RECT rc, rcNew;
    UINT i, j, k;

    for (k = 0; k < 2; k++)
    {
        for (i = 0; i < _countof(Cases); i++)
        {
            hOuter = Create(NULL, WS_EX_TOPMOST | WS_EX_TOOLWINDOW, 0, 150, 70, 400, 400);
            g_hParent = k ? Create(hOuter, 0, 0, 40, 30, 300, 300) : hOuter;
            for (j = 0; j < _countof(g_hChild); j++)
                g_hChild[j] = Create(g_hParent, 0, 0, 30, Top[j], 100, 40);
            Pump();
            GetWindowRect(g_hParent, &rc);
            ZeroMemory(g_cMove, sizeof(g_cMove));

            ok(ScrollWindowEx(g_hParent, Cases[i].dx, Cases[i].dy, &rcScroll, NULL, NULL, NULL,
                              SW_SCROLLCHILDREN | SW_INVALIDATE) != ERROR,
               "%s by %d,%d: ScrollWindowEx failed\n", k ? "child" : "popup", Cases[i].dx, Cases[i].dy);

            for (j = 0; j < _countof(g_hChild); j++)
            {
                /* The rectangle touches A and B */
                LONG x = rc.left + 30, y = rc.top + Top[j];

                if (j < 2)
                {
                    x = (LONG)((ULONG)x + (ULONG)Cases[i].dx);
                    y = (LONG)((ULONG)y + (ULONG)Cases[i].dy);
                }
                GetWindowRect(g_hChild[j], &rcNew);
                ok(rcNew.left == x && rcNew.top == y, "%s by %d,%d: %c is at %ld,%ld, expected %ld,%ld\n",
                   k ? "child" : "popup", Cases[i].dx, Cases[i].dy, 'A' + j, rcNew.left, rcNew.top, x, y);
                ok(g_cMove[j] == ((Cases[i].Told[k] >> j) & 1), "%s by %d,%d: %c got %u WM_MOVE\n",
                   k ? "child" : "popup", Cases[i].dx, Cases[i].dy, 'A' + j, g_cMove[j]);
            }
            DestroyWindow(hOuter);
        }
    }
}

START_TEST(ScrollChildrenInRect)
{
    static const RECT rcMissC = { 0, 0, 400, 300 }, rcHalfB = { 0, 0, 400, 210 }, rcTouchB = { 0, 0, 400, 180 };
    static const RECT rcOnlyC = { 0, 310, 400, 400 }, rcLeft = { 0, 0, 120, 400 };
    static const SCROLL_CASE Cases[] =
    {
        { "All", 0, -50, NULL, NULL, ALL, ALL, TRUE },
        { "Without C", 0, -50, &rcMissC, NULL, CHILD_A | CHILD_B, CHILD_A | CHILD_B, TRUE },
        { "Half of B", 0, -50, &rcHalfB, NULL, CHILD_A | CHILD_B, CHILD_A, FALSE },
        { "Up to the edge of B", 0, -50, &rcTouchB, NULL, CHILD_A, CHILD_A, TRUE },
        { "Only C", 0, 20, &rcOnlyC, NULL, CHILD_C, CHILD_B, TRUE },
        { "The clip rectangle without C", 0, -50, NULL, &rcMissC, ALL, ALL, FALSE },
        { "Both rectangles without C", 0, -50, &rcMissC, &rcMissC, CHILD_A | CHILD_B, CHILD_A | CHILD_B, TRUE },
        { "All to the right", 30, 0, NULL, NULL, ALL, ALL, TRUE },
        { "All to the left", -30, 0, NULL, NULL, ALL, ALL, TRUE },
        { "The left side", 30, 0, &rcLeft, NULL, ALL, 0, FALSE },
        { "Without C to the right", 30, 0, &rcMissC, NULL, CHILD_A | CHILD_B, CHILD_A | CHILD_B, TRUE },
        { "All to the right and up", 30, -50, NULL, NULL, ALL, ALL, TRUE },
    };
    WNDCLASSW wc = { 0 };
    UINT i;

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"ScrollChildrenInRect";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    for (i = 0; i < _countof(Cases); i++)
        TestScroll(&Cases[i], NULL, 100, 100, 0);
    TestPlaces();
    TestPlacesInPopup();
    TestFarDistances();
}
