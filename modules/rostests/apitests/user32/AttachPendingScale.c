/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Many queues that all hold input are joined by attaching their threads: every window gets its input,
 *                  and the work stays small (the cost of the merge is bounded, whatever the queues hold)
 */

#include "precomp.h"

/*
 * 128 threads, a small window each, no thread reads its queue while the pointer crosses all windows (a mouse move
 * waits in every queue). The threads are attached in a chain (every attach moves a queue with input in it), then they
 * read: every window got its move. The attaching must stay far below a second of work per queue.
 */
#define PSCALE 128
#define PSCALE_COLS 32

static HANDLE g_ScaleThread[PSCALE];
static DWORD g_ScaleTid[PSCALE];
static HWND g_ScaleWnd[PSCALE];
static LONG g_ScaleMoves[PSCALE];
static HANDLE g_ScaleGo, g_ScaleTaken[PSCALE];

static LRESULT CALLBACK ScaleProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    LONG *p = (LONG *)GetWindowLongPtrW(w, GWLP_USERDATA);

    if (m == WM_NCCREATE)
        SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lp)->lpCreateParams);
    if ((m == WM_MOUSEMOVE || m == WM_LBUTTONDOWN) && p) InterlockedIncrement(p);
    return DefWindowProcW(w, m, wp, lp);
}

static DWORD WINAPI ScaleThread(LPVOID arg)
{
    int i = (int)(INT_PTR)arg;
    MSG msg;

    g_ScaleWnd[i] = CreateWindowExW(WS_EX_TOPMOST, L"AttachPendingScale", L"s", WS_POPUP | WS_VISIBLE,
                                    20 + (i % PSCALE_COLS) * 12, 200 + (i / PSCALE_COLS) * 12, 8, 8,
                                    NULL, NULL, GetModuleHandleW(NULL), &g_ScaleMoves[i]);
    /* The window of the thread takes the foreground: the input typed next is queued for it (a window that
       is not the foreground one does not keep a mouse move waiting) */
    keybd_event(VK_MENU, 0x38, 0, 0);
    keybd_event(VK_MENU, 0x38, KEYEVENTF_KEYUP, 0);
    SetForegroundWindow(g_ScaleWnd[i]);
    SetActiveWindow(g_ScaleWnd[i]);
    SetFocus(g_ScaleWnd[i]);
    SetEvent(g_ScaleTaken[i]);
    WaitForSingleObject(g_ScaleGo, INFINITE);
    while (g_ScaleWnd[i] && GetMessageW(&msg, NULL, 0, 0) > 0)
        DispatchMessageW(&msg);
    return 0;
}

