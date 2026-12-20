/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SetShellWindowEx, EmptyClipboard and BroadcastSystemMessage (applications) while a window procedure
 *              destroys a window or closes the clipboard during a message that the call sends
 *
 * Each row runs in its own child process: 200 rounds. Checks: the call returns, the system stays up, and the
 * number of USER and GDI objects of the process is the same after the rounds as before. Return values are not
 * checked. The shell window rows use a window station of their own (the shell window of WinSta0 is set by the
 * shell) and put the process back on its window station and desktop afterwards.
 */

#include "precomp.h"

#define ROUNDS   200
/* The session creates or removes one object of its own for the process now and then (seen as +1 and -1 with no
 * test running); a leak in the rounds shows as many. */
#define USER_SLACK 4
#define WARMUP 5
#define EXIT_OK        0
#define EXIT_COUNTS    1
#define EXIT_SETUP     2
#define EXIT_WINDOWS   3

enum { ROW_SHELL_LISTVIEW, ROW_SHELL_SELF, ROW_CLIP_CLOSE, ROW_CLIP_DESTROY, ROW_BROADCAST, ROW_SHELL_REPLACED };

typedef BOOL (WINAPI *SETSHELLWINDOWEX)(HWND, HWND);

static HWND g_Shell, g_ListView;
static LONG g_Armed;
static int g_Row;
static SETSHELLWINDOWEX g_pSetShellWindowEx;

static LRESULT CALLBACK RowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_WINDOWPOSCHANGING && hwnd == g_Shell && InterlockedExchange(&g_Armed, 0))
    {
        if (g_Row == ROW_SHELL_LISTVIEW)
            DestroyWindow(g_ListView);
        else if (g_Row == ROW_SHELL_SELF)
            DestroyWindow(g_Shell);
        else if (g_Row == ROW_SHELL_REPLACED)
            g_pSetShellWindowEx(g_ListView, g_ListView); /* another shell window is set while this call positions its own */
    }
    else if (msg == WM_DESTROYCLIPBOARD && InterlockedExchange(&g_Armed, 0))
    {
        if (g_Row == ROW_CLIP_CLOSE)
            CloseClipboard();
        else if (g_Row == ROW_CLIP_DESTROY)
            DestroyWindow(hwnd);
    }
    else if (msg == RegisterWindowMessageW(L"CbStateShellQuery"))
    {
        return BROADCAST_QUERY_DENY;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static BOOL CALLBACK CountClassProc(HWND hwnd, LPARAM lParam)
{
    WCHAR Name[32];

    if (GetClassNameW(hwnd, Name, ARRAYSIZE(Name)) && !wcscmp(Name, L"CbStateShellClass"))
        (*(int *)lParam)++;
    return TRUE;
}

/* Number of windows of the row class that the thread owns on its current desktop */
static int OwnWindows(void)
{
    int Count = 0;

    EnumThreadWindows(GetCurrentThreadId(), CountClassProc, (LPARAM)&Count);
    return Count;
}

/* Handles the posted messages of the thread, then waits for the object count to stay the same */
static DWORD Settle(DWORD Type)
{
    DWORD Last = GetGuiResources(GetCurrentProcess(), Type), Now;
    int i, Same = 0;
    MSG msg;

    for (i = 0; i < 50 && Same < 3; i++)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
        Now = GetGuiResources(GetCurrentProcess(), Type);
        Same = (Now == Last) ? Same + 1 : 0;
        Last = Now;
    }
    return Last;
}

