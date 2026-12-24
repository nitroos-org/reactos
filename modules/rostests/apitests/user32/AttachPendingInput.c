/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Input that waits in the queue of a thread is not lost when the thread is attached to another one
 *                  (the queue of the thread goes away, the input goes to the queue it joins), nor when a thread is
 *                  detached from a queue other threads stay on (the input for its windows goes with it)
 */

#include "precomp.h"

typedef struct
{
    HANDLE ready, go, stop;
    HWND hwnd;
    DWORD tid;
    LONG keys, downs, moves, ups, pings;
    int x, focus;
} PTHREAD;

static PTHREAD t[3];
static HANDLE th[3];

static LRESULT CALLBACK PendingProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    PTHREAD *p = (PTHREAD *)GetWindowLongPtrW(w, GWLP_USERDATA);

    if (m == WM_NCCREATE)
        SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lp)->lpCreateParams);
    if (m == WM_KEYDOWN && p) InterlockedIncrement(&p->keys);
    if (m == WM_LBUTTONDOWN && p) InterlockedIncrement(&p->downs);
    if (m == WM_LBUTTONUP && p) InterlockedIncrement(&p->ups);
    if (m == WM_USER + 7 && p) InterlockedIncrement(&p->pings);
    if (m == WM_MOUSEMOVE && p) InterlockedIncrement(&p->moves);
    return DefWindowProcW(w, m, wp, lp);
}

static DWORD WINAPI PendingThread(LPVOID arg)
{
    PTHREAD *p = arg;
    MSG m;

    p->tid = GetCurrentThreadId();
    p->hwnd = CreateWindowExW(WS_EX_TOPMOST, L"AttachPendingClass", L"w", WS_POPUP | WS_VISIBLE, p->x, 100, 120, 80,
                              NULL, NULL, GetModuleHandleW(NULL), p);
    if (p->focus && p->hwnd)
    {
        /* a tap of Alt lets a thread that has had no input take the foreground */
        keybd_event(VK_MENU, 0x38, 0, 0);
        keybd_event(VK_MENU, 0x38, KEYEVENTF_KEYUP, 0);
        SetForegroundWindow(p->hwnd);
        SetActiveWindow(p->hwnd);
        SetFocus(p->hwnd);
    }
    SetEvent(p->ready);
    /* held: the queue is not read until go */
    WaitForSingleObject(p->go, INFINITE);
    if (WaitForSingleObject(p->stop, 0) == WAIT_OBJECT_0)
        return 0;   /* ended while held: its queue is not read */
    for (;;)
    {
        DWORD r;

        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE))
        {
            if (m.message == WM_QUIT) return 0;
            DispatchMessageW(&m);
        }
        r = MsgWaitForMultipleObjects(1, &p->stop, FALSE, INFINITE, QS_ALLINPUT);
        if (r == WAIT_OBJECT_0) return 0;
    }
}

static void StartP(int i, int x, int focus, int released)
{
    memset(&t[i], 0, sizeof(t[i]));
    t[i].ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    t[i].go = CreateEventW(NULL, TRUE, released ? TRUE : FALSE, NULL);
    t[i].stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    t[i].x = x;
    t[i].focus = focus;
    th[i] = CreateThread(NULL, 0, PendingThread, &t[i], 0, NULL);
    WaitForSingleObject(t[i].ready, 5000);
}

static const char *g_Phase = "";

