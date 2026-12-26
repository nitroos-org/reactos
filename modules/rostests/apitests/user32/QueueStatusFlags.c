/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the queue status flags that winuser.h defines from Windows 8 on
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* QS_TOUCH | QS_POINTER, part of QS_INPUT and QS_ALLINPUT for _WIN32_WINNT >= 0x0602 */
#define TEST_QS_TOUCH_POINTER 0x1800
#define TEST_QS_INPUT         (QS_KEY | QS_MOUSEMOVE | QS_MOUSEBUTTON | 0x0400 | TEST_QS_TOUCH_POINTER)
#define TEST_QS_ALLINPUT      (TEST_QS_INPUT | QS_POSTMESSAGE | QS_TIMER | QS_PAINT | QS_HOTKEY | QS_SENDMESSAGE)

START_TEST(QueueStatusFlags)
{
    DWORD Status, Result;
    HWND hwnd;
    MSG msg;
    BOOL Ret;

    if (LOBYTE(GetVersion()) < 6 || (LOBYTE(GetVersion()) == 6 && HIBYTE(LOWORD(GetVersion())) < 2))
    {
        skip("Windows 8 or later is needed\n");
        return;
    }

    hwnd = CreateWindowExW(0, L"static", L"QueueStatusFlags", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed %lu\n", GetLastError());
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);

    ok(PostMessageW(hwnd, WM_USER, 0, 0), "PostMessageW failed %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    Status = GetQueueStatus(TEST_QS_ALLINPUT);
    ok((HIWORD(Status) & QS_POSTMESSAGE) != 0, "status 0x%lx, error %lu\n", Status, GetLastError());

    Result = MsgWaitForMultipleObjectsEx(0, NULL, 0, TEST_QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    ok(Result == WAIT_OBJECT_0, "MsgWaitForMultipleObjectsEx returned 0x%lx\n", Result);

    SetLastError(0xdeadbeef);
    Ret = PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE | (TEST_QS_INPUT << 16));
    ok(!Ret, "a posted message was peeked as input\n");
    ok(GetLastError() == 0xdeadbeef, "PeekMessageW set error %lu\n", GetLastError());

    memset(&msg, 0, sizeof(msg));
    Ret = PeekMessageW(&msg, hwnd, 0, 0, PM_REMOVE | ((TEST_QS_INPUT | QS_POSTMESSAGE) << 16));
    ok(Ret && msg.message == WM_USER, "got %d, message 0x%x, error %lu\n", Ret, msg.message, GetLastError());

    DestroyWindow(hwnd);
}
