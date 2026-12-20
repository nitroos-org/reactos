/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:         The window a mouse click is routed to through chains of windows of one or two threads
 * COPYRIGHT:       Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A click is made (SendInput) in a window that is the end of a chain of windows. In the chains the windows belong to
 * the main thread or to a second thread of the process that has its own message loop; one chain has a child that
 * answers WM_NCHITTEST with HTTRANSPARENT, one a disabled child, one a layered transparent window above another window.
 * For each chain the window that gets the button down message and the window WindowFromPoint returns are recorded.
 * The chains whose result is plain are checked with ok(); for the others the result is printed with trace() so that
 * it can be compared between builds.
 */

#include "precomp.h"

#define CMD_CREATE  (WM_APP + 1)
#define CMD_DESTROY (WM_APP + 2)

typedef struct _CMD
{
    DWORD ex, style;
    int x, y, w, h;
    HWND parent;
    LONG_PTR flag;
    HWND result;
    HANDLE done;
} CMD;

static const WCHAR g_class[] = L"MouseHitTestChains";
static HWND volatile g_down;
static HANDLE g_evt;
static DWORD g_btid;
static HANDLE g_bthread, g_bready;

static LRESULT CALLBACK ChainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_NCCREATE:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lp)->lpCreateParams);
            break;
        case WM_NCHITTEST:
            if (GetWindowLongPtrW(hwnd, GWLP_USERDATA) == 1)
                return HTTRANSPARENT;
            break;
        case WM_LBUTTONDOWN:
            if (!g_down)
            {
                g_down = hwnd;
                SetEvent(g_evt);
            }
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI SecondThread(void *arg)
{
    MSG Msg;

    PeekMessageW(&Msg, NULL, 0, 0, PM_NOREMOVE);
    SetEvent(g_bready);
    while (GetMessageW(&Msg, NULL, 0, 0))
    {
        if (!Msg.hwnd && Msg.message == CMD_CREATE)
        {
            CMD *c = (CMD *)Msg.lParam;

            c->result = CreateWindowExW(c->ex, g_class, L"", c->style, c->x, c->y, c->w, c->h, c->parent, NULL, NULL,
                                        (void *)c->flag);
            SetEvent(c->done);
        }
        else if (!Msg.hwnd && Msg.message == CMD_DESTROY)
        {
            CMD *c = (CMD *)Msg.lParam;

            if (IsWindow(c->parent))
                DestroyWindow(c->parent);
            SetEvent(c->done);
        }
        else
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
    }
    return 0;
}

static void Pump(DWORD Ms)
{
    DWORD Start = GetTickCount();
    MSG Msg;

    do
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(5);
    } while (GetTickCount() - Start < Ms);
}

/* The main thread keeps handling messages while it waits: the second thread sends messages to its windows */
static BOOL WaitPump(HANDLE h)
{
    DWORD Start = GetTickCount();
    MSG Msg;

    while (GetTickCount() - Start < 3000)
    {
        DWORD r = MsgWaitForMultipleObjects(1, &h, FALSE, 50, QS_ALLINPUT);

        if (r == WAIT_OBJECT_0)
            return TRUE;
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
    }
    return FALSE;
}

/* who 0: main thread, 1: second thread */
static HWND Make(int who, DWORD ex, DWORD style, int x, int y, int w, int h, HWND parent, LONG_PTR flag)
{
    CMD c = { ex, style | WS_VISIBLE, x, y, w, h, parent, flag, NULL, NULL };

    if (who == 0)
        return CreateWindowExW(ex, g_class, L"", c.style, x, y, w, h, parent, NULL, NULL, (void *)flag);
    c.done = CreateEventW(NULL, FALSE, FALSE, NULL);
    PostThreadMessageW(g_btid, CMD_CREATE, 0, (LPARAM)&c);
    if (!WaitPump(c.done))
        c.result = NULL;
    CloseHandle(c.done);
    return c.result;
}

