/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Primitives that draw through other primitives (polylines, wide pens, paths) give the same
 *                  pixels on a window, across the visible mouse pointer, as on a memory DC
 */

#include "precomp.h"

#define WIDTH  160
#define HEIGHT 120
#define PTR_X  80
#define PTR_Y  60

static HWND ghwnd;
static HDC ghdcWnd;
static HDC ghdcRead;
static HBITMAP ghbmRead;
static ULONG *gpulRead;
static int gOrgX, gOrgY;

static LRESULT CALLBACK
WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;

    switch (msg)
    {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void
Pump(void)
{
    MSG msg;
    DWORD end = GetTickCount() + 60;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(5);
    } while ((LONG)(GetTickCount() - end) < 0);
}

static HBITMAP
CreateBits32(HDC hdc, ULONG **ppulBits)
{
    BITMAPINFO bmi = {{sizeof(BITMAPINFOHEADER), WIDTH, -HEIGHT, 1, 32, BI_RGB}};

    return CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (PVOID*)ppulBits, NULL, 0);
}

static void
FillBase(HDC hdc)
{
    HBRUSH hbr = CreateSolidBrush(RGB(0x20, 0x50, 0x80));
    RECT rc = {0, 0, WIDTH, HEIGHT};

    FillRect(hdc, &rc, hbr);
    DeleteObject(hbr);
}

static HPEN
WidePen(int width, COLORREF cr)
{
    LOGBRUSH lb = {BS_SOLID, cr, 0};

    return ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_FLAT | PS_JOIN_MITER, width, &lb, 0, NULL);
}

typedef void (*DRAWPROC)(HDC hdc);

/* The points run across the pointer */
static const POINT gaptZig[] = {{10, 10}, {PTR_X + 6, PTR_Y + 8}, {150, 20}, {100, 110}, {20, 70}};

static void
DrawPolylineThin(HDC hdc)
{
    HPEN hpen = CreatePen(PS_SOLID, 1, RGB(0xF0, 0x30, 0x10));
    HGDIOBJ hOld = SelectObject(hdc, hpen);

    Polyline(hdc, gaptZig, ARRAYSIZE(gaptZig));
    SelectObject(hdc, hOld);
    DeleteObject(hpen);
}

static void
DrawPolylineWide(HDC hdc)
{
    HPEN hpen = WidePen(9, RGB(0x10, 0xE0, 0x40));
    HGDIOBJ hOld = SelectObject(hdc, hpen);

    Polyline(hdc, gaptZig, ARRAYSIZE(gaptZig));
    SelectObject(hdc, hOld);
    DeleteObject(hpen);
}

static void
DrawPolyPolylineWide(HDC hdc)
{
    static const POINT apt[] = {{5, 5}, {155, 115}, {5, 115}, {155, 5}, {PTR_X - 30, PTR_Y + 3}, {PTR_X + 30, PTR_Y + 3}};
    static const DWORD acpt[] = {2, 2, 2};
    HPEN hpen = WidePen(7, RGB(0xE0, 0xE0, 0x20));
    HGDIOBJ hOld = SelectObject(hdc, hpen);

    PolyPolyline(hdc, apt, acpt, ARRAYSIZE(acpt));
    SelectObject(hdc, hOld);
    DeleteObject(hpen);
}

static void
DrawPolyBezierAndTo(HDC hdc)
{
    static const POINT aptB[] = {{10, 100}, {PTR_X, 0}, {PTR_X + 10, 119}, {150, 30}};
    static const POINT aptT[] = {{PTR_X + 20, PTR_Y + 20}, {30, PTR_Y + 4}};
    HPEN hpen = WidePen(5, RGB(0xC0, 0x40, 0xC0));
    HGDIOBJ hOld = SelectObject(hdc, hpen);

    PolyBezier(hdc, aptB, ARRAYSIZE(aptB));
    MoveToEx(hdc, 140, 100, NULL);
    PolylineTo(hdc, aptT, ARRAYSIZE(aptT));
    PolyBezierTo(hdc, &aptB[1], 3);
    SelectObject(hdc, hOld);
    DeleteObject(hpen);
}

