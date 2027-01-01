/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     UpdateLayeredWindow content over every kind of window, given before and after the window is shown
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A half blue window (premultiplied) lies over another window. What the screen shows there has to be the blend of blue
 * with what the window below shows right beside it, at any time: when the blue window is put there, when the window
 * below paints, is hidden, is shown again, and when either of them moves. i386 has no window surfaces and blends once,
 * when the content is given: only that and the window's leaving are checked there. A window without a surface (a sheet of
 * glass, a very large one) draws on the screen: what it draws shows through a window that lets the mouse through.
 */

#include "precomp.h"

#define EX_STYLE (WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)
#define HALF_BLUE 0x80000080

typedef enum { BELOW_PLAIN, BELOW_ALPHA255, BELOW_ALPHA128, BELOW_KEY, BELOW_SHEET, BELOW_STRIP, BELOW_UNSET, BELOW_ULW, BELOW_KINDS } BELOW;
static const char *Names[] = { "plain", "alpha 255", "alpha 128", "colour key", "sheet of glass", "strip of glass", "layered, not set", "UpdateLayeredWindow" };

static BOOL g_bSurfaces;    /* windows have surfaces of their own: amd64, and Windows */
static LONG g_cPaint;       /* WM_PAINT of the window over the others */

static void Pump(void)
{
    MSG msg;
    DWORD Start = GetTickCount();

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(5);
    } while (GetTickCount() - Start < 80);
}

static COLORREF ScreenPixel(int x, int y)
{
    HDC hdcScreen = GetDC(NULL), hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, 1, 1);
    HGDIOBJ old = SelectObject(hdcMem, hbm);
    COLORREF c;

    BitBlt(hdcMem, 0, 0, 1, 1, hdcScreen, x, y, SRCCOPY | CAPTUREBLT);
    c = GetPixel(hdcMem, 0, 0);
    SelectObject(hdcMem, old);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    return c;
}

static BOOL Near(COLORREF c, COLORREF e)
{
    return abs((int)GetRValue(c) - (int)GetRValue(e)) <= 3 && abs((int)GetGValue(c) - (int)GetGValue(e)) <= 3 &&
           abs((int)GetBValue(c) - (int)GetBValue(e)) <= 3;
}

/* Half blue over c, with a constant alpha of Alpha */
static COLORREF Blend(COLORREF c, int Alpha)
{
    int a = 128 * Alpha / 255;

    return RGB(GetRValue(c) * (255 - a) / 255, GetGValue(c) * (255 - a) / 255, a + GetBValue(c) * (255 - a) / 255);
}

/* Paints itself with the colour in GWLP_USERDATA */
static LRESULT CALLBACK ColourProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hWnd, &ps);
        HBRUSH hbr = CreateSolidBrush((COLORREF)GetWindowLongPtrW(hWnd, GWLP_USERDATA));
        RECT rc;

        GetClientRect(hWnd, &rc);
        FillRect(hdc, &rc, hbr);
        DeleteObject(hbr);
        EndPaint(hWnd, &ps);
        return 0;
    }
    if (Msg == WM_ERASEBKGND)
        return 1;
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static LRESULT CALLBACK OverProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_PAINT)
        InterlockedIncrement(&g_cPaint);
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void SetColour(HWND hWnd, COLORREF c)
{
    SetWindowLongPtrW(hWnd, GWLP_USERDATA, c);
    InvalidateRect(hWnd, NULL, FALSE);
    UpdateWindow(hWnd);
}

static BOOL Content(HWND hWnd, int x, int y, int cx, int cy, DWORD Colour)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    POINT Pos = { x, y }, Src = { 0, 0 };
    SIZE Size = { cx, cy };
    HDC hdc = CreateCompatibleDC(NULL);
    DWORD *Bits = NULL;
    HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (PVOID *)&Bits, NULL, 0);
    HGDIOBJ old = SelectObject(hdc, hbm);
    BOOL Ret;
    int i;

    for (i = 0; Bits && i < cx * cy; i++)
        Bits[i] = Colour;
    Ret = UpdateLayeredWindow(hWnd, NULL, &Pos, &Size, hdc, &Src, 0, &bf, ULW_ALPHA);
    ok(Ret, "UpdateLayeredWindow failed: %lu\n", GetLastError());
    SelectObject(hdc, old);
    DeleteObject(hbm);
    DeleteDC(hdc);
    return Ret;
}