static void Destroy(int who, HWND hwnd)
{
    CMD c = { 0 };

    if (!hwnd)
        return;
    if (who == 0)
    {
        if (IsWindow(hwnd))
            DestroyWindow(hwnd);
        return;
    }
    c.parent = hwnd;
    c.done = CreateEventW(NULL, FALSE, FALSE, NULL);
    PostThreadMessageW(g_btid, CMD_DESTROY, 0, (LPARAM)&c);
    WaitPump(c.done);
    CloseHandle(c.done);
}

static void Click(int x, int y)
{
    INPUT in[2] = { { INPUT_MOUSE }, { INPUT_MOUSE } };

    SetCursorPos(x, y);
    Pump(8);
    in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(2, in, sizeof(INPUT));
}

static const char *Who(HWND hwnd, const HWND *Names, const char *const *Labels, int Count)
{
    int i;

    if (!hwnd)
        return "nothing";
    for (i = 0; i < Count; i++)
        if (Names[i] == hwnd)
            return Labels[i];
    return "another window";
}

#define POINT_X 300
#define POINT_Y 275

/* Click the point and report the window that gets the button down and the one WindowFromPoint returns */
static void ClickAt(HWND *Got, HWND *Wfp)
{
    DWORD Start;

    g_down = NULL;
    ResetEvent(g_evt);
    Pump(10);
    *Wfp = WindowFromPoint((POINT){ POINT_X, POINT_Y });
    Click(POINT_X, POINT_Y);
    Start = GetTickCount();
    while (!g_down && GetTickCount() - Start < 1500)
        Pump(5);
    Pump(20);
    *Got = g_down;
}

enum { CH_SAME, CH_MAIN_TOP_SECOND_CHILD, CH_SECOND_TOP_MAIN_CHILD, CH_ALTERNATE, CH_TRANSPARENT, CH_TRANSPARENT_SECOND,
       CH_DISABLED, CH_LAYERED, CH_COUNT };
static const char *const ChainName[CH_COUNT] =
{
    "main thread only",
    "top-level of the main thread, child of the second thread",
    "top-level of the second thread, child of the main thread",
    "main top-level, second child, main grandchild",
    "child that answers HTTRANSPARENT above a sibling",
    "child of the second thread that answers HTTRANSPARENT above a sibling",
    "disabled child",
    "layered transparent window above another window",
};

