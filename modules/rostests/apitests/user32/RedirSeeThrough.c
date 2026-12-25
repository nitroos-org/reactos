/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A top-level WS_EX_TRANSPARENT window over a window that draws
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * With window surfaces a WS_EX_TRANSPARENT window that painted itself stays on the screen when the window below it
 * draws, and is not asked to paint again. One that paints nothing shows what is below it, also what is drawn there
 * later; one that drew a shape covers the box of the shape, also after it lost the style. Between child windows, which
 * draw into one surface, the lower one draws over the upper one. The colours and the paint counts are those of
 * Windows 10. Without surfaces (i386) the lower window draws over a top-level one too: those checks are left out there.
 */

#include "precomp.h"

#define GREEN  RGB(0, 160, 0)
#define BLUE   RGB(0, 0, 200)
#define YELLOW RGB(230, 230, 0)
#define RED    RGB(220, 0, 0)

#define WM_DRAWNOW  (WM_APP + 1)    /* wParam: the colour; drawn with GetDC, without a paint message */
#define WM_PAINTNOW (WM_APP + 2)    /* invalidated and painted */
#define WM_CLOSENOW (WM_APP + 3)

static HWND ghLower, ghUpper, ghTop;
static COLORREF gLowerColor;
static BOOL gUpperPaints;
static volatile LONG gUpperPaintCount;
static HANDLE ghReady;

static void Fill(HDC hdc, HWND hwnd, COLORREF Color)
{
    HBRUSH hbr = CreateSolidBrush(Color);
    RECT rc;

    GetClientRect(hwnd, &rc);
    FillRect(hdc, &rc, hbr);
    DeleteObject(hbr);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    HDC hdc;

    switch (msg)
    {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            hdc = BeginPaint(hwnd, &ps);
            if (hwnd == ghUpper)
            {
                InterlockedIncrement(&gUpperPaintCount);
                if (gUpperPaints)
                    Fill(hdc, hwnd, RED);
            }
            else
            {
                Fill(hdc, hwnd, hwnd == ghLower ? gLowerColor : RGB(255, 255, 255));
            }
            EndPaint(hwnd, &ps);
            return 0;

        case WM_DRAWNOW:
            hdc = GetDC(hwnd);
            Fill(hdc, hwnd, (COLORREF)wParam);
            ReleaseDC(hwnd, hdc);
            GdiFlush();
            return 0;

        case WM_PAINTNOW:
            InvalidateRect(hwnd, NULL, TRUE);
            UpdateWindow(hwnd);
            return 0;

        case WM_CLOSENOW:
            DestroyWindow(hwnd);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void Pump(DWORD Ms)
{
    DWORD Start = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    } while (GetTickCount() - Start < Ms);
}

static COLORREF ScreenPixel(int x, int y)
{
    HDC hdc = GetDC(NULL);
    COLORREF Color = GetPixel(hdc, x, y);

    ReleaseDC(NULL, hdc);
    return Color;
}

static HWND CreateLower(void)
{
    return CreateWindowExW(ghTop ? 0 : WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"RedirSeeThrough", L"lower",
                           WS_VISIBLE | (ghTop ? WS_CHILD | WS_CLIPSIBLINGS : WS_POPUP), ghTop ? 0 : 200, ghTop ? 0 : 200, 400, 300,
                           ghTop, NULL, GetModuleHandleW(NULL), NULL);
}

static DWORD WINAPI LowerThread(LPVOID Unused)
{
    MSG msg;

    ghLower = CreateLower();
    SetEvent(ghReady);
    while (ghLower && IsWindow(ghLower) && GetMessageW(&msg, NULL, 0, 0) > 0)
        DispatchMessageW(&msg);
    return 0;
}

/* A covered window reads its own content from its DC only when it has a surface */
static BOOL HasSurfaces(void)
{
    HWND hwnd, hwndOver;
    COLORREF Color;
    HDC hdc;

    ghTop = NULL;
    ghLower = ghUpper = NULL;
    gLowerColor = GREEN;
    hwnd = ghLower = CreateLower();
    Pump(100);
    hwndOver = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"RedirSeeThrough", L"over", WS_POPUP | WS_VISIBLE, 200, 200, 400, 300,
                               NULL, NULL, GetModuleHandleW(NULL), NULL);
    Pump(100);
    hdc = GetDC(hwnd);
    Color = GetPixel(hdc, 100, 100);
    ReleaseDC(hwnd, hdc);
    DestroyWindow(hwndOver);
    DestroyWindow(hwnd);
    ghLower = NULL;
    Pump(50);
    return Color == GREEN;
}

