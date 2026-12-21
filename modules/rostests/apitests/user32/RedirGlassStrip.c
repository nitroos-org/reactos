/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The area under a closed popup is the owner's again, for a window with a glass strip
 *              (window redirection: amd64; none on i386)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A program that takes its caption into the client area extends the frame into the top of it
 * (DwmExtendFrameIntoClientArea with a top margin only; dwmapi calls the private user32 export
 * NitroSetWindowGlassTop). Its window has a surface like any other window at levels 1 and 2 and keeps what it
 * drew there: a drop-down, gallery or palette that covers it and is closed again shows the window as it was,
 * although the window paints nothing more (Word does not paint the page again when a drop-down closes).
 */

#include "precomp.h"

#define WX  96
#define WY  96
#define WCX 320
#define WCY 240
#define STRIP 16
#define SKIP  (STRIP + 8)
#define LX    560
#define LY    96

#define RED     RGB(255, 0, 0)
#define GREEN   RGB(0, 255, 0)
#define FRAME   RGB(0, 111, 199) /* the colour of the frame: what DwmGetColorizationColor answers */

typedef BOOL (WINAPI *PFN_SETGLASSTOP)(HWND, int);

static LONG g_cPaint;

static void Pump(void)
{
    MSG msg;
    DWORD Start = GetTickCount();

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while (GetTickCount() - Start < 250);
}

/* The owner paints its colour on its first WM_PAINT and only validates after that; the popup paints every time */
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            BOOL bOnce = GetWindowLongPtrW(hwnd, 0) != 0;

            if (!bOnce || InterlockedIncrement(&g_cPaint) == 1)
            {
                HBRUSH hbr = CreateSolidBrush((COLORREF)GetWindowLongPtrW(hwnd, GWLP_USERDATA));
                RECT rc;

                GetClientRect(hwnd, &rc);
                FillRect(hdc, &rc, hbr);
                DeleteObject(hbr);
                if (bOnce)
                {
                    /* The owner clears its strip with black, as a program does that draws its own frame */
                    rc.bottom = STRIP;
                    FillRect(hdc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
                }
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static HWND MakeWindow(COLORREF Color, BOOL bOnce)
{
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST, L"RedirGlassStripTest", L"RedirGlassStrip", WS_POPUP,
                                WX, WY, WCX, WCY, NULL, NULL, GetModuleHandleW(NULL), NULL);

    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (hwnd)
    {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)Color);
        SetWindowLongPtrW(hwnd, 0, bOnce);
    }
    return hwnd;
}

/* The share (percent) of sampled points of the rows y0 to y1 of the window rectangle (cx wide) that the screen shows as
   colour c */
static int ScreenShare(COLORREF c, int cx, int y0, int y1)
{
    HDC hdcScreen = GetDC(NULL), hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, cx, WCY);
    HGDIOBJ old = SelectObject(hdcMem, hbm);
    int px, py, n = 0, hit = 0;

    BitBlt(hdcMem, 0, 0, cx, WCY, hdcScreen, WX, WY, SRCCOPY);
    for (py = y0; py < y1; py += 4)
    {
        for (px = 2; px < cx; px += 8)
        {
            n++;
            if (GetPixel(hdcMem, px, py) == c)
                hit++;
        }
    }
    SelectObject(hdcMem, old);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    return n ? hit * 100 / n : 0;
}

static COLORREF ScreenPixel(int x, int y)
{
    HDC hdcScreen = GetDC(NULL);
    COLORREF c = GetPixel(hdcScreen, x, y);

    ReleaseDC(NULL, hdcScreen);
    return c;
}

