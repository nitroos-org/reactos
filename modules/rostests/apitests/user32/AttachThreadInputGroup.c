/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Threads that are attached to a thread follow it when it is attached to another one:
 *                  input to a window nested over three threads, and the cost of detaching many threads
 */

#include "precomp.h"

#define WM_COUNT      (WM_APP + 1)  /* wParam: 0 moves, 1 button downs, 2 key downs */
#define WM_MAKE       (WM_APP + 2)  /* wParam: parent, makes the window of the thread */
#define WM_REPARENT   (WM_APP + 3)  /* wParam: new parent of the window of the thread */
#define WM_FOCUSMADE  (WM_APP + 4)  /* the window of the thread takes the focus */
#define WM_MAKETOP    (WM_APP + 5)  /* makes a top-level window, returns it */
#define WM_FOCUSOWN   (WM_APP + 6)  /* the top-level window of the thread takes the focus */
#define WM_GETFOCUSX  (WM_APP + 7)  /* GetFocus() of the thread */
#define WM_MAKEOWNED  (WM_APP + 8)  /* wParam: owner, makes a hidden popup window */
#define WM_SETOWNER   (WM_APP + 9)  /* wParam: new owner of the popup window */
#define WM_KILLOWNED  (WM_APP + 10) /* destroys the popup window */
#define WM_KILLMADE   (WM_APP + 11) /* destroys the window made by WM_MAKE */

#define ORDER_TIMEOUT 5000

typedef struct
{
    HANDLE ready;
    HWND control;   /* a window of the thread that takes the orders */
    HWND own;       /* a top-level window of the thread */
    HWND made;      /* the window the thread made for the chain */
    HWND owned;     /* the window the thread made with WM_MAKEOWNED */
    LONG moves, downs, keys;
    int x, y, cx, cy;
} WORKER;

static WORKER g_mid, g_leaf, g_host;

