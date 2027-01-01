/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         ExtFloodFill in the DC of a window fills this window, and nothing beside it
 */

#include "precomp.h"

#define COL_BACK    RGB(255, 255, 255)
#define COL_FILL    RGB(255, 0, 0)
#define COL_WALL    RGB(0, 0, 0)

#define PARENT_CX   200
#define PARENT_CY   150
#define CHILD_X     70
#define CHILD_Y     50
#define CHILD_CX    60
#define CHILD_CY    40

static void Pump(void)
{
    MSG msg;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

static void PaintRect(HDC hdc, LONG x, LONG y, LONG cx, LONG cy, INT iBrush)
{
    HGDIOBJ hOldBrush = SelectObject(hdc, GetStockObject(iBrush));

    PatBlt(hdc, x, y, cx, cy, PATCOPY);
    SelectObject(hdc, hOldBrush);
}

/* Number of pixels with the color of the fill in the rectangle */
static ULONG CountFilled(HDC hdc, LONG x, LONG y, LONG cx, LONG cy)
{
    LONG i, j;
    ULONG c = 0;

    for (j = y; j < y + cy; j++)
        for (i = x; i < x + cx; i++)
            c += (GetPixel(hdc, i, j) == COL_FILL);
    return c;
}

/* Fill in the DC of the child window: the part before a wall, then the part behind it */
static void Test_Child(HWND hwndParent, HWND hwndChild, HBRUSH hbr, UINT uType)
{
    COLORREF cr = (uType == FLOODFILLSURFACE) ? COL_BACK : COL_WALL;
    HDC hdcParent = GetDC(hwndParent), hdc = GetDC(hwndChild);
    HGDIOBJ hOldBrush = SelectObject(hdc, hbr);
    ULONG c;

    PaintRect(hdcParent, 0, 0, PARENT_CX, PARENT_CY, WHITE_BRUSH);
    PaintRect(hdc, 0, 0, CHILD_CX, CHILD_CY, WHITE_BRUSH);
    PaintRect(hdc, 20, 0, 1, CHILD_CY, BLACK_BRUSH);

    ok(ExtFloodFill(hdc, 5, 5, cr, uType) == TRUE, "type %u: failed\n", uType);
    c = CountFilled(hdc, 0, 0, CHILD_CX, CHILD_CY);
    ok(c == 20 * CHILD_CY, "type %u: %lu pixels before the wall\n", uType, c);
    ok(GetPixel(hdc, 0, 0) == COL_FILL && GetPixel(hdc, 19, CHILD_CY - 1) == COL_FILL, "type %u: the corners are not filled\n", uType);

    ok(ExtFloodFill(hdc, CHILD_CX - 1, CHILD_CY - 1, cr, uType) == TRUE, "type %u: failed behind the wall\n", uType);
    c = CountFilled(hdc, 0, 0, CHILD_CX, CHILD_CY);
    ok(c == (CHILD_CX - 1) * CHILD_CY, "type %u: %lu pixels in all\n", uType, c);

    /* The wall is no place to start, and a point outside the window neither */
    ok(ExtFloodFill(hdc, 20, 5, uType == FLOODFILLSURFACE ? COL_BACK : COL_WALL, uType) == FALSE, "type %u: filled the wall\n", uType);
    ok(ExtFloodFill(hdc, CHILD_CX, 5, cr, uType) == FALSE, "type %u: filled from the right of the window\n", uType);
    ok(ExtFloodFill(hdc, -1, 5, cr, uType) == FALSE, "type %u: filled from the left of the window\n", uType);

    /* Nothing of the parent has changed (around the child, which is clipped out of its DC) */
    c = CountFilled(hdcParent, 0, 0, PARENT_CX, CHILD_Y) + CountFilled(hdcParent, 0, CHILD_Y, CHILD_X, CHILD_CY) +
        CountFilled(hdcParent, CHILD_X + CHILD_CX, CHILD_Y, PARENT_CX - CHILD_X - CHILD_CX, CHILD_CY) +
        CountFilled(hdcParent, 0, CHILD_Y + CHILD_CY, PARENT_CX, PARENT_CY - CHILD_Y - CHILD_CY);
    ok(c == 0, "type %u: %lu pixels of the parent are filled\n", uType, c);

    /* The start point is a logical one, the clip region limits the fill */
    PaintRect(hdc, 0, 0, CHILD_CX, CHILD_CY, WHITE_BRUSH);
    SetViewportOrgEx(hdc, 10, 4, NULL);
    IntersectClipRect(hdc, 0, 0, 12, 7);
    ok(ExtFloodFill(hdc, -1, 0, cr, uType) == FALSE, "type %u: filled from outside of the clip region\n", uType);
    ok(ExtFloodFill(hdc, 11, 6, cr, uType) == TRUE, "type %u: failed in the clip region\n", uType);
    SelectClipRgn(hdc, NULL);
    SetViewportOrgEx(hdc, 0, 0, NULL);
    c = CountFilled(hdc, 0, 0, CHILD_CX, CHILD_CY);
    ok(c == 12 * 7, "type %u: %lu pixels in the clip region\n", uType, c);
    ok(GetPixel(hdc, 10, 4) == COL_FILL && GetPixel(hdc, 21, 10) == COL_FILL, "type %u: another place is filled\n", uType);

    SelectObject(hdc, hOldBrush);
    ReleaseDC(hwndChild, hdc);
    ReleaseDC(hwndParent, hdcParent);
}

/* A window with its left upper part outside the screen */
static void Test_OffScreen(HWND hwnd, HBRUSH hbr, UINT uType)
{
    HDC hdc;
    HGDIOBJ hOldBrush;
    ULONG c;

    SetWindowPos(hwnd, HWND_TOPMOST, -50, -30, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    Pump();
    hdc = GetDC(hwnd);
    hOldBrush = SelectObject(hdc, hbr);
    PaintRect(hdc, 0, 0, PARENT_CX, PARENT_CY, WHITE_BRUSH);
    ok(ExtFloodFill(hdc, 60, 40, uType == FLOODFILLSURFACE ? COL_BACK : COL_WALL, uType) == TRUE, "type %u: failed\n", uType);
    c = CountFilled(hdc, 50, 30, PARENT_CX - 50, PARENT_CY - 30);
    ok(c == (PARENT_CX - 50) * (PARENT_CY - 30), "type %u: %lu pixels on the screen\n", uType, c);
    SelectObject(hdc, hOldBrush);
    ReleaseDC(hwnd, hdc);
}

START_TEST(FloodFillWindow)
{
    static const UINT auTypes[] = { FLOODFILLSURFACE, FLOODFILLBORDER };
    HBRUSH hbr = CreateSolidBrush(COL_FILL);
    HWND hwndParent, hwndChild;
    WNDCLASSW wc = { 0 };
    ULONG i;

    /* (a class of the system can have CS_PARENTDC: the DC of the child would reach over the parent) */
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = GetStockObject(WHITE_BRUSH);
    wc.lpszClassName = L"FloodFillWindow";
    ok(RegisterClassW(&wc) != 0, "no class\n");

    hwndParent = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"FloodFillWindow", L"", WS_POPUP | WS_CLIPCHILDREN | WS_VISIBLE,
                                 90, 110, PARENT_CX, PARENT_CY, NULL, NULL, NULL, NULL);
    ok(hwndParent != NULL, "no window\n");
    hwndChild = CreateWindowExW(0, L"FloodFillWindow", L"", WS_CHILD | WS_VISIBLE, CHILD_X, CHILD_Y, CHILD_CX, CHILD_CY, hwndParent,
                                NULL, NULL, NULL);
    ok(hwndChild != NULL, "no child window\n");
    if (hwndParent && hwndChild)
    {
        for (i = 0; i < _countof(auTypes); i++)
        {
            UpdateWindow(hwndParent);
            Pump();
            Test_Child(hwndParent, hwndChild, hbr, auTypes[i]);
        }
        DestroyWindow(hwndChild);
        for (i = 0; i < _countof(auTypes); i++)
            Test_OffScreen(hwndParent, hbr, auTypes[i]);
    }
    if (hwndParent)
        DestroyWindow(hwndParent);
    DeleteObject(hbr);
}
