/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Moving a window moves exactly its subtree: every descendant by the same distance, nothing
 *              else (not its siblings, not their children, not the windows above it)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define LIMIT 50

static HWND Make(DWORD Style, HWND Parent, INT x, INT y)
{
    return CreateWindowExW(0, L"MoveSubtree", L"m", Style, x, y, 120, 90, Parent, NULL, GetModuleHandleW(NULL), NULL);
}

typedef struct { RECT Window, Client; } RECTS;

static void Get(HWND Wnd, RECTS *Rects)
{
    POINT Pt = { 0, 0 };

    GetWindowRect(Wnd, &Rects->Window);
    GetClientRect(Wnd, &Rects->Client);
    ClientToScreen(Wnd, &Pt);
    OffsetRect(&Rects->Client, Pt.x, Pt.y);
}

static void CheckMoved(PCSTR Name, HWND Wnd, const RECTS *Before, INT dx, INT dy)
{
    RECTS Now;
    RECT rcWindow = Before->Window, rcClient = Before->Client;

    Get(Wnd, &Now);
    OffsetRect(&rcWindow, dx, dy);
    OffsetRect(&rcClient, dx, dy);
    ok(EqualRect(&Now.Window, &rcWindow), "%s: window rect (%ld,%ld)-(%ld,%ld), expected (%ld,%ld)-(%ld,%ld)\n", Name,
       Now.Window.left, Now.Window.top, Now.Window.right, Now.Window.bottom,
       rcWindow.left, rcWindow.top, rcWindow.right, rcWindow.bottom);
    ok(EqualRect(&Now.Client, &rcClient), "%s: client rect (%ld,%ld)-(%ld,%ld), expected (%ld,%ld)-(%ld,%ld)\n", Name,
       Now.Client.left, Now.Client.top, Now.Client.right, Now.Client.bottom,
       rcClient.left, rcClient.top, rcClient.right, rcClient.bottom);
}

static void Move(HWND Wnd, INT x, INT y)
{
    ok(SetWindowPos(Wnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE),
       "SetWindowPos(%p): %lu\n", Wnd, GetLastError());
}

START_TEST(WindowMoveSubtree)
{
    WNDCLASSW Class = { 0 };
    HWND Other, P, A, A1, A2, B, B1, Prev, Chain[LIMIT] = { 0 };
    RECTS rOther, rP, rA, rA1, rA2, rB, rB1, rChain[LIMIT];
    INT i;

    Class.lpfnWndProc = DefWindowProcW;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"MoveSubtree";
    RegisterClassW(&Class);

    /* P (top level) with children A (children A1 and A2) and B (child B1); Other is another top-level window */
    Other = Make(WS_POPUP | WS_VISIBLE, NULL, 300, 300);
    P = Make(WS_POPUP | WS_VISIBLE, NULL, 20, 20);
    A = Make(WS_CHILD | WS_VISIBLE | WS_BORDER, P, 5, 5);
    A1 = Make(WS_CHILD | WS_VISIBLE | WS_BORDER, A, 3, 3);
    A2 = Make(WS_CHILD | WS_VISIBLE, A, 7, 20);
    B = Make(WS_CHILD | WS_VISIBLE | WS_BORDER, P, 40, 30);
    B1 = Make(WS_CHILD | WS_VISIBLE, B, 2, 2);
    if (!Other || !P || !A || !A1 || !A2 || !B || !B1)
    {
        skip("windows not created: %lu\n", GetLastError());
        return;
    }
    Get(Other, &rOther);
    Get(P, &rP);
    Get(A, &rA);
    Get(A1, &rA1);
    Get(A2, &rA2);
    Get(B, &rB);
    Get(B1, &rB1);

    /* The top-level window: everything below it moves */
    Move(P, 61, 47);
    CheckMoved("P", P, &rP, 61 - 20, 47 - 20);
    CheckMoved("A", A, &rA, 61 - 20, 47 - 20);
    CheckMoved("A1", A1, &rA1, 61 - 20, 47 - 20);
    CheckMoved("A2", A2, &rA2, 61 - 20, 47 - 20);
    CheckMoved("B", B, &rB, 61 - 20, 47 - 20);
    CheckMoved("B1", B1, &rB1, 61 - 20, 47 - 20);
    CheckMoved("Other", Other, &rOther, 0, 0);

    /* A child: its own children move with it, its sibling and the sibling's children stay */
    Get(P, &rP);
    Get(A, &rA);
    Get(A1, &rA1);
    Get(A2, &rA2);
    Get(B, &rB);
    Get(B1, &rB1);
    Move(A, 11, 9);
    CheckMoved("A moved: A", A, &rA, 11 - 5, 9 - 5);
    CheckMoved("A moved: A1", A1, &rA1, 11 - 5, 9 - 5);
    CheckMoved("A moved: A2", A2, &rA2, 11 - 5, 9 - 5);
    CheckMoved("A moved: P", P, &rP, 0, 0);
    CheckMoved("A moved: B", B, &rB, 0, 0);
    CheckMoved("A moved: B1", B1, &rB1, 0, 0);

    /* A child without children of its own, with a sibling after it and one before it */
    Get(A, &rA);
    Get(A1, &rA1);
    Get(A2, &rA2);
    Get(B, &rB);
    Move(A1, 20, 25);
    CheckMoved("A1 moved: A1", A1, &rA1, 20 - 3, 25 - 3);
    CheckMoved("A1 moved: A2", A2, &rA2, 0, 0);
    CheckMoved("A1 moved: A", A, &rA, 0, 0);
    CheckMoved("A1 moved: B", B, &rB, 0, 0);

    DestroyWindow(P);
    DestroyWindow(Other);

    /* A chain as deep as windows nest: moving the top moves all, moving the one in the middle moves the half below */
    Prev = NULL;
    for (i = 0; i < LIMIT; i++)
    {
        Chain[i] = Make(i ? WS_CHILD | WS_VISIBLE : WS_POPUP | WS_VISIBLE, Prev, i ? 1 : 10, i ? 1 : 10);
        if (!Chain[i])
            break;
        Prev = Chain[i];
    }
    ok(i == LIMIT, "chain of %d windows: %d made, error %lu\n", LIMIT, i, GetLastError());
    if (i == LIMIT)
    {
        for (i = 0; i < LIMIT; i++)
            Get(Chain[i], &rChain[i]);
        Move(Chain[0], 77, 33);
        for (i = 0; i < LIMIT; i++)
            CheckMoved("chain", Chain[i], &rChain[i], 77 - 10, 33 - 10);

        for (i = 0; i < LIMIT; i++)
            Get(Chain[i], &rChain[i]);
        Move(Chain[24], 6, 4);
        for (i = 0; i < LIMIT; i++)
            CheckMoved("chain half", Chain[i], &rChain[i], i < 24 ? 0 : 6 - 1, i < 24 ? 0 : 4 - 1);
    }
    if (Chain[0])
        DestroyWindow(Chain[0]);
    UnregisterClassW(L"MoveSubtree", GetModuleHandleW(NULL));
}
