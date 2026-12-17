/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CallNextHookEx of a WH_CBT hook for HCBT_CREATEWND with a create record that has no CREATESTRUCT
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A WH_CBT hook gets a CBT_CREATEWND (HCBT_CREATEWND) whose lpcs points to the CREATESTRUCT of the window. The
 * hook calls CallNextHookEx with a record of its own whose lpcs is NULL. The call must not raise an exception in
 * the calling program, whichever the bitness of the program (a 32-bit program on a 64-bit system converts the
 * record before the system gets it), and a fault of that conversion must not show as ERROR_NOACCESS. Not measured
 * on Windows and therefore not asserted: the result of the call, its last error otherwise and whether the next
 * hook of the chain is called (traced).
 */

#include "precomp.h"

static HHOOK g_Outer, g_Inner;
static int g_OuterCalls, g_Attempts, g_Exceptions, g_InnerCalls, g_InnerNullCs;
static DWORD g_ExceptionCode, g_Error;
static LRESULT g_Result;
static BOOL g_Armed;

static
LRESULT
CALLBACK
InnerProc(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HCBT_CREATEWND)
    {
        CBT_CREATEWNDW *Create = (CBT_CREATEWNDW *)lParam;

        g_InnerCalls++;
        /* never dereference a record that may be the one of the test */
        if (!Create || !Create->lpcs)
            g_InnerNullCs++;
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static
LRESULT
CALLBACK
OuterProc(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HCBT_CREATEWND && g_Armed)
    {
        CBT_CREATEWNDW Fake;

        g_OuterCalls++;
        g_Armed = FALSE;    /* once: the call below chains into the next hook, not into this one */
        Fake.lpcs = NULL;
        Fake.hwndInsertAfter = HWND_TOP;
        g_Attempts++;
        _SEH2_TRY
        {
            SetLastError(0xdeadbeef);
            g_Result = CallNextHookEx(NULL, Code, wParam, (LPARAM)&Fake);
            g_Error = GetLastError();
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            g_Exceptions++;
            g_ExceptionCode = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

START_TEST(CallNextHookCbtCreate)
{
    HWND hwnd;

    g_Inner = SetWindowsHookExW(WH_CBT, InnerProc, NULL, GetCurrentThreadId());
    ok(g_Inner != NULL, "SetWindowsHookEx failed: %lu\n", GetLastError());
    g_Outer = SetWindowsHookExW(WH_CBT, OuterProc, NULL, GetCurrentThreadId());
    ok(g_Outer != NULL, "SetWindowsHookEx failed: %lu\n", GetLastError());
    if (!g_Inner || !g_Outer)
        goto Done;

    g_Armed = TRUE;
    hwnd = CreateWindowExW(0, L"STATIC", L"x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    ok(g_OuterCalls == 1 && g_Attempts == 1, "the outer hook was called %d times, attempts %d\n",
       g_OuterCalls, g_Attempts);
    ok(g_Exceptions == 0, "CallNextHookEx with lpcs NULL raised exception 0x%lx\n", g_ExceptionCode);
    ok(g_Error != ERROR_NOACCESS, "CallNextHookEx with lpcs NULL failed with ERROR_NOACCESS\n");
    /* the result, the last error and the call of the next hook are not measured on Windows: traced, not asserted */
    trace("result %Id, error %lu, next hook called %d times, %d with lpcs NULL\n",
          g_Result, g_Error, g_InnerCalls, g_InnerNullCs);
    if (hwnd)
        DestroyWindow(hwnd);

Done:
    if (g_Outer)
        UnhookWindowsHookEx(g_Outer);
    if (g_Inner)
        UnhookWindowsHookEx(g_Inner);
}