static LRESULT CALLBACK GroupProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    WORKER *w = (WORKER *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg)
    {
        case WM_NCCREATE:
        {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lParam;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
            break;
        }
        case WM_MOUSEMOVE:
            if (w) InterlockedIncrement(&w->moves);
            break;
        case WM_LBUTTONDOWN:
            if (w) InterlockedIncrement(&w->downs);
            break;
        case WM_KEYDOWN:
            if (w) InterlockedIncrement(&w->keys);
            break;
        case WM_COUNT:
            if (!w) return 0;
            return wParam == 0 ? w->moves : wParam == 1 ? w->downs : w->keys;
        case WM_MAKE:
            w->made = CreateWindowExW(0, L"AttachGroupClass", L"made", WS_CHILD | WS_VISIBLE,
                                      w->x, w->y, w->cx, w->cy, (HWND)wParam, NULL,
                                      GetModuleHandleW(NULL), w);
            return (LRESULT)w->made;
        case WM_REPARENT:
            return (LRESULT)SetParent(w->made, (HWND)wParam);
        case WM_FOCUSMADE:
            return (LRESULT)SetFocus(w->made);
        case WM_FOCUSOWN:
            SetFocus(w->own);
            return (LRESULT)GetFocus();
        case WM_GETFOCUSX:
            return (LRESULT)GetFocus();
        case WM_MAKEOWNED:
            w->owned = CreateWindowExW(0, L"AttachGroupClass", L"owned", WS_POPUP, 60, 60, 100, 50, (HWND)wParam, NULL,
                                       GetModuleHandleW(NULL), w);
            return (LRESULT)w->owned;
        case WM_SETOWNER:
            SetWindowLongPtrW(w->owned, GWLP_HWNDPARENT, (LONG_PTR)wParam);
            return (LRESULT)GetWindow(w->owned, GW_OWNER);
        case WM_KILLOWNED:
            return DestroyWindow(w->owned);
        case WM_KILLMADE:
            return DestroyWindow(w->made);
        case WM_MAKETOP:
            return (LRESULT)CreateWindowExW(0, L"AttachGroupClass", L"top", WS_POPUP | WS_VISIBLE,
                                            (int)wParam, (int)lParam, 200, 150, NULL, NULL,
                                            GetModuleHandleW(NULL), w);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* An order to a thread of the test: it must answer within a few seconds */
static LRESULT Order(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    DWORD_PTR res = 0;
    LRESULT ret = SendMessageTimeoutW(hwnd, msg, wParam, lParam, SMTO_NORMAL, ORDER_TIMEOUT, &res);

    ok(ret != 0, "message %x to %p got no answer: %lu\n", msg, hwnd, GetLastError());
    return ret ? (LRESULT)res : 0;
}

static DWORD WINAPI GroupThread(LPVOID arg)
{
    WORKER *w = arg;
    MSG msg;

    w->own = CreateWindowExW(0, L"AttachGroupClass", L"own", WS_POPUP | WS_VISIBLE,
                             400, w == &g_mid ? 50 : 350, 250, 250,
                             NULL, NULL, GetModuleHandleW(NULL), w);
    w->control = w->own;
    SetEvent(w->ready);
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
        DispatchMessageW(&msg);
    return 0;
}

static HANDLE StartWorker(WORKER *w, int x, int y, int cx, int cy)
{
    HANDLE th;

    ZeroMemory(w, sizeof(*w));
    w->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    w->x = x; w->y = y; w->cx = cx; w->cy = cy;
    th = CreateThread(NULL, 0, GroupThread, w, 0, NULL);
    if (WaitForSingleObject(w->ready, 5000) != WAIT_OBJECT_0)
    {
        /* the thread ends, or it is let go: it only touches w, which is static */
        PostThreadMessageW(GetThreadId(th), WM_QUIT, 0, 0);
        WaitForSingleObject(th, 5000);
        CloseHandle(th);
        CloseHandle(w->ready);
        return NULL;
    }
    return th;
}

static void StopWorker(WORKER *w, HANDLE th)
{
    DWORD start = GetTickCount(), lastPost = 0;
    BOOL ended = FALSE;
    MSG msg;

    /* The thread may share its queue with another thread of the test: that one can take the WM_QUIT posted to this one,
       so it is posted again until the thread has ended. The windows of the thread are children of windows of this thread:
       destroying them sends messages to this thread, which has to answer them while it waits */
    while (!ended && GetTickCount() - start < 5000)
    {
        if (!lastPost || GetTickCount() - lastPost >= 500)
        {
            PostThreadMessageW(GetThreadId(th), WM_QUIT, 0, 0);
            lastPost = GetTickCount();
            if (!lastPost) lastPost = 1;
        }
        ended = MsgWaitForMultipleObjects(1, &th, FALSE, 50, QS_ALLINPUT) == WAIT_OBJECT_0;
        while (!ended && PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    }
    ok(ended, "a thread of the test did not end\n");
    CloseHandle(th);
    CloseHandle(w->ready);
}

static void Pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
    } while ((LONG)(end - GetTickCount()) > 0);
}

/* The pointer is over the window and goes through it: FALSE when another window covers the point */
static BOOL MouseOver(HWND target)
{
    RECT rc;
    POINT pt;
    int i;

    GetWindowRect(target, &rc);
    pt.x = (rc.left + rc.right) / 2 - 20;
    pt.y = (rc.top + rc.bottom) / 2;
    SetCursorPos(pt.x, pt.y);
    Pump(100);
    if (WindowFromPoint(pt) != target)
        return FALSE;
    for (i = 0; i < 10; i++)
    {
        mouse_event(MOUSEEVENTF_MOVE, 2, 0, 0, 0);
        Pump(40);
    }
    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
    Pump(100);
    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
    Pump(300);
    return TRUE;
}

/* This thread does not pump while the key is typed: the window with the focus belongs to another thread of the
   queue, which takes the key */
static void KeyTo(void)
{
    keybd_event('X', 0x2D, 0, 0);
    Sleep(100);
    keybd_event('X', 0x2D, KEYEVENTF_KEYUP, 0);
    Sleep(300);
}

/* The window is made the foreground window, or the part is skipped */
static BOOL TakeForeground(HWND hwnd)
{
    SetForegroundWindow(hwnd);
    Pump(300);
    return GetForegroundWindow() == hwnd;
}

