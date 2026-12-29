/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Drawing the caret leaves the clip region of a window's own DC as it was
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define VIEW_X 40
#define VIEW_Y 30

static void
ShowAndHideCaret(HWND hwnd)
{
    ok(CreateCaret(hwnd, NULL, 2, 10), "CreateCaret failed, error %lu\n", GetLastError());
    ok_int(SetCaretPos(5, 5), TRUE);
    /* The caret is drawn by the first call and removed by the second one */
    ok_int(ShowCaret(hwnd), TRUE);
    ok_int(HideCaret(hwnd), TRUE);
    ok_int(DestroyCaret(), TRUE);
}

static void
CheckNoClip(HWND hwnd, HDC hdc, HRGN hrgn)
{
    RECT rc, client;
    POINT pt;
    HBRUSH brush;

    GetClientRect(hwnd, &client);
    ok_int(GetClipRgn(hdc, hrgn), 0);

    GetViewportOrgEx(hdc, &pt);
    ok_long(pt.x, VIEW_X);
    ok_long(pt.y, VIEW_Y);

    /* The whole client area can still be painted, also the part above and left of the origin */
    OffsetRect(&client, -VIEW_X, -VIEW_Y);
    ok(GetClipBox(hdc, &rc) != ERROR, "GetClipBox failed\n");
    ok(EqualRect(&rc, &client), "Clip box is %ld,%ld,%ld,%ld, expected %ld,%ld,%ld,%ld\n",
       rc.left, rc.top, rc.right, rc.bottom, client.left, client.top, client.right, client.bottom);

    brush = CreateSolidBrush(RGB(255, 0, 0));
    FillRect(hdc, &client, brush);
    DeleteObject(brush);
    ok_hex(GetPixel(hdc, 2 - VIEW_X, 2 - VIEW_Y), RGB(255, 0, 0));
}

static void
TestClass(UINT style, PCSTR name)
{
    WNDCLASSA wc = { 0 };
    HWND hwnd;
    HDC hdc;
    HRGN hrgn, hrgnApp;
    RECT rc;
    MSG msg;

    wc.style = style;
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszClassName = name;
    if (!RegisterClassA(&wc))
    {
        ok(0, "RegisterClassA failed, error %lu\n", GetLastError());
        return;
    }

    hwnd = CreateWindowExA(WS_EX_TOPMOST, name, name, WS_POPUP | WS_VISIBLE, 10, 10, 200, 150,
                           NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowExA failed, error %lu\n", GetLastError());
    UpdateWindow(hwnd);
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageA(&msg);

    hdc = GetDC(hwnd);
    hrgn = CreateRectRgn(0, 0, 0, 0);
    ok_int(SetViewportOrgEx(hdc, VIEW_X, VIEW_Y, NULL), TRUE);

    ShowAndHideCaret(hwnd);
    CheckNoClip(hwnd, hdc, hrgn);

    /* The same with a part of the window waiting to be painted */
    InvalidateRect(hwnd, NULL, FALSE);
    ShowAndHideCaret(hwnd);
    ValidateRect(hwnd, NULL);
    CheckNoClip(hwnd, hdc, hrgn);

    /* A clip region of the application stays */
    hrgnApp = CreateRectRgn(50, 60, 120, 100);
    ok_int(SelectClipRgn(hdc, hrgnApp), SIMPLEREGION);
    ShowAndHideCaret(hwnd);
    ok_int(GetClipRgn(hdc, hrgn), 1);
    ok(EqualRgn(hrgn, hrgnApp), "The clip region has changed\n");
    GetRgnBox(hrgn, &rc);
    ok(rc.left == 50 && rc.top == 60 && rc.right == 120 && rc.bottom == 100,
       "Clip region is %ld,%ld,%ld,%ld\n", rc.left, rc.top, rc.right, rc.bottom);

    SelectClipRgn(hdc, NULL);
    DeleteObject(hrgnApp);
    DeleteObject(hrgn);
    ReleaseDC(hwnd, hdc);
    DestroyWindow(hwnd);
    UnregisterClassA(name, wc.hInstance);
}

START_TEST(CaretOwnDc)
{
    TestClass(CS_OWNDC, "CaretOwnDcTest");
    TestClass(CS_CLASSDC, "CaretClassDcTest");
}
