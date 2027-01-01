/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A window that is hidden and shown again with something left to paint gets its WM_PAINT
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Whether the update region outlives the hiding is not tested: GetUpdateRect tells it. What a visible window has
 * left to paint must be given out as WM_PAINT, and another window of the thread must still get its own.
 */

#include "precomp.h"

static HWND g_hWnd, g_hOther;
static UINT g_cPaint, g_cPaintOther;

typedef enum { HIDE_REDRAW, HIDE_SHOWWINDOW, HIDE_STYLE, HIDE_WINDOWPOS, HIDE_MAX } HOWHIDDEN;
typedef enum { DIRTY_REGION, DIRTY_INTERNAL, DIRTY_REGION_THREAD, DIRTY_INTERNAL_THREAD, DIRTY_MAX } HOWDIRTY;
typedef enum { DO_PEEK, DO_NOTHING, DO_PAINT, DO_VALIDATE, DO_INVALIDATE, DO_MOVE, DO_MAX } WHILEHIDDEN;

/* What the window does in a message of its frame change: hide itself (HOWHIDDEN) or one of these */
enum { FRAME_NOTHING = HIDE_MAX, FRAME_VALIDATE, FRAME_PAINT, FRAME_INTERNAL, FRAME_INVALIDATE, FRAME_PUMP, FRAME_MAX };
static UINT g_uFrameMsg, g_uFrameDo;
static BOOL g_bOtherDirty;

static VOID InFrameMessage(HWND hWnd);

static LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;

    if (hWnd == g_hWnd && g_uFrameMsg != 0 && uMsg == g_uFrameMsg)
    {
        g_uFrameMsg = 0;
        InFrameMessage(hWnd);
    }

    if (uMsg != WM_PAINT)
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);

    BeginPaint(hWnd, &ps);
    EndPaint(hWnd, &ps);
    if (hWnd == g_hWnd)
        g_cPaint++;
    else if (hWnd == g_hOther)
        g_cPaintOther++;
    return 0;
}

static VOID Pump(UINT uFilter)
{
    MSG Msg;
    UINT i;

    for (i = 0; i < 200 && PeekMessageW(&Msg, NULL, uFilter, uFilter, PM_REMOVE); i++)
        DispatchMessageW(&Msg);
}

static DWORD WINAPI DirtyThread(LPVOID Param)
{
    if (PtrToUlong(Param) == DIRTY_REGION_THREAD)
        InvalidateRect(g_hWnd, NULL, TRUE);
    else
        RedrawWindow(g_hWnd, NULL, NULL, RDW_INTERNALPAINT);
    return 0;
}

