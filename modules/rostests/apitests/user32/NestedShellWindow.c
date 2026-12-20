/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A second SetShellWindowEx call made while the first one positions its window
 *
 * Values as measured on Windows 10. The shell window rows run in a child process on a window station of
 * their own (the shell window of WinSta0 belongs to the shell).
 */

#include "precomp.h"

typedef BOOL (WINAPI *SETSHELLWINDOWEX)(HWND, HWND);

static SETSHELLWINDOWEX g_pSetShellWindowEx;
static HWND g_A, g_B;
static LONG g_Armed;
static BOOL g_InnerRet;
static DWORD g_InnerErr;

static LRESULT CALLBACK RowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_WINDOWPOSCHANGING && InterlockedExchange(&g_Armed, 0))
    {
        if (g_pSetShellWindowEx)
        {
            SetLastError(0xdeadbeef);
            g_InnerRet = g_pSetShellWindowEx(g_B, g_B);
            g_InnerErr = GetLastError();
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* 0 = as measured, else the number of the first value that differs */
static int ShellChild(const WNDCLASSW *wc)
{
    HWINSTA hWs;
    HDESK hDesk;
    BOOL Outer;
    int Ret = 0;

    hWs = CreateWindowStationW(L"NestedShellWindow", 0, WINSTA_ALL_ACCESS, NULL);
    if (!hWs || !SetProcessWindowStation(hWs))
        return 100;
    hDesk = CreateDesktopW(L"d", NULL, NULL, 0, DESKTOP_ALL_ACCESS, NULL);
    if (!hDesk || !SetThreadDesktop(hDesk))
        return 100;
    g_A = CreateWindowExW(0, wc->lpszClassName, L"a", WS_POPUP | WS_VISIBLE, 0, 0, 100, 100, NULL, NULL, wc->hInstance, NULL);
    g_B = CreateWindowExW(0, wc->lpszClassName, L"b", WS_POPUP | WS_VISIBLE, 0, 0, 50, 50, NULL, NULL, wc->hInstance, NULL);
    if (!g_A || !g_B)
        return 100;
    g_InnerRet = TRUE;
    g_InnerErr = 0;
    InterlockedExchange(&g_Armed, 1);
    Outer = g_pSetShellWindowEx(g_A, g_A);
    InterlockedExchange(&g_Armed, 0);
    if (g_InnerRet)
        Ret = 1;
    else if (g_InnerErr != ERROR_ACCESS_DENIED)
        Ret = 2;
    else if (!Outer)
        Ret = 3;
    else if (GetShellWindow() != g_A)
        Ret = 4;
    DestroyWindow(g_B);
    DestroyWindow(g_A);
    return Ret;
}

static void RunShellRow(void)
{
    char Path[MAX_PATH], CmdLine[MAX_PATH * 2];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD Exit = 0xFFFF, Wait;

    GetModuleFileNameA(NULL, Path, MAX_PATH);
    sprintf(CmdLine, "\"%s\" NestedShellWindow child", Path);
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcess failed, error %lu\n", GetLastError());
        return;
    }
    Wait = WaitForSingleObject(pi.hProcess, 60000);
    ok(Wait == WAIT_OBJECT_0, "the child did not end (%lu)\n", Wait);
    if (Wait != WAIT_OBJECT_0)
    {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
    }
    GetExitCodeProcess(pi.hProcess, &Exit);
    if (Exit == 100)
        skip("the child could not set the row up\n");
    else
        ok(Exit == 0, "nested SetShellWindowEx: check %lu failed (1 = the inner call returned TRUE, 2 = its error is not "
           "ERROR_ACCESS_DENIED, 3 = the outer call returned FALSE, 4 = the shell window is not the outer one)\n", Exit);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

START_TEST(NestedShellWindow)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = RowProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"NestedShellWindowClass";
    if (!RegisterClassW(&wc))
    {
        skip("RegisterClass failed\n");
        return;
    }
    g_pSetShellWindowEx = (SETSHELLWINDOWEX)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetShellWindowEx");
    if (argc >= 3 && !strcmp(argv[2], "child"))
        ExitProcess(g_pSetShellWindowEx ? ShellChild(&wc) : 100);

    if (g_pSetShellWindowEx)
        RunShellRow();
    else
        skip("SetShellWindowEx is not exported\n");
}
