/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     After SwitchDesktop the screen under a window that does not erase is not the previous desktop's picture
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The default desktop is filled green (a topmost full-screen window). A second desktop gets a thread with a
 * WS_POPUP of a NULL class brush whose WM_ERASEBKGND returns 1 and whose WM_PAINT paints nothing. After
 * SwitchDesktop to the second desktop the thread reads GetPixel(GetDC(NULL)) inside the popup. Measured on a
 * Windows 10 virtual machine (the same steps): black (0,0,0) inside the popup, not the green of the desktop left.
 */

#include "precomp.h"

#define GREEN RGB(0, 255, 0)
#define DESK_NAME L"DesktopSwitchStalePictureB"

static HDESK s_hdesk;
static HANDLE s_hReady, s_hGo, s_hDone;
static COLORREF s_crInside, s_crInside2;
static BOOL s_bCreated;

static LRESULT CALLBACK PopupProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;

    if (uMsg == WM_ERASEBKGND)
        return 1;
    if (uMsg == WM_PAINT)
    {
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static LRESULT CALLBACK GreenProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;
    HBRUSH hbr;

    if (uMsg == WM_ERASEBKGND)
        return 1;
    if (uMsg == WM_PAINT)
    {
        hdc = BeginPaint(hwnd, &ps);
        hbr = CreateSolidBrush(GREEN);
        FillRect(hdc, &ps.rcPaint, hbr);
        DeleteObject(hbr);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static void Pump(DWORD dwMs)
{
    MSG msg;
    DWORD t0 = GetTickCount();

    while (GetTickCount() - t0 < dwMs)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
}

static DWORD WINAPI ThreadB(LPVOID pv)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    HDC hdc;

    if (!SetThreadDesktop(s_hdesk))
        return 1;
    wc.lpfnWndProc = PopupProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DesktopSwitchStalePicturePopup";
    RegisterClassW(&wc);
    hwnd = CreateWindowW(wc.lpszClassName, L"p", WS_POPUP | WS_VISIBLE, 100, 100, 200, 200,
                         NULL, NULL, wc.hInstance, NULL);
    s_bCreated = hwnd != NULL;
    SetEvent(s_hReady);
    /* No message is handled until the desktop is switched to: the first paint of the popup comes after the
       switch, when it is shown on the screen that still has the picture of the desktop left */
    WaitForSingleObject(s_hGo, 20000);
    {
        MSG msg;
        DWORD t0 = GetTickCount();

        while (GetTickCount() - t0 < 500)
        {
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            Sleep(10);
        }
    }
    hdc = GetDC(NULL);
    s_crInside = GetPixel(hdc, 200, 200);
    s_crInside2 = GetPixel(hdc, 150, 250);
    ReleaseDC(NULL, hdc);
    if (hwnd)
        DestroyWindow(hwnd);
    SetEvent(s_hDone);
    return 0;
}

START_TEST(DesktopSwitchStalePicture)
{
    HDESK hdeskA = GetThreadDesktop(GetCurrentThreadId());
    WNDCLASSW wc = { 0 };
    HWND hwndGreen;
    HANDLE hThread;
    int cx = GetSystemMetrics(SM_CXSCREEN), cy = GetSystemMetrics(SM_CYSCREEN);
    HDC hdc;
    COLORREF cr;

    wc.lpfnWndProc = GreenProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DesktopSwitchStalePictureGreen";
    RegisterClassW(&wc);
    hwndGreen = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"g", WS_POPUP | WS_VISIBLE, 0, 0, cx, cy,
                                NULL, NULL, wc.hInstance, NULL);
    ok(hwndGreen != NULL, "CreateWindowEx failed (%lu)\n", GetLastError());
    if (!hwndGreen)
        return;
    Pump(500);
    hdc = GetDC(NULL);
    cr = GetPixel(hdc, 200, 200);
    ReleaseDC(NULL, hdc);
    if (cr != GREEN)
    {
        skip("the screen cannot be read here (%06lx)\n", cr);
        DestroyWindow(hwndGreen);
        return;
    }

    s_hdesk = CreateDesktopW(DESK_NAME, NULL, NULL, 0, GENERIC_ALL, NULL);
    if (!s_hdesk)
    {
        skip("CreateDesktop failed (%lu)\n", GetLastError());
        DestroyWindow(hwndGreen);
        return;
    }
    s_hReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_hGo = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_hDone = CreateEventW(NULL, TRUE, FALSE, NULL);
    hThread = CreateThread(NULL, 0, ThreadB, NULL, 0, NULL);
    if (!hThread || WaitForSingleObject(s_hReady, 10000) != WAIT_OBJECT_0 || !s_bCreated)
    {
        skip("the thread on the second desktop did not start\n");
        goto Cleanup;
    }

    if (!SwitchDesktop(s_hdesk))
    {
        skip("SwitchDesktop failed (%lu)\n", GetLastError());
        goto Cleanup;
    }
    SetEvent(s_hGo);
    WaitForSingleObject(s_hDone, 10000);
    SwitchDesktop(hdeskA);

    ok(s_crInside != GREEN, "inside the popup: the picture of the desktop left (%06lx)\n", s_crInside);
    ok(s_crInside == RGB(0, 0, 0), "inside the popup: 0x%06lx, expected black\n", s_crInside);
    ok(s_crInside2 == RGB(0, 0, 0), "inside the popup (2): 0x%06lx, expected black\n", s_crInside2);

Cleanup:
    SwitchDesktop(hdeskA);
    SetEvent(s_hGo);
    if (hThread)
    {
        WaitForSingleObject(hThread, 5000);
        CloseHandle(hThread);
    }
    CloseHandle(s_hReady);
    CloseHandle(s_hGo);
    CloseHandle(s_hDone);
    CloseDesktop(s_hdesk);
    DestroyWindow(hwndGreen);
}