/* Several polygons with a fill and a wide pen: each one is filled and then stroked, one after the other */
static void
DrawPolyPolygonWide(HDC hdc)
{
    static const POINT apt[] =
    {
        {8, 8}, {60, 8}, {60, 50}, {8, 50},
        {PTR_X - 12, PTR_Y - 10}, {PTR_X + 30, PTR_Y - 10}, {PTR_X + 30, PTR_Y + 30}, {PTR_X - 12, PTR_Y + 30},
        {120, 70}, {155, 115}, {100, 115}
    };
    static const INT acpt[] = {4, 4, 3};
    HPEN hpen = WidePen(6, RGB(0xF0, 0xF0, 0xF0));
    HBRUSH hbr = CreateSolidBrush(RGB(0x90, 0x10, 0x30));
    HGDIOBJ hOldPen = SelectObject(hdc, hpen), hOldBr = SelectObject(hdc, hbr);

    PolyPolygon(hdc, apt, acpt, ARRAYSIZE(acpt));
    SelectObject(hdc, hOldPen);
    SelectObject(hdc, hOldBr);
    DeleteObject(hpen);
    DeleteObject(hbr);
}

static void
DrawPolygonWide(HDC hdc)
{
    static const POINT apt[] = {{20, 20}, {PTR_X + 10, PTR_Y - 4}, {140, 100}, {30, 100}};
    HPEN hpen = WidePen(11, RGB(0x30, 0x30, 0xF0));
    HBRUSH hbr = CreateSolidBrush(RGB(0x10, 0x90, 0x30));
    HGDIOBJ hOldPen = SelectObject(hdc, hpen), hOldBr = SelectObject(hdc, hbr);

    Polygon(hdc, apt, ARRAYSIZE(apt));
    SelectObject(hdc, hOldPen);
    SelectObject(hdc, hOldBr);
    DeleteObject(hpen);
    DeleteObject(hbr);
}

/* The line runs just above the pointer: only the width of the pen reaches it */
static void
DrawLineToWideNearPointer(HDC hdc)
{
    HPEN hpen = WidePen(16, RGB(0xF0, 0x80, 0x00));
    HGDIOBJ hOld = SelectObject(hdc, hpen);

    MoveToEx(hdc, 10, PTR_Y - 5, NULL);
    LineTo(hdc, 150, PTR_Y - 5);
    MoveToEx(hdc, PTR_X - 6, 5, NULL);
    LineTo(hdc, PTR_X - 6, 115);
    SelectObject(hdc, hOld);
    DeleteObject(hpen);
}

static void
DrawRectangleWide(HDC hdc)
{
    HPEN hpen = WidePen(13, RGB(0x60, 0xF0, 0xF0));
    HBRUSH hbr = CreateSolidBrush(RGB(0x50, 0x50, 0x10));
    HGDIOBJ hOldPen = SelectObject(hdc, hpen), hOldBr = SelectObject(hdc, hbr);

    /* The pointer lies under the pen, outside the rectangle as given */
    Rectangle(hdc, 20, 15, PTR_X - 4, PTR_Y - 4);
    Rectangle(hdc, PTR_X + 5, PTR_Y + 6, 150, 110);
    SelectObject(hdc, hOldPen);
    SelectObject(hdc, hOldBr);
    DeleteObject(hpen);
    DeleteObject(hbr);
}

static void
DrawRotated(HDC hdc)
{
    XFORM xf = {0.8f, 0.6f, -0.6f, 0.8f, (FLOAT)PTR_X, 10.0f};
    int oldMode = SetGraphicsMode(hdc, GM_ADVANCED);
    HPEN hpenWide = WidePen(7, RGB(0xF0, 0x20, 0x90));
    HPEN hpenThin = CreatePen(PS_SOLID, 1, RGB(0x20, 0xF0, 0x90));
    HGDIOBJ hOld;

    SetWorldTransform(hdc, &xf);
    hOld = SelectObject(hdc, hpenWide);
    Rectangle(hdc, 0, 0, 60, 40);
    SelectObject(hdc, hpenThin);
    Arc(hdc, -30, 20, 70, 90, 70, 20, -30, 60);
    Pie(hdc, 10, 50, 60, 100, 60, 50, 10, 75);
    SelectObject(hdc, hOld);
    ModifyWorldTransform(hdc, NULL, MWT_IDENTITY);
    SetGraphicsMode(hdc, oldMode);
    DeleteObject(hpenWide);
    DeleteObject(hpenThin);
}

static void
DrawArcToWide(HDC hdc)
{
    HPEN hpen = WidePen(9, RGB(0x90, 0xF0, 0x10));
    HGDIOBJ hOld = SelectObject(hdc, hpen);

    MoveToEx(hdc, 10, 10, NULL);
    ArcTo(hdc, 30, 20, 140, 110, 140, 20, 30, 110);
    MoveToEx(hdc, 150, 110, NULL);
    AngleArc(hdc, PTR_X, PTR_Y, 30, 10.0f, 200.0f);
    Chord(hdc, 5, 60, 70, 115, 70, 60, 5, 100);
    SelectObject(hdc, hOld);
    DeleteObject(hpen);
}

