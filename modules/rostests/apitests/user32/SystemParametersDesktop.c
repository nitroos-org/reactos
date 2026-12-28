/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test SPI_SETNONCLIENTMETRICS from a thread of a desktop without the input
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static LONG g_cNcCalcSize, g_cNcCalcSizeInput;

static LRESULT CALLBACK
TestWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_NCCALCSIZE)
        InterlockedIncrement(GetWindowLongPtrW(hwnd, GWLP_USERDATA) ? &g_cNcCalcSize : &g_cNcCalcSizeInput);
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static VOID
PumpMessages(VOID)
{
    MSG msg;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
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

    hwnd = CreateWindowExW(0, L"SpiDesktopTest", L"", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           40, 40, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd)
        return 0;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 1);
    PumpMessages();

    ZeroMemory(&Old, sizeof(Old));
    Old.cbSize = sizeof(Old);
    ret = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(Old), &Old, 0);
    ok(ret, "SPI_GETNONCLIENTMETRICS failed: %lu\n", GetLastError());
    if (ret)
    {
        New = Old;
        New.iCaptionHeight += 4;

        InterlockedExchange(&g_cNcCalcSize, 0);
        InterlockedExchange(&g_cNcCalcSizeInput, 0);
        ret = SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, sizeof(New), &New, 0);
        ok(ret, "SPI_SETNONCLIENTMETRICS failed: %lu\n", GetLastError());
        PumpMessages();
        ok(g_cNcCalcSize != 0, "The window of the caller's desktop was not laid out\n");

        ret = SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, sizeof(Old), &Old, 0);
        ok(ret, "Restoring the metrics failed: %lu\n", GetLastError());
        PumpMessages();
    }

    DestroyWindow(hwnd);
    return 0;
}

START_TEST(SystemParametersDesktop)
{
    WNDCLASSW wc = { 0 };
    HDESK hDesktop;
    HANDLE hThread;
    HWND hwndInput;

    wc.lpfnWndProc = TestWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"SpiDesktopTest";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    /* A window on the desktop with the input, which is not the one of the caller */
    hwndInput = CreateWindowExW(0, L"SpiDesktopTest", L"", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                80, 80, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwndInput != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    PumpMessages();

    hDesktop = CreateDesktopW(L"SpiDesktopTest", NULL, NULL, 0, GENERIC_ALL, NULL);
    if (!hDesktop)
    {
        skip("CreateDesktopW failed: %lu\n", GetLastError());
    }
    else
    {
        hThread = CreateThread(NULL, 0, DesktopThread, hDesktop, 0, NULL);
        ok(hThread != NULL, "CreateThread failed: %lu\n", GetLastError());
        if (hThread)
        {
            /* A layout of the window of this thread needs its messages to be handled */
            while (MsgWaitForMultipleObjects(1, &hThread, FALSE, 30000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
                PumpMessages();
            ok(WaitForSingleObject(hThread, 10000) == WAIT_OBJECT_0, "The thread did not end\n");
            PumpMessages();
            ok(g_cNcCalcSizeInput == 0, "The window of the input desktop got %ld WM_NCCALCSIZE\n", g_cNcCalcSizeInput);
            CloseHandle(hThread);
        }
        CloseDesktop(hDesktop);
    }

    DestroyWindow(hwndInput);
    UnregisterClassW(L"SpiDesktopTest", GetModuleHandleW(NULL));
}
