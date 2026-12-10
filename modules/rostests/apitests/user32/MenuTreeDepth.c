/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Menu calls that walk the submenus in win32k on a deep chain of popups and on a loop
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Inserting a popup checks only the depth of the popup's own subtree, so a chain built from the top
 * down grows without a limit, and the top menu can be inserted below the bottom one (a loop). The
 * calls below walk the submenus in win32k (by command, apply to submenus); they must return, whatever
 * the tree is. Not measured on Windows: whether Windows refuses one of the insertions; the test does
 * not check the insertions, only that the calls return with a plausible result.
 */

#include "precomp.h"

#define CHAIN_LENGTH 3000
#define NO_SUCH_ID 0xBEEF

/* A chain of popups below Root, each with one command item; returns how many were linked */
static
ULONG
BuildChain(HMENU Root, HMENU *Menus, ULONG Count)
{
    HMENU Parent = Root, Child;
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        Child = CreatePopupMenu();
        if (!Child)
            break;
        AppendMenuW(Child, MF_STRING, 1000 + i, L"item");
        if (!AppendMenuW(Parent, MF_POPUP, (UINT_PTR)Child, L"popup"))
        {
            DestroyMenu(Child);
            break;
        }
        Menus[i] = Child;
        Parent = Child;
    }
    return i;
}

static
VOID
WalkCalls(HMENU Root, PCSTR Tree)
{
    MENUINFO Info;
    DWORD Ret;

    /* By command, through every submenu: nothing has this id */
    Ret = EnableMenuItem(Root, NO_SUCH_ID, MF_BYCOMMAND | MF_GRAYED);
    ok(Ret == (DWORD)-1, "%s: EnableMenuItem(no such id) returned %lu\n", Tree, Ret);
    ok(!DeleteMenu(Root, NO_SUCH_ID, MF_BYCOMMAND), "%s: DeleteMenu(no such id) succeeded\n", Tree);
    ok(!RemoveMenu(Root, NO_SUCH_ID, MF_BYCOMMAND), "%s: RemoveMenu(no such id) succeeded\n", Tree);

    /* An item near the top is found by command */
    Ret = EnableMenuItem(Root, 1002, MF_BYCOMMAND | MF_GRAYED);
    ok(Ret != (DWORD)-1, "%s: EnableMenuItem(1002) did not find the item\n", Tree);

    /* Applied to every submenu */
    ZeroMemory(&Info, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Info.fMask = MIM_MENUDATA | MIM_APPLYTOSUBMENUS;
    Info.dwMenuData = 0x1234;
    ok(SetMenuInfo(Root, &Info), "%s: SetMenuInfo(MIM_APPLYTOSUBMENUS) failed: %lu\n", Tree, GetLastError());
}

START_TEST(MenuTreeDepth)
{
    static HMENU Menus[CHAIN_LENGTH];
    HMENU Root;
    ULONG Linked;

    /* A deep chain */
    Root = CreateMenu();
    ok(Root != NULL, "CreateMenu failed\n");
    if (!Root)
        return;
    Linked = BuildChain(Root, Menus, CHAIN_LENGTH);
    trace("%lu popups linked into one chain\n", Linked);
    WalkCalls(Root, "deep chain");
    ok(DestroyMenu(Root), "DestroyMenu of the deep chain failed\n");

    /* A loop: the top popup below the bottom one */
    Root = CreatePopupMenu();
    ok(Root != NULL, "CreatePopupMenu failed\n");
    if (!Root)
        return;
    AppendMenuW(Root, MF_STRING, 999, L"top");
    Linked = BuildChain(Root, Menus, 5);
    ok(Linked == 5, "only %lu popups linked\n", Linked);
    if (Linked == 5)
    {
        trace("Inserting the top below the bottom: %d\n", AppendMenuW(Menus[4], MF_POPUP, (UINT_PTR)Root, L"loop"));
        WalkCalls(Root, "loop");
    }
    ok(DestroyMenu(Root), "DestroyMenu of the loop failed\n");
}