START_TEST(RedirGlassStrip)
{
    WNDCLASSW wc = { 0 };
    PFN_SETGLASSTOP pSetGlassTop;
    SYSTEM_INFO si;
    HDC hdcScreen;
    HWND hwndA, hwndB, hwndL;
    int Share;
    BOOL bAmd64;

    GetNativeSystemInfo(&si);
    pSetGlassTop = (PFN_SETGLASSTOP)GetProcAddress(GetModuleHandleW(L"user32.dll"), "NitroSetWindowGlassTop");
    if (!pSetGlassTop)
    {
        skip("NitroSetWindowGlassTop is not exported\n");
        return;
    }
    hdcScreen = GetDC(NULL);
    if (GetDeviceCaps(hdcScreen, BITSPIXEL) < 24)
    {
        skip("screen has fewer than 24 bits per pixel\n");
        ReleaseDC(NULL, hdcScreen);
        return;
    }
    ReleaseDC(NULL, hdcScreen);

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.cbWndExtra = sizeof(LONG_PTR);
    wc.lpszClassName = L"RedirGlassStripTest";
    RegisterClassW(&wc);

    hwndA = MakeWindow(RED, TRUE);
    hwndB = MakeWindow(GREEN, FALSE);
    if (!hwndA || !hwndB)
        goto Done;

    bAmd64 = si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64;

    ok(pSetGlassTop(hwndA, STRIP) == TRUE, "NitroSetWindowGlassTop failed\n");
    ShowWindow(hwndA, SW_SHOWNOACTIVATE);
    UpdateWindow(hwndA);
    Pump();
    Share = ScreenShare(RED, WCX, SKIP, WCY);
    ok(Share >= 95, "A shows %d%% red below its strip when it is painted\n", Share);
    /* The black that the owner cleared its strip with shows the colour of the frame */
    Share = ScreenShare(FRAME, WCX, 2, STRIP - 2);
    if (bAmd64)
        ok(Share >= 95, "A shows %d%% of the colour of the frame in its strip when it is painted\n", Share);
    else
        trace("level 0: A shows %d%% of the colour of the frame in its strip\n", Share);

    /* The popup covers the owner completely, then closes; the owner does not paint again */
    ShowWindow(hwndB, SW_SHOWNOACTIVATE);
    UpdateWindow(hwndB);
    Pump();
    Share = ScreenShare(GREEN, WCX, SKIP, WCY);
    ok(Share >= 95, "B shows %d%% green on top of A\n", Share);

    ShowWindow(hwndB, SW_HIDE);
    Pump();
    Share = ScreenShare(RED, WCX, SKIP, WCY);
    if (bAmd64)
        ok(Share >= 95, "A shows %d%% red below its strip after B left: the area is not A's again\n", Share);
    else
        trace("level 0: A shows %d%% red after B left\n", Share);
    Share = ScreenShare(FRAME, WCX, 2, STRIP - 2);
    if (bAmd64)
        ok(Share >= 95, "A shows %d%% of the colour of the frame in its strip after B left\n", Share);
    else
        trace("level 0: A shows %d%% of the colour of the frame in its strip after B left\n", Share);

    /* The window grows by 40 pixels and paints again: the strip is drawn over the whole of the new width */
    InterlockedExchange(&g_cPaint, 0);
    SetWindowPos(hwndA, NULL, 0, 0, WCX + 40, WCY, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();
    Share = ScreenShare(RED, WCX + 40, SKIP, WCY);
    if (bAmd64)
        ok(Share >= 95, "A shows %d%% red below its strip after it grew\n", Share);
    else
        trace("level 0: A shows %d%% red after it grew\n", Share);
    Share = ScreenShare(FRAME, WCX + 40, 2, STRIP - 2);
    if (bAmd64)
        ok(Share >= 95, "A shows %d%% of the colour of the frame in its strip after it grew\n", Share);
    else
        trace("level 0: A shows %d%% of the colour of the frame in its strip after it grew\n", Share);

    if (bAmd64)
    {
        HDC hdc, hdcHeld;
        HPEN hpen, hpenOld;
        RECT rc, rcStrip = { 60, 0, 200, STRIP };
        COLORREF c;

        /* A copy from the window itself (a scroll, a copy to itself) is copied as it is: black that GDI drew in the
           strip stays black, as it does on the screen */
        hdc = GetDC(hwndA);
        hpen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
        hpenOld = SelectObject(hdc, hpen);
        MoveToEx(hdc, 50, 2, NULL);
        LineTo(hdc, 50, STRIP - 2);
        SelectObject(hdc, hpenOld);
        DeleteObject(hpen);
        Pump();
        c = ScreenPixel(WX + 50, WY + 8);
        ok(c == RGB(0, 0, 0), "A shows %06lx for black that was drawn in its strip\n", c);
        BitBlt(hdc, 20, 0, 100, STRIP, hdc, 0, 0, SRCCOPY);
        Pump();
        c = ScreenPixel(WX + 70, WY + 8);
        ok(c == RGB(0, 0, 0), "A shows %06lx for black copied inside its strip from itself\n", c);
        SetRect(&rc, 0, 0, 200, STRIP);
        ScrollDC(hdc, 10, 0, &rc, &rc, NULL, NULL);
        Pump();
        c = ScreenPixel(WX + 80, WY + 8);
        ok(c == RGB(0, 0, 0), "A shows %06lx for black scrolled inside its strip\n", c);
        ReleaseDC(hwndA, hdc);

        /* A DC that is held while the window moves draws the strip where the window is now */
        hdcHeld = GetDC(hwndA);
        SetWindowPos(hwndA, NULL, WX + 30, WY + 20, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        Pump();
        FillRect(hdcHeld, &rcStrip, (HBRUSH)GetStockObject(BLACK_BRUSH));
        Pump();
        c = ScreenPixel(WX + 30 + 150, WY + 20 + 8);
        ok(c == FRAME, "A shows %06lx for black filled in its strip with a DC held across a move\n", c);
        ReleaseDC(hwndA, hdcHeld);
        SetWindowPos(hwndA, NULL, WX, WY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        Pump();
    }

    /* A layered window draws on the screen, with no surface: the same strip rules */
    hwndL = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST, L"RedirGlassStripTest", L"RedirGlassStripL", WS_POPUP,
                            LX, LY, 200, 120, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwndL != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (hwndL)
    {
        HDC hdc, hdcHeld;
        RECT rcFill = { 10, 0, 150, STRIP + 20 }, rcStrip = { 10, 0, 150, STRIP };
        COLORREF c;

        SetWindowLongPtrW(hwndL, GWLP_USERDATA, (LONG_PTR)RED);
        SetLayeredWindowAttributes(hwndL, 0, 255, LWA_ALPHA);
        ok(pSetGlassTop(hwndL, STRIP) == TRUE, "NitroSetWindowGlassTop failed\n");
        ShowWindow(hwndL, SW_SHOWNOACTIVATE);
        UpdateWindow(hwndL);
        Pump();

        /* A black fill that crosses the bottom edge of the strip: black below it, the colour of the frame in it */
        hdc = GetDC(hwndL);
        FillRect(hdc, &rcFill, (HBRUSH)GetStockObject(BLACK_BRUSH));
        ReleaseDC(hwndL, hdc);
        Pump();
        c = ScreenPixel(LX + 50, LY + STRIP + 10);
        if (bAmd64)
            ok(c == RGB(0, 0, 0), "L shows %06lx below its strip for a black fill that crosses the edge of the strip\n", c);
        else
            trace("level 0: L shows %06lx below its strip\n", c);
        c = ScreenPixel(LX + 50, LY + 8);
        if (bAmd64)
            ok(c == FRAME, "L shows %06lx in its strip for a black fill that crosses the edge of the strip\n", c);
        else
            trace("level 0: L shows %06lx in its strip\n", c);

        /* A DC that is held while the window moves draws the strip where the window is now */
        hdcHeld = GetDC(hwndL);
        SetWindowPos(hwndL, NULL, LX + 30, LY + 20, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        Pump();
        FillRect(hdcHeld, &rcStrip, (HBRUSH)GetStockObject(BLACK_BRUSH));
        ReleaseDC(hwndL, hdcHeld);
        Pump();
        c = ScreenPixel(LX + 30 + 50, LY + 20 + 8);
        if (bAmd64)
            ok(c == FRAME, "L shows %06lx for black filled in its strip with a DC held across a move\n", c);
        else
            trace("level 0: L shows %06lx after the move\n", c);
        DestroyWindow(hwndL);
    }

Done:
    if (hwndB)
        DestroyWindow(hwndB);
    if (hwndA)
        DestroyWindow(hwndA);
    Pump();
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
