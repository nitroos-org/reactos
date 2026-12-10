/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CreateWindowExW with a class atom that no class has: the last error
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10.0.19045.2006: an atom (0xC777) that is not in the atom table gives ERROR_INVALID_HANDLE (6);
 * a class name that no class has (a name with a trailing space, an empty name, a name with another instance)
 * gives ERROR_CANNOT_FIND_WND_CLASS (1407).
 */

#include "precomp.h"

START_TEST(CreateWindowAtomNotRegistered)
{
    static const WCHAR Name[] = L"ApiTestNoSuchClass";
    HWND hwnd;
    DWORD Error;

    SetLastError(0xdeadbeef);
    hwnd = CreateWindowExW(0, (LPCWSTR)(ULONG_PTR)0xC777, L"x", WS_POPUP, 0, 0, 10, 10, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
    Error = GetLastError();
    ok(hwnd == NULL, "an unregistered atom created a window\n");
    if (hwnd)
        DestroyWindow(hwnd);
    ok(Error == ERROR_INVALID_HANDLE, "unregistered atom: error %lu, expected %d\n", Error, ERROR_INVALID_HANDLE);

    SetLastError(0xdeadbeef);
    hwnd = CreateWindowExW(0, Name, L"x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    Error = GetLastError();
    ok(hwnd == NULL, "an unregistered name created a window\n");
    if (hwnd)
        DestroyWindow(hwnd);
    ok(Error == ERROR_CANNOT_FIND_WND_CLASS, "unregistered name: error %lu, expected %d\n", Error,
       ERROR_CANNOT_FIND_WND_CLASS);
}
