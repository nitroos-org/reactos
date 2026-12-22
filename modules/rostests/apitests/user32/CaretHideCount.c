/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A caret stays hidden until ShowCaret, and HideCaret/ShowCaret calls are counted
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10: a caret that was created and never shown stays hidden through paint cycles of its
 * window, one ShowCaret does not undo two HideCaret calls, and the second ShowCaret shows it.
 * From the documentation of CreateCaret, ShowCaret and HideCaret only (not measured): a new caret is hidden,
 * hiding is cumulative, and ShowCaret on a shown caret does not count below zero (extra ShowCaret calls do
 * not stack). The caret of a child window of another thread stays shown when the parent scrolls: the contract
 * of this system, not measured.
 */

#include "precomp.h"

#define CARET_X 20
#define CARET_Y 20

/* The caret inverts what is under it: a pixel inside its first column */
static COLORREF CaretPixel(HWND Window)
{
    HDC Dc = GetDC(Window);
    COLORREF Pixel = GetPixel(Dc, CARET_X, CARET_Y + 5);

    ReleaseDC(Window, Dc);
    return Pixel;
}

static void Pump(DWORD Ms)
{
    DWORD End = GetTickCount() + Ms;
    MSG Msg;

    while ((LONG)(End - GetTickCount()) > 0)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
    }
}

static BOOL ReportsBlinking(HWND Window, HWND *pCaretWindow)
{
    GUITHREADINFO Info = { sizeof(Info) };

    ok(GetGUIThreadInfo(GetCurrentThreadId(), &Info), "GetGUIThreadInfo failed: %lu\n", GetLastError());
    if (pCaretWindow)
        *pCaretWindow = Info.hwndCaret;
    return (Info.flags & GUI_CARETBLINKING) != 0;
}

/* Watch the pixel for Ms milliseconds: is it ever different from Base, is it ever equal to Base */
static void Watch(HWND Window, COLORREF Base, DWORD Ms, BOOL *pChanged, BOOL *pBase)
{
    DWORD End = GetTickCount() + Ms;

    *pChanged = FALSE;
    *pBase = FALSE;
    while ((LONG)(End - GetTickCount()) > 0)
    {
        Pump(10);
        if (CaretPixel(Window) != Base)
            *pChanged = TRUE;
        else
            *pBase = TRUE;
    }
}

typedef struct
{
    HWND Parent, Child;
    HANDLE Ready, Quit;
    DWORD Tid;
} CHILD_THREAD;

static DWORD WINAPI ChildThread(LPVOID Param)
{
    CHILD_THREAD *Ctx = Param;
    MSG Msg;

    Ctx->Tid = GetCurrentThreadId();
    Ctx->Child = CreateWindowExW(0, L"STATIC", L"child", WS_CHILD | WS_VISIBLE, 0, 0, 150, 60, Ctx->Parent, NULL,
                                 GetModuleHandleW(NULL), NULL);
    if (Ctx->Child)
    {
        CreateCaret(Ctx->Child, NULL, 2, 12);
        SetCaretPos(5, 5);
        ShowCaret(Ctx->Child);
    }
    SetEvent(Ctx->Ready);
    while (WaitForSingleObject(Ctx->Quit, 0) == WAIT_TIMEOUT)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
    }
    if (Ctx->Child)
    {
        DestroyCaret();
        DestroyWindow(Ctx->Child);
    }
    return 0;
}

/* Wait for an object while the messages of this thread are served: the child window of the other thread
   sends messages to its parent window, which belongs to this thread */
static DWORD WaitPumping(HANDLE Object, DWORD Ms)
{
    DWORD End = GetTickCount() + Ms, Wait;
    MSG Msg;

    for (;;)
    {
        Wait = MsgWaitForMultipleObjects(1, &Object, FALSE, 10, QS_ALLINPUT);
        if (Wait == WAIT_OBJECT_0)
            return Wait;
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        if ((LONG)(End - GetTickCount()) <= 0)
            return WAIT_TIMEOUT;
    }
}