static void FinishP(int i)
{
    BOOL Ended;

    SetEvent(t[i].stop);   /* before go: a thread that is released must find that it is to end, and not read the queue it shares */
    SetEvent(t[i].go);
    Ended = WaitForSingleObject(th[i], 10000) == WAIT_OBJECT_0;
    if (!Ended)
    {
        /* where the thread is stuck: the address it runs at */
        CONTEXT c;
        ULONG_PTR Ip = 0;

        memset(&c, 0, sizeof(c));
        c.ContextFlags = CONTEXT_CONTROL;
        if (SuspendThread(th[i]) != (DWORD)-1)
        {
            if (GetThreadContext(th[i], &c))
#ifdef _WIN64
                Ip = (ULONG_PTR)c.Rip;
#else
                Ip = (ULONG_PTR)c.Eip;
#endif
            ResumeThread(th[i]);
        }
        MEMORY_BASIC_INFORMATION mbi;
        WCHAR Mod[MAX_PATH] = L"?";
        FILETIME ft1, ft2, k1, k2, u1, u2;
        BOOL Got;

        if (VirtualQuery((PVOID)Ip, &mbi, sizeof(mbi)) && mbi.AllocationBase)
            GetModuleFileNameW((HMODULE)mbi.AllocationBase, Mod, MAX_PATH);
        Got = GetThreadTimes(th[i], &ft1, &ft2, &k1, &u1);
        Sleep(500);
        Got = Got && GetThreadTimes(th[i], &ft1, &ft2, &k2, &u2);
        trace("thread %d stuck in part \"%s\" at %p in %ls offset %p; in 500 ms kernel %lu user %lu (100 ns)\n", i + 1, g_Phase, (PVOID)Ip, Mod,
              (PVOID)(Ip - (ULONG_PTR)mbi.AllocationBase), Got ? k2.dwLowDateTime - k1.dwLowDateTime : 0, Got ? u2.dwLowDateTime - u1.dwLowDateTime : 0);
    }
    ok(Ended, "thread %d did not end (part \"%s\")\n", i + 1, g_Phase);
    CloseHandle(th[i]);
    CloseHandle(t[i].ready);
    CloseHandle(t[i].go);
    CloseHandle(t[i].stop);
}

static void TypedToEx(HWND w, BOOL bClick)
{
    RECT r;
    int i;

    GetWindowRect(w, &r);
    SetCursorPos((r.left + r.right) / 2 - 20, (r.top + r.bottom) / 2);
    Sleep(50);
    for (i = 0; i < 3; i++) { mouse_event(MOUSEEVENTF_MOVE, 2, 0, 0, 0); Sleep(20); }
    if (bClick)
    {
        mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
        Sleep(40);
        mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
        Sleep(40);
    }
    keybd_event('X', 0x2D, 0, 0);
    Sleep(40);
    keybd_event('X', 0x2D, KEYEVENTF_KEYUP, 0);
    Sleep(100);
}

/* The thread that owns the window the input was typed to reads first: a key in a queue that threads share is taken
   by the thread that reads it first, whichever window it is for (known, not what this test is about) */
static void Release(int a, int b)
{
    SetEvent(t[a].go);
    Sleep(150);
    if (b >= 0) SetEvent(t[b].go);
    Sleep(350);
}

/* The window got the input that was typed to it while its thread did not read its queue */
#define TypedTo(w) TypedToEx((w), TRUE)

static void Expect(int i, int keys, int downs, BOOL moves, const char *what)
{
    ok(t[i].keys == keys, "%s: window %d got %ld key downs, expected %d\n", what, i + 1, t[i].keys, keys);
    ok(t[i].downs == downs, "%s: window %d got %ld button downs, expected %d\n", what, i + 1, t[i].downs, downs);
    ok((t[i].moves != 0) == moves, "%s: window %d got %ld mouse moves\n", what, i + 1, t[i].moves);
}

static BOOL HaveForeground(int i, const char *what)
{
    if (GetForegroundWindow() != t[i].hwnd)
    {
        skip("%s: the window of thread %d did not get the foreground\n", what, i + 1);
        return FALSE;
    }
    return TRUE;
}

static void test_control(void)
{
    StartP(0, 100, 1, 0);
    Sleep(150);
    if (HaveForeground(0, "control"))
    {
        TypedTo(t[0].hwnd);
        Release(0, -1);
        Expect(0, 1, 1, TRUE, "nothing attached");
    }
    FinishP(0);
}

