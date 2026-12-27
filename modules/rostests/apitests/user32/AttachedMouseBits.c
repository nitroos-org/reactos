/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A thread of a shared input queue that leaves mouse input to another thread keeps no report of it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka
 */

#include "precomp.h"

/*
 * One input queue, three threads: this one owns it, B has a top-level window, C a child of that window under the
 * pointer. First a move arrives while nobody looks: C has it as new and queued input before it looks, B has none
 * (Windows 10, measured). Then a button press and a move arrive while nobody looks. B looks first and has to leave them
 * to C. After C has taken both, B has no mouse input. The owner of the queue has no report of a move that C took, nor
 * of one that B reads first on a strip of the child that lets the pointer through (Windows 10, measured). While
 * another move for a window of the owner waits behind a key, the owner keeps its report when C takes the first.
 */

static HANDLE Ready, Done, BLook, BReport, CTake, Stop;
static HWND Top, Child;
static DWORD IdOwner, IdB, IdC;
static DWORD Status, Waited, MoveStatusB, MoveStatusC, MoveStatusOwner;
static LONG Downs, Moves;

static LRESULT CALLBACK ChildProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    /* nothing of the child is passed on to the parent's thread */
    if (msg == WM_MOUSEACTIVATE)
        return MA_NOACTIVATE;
    if (msg == WM_SETCURSOR)
        return TRUE;
    /* the left 60 pixels of the child let the pointer through */
    if (msg == WM_NCHITTEST)
    {
        RECT rc;

        GetWindowRect(hwnd, &rc);
        if ((short)LOWORD(lp) < rc.left + 60)
            return HTTRANSPARENT;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL Ours(HWND hwnd)
{
    DWORD pid = 0;

    return hwnd && GetWindowThreadProcessId(hwnd, &pid) && pid == GetCurrentProcessId();
}

static void Drain(void)
{
    MSG m;

    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&m);
}

/* TRUE when the event is set; messages are retrieved until then */
static BOOL Pump(HANDLE event)
{
    HANDLE handles[2];
    DWORD r;

    handles[0] = event;
    handles[1] = Stop;
    for (;;)
    {
        Drain();
        r = MsgWaitForMultipleObjects(2, handles, FALSE, 3000, QS_ALLINPUT);
        if (r == WAIT_OBJECT_0)
            return TRUE;
        if (r != WAIT_OBJECT_0 + 2)
            return FALSE;
    }
}

static DWORD WINAPI ThreadB(void *arg)
{
    MSG m;

    Top = CreateWindowExW(WS_EX_TOPMOST, L"static", L"b", WS_POPUP | WS_BORDER | WS_VISIBLE, 220, 140, 240, 180,
                          NULL, NULL, NULL, NULL);
    SetForegroundWindow(Top);
    Drain();
    SetEvent(Ready);
    if (!Pump(BLook))
        return 0;
    SetEvent(Done);
    /* from here the queue is read only where the case reads it */
    if (WaitForSingleObject(BReport, 3000) != WAIT_OBJECT_0)
        return 0;
    MoveStatusB = GetQueueStatus(QS_MOUSE);
    SetEvent(Done);
    if (WaitForSingleObject(BLook, 3000) != WAIT_OBJECT_0)
        return 0;
    PeekMessageW(&m, NULL, WM_MOUSEFIRST, WM_MOUSELAST, PM_NOREMOVE);
    SetEvent(Done);
    if (WaitForSingleObject(BReport, 3000) != WAIT_OBJECT_0)
        return 0;
    Status = GetQueueStatus(QS_MOUSE);
    Waited = MsgWaitForMultipleObjectsEx(0, NULL, 200, QS_MOUSE, MWMO_INPUTAVAILABLE);
    SetEvent(Done);
    if (!Pump(BLook))
        return 0;
    SetEvent(Done);
    if (WaitForSingleObject(BReport, 3000) != WAIT_OBJECT_0)
        return 0;
    Drain();
    SetEvent(Done);
    if (!Pump(BLook))
        return 0;
    SetEvent(Done);
    if (WaitForSingleObject(BReport, 3000) != WAIT_OBJECT_0)
        return 0;
    Pump(Stop);
    return 0;
}