static void test_scale(int nThreads, BOOL bControl)
{
    const int n = nThreads;
    DWORD t0, tDeliver, tType, tAttach, tDetach, tExit;
    int i, started = 0, okAttach = 0, got = 0;
    POINT pt;

    GetCursorPos(&pt);
    g_ScaleGo = CreateEventW(NULL, TRUE, FALSE, NULL);
    memset(g_ScaleMoves, 0, sizeof(g_ScaleMoves));
    /* The threads are started one after the other; each takes the foreground and gets a click: the input of every
       one of them waits in its own queue (the queue is not read until g_ScaleGo) */
    if (bControl)
        SetEvent(g_ScaleGo);
    t0 = GetTickCount();
    for (i = 0; i < n; i++)
    {
        g_ScaleTaken[i] = CreateEventW(NULL, TRUE, FALSE, NULL);
        g_ScaleThread[i] = CreateThread(NULL, 0, ScaleThread, (LPVOID)(INT_PTR)i, 0, &g_ScaleTid[i]);
        if (g_ScaleThread[i])
            started++;
        else
            continue;
        WaitForSingleObject(g_ScaleTaken[i], 5000);
        Sleep(10);
        SetCursorPos(20 + (i % PSCALE_COLS) * 12 + 3, 200 + (i / PSCALE_COLS) * 12 + 3);
        mouse_event(MOUSEEVENTF_MOVE, 1, 0, 0, 0);
        Sleep(5);
        mouse_event(MOUSEEVENTF_MOVE, 1, 0, 0, 0);
        Sleep(5);
        mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
        Sleep(10);
        mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
        Sleep(10);
    }
    Sleep(200);
    tType = GetTickCount() - t0;
    if (started != n)
    {
        skip("the %d threads did not start\n", n);
        goto cleanup;
    }

    if (bControl)
    {
        for (got = 0, i = 0; i < n; i++)
            if (g_ScaleMoves[i])
                got++;
        ok(got == n, "control: %d of %d windows got their input\n", got, n);
        goto cleanup;
    }

    t0 = GetTickCount();
    for (i = 0; i + 1 < n; i++)
        okAttach += AttachThreadInput(g_ScaleTid[i], g_ScaleTid[i + 1], TRUE);
    tAttach = GetTickCount() - t0;
    ok(okAttach == n - 1, "%d of %d attaches worked\n", okAttach, n - 1);

    SetEvent(g_ScaleGo);
    t0 = GetTickCount();
    do
    {
        Sleep(100);
        for (got = 0, i = 0; i < n; i++)
            if (g_ScaleMoves[i])
                got++;
    } while (got < n && GetTickCount() - t0 < 20000);
    tDeliver = GetTickCount() - t0;
    trace("%d of %d windows got their input after %lu ms\n", got, n, tDeliver);
    ok(got == n, "%d of %d windows got their input\n", got, n);
    ok(tDeliver < 15000, "the input of %d queues took %lu ms to be read\n", n, tDeliver);

    t0 = GetTickCount();
    for (i = n / 2; i + 1 < n; i++)
        AttachThreadInput(g_ScaleTid[i], g_ScaleTid[i + 1], FALSE);
    for (i = n / 2 - 1; i >= 0; i--)
        AttachThreadInput(g_ScaleTid[i], g_ScaleTid[i + 1], FALSE);
    tDetach = GetTickCount() - t0;

    t0 = GetTickCount();
    for (i = 0; i < n; i++)
        PostThreadMessageW(g_ScaleTid[i], WM_QUIT, 0, 0);
    for (i = 0; i < n; i += MAXIMUM_WAIT_OBJECTS)
    {
        int cnt = min(MAXIMUM_WAIT_OBJECTS, n - i);

        ok(WaitForMultipleObjects(cnt, &g_ScaleThread[i], TRUE, 60000) == WAIT_OBJECT_0, "the threads did not all end\n");
    }
    tExit = GetTickCount() - t0;

    trace("%d threads with input waiting: typing %lu ms, attach %lu ms, detach %lu ms, end %lu ms\n",
          n, tType, tAttach, tDetach, tExit);
    ok(tAttach < 5000, "attaching %d threads with input waiting took %lu ms\n", n - 1, tAttach);
    ok(tDetach < 5000, "detaching %d threads took %lu ms\n", n - 1, tDetach);
    ok(tExit < 10000, "%d threads took %lu ms to end\n", n, tExit);

cleanup:
    SetEvent(g_ScaleGo);
    for (i = 0; i < n; i++)
    {
        if (g_ScaleThread[i])
        {
            PostThreadMessageW(g_ScaleTid[i], WM_QUIT, 0, 0);
            WaitForSingleObject(g_ScaleThread[i], 10000);
            CloseHandle(g_ScaleThread[i]);
            g_ScaleThread[i] = NULL;
        }
    }
    for (i = 0; i < n; i++)
    {
        if (g_ScaleTaken[i])
            CloseHandle(g_ScaleTaken[i]);
        g_ScaleTaken[i] = NULL;
    }
    CloseHandle(g_ScaleGo);
    SetCursorPos(pt.x, pt.y);
}


START_TEST(AttachPendingScale)
{
    WNDCLASSW wc = { 0 };
    POINT pt;

    wc.lpfnWndProc = ScaleProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"AttachPendingScale";
    RegisterClassW(&wc);

    if (GetSystemMetrics(SM_CXSCREEN) < 800 || GetSystemMetrics(SM_CYSCREEN) < 600)
    {
        skip("the screen is smaller than 800x600\n");
        return;
    }
    GetCursorPos(&pt);

    test_scale(16, TRUE);
    test_scale(128, FALSE);

    SetCursorPos(pt.x, pt.y);
}
