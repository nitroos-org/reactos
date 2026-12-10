/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     EnumChildWindows lists every descendant once, a window before its own children and a sibling
 *              after the subtree of the one before it, for trees of any shape (the list of the kernel grows
 *              while it is built, and a chain as deep as the nesting limit needs no stack per level)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define MAX_LIST 400

typedef struct { HWND List[MAX_LIST]; UINT Count; } LIST;

static BOOL CALLBACK EnumProc(HWND Wnd, LPARAM lParam)
{
    LIST *Out = (LIST *)lParam;

    if (Out->Count < MAX_LIST)
        Out->List[Out->Count] = Wnd;
    Out->Count++;
    return TRUE;
}

/* The order by the window links: the window, then its first child's subtree, then the next sibling... */
static void Walk(HWND Parent, LIST *Out)
{
    HWND Child;

    for (Child = GetWindow(Parent, GW_CHILD); Child; Child = GetWindow(Child, GW_HWNDNEXT))
    {
        if (Out->Count < MAX_LIST)
            Out->List[Out->Count] = Child;
        Out->Count++;
        Walk(Child, Out);
    }
}

static void Check(PCSTR Name, HWND Parent)
{
    static LIST Enum, Expected;
    UINT i;

    Enum.Count = 0;
    Expected.Count = 0;
    EnumChildWindows(Parent, EnumProc, (LPARAM)&Enum);
    Walk(Parent, &Expected);
    ok(Enum.Count == Expected.Count, "%s: EnumChildWindows gave %u windows, the window links %u\n", Name, Enum.Count, Expected.Count);
    for (i = 0; i < Enum.Count && i < Expected.Count && i < MAX_LIST; i++)
    {
        if (Enum.List[i] != Expected.List[i])
        {
            ok(0, "%s: entry %u is %p, expected %p\n", Name, i, Enum.List[i], Expected.List[i]);
            return;
        }
    }
    ok(TRUE, "%s: %u windows in the order of the window links\n", Name, Enum.Count);
}

static HWND Make(DWORD Style, HWND Parent)
{
    return CreateWindowExW(0, L"ListOrder", L"l", Style, 0, 0, 40, 30, Parent, NULL, GetModuleHandleW(NULL), NULL);
}

START_TEST(WindowListOrder)
{
    WNDCLASSW Class = { 0 };
    HWND P, A, A1, A2, B, B1, Sibling, Prev, Cur;
    LIST Enum;
    INT i;

    Class.lpfnWndProc = DefWindowProcW;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"ListOrder";
    RegisterClassW(&Class);

    P = Make(WS_POPUP, NULL);
    A = Make(WS_CHILD, P);
    A1 = Make(WS_CHILD, A);
    A2 = Make(WS_CHILD, A);
    B = Make(WS_CHILD, P);
    B1 = Make(WS_CHILD, B);
    Sibling = Make(WS_POPUP, NULL);
    if (!P || !A || !A1 || !A2 || !B || !B1 || !Sibling)
    {
        skip("windows not created: %lu\n", GetLastError());
        return;
    }

    Enum.Count = 0;
    EnumChildWindows(P, EnumProc, (LPARAM)&Enum);
    ok(Enum.Count == 5, "P: %u windows, expected 5\n", Enum.Count);
    Check("P", P);
    Check("A", A);
    Check("B", B);
    Check("A1 (no children)", A1);
    Check("Sibling (no children)", Sibling);

    /* More windows than the first list holds, so that it grows while the walk is inside a subtree */
    for (i = 0; i < 45; i++)
    {
        Cur = Make(WS_CHILD, P);
        if (Cur && (i % 3) != 1)
        {
            Make(WS_CHILD, Cur);
            if (i % 3 == 0)
                Make(WS_CHILD, Make(WS_CHILD, Cur));
        }
    }
    Check("P grown", P);
    Enum.Count = 0;
    EnumChildWindows(P, EnumProc, (LPARAM)&Enum);
    ok(Enum.Count > 100, "P grown: only %u windows\n", Enum.Count);

    /* A chain at the nesting limit */
    Prev = Make(WS_POPUP, NULL);
    for (i = 1; i < 50 && Prev; i++)
    {
        Cur = Make(WS_CHILD, Prev);
        if (!Cur)
            break;
        Prev = Cur;
    }
    if (Prev)
    {
        HWND Root = Prev;

        while (GetParent(Root))
            Root = GetParent(Root);
        Check("chain", Root);
        Enum.Count = 0;
        EnumChildWindows(Root, EnumProc, (LPARAM)&Enum);
        ok(Enum.Count == (UINT)i - 1, "chain: %u windows, expected %d\n", Enum.Count, i - 1);
        DestroyWindow(Root);
    }

    DestroyWindow(P);
    DestroyWindow(Sibling);
}
