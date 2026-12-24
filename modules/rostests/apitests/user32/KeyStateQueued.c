/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GetKeyState follows the input messages a thread has taken, not those still in its queue
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Ctrl down, T down, T up, Ctrl up (and left button down, up) are queued by one SendInput call. A PeekMessage call
 * that finds nothing in its range, or that finds a message and leaves it queued, does not change the key state,
 * and does not call the WH_KEYBOARD or WH_MOUSE hook for keys and buttons outside its range. A key that the hook drops
 * during a PeekMessage call that does not remove counts as taken, and the key after it stays queued.
 */

#include "precomp.h"

static HWND ghWnd;
static int gHookCalls, gHookLastVk;
static int gSwallowVk;       /* the WH_KEYBOARD hook drops this key when it goes down */
static UINT gSwallowButton;  /* the WH_MOUSE hook drops this message */

static LRESULT CALLBACK KbdProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION || code == HC_NOREMOVE)
    {
        gHookCalls++;
        gHookLastVk = (int)wParam;
        if (gSwallowVk && (int)wParam == gSwallowVk && !(HIWORD(lParam) & KF_UP))
            return 1;
    }
    return CallNextHookEx(NULL, code, wParam, lParam);
}

/* Calls for the left button only: the pointer can move */
static LRESULT CALLBACK MouseProc(int code, WPARAM wParam, LPARAM lParam)
{
    if ((code == HC_ACTION || code == HC_NOREMOVE) && (wParam == WM_LBUTTONDOWN || wParam == WM_LBUTTONUP))
    {
        gHookCalls++;
        gHookLastVk = (int)wParam;
        if (wParam == gSwallowButton)
            return 1;
    }
    return CallNextHookEx(NULL, code, wParam, lParam);
}

static BOOL IsDown(int vk)
{
    return GetKeyState(vk) < 0;
}

static void Drain(DWORD ms)
{
    DWORD start = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while (GetTickCount() - start < ms);
}

/* The next message of the range, taken; other threads can be needed to deliver it */
static BOOL Take(MSG *msg, UINT first, UINT last)
{
    DWORD start = GetTickCount();

    do
    {
        if (PeekMessageW(msg, NULL, first, last, PM_REMOVE))
            return TRUE;
        Sleep(10);
    } while (GetTickCount() - start < 2000);
    return FALSE;
}

static BOOL SendKeys(void)
{
    INPUT input[4];
    int i;

    ZeroMemory(input, sizeof(input));
    for (i = 0; i < 4; i++)
    {
        input[i].type = INPUT_KEYBOARD;
        input[i].ki.wVk = (i == 0 || i == 3) ? VK_CONTROL : 'T';
        input[i].ki.wScan = (WORD)MapVirtualKeyW(input[i].ki.wVk, MAPVK_VK_TO_VSC);
        if (i > 1)
            input[i].ki.dwFlags = KEYEVENTF_KEYUP;
    }
    if (SendInput(4, input, sizeof(INPUT)) != 4)
        return FALSE;
    Sleep(100); /* until all four are queued */
    return TRUE;
}