static void Chain(int ch)
{
    HWND top = NULL, mid = NULL, leaf = NULL, other = NULL;
    HWND Got, Wfp;
    HWND Names[4];
    const char *Labels[4] = { "top", "mid", "leaf", "other" };
    HWND Expect;
    int topWho = 0, midWho = 0, leafWho = 0, otherWho = 0;
    BOOL Plain = TRUE;

    switch (ch)
    {
        case CH_SAME:
            top = Make(0, 0, WS_POPUP, 200, 200, 200, 150, NULL, 0);
            mid = Make(0, 0, WS_CHILD, 0, 0, 200, 150, top, 0);
            leaf = Make(0, 0, WS_CHILD, 0, 0, 200, 150, mid, 0);
            Expect = leaf;
            break;
        case CH_MAIN_TOP_SECOND_CHILD:
            top = Make(0, 0, WS_POPUP, 200, 200, 200, 150, NULL, 0);
            mid = Make(1, 0, WS_CHILD, 0, 0, 200, 150, top, 0);
            midWho = 1;
            leaf = mid;
            leafWho = 1;
            Expect = mid;
            break;
        case CH_SECOND_TOP_MAIN_CHILD:
            top = Make(1, 0, WS_POPUP, 200, 200, 200, 150, NULL, 0);
            topWho = 1;
            mid = Make(0, 0, WS_CHILD, 0, 0, 200, 150, top, 0);
            leaf = mid;
            Expect = mid;
            break;
        case CH_ALTERNATE:
            top = Make(0, 0, WS_POPUP, 200, 200, 200, 150, NULL, 0);
            mid = Make(1, 0, WS_CHILD, 0, 0, 200, 150, top, 0);
            midWho = 1;
            leaf = Make(0, 0, WS_CHILD, 0, 0, 200, 150, mid, 0);
            Expect = leaf;
            break;
        case CH_TRANSPARENT:
            top = Make(0, 0, WS_POPUP, 200, 200, 200, 150, NULL, 0);
            other = Make(0, 0, WS_CHILD, 0, 0, 200, 150, top, 0);
            mid = Make(0, 0, WS_CHILD, 0, 0, 200, 150, top, 1);
            leaf = mid;
            Expect = other;
            break;
        case CH_TRANSPARENT_SECOND:
            top = Make(0, 0, WS_POPUP, 200, 200, 200, 150, NULL, 0);
            other = Make(0, 0, WS_CHILD, 0, 0, 200, 150, top, 0);
            mid = Make(1, 0, WS_CHILD, 0, 0, 200, 150, top, 1);
            midWho = 1;
            leaf = mid;
            leafWho = 1;
            Expect = NULL;
            Plain = FALSE;
            break;
        case CH_DISABLED:
            top = Make(0, 0, WS_POPUP, 200, 200, 200, 150, NULL, 0);
            mid = Make(0, 0, WS_CHILD | WS_DISABLED, 0, 0, 200, 150, top, 0);
            leaf = mid;
            Expect = NULL;
            Plain = FALSE;
            break;
        default:
            other = Make(0, 0, WS_POPUP, 200, 200, 200, 150, NULL, 0);
            top = Make(0, WS_EX_LAYERED | WS_EX_TRANSPARENT, WS_POPUP, 200, 200, 200, 150, NULL, 0);
            if (top)
                SetLayeredWindowAttributes(top, 0, 255, LWA_ALPHA);
            leaf = top;
            Expect = other;
            break;
    }
    ok(top != NULL && leaf != NULL, "%s: windows not created\n", ChainName[ch]);
    if (!top || !leaf)
        goto Cleanup;
    Names[0] = top; Names[1] = mid; Names[2] = leaf; Names[3] = other;

    ClickAt(&Got, &Wfp);
    if (Plain)
    {
        ok(Got == Expect, "%s: the button down went to %s (%p), expected %p\n", ChainName[ch], Who(Got, Names, Labels, 4), Got, Expect);
        ok(Wfp == Expect, "%s: WindowFromPoint is %s (%p), expected %p\n", ChainName[ch], Who(Wfp, Names, Labels, 4), Wfp, Expect);
    }
    else
    {
        trace("%s: button down to %s, WindowFromPoint is %s\n", ChainName[ch], Who(Got, Names, Labels, 4), Who(Wfp, Names, Labels, 4));
    }

Cleanup:
    if (leaf && leaf != top && leaf != mid) Destroy(leafWho, leaf);
    if (mid && mid != top) Destroy(midWho, mid);
    Destroy(topWho, top);
    Destroy(otherWho, other);
    Pump(10);
}

START_TEST(MouseHitTestChains)
{
    WNDCLASSW wc = { 0 };
    int ch;

    wc.lpfnWndProc = ChainProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = g_class;
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed\n");

    g_evt = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_bready = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_bthread = CreateThread(NULL, 0, SecondThread, NULL, 0, &g_btid);
    ok(g_bthread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (!g_bthread)
        return;
    WaitPump(g_bready);

    for (ch = 0; ch < CH_COUNT; ch++)
        Chain(ch);

    PostThreadMessageW(g_btid, WM_QUIT, 0, 0);
    WaitForSingleObject(g_bthread, 3000);
    CloseHandle(g_bthread);
    CloseHandle(g_evt);
    CloseHandle(g_bready);
    UnregisterClassW(g_class, GetModuleHandleW(NULL));
}