static void ExpectActive(HWND hwndA, DWORD tid, const char *who, const char *what)
{
    GUITHREADINFO gti = { sizeof(gti) };

    ok(GetGUIThreadInfo(tid, &gti), "%s: GetGUIThreadInfo failed: %lu\n", what, GetLastError());
    ok(gti.hwndActive == hwndA, "%s: active window of the %s thread is %p, expected %p\n",
       what, who, gti.hwndActive, hwndA);
}

static HWND NewHost(void)
{
    HWND a;

    ZeroMemory(&g_host, sizeof(g_host));
    a = CreateWindowExW(0, L"AttachGroupClass", L"A", WS_POPUP | WS_VISIBLE,
                        50, 50, 300, 300, NULL, NULL, GetModuleHandleW(NULL), &g_host);
    Pump(200);
    return a;
}

/* Mouse and key to the window c, which is in the host window a; FALSE when the desktop did not allow it (skipped) */
static BOOL InputTo(HWND a, HWND c, const char *what, BOOL bMiddle, BOOL bKey)
{
    LRESULT moves0 = Order(c, WM_COUNT, 0, 0);
    LRESULT downs0 = Order(c, WM_COUNT, 1, 0);
    LRESULT keys0 = Order(c, WM_COUNT, 2, 0);

    if (!TakeForeground(a))
    {
        skip("%s: the host window is not the foreground window\n", what);
        return FALSE;
    }
    Order(g_leaf.control, WM_FOCUSMADE, 0, 0);
    if (!MouseOver(c))
    {
        skip("%s: another window covers the window under test\n", what);
        return FALSE;
    }
    ok(Order(c, WM_COUNT, 0, 0) > moves0, "%s: the leaf got no mouse moves\n", what);
    ok(Order(c, WM_COUNT, 1, 0) > downs0, "%s: the leaf got no button down\n", what);
    if (bKey)
    {
        KeyTo();
        ok(Order(c, WM_COUNT, 2, 0) > keys0, "%s: the leaf got no key down\n", what);
    }
    ExpectActive(a, GetWindowThreadProcessId(a, NULL), "host", what);
    if (bMiddle)
        ExpectActive(a, GetWindowThreadProcessId(g_mid.own, NULL), "middle", what);
    ExpectActive(a, GetWindowThreadProcessId(g_leaf.own, NULL), "leaf", what);
    return TRUE;
}

/* Mouse to the window w of this or another thread; counts are read from the window itself */
static void MouseCheck(HWND w, const char *what, const char *who)
{
    LRESULT moves0 = Order(w, WM_COUNT, 0, 0);
    LRESULT downs0 = Order(w, WM_COUNT, 1, 0);

    if (!MouseOver(w))
    {
        skip("%s: another window covers the window of %s\n", what, who);
        return;
    }
    ok(Order(w, WM_COUNT, 0, 0) > moves0, "%s: %s got no mouse moves\n", what, who);
    ok(Order(w, WM_COUNT, 1, 0) > downs0, "%s: %s got no button down\n", what, who);
}

