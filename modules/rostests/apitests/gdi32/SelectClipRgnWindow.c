/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SelectClipRgn tells what is visible of a window whose own DC is kept while the window changes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Documented: SelectClipRgn returns the complexity of the region, NULLREGION when it is empty. A program can use
 * the answer to SelectClipRgn(hdc, NULL) to see whether there is anything to paint.
 */

#include "precomp.h"

static LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_ERASEBKGND)
        return 1;
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static VOID CheckSelect(PCSTR pszWhat, HDC hDC, BOOL bVisible)
{
    HRGN hRgn = CreateRectRgn(2, 3, 12, 9);
    RECT rc;
    INT Ret;

    /* First: nothing else of this DC was called since the window changed */
    SetLastError(0xdeadbeef);
    Ret = SelectClipRgn(hDC, NULL);
    ok((Ret != NULLREGION) == bVisible && Ret != ERROR, "%s: SelectClipRgn(NULL) returned %d\n", pszWhat, Ret);

    Ret = SelectClipRgn(hDC, hRgn);
    ok((Ret != NULLREGION) == bVisible && Ret != ERROR, "%s: SelectClipRgn returned %d\n", pszWhat, Ret);
    Ret = GetClipBox(hDC, &rc);
    ok((Ret != NULLREGION) == bVisible && Ret != ERROR, "%s: GetClipBox returned %d\n", pszWhat, Ret);
    if (bVisible)
        ok(rc.left == 2 && rc.top == 3 && rc.right == 12 && rc.bottom == 9, "%s: the clip box is %ld,%ld,%ld,%ld\n",
           pszWhat, rc.left, rc.top, rc.right, rc.bottom);

    Ret = SelectClipRgn(hDC, NULL);
    ok((Ret != NULLREGION) == bVisible && Ret != ERROR, "%s: SelectClipRgn(NULL) again returned %d\n", pszWhat, Ret);
    Ret = GetClipBox(hDC, &rc);
    ok((Ret != NULLREGION) == bVisible && Ret != ERROR, "%s: GetClipBox again returned %d\n", pszWhat, Ret);
    DeleteObject(hRgn);
}

START_TEST(SelectClipRgnWindow)
{
    static const UINT Flags = SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE;
    WNDCLASSW wc = { 0 };
    HWND hTop, hChild;
    HDC hDC;
    INT i;

    wc.style = CS_OWNDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"SelectClipRgnWindow";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    hTop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, NULL, WS_POPUP, 60, 60, 200, 150,
                           NULL, NULL, NULL, NULL);
    hChild = CreateWindowExW(0, wc.lpszClassName, NULL, WS_CHILD | WS_VISIBLE, 20, 30, 80, 60, hTop, NULL, NULL, NULL);
    ok(hTop != NULL && hChild != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    hDC = GetDC(hChild);
    ok(hDC != NULL, "GetDC failed\n");
    if (!hTop || !hChild || !hDC)
        return;

    CheckSelect("The parent was never shown", hDC, FALSE);
    for (i = 0; i < 2; i++)
    {
        ShowWindow(hTop, SW_SHOWNOACTIVATE);
        CheckSelect("The parent is shown", hDC, TRUE);
        ShowWindow(hTop, SW_HIDE);
        CheckSelect("The parent is hidden", hDC, FALSE);
    }
    ShowWindow(hTop, SW_SHOWNOACTIVATE);
    ShowWindow(hChild, SW_HIDE);
    CheckSelect("The window is hidden", hDC, FALSE);
    ShowWindow(hChild, SW_SHOWNOACTIVATE);
    CheckSelect("The window is shown", hDC, TRUE);

    SetWindowPos(hChild, NULL, 20, 400, 0, 0, Flags);
    CheckSelect("The window is outside of its parent", hDC, FALSE);
    SetWindowPos(hChild, NULL, 40, 10, 0, 0, Flags);
    CheckSelect("The window is in its parent again", hDC, TRUE);

    ReleaseDC(hChild, hDC);
    DestroyWindow(hTop);
}