static DWORD WINAPI ThreadC(void *arg)
{
    MSG m;

    Child = CreateWindowExW(WS_EX_NOPARENTNOTIFY, L"AttachedMouseBits", L"", WS_CHILD | WS_VISIBLE, 20, 20, 200, 140,
                            Top, NULL, GetModuleHandleW(NULL), NULL);
    Drain();
    SetEvent(Ready);
    if (!Pump(CTake))
        return 0;
    SetEvent(Done);
    if (WaitForSingleObject(CTake, 3000) != WAIT_OBJECT_0)
        return 0;
    MoveStatusC = GetQueueStatus(QS_MOUSE);
    Drain();
    SetEvent(Done);
    if (WaitForSingleObject(CTake, 3000) != WAIT_OBJECT_0)
        return 0;
    while (PeekMessageW(&m, NULL, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE))
    {
        if (m.hwnd == Child && m.message == WM_LBUTTONDOWN) Downs++;
        if (m.hwnd == Child && m.message == WM_MOUSEMOVE) Moves++;
    }
    SetEvent(Done);
    if (!Pump(CTake))
        return 0;
    SetEvent(Done);
    if (WaitForSingleObject(CTake, 3000) != WAIT_OBJECT_0)
        return 0;
    Drain();
    SetEvent(Done);
    if (!Pump(CTake))
        return 0;
    SetEvent(Done);
    if (WaitForSingleObject(CTake, 3000) != WAIT_OBJECT_0)
        return 0;
    PeekMessageW(&m, Child, WM_MOUSEMOVE, WM_MOUSEMOVE, PM_REMOVE);
    SetEvent(Done);
    Pump(Stop);
    return 0;
}

static BOOL OverChild(POINT pt)
{
    return Ours(GetForegroundWindow()) && WindowFromPoint(pt) == Child && Ours(Child);
}

static BOOL Button(POINT pt, DWORD flags)
{
    INPUT in = { INPUT_MOUSE };

    if (!OverChild(pt))
        return FALSE;
    in.mi.dwFlags = flags;
    return SendInput(1, &in, sizeof(in)) == 1;
}

static BOOL Wait(HANDLE event)
{
    return WaitForSingleObject(event, 3000) == WAIT_OBJECT_0;
}

/* A move for C, a key and a move for a window of the owner wait; C takes the first move */
static void OwnMoveBehindKey(POINT pt)
{
    HWND own;
    POINT at = { 560, 230 };
    INPUT key[2] = { { INPUT_KEYBOARD }, { INPUT_KEYBOARD } };
    DWORD status;

    own = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"AttachedMouseBits", L"o", WS_POPUP | WS_BORDER,
                          480, 190, 100, 80, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ShowWindow(own, SW_SHOWNOACTIVATE);
    Sleep(200);
    Drain();

    SetEvent(BLook);
    ok(Wait(Done), "B did not stop for the key\n");
    SetEvent(CTake);
    ok(Wait(Done), "C did not stop for the key\n");
    Drain();
    GetQueueStatus(QS_ALLINPUT);

    key[0].ki.wVk = key[1].ki.wVk = VK_F24;
    key[1].ki.dwFlags = KEYEVENTF_KEYUP;
    if (OverChild(pt) && WindowFromPoint(at) == own)
    {
        SetCursorPos(pt.x, pt.y);
        Sleep(200);
        ok(SendInput(2, key, sizeof(key[0])) == 2, "the key was not sent\n");
        Sleep(200);
        SetCursorPos(at.x, at.y);
        Sleep(200);
        SetEvent(CTake);
        ok(Wait(Done), "C did not take the first move\n");
        status = GetQueueStatus(QS_MOUSE);
        ok(HIWORD(status) & QS_MOUSEMOVE, "the owner's GetQueueStatus %08lx\n", status);
    }
    else
    {
        SetEvent(CTake);
        ok(Wait(Done), "C did not go on\n");
        skip("the windows of the test are not under the points\n");
    }
    SetEvent(BReport);
    Drain();
    DestroyWindow(own);
}

