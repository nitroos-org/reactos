/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A display mode change does not wait for windows of other threads, places those of the caller after it
 *              reads its queue, and does not recurse
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (3 runs per cell; mode changes 1440x900 <-> 800x600): while a window of another process does
 * not read its queue (a normal one, then a maximized one) ChangeDisplaySettings returns in 47-110 ms and does not wait;
 * that window keeps its rectangle until its thread reads its queue again and is then placed for the mode that is current;
 * the windows of the calling thread are not placed inside the call (no WM_GETMINMAXINFO, rectangles unchanged) but when
 * the caller reads its queue; a window that changes the work area from WM_GETMINMAXINFO gets 2 WM_GETMINMAXINFO in
 * total, nested 1 deep, and the call returns.
 * What Windows does with the answer to the refit's WM_WINDOWPOSCHANGING, and with two mode changes while a thread does not
 * read its queue, is not measured and not asserted.
 * The mode is restored on every exit path. About 45 seconds.
 */

#include "precomp.h"

#include <versionhelpers.h>

#define HANG_MS     12000   /* how long the thread of the child does not read its queue */
#define BOUND_MS    1000    /* the call must be back far sooner than the child answers (a blocked call takes about HANG_MS);
                               Windows 10: 110 ms at most, this guest without the refit: 470 ms at most */
#define PLACED_MS   9000    /* time given to the child to place its window once it reads its queue again */
#define PARENT_MS   90000   /* the child ends by itself when its parent does not tell it to */

static const WCHAR g_ChildTitle[] = L"MaximizedRefitBlockChild";
static DEVMODEW g_Orig;

static BOOL
FindMode(DWORD Width, DWORD Height, const DEVMODEW *Like, DEVMODEW *Out)
{
    DWORD i;

    for (i = 0; ; i++)
    {
        DEVMODEW Mode = { 0 };

        Mode.dmSize = sizeof(Mode);
        if (!EnumDisplaySettingsW(NULL, i, &Mode))
            return FALSE;
        if (Mode.dmPelsWidth == Width && Mode.dmPelsHeight == Height &&
            Mode.dmBitsPerPel == Like->dmBitsPerPel && Mode.dmDisplayFrequency == Like->dmDisplayFrequency)
        {
            *Out = Mode;
            return TRUE;
        }
    }
}

static LONG
SetMode(const DEVMODEW *Mode)
{
    DEVMODEW Test = *Mode;

    Test.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    return ChangeDisplaySettingsW(&Test, CDS_FULLSCREEN);
}

static void
Pump(DWORD Ms)
{
    MSG Msg;
    DWORD End = GetTickCount() + Ms;

    while ((LONG)(End - GetTickCount()) > 0)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        Sleep(10);
    }
}

/* the mode is the one the test started in */
static void
CheckModeBack(const char *What)
{
    DEVMODEW Now = { 0 };

    Now.dmSize = sizeof(Now);
    ok(ChangeDisplaySettingsW(NULL, 0) == DISP_CHANGE_SUCCESSFUL, "%s: the mode could not be restored\n", What);
    ok(EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &Now) && Now.dmPelsWidth == g_Orig.dmPelsWidth &&
       Now.dmPelsHeight == g_Orig.dmPelsHeight, "%s: the mode is %lux%lu, it was %lux%lu\n", What, Now.dmPelsWidth,
       Now.dmPelsHeight, g_Orig.dmPelsWidth, g_Orig.dmPelsHeight);
}

/* ---- the child: one window, a thread that stops reading its queue when it is told to ---- */

