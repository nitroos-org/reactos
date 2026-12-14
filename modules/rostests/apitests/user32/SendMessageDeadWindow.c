/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A message sent from another thread to a window that was destroyed before the message was dispatched
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Thread A owns a window. Thread B sends a message to it (it stays queued: A does not pump). A destroys the window,
 * then sends a message to a window of thread C and waits for the answer; while it waits it takes the queued message.
 * Measured on Windows 10 (build 19045): the window procedure never sees the message, the sender gets 0
 * (SendMessageTimeout returns nonzero with a result of 0) and its last error is left as it was, and the last error
 * of A is still 0 after its own send.
 */

#include "precomp.h"

#define MSG_PROBE (WM_USER + 1)

static HANDLE g_evGo, g_evSending, g_evBDone, g_evCReady;
static HWND g_hwndA, g_hwndC;
static volatile LONG g_delivered;
static int g_variant;
static volatile LRESULT g_bResult;
static volatile DWORD g_bErr, g_bRet;

static LRESULT CALLBACK ProbeProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == MSG_PROBE)
    {
        InterlockedIncrement(&g_delivered);
        return 0x77;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static DWORD WINAPI ThreadC(void *param)
{
    MSG msg;

    g_hwndC = CreateWindowW(L"SendMsgDeadWnd", L"c", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    SetEvent(g_evCReady);
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

static DWORD WINAPI ThreadB(void *param)
{
    DWORD_PTR res;

    WaitForSingleObject(g_evGo, INFINITE);
    SetEvent(g_evSending);
    SetLastError(0xABCD);
    if (g_variant == 0)
    {
        g_bResult = SendMessageW(g_hwndA, MSG_PROBE, 0x1234, 0);
        g_bRet = 1;
    }
    else
    {
        res = 0xDEAD;
        g_bRet = SendMessageTimeoutW(g_hwndA, MSG_PROBE, 0x1234, 0, SMTO_NORMAL, 5000, &res) != 0;
        g_bResult = (LRESULT)res;
    }
    g_bErr = GetLastError();
    SetEvent(g_evBDone);
    return 0;
}

static void test_round(int variant)
{
    HANDLE hThreadB;
    DWORD errA, wr, qs, waited = 0;
    LRESULT retA;

    g_variant = variant;
    g_delivered = 0;
    g_bResult = -1;
    g_bErr = 0;
    g_bRet = 99;
    g_hwndA = CreateWindowW(L"SendMsgDeadWnd", L"a", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(g_hwndA != NULL, "CreateWindow failed %lu\n", GetLastError());
    if (!g_hwndA)
        return;
    hThreadB = CreateThread(NULL, 0, ThreadB, NULL, 0, NULL);
    SetEvent(g_evGo);
    WaitForSingleObject(g_evSending, 5000);
    /* the message is queued for this thread when the high word of GetQueueStatus has QS_SENDMESSAGE; it is not dispatched by the call */
    do
    {
        qs = GetQueueStatus(QS_SENDMESSAGE);
        if (HIWORD(qs) & QS_SENDMESSAGE)
            break;
        Sleep(10);
        waited += 10;
    } while (waited < 2000);
    ok(HIWORD(qs) & QS_SENDMESSAGE, "the sent message was not queued, qs %#lx\n", qs);

    DestroyWindow(g_hwndA);
    SetLastError(0);
    retA = SendMessageW(g_hwndC, WM_NULL, 0, 0);
    errA = GetLastError();
    ok(retA == 0, "variant %d: WM_NULL to C returned %Id\n", variant, retA);
    ok(errA == 0, "variant %d: last error after a successful SendMessage is %lu, expected 0\n", variant, errA);

    wr = WaitForSingleObject(g_evBDone, 5000);
    ok(wr == WAIT_OBJECT_0, "variant %d: the sender did not return\n", variant);
    ok(g_delivered == 0, "variant %d: the window procedure got the message of a destroyed window (%ld)\n", variant, (long)g_delivered);
    ok(g_bRet != 0, "variant %d: SendMessageTimeout returned 0\n", variant);
    ok(g_bResult == 0, "variant %d: the sender got %#Ix, expected 0\n", variant, g_bResult);
    ok(g_bErr == 0xABCD, "variant %d: the sender's last error is %#lx, expected it unchanged (0xABCD)\n", variant, g_bErr);
    CloseHandle(hThreadB);
}

START_TEST(SendMessageDeadWindow)
{
    WNDCLASSW wc = { 0 };
    int round, variant;
    HANDLE hThreadC;

    wc.lpfnWndProc = ProbeProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"SendMsgDeadWnd";
    RegisterClassW(&wc);

    g_evGo = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_evSending = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_evBDone = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_evCReady = CreateEventW(NULL, FALSE, FALSE, NULL);
    hThreadC = CreateThread(NULL, 0, ThreadC, NULL, 0, NULL);
    WaitForSingleObject(g_evCReady, 5000);
    ok(g_hwndC != NULL, "no window on thread C\n");
    if (g_hwndC)
    {
        for (variant = 0; variant < 2; variant++)
            for (round = 0; round < 5; round++)
            {
                test_round(variant);
            }
        PostMessageW(g_hwndC, WM_QUIT, 0, 0);
        PostThreadMessageW(GetThreadId(hThreadC), WM_QUIT, 0, 0);
        WaitForSingleObject(hThreadC, 5000);
    }
    CloseHandle(hThreadC);
    UnregisterClassW(L"SendMsgDeadWnd", GetModuleHandleW(NULL));
}