static void
BuildPath(HDC hdc)
{
    BeginPath(hdc);
    MoveToEx(hdc, 10, 10, NULL);
    LineTo(hdc, PTR_X + 20, PTR_Y + 5);
    LineTo(hdc, 20, 110);
    CloseFigure(hdc);
    MoveToEx(hdc, 100, 10, NULL);
    LineTo(hdc, 150, 30);
    LineTo(hdc, 130, 110);
    LineTo(hdc, PTR_X + 2, PTR_Y - 2);
    CloseFigure(hdc);
    EndPath(hdc);
}

static void
DrawPaths(HDC hdc)
{
    HPEN hpenWide = WidePen(8, RGB(0xF0, 0xF0, 0x80));
    HPEN hpenThin = CreatePen(PS_SOLID, 1, RGB(0x80, 0xF0, 0xF0));
    HBRUSH hbr = CreateSolidBrush(RGB(0x40, 0x10, 0x70));
    HGDIOBJ hOldPen, hOldBr = SelectObject(hdc, hbr);

    hOldPen = SelectObject(hdc, hpenWide);
    BuildPath(hdc);
    FillPath(hdc);
    BuildPath(hdc);
    StrokePath(hdc);
    SelectObject(hdc, hpenThin);
    BuildPath(hdc);
    StrokeAndFillPath(hdc);
    SelectObject(hdc, hpenWide);
    BuildPath(hdc);
    StrokeAndFillPath(hdc);
    SelectObject(hdc, hOldPen);
    SelectObject(hdc, hOldBr);
    DeleteObject(hpenWide);
    DeleteObject(hpenThin);
    DeleteObject(hbr);
}

/* A source and a destination that are the same DC */
static void
DrawSameDcBlit(HDC hdc)
{
    HPEN hpen = WidePen(5, RGB(0xFF, 0x00, 0x00));
    HGDIOBJ hOld = SelectObject(hdc, hpen);

    Polyline(hdc, gaptZig, ARRAYSIZE(gaptZig));
    SelectObject(hdc, hOld);
    DeleteObject(hpen);
    BitBlt(hdc, PTR_X - 10, PTR_Y - 10, 60, 40, hdc, 5, 5, SRCCOPY);
    StretchBlt(hdc, 5, 70, 60, 45, hdc, PTR_X - 5, PTR_Y - 5, 40, 30, SRCINVERT);
}

/* One primitive after the others on the same DC: drawing goes on as before */
static void
DrawAfter(HDC hdc)
{
    DrawPolyPolygonWide(hdc);
    DrawPaths(hdc);
    PatBlt(hdc, PTR_X - 20, PTR_Y - 20, 50, 50, DSTINVERT);
    SetPixel(hdc, PTR_X + 1, PTR_Y + 1, RGB(1, 2, 3));
}

static void
Check(const char *name, DRAWPROC proc)
{
    ULONG *pulRef;
    HBITMAP hbmRef, hbmRefRead;
    HDC hdcRef, hdcRefRead;
    HGDIOBJ hOld, hOldRead;
    int x, y, bad = 0, firstx = -1, firsty = -1;
    ULONG got = 0, expected = 0;

    hdcRef = CreateCompatibleDC(ghdcWnd);
    hbmRef = CreateCompatibleBitmap(ghdcWnd, WIDTH, HEIGHT);
    hOld = SelectObject(hdcRef, hbmRef);

    FillBase(ghdcWnd);
    FillBase(hdcRef);

    proc(ghdcWnd);
    proc(hdcRef);

    /* Reading the screen takes the pointer out of the way, so this is what lies under it */
    BitBlt(ghdcRead, 0, 0, WIDTH, HEIGHT, ghdcWnd, 0, 0, SRCCOPY);
    hdcRefRead = CreateCompatibleDC(ghdcWnd);
    hbmRefRead = CreateBits32(ghdcWnd, &pulRef);
    hOldRead = SelectObject(hdcRefRead, hbmRefRead);
    BitBlt(hdcRefRead, 0, 0, WIDTH, HEIGHT, hdcRef, 0, 0, SRCCOPY);
    GdiFlush();
    for (y = 0; y < HEIGHT; y++)
    {
        for (x = 0; x < WIDTH; x++)
        {
            ULONG a = gpulRead[y * WIDTH + x] & 0xFFFFFF;
            ULONG b = pulRef[y * WIDTH + x] & 0xFFFFFF;

            if (a != b)
            {
                if (!bad)
                {
                    firstx = x;
                    firsty = y;
                    got = a;
                    expected = b;
                }
                bad++;
            }
        }
    }
    SelectObject(hdcRefRead, hOldRead);
    DeleteObject(hbmRefRead);
    DeleteDC(hdcRefRead);

    ok(bad == 0, "%s: %d pixels differ, first at (%d,%d): got %06lx, expected %06lx\n",
       name, bad, firstx, firsty, got, expected);

    SelectObject(hdcRef, hOld);
    DeleteObject(hbmRef);
    DeleteDC(hdcRef);
}

