/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test TrackPopupMenu in a second process while a menu is tracked in the first
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The first process tracks a popup menu that a timer of its own ends after LONG_MS with EndMenu, and starts the second
 * process after START_MS. The second process creates a window, asks to become the foreground window and tracks a popup
 * menu that its own timer ends after SHORT_MS. Measured on Windows 10: the second process is not the foreground
 * window while the menu of the first is tracked, its menu runs until its own EndMenu, and the first menu runs until
 * its own EndMenu: neither ends the other one early.
 */

#include "precomp.h"

#define LONG_MS     1500
#define SHORT_MS    400
#define START_MS    250

static VOID CALLBACK
EndMenuTimer(HWND hwnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    KillTimer(hwnd, Id);
    EndMenu();
}

/* Leaves a menu that EndMenu did not end, so that a failure does not hang the test */
static VOID CALLBACK
FailsafeTimer(HWND hwnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    KillTimer(hwnd, Id);
    PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
}

static LRESULT CALLBACK
OwnerProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

/* Creates the window and the menu, tracks the menu until the timer ends it, returns the time it took (-1: failed) */
static LONG
TrackOne(UINT TimerMs, BOOL *pForeground)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    HMENU hMenu;
    DWORD Start, Time;

    wc.lpfnWndProc = OwnerProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MenuTwoProcesses";
    RegisterClassW(&wc);

    hwnd = CreateWindowExW(0, wc.lpszClassName, L"owner", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 20, 20, 300, 300, NULL, NULL,
                           wc.hInstance, NULL);
    hMenu = CreatePopupMenu();
    if (!hwnd || !hMenu)
        return -1;
    AppendMenuW(hMenu, MF_STRING, 1, L"One");
    AppendMenuW(hMenu, MF_STRING, 2, L"Two");
    SetForegroundWindow(hwnd);
    if (pForeground)
        *pForeground = (GetForegroundWindow() == hwnd);

    SetTimer(hwnd, 1, TimerMs, EndMenuTimer);
    SetTimer(hwnd, 2, TimerMs + 2500, FailsafeTimer);
    Start = GetTickCount();
    TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, 60, 60, 0, hwnd, NULL);
    Time = GetTickCount() - Start;
    KillTimer(hwnd, 1);
    KillTimer(hwnd, 2);
    DestroyMenu(hMenu);
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return (LONG)Time;
}

static DWORD WINAPI
StartSecond(PVOID Param)
{
    char Self[MAX_PATH], CommandLine[MAX_PATH + 40];
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info;
    DWORD *pExitCode = Param;

    Sleep(START_MS);
    GetModuleFileNameA(NULL, Self, sizeof(Self));
    sprintf(CommandLine, "\"%s\" MenuTwoProcesses child", Self);
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info))
    {
        ok(0, "CreateProcess failed: %lu\n", GetLastError());
        return 0;
    }
    ok(WaitForSingleObject(Info.hProcess, 20000) == WAIT_OBJECT_0, "the second process did not exit\n");
    GetExitCodeProcess(Info.hProcess, pExitCode);
    CloseHandle(Info.hThread);
    CloseHandle(Info.hProcess);
    return 0;
}

/*
 * The same process: the main thread owns the foreground window W, a background thread of the process creates W2 and
 * tracks a popup menu on it, which a timer of W2 ends after LONG_MS. Measured on Windows 10: the menu runs until its
 * own EndMenu, also when SetForegroundWindow(W) is called while it is tracked, by the main thread, by the menu thread
 * itself or by a third thread; the call returns FALSE every time and the foreground window stays W2, the window of the
 * menu, which became the foreground window when the tracking began (also in the run without the call).
 */
enum
{
    SAME_CONTROL,
    SAME_MAIN_THREAD,
    SAME_MENU_THREAD,
    SAME_THIRD_THREAD
};

typedef struct
{
    int Scenario;
    HWND hwndMain;
    HWND hwndMenu;
    HANDLE hReady;
    LONG Elapsed;
    BOOL SfwDone;
    BOOL SfwResult;
    HWND ForegroundAfterSfw;
    HWND ForegroundProbe;
    HWND ForegroundAtEnd;
} SAME_CONTEXT;