static HWND CreateBelow(BELOW Kind)
{
    BOOL bLayered = Kind == BELOW_ALPHA255 || Kind == BELOW_ALPHA128 || Kind == BELOW_KEY || Kind == BELOW_UNSET || Kind == BELOW_ULW;
    HWND hWnd = CreateWindowExW(EX_STYLE | (bLayered ? WS_EX_LAYERED : 0), L"LbColour", L"", WS_POPUP, 100, 100, 200, 200,
                                NULL, NULL, GetModuleHandleW(NULL), NULL);

    ok(hWnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    SetWindowLongPtrW(hWnd, GWLP_USERDATA, RGB(200, 0, 0));
    if (Kind == BELOW_ALPHA255 || Kind == BELOW_ALPHA128)
        ok(SetLayeredWindowAttributes(hWnd, 0, Kind == BELOW_ALPHA255 ? 255 : 128, LWA_ALPHA), "SetLayeredWindowAttributes failed\n");
    if (Kind == BELOW_KEY)
        ok(SetLayeredWindowAttributes(hWnd, RGB(255, 0, 255), 0, LWA_COLORKEY), "SetLayeredWindowAttributes failed\n");
    if (Kind == BELOW_SHEET || Kind == BELOW_STRIP)
    {
        static const int Sheet[4] = { -1, -1, -1, -1 }, Strip[4] = { 0, 0, 100, 0 };
        HMODULE hDwm = LoadLibraryW(L"dwmapi.dll");
        HRESULT (WINAPI *pExtend)(HWND, const void *) = hDwm ? (PVOID)GetProcAddress(hDwm, "DwmExtendFrameIntoClientArea") : NULL;

        if (!pExtend || pExtend(hWnd, Kind == BELOW_SHEET ? Sheet : Strip) != S_OK)
        {
            DestroyWindow(hWnd);
            return NULL;
        }
    }
    if (Kind == BELOW_ULW)
        Content(hWnd, 100, 100, 200, 200, HALF_BLUE);
    ShowWindow(hWnd, SW_SHOWNOACTIVATE);
    UpdateWindow(hWnd);
    Pump();
    return hWnd;
}

static HWND CreateOver(DWORD ExStyle)
{
    HWND hWnd = CreateWindowExW(EX_STYLE | WS_EX_LAYERED | ExStyle, L"LbOver", L"", WS_POPUP, 150, 120, 100, 100,
                                NULL, NULL, GetModuleHandleW(NULL), NULL);

    ok(hWnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    return hWnd;
}

/* The blue window is at y 120 to 220, x 150 to 250: x 200 lies in it, x 130 beside it */
#define CHECK(Todo, What) \
    do { \
        COLORREF cBeside = ScreenPixel(130, 170), cOver = ScreenPixel(200, 170); \
        todo_ros_if(Todo) \
        ok(Near(cOver, Blend(cBeside, 255)), "%s, over %s, %s: 0x%06lx, expected blue over 0x%06lx\n", \
           bFirst ? "content first" : "shown first", Names[Kind], What, cOver, cBeside); \
    } while (0)

static void Test_Over(BELOW Kind, BOOL bFirst)
{
    HWND hBelow = CreateBelow(Kind), hOver;
    /* The sheet of glass draws on the screen: the blend there is made when the content or the place changes */
    BOOL bLate = Kind == BELOW_SHEET;

    if (!hBelow)
    {
        skip("no glass here\n");
        return;
    }
    hOver = CreateOver(0);
    if (bFirst)
    {
        Content(hOver, 150, 120, 100, 100, HALF_BLUE);
        ShowWindow(hOver, SW_SHOWNOACTIVATE);
    }
    else
    {
        ShowWindow(hOver, SW_SHOWNOACTIVATE);
        Pump();
        Content(hOver, 150, 120, 100, 100, HALF_BLUE);
    }
    Pump();
    CHECK(FALSE, "put there");

    if (g_bSurfaces)
    {
        SetColour(hBelow, RGB(0, 0, 0));
        Pump();
        CHECK(bLate, "the window below turned black");
        SetColour(hBelow, RGB(200, 200, 0));
        Pump();
        CHECK(bLate, "the window below turned yellow");

        ShowWindow(hBelow, SW_HIDE);
        Pump();
        CHECK(FALSE, "the window below was hidden");
    }
    DestroyWindow(hOver);
    DestroyWindow(hBelow);
}

/* Moved without new content; hidden and shown; moved and changed by calls without a source; a see-through one */
static void Test_Changes(BELOW Kind, DWORD ExStyle)
{
    HWND hBelow = CreateBelow(Kind), hOver;
    POINT Pos = { 150, 120 };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 128, AC_SRC_ALPHA };
    BOOL bFirst = FALSE;
    COLORREF cBeside, c;

    if (!hBelow)
    {
        skip("no glass here\n");
        return;
    }
    hOver = CreateOver(ExStyle);
    ShowWindow(hOver, SW_SHOWNOACTIVATE);
    Content(hOver, 320, 320, 100, 100, HALF_BLUE);
    Pump();
    c = ScreenPixel(370, 370);
    ok(Near(c, Blend(RGB(0, 200, 0), 255)), "over the back window: 0x%06lx\n", c);
    SetWindowPos(hOver, NULL, 150, 120, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();
    CHECK(FALSE, "moved there by SetWindowPos");
    c = ScreenPixel(370, 370);
    ok(Near(c, RGB(0, 200, 0)), "where it was: 0x%06lx, expected green\n", c);

    g_cPaint = 0;
    ShowWindow(hOver, SW_HIDE);
    Pump();
    c = ScreenPixel(200, 170);
    cBeside = ScreenPixel(130, 170);
    ok(Near(c, cBeside), "hidden, over %s: 0x%06lx, expected 0x%06lx as beside it\n", Names[Kind], c, cBeside);
    ShowWindow(hOver, SW_SHOWNOACTIVATE);
    Pump();
    CHECK(FALSE, "hidden and shown again");
    ok(g_cPaint == 0, "%ld WM_PAINT when it was shown again\n", g_cPaint);

    /* No source and no flags: only the place changes */
    Pos.y = 130;
    ok(UpdateLayeredWindow(hOver, NULL, &Pos, NULL, NULL, NULL, 0, NULL, 0), "UpdateLayeredWindow without a source failed: %lu\n", GetLastError());
    Pump();
    CHECK(FALSE, "moved by UpdateLayeredWindow without a source");
    DestroyWindow(hOver);
    Pump();

    /* No source, a new constant alpha */
    hOver = CreateOver(ExStyle);
    ShowWindow(hOver, SW_SHOWNOACTIVATE);
    Content(hOver, 150, 120, 100, 100, HALF_BLUE);
    Pump();
    if (UpdateLayeredWindow(hOver, NULL, NULL, NULL, NULL, NULL, 0, &bf, ULW_ALPHA))
    {
        Pump();
        cBeside = ScreenPixel(130, 170);
        c = ScreenPixel(200, 170);
        ok(Near(c, Blend(cBeside, 128)), "alpha 128, over %s: 0x%06lx, expected a quarter blue over 0x%06lx\n", Names[Kind], c, cBeside);
    }
    DestroyWindow(hOver);
    DestroyWindow(hBelow);
}

/* The window over the others is gone from the screen where it was, also over a window without a surface */
static void Test_Leaves(BELOW Kind)
{
    HWND hBelow = CreateBelow(Kind), hOver;
    COLORREF c, cBeside;

    if (!hBelow)
    {
        skip("no glass here\n");
        return;
    }
    hOver = CreateOver(0);
    Content(hOver, 150, 120, 100, 100, HALF_BLUE);
    ShowWindow(hOver, SW_SHOWNOACTIVATE);
    Pump();
    DestroyWindow(hOver);
    Pump();
    cBeside = ScreenPixel(130, 170);
    c = ScreenPixel(200, 170);
    ok(Near(c, cBeside), "destroyed, over %s: 0x%06lx, expected 0x%06lx as beside it\n", Names[Kind], c, cBeside);
    DestroyWindow(hBelow);
}

/* What the window below gets new under the blue one (it grows, a child is shown, moves, is hidden) is painted: the blend
   shows it, and so does the window below when the blue one has gone */
static void Test_BelowChanges(void)
{
    static const char *What[] = { "it grew", "a child was shown", "a child moved there", "a child was hidden", "it was invalidated and moved" };
    HWND hBelow, hChild, hOver;
    COLORREF c, cNew;
    int i;

    for (i = 0; i < 5; i++)
    {
        hBelow = CreateBelow(BELOW_PLAIN);
        hChild = CreateWindowExW(0, L"LbColour", L"", WS_CHILD | (i >= 2 ? WS_VISIBLE : 0), i == 2 ? 5 : 80, 50, 60, 40,
                                 hBelow, NULL, GetModuleHandleW(NULL), NULL);
        SetWindowLongPtrW(hChild, GWLP_USERDATA, RGB(200, 200, 0));
        if (i == 0)
            SetWindowPos(hBelow, NULL, 0, 0, 90, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        hOver = CreateOver(0);
        ShowWindow(hOver, SW_SHOWNOACTIVATE);
        Content(hOver, 150, 120, 100, 100, HALF_BLUE);
        Pump();
        cNew = i == 3 || i == 0 ? RGB(200, 0, 0) : RGB(200, 200, 0);
        switch (i)
        {
            case 0: SetWindowPos(hBelow, NULL, 0, 0, 200, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); break;
            case 1: ShowWindow(hChild, SW_SHOW); break;
            case 2: SetWindowPos(hChild, NULL, 80, 50, 0, 0, SWP_NOSIZE | SWP_NOZORDER); break;
            case 3: ShowWindow(hChild, SW_HIDE); break;
            case 4:
                DestroyWindow(hChild);
                Pump();
                SetWindowLongPtrW(hBelow, GWLP_USERDATA, cNew);
                InvalidateRect(hBelow, NULL, FALSE);
                SetWindowPos(hBelow, NULL, 101, 100, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                break;
        }
        Pump();
        c = ScreenPixel(210, 170);
        ok(Near(c, Blend(cNew, 255)), "%s: 0x%06lx, expected blue over 0x%06lx\n", What[i], c, cNew);
        DestroyWindow(hOver);
        Pump();
        c = ScreenPixel(210, 170);
        ok(Near(c, cNew), "%s, the blue window destroyed: 0x%06lx, expected 0x%06lx\n", What[i], c, cNew);
        DestroyWindow(hBelow);
        Pump();
    }
}

/* The window below grew under the blue one and has not painted yet: its new part does not show, what is below it does */
static void Test_GrownNotPainted(void)
{
    HWND hBelow = CreateBelow(BELOW_PLAIN), hOver;
    COLORREF c;

    SetWindowPos(hBelow, NULL, 0, 0, 90, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Pump();
    hOver = CreateOver(0);
    ShowWindow(hOver, SW_SHOWNOACTIVATE);
    Content(hOver, 150, 120, 100, 100, HALF_BLUE);
    Pump();
    SetWindowPos(hBelow, NULL, 0, 0, 200, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Sleep(100);
    c = ScreenPixel(210, 170);
    ok(Near(c, Blend(RGB(0, 200, 0), 255)), "grown, not painted: 0x%06lx, expected blue over green\n", c);
    c = ScreenPixel(170, 170);
    ok(Near(c, Blend(RGB(200, 0, 0), 255)), "grown, the old part: 0x%06lx, expected blue over red\n", c);
    Pump();
    c = ScreenPixel(210, 170);
    ok(Near(c, Blend(RGB(200, 0, 0), 255)), "grown and painted: 0x%06lx, expected blue over red\n", c);
    DestroyWindow(hOver);
    DestroyWindow(hBelow);
    Pump();
}

/* A DC of the blue window that is held (got before its first content, or after it) draws nothing, also after the window moved */
static void Test_HeldDc(BOOL bBefore)
{
    const char *When = bBefore ? "got before the content" : "got after the content";
    HWND hBelow = CreateBelow(BELOW_PLAIN), hOver = CreateOver(0);
    RECT rc = { 0, 0, 100, 100 }, rcBox;
    HDC hdc = NULL;
    COLORREF c;
    int i;

    ShowWindow(hOver, SW_SHOWNOACTIVATE);
    if (bBefore)
        hdc = GetDC(hOver);
    Content(hOver, 120, 120, 100, 100, HALF_BLUE);
    if (!bBefore)
        hdc = GetDC(hOver);
    ok(hdc != NULL, "GetDC failed\n");
    for (i = 0; i < 2; i++)
    {
        if (i == 1)
            SetWindowPos(hOver, NULL, 150, 120, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        Pump();
        FillRect(hdc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
        GdiFlush();
        ok(GetClipBox(hdc, &rcBox) == NULLREGION, "DC %s, %s: the clip box is not empty\n", When, i ? "moved" : "not moved");
        SetColour(hBelow, i ? RGB(200, 200, 0) : RGB(0, 0, 0));
        Pump();
        c = ScreenPixel(200, 170);
        ok(Near(c, Blend(i ? RGB(200, 200, 0) : RGB(0, 0, 0), 255)), "DC %s, %s: 0x%06lx after a fill through it, expected the content\n",
           When, i ? "moved" : "not moved", c);
    }
    ReleaseDC(hOver, hdc);
    DestroyWindow(hOver);
    DestroyWindow(hBelow);
    Pump();
}

/* SetLayeredWindowAttributes for a window that had content: it paints itself again */
static void Test_AttributesAfterContent(void)
{
    HWND hOver = CreateWindowExW(EX_STYLE | WS_EX_LAYERED, L"LbColour", L"", WS_POPUP, 150, 120, 100, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    COLORREF c;

    SetWindowLongPtrW(hOver, GWLP_USERDATA, RGB(200, 0, 200));
    ShowWindow(hOver, SW_SHOWNOACTIVATE);
    Content(hOver, 150, 120, 100, 100, HALF_BLUE);
    Pump();
    c = ScreenPixel(200, 170);
    ok(Near(c, Blend(RGB(0, 200, 0), 255)), "content: 0x%06lx\n", c);
    if (SetLayeredWindowAttributes(hOver, 0, 255, LWA_ALPHA))
    {
        Pump();
        c = ScreenPixel(200, 170);
        ok(Near(c, RGB(200, 0, 200)), "attributes after content: 0x%06lx, expected what it paints\n", c);
    }
    DestroyWindow(hOver);
}

/* A window without a surface draws under a wholly transparent window with WS_EX_TRANSPARENT: the drawing shows */
static void Test_NoSurfaceDraws(BOOL bGlass)
{
    HWND hBelow = CreateBelow(bGlass ? BELOW_SHEET : BELOW_PLAIN), hOver;
    const char *What = bGlass ? "sheet of glass" : "17000 pixels wide";
    COLORREF cBeside, c;

    if (!hBelow)
    {
        skip("no glass here\n");
        return;
    }
    if (!bGlass)
    {
        SetWindowPos(hBelow, NULL, 0, 0, 17000, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        SetColour(hBelow, RGB(200, 0, 0));
        Pump();
    }
    hOver = CreateOver(WS_EX_TRANSPARENT);
    ShowWindow(hOver, SW_SHOWNOACTIVATE);
    Content(hOver, 150, 120, 100, 100, 0);
    Pump();
    SetColour(hBelow, RGB(200, 200, 0));
    Pump();
    cBeside = ScreenPixel(130, 170);
    c = ScreenPixel(200, 170);
    ok(Near(cBeside, RGB(200, 200, 0)), "%s: 0x%06lx beside the transparent window, expected yellow\n", What, cBeside);
    ok(Near(c, cBeside), "%s: 0x%06lx under the transparent window, expected 0x%06lx as beside it\n", What, c, cBeside);
    DestroyWindow(hOver);
    DestroyWindow(hBelow);
    Pump();
}

/* The window below moves out from under an opaque white one, with an invalid part there or growing past what has a surface:
   it does not take the white pixels along */
static void Test_MovedFromUnder(BOOL bGrow, DWORD ExStyle)
{
    HWND hBelow = CreateBelow(BELOW_PLAIN), hOver = CreateOver(ExStyle);
    const char *What = bGrow ? "moved and grown" : "moved with an invalid part";
    RECT rc = { 40, 10, 160, 130 };
    COLORREF c;

    ShowWindow(hOver, SW_SHOWNOACTIVATE);
    Content(hOver, 150, 120, 100, 100, 0xFFFFFFFF);
    Pump();
    c = ScreenPixel(200, 170);
    ok(Near(c, RGB(255, 255, 255)), "%s: 0x%06lx, expected white\n", What, c);
    if (!bGrow)
        InvalidateRect(hBelow, &rc, FALSE);
    SetWindowPos(hBelow, NULL, 220, 100, bGrow ? 17000 : 200, 200, SWP_NOZORDER | SWP_NOACTIVATE);
    /* (200, 170) came to (320, 170) */
    c = ScreenPixel(320, 170);
    ok(!Near(c, RGB(255, 255, 255)), "%s, style 0x%lx: white in the window below, not painted yet\n", What, ExStyle);
    Pump();
    c = ScreenPixel(320, 170);
    ok(Near(c, RGB(200, 0, 0)), "%s, style 0x%lx: 0x%06lx, expected red\n", What, ExStyle, c);
    DestroyWindow(hOver);
    DestroyWindow(hBelow);
    Pump();
}

/* The first update copies nothing (a source range outside the bitmap, or an empty dirty rectangle): what is below shows */
static void Test_FirstUpdateEmpty(BOOL bDirty, BOOL bPixelAlpha)
{
    const char *What = !bPixelAlpha ? "empty dirty rectangle, no alpha in the pixels" :
                       bDirty ? "empty dirty rectangle" : "source outside the bitmap";
    HWND hBelow = CreateBelow(BELOW_PLAIN), hOver = CreateOver(0);
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 100, -100, 1, 32, BI_RGB } };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, bPixelAlpha ? AC_SRC_ALPHA : 0 };
    POINT Src = { bDirty ? 0 : 500, 0 };
    SIZE Size = { 100, 100 };
    RECT rcEmpty = { 0, 0, 0, 0 };
    UPDATELAYEREDWINDOWINFO Info = { sizeof(Info) };
    HDC hdc = CreateCompatibleDC(NULL);
    DWORD *Bits = NULL;
    HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (PVOID *)&Bits, NULL, 0);
    HGDIOBJ old = SelectObject(hdc, hbm);
    COLORREF c;

    if (Bits)
        memset(Bits, 0xFF, 100 * 100 * sizeof(DWORD));
    ShowWindow(hOver, SW_SHOWNOACTIVATE);
    Info.psize = &Size;
    Info.hdcSrc = hdc;
    Info.pptSrc = &Src;
    Info.pblend = &bf;
    Info.dwFlags = ULW_ALPHA;
    Info.prcDirty = bDirty ? &rcEmpty : NULL;
    UpdateLayeredWindowIndirect(hOver, &Info);
    Pump();
    c = ScreenPixel(200, 170);
    ok(Near(c, RGB(200, 0, 0)), "%s: 0x%06lx, expected the red window below\n", What, c);
    Content(hOver, 150, 120, 100, 100, HALF_BLUE);
    Pump();
    c = ScreenPixel(200, 170);
    ok(Near(c, Blend(RGB(200, 0, 0), 255)), "%s, then content: 0x%06lx, expected blue over red\n", What, c);
    SelectObject(hdc, old);
    DeleteObject(hbm);
    DeleteDC(hdc);
    DestroyWindow(hOver);
    DestroyWindow(hBelow);
    Pump();
}

START_TEST(LayeredBelow)
{
    WNDCLASSW wc = { 0 };
    SYSTEM_INFO si;
    HWND hBack;
    BELOW Kind;

    GetNativeSystemInfo(&si);
    g_bSurfaces = !is_reactos() || si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpfnWndProc = ColourProc;
    wc.lpszClassName = L"LbColour";
    RegisterClassW(&wc);
    wc.lpfnWndProc = OverProc;
    wc.lpszClassName = L"LbOver";
    RegisterClassW(&wc);
    hBack = CreateWindowExW(EX_STYLE, L"LbColour", L"", WS_POPUP, 50, 50, 420, 420, NULL, NULL, wc.hInstance, NULL);
    SetWindowLongPtrW(hBack, GWLP_USERDATA, RGB(0, 200, 0));
    ShowWindow(hBack, SW_SHOWNOACTIVATE);
    UpdateWindow(hBack);
    Pump();

    for (Kind = 0; Kind < BELOW_KINDS; Kind++)
    {
        Test_Over(Kind, FALSE);
        if (g_bSurfaces)
            Test_Over(Kind, TRUE);
        Test_Leaves(Kind);
    }
    if (g_bSurfaces)
    {
        Test_Changes(BELOW_PLAIN, 0);
        Test_Changes(BELOW_PLAIN, WS_EX_TRANSPARENT);
        Test_Changes(BELOW_ALPHA255, 0);
        Test_Changes(BELOW_SHEET, 0);
        Test_BelowChanges();
        Test_GrownNotPainted();
        Test_HeldDc(TRUE);
        Test_HeldDc(FALSE);
        Test_AttributesAfterContent();
        Test_NoSurfaceDraws(TRUE);
        Test_NoSurfaceDraws(FALSE);
        Test_MovedFromUnder(FALSE, 0);
        Test_MovedFromUnder(FALSE, WS_EX_TRANSPARENT);
        Test_MovedFromUnder(TRUE, 0);
        Test_MovedFromUnder(TRUE, WS_EX_TRANSPARENT);
        Test_FirstUpdateEmpty(FALSE, TRUE);
        Test_FirstUpdateEmpty(TRUE, TRUE);
        Test_FirstUpdateEmpty(TRUE, FALSE);
    }
    else
    {
        skip("no window surfaces: the content is blended once\n");
    }
    DestroyWindow(hBack);
}
