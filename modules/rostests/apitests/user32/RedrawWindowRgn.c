/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for RedrawWindow, InvalidateRgn and ValidateRgn with a region of the caller
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The window gets what the region holds at the time of the call. The region stays as it is and stays the caller's: it
 * can be used again, changed or deleted as soon as the call is back. The values are not measured on Windows.
 */

#include "precomp.h"
#include <dbgescape.h>

#define ESCAPE_REGION_COUNT 0x7FFE5243 /* GDI_DBG_ESCAPE_REGION_COUNT of a Debug build of win32k */

static UINT g_Paint, g_Erase, g_NcPaint, g_ChildPaint;
static HRGN g_hPainted;

static
LRESULT
CALLBACK
RgnWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;

    switch (uMsg)
    {
        case WM_PAINT:
            if (GetWindowLongPtrW(hWnd, GWL_STYLE) & WS_CHILD)
                g_ChildPaint++;
            else
            {
                g_Paint++;
                GetUpdateRgn(hWnd, g_hPainted, FALSE);
            }
            BeginPaint(hWnd, &ps);
            EndPaint(hWnd, &ps);
            return 0;
        case WM_ERASEBKGND:
            if (!(GetWindowLongPtrW(hWnd, GWL_STYLE) & WS_CHILD))
                g_Erase++;
            return 1;
        case WM_NCPAINT:
            if (!(GetWindowLongPtrW(hWnd, GWL_STYLE) & WS_CHILD))
                g_NcPaint++;
            break;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static
VOID
Reset(HWND hWnd)
{
    MSG msg;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
    RedrawWindow(hWnd, NULL, NULL, RDW_VALIDATE | RDW_NOERASE | RDW_NOFRAME | RDW_NOINTERNALPAINT | RDW_ALLCHILDREN);
    g_Paint = g_Erase = g_NcPaint = g_ChildPaint = 0;
    SetRectRgn(g_hPainted, 0, 0, 0, 0);
}

/* Two rectangles and a hole between them */
static
HRGN
MakeRegion(VOID)
{
    HRGN hRgn = CreateRectRgn(10, 10, 40, 30), hOther = CreateRectRgn(60, 50, 90, 80);

    CombineRgn(hRgn, hRgn, hOther, RGN_OR);
    DeleteObject(hOther);
    return hRgn;
}

static
BOOL
UpdateIs(HWND hWnd, HRGN hExpected)
{
    HRGN hUpdate = CreateRectRgn(0, 0, 0, 0);
    BOOL Ret;

    GetUpdateRgn(hWnd, hUpdate, FALSE);
    Ret = EqualRgn(hUpdate, hExpected);
    DeleteObject(hUpdate);
    return Ret;
}

#define ok_counts(paint, erase, ncpaint) \
    ok(g_Paint == (paint) && g_Erase == (erase) && g_NcPaint == (ncpaint), \
       "WM_PAINT %u, WM_ERASEBKGND %u, WM_NCPAINT %u\n", g_Paint, g_Erase, g_NcPaint)

static
VOID
TestRegions(HWND hWnd, HWND hChild)
{
    HRGN hRgn, hSame = MakeRegion(), hEmpty = CreateRectRgn(0, 0, 0, 0), hPart, hWant;
    HBRUSH hBrush;
    RECT rc, rcClient;

    GetClientRect(hWnd, &rcClient);

    /* The update region is the region of the call, and the region is unchanged */
    Reset(hWnd);
    hRgn = MakeRegion();
    ok_int(RedrawWindow(hWnd, NULL, hRgn, RDW_INVALIDATE | RDW_NOCHILDREN), TRUE);
    ok(UpdateIs(hWnd, hSame), "Wrong update region\n");
    ok(EqualRgn(hRgn, hSame), "The region of the caller changed\n");
    ok_counts(0, 0, 0);

    /* The caller changes its region after the call: not the update region */
    ok_int(OffsetRgn(hRgn, 5, 5), COMPLEXREGION);
    ok_int(GetRgnBox(hRgn, &rc), COMPLEXREGION);
    ok(rc.left == 15 && rc.top == 15 && rc.right == 95 && rc.bottom == 85, "%ld,%ld,%ld,%ld\n",
       rc.left, rc.top, rc.right, rc.bottom);
    ok(UpdateIs(hWnd, hSame), "Wrong update region\n");

    /* The caller deletes its region after the call: the window paints what was asked for */
    ok_int(DeleteObject(hRgn), TRUE);
    ok(UpdateIs(hWnd, hSame), "Wrong update region\n");
    ok_int(UpdateWindow(hWnd), TRUE);
    ok_counts(1, 0, 0);
    ok(EqualRgn(g_hPainted, hSame), "Another region was painted\n");
    ok(UpdateIs(hWnd, hEmpty), "Not painted\n");

    /* The paint inside the call */
    Reset(hWnd);
    hRgn = MakeRegion();
    ok_int(RedrawWindow(hWnd, NULL, hRgn, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOCHILDREN), TRUE);
    ok_counts(1, 0, 0);
    ok(EqualRgn(g_hPainted, hSame), "Another region was painted\n");
    ok(EqualRgn(hRgn, hSame), "The region of the caller changed\n");

    /* The same region again, with the erase and the frame */
    Reset(hWnd);
    ok_int(RedrawWindow(hWnd, NULL, hRgn, RDW_INVALIDATE | RDW_ERASE | RDW_ERASENOW | RDW_NOCHILDREN), TRUE);
    ok_counts(0, 1, 0);
    ok(UpdateIs(hWnd, hSame), "Wrong update region\n");
    ok(EqualRgn(hRgn, hSame), "The region of the caller changed\n");
    Reset(hWnd);
    ok_int(RedrawWindow(hWnd, NULL, hRgn, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_UPDATENOW | RDW_NOCHILDREN), TRUE);
    ok(g_Paint == 1 && g_Erase == 1, "WM_PAINT %u, WM_ERASEBKGND %u\n", g_Paint, g_Erase);
    ok(EqualRgn(g_hPainted, hSame), "Another region was painted\n");
    ok(EqualRgn(hRgn, hSame), "The region of the caller changed\n");
    ok_int(DeleteObject(hRgn), TRUE);

    /* A region that reaches the frame */
    Reset(hWnd);
    hRgn = CreateRectRgn(-1, -1, 30, 20);
    ok_int(RedrawWindow(hWnd, NULL, hRgn, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_UPDATENOW | RDW_NOCHILDREN), TRUE);
    ok_counts(1, 1, 1);
    hWant = CreateRectRgn(0, 0, 30, 20);
    ok(EqualRgn(g_hPainted, hWant), "Another region was painted\n");
    DeleteObject(hWant);
    ok_int(DeleteObject(hRgn), TRUE);

    /* Beyond the client area: the update region ends there, the region does not */
    Reset(hWnd);
    hRgn = CreateRectRgn(-20, -20, rcClient.right + 30, 25);
    ok_int(RedrawWindow(hWnd, NULL, hRgn, RDW_INVALIDATE | RDW_NOCHILDREN), TRUE);
    hWant = CreateRectRgn(0, 0, rcClient.right, 25);
    ok(UpdateIs(hWnd, hWant), "Wrong update region\n");
    DeleteObject(hWant);
    GetRgnBox(hRgn, &rc);
    ok(rc.left == -20 && rc.top == -20 && rc.right == rcClient.right + 30 && rc.bottom == 25, "%ld,%ld,%ld,%ld\n",
       rc.left, rc.top, rc.right, rc.bottom);
    ok_int(DeleteObject(hRgn), TRUE);

    /* An empty region: nothing */
    Reset(hWnd);
    ok_int(RedrawWindow(hWnd, NULL, hEmpty, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOCHILDREN), TRUE);
    ok(UpdateIs(hWnd, hEmpty), "Wrong update region\n");
    ok_counts(0, 0, 0);

    /* The region reaches the child, which has it in its own coordinates */
    Reset(hWnd);
    hRgn = MakeRegion();
    ok_int(RedrawWindow(hWnd, NULL, hRgn, RDW_INVALIDATE | RDW_ALLCHILDREN), TRUE);
    ok_int(DeleteObject(hRgn), TRUE);
    hWant = CreateRectRgn(0, 0, 20, 20);
    ok(UpdateIs(hChild, hWant), "Wrong update region of the child\n");
    DeleteObject(hWant);
    ok_int(RedrawWindow(hWnd, NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN), TRUE);
    ok_int(g_ChildPaint, 1);

    /* Validate a part, with each of the two functions */
    hPart = CreateRectRgn(0, 0, 50, 50);
    hWant = CreateRectRgn(60, 50, 90, 80);
    Reset(hWnd);
    ok_int(InvalidateRgn(hWnd, hSame, FALSE), TRUE);
    ok(UpdateIs(hWnd, hSame), "Wrong update region\n");
    ok_int(RedrawWindow(hWnd, NULL, hPart, RDW_VALIDATE | RDW_NOCHILDREN), TRUE);
    ok(UpdateIs(hWnd, hWant), "Wrong update region\n");
    Reset(hWnd);
    ok_int(InvalidateRgn(hWnd, hSame, FALSE), TRUE);
    ok_int(ValidateRgn(hWnd, hPart), TRUE);
    ok(UpdateIs(hWnd, hWant), "Wrong update region\n");
    GetRgnBox(hPart, &rc);
    ok(rc.left == 0 && rc.top == 0 && rc.right == 50 && rc.bottom == 50, "%ld,%ld,%ld,%ld\n",
       rc.left, rc.top, rc.right, rc.bottom);
    ok_int(DeleteObject(hPart), TRUE);
    ok(UpdateIs(hWnd, hWant), "Wrong update region\n");
    DeleteObject(hWant);
    /* ValidateRgn without a region: the whole client area */
    ok_int(ValidateRgn(hWnd, NULL), TRUE);
    ok(UpdateIs(hWnd, hEmpty), "Wrong update region\n");

    /* InvalidateRgn with the erase */
    Reset(hWnd);
    hRgn = MakeRegion();
    ok_int(InvalidateRgn(hWnd, hRgn, TRUE), TRUE);
    ok_int(DeleteObject(hRgn), TRUE);
    ok_int(UpdateWindow(hWnd), TRUE);
    ok_counts(1, 1, 0);
    ok(EqualRgn(g_hPainted, hSame), "Another region was painted\n");

    /* What is not a region is refused, and nothing is invalidated or painted */
    Reset(hWnd);
    hRgn = MakeRegion();
    ok_int(DeleteObject(hRgn), TRUE);
    ok_int(RedrawWindow(hWnd, NULL, hRgn, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW), FALSE);
    hBrush = CreateSolidBrush(RGB(1, 2, 3));
    ok_int(RedrawWindow(hWnd, NULL, (HRGN)hBrush, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW), FALSE);
    ok_int(DeleteObject(hBrush), TRUE);
    ok_int(RedrawWindow(hWnd, NULL, (HRGN)(LONG_PTR)0x7654, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW), FALSE);
    ok(UpdateIs(hWnd, hEmpty), "Wrong update region\n");
    ok_counts(0, 0, 0);
    ok_int(g_ChildPaint, 0);

    DeleteObject(hSame);
    DeleteObject(hEmpty);
}

/* No call leaves an object behind, neither one of the program nor one of the system */
static
VOID
TestObjects(HWND hWnd)
{
    HRGN hRgn = MakeRegion();
    BOOL bCount = EnableDebugEscapePrivilege();
    DWORD Handles;
    INT Before, After;
    UINT i;

    Reset(hWnd);
    Handles = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    Before = bCount ? ExtEscape(NULL, ESCAPE_REGION_COUNT, 0, NULL, 0, NULL) : 0;
    for (i = 0; i < 100; i++)
    {
        RedrawWindow(hWnd, NULL, hRgn, RDW_INVALIDATE | RDW_UPDATENOW);
        RedrawWindow(hWnd, NULL, hRgn, RDW_INVALIDATE | RDW_ERASE | RDW_ERASENOW);
        RedrawWindow(hWnd, NULL, hRgn, RDW_INTERNALPAINT);
        RedrawWindow(hWnd, NULL, (HRGN)(LONG_PTR)0x7654, RDW_INVALIDATE);
        ValidateRgn(hWnd, hRgn);
        ValidateRgn(hWnd, (HRGN)(LONG_PTR)0x7654);
    }
    Reset(hWnd);
    ok_int(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS), Handles);
    if (Before > 0)
    {
        After = ExtEscape(NULL, ESCAPE_REGION_COUNT, 0, NULL, 0, NULL);
        ok(After - Before < 20, "region objects %d -> %d after 600 calls\n", Before, After);
    }
    else
    {
        trace("No count of the region objects (not a Debug build of win32k)\n");
    }
    ok_int(DeleteObject(hRgn), TRUE);
}

START_TEST(RedrawWindowRgn)
{
    WNDCLASSW Class = { 0 };
    HWND hWnd, hChild;

    Class.lpfnWndProc = RgnWndProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    Class.lpszClassName = L"RedrawWindowRgn";
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    g_hPainted = CreateRectRgn(0, 0, 0, 0);
    hWnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, Class.lpszClassName, L"", WS_POPUP | WS_BORDER | WS_VISIBLE,
                           100, 100, 200, 150, NULL, NULL, Class.hInstance, NULL);
    ok(hWnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    hChild = CreateWindowExW(0, Class.lpszClassName, L"", WS_CHILD | WS_VISIBLE,
                             70, 60, 50, 50, hWnd, NULL, Class.hInstance, NULL);
    ok(hChild != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    UpdateWindow(hWnd);

    TestRegions(hWnd, hChild);
    TestObjects(hWnd);

    DestroyWindow(hWnd);
    DeleteObject(g_hPainted);
    UnregisterClassW(Class.lpszClassName, Class.hInstance);
}
