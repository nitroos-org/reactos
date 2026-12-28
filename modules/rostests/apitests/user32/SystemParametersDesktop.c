/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test SPI_SETNONCLIENTMETRICS from a thread of a desktop without the input
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

typedef struct
{
    LONG cNcCalcSize, cNcCalcSizeInput; /* For the window of the desktop of the caller, and of the input desktop */
    LONG cWindows;
} SHARED;

static SHARED g_Own;
/* The helper process counts where its parent can read it */
static SHARED *g_pCounts = &g_Own, *g_pHelper;

static LRESULT CALLBACK
TestWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_NCCALCSIZE)
        InterlockedIncrement(GetWindowLongPtrW(hwnd, GWLP_USERDATA) ? &g_pCounts->cNcCalcSize
                                                                    : &g_pCounts->cNcCalcSizeInput);
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static VOID
PumpMessages(VOID)
{
    MSG msg;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
}

/* Handles messages until the handle is signalled. FALSE: it was not in time */
static BOOL
WaitPumping(HANDLE hHandle, DWORD dwMilliseconds)
{
    DWORD dwStart = GetTickCount(), dwElapsed = 0;

    while (dwElapsed < dwMilliseconds)
    {
        if (MsgWaitForMultipleObjects(1, &hHandle, FALSE, dwMilliseconds - dwElapsed, QS_ALLINPUT) == WAIT_OBJECT_0)
            return TRUE;
        PumpMessages();
        dwElapsed = GetTickCount() - dwStart;
    }
    return FALSE;
}

static VOID
RegisterTestClass(VOID)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = TestWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"SpiDesktopTest";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());
}

static HWND
CreateTestWindow(int x, BOOL bCallerDesktop)
{
    HWND hwnd = CreateWindowExW(0, L"SpiDesktopTest", L"", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                x, 40, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (hwnd)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, bCallerDesktop);
    return hwnd;
}

/* The helper process: a window on each of the two desktops, until its parent tells it to end */

static HANDLE g_hReady, g_hQuit;
static LONG g_cStarting = 2;

static VOID
HelperWindow(BOOL bCallerDesktop)
{
    HWND hwnd = CreateTestWindow(360, bCallerDesktop);

    if (hwnd)
        InterlockedIncrement(&g_pCounts->cWindows);
    PumpMessages();
    if (InterlockedDecrement(&g_cStarting) == 0)
        SetEvent(g_hReady);
    WaitPumping(g_hQuit, 50000);
    if (hwnd)
        DestroyWindow(hwnd);
}

static DWORD WINAPI
HelperThread(PVOID Unused)
{
    HDESK hDesktop = OpenDesktopW(L"SpiDesktopTest", 0, FALSE, GENERIC_ALL);

    if (hDesktop && SetThreadDesktop(hDesktop))
        HelperWindow(TRUE);
    else if (InterlockedDecrement(&g_cStarting) == 0)
        SetEvent(g_hReady);
    if (hDesktop)
        CloseDesktop(hDesktop);
    return 0;
}

static VOID
ObjectName(PWSTR Buffer, PCWSTR Kind, DWORD dwParent)
{
    wsprintfW(Buffer, L"SpiDesktopTest-%s-%lu", Kind, dwParent);
}

static VOID
RunHelper(DWORD dwParent)
{
    WCHAR Name[64];
    HANDLE hMapping, hThread;

    ObjectName(Name, L"map", dwParent);
    hMapping = OpenFileMappingW(FILE_MAP_WRITE, FALSE, Name);
    ObjectName(Name, L"ready", dwParent);
    g_hReady = OpenEventW(EVENT_MODIFY_STATE, FALSE, Name);
    ObjectName(Name, L"quit", dwParent);
    g_hQuit = OpenEventW(SYNCHRONIZE, FALSE, Name);
    if (!hMapping || !g_hReady || !g_hQuit)
        return;
    g_pCounts = MapViewOfFile(hMapping, FILE_MAP_WRITE, 0, 0, sizeof(*g_pCounts));
    if (!g_pCounts)
        return;

    RegisterTestClass();
    hThread = CreateThread(NULL, 0, HelperThread, NULL, 0, NULL);
    HelperWindow(FALSE);
    if (hThread)
    {
        WaitForSingleObject(hThread, 5000);
        CloseHandle(hThread);
    }
}

static BOOL
StartHelper(PROCESS_INFORMATION *ProcessInfo)
{
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 64], Name[64];
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    DWORD dwParent = GetCurrentProcessId();
    HANDLE hMapping;

    ObjectName(Name, L"map", dwParent);
    hMapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(*g_pHelper), Name);
    g_pHelper = hMapping ? MapViewOfFile(hMapping, FILE_MAP_WRITE, 0, 0, sizeof(*g_pHelper)) : NULL;
    ObjectName(Name, L"ready", dwParent);
    g_hReady = CreateEventW(NULL, TRUE, FALSE, Name);
    ObjectName(Name, L"quit", dwParent);
    g_hQuit = CreateEventW(NULL, TRUE, FALSE, Name);
    if (!g_pHelper || !g_hReady || !g_hQuit || !GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path)))
        return FALSE;

    wsprintfW(Command, L"\"%s\" SystemParametersDesktop helper %lu", Path, dwParent);
    if (!CreateProcessW(Path, Command, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, ProcessInfo))
        return FALSE;
    CloseHandle(ProcessInfo->hThread);
    return TRUE;
}