static void
RunChild(const char *Kind, DWORD ParentPid)
{
    WNDCLASSW Class = { 0 };
    HANDLE hReady, hHang, hQuit, hParent;
    HWND hWnd;
    BOOL Maximize = !strcmp(Kind, "maximized");
    MSG Msg;
    DWORD Start = GetTickCount();

    Class.lpfnWndProc = DefWindowProcW;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"MaximizedRefitBlockChildClass";
    Class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&Class);

    hReady = OpenEventW(EVENT_ALL_ACCESS, FALSE, L"MaximizedRefitBlockReady");
    hHang = OpenEventW(EVENT_ALL_ACCESS, FALSE, L"MaximizedRefitBlockHang");
    hQuit = OpenEventW(EVENT_ALL_ACCESS, FALSE, L"MaximizedRefitBlockQuit");
    hParent = OpenProcess(SYNCHRONIZE, FALSE, ParentPid);
    if (!hReady || !hHang || !hQuit || !hParent)
        return;

    hWnd = CreateWindowW(Class.lpszClassName, g_ChildTitle, WS_OVERLAPPEDWINDOW, 70, 70, 400, 300, NULL, NULL,
                         Class.hInstance, NULL);
    if (!hWnd)
        return;
    ShowWindow(hWnd, Maximize ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    UpdateWindow(hWnd);
    SetEvent(hReady);

    for (;;)
    {
        HANDLE Handles[3] = { hHang, hQuit, hParent };
        LONG Left = PARENT_MS - (LONG)(GetTickCount() - Start);
        DWORD Wait;

        if (Left <= 0)
            break;
        Wait = MsgWaitForMultipleObjects(3, Handles, FALSE, Left, QS_ALLINPUT);
        if (Wait == WAIT_OBJECT_0)
        {
            /* the thread does not read its queue for a while; the parent changes the mode in the meantime */
            Sleep(HANG_MS);
            ResetEvent(hHang);
        }
        else if (Wait == WAIT_OBJECT_0 + 1 || Wait == WAIT_OBJECT_0 + 2 || Wait == WAIT_TIMEOUT)
            break;
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
    }
    DestroyWindow(hWnd);
}

/* ---- the parent ---- */