static void run_case(int iCase)
{
    static const char *names[] = { "parents first", "middle moved last", "two threads" };
    HANDLE thMid = NULL, thLeaf;
    HWND a, b = NULL, c;

    a = NewHost();
    if (iCase < 2)
    {
        thMid = StartWorker(&g_mid, 20, 20, 260, 220);
        if (!thMid)
        {
            skip("middle thread did not start\n");
            DestroyWindow(a);
            return;
        }
        b = (HWND)Order(g_mid.control, WM_MAKE, (WPARAM)g_mid.own, 0);
        if (iCase == 0)
            Order(g_mid.control, WM_REPARENT, (WPARAM)a, 0);
    }
    thLeaf = StartWorker(&g_leaf, 10, 10, 200, 150);
    if (!thLeaf)
    {
        skip("leaf thread did not start\n");
        goto end;
    }
    c = (HWND)Order(g_leaf.control, WM_MAKE, (WPARAM)(iCase < 2 ? b : a), 0);
    ok(c != NULL, "%s: the leaf window was not made: %lu\n", names[iCase], GetLastError());
    Pump(300);
    if (iCase == 1)
        Order(g_mid.control, WM_REPARENT, (WPARAM)a, 0);
    Pump(300);

    if (c && InputTo(a, c, names[iCase], iCase < 2, TRUE) && iCase == 1)
    {
        /* the middle window goes back to its own window: the leaf stays with the middle thread, which
           is not with the host any more */
        Order(g_mid.control, WM_REPARENT, (WPARAM)g_mid.own, 0);
        Pump(300);
        if (TakeForeground(g_mid.own))
        {
            Order(g_leaf.control, WM_FOCUSMADE, 0, 0);
            MouseCheck(c, "detached", "the leaf");
        }
        else
            skip("detached: the middle window is not the foreground window\n");
        if (TakeForeground(a))
            MouseCheck(a, "detached", "the host");
        else
            skip("detached: the host window is not the foreground window\n");

        /* the middle window is in the host again, then the middle thread ends: the leaf thread lives on
           and must have a queue of its own that takes input */
        Order(g_mid.control, WM_REPARENT, (WPARAM)a, 0);
        Pump(300);
        StopWorker(&g_mid, thMid);
        thMid = NULL;
        Pump(300);
        {
            /* the window lives until the leaf thread ends: it is that thread's */
            HWND e = (HWND)Order(g_leaf.control, WM_MAKETOP, 600, 350);

            ok(e != NULL, "the leaf thread made no window after the middle thread ended\n");
            if (e)
            {
                if (TakeForeground(e))
                {
                    MouseCheck(e, "ended", "the leaf thread");
                    ExpectActive(e, GetWindowThreadProcessId(e, NULL), "leaf", "ended");
                }
                else
                    skip("ended: the new window is not the foreground window\n");
            }
            if (TakeForeground(a))
                MouseCheck(a, "ended", "the host");
            else
                skip("ended: the host window is not the foreground window\n");
        }
    }

end:
    if (thLeaf)
        StopWorker(&g_leaf, thLeaf);
    if (thMid)
        StopWorker(&g_mid, thMid);
    DestroyWindow(a);
    Pump(200);
}

/*
 * The cost of ending pairs: many threads joined by a chain of pairs and a second set of pairs over it. Every
 * detach and every thread that ends takes the pairs apart under the lock of the window system; it must stay far
 * below what a second takes, not grow with the square of the threads.
 */
#define SCALE_THREADS 128

static HANDLE g_ScaleThread[SCALE_THREADS];
static DWORD g_ScaleTid[SCALE_THREADS];
static HANDLE g_ScaleReady;
static LONG g_ScaleUp;

static DWORD WINAPI ScaleThread(LPVOID arg)
{
    MSG msg;
    HWND hwnd = CreateWindowExW(0, L"AttachGroupClass", L"s", WS_POPUP, 0, 0, 1, 1, NULL, NULL,
                                GetModuleHandleW(NULL), NULL);

    if (InterlockedIncrement(&g_ScaleUp) == SCALE_THREADS)
        SetEvent(g_ScaleReady);
    while (hwnd && GetMessageW(&msg, NULL, 0, 0) > 0)
        DispatchMessageW(&msg);
    return 0;
}