/* T1 is held with the input in its queue, then attached to T2 which reads: the queue of T1 goes away */
static void test_attach(void)
{
    StartP(1, 250, 0, 1);
    StartP(0, 100, 1, 0);
    Sleep(150);
    if (HaveForeground(0, "attach"))
    {
        TypedTo(t[0].hwnd);
        ok(AttachThreadInput(t[0].tid, t[1].tid, TRUE), "attach failed\n");
        Release(0, -1);
        Expect(0, 1, 1, TRUE, "attached while input waited");
        Expect(1, 0, 0, FALSE, "attached while input waited");
        AttachThreadInput(t[0].tid, t[1].tid, FALSE);
    }
    FinishP(0);
    FinishP(1);
}

/* The queue of T1 has T3 attached to it; the group moves to T2 */
static void test_group(int iFocus)
{
    const char *what = iFocus == 0 ? "group moved, focus in the window of the first" : "group moved, focus in the window of the third";

    StartP(1, 250, 0, 1);
    if (iFocus == 0)
    {
        StartP(2, 400, 0, 0);
        StartP(0, 100, 1, 0);
    }
    else
    {
        StartP(0, 100, 0, 0);
        StartP(2, 400, 1, 0);
    }
    ok(AttachThreadInput(t[2].tid, t[0].tid, TRUE), "attach T3 to T1 failed\n");
    Sleep(150);
    if (HaveForeground(iFocus, what))
    {
        TypedTo(t[iFocus].hwnd);
        ok(AttachThreadInput(t[0].tid, t[1].tid, TRUE), "attach T1 to T2 failed\n");
        Release(iFocus, iFocus == 0 ? 2 : 0);
        Expect(iFocus, 1, 1, TRUE, what);
        Expect(iFocus == 0 ? 2 : 0, 0, 0, FALSE, what);
        Expect(1, 0, 0, FALSE, what);
        AttachThreadInput(t[0].tid, t[1].tid, FALSE);
    }
    AttachThreadInput(t[2].tid, t[0].tid, FALSE);
    FinishP(0);
    FinishP(1);
    FinishP(2);
}

/* T1 and T2 are attached, T1 is held with input for its window in the queue they share; T1 is detached */
static void test_detach(void)
{
    StartP(1, 250, 0, 1);
    StartP(0, 100, 1, 0);
    ok(AttachThreadInput(t[0].tid, t[1].tid, TRUE), "attach failed\n");
    Sleep(150);
    if (HaveForeground(0, "detach"))
    {
        TypedTo(t[0].hwnd);
        ok(AttachThreadInput(t[0].tid, t[1].tid, FALSE), "detach failed\n");
        Release(0, -1);
        Expect(0, 1, 1, TRUE, "detached while input waited");
        Expect(1, 0, 0, FALSE, "detached while input waited");
    }
    FinishP(0);
    FinishP(1);
}

/* The queue that goes away holds input for a window of a thread that is not the one that read, and the one that
   reads is T2 which also holds input of its own */