static void
TestHung(const char *Kind, const DEVMODEW *To)
{
    char Self[MAX_PATH], CommandLine[MAX_PATH + 80];
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info = { 0 };
    HANDLE hReady, hHang, hQuit;
    HWND hChild = NULL;
    RECT Before, Right, After, Work;
    DWORD Start, Took, Wait;
    BOOL Maximized = !strcmp(Kind, "maximized");
    LONG Result;
    UINT i;

    hReady = CreateEventW(NULL, TRUE, FALSE, L"MaximizedRefitBlockReady");
    hHang = CreateEventW(NULL, TRUE, FALSE, L"MaximizedRefitBlockHang");
    hQuit = CreateEventW(NULL, TRUE, FALSE, L"MaximizedRefitBlockQuit");
    if (!hReady || !hHang || !hQuit)
    {
        skip("%s: no events\n", Kind);
        goto Cleanup;
    }
    GetModuleFileNameA(NULL, Self, sizeof(Self));
    sprintf(CommandLine, "\"%s\" MaximizedRefitBlock child %s %lu", Self, Kind, GetCurrentProcessId());
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info))
    {
        skip("%s: CreateProcess failed: %lu\n", Kind, GetLastError());
        goto Cleanup;
    }
    if (WaitForSingleObject(hReady, 15000) != WAIT_OBJECT_0)
    {
        skip("%s: the child did not start\n", Kind);
        goto Cleanup;
    }
    Pump(500);
    hChild = FindWindowW(NULL, g_ChildTitle);
    if (!hChild)
    {
        skip("%s: the window of the child was not found\n", Kind);
        goto Cleanup;
    }
    GetWindowRect(hChild, &Before);
    ok(!!IsZoomed(hChild) == Maximized, "%s: the child window is not in the state asked for\n", Kind);

    SetEvent(hHang);
    Sleep(400);   /* the child is in Sleep() now */

    Start = GetTickCount();
    Result = SetMode(To);
    Took = GetTickCount() - Start;
    if (Result != DISP_CHANGE_SUCCESSFUL)
    {
        skip("%s: the mode change was refused: %ld\n", Kind, Result);
        goto Cleanup;
    }
    trace("%s: ChangeDisplaySettings took %lu ms\n", Kind, Took);
    ok(Took < BOUND_MS, "%s: ChangeDisplaySettings took %lu ms with a window of another process that does not answer\n", Kind, Took);

    GetWindowRect(hChild, &Right);
    ok(EqualRect(&Before, &Right), "%s: the window that does not answer was moved: %ld,%ld,%ld,%ld -> %ld,%ld,%ld,%ld\n", Kind,
       Before.left, Before.top, Before.right, Before.bottom, Right.left, Right.top, Right.right, Right.bottom);

    /* the child reads its queue again after HANG_MS: the window is placed for the mode that is current then */
    After = Right;
    for (i = 0; i < PLACED_MS / 100 + HANG_MS / 100; i++)
    {
        GetWindowRect(hChild, &After);
        if (!EqualRect(&Before, &After))
            break;
        Pump(100);
    }
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    if (Maximized)
    {
        ok(IsZoomed(hChild), "%s: the window is no longer maximized\n", Kind);
        ok(After.right - After.left >= Work.right - Work.left && After.right - After.left <= Work.right - Work.left + 20 &&
           After.bottom - After.top >= Work.bottom - Work.top && After.bottom - After.top <= Work.bottom - Work.top + 20,
           "%s: the window was not placed for the new mode once it answered: %ld,%ld,%ld,%ld (work area %ld,%ld,%ld,%ld)\n", Kind,
           After.left, After.top, After.right, After.bottom, Work.left, Work.top, Work.right, Work.bottom);
    }
    else
    {
        ok(!EqualRect(&Before, &After) && After.right - After.left == Before.right - Before.left &&
           After.bottom - After.top == Before.bottom - Before.top && After.right <= Work.right + 7 && After.bottom <= Work.bottom + 7,
           "%s: the window was not placed for the new mode once it answered: %ld,%ld,%ld,%ld\n", Kind,
           After.left, After.top, After.right, After.bottom);
    }

Cleanup:
    CheckModeBack(Kind);
    if (hQuit)
        SetEvent(hQuit);
    if (Info.hProcess)
    {
        Wait = WaitForSingleObject(Info.hProcess, HANG_MS + 5000);
        if (Wait != WAIT_OBJECT_0)
        {
            ok(0, "%s: the child did not end\n", Kind);
            TerminateProcess(Info.hProcess, 1);
            WaitForSingleObject(Info.hProcess, 10000);
        }
        CloseHandle(Info.hProcess);
        CloseHandle(Info.hThread);
    }
    if (hReady) CloseHandle(hReady);
    if (hHang) CloseHandle(hHang);
    if (hQuit) CloseHandle(hQuit);
}

/* ---- the windows of the calling thread, and a window that changes the work area from WM_GETMINMAXINFO ---- */

static HWND g_hCounted;
static LONG g_Depth, g_MaxDepth, g_Calls;
static BOOL g_Reenter;
/* a window that is made the child of another one from the WM_WINDOWPOSCHANGING of its refit */
static HWND g_hReparent, g_hHolder;
static BOOL g_Reparented;
static RECT g_AfterSetParent;

