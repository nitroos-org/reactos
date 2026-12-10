/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SetWindowsHookEx for a system-wide hook (thread id 0) needs a module that is not
 *              the calling program: with no module, or with the module of the calling program,
 *              the call fails with ERROR_HOOK_NEEDS_HMOD for the hook types measured on Windows.
 *              A hook of the calling thread needs no module.
 *              VERIFY ON ORACLE (not measured, so not tested here): the remaining global hook types
 *              with the module of the calling program (WH_CBT, WH_SHELL, WH_DEBUG, WH_SYSMSGFILTER,
 *              WH_MSGFILTER, WH_CALLWNDPROCRET, WH_FOREGROUNDIDLE, WH_JOURNAL*), a global hook with
 *              a module handle of another loaded DLL, and the low-level hooks with no module.
 */

#include "precomp.h"

static LRESULT CALLBACK HookProc(int code, WPARAM wParam, LPARAM lParam)
{
    return CallNextHookEx(NULL, code, wParam, lParam);
}

START_TEST(GlobalHookModule)
{
    static const int Types[] = { WH_MOUSE, WH_KEYBOARD, WH_GETMESSAGE, WH_CALLWNDPROC };
    HINSTANCE Exe = GetModuleHandleW(NULL);
    HHOOK Hook;
    DWORD Error;
    int i;

    for (i = 0; i < (int)(sizeof(Types) / sizeof(Types[0])); i++)
    {
        SetLastError(0xdeadbeef);
        Hook = SetWindowsHookExW(Types[i], HookProc, NULL, 0);
        Error = Hook ? 0 : GetLastError();
        ok(Hook == NULL && Error == ERROR_HOOK_NEEDS_HMOD,
           "type %d global, no module: %p, %lu\n", Types[i], Hook, Error);
        if (Hook) UnhookWindowsHookEx(Hook);

        SetLastError(0xdeadbeef);
        Hook = SetWindowsHookExW(Types[i], HookProc, Exe, 0);
        Error = Hook ? 0 : GetLastError();
        ok(Hook == NULL && Error == ERROR_HOOK_NEEDS_HMOD,
           "type %d global, module of the program: %p, %lu\n", Types[i], Hook, Error);
        if (Hook) UnhookWindowsHookEx(Hook);

        SetLastError(0xdeadbeef);
        Hook = SetWindowsHookExW(Types[i], HookProc, NULL, GetCurrentThreadId());
        Error = Hook ? 0 : GetLastError();
        ok(Hook != NULL, "type %d thread-local, no module: error %lu\n", Types[i], Error);
        if (Hook) UnhookWindowsHookEx(Hook);
    }
}