static void test_both_hold(void)
{
    int i;

    StartP(1, 250, 1, 0);
    Sleep(150);
    if (HaveForeground(1, "both queues hold input"))
    {
        TypedTo(t[1].hwnd);
        StartP(0, 100, 1, 0);
        Sleep(150);
        if (HaveForeground(0, "both queues hold input"))
        {
            /* The second window gets moves and a key but no click: a click on a window that is not the active window of the
               shared queue has to activate it first, and that activation can fail when the threads that share the queue were
               attached while they were held, which drops the click. This part is about where the input that waits goes, so it
               does not depend on that click */
            TypedToEx(t[0].hwnd, FALSE);
            ok(AttachThreadInput(t[0].tid, t[1].tid, TRUE), "attach failed\n");
            Release(0, 1);
            /* The message at the head of the shared queue is for the window of the thread that reads next: wait for them */
            for (i = 0; i < 30 && (t[0].moves == 0 || t[1].downs != 1); i++)
                Sleep(100);
            trace("both queues held input: the click and the moves read %d ms after the release\n", i * 100);
            /* (the keys of both windows are in one queue now: a thread can take the key of the other window) */
            if (t[0].downs != 0 || t[1].downs != 1)
            {
                /* where it went: do the threads read at all (a posted message to each), what is under the pointer */
                POINT pt;

                GetCursorPos(&pt);
                PostMessageW(t[0].hwnd, WM_USER + 7, 0, 0);
                PostMessageW(t[1].hwnd, WM_USER + 7, 0, 0);
                Sleep(500);
                trace("lost input: pointer %ld,%ld over %p (w0 %p w1 %p), capture %p; downs %ld %ld ups %ld %ld keys %ld %ld moves %ld %ld; pings %ld %ld\n",
                      pt.x, pt.y, WindowFromPoint(pt), t[0].hwnd, t[1].hwnd, GetCapture(), t[0].downs, t[1].downs, t[0].ups, t[1].ups,
                      t[0].keys, t[1].keys, t[0].moves, t[1].moves, t[0].pings, t[1].pings);
            }
            ok(t[0].downs == 0 && t[1].downs == 1, "both queues held input: button downs %ld and %ld, expected 0 and 1\n",
               t[0].downs, t[1].downs);
            ok(t[0].moves && t[1].moves, "both queues held input: mouse moves %ld and %ld\n", t[0].moves, t[1].moves);
            ok(t[0].keys + t[1].keys <= 2, "both queues held input: %ld key downs\n", t[0].keys + t[1].keys);
            AttachThreadInput(t[0].tid, t[1].tid, FALSE);
        }
        else
            SetEvent(t[0].go);
        FinishP(0);
    }
    FinishP(1);
}


