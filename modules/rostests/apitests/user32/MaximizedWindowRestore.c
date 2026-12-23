/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A maximized window keeps its rectangle and its placement over minimize and restore
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

typedef struct
{
    const char *Name;
    DWORD Style;
    DWORD ExStyle;
} FRAME;

static const FRAME g_Frames[] =
{
    { "size frame", WS_OVERLAPPEDWINDOW, 0 },
    { "dialog frame", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX, WS_EX_DLGMODALFRAME },
    { "popup", WS_POPUP | WS_MINIMIZEBOX | WS_MAXIMIZEBOX, 0 },
};

static HWND CreateTest(const FRAME *Frame)
{
    return CreateWindowExA(Frame->ExStyle, "Static", "restore", Frame->Style | WS_VISIBLE, 100, 100, 300, 200,
                           NULL, NULL, GetModuleHandleW(NULL), NULL);
}

static void Change(HWND hwnd, BOOL ViaMessage, UINT ShowCmd, UINT SysCmd)
{
    if (ViaMessage)
        SendMessageW(hwnd, WM_SYSCOMMAND, SysCmd, 0);
    else
        ShowWindow(hwnd, ShowCmd);
}

static void GetPlacement(HWND hwnd, WINDOWPLACEMENT *Placement)
{
    ZeroMemory(Placement, sizeof(*Placement));
    Placement->length = sizeof(*Placement);
    ok(GetWindowPlacement(hwnd, Placement), "GetWindowPlacement failed with %lu\n", GetLastError());
}

static void TestPlacement(const FRAME *Frame)
{
    HWND hwnd = CreateTest(Frame);
    HWND hwnd2;
    RECT Normal, Maximized, Rect;
    WINDOWPLACEMENT Placement;
    int Variant;

    if (!hwnd)
        return;

    GetWindowRect(hwnd, &Normal);
    ShowWindow(hwnd, SW_MAXIMIZE);
    GetWindowRect(hwnd, &Maximized);

    /* a maximized window at its default position has no position to report */
    GetPlacement(hwnd, &Placement);
    ok(Placement.showCmd == SW_SHOWMAXIMIZED, "%s: showCmd %u\n", Frame->Name, Placement.showCmd);
    ok(Placement.ptMaxPosition.x == -1 && Placement.ptMaxPosition.y == -1, "%s: ptMaxPosition %ld,%ld\n",
       Frame->Name, Placement.ptMaxPosition.x, Placement.ptMaxPosition.y);

    /* that placement, and the ones that ask for the default position, maximize a new window the same way */
    for (Variant = 0; Variant < 3; Variant++)
    {
        WINDOWPLACEMENT New = Placement;

        if (Variant == 1)
            New.ptMaxPosition.x = New.ptMaxPosition.y = 0;
        if (Variant == 2)
            New.ptMaxPosition.x = New.ptMaxPosition.y = -1;

        hwnd2 = CreateWindowExA(Frame->ExStyle, "Static", "place", Frame->Style, 100, 100, 300, 200,
                                NULL, NULL, GetModuleHandleW(NULL), NULL);
        if (!hwnd2)
            continue;
        ok(SetWindowPlacement(hwnd2, &New), "%s, variant %d: SetWindowPlacement failed with %lu\n",
           Frame->Name, Variant, GetLastError());
        ok(IsZoomed(hwnd2), "%s, variant %d: not maximized\n", Frame->Name, Variant);
        GetWindowRect(hwnd2, &Rect);
        ok(EqualRect(&Rect, &Maximized), "%s, variant %d: rect (%ld,%ld,%ld,%ld), maximized (%ld,%ld,%ld,%ld)\n",
           Frame->Name, Variant, Rect.left, Rect.top, Rect.right, Rect.bottom,
           Maximized.left, Maximized.top, Maximized.right, Maximized.bottom);
        GetPlacement(hwnd2, &New);
        ok(New.ptMaxPosition.x == -1 && New.ptMaxPosition.y == -1, "%s, variant %d: ptMaxPosition %ld,%ld\n",
           Frame->Name, Variant, New.ptMaxPosition.x, New.ptMaxPosition.y);
        DestroyWindow(hwnd2);
    }

    /* SW_SHOWNORMAL on a window that was minimized from the maximized state gives the normal position */
    ShowWindow(hwnd, SW_MINIMIZE);
    GetPlacement(hwnd, &Placement);
    ok(Placement.showCmd == SW_SHOWMINIMIZED, "%s: showCmd %u of the minimized window\n", Frame->Name, Placement.showCmd);
    ok(Placement.ptMaxPosition.x == -1 && Placement.ptMaxPosition.y == -1, "%s: ptMaxPosition %ld,%ld of the minimized window\n",
       Frame->Name, Placement.ptMaxPosition.x, Placement.ptMaxPosition.y);
    ShowWindow(hwnd, SW_SHOWNORMAL);
    ok(!IsZoomed(hwnd) && !IsIconic(hwnd), "%s: SW_SHOWNORMAL left the window zoomed %d iconic %d\n",
       Frame->Name, IsZoomed(hwnd), IsIconic(hwnd));
    GetWindowRect(hwnd, &Rect);
    ok(EqualRect(&Rect, &Normal), "%s: SW_SHOWNORMAL rect (%ld,%ld,%ld,%ld), normal (%ld,%ld,%ld,%ld)\n",
       Frame->Name, Rect.left, Rect.top, Rect.right, Rect.bottom, Normal.left, Normal.top, Normal.right, Normal.bottom);
    GetPlacement(hwnd, &Placement);
    ok((Placement.flags & WPF_RESTORETOMAXIMIZED) != 0, "%s: flags %u after SW_SHOWNORMAL\n", Frame->Name, Placement.flags);

    DestroyWindow(hwnd);
}