static VOID MakeDirty(HOWDIRTY How)
{
    HANDLE hThread;
    MSG Msg;

    if (How == DIRTY_REGION)
    {
        InvalidateRect(g_hWnd, NULL, TRUE);
    }
    else if (How == DIRTY_INTERNAL)
    {
        RedrawWindow(g_hWnd, NULL, NULL, RDW_INTERNALPAINT);
    }
    else
    {
        hThread = CreateThread(NULL, 0, DirtyThread, UlongToPtr(How), 0, NULL);
        ok(hThread != NULL, "no thread, error %lu\n", GetLastError());
        if (!hThread)
            return;
        while (MsgWaitForMultipleObjects(1, &hThread, FALSE, 10000, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
            PeekMessageW(&Msg, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        CloseHandle(hThread);
    }
}

static VOID SetVisible(HOWHIDDEN How, BOOL Visible)
{
    LONG Style;

    switch (How)
    {
        case HIDE_REDRAW:
            SendMessageW(g_hWnd, WM_SETREDRAW, Visible, 0);
            break;
        case HIDE_SHOWWINDOW:
            ShowWindow(g_hWnd, Visible ? SW_SHOWNA : SW_HIDE);
            break;
        case HIDE_STYLE:
            Style = GetWindowLongW(g_hWnd, GWL_STYLE);
            SetWindowLongW(g_hWnd, GWL_STYLE, Visible ? Style | WS_VISIBLE : Style & ~WS_VISIBLE);
            break;
        default:
            SetWindowPos(g_hWnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                         SWP_NOREDRAW | (Visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
            break;
    }
}

static VOID TestOne(BOOL Child, HOWHIDDEN Hide, HOWDIRTY Dirty, WHILEHIDDEN Do)
{
    HWND hTop;
    PAINTSTRUCT ps;
    BOOL Before, After;
    RECT rc;

    hTop = CreateWindowExW(WS_EX_TOPMOST, L"PaintHiddenShown", L"", WS_POPUP | WS_VISIBLE, 10, 10, 300, 200,
                           NULL, NULL, NULL, NULL);
    if (Child)
        g_hWnd = CreateWindowExW(0, L"PaintHiddenShown", L"", WS_CHILD | WS_VISIBLE, 10, 10, 100, 100,
                                 hTop, NULL, NULL, NULL);
    else
        g_hWnd = CreateWindowExW(WS_EX_TOPMOST, L"PaintHiddenShown", L"", WS_POPUP | WS_VISIBLE, 320, 10, 100, 100,
                                 NULL, NULL, NULL, NULL);
    g_hOther = CreateWindowExW(0, L"PaintHiddenShown", L"", WS_CHILD | WS_VISIBLE, 150, 10, 100, 100,
                               hTop, NULL, NULL, NULL);
    ok(hTop && g_hWnd && g_hOther, "no windows\n");
    UpdateWindow(hTop);
    UpdateWindow(g_hWnd);
    UpdateWindow(g_hOther);
    Pump(0);

    MakeDirty(Dirty);
    SetVisible(Hide, FALSE);
    switch (Do)
    {
        case DO_PAINT:
            BeginPaint(g_hWnd, &ps);
            EndPaint(g_hWnd, &ps);
            break;
        case DO_VALIDATE:
            ValidateRect(g_hWnd, NULL);
            break;
        case DO_INVALIDATE:
            InvalidateRect(g_hWnd, NULL, TRUE);
            Pump(0);
            break;
        case DO_MOVE:
            MoveWindow(g_hWnd, 30, 20, 110, 90, TRUE);
            Pump(0);
            break;
        case DO_PEEK:
            Pump(0);
            break;
        default:
            break;
    }
    SetVisible(Hide, TRUE);

    Before = GetUpdateRect(g_hWnd, &rc, FALSE);
    InvalidateRect(g_hOther, NULL, TRUE);
    g_cPaint = g_cPaintOther = 0;
    Pump(WM_PAINT);
    After = GetUpdateRect(g_hWnd, &rc, FALSE);

    if (Before)
        ok(g_cPaint != 0, "%d %d %d %d: something to paint, but no WM_PAINT\n", Child, Hide, Dirty, Do);
    ok(!After, "%d %d %d %d: still something to paint\n", Child, Hide, Dirty, Do);
    ok(g_cPaintOther == 1, "%d %d %d %d: %u WM_PAINT for the other window\n", Child, Hide, Dirty, Do, g_cPaintOther);

    DestroyWindow(g_hWnd);
    DestroyWindow(hTop);
    Pump(0);
}

/* WM_SETREDRAW, ShowWindow and SetWindowPos take away what the window, or a child of it, has left to paint */
static VOID TestTaken(BOOL HideParent, HOWHIDDEN Hide, HOWDIRTY Dirty, BOOL Validate)
{
    HWND hTop, hChild;
    RECT rc;

    hTop = CreateWindowExW(WS_EX_TOPMOST, L"PaintHiddenShown", L"", WS_POPUP | WS_VISIBLE, 10, 10, 300, 200,
                           NULL, NULL, NULL, NULL);
    hChild = g_hWnd = CreateWindowExW(0, L"PaintHiddenShown", L"", WS_CHILD | WS_VISIBLE, 10, 10, 100, 100,
                                      hTop, NULL, NULL, NULL);
    ok(hTop && hChild, "no windows\n");
    UpdateWindow(hTop);
    UpdateWindow(hChild);
    Pump(0);

    MakeDirty(Dirty);
    g_hWnd = HideParent ? hTop : hChild;
    SetVisible(Hide, FALSE);
    if (!Validate)
        ok(!GetUpdateRect(hChild, &rc, FALSE), "%d %d %d: something to paint while hidden\n", HideParent, Hide, Dirty);
    SetVisible(Hide, TRUE);
    g_hWnd = hChild;
    if (Validate)
    {
        InvalidateRect(hChild, NULL, TRUE);
        ValidateRect(hChild, NULL);
    }

    g_cPaint = 0;
    Pump(WM_PAINT);
    /* ShowWindow invalidates the window it shows */
    if (Hide != HIDE_SHOWWINDOW || Validate)
        ok(g_cPaint == 0, "%d %d %d %d: %u WM_PAINT\n", HideParent, Hide, Dirty, Validate, g_cPaint);
    else
        ok(g_cPaint == 1, "%d %d %d %d: %u WM_PAINT\n", HideParent, Hide, Dirty, Validate, g_cPaint);

    DestroyWindow(hTop);
    Pump(0);
}

static VOID InFrameMessage(HWND hWnd)
{
    PAINTSTRUCT ps;

    /* The window has nothing to paint, only the other one can have */
    ok(!GetUpdateRect(hWnd, NULL, FALSE), "%u %d: the window has an update region\n", g_uFrameDo, g_bOtherDirty);
    ok(!!(HIWORD(GetQueueStatus(QS_PAINT)) & QS_PAINT) == g_bOtherDirty, "%u %d: QS_PAINT is wrong in the message\n",
       g_uFrameDo, g_bOtherDirty);

    switch (g_uFrameDo)
    {
        case FRAME_NOTHING:
            break;
        case FRAME_VALIDATE:
            ValidateRect(hWnd, NULL);
            break;
        case FRAME_PAINT:
            BeginPaint(hWnd, &ps);
            EndPaint(hWnd, &ps);
            break;
        case FRAME_INTERNAL:
            RedrawWindow(hWnd, NULL, NULL, RDW_INTERNALPAINT);
            break;
        case FRAME_INVALIDATE:
            InvalidateRect(hWnd, NULL, TRUE);
            break;
        case FRAME_PUMP:
            Pump(0);
            break;
        default:
            SetVisible(g_uFrameDo, FALSE);
            break;
    }
}

/* A window does something in a message of its frame change, while another window of the thread has something to paint */
static VOID TestFrame(UINT uMsg, UINT Do, BOOL OtherDirty)
{
    BOOL Paint = (Do == FRAME_INTERNAL || Do == FRAME_INVALIDATE);

    g_hWnd = CreateWindowExW(WS_EX_TOPMOST, L"PaintHiddenShown", L"", WS_POPUP | WS_CAPTION | WS_THICKFRAME | WS_VISIBLE,
                             320, 10, 150, 150, NULL, NULL, NULL, NULL);
    g_hOther = CreateWindowExW(WS_EX_TOPMOST, L"PaintHiddenShown", L"", WS_POPUP | WS_VISIBLE, 10, 10, 100, 100,
                               NULL, NULL, NULL, NULL);
    ok(g_hWnd && g_hOther, "no windows\n");
    UpdateWindow(g_hWnd);
    UpdateWindow(g_hOther);
    Pump(0);

    g_cPaint = g_cPaintOther = 0;
    if (OtherDirty)
        InvalidateRect(g_hOther, NULL, TRUE);
    g_uFrameMsg = uMsg;
    g_uFrameDo = Do;
    g_bOtherDirty = OtherDirty;
    SetWindowPos(g_hWnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    ok(g_uFrameMsg == 0, "%x %u %d: no such message\n", uMsg, Do, OtherDirty);
    g_uFrameMsg = 0;

    /* Nothing is left but what was made dirty here */
    if (Do != FRAME_PUMP)
        ok(!!(HIWORD(GetQueueStatus(QS_PAINT)) & QS_PAINT) == (OtherDirty || Paint),
           "%x %u %d: QS_PAINT is wrong\n", uMsg, Do, OtherDirty);
    Pump(WM_PAINT);
    ok(g_cPaintOther == (UINT)OtherDirty, "%x %u %d: %u WM_PAINT for the other window\n", uMsg, Do, OtherDirty, g_cPaintOther);
    ok(g_cPaint == (UINT)Paint, "%x %u %d: %u WM_PAINT\n", uMsg, Do, OtherDirty, g_cPaint);
    ok(!(HIWORD(GetQueueStatus(QS_PAINT)) & QS_PAINT), "%x %u %d: QS_PAINT is still set\n", uMsg, Do, OtherDirty);

    DestroyWindow(g_hWnd);
    DestroyWindow(g_hOther);
    Pump(0);
}

START_TEST(PaintHiddenShown)
{
    WNDCLASSW wc = { 0 };
    UINT Child, Hide, Dirty, Do;

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"PaintHiddenShown";
    ok(RegisterClassW(&wc) != 0, "RegisterClass failed, error %lu\n", GetLastError());

    for (Child = 0; Child < 2; Child++)
        for (Hide = 0; Hide < HIDE_MAX; Hide++)
            for (Dirty = 0; Dirty < DIRTY_MAX; Dirty++)
                for (Do = 0; Do < DO_MAX; Do++)
                    TestOne(Child, Hide, Dirty, Do);

    for (Child = 0; Child < 2; Child++)
        for (Dirty = 0; Dirty < DIRTY_MAX; Dirty++)
            for (Do = 0; Do < 2; Do++)
            {
                TestTaken(Child, HIDE_REDRAW, Dirty, Do);
                TestTaken(Child, HIDE_SHOWWINDOW, Dirty, Do);
                TestTaken(Child, HIDE_WINDOWPOS, Dirty, Do);
            }

    for (Do = 0; Do < FRAME_MAX; Do++)
    {
        TestFrame(WM_NCPAINT, Do, FALSE);
        TestFrame(WM_NCPAINT, Do, TRUE);
        TestFrame(WM_ERASEBKGND, Do, FALSE);
        TestFrame(WM_ERASEBKGND, Do, TRUE);
    }

    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
