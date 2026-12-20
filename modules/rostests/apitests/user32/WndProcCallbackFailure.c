/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the result of a message whose window procedure callback cannot be made
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The Debug-only escape 0x7FFE4342 of win32k makes the n+1-th window procedure callback buffer of the calling thread
 * fail (a message with an lParam buffer). Such a message must get the result that fails it:
 * - CreateWindowEx: row n fails the n+1-th such callback of the creation; a window that is created got both its
 *   WM_NCCREATE and its WM_CREATE (before the fix a failed WM_NCCREATE was taken as success);
 * - WM_GETTEXT sent from another thread, whose callback fails in the receiving thread: SendMessage and
 *   GetWindowText return 0 (before the fix -1).
 * Skips without the escape.
 */

#include "precomp.h"
#include <dbgescape.h>

/* Debug builds of win32k only, see USER_DBG_ESCAPE_FAIL_WNDPROC_CALLBACK in win32ss/user/ntuser/callback.h */
#define ESCAPE_FAIL_WNDPROC_CALLBACK 0x7FFE4342
#define MAX_ROWS 16
#define WM_ARM (WM_APP + 1)
#define WM_DISARM (WM_APP + 2)

static LONG SawNcCreate, SawCreate;
static HANDLE hReady;
static HWND hwndOther;

static INT
ArmCallbackFailure(LONG lAllowed)
{
    return ExtEscape(NULL, ESCAPE_FAIL_WNDPROC_CALLBACK, sizeof(lAllowed), (LPCSTR)&lAllowed, 0, NULL);
}

static LRESULT CALLBACK
CreateProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_NCCREATE)
        SawNcCreate++;
    else if (Msg == WM_CREATE)
        SawCreate++;
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static LRESULT CALLBACK
TextProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    /* The arming is for the thread that calls the escape: the receiving thread arms itself */
    if (Msg == WM_ARM)
        return ArmCallbackFailure((LONG)wParam);
    if (Msg == WM_DISARM)
        return ArmCallbackFailure(-1);
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static DWORD WINAPI
TextThread(LPVOID Param)
{
    MSG msg;

    hwndOther = CreateWindowExW(0, L"WndProcCallbackFailureText", L"some text", WS_POPUP, 0, 0, 50, 50,
                                NULL, NULL, GetModuleHandleW(NULL), NULL);
    SetEvent(hReady);
    if (!hwndOther)
        return 1;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
        DispatchMessageW(&msg);
    return 0;
}

static VOID
TestCreate(VOID)
{
    HWND hwnd;
    LONG n, Fired = 0, NotFired = 0;
    INT iRet;

    for (n = 0; n < MAX_ROWS && NotFired < 3; n++)
    {
        SawNcCreate = SawCreate = 0;
        ok(ArmCallbackFailure(n) == 1, "row %ld: arming failed\n", n);
        hwnd = CreateWindowExW(0, L"WndProcCallbackFailureCreate", L"window", WS_POPUP, 0, 0, 100, 100,
                               NULL, NULL, GetModuleHandleW(NULL), NULL);
        iRet = ArmCallbackFailure(-1);
        if (iRet == 2)
        {
            Fired++;
            NotFired = 0;
        }
        else
        {
            NotFired++;
        }

        if (hwnd)
        {
            ok(SawNcCreate == 1 && SawCreate == 1,
               "row %ld: window created without its creation messages (WM_NCCREATE %ld, WM_CREATE %ld, injected %d)\n",
               n, SawNcCreate, SawCreate, iRet);
            DestroyWindow(hwnd);
        }
        else
        {
            ok(iRet == 2, "row %ld: CreateWindowExW failed without an injected failure: %lu\n", n, GetLastError());
            ok(SawCreate == 0, "row %ld: failed after WM_CREATE\n", n);
        }
    }
    ok(Fired > 0, "no callback failure was injected\n");
    trace("creation: %ld rows, %ld with an injected failure\n", n, Fired);
}

static VOID
TestGetText(VOID)
{
    HANDLE hThread;
    WCHAR Buffer[64];
    LRESULT lRet;
    INT Len;

    hReady = CreateEventW(NULL, FALSE, FALSE, NULL);
    hThread = CreateThread(NULL, 0, TextThread, NULL, 0, NULL);
    ok(hThread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!hThread)
        return;
    WaitForSingleObject(hReady, 10000);
    ok(hwndOther != NULL, "the other thread has no window\n");
    if (!hwndOther)
    {
        WaitForSingleObject(hThread, 10000);
        CloseHandle(hThread);
        return;
    }

    /* Without a failure */
    Len = GetWindowTextW(hwndOther, Buffer, _countof(Buffer));
    ok(Len == 9, "GetWindowTextW returned %d\n", Len);

    /* SendMessage */
    ok(SendMessageW(hwndOther, WM_ARM, 0, 0) == 1, "arming in the other thread failed\n");
    FillMemory(Buffer, sizeof(Buffer), 0x55);
    lRet = SendMessageW(hwndOther, WM_GETTEXT, _countof(Buffer), (LPARAM)Buffer);
    ok(SendMessageW(hwndOther, WM_DISARM, 0, 0) == 2, "no failure was injected in the other thread\n");
    ok(lRet == 0, "SendMessageW(WM_GETTEXT) returned %Id\n", lRet);

    /* GetWindowText */
    ok(SendMessageW(hwndOther, WM_ARM, 0, 0) == 1, "arming in the other thread failed\n");
    Len = GetWindowTextW(hwndOther, Buffer, _countof(Buffer));
    ok(SendMessageW(hwndOther, WM_DISARM, 0, 0) == 2, "no failure was injected in the other thread\n");
    ok(Len == 0, "GetWindowTextW returned %d\n", Len);
    ok(Len != 0 || Buffer[0] == UNICODE_NULL, "GetWindowTextW left text %x\n", Buffer[0]);

    /* And again without a failure */
    Len = GetWindowTextW(hwndOther, Buffer, _countof(Buffer));
    ok(Len == 9, "GetWindowTextW returned %d\n", Len);

    PostMessageW(hwndOther, WM_CLOSE, 0, 0);
    PostThreadMessageW(GetThreadId(hThread), WM_QUIT, 0, 0);
    ok(WaitForSingleObject(hThread, 10000) == WAIT_OBJECT_0, "the other thread did not end\n");
    CloseHandle(hThread);
    CloseHandle(hReady);
}

START_TEST(WndProcCallbackFailure)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    INT iRet;

    if (!EnableDebugEscapePrivilege())
    {
        skip("SeDebugPrivilege is not held\n");
        return;
    }

    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpfnWndProc = CreateProc;
    wc.lpszClassName = L"WndProcCallbackFailureCreate";
    RegisterClassW(&wc);
    wc.lpfnWndProc = TextProc;
    wc.lpszClassName = L"WndProcCallbackFailureText";
    RegisterClassW(&wc);

    /* A first window, so that the thread's default IME window exists before the rows */
    hwnd = CreateWindowExW(0, L"WndProcCallbackFailureCreate", L"first", WS_POPUP, 0, 0, 100, 100,
                           NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());

    iRet = ArmCallbackFailure(-1);
    if (iRet != 1 && iRet != 2)
    {
        skip("No window procedure callback failure injection (not a Debug build of win32k): %d\n", iRet);
    }
    else
    {
        TestCreate();
        TestGetText();
    }

    if (hwnd)
        DestroyWindow(hwnd);
    UnregisterClassW(L"WndProcCallbackFailureCreate", wc.hInstance);
    UnregisterClassW(L"WndProcCallbackFailureText", wc.hInstance);
}