static SAME_CONTEXT *g_Same;

static VOID
CallSetForeground(VOID)
{
    g_Same->SfwResult = SetForegroundWindow(g_Same->hwndMain);
    g_Same->ForegroundAfterSfw = GetForegroundWindow();
    g_Same->SfwDone = TRUE;
}

static VOID CALLBACK
SfwTimer(HWND hwnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    KillTimer(hwnd, Id);
    CallSetForeground();
}

static VOID CALLBACK
ProbeTimer(HWND hwnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    KillTimer(hwnd, Id);
    g_Same->ForegroundProbe = GetForegroundWindow();
}

static DWORD WINAPI
ThirdThread(PVOID Param)
{
    Sleep(300);
    CallSetForeground();
    return 0;
}

static DWORD WINAPI
MenuThread(PVOID Param)
{
    SAME_CONTEXT *Ctx = Param;
    WNDCLASSW wc = { 0 };
    HMENU hMenu;
    DWORD Start;

    wc.lpfnWndProc = OwnerProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MenuSameProcess";
    RegisterClassW(&wc);
    Ctx->hwndMenu = CreateWindowExW(0, wc.lpszClassName, L"menu", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 360, 20, 300, 300,
                                    NULL, NULL, wc.hInstance, NULL);
    hMenu = CreatePopupMenu();
    if (!Ctx->hwndMenu || !hMenu)
    {
        Ctx->Elapsed = -1;
        SetEvent(Ctx->hReady);
        return 0;
    }
    AppendMenuW(hMenu, MF_STRING, 1, L"One");
    AppendMenuW(hMenu, MF_STRING, 2, L"Two");

    SetTimer(Ctx->hwndMenu, 1, LONG_MS, EndMenuTimer);
    SetTimer(Ctx->hwndMenu, 2, LONG_MS + 2500, FailsafeTimer);
    SetTimer(Ctx->hwndMenu, 4, 900, ProbeTimer);
    if (Ctx->Scenario == SAME_MENU_THREAD)
        SetTimer(Ctx->hwndMenu, 3, 300, SfwTimer);
    SetEvent(Ctx->hReady);

    Start = GetTickCount();
    TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, 380, 60, 0, Ctx->hwndMenu, NULL);
    Ctx->Elapsed = (LONG)(GetTickCount() - Start);
    Ctx->ForegroundAtEnd = GetForegroundWindow();
    KillTimer(Ctx->hwndMenu, 1);
    KillTimer(Ctx->hwndMenu, 2);
    DestroyMenu(hMenu);
    DestroyWindow(Ctx->hwndMenu);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}

