/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Menu calls that walk the submenus in win32k on a deep chain of popups and on a loop
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Inserting a popup used to check only the depth of the popup's own subtree, so a chain built from the top
 * down grew without a limit, and the top menu could be inserted below the bottom one (a loop). Windows links
 * at most 23 popups one below the other (the 24th link is refused). The calls below walk the submenus in win32k (by command, apply to submenus); they must return, whatever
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

#define MAX_LINKS 23

/* Links one popup below Parent with one of four calls: 0 AppendMenu, 1 InsertMenu, 2 InsertMenuItem,
   3 SetMenuItemInfo (on a plain item of its own) */
static
BOOL
LinkPopup(HMENU Parent, HMENU Child, int How, ULONG Index)
{
    MENUITEMINFOW Info;

    ZeroMemory(&Info, sizeof(Info));
    Info.cbSize = sizeof(Info);
    switch (How)
    {
        case 0:
            return AppendMenuW(Parent, MF_POPUP, (UINT_PTR)Child, L"popup");
        case 1:
            return InsertMenuW(Parent, 0, MF_BYPOSITION | MF_POPUP, (UINT_PTR)Child, L"popup");
        case 2:
            Info.fMask = MIIM_SUBMENU | MIIM_ID | MIIM_STRING;
            Info.hSubMenu = Child;
            Info.wID = 5000 + Index;
            Info.dwTypeData = (LPWSTR)L"popup";
            return InsertMenuItemW(Parent, 0, TRUE, &Info);
        default:
            AppendMenuW(Parent, MF_STRING, 7000 + Index, L"plain");
            Info.fMask = MIIM_SUBMENU;
            Info.hSubMenu = Child;
            return SetMenuItemInfoW(Parent, 7000 + Index, FALSE, &Info);
    }
}

/* Windows links at most 23 popups one below the other: the 24th link is refused (return value 0, no error
   code), with all four calls, below a menu bar or a popup, whether the chain grows from the top down or from the
   bottom up. Destroying the root destroys the popups below it. */
static
VOID
TestDepth(VOID)
{
    static HMENU Menus[MAX_LINKS + 2];
    HMENU Root, Parent, Child;
    ULONG i, Links;
    int How, RootKind;
    BOOL Ret;
    DWORD Error;

    for (RootKind = 0; RootKind < 2; RootKind++)
    {
        for (How = 0; How < 4; How++)
        {
            Root = RootKind ? CreatePopupMenu() : CreateMenu();
            Parent = Root;
            Links = 0;
            for (i = 0; i < MAX_LINKS + 2; i++)
            {
                Child = CreatePopupMenu();
                AppendMenuW(Child, MF_STRING, 1000 + i, L"item");
                SetLastError(0x1234567);
                Ret = LinkPopup(Parent, Child, How, i);
                Error = GetLastError();
                if (!Ret)
                {
                    ok(Error == 0x1234567, "root %d call %d: link %lu failed and changed the error to %lu\n", RootKind, How, i + 1, Error);
                    DestroyMenu(Child);
                    break;
                }
                Menus[i] = Child;
                Links++;
                Parent = Child;
            }
            ok(Links == MAX_LINKS, "root %d call %d: %lu links accepted\n", RootKind, How, Links);
            ok(DestroyMenu(Root), "root %d call %d: DestroyMenu failed\n", RootKind, How);
            if (Links)
                ok(!IsMenu(Menus[0]), "root %d call %d: the first popup survived DestroyMenu(root)\n", RootKind, How);
        }
    }

    /* From the bottom up: each popup is appended to a new parent */
    {
        HMENU Popups[MAX_LINKS + 3];

        for (i = 0; i < MAX_LINKS + 3; i++)
        {
            Popups[i] = CreatePopupMenu();
            AppendMenuW(Popups[i], MF_STRING, 100 + i, L"x");
        }
        for (i = 0; i < MAX_LINKS + 2; i++)
        {
            SetLastError(0x1234567);
            Ret = AppendMenuW(Popups[i + 1], MF_POPUP, (UINT_PTR)Popups[i], L"sub");
            if (!Ret)
                break;
        }
        ok(i == MAX_LINKS, "bottom up: the link %lu was the first refused\n", i + 1);
        ok(GetLastError() == 0x1234567, "bottom up: error %lu\n", GetLastError());
        DestroyMenu(Popups[MAX_LINKS]);
        for (i = 0; i < MAX_LINKS + 3; i++)
            DestroyMenu(Popups[i]);
    }

    /* A popup shared by a short and a long chain is limited by the long one */
    {
        HMENU Short, Long, Shared;

        Short = CreateMenu();
        Long = CreateMenu();
        Shared = CreatePopupMenu();
        AppendMenuW(Shared, MF_STRING, 1, L"shared");
        Parent = Long;
        for (i = 0; i < MAX_LINKS - 1; i++)
        {
            Child = CreatePopupMenu();
            AppendMenuW(Child, MF_STRING, 2, L"x");
            ok(AppendMenuW(Parent, MF_POPUP, (UINT_PTR)Child, L"p"), "link %lu failed\n", i + 1);
            Parent = Child;
        }
        ok(AppendMenuW(Short, MF_POPUP, (UINT_PTR)Shared, L"short"), "the shared popup below the short chain failed\n");
        ok(AppendMenuW(Parent, MF_POPUP, (UINT_PTR)Shared, L"long"), "the shared popup at link %d failed\n", MAX_LINKS);
        Child = CreatePopupMenu();
        AppendMenuW(Child, MF_STRING, 3, L"y");
        SetLastError(0);
        ok(!AppendMenuW(Shared, MF_POPUP, (UINT_PTR)Child, L"too deep"), "a link below the 23rd was accepted\n");
        DestroyMenu(Child);
        DestroyMenu(Short);
        DestroyMenu(Long);
        DestroyMenu(Shared);
    }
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
    ok(Linked == 23, "%lu popups linked into one chain\n", Linked);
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

    TestDepth();
    TestRings();
}
