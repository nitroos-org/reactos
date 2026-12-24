/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CreateWindowExW with a window name of 65535, 65536 and more characters
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10.0.19045.2006 (STATIC windows, administrator and user, 32 and 64 bit): a name of 65535
 * characters makes a window whose text has 65535 characters (last error 0); a name of 65536, 70000, 1 000 000 and
 * 12 582 912 characters makes NO window and does not set the last error; a class that does not exist gives
 * ERROR_CANNOT_FIND_WND_CLASS for every name length: the class is checked before the name.
 * The lengths here stop at 70000: a name that does not fit into the desktop heap is a different path.
 */

#include "precomp.h"

static PWSTR MakeName(SIZE_T n)
{
    PWSTR Name = HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    SIZE_T i;

    if (!Name)
        return NULL;
    for (i = 0; i < n; i++)
        Name[i] = L'a' + (WCHAR)(i % 26);
    Name[n] = 0;
    return Name;
}

/* Windows 10, measured: a WH_CBT hook is called once for a STATIC window whose name has 65535 or 65536 characters, also for the
   one that is refused. The hook counts the windows of class STATIC, found by their handle */
static int g_HookCalls;

static LRESULT CALLBACK CbtCount(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HCBT_CREATEWND)
    {
        WCHAR Class[16] = L"";

        GetClassNameW((HWND)wParam, Class, ARRAYSIZE(Class));
        if (!lstrcmpiW(Class, L"STATIC"))
            g_HookCalls++;
    }
    return CallNextHookEx(NULL, code, wParam, lParam);
}

START_TEST(CreateWindowNameLength)
{
    static const SIZE_T Lengths[] = { 10, 65535, 65536, 70000 };
    HINSTANCE hInst = GetModuleHandleW(NULL);
    SIZE_T i;
    HHOOK hook = SetWindowsHookExW(WH_CBT, CbtCount, NULL, GetCurrentThreadId());

    ok(hook != NULL, "SetWindowsHookEx failed: %lu\n", GetLastError());

    for (i = 0; i < ARRAYSIZE(Lengths); i++)
    {
        SIZE_T n = Lengths[i];
        PWSTR Name = MakeName(n);
        HWND hwnd;
        DWORD Error;

        if (!Name)
        {
            skip("no memory for %lu characters\n", (ULONG)n);
            continue;
        }

        /* the class is looked at first: no such class gives 1407 for every length */
        SetLastError(0xdeadbeef);
        hwnd = CreateWindowExW(0, L"ApiTestNoSuchClass", Name, WS_POPUP, 0, 0, 10, 10, NULL, NULL, hInst, NULL);
        Error = GetLastError();
        ok(hwnd == NULL, "%lu: a window of a class that does not exist was made\n", (ULONG)n);
        if (hwnd)
            DestroyWindow(hwnd);
        ok(Error == ERROR_CANNOT_FIND_WND_CLASS, "%lu: no such class: error %lu\n", (ULONG)n, Error);

        /* a name of up to 65535 characters makes the window, a longer one makes none and sets no error */
        SetLastError(0xdeadbeef);
        g_HookCalls = 0;
        hwnd = CreateWindowExW(0, L"STATIC", Name, WS_POPUP, 0, 0, 10, 10, NULL, NULL, hInst, NULL);
        Error = GetLastError();
        if (n >= 65535 && n <= 65536)
            ok(g_HookCalls == 1, "%lu: the creation hook was called %d times\n", (ULONG)n, g_HookCalls);
        if (n <= 65535)
        {
            ok(hwnd != NULL, "%lu: no window, error %lu\n", (ULONG)n, Error);
            if (hwnd)
            {
                ok(Error == 0, "%lu: the window was made, error %lu\n", (ULONG)n, Error);
                ok(GetWindowTextLengthW(hwnd) == (INT)n, "%lu: the window text has %d characters\n", (ULONG)n,
                   GetWindowTextLengthW(hwnd));
            }
        }
        else
        {
            ok(hwnd == NULL, "%lu: a window with a name of this length was made, its text has %d characters\n", (ULONG)n,
               hwnd ? GetWindowTextLengthW(hwnd) : 0);
            ok(Error == 0xdeadbeef, "%lu: the last error was set: %lu\n", (ULONG)n, Error);
        }
        if (hwnd)
            DestroyWindow(hwnd);
        HeapFree(GetProcessHeap(), 0, Name);
    }
    if (hook)
        UnhookWindowsHookEx(hook);
}