static int ShellRound(const WNDCLASSW *wc, SETSHELLWINDOWEX pSetShellWindowEx, int i)
{
    WCHAR Name[64];
    HWINSTA hOldWs = GetProcessWindowStation(), hWs;
    HDESK hOldDesk = GetThreadDesktop(GetCurrentThreadId()), hDesk;
    int Ret = EXIT_OK;

    wsprintfW(Name, L"CbStateShell-%lu-%d", GetCurrentProcessId(), i);
    hWs = CreateWindowStationW(Name, 0, WINSTA_ALL_ACCESS, NULL);
    if (!hWs)
        return EXIT_SETUP;
    if (!SetProcessWindowStation(hWs))
    {
        CloseWindowStation(hWs);
        return EXIT_SETUP;
    }
    hDesk = CreateDesktopW(L"d", NULL, NULL, 0, DESKTOP_ALL_ACCESS, NULL);
    if (!hDesk || !SetThreadDesktop(hDesk))
    {
        Ret = EXIT_SETUP;
    }
    else
    {
        g_Shell = CreateWindowExW(0, wc->lpszClassName, L"shell", WS_POPUP | WS_VISIBLE, 0, 0, 100, 100, NULL, NULL,
                                  wc->hInstance, NULL);
        g_ListView = CreateWindowExW(0, wc->lpszClassName, L"list", WS_POPUP | WS_VISIBLE, 0, 0, 50, 50, NULL, NULL,
                                     wc->hInstance, NULL);
        if (!g_Shell || !g_ListView)
        {
            Ret = EXIT_SETUP;
        }
        else
        {
            InterlockedExchange(&g_Armed, 1);
            pSetShellWindowEx(g_Shell, g_ListView);
            InterlockedExchange(&g_Armed, 0);
        }
        if (g_ListView && IsWindow(g_ListView))
            DestroyWindow(g_ListView);
        if (g_Shell && IsWindow(g_Shell))
            DestroyWindow(g_Shell);
        if ((g_ListView && IsWindow(g_ListView)) || (g_Shell && IsWindow(g_Shell)) || OwnWindows() != 0)
            Ret = EXIT_WINDOWS;
        if (!SetThreadDesktop(hOldDesk) && Ret == EXIT_OK)
            Ret = EXIT_SETUP;
    }
    SetProcessWindowStation(hOldWs);
    if (hDesk)
        CloseDesktop(hDesk);
    CloseWindowStation(hWs);
    return Ret;
}

static void ClipRound(const WNDCLASSW *wc)
{
    HWND hwnd = CreateWindowExW(0, wc->lpszClassName, L"c", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc->hInstance, NULL);
    HGLOBAL hMem;

    if (!hwnd)
        return;
    /* makes the window the owner of some clipboard data */
    if (OpenClipboard(hwnd))
    {
        EmptyClipboard();
        hMem = GlobalAlloc(GMEM_MOVEABLE, 16);
        if (hMem)
            SetClipboardData(CF_TEXT, hMem);
        CloseClipboard();
    }
    /* the second empty sends WM_DESTROYCLIPBOARD to the owner */
    if (OpenClipboard(hwnd))
    {
        InterlockedExchange(&g_Armed, 1);
        EmptyClipboard();
        InterlockedExchange(&g_Armed, 0);
        hMem = GlobalAlloc(GMEM_MOVEABLE, 16);
        if (hMem && !SetClipboardData(CF_TEXT, hMem))
            GlobalFree(hMem);
        CloseClipboard();
    }
    if (IsWindow(hwnd))
        DestroyWindow(hwnd);
}