static void run_scale(void)
{
    DWORD t0, tAttach, tDetach, tExit;
    int i, started = 0, pairs = 0, okAttach = 0;

    g_ScaleReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_ScaleUp = 0;
    for (i = 0; i < SCALE_THREADS; i++)
    {
        g_ScaleThread[i] = CreateThread(NULL, 0, ScaleThread, NULL, 0, &g_ScaleTid[i]);
        if (g_ScaleThread[i])
            started++;
    }
    if (started != SCALE_THREADS || WaitForSingleObject(g_ScaleReady, 30000) != WAIT_OBJECT_0)
    {
        skip("the %d threads did not start\n", SCALE_THREADS);
        goto cleanup;
    }

    t0 = GetTickCount();
    for (i = 0; i + 1 < SCALE_THREADS; i++)
    {
        pairs++;
        okAttach += AttachThreadInput(g_ScaleTid[i], g_ScaleTid[i + 1], TRUE);
    }
    for (i = 0; i + 2 < SCALE_THREADS; i++)
    {
        pairs++;
        okAttach += AttachThreadInput(g_ScaleTid[i], g_ScaleTid[i + 2], TRUE);
    }
    tAttach = GetTickCount() - t0;
    ok(okAttach == pairs, "%d of %d attaches worked\n", okAttach, pairs);

    /* the second set first, then the chain from its middle outwards */
    t0 = GetTickCount();
    for (i = 0; i + 2 < SCALE_THREADS; i++)
        AttachThreadInput(g_ScaleTid[i], g_ScaleTid[i + 2], FALSE);
    for (i = SCALE_THREADS / 2; i + 1 < SCALE_THREADS; i++)
        AttachThreadInput(g_ScaleTid[i], g_ScaleTid[i + 1], FALSE);
    for (i = SCALE_THREADS / 2 - 1; i >= 0; i--)
        AttachThreadInput(g_ScaleTid[i], g_ScaleTid[i + 1], FALSE);
    tDetach = GetTickCount() - t0;

    /* attached again, and every thread ends with its pairs */
    for (i = 0; i + 1 < SCALE_THREADS; i++)
        AttachThreadInput(g_ScaleTid[i], g_ScaleTid[i + 1], TRUE);
    for (i = 0; i + 2 < SCALE_THREADS; i++)
        AttachThreadInput(g_ScaleTid[i], g_ScaleTid[i + 2], TRUE);
    t0 = GetTickCount();
    for (i = 0; i < SCALE_THREADS; i++)
        PostThreadMessageW(g_ScaleTid[i], WM_QUIT, 0, 0);
    for (i = 0; i < SCALE_THREADS; i += MAXIMUM_WAIT_OBJECTS)
    {
        int n = min(MAXIMUM_WAIT_OBJECTS, SCALE_THREADS - i);

        ok(WaitForMultipleObjects(n, &g_ScaleThread[i], TRUE, 60000) == WAIT_OBJECT_0,
           "the threads did not all end\n");
    }
    tExit = GetTickCount() - t0;

    trace("%d threads, %d pairs: attach %lu ms, detach %lu ms, threads end %lu ms\n",
          SCALE_THREADS, pairs, tAttach, tDetach, tExit);
    ok(tAttach < 5000, "attaching %d pairs took %lu ms\n", pairs, tAttach);
    ok(tDetach < 5000, "detaching %d pairs took %lu ms\n", pairs, tDetach);
    ok(tExit < 10000, "%d threads with their pairs took %lu ms to end\n", SCALE_THREADS, tExit);

cleanup:
    for (i = 0; i < SCALE_THREADS; i++)
    {
        if (g_ScaleThread[i])
        {
            PostThreadMessageW(g_ScaleTid[i], WM_QUIT, 0, 0);
            WaitForSingleObject(g_ScaleThread[i], 10000);
            CloseHandle(g_ScaleThread[i]);
            g_ScaleThread[i] = NULL;
        }
    }
    CloseHandle(g_ScaleReady);
}

/* A pair that is attached twice stays joined after one detach (Windows 10, measured) and is apart after the second */
static void run_counted(void)
{
    HANDLE thMid, thLeaf;
    HWND own;
    DWORD tidMid, tidLeaf;

    thMid = StartWorker(&g_mid, 20, 20, 260, 220);
    if (!thMid)
    {
        skip("middle thread did not start\n");
        return;
    }
    thLeaf = StartWorker(&g_leaf, 10, 10, 200, 150);
    if (!thLeaf)
    {
        skip("leaf thread did not start\n");
        StopWorker(&g_mid, thMid);
        return;
    }
    tidMid = GetThreadId(thMid);
    tidLeaf = GetThreadId(thLeaf);

    ok(AttachThreadInput(tidLeaf, tidMid, TRUE), "attach: %lu\n", GetLastError());
    ok(AttachThreadInput(tidLeaf, tidMid, TRUE), "attach again: %lu\n", GetLastError());
    own = (HWND)Order(g_leaf.control, WM_FOCUSOWN, 0, 0);
    if (own)
    {
        ok(Order(g_mid.control, WM_GETFOCUSX, 0, 0) == (LRESULT)own, "attached twice: the focus of the leaf is not seen by the middle thread\n");
        ok(AttachThreadInput(tidLeaf, tidMid, FALSE), "detach: %lu\n", GetLastError());
        ok(Order(g_mid.control, WM_GETFOCUSX, 0, 0) == (LRESULT)own, "one detach of two: the threads are not joined any more\n");
        ok(AttachThreadInput(tidLeaf, tidMid, FALSE), "detach again: %lu\n", GetLastError());
        ok(Order(g_mid.control, WM_GETFOCUSX, 0, 0) != (LRESULT)own, "both detached: the threads are still joined\n");
    }
    else
    {
        skip("the leaf window took no focus\n");
        AttachThreadInput(tidLeaf, tidMid, FALSE);
        AttachThreadInput(tidLeaf, tidMid, FALSE);
    }
    StopWorker(&g_leaf, thLeaf);
    StopWorker(&g_mid, thMid);
}