static LRESULT CALLBACK
OwnProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_WINDOWPOSCHANGING && hWnd == g_hReparent && g_hHolder &&
        ((WINDOWPOS *)lParam)->flags == (SWP_NOZORDER | SWP_NOACTIVATE))
    {
        g_hReparent = NULL;
        SetParent(hWnd, g_hHolder);
        GetWindowRect(hWnd, &g_AfterSetParent);
        g_Reparented = TRUE;
    }
    if (Msg == WM_GETMINMAXINFO && hWnd == g_hCounted)
    {
        g_Depth++;
        g_Calls++;
        if (g_Depth > g_MaxDepth)
            g_MaxDepth = g_Depth;
        if (g_Reenter && g_Calls < 200)
        {
            /* a different work area every time, so that every call is a real change */
            RECT Work;

            SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
            Work.bottom -= 10;
            SystemParametersInfoW(SPI_SETWORKAREA, 0, &Work, 0);
        }
        g_Depth--;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void
TestOwn(const DEVMODEW *To)
{
    WNDCLASSW Class = { 0 };
    HWND hNormal, hMax;
    RECT NormalBefore, MaxBefore, Rect, WorkOrig;
    DWORD Start, Took;
    LONG Result;

    Class.lpfnWndProc = OwnProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"MaximizedRefitOwnClass";
    Class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&Class);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &WorkOrig, 0);

    hNormal = CreateWindowW(Class.lpszClassName, L"own normal", WS_OVERLAPPEDWINDOW, 70, 70, 400, 300, NULL, NULL,
                            Class.hInstance, NULL);
    hMax = CreateWindowW(Class.lpszClassName, L"own maximized", WS_OVERLAPPEDWINDOW, 50, 50, 400, 300, NULL, NULL,
                         Class.hInstance, NULL);
    if (!hNormal || !hMax)
    {
        skip("no windows\n");
        goto Done;
    }
    ShowWindow(hNormal, SW_SHOWNORMAL);
    ShowWindow(hMax, SW_SHOWMAXIMIZED);
    Pump(500);
    GetWindowRect(hNormal, &NormalBefore);
    GetWindowRect(hMax, &MaxBefore);

    /* (1) the windows of the caller are not placed inside the call, but when the caller reads its queue */
    g_hCounted = hMax;
    g_Reenter = FALSE;
    g_Calls = g_MaxDepth = g_Depth = 0;
    Start = GetTickCount();
    Result = SetMode(To);
    Took = GetTickCount() - Start;
    if (Result != DISP_CHANGE_SUCCESSFUL)
    {
        skip("the mode change was refused: %ld\n", Result);
        goto Done;
    }
    trace("own windows: ChangeDisplaySettings took %lu ms\n", Took);
    GetWindowRect(hNormal, &Rect);
    ok(EqualRect(&Rect, &NormalBefore), "the window of the caller was placed inside the call: %ld,%ld,%ld,%ld\n",
       Rect.left, Rect.top, Rect.right, Rect.bottom);
    GetWindowRect(hMax, &Rect);
    ok(EqualRect(&Rect, &MaxBefore), "the maximized window of the caller was placed inside the call: %ld,%ld,%ld,%ld\n",
       Rect.left, Rect.top, Rect.right, Rect.bottom);
    ok(g_Calls == 0, "%ld WM_GETMINMAXINFO inside the call\n", g_Calls);
    Pump(500);
    GetWindowRect(hNormal, &Rect);
    ok(!EqualRect(&Rect, &NormalBefore), "the window of the caller was not placed after the caller read its queue\n");
    GetWindowRect(hMax, &Rect);
    ok(!EqualRect(&Rect, &MaxBefore), "the maximized window of the caller was not placed after the caller read its queue\n");
    CheckModeBack("own windows");
    Pump(500);

    /* (2) a window that changes the work area from WM_GETMINMAXINFO: 2 WM_GETMINMAXINFO in total, 1 deep, the call returns */
    g_Reenter = TRUE;
    g_Calls = g_MaxDepth = g_Depth = 0;
    Start = GetTickCount();
    Result = SetMode(To);
    Took = GetTickCount() - Start;
    ok(Result == DISP_CHANGE_SUCCESSFUL, "the mode change failed: %ld\n", Result);
    ok(Took < BOUND_MS, "ChangeDisplaySettings took %lu ms\n", Took);
    ok(g_Calls == 0, "%ld WM_GETMINMAXINFO inside the call\n", g_Calls);
    Pump(1000);
    g_Reenter = FALSE;
    trace("re-entry: %ld calls, depth %ld\n", g_Calls, g_MaxDepth);
    ok(g_MaxDepth == 1, "WM_GETMINMAXINFO was nested %ld deep\n", g_MaxDepth);
    ok(g_Calls == 2, "%ld WM_GETMINMAXINFO in total, expected 2\n", g_Calls);
    CheckModeBack("re-entry");
    Pump(300);

    /* (3) a window that is made the child of another one from the WM_WINDOWPOSCHANGING of its refit is not placed as a
       top-level window afterwards (what Windows does is not measured: ReactOS only) */
    if (IsReactOS())
    {
        HWND hHolder, hChild;
        RECT Now;

        hHolder = CreateWindowW(Class.lpszClassName, L"holder", WS_OVERLAPPEDWINDOW, 20, 20, 300, 200, NULL, NULL,
                                Class.hInstance, NULL);
        hChild = CreateWindowW(Class.lpszClassName, L"reparented", WS_OVERLAPPEDWINDOW, 50, 50, 200, 150, NULL, NULL,
                               Class.hInstance, NULL);
        if (hHolder && hChild)
        {
            ShowWindow(hHolder, SW_SHOWNORMAL);
            ShowWindow(hChild, SW_SHOWMAXIMIZED);
            Pump(500);
            g_Reparented = FALSE;
            g_hHolder = hHolder;
            g_hReparent = hChild;
            Result = SetMode(To);
            ok(Result == DISP_CHANGE_SUCCESSFUL, "the mode change failed: %ld\n", Result);
            Pump(1000);
            ok(g_Reparented, "the refit did not send WM_WINDOWPOSCHANGING to the maximized window\n");
            GetWindowRect(hChild, &Now);
            ok(GetAncestor(hChild, GA_PARENT) == hHolder, "the window is not the child of the holder\n");
            /* placed as a maximized top-level window it would be as large as the work area: the size is what it was */
            ok(Now.right - Now.left == g_AfterSetParent.right - g_AfterSetParent.left &&
               Now.bottom - Now.top == g_AfterSetParent.bottom - g_AfterSetParent.top,
               "the window was placed after it was made a child: %ld,%ld,%ld,%ld, it was %ld,%ld,%ld,%ld\n",
               Now.left, Now.top, Now.right, Now.bottom, g_AfterSetParent.left, g_AfterSetParent.top,
               g_AfterSetParent.right, g_AfterSetParent.bottom);
        }
        g_hReparent = NULL;
        g_hHolder = NULL;
        if (hChild) DestroyWindow(hChild);
        if (hHolder) DestroyWindow(hHolder);
    }

