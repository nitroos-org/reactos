/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DLL that creates a hidden window and destroys it in its DLL_PROCESS_DETACH at the exit of the
 *              process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winuser.h>

static HINSTANCE g_hInst;
static HWND g_hwnd;

HWND WINAPI
DwCreateWindow(VOID)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = g_hInst;
    wc.lpszClassName = L"DetachDestroyWindow";
    RegisterClassW(&wc);

    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW,
                             0, 0, 100, 100, NULL, NULL, g_hInst, NULL);
    return g_hwnd;
}

BOOL WINAPI
DllMain(HINSTANCE hinstDLL, DWORD dwReason, LPVOID lpvReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        g_hInst = hinstDLL;
    }
    else if (dwReason == DLL_PROCESS_DETACH && lpvReserved && g_hwnd)
    {
        /* The process exits: the DLLs initialized after this one have had their detach already */
        DestroyWindow(g_hwnd);
    }
    return TRUE;
}