/* This thread and the leaf thread have one queue: the focus that the leaf takes is seen here */
static BOOL Joined(HWND a)
{
    if (!TakeForeground(a))
    {
        skip("the host window is not the foreground window\n");
        return TRUE;
    }
    SetFocus(a);
    Order(g_leaf.control, WM_FOCUSMADE, 0, 0);
    return GetFocus() == g_leaf.made;
}

/* A window of the leaf thread that is owned by a window of this thread goes: what else joins the two threads stays.
   Here that is a child of a window of this thread */
static void run_owned(void)
{
    static const char *names[] = { "owned from the start", "owner set later", "owner set and taken away" };
    HANDLE thLeaf;
    HWND a, c;
    int i;

    a = NewHost();
    thLeaf = StartWorker(&g_leaf, 10, 10, 200, 150);
    if (!thLeaf)
    {
        skip("leaf thread did not start\n");
        DestroyWindow(a);
        return;
    }
    for (i = 0; i < 3; i++)
    {
        c = (HWND)Order(g_leaf.control, WM_MAKE, (WPARAM)a, 0);
        ok(c != NULL, "%s: no child window\n", names[i]);
        ok(Joined(a), "%s: the child window does not join the threads\n", names[i]);

        ok(Order(g_leaf.control, WM_MAKEOWNED, i == 0 ? (WPARAM)a : 0, 0) != 0, "%s: no popup window\n", names[i]);
        if (i > 0)
            ok(Order(g_leaf.control, WM_SETOWNER, (WPARAM)a, 0) == (LRESULT)a, "%s: wrong owner\n", names[i]);
        ok(Joined(a), "%s: the threads are not joined with the popup window\n", names[i]);
        if (i == 2)
        {
            ok(Order(g_leaf.control, WM_SETOWNER, 0, 0) == 0, "%s: there is an owner\n", names[i]);
            ok(Joined(a), "%s: the threads are not joined without the owner\n", names[i]);
        }
        ok(Order(g_leaf.control, WM_KILLOWNED, 0, 0), "%s: the popup window was not destroyed\n", names[i]);
        ok(Joined(a), "%s: the popup window is gone, and the child window does not join the threads any more\n", names[i]);

        Order(g_leaf.control, WM_KILLMADE, 0, 0);
        SetFocus(a);
        Order(g_leaf.control, WM_FOCUSOWN, 0, 0);
        ok(GetFocus() != g_leaf.own, "%s: both windows are gone, and the threads are still joined\n", names[i]);
    }
    StopWorker(&g_leaf, thLeaf);
    DestroyWindow(a);
    Pump(200);
}

START_TEST(AttachThreadInputGroup)
{
    WNDCLASSW wc;
    int i;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = GroupProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"AttachGroupClass";
    RegisterClassW(&wc);

    if (GetSystemMetrics(SM_CXSCREEN) < 800 || GetSystemMetrics(SM_CYSCREEN) < 600)
        skip("the screen is smaller than 800x600\n");
    else
    {
        for (i = 0; i < 3; i++)
            run_case(i);
        run_counted();
        run_owned();
    }
    run_scale();
}
