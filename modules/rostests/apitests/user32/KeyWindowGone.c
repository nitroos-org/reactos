/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A key that waits in the queue is found by the window PeekMessage names, also when the window it was typed to is gone
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Programs throw away waiting keys with a loop: look at the next key of any window without taking it, then take exactly this message
 * of exactly the window it was shown for. The loop has to end.
 */

#include "precomp.h"

#define MAX_TURNS 8

static HWND ghTop, ghA, ghB, ghPopup;

static void Drain(DWORD ms)
{
    DWORD start = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(5);
    } while (GetTickCount() - start < ms);
}

static HWND Child(int x)
{
    return CreateWindowExW(0, L"KeyWindowGone", L"", WS_CHILD | WS_VISIBLE | WS_BORDER, x, 5, 60, 40, ghTop, NULL, GetModuleHandleW(NULL), NULL);
}

static BOOL Setup(BOOL bPopup)
{
    HWND hwnd;
    int i;

    ghTop = CreateWindowExW(WS_EX_TOPMOST, L"KeyWindowGone", L"KeyWindowGone", WS_POPUP | WS_CAPTION | WS_VISIBLE,
                            40, 40, 260, 160, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ghA = Child(5);
    ghB = Child(80);
    ghPopup = NULL;
    if (bPopup)
        ghPopup = CreateWindowExW(WS_EX_TOPMOST, L"KeyWindowGone", L"popup", WS_POPUP | WS_CAPTION | WS_VISIBLE,
                                  90, 90, 160, 100, ghTop, NULL, GetModuleHandleW(NULL), NULL);
    hwnd = bPopup ? ghPopup : ghTop;
    for (i = 0; i < 40 && GetForegroundWindow() != hwnd; i++)
    {
        SetForegroundWindow(hwnd);
        Drain(20);
    }
    SetFocus(bPopup ? ghPopup : ghA);
    Drain(50);
    return GetForegroundWindow() == hwnd && GetFocus() == (bPopup ? ghPopup : ghA);
}

static void Cleanup(void)
{
    if (ghPopup && IsWindow(ghPopup))
        DestroyWindow(ghPopup);
    if (IsWindow(ghTop))
        DestroyWindow(ghTop);
    Drain(50);
}

static BOOL KeyWaits(int count)
{
    DWORD start = GetTickCount();

    /* The input thread queues the keys; the state follows the last one */
    while (!(HIWORD(GetQueueStatus(QS_KEY)) & QS_KEY) && GetTickCount() - start < 2000)
        Sleep(10);
    Sleep(50 * count);
    return (HIWORD(GetQueueStatus(QS_KEY)) & QS_KEY) != 0;
}

static BOOL SendKey(WORD vk, BOOL bDown, BOOL bUp)
{
    INPUT input[2];
    UINT n = 0;

    ZeroMemory(input, sizeof(input));
    if (bDown)
    {
        input[n].type = INPUT_KEYBOARD;
        input[n].ki.wVk = vk;
        input[n++].ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    }
    if (bUp)
    {
        input[n].type = INPUT_KEYBOARD;
        input[n].ki.wVk = vk;
        input[n].ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        input[n++].ki.dwFlags = KEYEVENTF_KEYUP;
    }
    return SendInput(n, input, sizeof(INPUT)) == n && KeyWaits(n);
}

/* The loop; returns the number of turns */
static int ThrowKeysAway(const char *name)
{
    MSG msg, taken;
    BOOL ret;
    int i;

    for (i = 0; i < MAX_TURNS && PeekMessageW(&msg, NULL, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE); i++)
    {
        ok(!msg.hwnd || IsWindow(msg.hwnd), "%s: turn %d shows message %x for window %p that does not exist\n", name, i, msg.message, msg.hwnd);
        ret = PeekMessageW(&taken, msg.hwnd, msg.message, msg.message, PM_REMOVE);
        ok(ret, "%s: turn %d cannot take message %x of window %p, error %lu\n", name, i, msg.message, msg.hwnd, GetLastError());
        if (ret)
            ok(taken.message == msg.message && taken.wParam == msg.wParam && taken.hwnd == msg.hwnd,
               "%s: turn %d took %x %x of %p, shown %x %x of %p\n", name, i, taken.message, (int)taken.wParam, taken.hwnd,
               msg.message, (int)msg.wParam, msg.hwnd);
    }
    ok(i < MAX_TURNS, "%s: the loop does not end\n", name);
    /* Whatever is left */
    while (PeekMessageW(&msg, NULL, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE))
        ;
    return i;
}

typedef enum { NOTHING, CHILD_GONE, CHILD_GONE_FOCUS_B, POPUP_GONE, POPUP_GONE_FOCUS_B, TOP_GONE } WHAT;

static void test_gone(const char *name, WHAT what, BOOL bOnlyRelease)
{
    BOOL bPopup = (what == POPUP_GONE || what == POPUP_GONE_FOCUS_B);
    BOOL bFound;
    MSG msg;
    int turns;

    if (!Setup(bPopup))
    {
        skip("%s: the window did not get the keyboard\n", name);
        Cleanup();
        return;
    }
    if (bOnlyRelease)
    {
        /* The key that goes down is read; its release waits while the window goes away */
        if (SendKey('F', TRUE, FALSE))
            ok(PeekMessageW(&msg, NULL, WM_KEYDOWN, WM_KEYDOWN, PM_REMOVE), "%s: no WM_KEYDOWN\n", name);
    }
    if (!SendKey('F', !bOnlyRelease, TRUE))
    {
        skip("%s: the keys are not in the queue\n", name);
        Cleanup();
        return;
    }

    if (what == CHILD_GONE || what == CHILD_GONE_FOCUS_B)
        DestroyWindow(ghA);
    if (bPopup)
        DestroyWindow(ghPopup);
    if (what == TOP_GONE)
        DestroyWindow(ghTop);
    if (what == CHILD_GONE_FOCUS_B || what == POPUP_GONE_FOCUS_B)
        SetFocus(ghB);

    if (GetFocus() || GetActiveWindow())
    {
        HWND hwndNow = GetFocus() ? GetFocus() : GetActiveWindow();

        msg.hwnd = NULL;
        bFound = PeekMessageW(&msg, NULL, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE);
        ok(bFound && msg.hwnd == hwndNow, "%s: the first key is for %p, the focus is %p\n", name, msg.hwnd, hwndNow);
        turns = ThrowKeysAway(name);
        ok(turns == (bOnlyRelease ? 1 : 2), "%s: %d keys\n", name, turns);
        ok(!(HIWORD(GetQueueStatus(QS_KEY)) & QS_KEY), "%s: a key is reported after the last one was taken\n", name);
    }
    else
    {
        /* No window of the thread is active: no key is shown */
        turns = ThrowKeysAway(name);
        ok(turns == 0, "%s: %d keys without an active window\n", name, turns);
    }
    Cleanup();
}

static HANDLE ghReady, ghLook;
static HWND ghSecond;
static int gcSecond;

static DWORD WINAPI SecondThread(PVOID p)
{
    MSG msg;

    ghSecond = CreateWindowExW(WS_EX_TOPMOST, L"KeyWindowGone", L"second", WS_POPUP | WS_CAPTION | WS_VISIBLE,
                               320, 40, 160, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    Drain(30);
    SetEvent(ghReady);
    /* Everything but the keys, which stay in the queue */
    while (MsgWaitForMultipleObjects(1, &ghLook, FALSE, 20000, QS_ALLINPUT & ~QS_KEY) == WAIT_OBJECT_0 + 1)
    {
        while (PeekMessageW(&msg, NULL, 0, WM_KEYFIRST - 1, PM_REMOVE))
            DispatchMessageW(&msg);
        while (PeekMessageW(&msg, NULL, WM_KEYLAST + 1, 0xffff, PM_REMOVE))
            DispatchMessageW(&msg);
    }
    ok((HIWORD(GetQueueStatus(QS_KEY)) & QS_KEY) != 0, "second thread: no key is reported\n");
    while (gcSecond < MAX_TURNS && PeekMessageW(&msg, NULL, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE))
    {
        ok(msg.hwnd == ghSecond, "second thread: message %x for %p, expected %p\n", msg.message, msg.hwnd, ghSecond);
        gcSecond++;
    }
    DestroyWindow(ghSecond);
    return 0;
}

/* Two threads with one input queue: the key goes to the thread of the window that has the focus */
static void test_attached(void)
{
    HANDLE hThread;
    BOOL bFound;
    DWORD tid;
    MSG msg;

    ghReady = CreateEventW(NULL, FALSE, FALSE, NULL);
    ghLook = CreateEventW(NULL, FALSE, FALSE, NULL);
    hThread = CreateThread(NULL, 0, SecondThread, NULL, 0, &tid);
    WaitForSingleObject(ghReady, 5000);
    if (!Setup(FALSE) || !AttachThreadInput(GetCurrentThreadId(), tid, TRUE))
    {
        skip("attached: the window did not get the keyboard\n");
    }
    else
    {
        SetFocus(ghA);
        if (SendKey('F', TRUE, TRUE))
        {
            DestroyWindow(ghTop);
            SetFocus(ghSecond);
            ok(GetFocus() == ghSecond, "attached: focus %p\n", GetFocus());
            bFound = PeekMessageW(&msg, NULL, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE);
            if (bFound)
                ok(FALSE, "attached: the first thread takes %x for %p\n", msg.message, msg.hwnd);
        }
        else
            skip("attached: the keys are not in the queue\n");
    }
    SetEvent(ghLook);
    while (MsgWaitForMultipleObjects(1, &hThread, FALSE, 5000, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
        PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    ok(gcSecond == 2, "attached: the second thread found %d keys\n", gcSecond);
    AttachThreadInput(GetCurrentThreadId(), tid, FALSE);
    CloseHandle(hThread);
    CloseHandle(ghReady);
    CloseHandle(ghLook);
    Cleanup();
}

START_TEST(KeyWindowGone)
{
    WNDCLASSW wc;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"KeyWindowGone";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&wc);

    test_gone("nothing changes", NOTHING, FALSE);
    test_gone("child destroyed", CHILD_GONE, FALSE);
    test_gone("child destroyed, focus moved", CHILD_GONE_FOCUS_B, FALSE);
    test_gone("popup destroyed", POPUP_GONE, FALSE);
    test_gone("popup destroyed, focus moved", POPUP_GONE_FOCUS_B, FALSE);
    test_gone("popup destroyed, the release waits", POPUP_GONE, TRUE);
    test_attached();
    test_gone("top-level window destroyed", TOP_GONE, FALSE);

    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