static DWORD WINAPI
DesktopThread(PVOID pDesktop)
{
    NONCLIENTMETRICSW Old, New;
    HWND hwnd;
    BOOL ret;

    if (!SetThreadDesktop(pDesktop))
    {
        skip("SetThreadDesktop failed: %lu\n", GetLastError());
        return 0;
    }

    hwnd = CreateTestWindow(40, TRUE);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd)
        return 0;
    PumpMessages();

    ZeroMemory(&Old, sizeof(Old));
    Old.cbSize = sizeof(Old);
    ret = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(Old), &Old, 0);
    ok(ret, "SPI_GETNONCLIENTMETRICS failed: %lu\n", GetLastError());
    if (ret)
    {
        New = Old;
        New.iCaptionHeight += 4;

        InterlockedExchange(&g_Own.cNcCalcSize, 0);
        InterlockedExchange(&g_Own.cNcCalcSizeInput, 0);
        if (g_pHelper)
        {
            InterlockedExchange(&g_pHelper->cNcCalcSize, 0);
            InterlockedExchange(&g_pHelper->cNcCalcSizeInput, 0);
        }
        ret = SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, sizeof(New), &New, 0);
        ok(ret, "SPI_SETNONCLIENTMETRICS failed: %lu\n", GetLastError());
        PumpMessages();
        ok(g_Own.cNcCalcSize != 0, "The window of the caller's desktop was not laid out\n");
        if (g_pHelper)
        {
            /* Also the windows of other processes, and again only those of the desktop of the caller */
            ok(g_pHelper->cNcCalcSize != 0, "The other process's window of the caller's desktop was not laid out\n");
            ok(g_pHelper->cNcCalcSizeInput == 0, "The other process's window of the input desktop got %ld WM_NCCALCSIZE\n",
               g_pHelper->cNcCalcSizeInput);
        }

        ret = SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, sizeof(Old), &Old, 0);
        ok(ret, "Restoring the metrics failed: %lu\n", GetLastError());
        PumpMessages();
    }

    DestroyWindow(hwnd);
    return 0;
}

START_TEST(SystemParametersDesktop)
{
    PROCESS_INFORMATION Helper = { 0 };
    HDESK hDesktop;
    HANDLE hThread;
    HWND hwndInput;
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    if (argc >= 4 && !strcmp(argv[2], "helper"))
    {
        RunHelper(strtoul(argv[3], NULL, 10));
        return;
    }

    RegisterTestClass();

    /* A window on the desktop with the input, which is not the one of the caller */
    hwndInput = CreateTestWindow(40, FALSE);
    ok(hwndInput != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    PumpMessages();

    hDesktop = CreateDesktopW(L"SpiDesktopTest", NULL, NULL, 0, GENERIC_ALL, NULL);
    if (!hDesktop)
    {
        skip("CreateDesktopW failed: %lu\n", GetLastError());
    }
    else
    {
        /* A window of another process on each desktop */
        if (!StartHelper(&Helper) || !WaitPumping(g_hReady, 5000) || g_pHelper->cWindows != 2)
        {
            ok(0, "No helper process, %lu\n", GetLastError());
            g_pHelper = NULL;
        }

        hThread = CreateThread(NULL, 0, DesktopThread, hDesktop, 0, NULL);
        ok(hThread != NULL, "CreateThread failed: %lu\n", GetLastError());
        if (hThread)
        {
            /* A layout of the window of this thread needs its messages to be handled */
            while (MsgWaitForMultipleObjects(1, &hThread, FALSE, 30000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
                PumpMessages();
            ok(WaitForSingleObject(hThread, 10000) == WAIT_OBJECT_0, "The thread did not end\n");
            PumpMessages();
            ok(g_Own.cNcCalcSizeInput == 0, "The window of the input desktop got %ld WM_NCCALCSIZE\n",
               g_Own.cNcCalcSizeInput);
            CloseHandle(hThread);
        }
        if (Helper.hProcess)
        {
            SetEvent(g_hQuit);
            if (!WaitPumping(Helper.hProcess, 5000))
            {
                ok(0, "The helper process did not end\n");
                TerminateProcess(Helper.hProcess, 1);
            }
            CloseHandle(Helper.hProcess);
        }
        CloseDesktop(hDesktop);
    }

    DestroyWindow(hwndInput);
    UnregisterClassW(L"SpiDesktopTest", GetModuleHandleW(NULL));
}
