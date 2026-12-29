/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The frame of a window that was painted over while it was cloaked
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <dwmapi.h>

/*
 * A program cloaks a window that it shows for the first time, fills the whole window through GetWindowDC and
 * takes the cloak off. The frame has to be there afterwards: it is read from the screen, as a user sees it.
 */

typedef HRESULT (WINAPI *PFN_DWMSET)(HWND, DWORD, LPCVOID, DWORD);

#define CLOAK 13 /* DWMWA_CLOAK */

static void
Pump(void)
{
    MSG msg;
    DWORD Start = GetTickCount();

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while (GetTickCount() - Start < 500);
}

/* how many of the points across the caption and down the left border are white on the screen */
static int
CountWhiteFrame(HWND hwnd, int *pTotal)
{
    HDC hdc = GetDC(NULL);
    RECT rcWindow;
    POINT pt = { 0, 0 };
    int x, y, White = 0, Total = 0;

    GetWindowRect(hwnd, &rcWindow);
    ClientToScreen(hwnd, &pt);
    y = (rcWindow.top + pt.y) / 2;
    for (x = rcWindow.left + 10; x < rcWindow.right - 10; x += 20, Total++)
        White += (GetPixel(hdc, x, y) == RGB(255, 255, 255));
    x = (rcWindow.left + pt.x) / 2;
    for (y = pt.y + 10; y < rcWindow.bottom - 10; y += 20, Total++)
        White += (GetPixel(hdc, x, y) == RGB(255, 255, 255));
    ReleaseDC(NULL, hdc);
    *pTotal = Total;
    return White;
}

START_TEST(DwmCloakFrame)
{
    HMODULE hDwm = LoadLibraryW(L"dwmapi.dll");
    PFN_DWMSET pfnSet;
    HWND hwnd;
    HDC hdc;
    RECT rc;
    BOOL Cloak;
    HRESULT hr;
    int White, Total;

    pfnSet = hDwm ? (PFN_DWMSET)GetProcAddress(hDwm, "DwmSetWindowAttribute") : NULL;
    if (!pfnSet)
    {
        skip("DwmSetWindowAttribute is not there\n");
        return;
    }

    hwnd = CreateWindowExW(WS_EX_TOPMOST, L"STATIC", L"DwmCloakFrame", WS_OVERLAPPEDWINDOW,
                           100, 100, 400, 250, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowExW failed, %lu\n", GetLastError());
    if (!hwnd)
        return;

    Cloak = TRUE;
    hr = pfnSet(hwnd, CLOAK, &Cloak, sizeof(Cloak));
    ok(hr == S_OK, "cloak: 0x%lx\n", hr);
    ShowWindow(hwnd, SW_SHOWNORMAL);
    Pump();

    hdc = GetWindowDC(hwnd);
    GetWindowRect(hwnd, &rc);
    OffsetRect(&rc, -rc.left, -rc.top);
    FillRect(hdc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
    ReleaseDC(hwnd, hdc);
    GdiFlush();

    Cloak = FALSE;
    hr = pfnSet(hwnd, CLOAK, &Cloak, sizeof(Cloak));
    ok(hr == S_OK, "uncloak: 0x%lx\n", hr);
    Pump();

    White = CountWhiteFrame(hwnd, &Total);
    ok(Total > 20, "only %d points\n", Total);
    ok(White == 0, "%d of %d points of the caption and the left border are white\n", White, Total);

    DestroyWindow(hwnd);
}
