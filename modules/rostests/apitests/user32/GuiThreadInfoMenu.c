/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     GetGUIThreadInfo flags while a thread is in menu mode (Alt key, TrackPopupMenu)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Every case runs in a child process: the thread under test enters the modal menu loop, and a loop that
 * does not end must not hold up the whole run. The child reports the flags in its exit code.
 */

#include "precomp.h"

#define FLAGS_MASK (GUI_CARETBLINKING | GUI_INMENUMODE | GUI_SYSTEMMENUMODE | GUI_POPUPMENUMODE)

enum { V_OVERLAPPED, V_POPUP, V_MENUBAR, V_CAPTION, V_CHILD_FOCUS, V_THICKFRAME, V_TRACKPOPUP, V_COUNT };

static const char *const names[V_COUNT] =
{
    "overlapped window with a system menu", "popup window", "window with a menu bar", "caption without a system menu",
    "child edit with the focus", "window with a system menu and a sizing frame", "TrackPopupMenu"
};

/* what Windows reports (measured): idle, in the menu loop, after Escape */
static const DWORD expected[V_COUNT][3] =
{
    { 0,                 GUI_INMENUMODE | GUI_SYSTEMMENUMODE,                    0 },
    { 0,                 0,                                                      0 },
    { 0,                 GUI_INMENUMODE,                                         0 },
    { 0,                 0,                                                      0 },
    { GUI_CARETBLINKING, GUI_CARETBLINKING | GUI_INMENUMODE | GUI_SYSTEMMENUMODE, GUI_CARETBLINKING },
    { 0,                 GUI_INMENUMODE | GUI_SYSTEMMENUMODE,                    0 },
    { 0,                 GUI_INMENUMODE | GUI_POPUPMENUMODE,                     0 },
};

#define WM_RUN_POPUP (WM_APP + 1)

static int g_variant;
static HWND g_top, g_edit;
static HANDLE g_ready;
static volatile LONG g_stop;

static LRESULT CALLBACK host_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_RUN_POPUP)
    {
        HMENU popup = CreatePopupMenu();
        AppendMenuW(popup, MF_STRING, 1, L"Item");
        TrackPopupMenu(popup, 0, 50, 50, 0, hwnd, NULL);
        DestroyMenu(popup);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI ui_thread(void *arg)
{
    WNDCLASSW wc = { 0 };
    DWORD style = WS_OVERLAPPEDWINDOW;
    HMENU menu = NULL;
    MSG msg;
    int i;

    wc.lpfnWndProc = host_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"GuiThreadInfoMenuHost";
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    RegisterClassW(&wc);
    switch (g_variant)
    {
    case V_POPUP: style = WS_POPUP | WS_BORDER; break;
    case V_MENUBAR: menu = CreateMenu(); AppendMenuW(menu, MF_STRING, 1, L"&File"); break;
    case V_CAPTION: style = WS_CAPTION; break;
    case V_THICKFRAME: style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME; break;
    }
    g_top = CreateWindowExW(0, wc.lpszClassName, L"GuiThreadInfoMenu", style | WS_VISIBLE, 20, 20, 300, 200,
                            NULL, menu, wc.hInstance, NULL);
    if (g_variant == V_CHILD_FOCUS)
        g_edit = CreateWindowExW(0, L"Edit", L"x", WS_CHILD | WS_VISIBLE, 5, 5, 100, 20, g_top, NULL, wc.hInstance, NULL);
    for (i = 0; i < 10; i++)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    }
    SetForegroundWindow(g_top);
    SetFocus(g_edit ? g_edit : g_top);
    SetEvent(g_ready);
    while (!g_stop)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
    return 0;
}

static DWORD thread_flags(DWORD tid)
{
    GUITHREADINFO gti = { sizeof(gti) };

    if (!GetGUIThreadInfo(tid, &gti))
        return 0xff;
    return gti.flags & FLAGS_MASK;
}

static void enter_menu(void)
{
    if (g_variant == V_TRACKPOPUP)
    {
        PostMessageW(g_top, WM_RUN_POPUP, 0, 0);
        return;
    }
    keybd_event(VK_MENU, 0x38, 0, 0);
    Sleep(50);
    keybd_event(VK_MENU, 0x38, KEYEVENTF_KEYUP, 0);
}

/* returns the three flag values packed in bytes, or 0xff000000 when the case could not be set up */
static DWORD run_case(int variant)
{
    HANDLE thread;
    DWORD tid, idle, inmenu, after;

    g_variant = variant;
    g_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    thread = CreateThread(NULL, 0, ui_thread, NULL, 0, &tid);
    if (!thread || WaitForSingleObject(g_ready, 5000) != WAIT_OBJECT_0)
        return 0xff000000;
    Sleep(300);
    idle = thread_flags(tid);
    enter_menu();
    Sleep(1000);
    inmenu = thread_flags(tid);
    keybd_event(VK_ESCAPE, 1, 0, 0);
    keybd_event(VK_ESCAPE, 1, KEYEVENTF_KEYUP, 0);
    Sleep(500);
    after = thread_flags(tid);
    g_stop = 1;
    WaitForSingleObject(thread, 2000);
    return idle | (inmenu << 8) | (after << 16);
}

static void test_case(const char *self, int variant)
{
    char cmd[MAX_PATH + 64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD code = 0xfe000000, wait;

    sprintf(cmd, "\"%s\" GuiThreadInfoMenu %d", self, variant);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("%s: cannot start the child process (%lu)\n", names[variant], GetLastError());
        return;
    }
    wait = WaitForSingleObject(pi.hProcess, 25000);
    ok(wait == WAIT_OBJECT_0, "%s: the child process did not end (the menu loop does not end)\n", names[variant]);
    if (wait != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 9);
    else
        GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    if (wait != WAIT_OBJECT_0)
        return;
    if (code >> 24)
    {
        skip("%s: the window could not be set up (%#lx)\n", names[variant], code);
        return;
    }
    ok((code & 0xff) == expected[variant][0], "%s: flags when idle %#lx, expected %#lx\n",
       names[variant], code & 0xff, expected[variant][0]);
    ok(((code >> 8) & 0xff) == expected[variant][1], "%s: flags in the menu loop %#lx, expected %#lx\n",
       names[variant], (code >> 8) & 0xff, expected[variant][1]);
    ok(((code >> 16) & 0xff) == expected[variant][2], "%s: flags after Escape %#lx, expected %#lx\n",
       names[variant], (code >> 16) & 0xff, expected[variant][2]);
}

START_TEST(GuiThreadInfoMenu)
{
    char **argv, self[MAX_PATH];
    int argc = winetest_get_mainargs(&argv), v;

    if (argc > 2)
    {
        ExitProcess(run_case(atoi(argv[2])));
        return;
    }
    GetModuleFileNameA(NULL, self, sizeof(self));
    for (v = 0; v < V_COUNT; v++)
        test_case(self, v);
}