/* The loop of a program that peeks a range after each key that went down */
static void test_keys(const char *name, UINT first, UINT last, UINT remove, UINT expected, BOOL bCheckHook)
{
    MSG msg, peek;
    BOOL ret;

    Drain(50);
    ok(!IsDown(VK_CONTROL) && !IsDown('T'), "%s: keys down before the test\n", name);
    if (!SendKeys())
    {
        skip("%s: SendInput failed\n", name);
        return;
    }

    ret = Take(&msg, WM_KEYFIRST, WM_KEYLAST);
    ok(ret && msg.message == WM_KEYDOWN && msg.wParam == VK_CONTROL, "%s: got %d, %x %x\n", name, ret, msg.message, (int)msg.wParam);
    ok(IsDown(VK_CONTROL), "%s: Ctrl is up after its WM_KEYDOWN\n", name);
    gHookCalls = 0;
    ret = PeekMessageW(&peek, NULL, first, last, remove);
    ok(ret == (expected != 0), "%s: peek after Ctrl returned %d\n", name, ret);
    if (ret)
        ok(peek.message == expected, "%s: peek after Ctrl found %x\n", name, peek.message);
    if (bCheckHook)
        ok(gHookCalls == (expected ? 1 : 0), "%s: the hook was called %d times by the peek after Ctrl, last for %x\n", name, gHookCalls, gHookLastVk);
    else
        trace("%s: the hook was called %d times by the peek after Ctrl\n", name, gHookCalls);
    ok(IsDown(VK_CONTROL), "%s: Ctrl is up after the first peek\n", name);
    ok(!IsDown('T'), "%s: T is down after the first peek\n", name);

    ret = Take(&msg, WM_KEYFIRST, WM_KEYLAST);
    ok(ret && msg.message == WM_KEYDOWN && msg.wParam == 'T', "%s: got %d, %x %x\n", name, ret, msg.message, (int)msg.wParam);
    gHookCalls = 0;
    ret = PeekMessageW(&peek, NULL, first, last, remove);
    ok(ret == (expected != 0), "%s: peek after T returned %d\n", name, ret);
    if (bCheckHook)
        ok(gHookCalls == (expected ? 1 : 0), "%s: the hook was called %d times by the peek after T, last for %x\n", name, gHookCalls, gHookLastVk);
    else
        trace("%s: the hook was called %d times by the peek after T\n", name, gHookCalls);
    ok(IsDown(VK_CONTROL), "%s: Ctrl is up after the second peek\n", name);
    ok(IsDown('T'), "%s: T is up after the second peek\n", name);

    TranslateMessage(&msg);
    ret = Take(&peek, WM_CHAR, WM_CHAR);
    ok(ret && peek.wParam == 0x14, "%s: WM_CHAR %d, %x\n", name, ret, (int)peek.wParam);
    ok(IsDown(VK_CONTROL) && IsDown('T'), "%s: Ctrl %d, T %d after WM_CHAR\n", name, IsDown(VK_CONTROL), IsDown('T'));

    ret = Take(&msg, WM_KEYFIRST, WM_KEYLAST);
    ok(ret && msg.message == WM_KEYUP && msg.wParam == 'T', "%s: got %d, %x %x\n", name, ret, msg.message, (int)msg.wParam);
    ok(IsDown(VK_CONTROL) && !IsDown('T'), "%s: Ctrl %d, T %d after T went up\n", name, IsDown(VK_CONTROL), IsDown('T'));
    ret = Take(&msg, WM_KEYFIRST, WM_KEYLAST);
    ok(ret && msg.message == WM_KEYUP && msg.wParam == VK_CONTROL, "%s: got %d, %x %x\n", name, ret, msg.message, (int)msg.wParam);
    ok(!IsDown(VK_CONTROL) && !IsDown('T'), "%s: Ctrl %d, T %d at the end\n", name, IsDown(VK_CONTROL), IsDown('T'));
}

/* Peeks before any of the keys is taken */
static void test_nothing_taken(void)
{
    MSG msg;
    BOOL ret;

    Drain(50);
    if (!SendKeys())
    {
        skip("SendInput failed\n");
        return;
    }
    ret = PeekMessageW(&msg, NULL, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE);
    ok(ret && msg.message == WM_KEYDOWN && msg.wParam == VK_CONTROL, "got %d, %x %x\n", ret, msg.message, (int)msg.wParam);
    ok(!IsDown(VK_CONTROL), "Ctrl is down, and its WM_KEYDOWN is still queued\n");
    ret = PeekMessageW(&msg, NULL, WM_CHAR, WM_DEADCHAR, PM_REMOVE);
    ok(!ret, "got %x\n", msg.message);
    ok(!IsDown(VK_CONTROL) && !IsDown('T'), "Ctrl %d, T %d, and nothing was taken\n", IsDown(VK_CONTROL), IsDown('T'));

    /* Taken out of order, the state is that of the messages in the order they were taken */
    ret = Take(&msg, WM_KEYUP, WM_KEYUP);
    ok(ret && msg.wParam == 'T', "got %d, %x\n", ret, (int)msg.wParam);
    ret = Take(&msg, WM_KEYUP, WM_KEYUP);
    ok(ret && msg.wParam == VK_CONTROL, "got %d, %x\n", ret, (int)msg.wParam);
    ok(!IsDown(VK_CONTROL) && !IsDown('T'), "Ctrl %d, T %d after both went up\n", IsDown(VK_CONTROL), IsDown('T'));
    ret = Take(&msg, WM_KEYDOWN, WM_KEYDOWN);
    ok(ret && msg.wParam == VK_CONTROL, "got %d, %x\n", ret, (int)msg.wParam);
    ok(IsDown(VK_CONTROL) && !IsDown('T'), "Ctrl %d, T %d after Ctrl went down\n", IsDown(VK_CONTROL), IsDown('T'));
    ret = Take(&msg, WM_KEYDOWN, WM_KEYDOWN);
    ok(ret && msg.wParam == 'T', "got %d, %x\n", ret, (int)msg.wParam);
    ok(IsDown(VK_CONTROL) && IsDown('T'), "Ctrl %d, T %d after T went down\n", IsDown(VK_CONTROL), IsDown('T'));

    /* Leave the state as it was found */
    if (SendKeys())
        Drain(100);
    ok(!IsDown(VK_CONTROL) && !IsDown('T'), "Ctrl %d, T %d at the end\n", IsDown(VK_CONTROL), IsDown('T'));
}

