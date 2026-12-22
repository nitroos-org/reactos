/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A maximized window keeps its rectangle over minimize and restore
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

            DestroyWindow(hwnd);
        }
    }
}