static void Check(const char *Name, const char *Step, int x, int y, COLORREF Expected, LONG Paints)
{
    COLORREF Over, Beside;

    Pump(150);
    Over = ScreenPixel(x, y);
    Beside = ScreenPixel(210, 210);
    ok(Over == Expected, "%s: %s: %06lx at the upper window, expected %06lx\n", Name, Step, Over, Expected);
    ok(Beside != RED, "%s: %s: %06lx beside the upper window\n", Name, Step, Beside);
    if (Paints >= 0)
        ok(gUpperPaintCount == Paints, "%s: %s: the upper window painted %ld times, expected %ld\n", Name, Step, gUpperPaintCount, Paints);
    gUpperPaintCount = 0;
}

static void TestCase(const char *Name, DWORD ExStyle, BOOL UpperPaints, BOOL Thread, BOOL Child, BOOL Covers)
{
    HANDLE hThread = NULL;
    DWORD ThreadId = 0;

    gUpperPaints = UpperPaints;
    gLowerColor = GREEN;
    ghTop = ghUpper = ghLower = NULL;
    if (Child)
    {
        ghTop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"RedirSeeThrough", L"top", WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN,
                                200, 200, 400, 300, NULL, NULL, GetModuleHandleW(NULL), NULL);
    }
    if (Thread)
    {
        ResetEvent(ghReady);
        hThread = CreateThread(NULL, 0, LowerThread, NULL, 0, &ThreadId);
        WaitForSingleObject(ghReady, 5000);
    }
    else
    {
        ghLower = CreateLower();
    }
    Pump(100);
    ghUpper = CreateWindowExW(ExStyle | (Child ? 0 : WS_EX_TOPMOST | WS_EX_NOACTIVATE), L"RedirSeeThrough", L"upper",
                              Child ? WS_CHILD | WS_CLIPSIBLINGS : WS_POPUP, Child ? 60 : 260, Child ? 60 : 260, 160, 60,
                              ghTop, NULL, GetModuleHandleW(NULL), NULL);
    ok(ghLower && ghUpper, "%s: no windows, error %lu\n", Name, GetLastError());
    if (ghLower && ghUpper)
    {
        gUpperPaintCount = 0;
        SetWindowPos(ghUpper, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        Check(Name, "shown", 300, 290, UpperPaints ? RED : GREEN, 1);

        SendMessageW(ghLower, WM_DRAWNOW, BLUE, 0);
        Check(Name, "the lower one draws blue", 300, 290, Covers ? RED : BLUE, 0);

        gLowerColor = YELLOW;
        SendMessageW(ghLower, WM_PAINTNOW, 0, 0);
        Check(Name, "the lower one paints yellow", 300, 290, Covers ? RED : YELLOW, 0);

        SendMessageW(ghUpper, WM_PAINTNOW, 0, 0);
        Check(Name, "the upper one paints", 300, 290, UpperPaints ? RED : YELLOW, 1);

        SetWindowPos(ghUpper, NULL, Child ? 260 : 460, Child ? 160 : 360, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        Check(Name, "moved away, the old place", 300, 290, YELLOW, -1);
        Check(Name, "moved away, the new place", 500, 390, UpperPaints ? RED : YELLOW, -1);

        ShowWindow(ghUpper, SW_HIDE);
        Check(Name, "hidden", 500, 390, YELLOW, 0);
    }
    if (ghUpper)
        DestroyWindow(ghUpper);
    if (ghLower)
        SendMessageW(ghLower, WM_CLOSENOW, 0, 0);
    if (ghTop)
        DestroyWindow(ghTop);
    if (hThread)
    {
        PostThreadMessageW(ThreadId, WM_NULL, 0, 0);
        ok(WaitForSingleObject(hThread, 5000) == WAIT_OBJECT_0, "%s: the thread did not end\n", Name);
        CloseHandle(hThread);
    }
    ghTop = ghUpper = ghLower = NULL;
    Pump(50);
}

#define UPPER_CX 160
#define UPPER_CY 120

/* The pixels of a rectangle of a DC (the screen, or a window) */
static BOOL ReadPixels(HDC hdc, int x, int y, DWORD *pBits)
{
    BITMAPINFO bmi;
    HBITMAP hbm, hbmOld;
    void *pv = NULL;
    HDC hdcMem;
    BOOL bRet;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = UPPER_CX;
    bmi.bmiHeader.biHeight = -UPPER_CY;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    hdcMem = CreateCompatibleDC(hdc);
    hbm = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, &pv, NULL, 0);
    if (!hbm)
    {
        DeleteDC(hdcMem);
        return FALSE;
    }
    hbmOld = SelectObject(hdcMem, hbm);
    bRet = BitBlt(hdcMem, 0, 0, UPPER_CX, UPPER_CY, hdc, x, y, SRCCOPY);
    GdiFlush();
    CopyMemory(pBits, pv, UPPER_CX * UPPER_CY * sizeof(DWORD));
    SelectObject(hdcMem, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    return bRet;
}

static DWORD gPixels[2][UPPER_CX * UPPER_CY];

/* How many pixels of the upper window's place on the screen have the colour */
static void CheckCount(const char *Name, const char *Step, COLORREF Color, int Expected)
{
    DWORD Bgr = RGB(GetBValue(Color), GetGValue(Color), GetRValue(Color));
    HDC hdc;
    int i, Count = 0;

    Pump(150);
    hdc = GetDC(NULL);
    ok(ReadPixels(hdc, 260, 260, gPixels[0]), "%s: %s: the screen was not read\n", Name, Step);
    ReleaseDC(NULL, hdc);
    for (i = 0; i < UPPER_CX * UPPER_CY; i++)
        Count += (gPixels[0][i] & 0xFFFFFF) == Bgr;
    ok(Count == Expected, "%s: %s: %d pixels of the colour %06lx, expected %d\n", Name, Step, Count, Color, Expected);
}

static void CheckLower(const char *Name, const char *Step, int Expected)
{
    char Text[100];

    sprintf(Text, "%s, the lower one draws blue", Step);
    SendMessageW(ghLower, WM_DRAWNOW, BLUE, 0);
    CheckCount(Name, Text, BLUE, Expected);
    sprintf(Text, "%s, the lower one paints yellow", Step);
    SendMessageW(ghLower, WM_PAINTNOW, 0, 0);
    CheckCount(Name, Text, YELLOW, Expected);
}

static void CreatePair(const char *Name, DWORD ExStyle)
{
    gUpperPaints = FALSE;
    gLowerColor = YELLOW;
    ghTop = NULL;
    ghLower = CreateLower();
    Pump(100);
    ghUpper = CreateWindowExW(ExStyle | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"RedirSeeThrough", L"upper", WS_POPUP,
                              260, 260, UPPER_CX, UPPER_CY, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(ghLower && ghUpper, "%s: no windows, error %lu\n", Name, GetLastError());
    SetWindowPos(ghUpper, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    Pump(100);
}

static void DestroyPair(void)
{
    if (ghUpper)
        DestroyWindow(ghUpper);
    if (ghLower)
        DestroyWindow(ghLower);
    ghUpper = ghLower = NULL;
    Pump(50);
}

static void FillPart(HWND hwnd, int Left, int Top, int Right, int Bottom)
{
    HBRUSH hbr = CreateSolidBrush(RED);
    HDC hdc = GetDC(hwnd);
    RECT rc = { Left, Top, Right, Bottom };

    FillRect(hdc, &rc, hbr);
    ReleaseDC(hwnd, hdc);
    DeleteObject(hbr);
}

static void FillLeft(HWND hwnd, int Width)
{
    FillPart(hwnd, 0, 0, Width, UPPER_CY);
}

/* What covers the windows below is the box of what was drawn */
static void TestDrawnPart(void)
{
    LONG_PTR ExStyle;
    HGDIOBJ hbrOld, hpenOld;
    HRGN hrgn;
    HDC hdc;

    CreatePair("ellipse", WS_EX_TRANSPARENT);
    CheckCount("ellipse", "nothing drawn", YELLOW, UPPER_CX * UPPER_CY);
    hdc = GetDC(ghUpper);
    hbrOld = SelectObject(hdc, CreateSolidBrush(RED));
    hpenOld = SelectObject(hdc, CreatePen(PS_SOLID, 1, RED));
    Ellipse(hdc, 40, 30, 120, 90);
    DeleteObject(SelectObject(hdc, hpenOld));
    DeleteObject(SelectObject(hdc, hbrOld));
    ReleaseDC(ghUpper, hdc);
    CheckCount("ellipse", "drawn", YELLOW, UPPER_CX * UPPER_CY - 80 * 60);
    CheckLower("ellipse", "drawn", UPPER_CX * UPPER_CY - 80 * 60);
    DestroyPair();

    /* Moved by less than its size: at the old place the window below shows again, also inside the new one. The counts are
       those of the place where the upper window was at first */
    CreatePair("moved a little", WS_EX_TRANSPARENT);
    FillPart(ghUpper, 40, 30, 120, 90);
    CheckCount("moved a little", "drawn", RED, 80 * 60);
    SetWindowPos(ghUpper, NULL, 270, 270, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    CheckCount("moved a little", "by 10,10", RED, 80 * 60);
    CheckCount("moved a little", "by 10,10", YELLOW, UPPER_CX * UPPER_CY - 80 * 60);
    CheckLower("moved a little", "by 10,10", UPPER_CX * UPPER_CY - 80 * 60);
    SetWindowPos(ghUpper, NULL, 260, 260, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    CheckCount("moved a little", "and back", RED, 80 * 60);
    CheckCount("moved a little", "and back", YELLOW, UPPER_CX * UPPER_CY - 80 * 60);
    SetWindowPos(ghUpper, NULL, 160, 260, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    CheckCount("moved a little", "to the left by 100", RED, 20 * 60);
    CheckCount("moved a little", "to the left by 100", YELLOW, UPPER_CX * UPPER_CY - 20 * 60);
    DestroyPair();

    /* The window region hides a part of what was drawn; it comes back with the region gone, without being drawn again */
    CreatePair("region", WS_EX_TRANSPARENT);
    FillLeft(ghUpper, UPPER_CX);
    CheckCount("region", "all drawn", RED, UPPER_CX * UPPER_CY);
    hrgn = CreateRectRgn(0, 0, 60, UPPER_CY);
    SetWindowRgn(ghUpper, hrgn, TRUE);
    CheckCount("region", "the left 60", RED, 60 * UPPER_CY);
    CheckLower("region", "the left 60", (UPPER_CX - 60) * UPPER_CY);
    SetWindowRgn(ghUpper, NULL, TRUE);
    CheckCount("region", "none", RED, UPPER_CX * UPPER_CY);
    CheckLower("region", "none", 0);
    DestroyPair();

    /* Without the style the window goes on showing what is below it where it was not drawn */
    CreatePair("style", WS_EX_TRANSPARENT);
    FillLeft(ghUpper, UPPER_CX / 2);
    CheckCount("style", "the left half drawn", RED, UPPER_CX / 2 * UPPER_CY);
    CheckLower("style", "the left half drawn", UPPER_CX / 2 * UPPER_CY);
    ExStyle = GetWindowLongPtrW(ghUpper, GWL_EXSTYLE);
    SetWindowLongPtrW(ghUpper, GWL_EXSTYLE, ExStyle & ~WS_EX_TRANSPARENT);
    CheckCount("style", "taken away", RED, UPPER_CX / 2 * UPPER_CY);
    CheckCount("style", "taken away", YELLOW, UPPER_CX / 2 * UPPER_CY);
    CheckLower("style", "taken away", UPPER_CX / 2 * UPPER_CY);
    SetWindowPos(ghUpper, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    CheckCount("style", "taken away, SWP_FRAMECHANGED", RED, UPPER_CX / 2 * UPPER_CY);
    CheckLower("style", "taken away, SWP_FRAMECHANGED", UPPER_CX / 2 * UPPER_CY);
    SetWindowLongPtrW(ghUpper, GWL_EXSTYLE, ExStyle);
    CheckCount("style", "given back", RED, UPPER_CX / 2 * UPPER_CY);
    CheckLower("style", "given back", UPPER_CX / 2 * UPPER_CY);
    FillLeft(ghUpper, UPPER_CX);
    CheckLower("style", "all drawn", 0);
    DestroyPair();

    /* Also after it was hidden and shown again without the style: what it drew before is gone, and it covers what it draws */
    CreatePair("hidden", WS_EX_TRANSPARENT);
    FillLeft(ghUpper, UPPER_CX / 2);
    SetWindowLongPtrW(ghUpper, GWL_EXSTYLE, GetWindowLongPtrW(ghUpper, GWL_EXSTYLE) & ~WS_EX_TRANSPARENT);
    CheckLower("hidden", "the left half drawn, the style taken away", UPPER_CX / 2 * UPPER_CY);
    ShowWindow(ghUpper, SW_HIDE);
    CheckCount("hidden", "hidden", YELLOW, UPPER_CX * UPPER_CY);
    ShowWindow(ghUpper, SW_SHOWNOACTIVATE);
    CheckCount("hidden", "shown again", YELLOW, UPPER_CX * UPPER_CY);
    CheckLower("hidden", "shown again", UPPER_CX * UPPER_CY);
    FillLeft(ghUpper, UPPER_CX / 2);
    CheckCount("hidden", "shown again, the left half drawn", RED, UPPER_CX / 2 * UPPER_CY);
    CheckLower("hidden", "shown again, the left half drawn", UPPER_CX / 2 * UPPER_CY);
    DestroyPair();
}

/* Everything a shape or a path draws into a window reaches the screen */
static const char * const ShapeNames[] =
{
    "Ellipse", "RoundRect", "Arc", "Arc, one point", "ArcTo", "AngleArc", "Chord", "Pie", "PolyBezier",
    "FillPath", "StrokePath", "StrokeAndFillPath", "Polygon", "LineTo"
};

static void DrawShape(HDC hdc, int Shape)
{
    POINT apt[4] = { { 20, 100 }, { 5, 5 }, { 150, 115 }, { 140, 15 } };

    MoveToEx(hdc, 80, 60, NULL);
    if (Shape >= 9 && Shape <= 11)
    {
        BeginPath(hdc);
        MoveToEx(hdc, 80, 10, NULL);
        LineTo(hdc, 150, 100);
        LineTo(hdc, 10, 90);
        CloseFigure(hdc);
        EndPath(hdc);
    }
    switch (Shape)
    {
        case 0: Ellipse(hdc, 21, 11, 142, 104); break;
        case 1: RoundRect(hdc, 21, 11, 142, 104, 31, 23); break;
        case 2: Arc(hdc, 21, 11, 142, 104, 150, 20, 10, 80); break;
        case 3: Arc(hdc, 21, 11, 142, 104, 150, 20, 150, 20); break;
        case 4: ArcTo(hdc, 21, 11, 142, 104, 150, 20, 10, 80); break;
        case 5: AngleArc(hdc, 80, 60, 45, 30.0f, 200.0f); break;
        case 6: Chord(hdc, 21, 11, 142, 104, 150, 20, 10, 80); break;
        case 7: Pie(hdc, 21, 11, 142, 104, 150, 20, 10, 80); break;
        case 8: PolyBezier(hdc, apt, 4); break;
        case 9: FillPath(hdc); break;
        case 10: StrokePath(hdc); break;
        case 11: StrokeAndFillPath(hdc); break;
        case 12: Polygon(hdc, apt, 4); break;
        case 13: LineTo(hdc, 150, 13); break;
    }
}

enum { MODE_PLAIN, MODE_ROTATED, MODE_RTL, MODE_XOR, MODE_NOT, MODE_MITER, MODE_DASH, MODE_CLIP, MODE_COUNT };
static const char * const ModeNames[] = { "plain", "rotated", "right to left", "R2_XORPEN", "R2_NOT", "miter joins", "dashes", "clip region" };

static void TestShapeShown(int Shape, int Mode, int PenWidth)
{
    static const XFORM Identity = { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
    /* A turn by 30 degrees to 80 % around 80,60 */
    static const XFORM Turn = { 0.6928f, 0.4f, -0.4f, 0.6928f, 48.576f, -13.568f };
    LOGBRUSH lb = { BS_SOLID, RED, 0 };
    POINT Edges[2] = { { 0, 0 }, { UPPER_CX, 0 } };
    HGDIOBJ hbrOld, hpenOld;
    int i, Wrong, Drawn;
    HPEN hpen;
    HRGN hrgn;
    HDC hdc;

    SendMessageW(ghLower, WM_DRAWNOW, GREEN, 0);
    Pump(20);
    hdc = GetDC(ghLower);
    if (Mode == MODE_CLIP)
    {
        hrgn = CreateRectRgn(100, 90, 170, 150);
        SelectClipRgn(hdc, hrgn);
        DeleteObject(hrgn);
    }
    SetViewportOrgEx(hdc, 60, 60, NULL);
    if (Mode == MODE_ROTATED)
    {
        SetGraphicsMode(hdc, GM_ADVANCED);
        ok(SetWorldTransform(hdc, &Turn), "SetWorldTransform failed\n");
    }
    else if (Mode == MODE_RTL)
    {
        /* The same place in the window: a viewport origin moves to the left in this layout */
        SetLayout(hdc, LAYOUT_RTL);
        SetViewportOrgEx(hdc, 0, 60, NULL);
        ok(LPtoDP(hdc, Edges, 2), "LPtoDP failed\n");
        SetViewportOrgEx(hdc, min(Edges[0].x, Edges[1].x) - 60, 60, NULL);
    }
    else if (Mode == MODE_XOR || Mode == MODE_NOT)
    {
        SetROP2(hdc, Mode == MODE_XOR ? R2_XORPEN : R2_NOT);
    }
    hbrOld = SelectObject(hdc, CreateSolidBrush(BLUE));
    if (PenWidth == 0)
        hpen = GetStockObject(NULL_PEN);
    else if (Mode == MODE_MITER || Mode == MODE_DASH)
        hpen = ExtCreatePen(PS_GEOMETRIC | PS_JOIN_MITER | PS_ENDCAP_FLAT | (Mode == MODE_DASH ? PS_DASH : PS_SOLID), PenWidth, &lb, 0, NULL);
    else
        hpen = CreatePen(PS_SOLID, PenWidth, RED);
    hpenOld = SelectObject(hdc, hpen);
    DrawShape(hdc, Shape);
    DeleteObject(SelectObject(hdc, hpenOld));
    DeleteObject(SelectObject(hdc, hbrOld));
    SetROP2(hdc, R2_COPYPEN);
    SetLayout(hdc, 0);
    SetWorldTransform(hdc, &Identity);
    SetGraphicsMode(hdc, GM_COMPATIBLE);
    SetViewportOrgEx(hdc, 0, 0, NULL);
    SelectClipRgn(hdc, NULL);
    ReleaseDC(ghLower, hdc);
    Pump(40);

    hdc = GetDC(ghLower);
    ok(ReadPixels(hdc, 60, 60, gPixels[0]), "%s, %s, pen %d: the window was not read\n", ShapeNames[Shape], ModeNames[Mode], PenWidth);
    ReleaseDC(ghLower, hdc);
    hdc = GetDC(NULL);
    ok(ReadPixels(hdc, 260, 260, gPixels[1]), "%s, %s, pen %d: the screen was not read\n", ShapeNames[Shape], ModeNames[Mode], PenWidth);
    ReleaseDC(NULL, hdc);
    for (i = Wrong = Drawn = 0; i < UPPER_CX * UPPER_CY; i++)
    {
        Wrong += (gPixels[0][i] & 0xFFFFFF) != (gPixels[1][i] & 0xFFFFFF);
        Drawn += (gPixels[0][i] & 0xFFFFFF) != RGB(GetBValue(GREEN), GetGValue(GREEN), GetRValue(GREEN));
    }
    ok(Wrong == 0, "%s, %s, pen %d: %d pixels of the window are not on the screen\n", ShapeNames[Shape], ModeNames[Mode], PenWidth, Wrong);
    if (PenWidth && Mode != MODE_CLIP)
        ok(Drawn != 0 || Shape == 9, "%s, %s, pen %d: nothing was drawn\n", ShapeNames[Shape], ModeNames[Mode], PenWidth);
}

static void TestShapesShown(void)
{
    static const int PenWidths[] = { 0, 1, 2, 9 };
    int Shape, Mode, Pen;

    ghTop = NULL;
    gLowerColor = GREEN;
    ghLower = CreateLower();
    Pump(100);
    for (Shape = 0; Shape < (int)_countof(ShapeNames); Shape++)
    {
        for (Pen = 0; Pen < (int)_countof(PenWidths); Pen++)
            TestShapeShown(Shape, MODE_PLAIN, PenWidths[Pen]);
        for (Mode = MODE_PLAIN + 1; Mode < MODE_COUNT; Mode++)
            TestShapeShown(Shape, Mode, 9);
        TestShapeShown(Shape, MODE_ROTATED, 1);
        TestShapeShown(Shape, MODE_RTL, 1);
    }
    DestroyWindow(ghLower);
    ghLower = NULL;
    Pump(50);
}

/* A window that draws very many separate pixels, each shown at once, holds up neither itself nor the window below it */
static void TestManyPixels(void)
{
    enum { CX = 800, CY = 500, LIMIT = 20000 };
    DWORD Start, Time;
    int x, y, i, Count = 0;
    HDC hdc;

    CreatePair("many pixels", WS_EX_TRANSPARENT);
    SetWindowPos(ghUpper, NULL, 0, 0, CX, CY, SWP_NOZORDER | SWP_NOACTIVATE);
    Pump(100);
    Start = GetTickCount();
    for (y = 0; y < CY && GetTickCount() - Start < LIMIT; y += 2)
    {
        for (x = 0; x < CX; x += 2)
        {
            hdc = GetDC(ghUpper);
            SetPixelV(hdc, x, y, RED);
            ReleaseDC(ghUpper, hdc);
            Count++;
        }
    }
    Time = GetTickCount() - Start;
    trace("%d pixels in %lu ms\n", Count, Time);
    ok(Count == CX / 2 * (CY / 2), "only %d pixels were drawn in %lu ms\n", Count, Time);

    /* Every move of the lower window computes what is visible of it again */
    Start = GetTickCount();
    for (i = 0; i < 100 && GetTickCount() - Start < LIMIT; i++)
    {
        SetWindowPos(ghLower, NULL, 200 + (i & 1), 200, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(ghLower, WM_DRAWNOW, BLUE, 0);
    }
    Time = GetTickCount() - Start;
    trace("the lower window moved and drew %d times in %lu ms\n", i, Time);
    ok(Time < 5000, "the lower window moved and drew %d times in %lu ms\n", i, Time);
    DestroyPair();
}

START_TEST(RedirSeeThrough)
{
    WNDCLASSW wc;
    HDC hdc;
    POINT pt;
    int Bpp;

    hdc = GetDC(NULL);
    Bpp = GetDeviceCaps(hdc, BITSPIXEL);
    ReleaseDC(NULL, hdc);
    if (Bpp < 24)
    {
        skip("screen has fewer than 24 bits per pixel\n");
        return;
    }

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"RedirSeeThrough";
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    ok(RegisterClassW(&wc) != 0, "RegisterClass failed, error %lu\n", GetLastError());
    ghReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    GetCursorPos(&pt);
    SetCursorPos(10, 10);

    TestCase("no WS_EX_TRANSPARENT", 0, TRUE, FALSE, FALSE, TRUE);
    if (HasSurfaces())
    {
        TestCase("paints", WS_EX_TRANSPARENT, TRUE, FALSE, FALSE, TRUE);
        TestCase("paints, other thread", WS_EX_TRANSPARENT, TRUE, TRUE, FALSE, TRUE);
        TestCase("paints nothing", WS_EX_TRANSPARENT, FALSE, FALSE, FALSE, FALSE);
        TestCase("paints nothing, other thread", WS_EX_TRANSPARENT, FALSE, TRUE, FALSE, FALSE);
        TestDrawnPart();
        TestManyPixels();
    }
    else
    {
        skip("windows have no surfaces\n");
    }
    TestCase("children, paints", WS_EX_TRANSPARENT, TRUE, FALSE, TRUE, FALSE);
    TestCase("children, paints nothing", WS_EX_TRANSPARENT, FALSE, FALSE, TRUE, FALSE);
    TestShapesShown();

    SetCursorPos(pt.x, pt.y);
    CloseHandle(ghReady);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