/* A hook drops T down, also in a peek that does not remove */
static void test_dropped_key(void)
{
    MSG msg;
    BOOL ret;
    int i;

    Drain(50);
    if (!SendKeys())
    {
        skip("SendInput failed\n");
        return;
    }
    gSwallowVk = 'T';
    ret = Take(&msg, WM_KEYFIRST, WM_KEYLAST);
    ok(ret && msg.message == WM_KEYDOWN && msg.wParam == VK_CONTROL, "got %d, %x %x\n", ret, msg.message, (int)msg.wParam);
    for (i = 0; i < 2; i++)
    {
        ret = PeekMessageW(&msg, NULL, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE);
        ok(ret && msg.message == WM_KEYUP && msg.wParam == 'T', "peek %d: got %d, %x %x\n", i, ret, msg.message, (int)msg.wParam);
        ok(IsDown(VK_CONTROL) && IsDown('T'), "peek %d: Ctrl %d, T %d after T down was dropped\n", i, IsDown(VK_CONTROL), IsDown('T'));
    }
    ret = Take(&msg, WM_KEYFIRST, WM_KEYLAST);
    ok(ret && msg.message == WM_KEYUP && msg.wParam == 'T', "got %d, %x %x\n", ret, msg.message, (int)msg.wParam);
    ok(IsDown(VK_CONTROL) && !IsDown('T'), "Ctrl %d, T %d after T went up\n", IsDown(VK_CONTROL), IsDown('T'));
    gSwallowVk = 0;
    ret = Take(&msg, WM_KEYFIRST, WM_KEYLAST);
    ok(ret && msg.message == WM_KEYUP && msg.wParam == VK_CONTROL, "got %d, %x %x\n", ret, msg.message, (int)msg.wParam);
    ok(!IsDown(VK_CONTROL) && !IsDown('T'), "Ctrl %d, T %d at the end\n", IsDown(VK_CONTROL), IsDown('T'));
}

