/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for Alt+Tab and Alt+Esc while the window in front has no focus or is disabled
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static HWND s_hwndA, s_hwndB, s_hwndAtRelease;

static void Pump(DWORD ms)
{
    MSG msg;
    DWORD end = GetTickCount() + ms;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    } while ((int)(end - GetTickCount()) > 0);
}

/* Records where the foreground is, then ends a task switcher that is still open */
static DWORD WINAPI ReleaseThread(PVOID arg)
{
    Sleep(1000);
    s_hwndAtRelease = GetForegroundWindow();
    PostMessageW(s_hwndA, WM_KEYUP, VK_MENU, MAKELPARAM(1, KF_UP));
    return 0;
}

static BOOL PutInFront(void)
{
    EnableWindow(s_hwndA, TRUE);
    SetForegroundWindow(s_hwndB);
    Pump(150);
    SetForegroundWindow(s_hwndA);
    SetFocus(s_hwndA);
    Pump(150);
    return GetForegroundWindow() == s_hwndA;
}

static void Type(WORD vk)
{
    INPUT input[4] = { { 0 } };
    UINT i;

    for (i = 0; i < _countof(input); ++i)
        input[i].type = INPUT_KEYBOARD;
    input[0].ki.wVk = input[3].ki.wVk = VK_MENU;
    input[1].ki.wVk = input[2].ki.wVk = vk;
    input[2].ki.dwFlags = input[3].ki.dwFlags = KEYEVENTF_KEYUP;
    ok_int(SendInput(_countof(input), input, sizeof(input[0])), _countof(input));
}

START_TEST(SwitcherNoFocus)
{
    static const struct
    {
        const char *name;
        BOOL disable, unfocus;
    } states[] =
    {
        { "focus", FALSE, FALSE },
        { "no focus", FALSE, TRUE },
        { "disabled", TRUE, FALSE },
        { "disabled, no focus", TRUE, TRUE },
    };
    static const WORD keys[] = { VK_TAB, VK_ESCAPE };
    HANDLE thread;
    UINT i, k;

    s_hwndA = CreateWindowW(L"STATIC", L"SwitcherNoFocus A", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            50, 50, 300, 200, NULL, NULL, NULL, NULL);
    s_hwndB = CreateWindowW(L"STATIC", L"SwitcherNoFocus B", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            400, 50, 300, 200, NULL, NULL, NULL, NULL);
    ok(s_hwndA != NULL && s_hwndB != NULL, "CreateWindowW failed\n");
    Pump(300);

    for (k = 0; k < _countof(keys); ++k)
    {
        for (i = 0; i < _countof(states); ++i)
        {
            const char *key = (keys[k] == VK_TAB) ? "Alt+Tab" : "Alt+Esc";

            if (!PutInFront())
            {
                skip("%s, %s: cannot put the window in front\n", key, states[i].name);
                continue;
            }
            if (states[i].disable)
                EnableWindow(s_hwndA, FALSE);
            if (states[i].unfocus)
                SetFocus(NULL);
            Pump(100);

            s_hwndAtRelease = NULL;
            thread = CreateThread(NULL, 0, ReleaseThread, NULL, 0, NULL);
            Type(keys[k]);
            Pump(1500);
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);

            ok(s_hwndAtRelease == s_hwndB, "%s, %s: foreground %p after the keys, expected B %p (A %p)\n",
               key, states[i].name, s_hwndAtRelease, s_hwndB, s_hwndA);
        }
    }

    DestroyWindow(s_hwndA);
    DestroyWindow(s_hwndB);
}