START_TEST(AttachedMouseBits)
{
    WNDCLASSW wc = { 0 };
    HANDLE b = NULL, c = NULL;
    POINT old, pt = { 340, 230 }, next = { 346, 234 }, strip = { 270, 230 };
    BOOL Pressed = FALSE;
    MSG m;

    wc.lpfnWndProc = ChildProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"AttachedMouseBits";
    RegisterClassW(&wc);
    Ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    Done = CreateEventW(NULL, FALSE, FALSE, NULL);
    BLook = CreateEventW(NULL, FALSE, FALSE, NULL);
    BReport = CreateEventW(NULL, FALSE, FALSE, NULL);
    CTake = CreateEventW(NULL, FALSE, FALSE, NULL);
    Stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    IdOwner = GetCurrentThreadId();
    PeekMessageW(&m, NULL, 0, 0, PM_NOREMOVE);
    GetCursorPos(&old);

    b = CreateThread(NULL, 0, ThreadB, NULL, 0, &IdB);
    if (!b || !Wait(Ready) || !AttachThreadInput(IdB, IdOwner, TRUE))
    {
        skip("no attached thread\n");
        goto cleanup;
    }
    c = CreateThread(NULL, 0, ThreadC, NULL, 0, &IdC);
    if (!c || !Wait(Ready))
    {
        skip("no child window\n");
        goto cleanup;
    }
    Drain();
    if (!OverChild(pt))
    {
        skip("the child is not under the point, or not in the foreground\n");
        goto cleanup;
    }
    SetCursorPos(pt.x, pt.y);
    Sleep(200);
    Drain();

    /* both threads stop reading their queue */
    SetEvent(BLook);
    ok(Wait(Done), "B did not stop\n");
    SetEvent(CTake);
    ok(Wait(Done), "C did not stop\n");

    /* a move alone */
    if (OverChild(next))
        SetCursorPos(next.x, next.y);
    Sleep(200);
    SetEvent(CTake);
    ok(Wait(Done), "C did not report the move\n");
    SetEvent(BReport);
    ok(Wait(Done), "B did not report the move\n");
    MoveStatusOwner = GetQueueStatus(QS_MOUSE);
    ok(!(MoveStatusOwner & MAKELONG(QS_MOUSEMOVE, QS_MOUSEMOVE)), "the owner's GetQueueStatus %08lx\n", MoveStatusOwner);
    ok((MoveStatusC & MAKELONG(QS_MOUSEMOVE, QS_MOUSEMOVE)) == MAKELONG(QS_MOUSEMOVE, QS_MOUSEMOVE),
       "C's GetQueueStatus before it looks %08lx\n", MoveStatusC);
    ok(!(MoveStatusB & MAKELONG(QS_MOUSE, QS_MOUSE)), "B's GetQueueStatus %08lx\n", MoveStatusB);

    if (!Button(next, MOUSEEVENTF_LEFTDOWN))
    {
        skip("the button was not pressed\n");
        goto cleanup;
    }
    Pressed = TRUE;
    if (OverChild(pt))
        SetCursorPos(pt.x, pt.y);
    Sleep(200);

    SetEvent(BLook);
    ok(Wait(Done), "B did not look\n");
    SetEvent(CTake);
    ok(Wait(Done), "C did not take the input\n");
    SetEvent(BReport);
    ok(Wait(Done), "B did not report\n");

    ok(Downs == 1, "C got %ld button presses\n", Downs);
    ok(Moves >= 1, "C got no move\n");
    ok(!(HIWORD(Status) & QS_MOUSE), "B still has mouse input: GetQueueStatus %08lx\n", Status);
    ok(Waited == WAIT_TIMEOUT, "B's wait for available mouse input returned %lu\n", Waited);

    Pressed = !Button(pt, MOUSEEVENTF_LEFTUP);
    ok(!Pressed, "the button was not released\n");

    /* a move onto the strip that lets the pointer through: B reads first */
    Sleep(200);
    SetEvent(BLook);
    ok(Wait(Done), "B did not stop again\n");
    SetEvent(CTake);
    ok(Wait(Done), "C did not stop again\n");
    Drain();
    GetQueueStatus(QS_MOUSE);
    if (Ours(GetForegroundWindow()) && Ours(WindowFromPoint(strip)))
    {
        SetCursorPos(strip.x, strip.y);
        Sleep(200);
        SetEvent(BReport);
        ok(Wait(Done), "B did not read\n");
        MoveStatusOwner = GetQueueStatus(QS_MOUSE);
        ok(!(MoveStatusOwner & MAKELONG(QS_MOUSEMOVE, QS_MOUSEMOVE)), "the owner's GetQueueStatus %08lx\n",
           MoveStatusOwner);
        SetEvent(CTake);
        ok(Wait(Done), "C did not read\n");
    }
    else
    {
        skip("the strip is not over a window of the test\n");
    }
    OwnMoveBehindKey(pt);

cleanup:
    /* a button this test pressed does not stay down, wherever the pointer is now */
    if (Pressed)
    {
        INPUT up = { INPUT_MOUSE };

        up.mi.dwFlags = MOUSEEVENTF_LEFTUP;
        SendInput(1, &up, sizeof(up));
    }
    SetCursorPos(old.x, old.y);
    SetEvent(Stop);
    if (c)
    {
        ok(Wait(c), "C did not end\n");
        CloseHandle(c);
    }
    if (b)
    {
        ok(Wait(b), "B did not end\n");
        CloseHandle(b);
    }
    CloseHandle(Ready);
    CloseHandle(Done);
    CloseHandle(BLook);
    CloseHandle(BReport);
    CloseHandle(CTake);
    CloseHandle(Stop);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