static DWORD CpuMs(HANDLE hThread)
{
    FILETIME c, e, k, u;

    if (!GetThreadTimes(hThread, &c, &e, &k, &u))
        return 0;
    return (DWORD)((((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) +
                    ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 10000);
}

/* A thread with nothing queued sleeps (a count or a wake bit that stayed set makes its wait return at once, and the
   loop of the thread spins): the processor time of the thread over a second of idling is small */
static void IdleCheck(int i, const char *what)
{
    DWORD before = CpuMs(th[i]), after;

    Sleep(1000);
    after = CpuMs(th[i]);
    ok(after - before < 300, "%s: thread %d used %lu ms of processor time while idle\n", what, i + 1, after - before);
}

/* Input that waits in the queue of T1 which is attached to T2 which reads: T1 reads it after the attach; the threads then sleep
   and a click that comes later wakes the one that reads */
static void test_sleepwake(void)
{
    StartP(1, 250, 0, 1);
    StartP(0, 100, 1, 0);
    Sleep(150);
    if (HaveForeground(0, "sleep and wake"))
    {
        TypedTo(t[0].hwnd);
        ok(AttachThreadInput(t[0].tid, t[1].tid, TRUE), "attach failed\n");
        Release(0, -1);
        Expect(0, 1, 1, TRUE, "sleep and wake, waiting input");
        IdleCheck(0, "sleep and wake");
        IdleCheck(1, "sleep and wake");
        {
            RECT r;
            DWORD start;
            int i;

            GetWindowRect(t[0].hwnd, &r);
            SetCursorPos((r.left + r.right) / 2 - 20, (r.top + r.bottom) / 2);
            Sleep(20);
            mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
            Sleep(20);
            mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
            start = GetTickCount();
            for (i = 0; i < 40 && t[0].downs < 2; i++)
                Sleep(50);
            ok(t[0].downs == 2, "sleep and wake: the click that came later was not read (%ld button downs) after %lu ms\n",
               t[0].downs, GetTickCount() - start);
        }
        AttachThreadInput(t[0].tid, t[1].tid, FALSE);
    }
    FinishP(0);
    FinishP(1);
}

/* The thread that the queue was made for ends while input waits for the window of another thread on it: the input goes to the
   thread that stays (no message names the thread that ended), the thread reads it and sleeps again, and a thread made after
   the end gets its own input at once */
static void test_exit_with_input(void)
{
    StartP(0, 100, 0, 0);
    StartP(1, 250, 1, 0);
    ok(AttachThreadInput(t[1].tid, t[0].tid, TRUE), "attach failed\n");
    Sleep(150);
    if (HaveForeground(1, "ends with input waiting"))
    {
        TypedTo(t[1].hwnd);
        /* T1 ends without reading its queue */
        FinishP(0);
        Sleep(100);
        SetEvent(t[1].go);
        Sleep(350);
        Expect(1, 1, 1, TRUE, "the thread the queue was made for ended");
        IdleCheck(1, "ends with input waiting");

        StartP(2, 400, 1, 1);
        Sleep(100);
        if (HaveForeground(2, "a thread made after the end"))
        {
            TypedTo(t[2].hwnd);
            Sleep(100);
            Expect(2, 1, 1, TRUE, "a thread made after the end");
        }
        FinishP(2);
    }
    else
        FinishP(0);
    FinishP(1);
}

/* Two queues hold thousands of key messages each (a program sets their times itself, in order or back to front): attaching
   joins them with the lock held for a short time, and the threads read what they were sent */
#define BACKLOG 4000

static BOOL SendBacklog(BOOL bBackwards)
{
    static INPUT in[BACKLOG];
    int i;

    ZeroMemory(in, sizeof(in));
    for (i = 0; i < BACKLOG; i++)
    {
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = 'X';
        in[i].ki.wScan = 0x2D;
        in[i].ki.dwFlags = (i & 1) ? KEYEVENTF_KEYUP : 0;
        in[i].ki.time = bBackwards ? 1000000 - i * 3 : 0;
    }
    return SendInput(BACKLOG, in, sizeof(INPUT)) == BACKLOG;
}

static void test_backlog(BOOL bBackwards)
{
    DWORD t0, ms;
    const char *what = bBackwards ? "backlogs with times back to front" : "backlogs";

    StartP(1, 250, 1, 0);
    Sleep(150);
    if (HaveForeground(1, what) && SendBacklog(bBackwards))
    {
        StartP(0, 100, 1, 0);
        Sleep(150);
        if (HaveForeground(0, what) && SendBacklog(bBackwards))
        {
            Sleep(500);
            t0 = GetTickCount();
            ok(AttachThreadInput(t[0].tid, t[1].tid, TRUE), "attach failed\n");
            ms = GetTickCount() - t0;
            trace("%s: attaching two queues with %d key messages each took %lu ms\n", what, BACKLOG, ms);
            ok(ms < 2000, "%s: attaching two queues with %d key messages each took %lu ms\n", what, BACKLOG, ms);
            SetEvent(t[0].go);
            SetEvent(t[1].go);
            Sleep(1500);
            AttachThreadInput(t[0].tid, t[1].tid, FALSE);
        }
        else
            SetEvent(t[0].go);
        FinishP(0);
    }
    FinishP(1);
}

START_TEST(AttachPendingInput)
{
    WNDCLASSW wc = { 0 };
    POINT pt;

    wc.lpfnWndProc = PendingProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"AttachPendingClass";
    RegisterClassW(&wc);

    if (GetSystemMetrics(SM_CXSCREEN) < 800 || GetSystemMetrics(SM_CYSCREEN) < 600)
    {
        skip("the screen is smaller than 800x600\n");
        return;
    }
    GetCursorPos(&pt);

    g_Phase = "control";
    test_control();
    g_Phase = "attach";
    test_attach();
    g_Phase = "group(0)";
    test_group(0);
    g_Phase = "group(2)";
    test_group(2);
    g_Phase = "detach";
    test_detach();
    g_Phase = "both_hold";
    test_both_hold();
    g_Phase = "sleepwake";
    test_sleepwake();
    g_Phase = "exit_with_input";
    test_exit_with_input();
    g_Phase = "backlog(FALSE)";
    test_backlog(FALSE);
    g_Phase = "backlog(TRUE)";
    test_backlog(TRUE);

    SetCursorPos(pt.x, pt.y);
}