/* The main thread keeps its message loop going while it waits, as a thread that owns the foreground window does */
static VOID
PumpUntilSignaled(HANDLE hObject, DWORD TimeoutMs)
{
    DWORD End = GetTickCount() + TimeoutMs;
    MSG msg;

    while (GetTickCount() < End)
    {
        if (MsgWaitForMultipleObjects(1, &hObject, FALSE, 50, QS_ALLINPUT) == WAIT_OBJECT_0)
            break;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

static VOID
TrackInBackgroundThread(int Scenario, const char *Name)
{
    SAME_CONTEXT Ctx = { 0 };
    WNDCLASSW wc = { 0 };
    HANDLE hMenuThread, hThird = NULL;

    wc.lpfnWndProc = OwnerProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MenuSameProcessMain";
    RegisterClassW(&wc);
    Ctx.Scenario = Scenario;
    Ctx.hReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    Ctx.hwndMain = CreateWindowExW(0, wc.lpszClassName, L"main", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 20, 20, 300, 300,
                                   NULL, NULL, wc.hInstance, NULL);
    if (!Ctx.hwndMain || !Ctx.hReady)
    {
        skip("%s: could not create the window\n", Name);
        return;
    }
    SetForegroundWindow(Ctx.hwndMain);
    g_Same = &Ctx;

    hMenuThread = CreateThread(NULL, 0, MenuThread, &Ctx, 0, NULL);
    PumpUntilSignaled(Ctx.hReady, 5000);
    if (Scenario == SAME_MAIN_THREAD)
    {
        SetTimer(Ctx.hwndMain, 3, 300, SfwTimer);
    }
    else if (Scenario == SAME_THIRD_THREAD)
    {
        hThird = CreateThread(NULL, 0, ThirdThread, NULL, 0, NULL);
    }
    PumpUntilSignaled(hMenuThread, 15000);
    if (hThird)
    {
        PumpUntilSignaled(hThird, 5000);
        CloseHandle(hThird);
    }
    CloseHandle(hMenuThread);

    trace("%s: the menu ran %ld ms, SetForegroundWindow %d, foreground after the call %p, at 900 ms %p, at the end %p (menu window %p, main window %p)\n",
          Name, Ctx.Elapsed, Ctx.SfwResult, Ctx.ForegroundAfterSfw, Ctx.ForegroundProbe, Ctx.ForegroundAtEnd,
          Ctx.hwndMenu, Ctx.hwndMain);
    ok(Ctx.Elapsed >= LONG_MS - 200, "%s: the menu ended at %ld ms, before its own timer (%d ms)\n", Name, Ctx.Elapsed,
       LONG_MS);
    ok(Ctx.Elapsed < LONG_MS + 1000, "%s: the menu did not end at its own timer: %ld ms\n", Name, Ctx.Elapsed);
    ok(Ctx.ForegroundProbe == Ctx.hwndMenu, "%s: foreground at 900 ms is %p, expected the menu window %p\n", Name,
       Ctx.ForegroundProbe, Ctx.hwndMenu);
    if (Scenario != SAME_CONTROL)
    {
        ok(Ctx.SfwDone, "%s: SetForegroundWindow was not called\n", Name);
        ok(!Ctx.SfwResult, "%s: SetForegroundWindow succeeded while the menu was tracked\n", Name);
        ok(Ctx.ForegroundAfterSfw == Ctx.hwndMenu, "%s: foreground after the call is %p, expected the menu window %p\n",
           Name, Ctx.ForegroundAfterSfw, Ctx.hwndMenu);
    }
    g_Same = NULL;
    CloseHandle(Ctx.hReady);
    DestroyWindow(Ctx.hwndMain);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}

START_TEST(MenuTwoProcesses)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    DWORD ExitCode = 0xFFFFFFFF;
    HANDLE hThread;
    LONG Time;
    BOOL Foreground = FALSE;

    if (argc >= 3 && !strcmp(argv[2], "child"))
    {
        /* The exit code carries the time of the menu in units of 10 ms, 255 = failed */
        Time = TrackOne(SHORT_MS, &Foreground);
        ExitProcess(Time < 0 ? 255 : (((Time + 5) / 10) < 250 ? ((Time + 5) / 10) : 250));
        return;
    }

    hThread = CreateThread(NULL, 0, StartSecond, &ExitCode, 0, NULL);
    Time = TrackOne(LONG_MS, NULL);
    WaitForSingleObject(hThread, 30000);
    CloseHandle(hThread);

    trace("menu of the first process %ld ms, menu of the second %lu ms\n", Time, ExitCode * 10);
    ok(ExitCode != 255 && ExitCode != 0xFFFFFFFF, "the second process failed (exit code %lu)\n", ExitCode);
    ok(Time >= LONG_MS - 200, "the menu of the first process ended at %ld ms, before its own timer (%d ms)\n", Time, LONG_MS);
    ok(Time < LONG_MS + 1000, "EndMenu of the first process did not end its menu: %ld ms (timer at %d ms)\n", Time, LONG_MS);
    ok(ExitCode * 10 >= SHORT_MS - 50, "the menu of the second process ended at %lu ms, before its own timer (%d ms)\n",
       ExitCode * 10, SHORT_MS);

    TrackInBackgroundThread(SAME_CONTROL, "same process, control");
    TrackInBackgroundThread(SAME_MAIN_THREAD, "same process, main thread calls SetForegroundWindow");
    TrackInBackgroundThread(SAME_MENU_THREAD, "same process, menu thread calls SetForegroundWindow");
    TrackInBackgroundThread(SAME_THIRD_THREAD, "same process, third thread calls SetForegroundWindow");
}