Done:
    g_Reenter = FALSE;
    CheckModeBack("re-entry");
    SystemParametersInfoW(SPI_SETWORKAREA, 0, &WorkOrig, 0);
    if (hNormal) DestroyWindow(hNormal);
    if (hMax) DestroyWindow(hMax);
    UnregisterClassW(L"MaximizedRefitOwnClass", GetModuleHandleW(NULL));
}

START_TEST(MaximizedRefitBlock)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    DEVMODEW Small;
    DWORD Width = 800, Height = 600;

    if (argc >= 5 && !strcmp(argv[2], "child"))
    {
        RunChild(argv[3], strtoul(argv[4], NULL, 10));
        return;
    }

    g_Orig.dmSize = sizeof(g_Orig);
    if (!EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &g_Orig))
    {
        skip("no current display mode\n");
        return;
    }
    if (g_Orig.dmPelsWidth == Width && g_Orig.dmPelsHeight == Height)
    {
        Width = 1024;
        Height = 768;
    }
    if (!FindMode(Width, Height, &g_Orig, &Small))
    {
        skip("the display offers no %lux%lu\n", Width, Height);
        return;
    }
    TestHung("normal", &Small);
    Pump(500);
    TestHung("maximized", &Small);
    Pump(500);
    TestOwn(&Small);
}