/* A left click into the window; both messages are queued when it returns */
static BOOL SendClick(void)
{
    INPUT input[2];
    RECT rc;

    GetWindowRect(ghWnd, &rc);
    SetCursorPos((rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2 + 10);
    Drain(100);
    ZeroMemory(input, sizeof(input));
    input[0].type = input[1].type = INPUT_MOUSE;
    input[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    input[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    if (SendInput(2, input, sizeof(INPUT)) != 2)
        return FALSE;
    Sleep(100);
    return TRUE;
}

static void test_button_hook(void)
{
    HHOOK hook;
    MSG msg;
    BOOL ret;

    hook = SetWindowsHookExW(WH_MOUSE, MouseProc, NULL, GetCurrentThreadId());
    ok(hook != NULL, "no hook, error %lu\n", GetLastError());

    /* Not called for a button outside the range */
    if (!SendClick())
    {
        skip("SendInput failed\n");
        UnhookWindowsHookEx(hook);
        return;
    }
    ret = Take(&msg, WM_LBUTTONDOWN, WM_LBUTTONDBLCLK);
    ok(ret && msg.message == WM_LBUTTONDOWN, "got %d, %x\n", ret, msg.message);
    gHookCalls = 0;
    ret = PeekMessageW(&msg, NULL, WM_CHAR, WM_DEADCHAR, PM_REMOVE);
    ok(!ret, "got %x\n", msg.message);
    ok(gHookCalls == 0, "the hook was called %d times, last for %x\n", gHookCalls, gHookLastVk);
    ok(IsDown(VK_LBUTTON), "the button is up after the peek\n");
    ret = Take(&msg, WM_LBUTTONDOWN, WM_LBUTTONDBLCLK);
    ok(ret && msg.message == WM_LBUTTONUP, "got %d, %x\n", ret, msg.message);

    /* WM_LBUTTONUP taken before WM_LBUTTONDOWN */
    if (SendClick())
    {
        gHookCalls = 0;
        ret = Take(&msg, WM_LBUTTONUP, WM_LBUTTONUP);
        ok(ret && msg.message == WM_LBUTTONUP, "got %d, %x\n", ret, msg.message);
        ok(gHookCalls == 1 && gHookLastVk == WM_LBUTTONUP, "the hook was called %d times, last for %x\n", gHookCalls, gHookLastVk);
        ok(!IsDown(VK_LBUTTON), "the button is down, and its WM_LBUTTONDOWN is still queued\n");
        ret = Take(&msg, WM_LBUTTONDOWN, WM_LBUTTONDOWN);
        ok(ret && msg.message == WM_LBUTTONDOWN, "got %d, %x\n", ret, msg.message);
        ok(IsDown(VK_LBUTTON), "the button is up after WM_LBUTTONDOWN\n");
    }
    if (SendClick())
        Drain(50);
    ok(!IsDown(VK_LBUTTON), "the button is down after a full click\n");

    /* A button that the hook drops */
    if (SendClick())
    {
        gSwallowButton = WM_LBUTTONDOWN;
        ret = Take(&msg, WM_LBUTTONDOWN, WM_LBUTTONDBLCLK);
        ok(ret && msg.message == WM_LBUTTONUP, "got %d, %x\n", ret, msg.message);
        gSwallowButton = 0;
        ok(!IsDown(VK_LBUTTON), "the button is down after WM_LBUTTONUP\n");
    }
    UnhookWindowsHookEx(hook);
}

static void test_button(const char *name, UINT first, UINT last, UINT remove, UINT expected)
{
    MSG msg, peek;
    BOOL ret;

    if (!SendClick())
    {
        skip("%s: SendInput failed\n", name);
        return;
    }

    ret = Take(&msg, WM_LBUTTONDOWN, WM_LBUTTONDBLCLK);
    ok(ret && msg.message == WM_LBUTTONDOWN, "%s: got %d, %x\n", name, ret, msg.message);
    ok(IsDown(VK_LBUTTON), "%s: the button is up after WM_LBUTTONDOWN\n", name);
    ret = PeekMessageW(&peek, NULL, first, last, remove);
    ok(ret == (expected != 0), "%s: the peek returned %d\n", name, ret);
    if (ret)
        ok(peek.message == expected, "%s: the peek found %x\n", name, peek.message);
    ok(IsDown(VK_LBUTTON), "%s: the button is up after the peek\n", name);
    ret = Take(&msg, WM_LBUTTONDOWN, WM_LBUTTONDBLCLK);
    ok(ret && msg.message == WM_LBUTTONUP, "%s: got %d, %x\n", name, ret, msg.message);
    ok(!IsDown(VK_LBUTTON), "%s: the button is down after WM_LBUTTONUP\n", name);
}

START_TEST(KeyStateQueued)
{
    WNDCLASSW wc;
    HHOOK hook;
    POINT pt;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"KeyStateQueued";
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    RegisterClassW(&wc);
    GetCursorPos(&pt);

    ghWnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"KeyStateQueued", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            200, 200, 300, 200, NULL, NULL, wc.hInstance, NULL);
    ok(ghWnd != NULL, "no window, error %lu\n", GetLastError());
    if (!ghWnd)
        return;
    SetForegroundWindow(ghWnd);
    SetFocus(ghWnd);
    Drain(300);
    if (GetForegroundWindow() != ghWnd || GetFocus() != ghWnd)
    {
        skip("the window did not get the keyboard\n");
        DestroyWindow(ghWnd);
        return;
    }

    hook = SetWindowsHookExW(WH_KEYBOARD, KbdProc, NULL, GetCurrentThreadId());
    ok(hook != NULL, "no hook, error %lu\n", GetLastError());

    test_keys("characters, left", WM_CHAR, WM_DEADCHAR, PM_NOREMOVE, 0, TRUE);
    test_keys("characters, taken", WM_CHAR, WM_DEADCHAR, PM_REMOVE, 0, TRUE);
    test_keys("mouse, left", WM_MOUSEFIRST, WM_MOUSELAST, PM_NOREMOVE, 0, FALSE);
    test_keys("WM_KEYUP, left", WM_KEYUP, WM_KEYUP, PM_NOREMOVE, WM_KEYUP, TRUE);
    test_nothing_taken();
    test_dropped_key();
    UnhookWindowsHookEx(hook);

    test_button("characters, left", WM_CHAR, WM_DEADCHAR, PM_NOREMOVE, 0);
    test_button("characters, taken", WM_CHAR, WM_DEADCHAR, PM_REMOVE, 0);
    test_button("mouse, left", WM_LBUTTONDOWN, WM_MOUSELAST, PM_NOREMOVE, WM_LBUTTONUP);
    test_button("WM_KEYUP, left", WM_KEYUP, WM_KEYUP, PM_NOREMOVE, 0);
    test_button_hook();

    SetCursorPos(pt.x, pt.y);
    DestroyWindow(ghWnd);
    Drain(50);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
