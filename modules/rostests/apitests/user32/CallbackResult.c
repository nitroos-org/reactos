/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What a window procedure or a hook procedure called from the kernel gives back reaches the caller
 *
 * A window procedure of another thread, or of this thread with a WH_CALLWNDPROC hook installed, is called through the
 * kernel; so are hook procedures. The buffers they fill (WM_GETTEXT, WM_GETMINMAXINFO, WM_NCCALCSIZE) and the records
 * they may change (the MSG of a WH_GETMESSAGE hook, the window size of a WH_CBT HCBT_CREATEWND hook) come back to the
 * caller as on Windows.
 */

#include "precomp.h"

#define CR_CLASS  L"CallbackResultClass"
#define CR_TEXT   L"text from the window procedure"
#define WM_CR_GO  (WM_APP + 5)

static LRESULT CALLBACK FillProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_GETTEXT:
            if (wParam > wcslen(CR_TEXT))
            {
                wcscpy((PWSTR)lParam, CR_TEXT);
                return wcslen(CR_TEXT);
            }
            return 0;
        case WM_GETMINMAXINFO:
        {
            MINMAXINFO *Info = (MINMAXINFO *)lParam;
            Info->ptMinTrackSize.x = 123;
            Info->ptMinTrackSize.y = 77;
            Info->ptMaxTrackSize.x = 1234;
            Info->ptMaxTrackSize.y = 777;
            return 0;
        }
        case WM_NCCALCSIZE:
            if (!wParam)
            {
                RECT *Rect = (RECT *)lParam;
                Rect->left += 3;
                Rect->top += 5;
                Rect->right -= 7;
                Rect->bottom -= 11;
                return 0;
            }
            break;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static HWND CreateFillWindow(void)
{
    return CreateWindowExW(0, CR_CLASS, L"title", WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
}

static void Rows(HWND hWnd, const char *Who)
{
    WCHAR Text[64];
    MINMAXINFO Info;
    RECT Rect;
    LRESULT Ret;

    memset(Text, 0xab, sizeof(Text));
    Ret = SendMessageW(hWnd, WM_GETTEXT, ARRAYSIZE(Text), (LPARAM)Text);
    ok(Ret == (LRESULT)wcslen(CR_TEXT), "%s: WM_GETTEXT returned %Id\n", Who, Ret);
    ok(!wcscmp(Text, CR_TEXT), "%s: WM_GETTEXT gave %.40S\n", Who, Text);

    memset(&Info, 0, sizeof(Info));
    SendMessageW(hWnd, WM_GETMINMAXINFO, 0, (LPARAM)&Info);
    ok(Info.ptMinTrackSize.x == 123 && Info.ptMinTrackSize.y == 77 && Info.ptMaxTrackSize.x == 1234 &&
       Info.ptMaxTrackSize.y == 777, "%s: WM_GETMINMAXINFO gave %ld,%ld %ld,%ld\n", Who, Info.ptMinTrackSize.x,
       Info.ptMinTrackSize.y, Info.ptMaxTrackSize.x, Info.ptMaxTrackSize.y);

    SetRect(&Rect, 10, 20, 110, 220);
    SendMessageW(hWnd, WM_NCCALCSIZE, FALSE, (LPARAM)&Rect);
    ok(Rect.left == 13 && Rect.top == 25 && Rect.right == 103 && Rect.bottom == 209,
       "%s: WM_NCCALCSIZE gave %ld,%ld-%ld,%ld\n", Who, Rect.left, Rect.top, Rect.right, Rect.bottom);
}

/* Another thread owns the window: the send goes through the kernel and its callback */
static HWND g_OtherWnd;
static HANDLE g_Ready;

static DWORD WINAPI OtherThread(LPVOID Param)
{
    MSG Msg;

    g_OtherWnd = CreateFillWindow();
    SetEvent(g_Ready);
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
    DestroyWindow(g_OtherWnd);
    return 0;
}

static LRESULT CALLBACK CallWndHook(int Code, WPARAM wParam, LPARAM lParam)
{
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK GetMsgHook(int Code, WPARAM wParam, LPARAM lParam)
{
    MSG *Msg = (MSG *)lParam;

    if (Code == HC_ACTION && Msg->message == WM_CR_GO)
    {
        Msg->wParam = 0x5678;
        Msg->lParam = 0x9abc;
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

static LRESULT CALLBACK CbtHook(int Code, WPARAM wParam, LPARAM lParam)
{
    if (Code == HCBT_CREATEWND)
    {
        CBT_CREATEWNDW *Create = (CBT_CREATEWNDW *)lParam;

        if (Create->lpcs->cx == 211)
            Create->lpcs->cx = 233;
    }
    return CallNextHookEx(NULL, Code, wParam, lParam);
}

START_TEST(CallbackResult)
{
    WNDCLASSW wc = { 0 };
    HANDLE Thread;
    HHOOK Hook;
    HWND hWnd;
    MSG Msg;
    RECT Rect;
    DWORD Tid;

    wc.lpfnWndProc = FillProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CR_CLASS;
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed with %lu\n", GetLastError());

    /* a window procedure of another thread */
    g_Ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, OtherThread, NULL, 0, &Tid);
    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (Thread)
    {
        WaitForSingleObject(g_Ready, 10000);
        ok(g_OtherWnd != NULL, "the window of the other thread was not created\n");
        if (g_OtherWnd)
            Rows(g_OtherWnd, "another thread");
        PostThreadMessageW(Tid, WM_QUIT, 0, 0);
        WaitForSingleObject(Thread, 10000);
        CloseHandle(Thread);
    }
    CloseHandle(g_Ready);

    /* a window procedure of this thread, with a WH_CALLWNDPROC hook: the send goes through the kernel */
    hWnd = CreateFillWindow();
    ok(hWnd != NULL, "CreateWindowExW failed with %lu\n", GetLastError());
    Hook = SetWindowsHookExW(WH_CALLWNDPROC, CallWndHook, NULL, GetCurrentThreadId());
    ok(Hook != NULL, "SetWindowsHookExW WH_CALLWNDPROC failed with %lu\n", GetLastError());
    if (hWnd)
    {
        Rows(hWnd, "this thread, hooked");
        if (Hook)
            UnhookWindowsHookEx(Hook);
        Rows(hWnd, "this thread");
    }

    /* a WH_GETMESSAGE hook changes the message GetMessage gives back */
    Hook = SetWindowsHookExW(WH_GETMESSAGE, GetMsgHook, NULL, GetCurrentThreadId());
    ok(Hook != NULL, "SetWindowsHookExW WH_GETMESSAGE failed with %lu\n", GetLastError());
    if (Hook && hWnd)
    {
        PostMessageW(hWnd, WM_CR_GO, 0x1234, 0x4321);
        memset(&Msg, 0, sizeof(Msg));
        ok(GetMessageW(&Msg, hWnd, WM_CR_GO, WM_CR_GO) > 0, "GetMessage failed\n");
        ok(Msg.message == WM_CR_GO && Msg.wParam == 0x5678 && Msg.lParam == 0x9abc,
           "GetMessage gave 0x%x %Ix %Ix\n", Msg.message, Msg.wParam, Msg.lParam);
    }
    if (Hook)
        UnhookWindowsHookEx(Hook);
    if (hWnd)
        DestroyWindow(hWnd);

    /* a WH_CBT hook changes the width of a window being created */
    Hook = SetWindowsHookExW(WH_CBT, CbtHook, NULL, GetCurrentThreadId());
    ok(Hook != NULL, "SetWindowsHookExW WH_CBT failed with %lu\n", GetLastError());
    if (Hook)
    {
        hWnd = CreateWindowExW(0, CR_CLASS, L"cbt", WS_POPUP, 0, 0, 211, 100, NULL, NULL, wc.hInstance, NULL);
        ok(hWnd != NULL, "CreateWindowExW failed with %lu\n", GetLastError());
        UnhookWindowsHookEx(Hook);
        if (hWnd)
        {
            GetWindowRect(hWnd, &Rect);
            ok(Rect.right - Rect.left == 233, "the CBT hook's width did not come back: %ld\n", Rect.right - Rect.left);
            DestroyWindow(hWnd);
        }
    }

    UnregisterClassW(CR_CLASS, wc.hInstance);
}