static BOOL ChildCaretBlinking(CHILD_THREAD *Ctx)
{
    GUITHREADINFO Info = { sizeof(Info) };
    DWORD Tids[2];
    int i;

    Tids[0] = GetCurrentThreadId();
    Tids[1] = Ctx->Tid;
    for (i = 0; i < 2; i++)
    {
        if (GetGUIThreadInfo(Tids[i], &Info) && Info.hwndCaret == Ctx->Child)
            return (Info.flags & GUI_CARETBLINKING) != 0;
    }
    return FALSE;
}

static BOOL ChildCaretRect(CHILD_THREAD *Ctx, RECT *Rect)
{
    GUITHREADINFO Info = { sizeof(Info) };
    DWORD Tids[2];
    int i;

    Tids[0] = GetCurrentThreadId();
    Tids[1] = Ctx->Tid;
    for (i = 0; i < 2; i++)
    {
        if (GetGUIThreadInfo(Tids[i], &Info) && Info.hwndCaret == Ctx->Child)
        {
            *Rect = Info.rcCaret;
            return TRUE;
        }
    }
    return FALSE;
}

/* The caret of a child window of another thread is still shown after the parent scrolled its children, and it
   stays where it is (measured) */
static void TestScrollChildCaret(void)
{
    CHILD_THREAD Ctx = { 0 };
    HANDLE Thread;
    DWORD Wait;
    RECT Before, After;

    Ctx.Parent = CreateWindowExW(WS_EX_TOPMOST, L"STATIC", L"CaretHideCount parent", WS_POPUP | WS_VISIBLE,
                                 10, 10, 200, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!Ctx.Parent)
        return;
    Ctx.Ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    Ctx.Quit = CreateEventW(NULL, TRUE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, ChildThread, &Ctx, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (Thread)
    {
        Wait = WaitPumping(Ctx.Ready, 5000);
        ok(Wait == WAIT_OBJECT_0, "the child thread did not start\n");
        Pump(100);
        if (Wait != WAIT_OBJECT_0 || !Ctx.Child)
        {
            skip("no child window of another thread\n");
        }
        else if (!ChildCaretBlinking(&Ctx))
        {
            skip("the caret of the child window is not reported as blinking\n");
        }
        else
        {
            BOOL HaveRect = ChildCaretRect(&Ctx, &Before);

            ok(ScrollWindowEx(Ctx.Parent, 0, 4, NULL, NULL, NULL, NULL, SW_SCROLLCHILDREN | SW_INVALIDATE) != ERROR,
               "ScrollWindowEx failed: %lu\n", GetLastError());
            Pump(100);
            ok(ChildCaretBlinking(&Ctx), "the caret of the child window is not reported as blinking after the parent scrolled\n");
            ok(HaveRect && ChildCaretRect(&Ctx, &After) && EqualRect(&Before, &After),
               "the caret of the child window moved: %ld,%ld -> %ld,%ld\n",
               Before.left, Before.top, After.left, After.top);
        }
        SetEvent(Ctx.Quit);
        Wait = WaitPumping(Thread, 5000);
        ok(Wait == WAIT_OBJECT_0, "the child thread did not end\n");
        CloseHandle(Thread);
    }
    CloseHandle(Ctx.Ready);
    CloseHandle(Ctx.Quit);
    DestroyWindow(Ctx.Parent);
}

/* A thread without a caret: every call that needs one fails with ERROR_ACCESS_DENIED (measured); GetCaretPos still
   succeeds and reports 0,0 */
static void TestNoCaret(HWND Window)
{
    POINT Pos = { -1, -1 };
    BOOL Ret;

    DestroyCaret();

    SetLastError(0xdeadbeef);
    Ret = HideCaret(NULL);
    ok(!Ret && GetLastError() == ERROR_ACCESS_DENIED, "HideCaret(NULL): %d, error %lu\n", Ret, GetLastError());
    SetLastError(0xdeadbeef);
    Ret = ShowCaret(NULL);
    ok(!Ret && GetLastError() == ERROR_ACCESS_DENIED, "ShowCaret(NULL): %d, error %lu\n", Ret, GetLastError());
    SetLastError(0xdeadbeef);
    Ret = HideCaret(Window);
    ok(!Ret && GetLastError() == ERROR_ACCESS_DENIED, "HideCaret(window): %d, error %lu\n", Ret, GetLastError());
    SetLastError(0xdeadbeef);
    Ret = ShowCaret(Window);
    ok(!Ret && GetLastError() == ERROR_ACCESS_DENIED, "ShowCaret(window): %d, error %lu\n", Ret, GetLastError());
    SetLastError(0xdeadbeef);
    Ret = DestroyCaret();
    ok(!Ret && GetLastError() == ERROR_ACCESS_DENIED, "DestroyCaret: %d, error %lu\n", Ret, GetLastError());
    SetLastError(0xdeadbeef);
    Ret = SetCaretPos(9, 9);
    ok(!Ret && GetLastError() == ERROR_ACCESS_DENIED, "SetCaretPos: %d, error %lu\n", Ret, GetLastError());
    SetLastError(0xdeadbeef);
    Ret = GetCaretPos(&Pos);
    ok(Ret && Pos.x == 0 && Pos.y == 0, "GetCaretPos: %d, %ld,%ld, error %lu\n", Ret, Pos.x, Pos.y, GetLastError());
}

/* BeginPaint and EndPaint of a window that does not own the caret leave the last error alone (measured) and do not
   touch the caret; the owner's paint cycle hides and shows it */
static void TestNonOwnerPaint(void)
{
    PAINTSTRUCT Ps;
    HWND Owner, Other;
    HDC Dc;
    BOOL Ret;

    Owner = CreateWindowExW(WS_EX_TOPMOST, L"STATIC", L"CaretHideCount owner", WS_POPUP | WS_VISIBLE,
                            10, 10, 200, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    Other = CreateWindowExW(WS_EX_TOPMOST, L"STATIC", L"CaretHideCount other", WS_POPUP | WS_VISIBLE,
                            230, 10, 200, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!Owner || !Other)
    {
        skip("no windows\n");
        goto Done;
    }
    Pump(100);
    ok(CreateCaret(Owner, NULL, 3, 14), "CreateCaret failed: %lu\n", GetLastError());
    SetCaretPos(6, 6);
    ShowCaret(Owner);
    ok(ReportsBlinking(Owner, NULL), "the caret is not reported as blinking\n");

    SetLastError(0);
    Dc = BeginPaint(Other, &Ps);
    ok(Dc != NULL, "BeginPaint failed\n");
    ok(GetLastError() == 0, "BeginPaint of a window without the caret: error %lu\n", GetLastError());
    ok(ReportsBlinking(Owner, NULL), "BeginPaint of another window hid the caret\n");
    SetLastError(0);
    Ret = EndPaint(Other, &Ps);
    ok(Ret, "EndPaint failed\n");
    ok(GetLastError() == 0, "EndPaint of a window without the caret: error %lu\n", GetLastError());
    ok(ReportsBlinking(Owner, NULL), "EndPaint of another window changed the caret\n");

    Dc = BeginPaint(Owner, &Ps);
    ok(Dc != NULL, "BeginPaint failed\n");
    ok(!ReportsBlinking(Owner, NULL), "BeginPaint of the owner did not hide the caret\n");
    EndPaint(Owner, &Ps);
    ok(ReportsBlinking(Owner, NULL), "EndPaint of the owner did not show the caret\n");

    DestroyCaret();
Done:
    if (Other)
        DestroyWindow(Other);
    if (Owner)
        DestroyWindow(Owner);
}

START_TEST(CaretHideCount)
{
    HWND Window, CaretWindow;
    COLORREF Base;
    UINT Blink;
    DWORD Period;
    BOOL Changed, AtBase;
    int i;

    Window = CreateWindowExW(WS_EX_TOPMOST, L"STATIC", L"CaretHideCount", WS_POPUP | WS_VISIBLE,
                             10, 10, 200, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(Window != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!Window)
        return;
    SetForegroundWindow(Window);
    SetFocus(Window);
    Pump(200);
    Base = CaretPixel(Window);
    Blink = GetCaretBlinkTime();
    Period = (Blink < 100 || Blink == INFINITE) ? 100 : min(Blink, 1000);

    TestNoCaret(Window);

    /* A new caret is hidden, also after a whole paint cycle of its window */
    ok(CreateCaret(Window, NULL, 2, 12), "CreateCaret failed: %lu\n", GetLastError());
    ok(SetCaretPos(CARET_X, CARET_Y), "SetCaretPos failed: %lu\n", GetLastError());
    InvalidateRect(Window, NULL, TRUE);
    UpdateWindow(Window);
    Pump(50);
    ok(!ReportsBlinking(Window, &CaretWindow), "a new caret is reported as blinking\n");
    ok(CaretWindow == Window, "the caret window is %p, expected %p\n", CaretWindow, Window);
    Watch(Window, Base, Period * 2 + Period / 2, &Changed, &AtBase);
    ok(!Changed, "a caret that was not shown has been drawn\n");

    /* ShowCaret: on the screen and blinking */
    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());
    ok(ReportsBlinking(Window, NULL), "the shown caret is not reported as blinking\n");
    Watch(Window, Base, Period * 3, &Changed, &AtBase);
    if (!Changed)
    {
        skip("the caret does not show in this session\n");
        DestroyCaret();
        DestroyWindow(Window);
        return;
    }
    ok(AtBase, "the shown caret does not blink: it is never off\n");

    /* HideCaret twice, ShowCaret once: still hidden */
    ok(HideCaret(Window), "HideCaret failed: %lu\n", GetLastError());
    ok(HideCaret(Window), "HideCaret failed: %lu\n", GetLastError());
    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());
    ok(!ReportsBlinking(Window, NULL), "the caret hidden twice and shown once is reported as blinking\n");
    Pump(20);
    Base = CaretPixel(Window);
    Watch(Window, Base, Period * 2 + Period / 2, &Changed, &AtBase);
    ok(!Changed, "the caret hidden twice and shown once has been drawn\n");

    /* the second ShowCaret shows it */
    ok(ShowCaret(Window), "ShowCaret failed: %lu\n", GetLastError());
    ok(ReportsBlinking(Window, NULL), "the caret shown as often as hidden is not reported as blinking\n");
    Watch(Window, Base, Period * 3, &Changed, &AtBase);
    ok(Changed, "the caret shown as often as hidden is not drawn\n");

    /* a paint cycle of a shown caret leaves it shown */
    InvalidateRect(Window, NULL, TRUE);
    UpdateWindow(Window);
    ok(ReportsBlinking(Window, NULL), "the caret is not reported as blinking after a paint cycle\n");
    Watch(Window, Base, Period * 3, &Changed, &AtBase);
    ok(Changed, "the caret is not drawn after a paint cycle\n");

    /* ShowCaret on a shown caret does not count below zero: one HideCaret hides it */
    for (i = 0; i < 3; i++)
        ShowCaret(Window);
    ok(HideCaret(Window), "HideCaret failed: %lu\n", GetLastError());
    ok(!ReportsBlinking(Window, NULL), "one HideCaret after extra ShowCaret calls did not hide the caret\n");
    Pump(20);
    Base = CaretPixel(Window);
    Watch(Window, Base, Period * 2, &Changed, &AtBase);
    ok(!Changed, "the hidden caret has been drawn\n");

    ok(DestroyCaret(), "DestroyCaret failed: %lu\n", GetLastError());
    DestroyWindow(Window);

    TestScrollChildCaret();
    TestNonOwnerPaint();
}
