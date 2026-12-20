/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test a message sent by another thread when the receiver cannot copy its lParam
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The lParam of a message another thread sends (WM_GETTEXT here) is a kernel buffer of the sender, which can be
 * gone when the window procedure returns. The receiving thread gives the window procedure a copy of its own. When
 * that copy cannot be allocated (the Debug-only escape 0x7FFE4D43 of win32k, armed on the receiving thread), the
 * window procedure must not get the sender's buffer: the message is not delivered and the send returns 0. Before
 * the fix the procedure wrote into the sender's buffer; after a sender that had left, a kernel stop. Skips without
 * the escape (not a Debug build of win32k).
 */

#include "precomp.h"
#include <dbgescape.h>

/* Debug builds of win32k only, see USER_DBG_ESCAPE_FAIL_SENT_LPARAM_COPY in win32ss/user/ntuser/msgqueue.h */
#define ESCAPE_FAIL_SENT_LPARAM_COPY 0x7FFE4D43

static LONG GetTextCalls;
static HWND TestWnd;

static INT
ArmCopyFailure(LONG lAllowed)
{
    return ExtEscape(NULL, ESCAPE_FAIL_SENT_LPARAM_COPY, sizeof(lAllowed), (LPCSTR)&lAllowed, 0, NULL);
}

static LRESULT CALLBACK
TestWndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_GETTEXT)
    {
        InterlockedIncrement(&GetTextCalls);
        if (wParam >= 5)
        {
            memcpy((PWSTR)lParam, L"proc", 5 * sizeof(WCHAR));
            return 4;
        }
        return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

typedef struct
{
    WCHAR Text[32];
    LRESULT Result;
} SEND_RESULT;

static DWORD WINAPI
SenderThread(PVOID Parameter)
{
    SEND_RESULT *Res = Parameter;

    wcscpy(Res->Text, L"before");
    Res->Result = SendMessageW(TestWnd, WM_GETTEXT, _countof(Res->Text), (LPARAM)Res->Text);
    return 0;
}

/* Sends WM_GETTEXT from another thread while this thread pumps; TRUE when the sender finished */
static BOOL
SendFromOtherThread(SEND_RESULT *Res)
{
    HANDLE Thread;
    DWORD Wait;
    MSG msg;
    DWORD Start = GetTickCount();

    Thread = CreateThread(NULL, 0, SenderThread, Res, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        return FALSE;
    for (;;)
    {
        Wait = MsgWaitForMultipleObjects(1, &Thread, FALSE, 1000, QS_ALLINPUT);
        if (Wait == WAIT_OBJECT_0)
            break;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        if (GetTickCount() - Start > 30000)
            break;
    }
    CloseHandle(Thread);
    return Wait == WAIT_OBJECT_0;
}

START_TEST(SentMessageCopyFailure)
{
    WNDCLASSW wc = { 0 };
    SEND_RESULT Res;
    INT iRet;

    if (!EnableDebugEscapePrivilege())
    {
        skip("SeDebugPrivilege is not held\n");
        return;
    }

    wc.lpfnWndProc = TestWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"SentMessageCopyFailure";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());
    TestWnd = CreateWindowExW(0, wc.lpszClassName, L"window", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100,
                              NULL, NULL, wc.hInstance, NULL);
    ok(TestWnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!TestWnd)
        return;

    iRet = ArmCopyFailure(-1);
    if (iRet != 1 && iRet != 2)
    {
        skip("No sent lParam copy failure injection (not a Debug build of win32k): %d\n", iRet);
        DestroyWindow(TestWnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return;
    }

    /* Reference: the window procedure answers the other thread */
    GetTextCalls = 0;
    ok(SendFromOtherThread(&Res), "the sender did not finish\n");
    ok(GetTextCalls == 1, "window procedure called %ld times, expected 1\n", GetTextCalls);
    ok(Res.Result == 4, "result %Id, expected 4\n", Res.Result);
    ok(!wcscmp(Res.Text, L"proc"), "text %ls, expected proc\n", Res.Text);

    /* The receiver cannot make its copy: the procedure does not get the sender's buffer */
    GetTextCalls = 0;
    ok(ArmCopyFailure(0) == 1, "arming failed\n");
    ok(SendFromOtherThread(&Res), "the sender did not finish\n");
    iRet = ArmCopyFailure(-1);
    ok(iRet == 2, "the failure was not injected (%d)\n", iRet);
    ok(GetTextCalls == 0, "window procedure called %ld times without a copy, expected 0\n", GetTextCalls);
    ok(Res.Result == 0, "result %Id, expected 0\n", Res.Result);
    ok(!wcscmp(Res.Text, L"before"), "the sender's buffer was written: %ls\n", Res.Text);

    /* And the next message is delivered again */
    GetTextCalls = 0;
    ok(SendFromOtherThread(&Res), "the sender did not finish\n");
    ok(GetTextCalls == 1, "window procedure called %ld times, expected 1\n", GetTextCalls);
    ok(Res.Result == 4 && !wcscmp(Res.Text, L"proc"), "result %Id text %ls\n", Res.Result, Res.Text);

    DestroyWindow(TestWnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