START_TEST(MaximizedWindowRestore)
{
    UINT i;
    int ViaMessage;

    for (i = 0; i < ARRAYSIZE(g_Frames); i++)
    {
        for (ViaMessage = 0; ViaMessage <= 1; ViaMessage++)
        {
            const FRAME *Frame = &g_Frames[i];
            HWND hwnd = CreateTest(Frame);
            RECT Normal, Maximized, Restored;
            WINDOWPLACEMENT Placement;

            ok(hwnd != NULL, "%s: CreateWindowEx failed with %lu\n", Frame->Name, GetLastError());
            if (!hwnd)
                continue;

            GetWindowRect(hwnd, &Normal);
            Change(hwnd, ViaMessage, SW_MAXIMIZE, SC_MAXIMIZE);
            ok(IsZoomed(hwnd), "%s, message %d: not maximized\n", Frame->Name, ViaMessage);
            GetWindowRect(hwnd, &Maximized);

            Change(hwnd, ViaMessage, SW_MINIMIZE, SC_MINIMIZE);
            ok(IsIconic(hwnd), "%s, message %d: not minimized\n", Frame->Name, ViaMessage);
            Change(hwnd, ViaMessage, SW_RESTORE, SC_RESTORE);
            ok(IsZoomed(hwnd) && !IsIconic(hwnd), "%s, message %d: not maximized after the restore\n", Frame->Name, ViaMessage);
            GetWindowRect(hwnd, &Restored);
            ok(EqualRect(&Restored, &Maximized),
               "%s, message %d: rect after minimize and restore (%ld,%ld,%ld,%ld), maximized (%ld,%ld,%ld,%ld)\n",
               Frame->Name, ViaMessage, Restored.left, Restored.top, Restored.right, Restored.bottom,
               Maximized.left, Maximized.top, Maximized.right, Maximized.bottom);

            /* a second round, and the way back to the normal rectangle */
            Change(hwnd, ViaMessage, SW_MINIMIZE, SC_MINIMIZE);
            Change(hwnd, ViaMessage, SW_RESTORE, SC_RESTORE);
            GetWindowRect(hwnd, &Restored);
            ok(EqualRect(&Restored, &Maximized), "%s, message %d: rect after the second round differs\n", Frame->Name, ViaMessage);

            Change(hwnd, ViaMessage, SW_RESTORE, SC_RESTORE);
            ok(!IsZoomed(hwnd), "%s, message %d: still maximized\n", Frame->Name, ViaMessage);
            GetWindowRect(hwnd, &Restored);
            ok(EqualRect(&Restored, &Normal), "%s, message %d: normal rect (%ld,%ld,%ld,%ld), was (%ld,%ld,%ld,%ld)\n",
               Frame->Name, ViaMessage, Restored.left, Restored.top, Restored.right, Restored.bottom,
               Normal.left, Normal.top, Normal.right, Normal.bottom);

            /* the window was minimized from the maximized state: the placement still says so */
            GetPlacement(hwnd, &Placement);
            ok((Placement.flags & WPF_RESTORETOMAXIMIZED) != 0, "%s, message %d: flags %u after the restore to normal\n",
               Frame->Name, ViaMessage, Placement.flags);

            DestroyWindow(hwnd);
        }

        TestPlacement(&g_Frames[i]);
    }
}