/* GetPixel on a DC without a surface returns, also the second time, and the DC can be deleted after that. What
   it returns is shown only: not measured on Windows */
static void
CheckNoSurface(void)
{
    HDC hdcInfo = CreateICW(L"DISPLAY", NULL, NULL, NULL);
    COLORREF cr;

    ok(hdcInfo != NULL, "CreateICW failed: %lu\n", GetLastError());
    if (!hdcInfo)
        return;
    cr = GetPixel(hdcInfo, 1, 1);
    trace("GetPixel on an information context gave %06lx\n", cr);
    cr = GetPixel(hdcInfo, 2, 2);
    trace("GetPixel on an information context gave %06lx the second time\n", cr);
    ok(DeleteDC(hdcInfo), "DeleteDC failed: %lu\n", GetLastError());
}

static BOOL
Setup(void)
{
    WNDCLASSW wc = {0};
    HDC hdcScreen;
    CURSORINFO ci = {sizeof(ci)};

    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"DrawNestedPrimitivesTest";
    RegisterClassW(&wc);

    hdcScreen = GetDC(NULL);
    if (GetDeviceCaps(hdcScreen, BITSPIXEL) < 24)
    {
        ReleaseDC(NULL, hdcScreen);
        skip("Needs at least 24 bits per pixel\n");
        return FALSE;
    }
    ReleaseDC(NULL, hdcScreen);

    gOrgX = 140;
    gOrgY = 130;
    ghwnd = CreateWindowExW(WS_EX_TOPMOST, L"DrawNestedPrimitivesTest", L"DrawNestedPrimitives", WS_POPUP | WS_VISIBLE,
                            gOrgX, gOrgY, WIDTH, HEIGHT, NULL, NULL, wc.hInstance, NULL);
    if (!ghwnd)
    {
        skip("Could not create a window\n");
        return FALSE;
    }
    SetCursorPos(gOrgX + PTR_X, gOrgY + PTR_Y);
    Pump();

    GetCursorInfo(&ci);
    if (!(ci.flags & CURSOR_SHOWING))
        trace("The mouse pointer is not showing: the pixels are compared without it\n");

    ghdcWnd = GetDC(ghwnd);
    ghdcRead = CreateCompatibleDC(ghdcWnd);
    ghbmRead = CreateBits32(ghdcWnd, &gpulRead);
    SelectObject(ghdcRead, ghbmRead);
    return TRUE;
}

START_TEST(DrawNestedPrimitives)
{
    CheckNoSurface();

    if (!Setup())
        return;

    Check("Polyline, thin pen", DrawPolylineThin);
    Check("Polyline, wide pen", DrawPolylineWide);
    Check("PolyPolyline, wide pen", DrawPolyPolylineWide);
    Check("PolyBezier, PolylineTo and PolyBezierTo, wide pen", DrawPolyBezierAndTo);
    Check("PolyPolygon of three polygons, wide pen", DrawPolyPolygonWide);
    Check("Polygon, wide pen", DrawPolygonWide);
    Check("LineTo, wide pen next to the pointer", DrawLineToWideNearPointer);
    Check("Rectangle, wide pen around the pointer", DrawRectangleWide);
    Check("Rectangle, Arc and Pie under a rotation", DrawRotated);
    Check("ArcTo, AngleArc and Chord, wide pen", DrawArcToWide);
    Check("FillPath, StrokePath and StrokeAndFillPath", DrawPaths);
    Check("Blits with the same DC as source and destination", DrawSameDcBlit);
    Check("Primitives after nested ones", DrawAfter);

    DeleteDC(ghdcRead);
    DeleteObject(ghbmRead);
    ReleaseDC(ghwnd, ghdcWnd);
    DestroyWindow(ghwnd);
}
