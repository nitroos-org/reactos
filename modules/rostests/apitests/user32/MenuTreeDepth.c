/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Menu calls that walk the submenus in win32k on a deep chain of popups and on a loop
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Inserting a popup checks only the depth of the popup's own subtree, so a chain built from the top
 * down grows without a limit, and the top menu can be inserted below the bottom one (a loop). The
 * calls below walk the submenus in win32k (by command, apply to submenus); they must return, whatever
 * the tree is. Windows refuses every insertion that closes a loop (return value 0, no error code), but
 * accepts a menu inserted into itself and the same popup below two parents; a refused loop leaves
 * nothing behind when the menus are destroyed: a ring that was accepted kept all its menus (and their
 * user objects) for the life of the process.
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

#define RING_COUNT 100
#define RING_SIZE 6

/* Closes the ring with one of four calls: 0 AppendMenu, 1 InsertMenu, 2 ModifyMenu, 3 SetMenuItemInfo */
static
BOOL
CloseRing(HMENU Bottom, HMENU Top, int How)
{
    MENUITEMINFOW Info;

    SetLastError(0xdeadbeef);
    switch (How)
    {
        case 0:
            return AppendMenuW(Bottom, MF_POPUP, (UINT_PTR)Top, L"loop");
        case 1:
            return InsertMenuW(Bottom, 0, MF_BYPOSITION | MF_POPUP, (UINT_PTR)Top, L"loop");
        case 2:
            return ModifyMenuW(Bottom, 0, MF_BYPOSITION | MF_POPUP, (UINT_PTR)Top, L"loop");
        default:
            ZeroMemory(&Info, sizeof(Info));
            Info.cbSize = sizeof(Info);
            Info.fMask = MIIM_SUBMENU;
            Info.hSubMenu = Top;
            return SetMenuItemInfoW(Bottom, 0, TRUE, &Info);
    }
}

static
VOID
TestRings(VOID)
{
    HMENU Menus[RING_SIZE], Root, Other, Shared;
    DWORD Start, End;
    ULONG i, j;
    int How;

    /* The insertion that closes a loop is refused, whichever call makes it */
    for (How = 0; How < 4; How++)
    {
        Root = CreatePopupMenu();
        ok(Root != NULL, "CreatePopupMenu failed\n");
        if (!Root)
            return;
        AppendMenuW(Root, MF_STRING, 999, L"top");
        ok(BuildChain(Root, Menus, 5) == 5, "the chain was not linked\n");
        ok(!CloseRing(Menus[4], Root, How), "call %d: closing a ring of six was accepted\n", How);
        ok(GetLastError() == 0 || GetLastError() == 0xdeadbeef, "call %d: error %lu\n", How, GetLastError());
        WalkCalls(Root, "refused ring");
        ok(DestroyMenu(Root), "DestroyMenu of the chain failed\n");
        ok(!IsMenu(Menus[4]), "call %d: the last popup of the chain is still a menu\n", How);
    }

    /* Two popups in a loop */
    Root = CreatePopupMenu();
    Other = CreatePopupMenu();
    AppendMenuW(Root, MF_POPUP, (UINT_PTR)Other, L"a");
    ok(!AppendMenuW(Other, MF_POPUP, (UINT_PTR)Root, L"b"), "a loop of two was accepted\n");
    ok(DestroyMenu(Root), "DestroyMenu of the pair failed\n");

    /* A popup below two parents is not a loop */
    Root = CreatePopupMenu();
    Other = CreatePopupMenu();
    Shared = CreatePopupMenu();
    AppendMenuW(Shared, MF_STRING, 1, L"x");
    ok(AppendMenuW(Root, MF_POPUP, (UINT_PTR)Shared, L"s"), "the first parent was refused\n");
    ok(AppendMenuW(Other, MF_POPUP, (UINT_PTR)Shared, L"s"), "the second parent was refused\n");
    ok(DestroyMenu(Root), "DestroyMenu of the first parent failed\n");
    ok(DestroyMenu(Other), "DestroyMenu of the second parent failed\n");

    /* Rings that were accepted were never freed: count the user objects of the process */
    Start = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for (i = 0; i < RING_COUNT; i++)
    {
        Root = CreatePopupMenu();
        if (!Root)
            break;
        AppendMenuW(Root, MF_STRING, 999, L"top");
        for (j = 0, Other = Root; j < RING_SIZE - 1; j++)
        {
            Menus[j] = CreatePopupMenu();
            AppendMenuW(Other, MF_POPUP, (UINT_PTR)Menus[j], L"p");
            Other = Menus[j];
        }
        AppendMenuW(Other, MF_POPUP, (UINT_PTR)Root, L"loop");
        DestroyMenu(Root);
    }
    End = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    ok(i == RING_COUNT, "only %lu rings were built\n", i);
    ok(End == Start, "%d rings of %d menus left %lu user objects behind (start %lu, end %lu)\n",
       RING_COUNT, RING_SIZE, End - Start, Start, End);

    /* A menu inserted into itself is accepted by Windows and leaves nothing behind either */
    Start = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for (i = 0; i < RING_COUNT; i++)
    {
        Root = CreatePopupMenu();
        if (!Root)
            break;
        AppendMenuW(Root, MF_POPUP, (UINT_PTR)Root, L"self");
        DestroyMenu(Root);
    }
    End = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    ok(End == Start, "%d menus inserted into themselves left %lu user objects behind\n", RING_COUNT, End - Start);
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

    TestRings();
}