static int ChildRow(int Row)
{
    WNDCLASSW wc = { 0 };
    DWORD User0, Gdi0, User1, Gdi1;
    SETSHELLWINDOWEX pSetShellWindowEx = (SETSHELLWINDOWEX)GetProcAddress(GetModuleHandleW(L"user32.dll"),
                                                                           "SetShellWindowEx");
    HWND hwndQuery = NULL;
    int i, Ret;

    g_Row = Row;
    g_pSetShellWindowEx = pSetShellWindowEx;
    wc.lpfnWndProc = RowProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"CbStateShellClass";
    if (!RegisterClassW(&wc))
        return EXIT_SETUP;
    if ((Row == ROW_SHELL_LISTVIEW || Row == ROW_SHELL_SELF || Row == ROW_SHELL_REPLACED) && !pSetShellWindowEx)
        return EXIT_SETUP;
    if (Row == ROW_BROADCAST)
    {
        hwndQuery = CreateWindowExW(0, wc.lpszClassName, L"q", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
        if (!hwndQuery)
            return EXIT_SETUP;
    }

    User0 = Gdi0 = 0;
    for (i = -WARMUP; i < ROUNDS; i++)
    {
        if (i == 0)
        {
            /* the first rounds make the objects that exist once per thread or process */
            User0 = Settle(GR_USEROBJECTS);
            Gdi0 = Settle(GR_GDIOBJECTS);
        }
        switch (Row)
        {
        case ROW_SHELL_LISTVIEW:
        case ROW_SHELL_SELF:
        case ROW_SHELL_REPLACED:
            Ret = ShellRound(&wc, pSetShellWindowEx, i + WARMUP);
            if (Ret != EXIT_OK)
                return Ret;
            break;
        case ROW_CLIP_CLOSE:
        case ROW_CLIP_DESTROY:
            ClipRound(&wc);
            break;
        case ROW_BROADCAST:
        {
            DWORD Recipients = BSM_APPLICATIONS;

            /* the window above denies the query; messages of the other windows are not answered */
            BroadcastSystemMessageW(BSF_QUERY | BSF_NOHANG, &Recipients, RegisterWindowMessageW(L"CbStateShellQuery"),
                                    0, 0);
            break;
        }
        }
    }
    User1 = Settle(GR_USEROBJECTS);
    Gdi1 = Settle(GR_GDIOBJECTS);
    if (abs((LONG)(User1 - User0)) > USER_SLACK || Gdi0 != Gdi1)
    {
        printf("object counts: USER %lu -> %lu, GDI %lu -> %lu\n", User0, User1, Gdi0, Gdi1);
        return EXIT_COUNTS;
    }
    return EXIT_OK;
}

static void RunRow(const char *Name, int Row)
{
    char Path[MAX_PATH], CmdLine[MAX_PATH * 2];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD Exit = 0xFFFF, Wait;

    GetModuleFileNameA(NULL, Path, MAX_PATH);
    sprintf(CmdLine, "\"%s\" CbStateShell child %d", Path, Row);
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "%s: CreateProcess failed, error %lu\n", Name, GetLastError());
        return;
    }
    Wait = WaitForSingleObject(pi.hProcess, 60000);
    ok(Wait == WAIT_OBJECT_0, "%s: the child did not end (%lu)\n", Name, Wait);
    if (Wait != WAIT_OBJECT_0)
    {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
    }
    GetExitCodeProcess(pi.hProcess, &Exit);
    if (Exit == EXIT_SETUP)
        skip("%s: the child could not set the row up\n", Name);
    else if (Exit == EXIT_WINDOWS)
        ok(0, "%s: a window of the round was still there after it was destroyed\n", Name);
    else
        ok(Exit == EXIT_OK, "%s: exit code 0x%lx (1 = the USER or GDI object count changed)\n", Name, Exit);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

START_TEST(CbStateShell)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    if (argc >= 4 && !strcmp(argv[2], "child"))
        ExitProcess(ChildRow(atoi(argv[3])));

    RunRow("SetShellWindowEx, list view destroyed while the shell window is positioned", ROW_SHELL_LISTVIEW);
    RunRow("SetShellWindowEx, shell window destroyed while it is positioned", ROW_SHELL_SELF);
    RunRow("SetShellWindowEx, another shell window set while the first is positioned", ROW_SHELL_REPLACED);
    RunRow("EmptyClipboard, clipboard closed by WM_DESTROYCLIPBOARD", ROW_CLIP_CLOSE);
    RunRow("EmptyClipboard, owner window destroyed by WM_DESTROYCLIPBOARD", ROW_CLIP_DESTROY);
    RunRow("BroadcastSystemMessage query to applications, denied", ROW_BROADCAST);
}
