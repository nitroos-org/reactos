/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What a program draws through GetWindowDC does not cover the caption and the borders that DefWindowProc
 *              gave its top-level window. It is visible there when the program answers WM_NCPAINT itself, when the
 *              non-client rendering is off, and on windows without a caption.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define MARK RGB(255, 0, 255)
#define ATTR_NCRENDERING_POLICY 2
#define POLICY_DISABLED 1

typedef enum
{
    FILL_LATER,
    FILL_BEFORE_PAINT,      /* at the first WM_PAINT, before BeginPaint */
    FILL_AFTER_FRAME,       /* in WM_NCPAINT, after DefWindowProc */
    FILL_BEFORE_FRAME,      /* in WM_NCPAINT, before DefWindowProc */
    FILL_INSTEAD_OF_FRAME,  /* in WM_NCPAINT, without DefWindowProc */
    FRAME_OF_HIDDEN,        /* DefWindowProc is called with WS_VISIBLE taken off */
    FRAME_IN_PARTS,         /* DefWindowProc gets a region without the middle of the caption */
    OTHER_PROCESS_DC,       /* no DefWindowProc; another process takes a DC with every flag meanwhile */
    OTHER_PROCESS_FRAME,    /* no DefWindowProc; another process calls it for this window meanwhile */
    DESTROY_IN_PAINT,       /* the window destroys itself in WM_NCPAINT */
    TITLE_IN_PAINT,         /* no DefWindowProc; the window gets a new title meanwhile */
    ACTIVE_IN_PAINT,        /* no DefWindowProc; the window gives it WM_NCACTIVATE meanwhile */
    FILL_KEPT_DC            /* no DefWindowProc; the window fills through a DC from before */
} FILL_MODE;

#define DCX_UNUSED_BITS 0x03000000

static FILL_MODE s_Mode;
static UINT s_Paints;
static UINT s_Destroyed;
static BOOL s_OtherProcess;
static HDC s_hKeptDC;
static HRESULT (WINAPI *s_SetAttribute)(HWND, DWORD, LPCVOID, DWORD);

static void
FillDC(HWND hWnd, HDC hDC)
{
    HBRUSH hBrush;
    RECT Rect;

    /* (without a window the DC is the screen's) */
    if (!hDC || !GetWindowRect(hWnd, &Rect))
        return;
    hBrush = CreateSolidBrush(MARK);
    OffsetRect(&Rect, -Rect.left, -Rect.top);
    FillRect(hDC, &Rect, hBrush);
    DeleteObject(hBrush);
    GdiFlush();
}

static void
Fill(HWND hWnd)
{
    HDC hDC = GetWindowDC(hWnd);

    FillDC(hWnd, hDC);
    ReleaseDC(hWnd, hDC);
}

/* Runs this program again for the window, and answers sent messages until it ends */
static void
RunOtherProcess(HWND hWnd, const char *Call)
{
    char Path[MAX_PATH], CmdLine[MAX_PATH + 100];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD Start = GetTickCount(), Wait, Code = 0;
    MSG Msg;

    GetModuleFileNameA(NULL, Path, _countof(Path));
    sprintf(CmdLine, "\"%s\" WindowDCFrame child %s %lu", Path, Call, HandleToUlong(hWnd));
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcess failed with %lu\n", GetLastError());
        return;
    }
    do
    {
        Wait = MsgWaitForMultipleObjects(1, &pi.hProcess, FALSE, 1000, QS_SENDMESSAGE);
        if (Wait == WAIT_OBJECT_0 + 1)
            PeekMessageW(&Msg, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    } while (Wait != WAIT_OBJECT_0 && GetTickCount() - Start < 15000);
    ok(Wait == WAIT_OBJECT_0, "%s: the other process did not end\n", Call);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 1);
    ok(GetExitCodeProcess(pi.hProcess, &Code) && Code == 0, "%s: exit code %lu\n", Call, Code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

static void
OtherProcess(const char *Call, HWND hWnd)
{
    HDC hDC;

    ok(IsWindow(hWnd), "No window\n");
    if (!strcmp(Call, "dc"))
    {
        hDC = GetDCEx(hWnd, NULL, DCX_WINDOW | DCX_CACHE | DCX_UNUSED_BITS);
        if (hDC)
            ReleaseDC(hWnd, hDC);
    }
    else
    {
        DefWindowProcW(hWnd, WM_NCPAINT, 1, 0);
    }
}

static LRESULT CALLBACK
WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;
    LRESULT Ret;
    LONG Style;
    HRGN hRgn, hPart;
    RECT Rect;

    switch (Msg)
    {
        case WM_ERASEBKGND:
            return 1;

        case WM_NCPAINT:
            if (s_Mode == FILL_BEFORE_FRAME || s_Mode == FILL_INSTEAD_OF_FRAME)
                Fill(hWnd);
            if (s_Mode == FILL_INSTEAD_OF_FRAME)
                return 0;
            if (s_Mode == OTHER_PROCESS_DC || s_Mode == OTHER_PROCESS_FRAME)
            {
                if (!s_OtherProcess)
                {
                    s_OtherProcess = TRUE;
                    RunOtherProcess(hWnd, s_Mode == OTHER_PROCESS_DC ? "dc" : "frame");
                }
                return 0;
            }
            if (s_Mode == TITLE_IN_PAINT)
            {
                SetWindowTextW(hWnd, L"title");
                return 0;
            }
            if (s_Mode == ACTIVE_IN_PAINT)
            {
                DefWindowProcW(hWnd, WM_NCACTIVATE, TRUE, 0);
                return 0;
            }
            if (s_Mode == FILL_KEPT_DC)
            {
                /* (once: a second WM_NCPAINT must not draw what is missing) */
                FillDC(hWnd, s_hKeptDC);
                s_hKeptDC = NULL;
                return 0;
            }
            if (s_Mode == DESTROY_IN_PAINT)
            {
                s_Mode = FILL_LATER;
                s_Destroyed++;
                DestroyWindow(hWnd);
                return 0;
            }
            if (s_Mode == FRAME_OF_HIDDEN)
            {
                Style = GetWindowLongW(hWnd, GWL_STYLE);
                SetWindowLongW(hWnd, GWL_STYLE, Style & ~WS_VISIBLE);
                Ret = DefWindowProcW(hWnd, Msg, wParam, lParam);
                SetWindowLongW(hWnd, GWL_STYLE, Style);
                return Ret;
            }
            if (s_Mode == FRAME_IN_PARTS)
            {
                GetWindowRect(hWnd, &Rect);
                hRgn = CreateRectRgnIndirect(&Rect);
                hPart = CreateRectRgn(Rect.left + 100, Rect.top, Rect.right - 100, Rect.top + 40);
                CombineRgn(hRgn, hRgn, hPart, RGN_DIFF);
                DeleteObject(hPart);
                Ret = DefWindowProcW(hWnd, Msg, (WPARAM)hRgn, lParam);
                DeleteObject(hRgn);
                return Ret;
            }
            Ret = DefWindowProcW(hWnd, Msg, wParam, lParam);
            if (s_Mode == FILL_AFTER_FRAME)
                Fill(hWnd);
            return Ret;

        case WM_PAINT:
            if (s_Mode == FILL_BEFORE_PAINT && !s_Paints)
                Fill(hWnd);
            s_Paints++;
            BeginPaint(hWnd, &ps);
            FillRect(ps.hdc, &ps.rcPaint, GetStockObject(WHITE_BRUSH));
            EndPaint(hWnd, &ps);
            return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void
Pump(DWORD Ms)
{
    DWORD Start = GetTickCount();
    MSG Msg;

    do
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(10);
    } while (GetTickCount() - Start < Ms);
}

/* The places looked at, in window coordinates: the caption right of its text, the inner column of the left border, the client area */
static void
GetPlaces(HWND hWnd, POINT Places[3])
{
    POINT Client = { 0, 0 };
    RECT Rect;

    GetWindowRect(hWnd, &Rect);
    ClientToScreen(hWnd, &Client);
    Client.x -= Rect.left;
    Client.y -= Rect.top;
    Places[0].x = (Rect.right - Rect.left) / 2;
    Places[0].y = Client.y - 5;
    Places[1].x = Client.x - 1;
    Places[1].y = Client.y + 40;
    Places[2].x = Client.x + 40;
    Places[2].y = Client.y + 40;
}

static COLORREF
ScreenPixel(int x, int y)
{
    HDC hScreen = GetDC(NULL);
    COLORREF Color = GetPixel(hScreen, x, y);

    ReleaseDC(NULL, hScreen);
    return Color;
}

/* Bits: 1 = the drawing is visible on the caption, 2 = on the border, 4 = on the client area */
static UINT
Visible(HWND hWnd)
{
    POINT Places[3];
    UINT i, Found = 0;
    RECT Rect;

    Pump(200);
    GetWindowRect(hWnd, &Rect);
    GetPlaces(hWnd, Places);
    for (i = 0; i < _countof(Places); i++)
    {
        if (ScreenPixel(Rect.left + Places[i].x, Rect.top + Places[i].y) == MARK)
            Found |= 1 << i;
    }
    return Found;
}

/* The colours of the caption (its right half without the buttons) and of the left border on the screen */
static ULONG
FrameChecksum(HWND hWnd)
{
    ULONG Sum = 0;
    POINT Places[3];
    HDC hScreen;
    RECT Rect;
    int i;

    GetWindowRect(hWnd, &Rect);
    GetPlaces(hWnd, Places);
    hScreen = GetDC(NULL);
    for (i = 0; i < 40; i++)
        Sum = Sum * 31 + GetPixel(hScreen, Rect.left + Places[0].x + i, Rect.top + Places[0].y - i % 8);
    for (i = 0; i < 60; i++)
        Sum = Sum * 31 + GetPixel(hScreen, Rect.left + Places[1].x, Rect.top + Places[1].y + i);
    ReleaseDC(NULL, hScreen);
    return Sum;
}

/* The DC still answers with the whole window, and none of these drawing functions reaches the frame */
static void
CheckDC(HWND hWnd)
{
    static const char *Names[] = { "FillRgn", "InvertRgn", "PatBlt", "LineTo", "Rectangle", "Polygon", "ExtTextOut",
                                   "SetPixel", "BitBlt", "StretchDIBits", "AlphaBlend", "GradientFill",
                                   "StrokeAndFillPath" };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 1, 1, 1, 32, BI_RGB } };
    BLENDFUNCTION Blend = { AC_SRC_OVER, 0, 128, 0 };
    GRADIENT_RECT Mesh = { 0, 1 };
    HDC hDC, hMemDC;
    HBITMAP hBitmap;
    HBRUSH hBrush = CreateSolidBrush(MARK);
    HPEN hPen = CreatePen(PS_SOLID, 7, MARK);
    HGDIOBJ hOldBitmap, hOldBrush, hOldPen;
    DWORD Bits = 0xFF00FF;
    TRIVERTEX Vertex[2];
    POINT Places[3], Points[4];
    RECT Rect, Box;
    HRGN hRgn;
    ULONG Sum, After;
    COLORREF Color, Screen;
    int cx, cy;
    UINT i;

    GetWindowRect(hWnd, &Rect);
    cx = Rect.right - Rect.left;
    cy = Rect.bottom - Rect.top;
    GetPlaces(hWnd, Places);
    RedrawWindow(hWnd, NULL, NULL, RDW_FRAME | RDW_INVALIDATE);
    Pump(100);

    hRgn = CreateRectRgn(0, 0, 0, 0);
    hDC = GetWindowDC(hWnd);
    ok(GetClipBox(hDC, &Box) != ERROR, "GetClipBox failed\n");
    /* (a visual style rounds the corners at the top) */
    ok(Box.left == 0 && Box.top <= 4 && Box.right == cx && Box.bottom == cy, "clip box %s\n", wine_dbgstr_rect(&Box));
    ok_int(GetRandomRgn(hDC, hRgn, SYSRGN), 1);
    ok(PtInRegion(hRgn, Rect.left + Places[0].x, Rect.top + Places[0].y), "The caption is not in the system region\n");
    ok_int(PtVisible(hDC, Places[0].x, Places[0].y), TRUE);
    Color = GetPixel(hDC, Places[0].x, Places[0].y);
    Screen = ScreenPixel(Rect.left + Places[0].x, Rect.top + Places[0].y);
    ok(Color == Screen, "GetPixel %06lx, screen %06lx\n", Color, Screen);

    SetRectRgn(hRgn, 0, 0, cx, cy);
    hMemDC = CreateCompatibleDC(hDC);
    hBitmap = CreateCompatibleBitmap(hDC, cx, cy);
    hOldBitmap = SelectObject(hMemDC, hBitmap);
    SetRect(&Box, 0, 0, cx, cy);
    FillRect(hMemDC, &Box, hBrush);
    hOldBrush = SelectObject(hDC, hBrush);
    hOldPen = SelectObject(hDC, hPen);
    SetBkColor(hDC, MARK);
    Points[0].x = Points[3].x = Points[0].y = Points[1].y = 0;
    Points[1].x = Points[2].x = cx;
    Points[2].y = Points[3].y = cy;
    ZeroMemory(Vertex, sizeof(Vertex));
    Vertex[1].x = cx;
    Vertex[1].y = cy;
    Vertex[1].Red = 0xFF00;

    Sum = FrameChecksum(hWnd);
    for (i = 0; i < _countof(Names); i++)
    {
        switch (i)
        {
            case 0: FillRgn(hDC, hRgn, hBrush); break;
            case 1: InvertRgn(hDC, hRgn); break;
            case 2: PatBlt(hDC, 0, 0, cx, cy, PATCOPY); break;
            case 3: MoveToEx(hDC, 0, Places[0].y, NULL); LineTo(hDC, cx, Places[0].y); break;
            case 4: Rectangle(hDC, 0, 0, cx, cy); break;
            case 5: Polygon(hDC, Points, 4); break;
            case 6: ExtTextOutW(hDC, 0, 0, ETO_OPAQUE, &Box, L"text", 4, NULL); break;
            case 7: SetPixel(hDC, Places[0].x, Places[0].y, MARK); break;
            case 8: BitBlt(hDC, 0, 0, cx, cy, hMemDC, 0, 0, SRCCOPY); break;
            case 9: StretchDIBits(hDC, 0, 0, cx, cy, 0, 0, 1, 1, &Bits, &bmi, DIB_RGB_COLORS, SRCCOPY); break;
            case 10: GdiAlphaBlend(hDC, 0, 0, cx, cy, hMemDC, 0, 0, cx, cy, Blend); break;
            case 11: GdiGradientFill(hDC, Vertex, 2, &Mesh, 1, GRADIENT_FILL_RECT_H); break;
            case 12: BeginPath(hDC); Rectangle(hDC, 0, 0, cx, cy); EndPath(hDC); StrokeAndFillPath(hDC); break;
        }
        GdiFlush();
        /* (the screen can show it a little later) */
        Pump(60);
        After = FrameChecksum(hWnd);
        ok(Sum == After, "%s changed the frame\n", Names[i]);
        if (Sum != After)
        {
            RedrawWindow(hWnd, NULL, NULL, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
            Pump(60);
        }
    }

    SelectObject(hDC, hOldPen);
    SelectObject(hDC, hOldBrush);
    SelectObject(hMemDC, hOldBitmap);
    DeleteObject(hBitmap);
    DeleteDC(hMemDC);
    ReleaseDC(hWnd, hDC);
    DeleteObject(hRgn);
    DeleteObject(hPen);
    DeleteObject(hBrush);
}

static HWND
Create(FILL_MODE Mode, PCWSTR Class, DWORD Style, DWORD ExStyle, HWND hWndParent, BOOL PolicyOff)
{
    DWORD Policy = POLICY_DISABLED;
    HWND hWnd;

    s_Mode = Mode;
    s_Paints = 0;
    hWnd = CreateWindowExW(ExStyle, Class, L"frame", Style, 60, 60, 320, 220, hWndParent, NULL,
                           GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "No window\n");
    if (!hWnd)
        return NULL;
    if (PolicyOff)
        s_SetAttribute(hWnd, ATTR_NCRENDERING_POLICY, &Policy, sizeof(Policy));
    ShowWindow(hWnd, SW_SHOWNORMAL);
    UpdateWindow(hWnd);
    return hWnd;
}

static void
Test_Frame(PCWSTR Class, DWORD Style, DWORD ExStyle)
{
    HWND hWnd = Create(FILL_LATER, Class, Style, ExStyle | WS_EX_TOPMOST, NULL, FALSE);
    COLORREF Before, After;
    POINT Places[3];
    RECT Rect;
    HDC hDC, hMemDC;
    HBITMAP hBitmap;
    HGDIOBJ hOld;
    UINT i;

    if (!hWnd)
        return;
    ok_int(Visible(hWnd), 0);
    Fill(hWnd);
    ok_int(Visible(hWnd), 4);
    RedrawWindow(hWnd, NULL, NULL, RDW_FRAME | RDW_INVALIDATE);
    ok_int(Visible(hWnd), 0);

    /* A DC that the program keeps follows the window */
    hDC = GetWindowDC(hWnd);
    SetWindowPos(hWnd, NULL, 90, 80, 340, 240, SWP_NOZORDER);
    Pump(100);
    FillDC(hWnd, hDC);
    ok_int(Visible(hWnd), 4);
    ReleaseDC(hWnd, hDC);

    /* The frame can be read through the DC */
    GetWindowRect(hWnd, &Rect);
    GetPlaces(hWnd, Places);
    hDC = GetWindowDC(hWnd);
    hMemDC = CreateCompatibleDC(hDC);
    hBitmap = CreateCompatibleBitmap(hDC, 340, 240);
    hOld = SelectObject(hMemDC, hBitmap);
    ok_int(BitBlt(hMemDC, 0, 0, 340, 240, hDC, 0, 0, SRCCOPY), TRUE);
    for (i = 0; i < 2; i++)
    {
        Before = ScreenPixel(Rect.left + Places[i].x, Rect.top + Places[i].y);
        After = GetPixel(hMemDC, Places[i].x, Places[i].y);
        ok(Before == After, "%u: screen %06lx, copy %06lx\n", i, Before, After);
    }
    SelectObject(hMemDC, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hMemDC);
    ReleaseDC(hWnd, hDC);

    CheckDC(hWnd);

    /* The system still draws a new title */
    Before = ScreenPixel(Rect.left + Places[0].x, Rect.top + Places[0].y);
    SetWindowTextW(hWnd, L"other");
    Pump(100);
    ok_int(Visible(hWnd) & 3, 0);
    After = ScreenPixel(Rect.left + Places[0].x, Rect.top + Places[0].y);
    ok(Before == After, "caption %06lx, then %06lx\n", Before, After);
    DestroyWindow(hWnd);
}

static void
Test_Modes(void)
{
    static const struct { FILL_MODE Mode; UINT Frame; } Tests[] =
    {
        { FILL_BEFORE_PAINT, 0 },
        { FILL_AFTER_FRAME, 0 },
        { FILL_BEFORE_FRAME, 0 },
        { FILL_INSTEAD_OF_FRAME, 3 },
    };
    HWND hWnd;
    UINT i, Found;

    for (i = 0; i < _countof(Tests); i++)
    {
        hWnd = Create(Tests[i].Mode, L"WindowDCFrame", WS_OVERLAPPEDWINDOW, WS_EX_TOPMOST, NULL, FALSE);
        Found = Visible(hWnd) & 3;
        ok(Found == Tests[i].Frame, "mode %u: %u, expected %u\n", Tests[i].Mode, Found, Tests[i].Frame);
        DestroyWindow(hWnd);
    }
}

static void
Test_OwnDrawing(void)
{
    HWND hWnd, hParent;
    HRGN hRgn;

    /* No caption */
    hWnd = Create(FILL_LATER, L"WindowDCFrame", WS_POPUP | WS_DLGFRAME, WS_EX_TOPMOST, NULL, FALSE);
    Fill(hWnd);
    ok_int(Visible(hWnd) & 6, 6);
    DestroyWindow(hWnd);

    /* Non-client rendering off */
    if (s_SetAttribute)
    {
        hWnd = Create(FILL_LATER, L"WindowDCFrame", WS_OVERLAPPEDWINDOW, WS_EX_TOPMOST, NULL, TRUE);
        Fill(hWnd);
        ok_int(Visible(hWnd), 7);
        DestroyWindow(hWnd);
    }

    /* A region of the program */
    hWnd = Create(FILL_LATER, L"WindowDCFrame", WS_OVERLAPPEDWINDOW, WS_EX_TOPMOST, NULL, FALSE);
    hRgn = CreateRectRgn(0, 0, 310, 210);
    SetWindowRgn(hWnd, hRgn, TRUE);
    Pump(100);
    Fill(hWnd);
    ok_int(Visible(hWnd), 7);
    DestroyWindow(hWnd);

    /* A child window */
    hParent = CreateWindowExW(WS_EX_TOPMOST, L"static", L"", WS_POPUP | WS_VISIBLE, 40, 40, 460, 360, NULL, NULL, NULL, NULL);
    hWnd = Create(FILL_LATER, L"WindowDCFrame", WS_CHILD | WS_CAPTION, 0, hParent, FALSE);
    Fill(hWnd);
    ok_int(Visible(hWnd), 7);
    DestroyWindow(hParent);
}

/* The program draws a part of the frame itself, or all of it: what it draws there later stays visible */
static BOOL
Test_OwnFrame(void)
{
    static const FILL_MODE Modes[] = { FRAME_OF_HIDDEN, FRAME_IN_PARTS, OTHER_PROCESS_DC, OTHER_PROCESS_FRAME,
                                       TITLE_IN_PAINT, ACTIVE_IN_PAINT };
    BOOL Kept = FALSE;
    HWND hWnd;
    UINT i, Found;

    for (i = 0; i < _countof(Modes); i++)
    {
        s_OtherProcess = FALSE;
        hWnd = Create(Modes[i], L"WindowDCFrame", WS_OVERLAPPEDWINDOW, WS_EX_TOPMOST, NULL, FALSE);
        Pump(100);
        ok_int(s_OtherProcess, Modes[i] == OTHER_PROCESS_DC || Modes[i] == OTHER_PROCESS_FRAME);
        Fill(hWnd);
        Found = Visible(hWnd);
        ok(Found == 7, "mode %u: %u, expected 7\n", Modes[i], Found);
        if (Modes[i] == FRAME_OF_HIDDEN)
            Kept = (Found == 7);
        DestroyWindow(hWnd);
    }
    return Kept;
}

/* A DC that the program keeps draws on the frame when the frame is no longer the system's */
static void
Test_KeptDC(void)
{
    DWORD Policy = POLICY_DISABLED;
    HWND hWnd, hParent;
    UINT i, Found;
    HDC hDC;

    hParent = CreateWindowExW(WS_EX_TOPMOST, L"static", L"", WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN, 40, 40, 460, 360,
                              NULL, NULL, NULL, NULL);
    for (i = 0; i < 4; i++)
    {
        if (i == 1 && !s_SetAttribute)
            continue;
        hWnd = Create(FILL_LATER, L"WindowDCFrame", WS_OVERLAPPEDWINDOW, WS_EX_TOPMOST, NULL, FALSE);
        if (!hWnd)
            continue;
        hDC = GetWindowDC(hWnd);
        FillDC(hWnd, hDC);
        ok_int(Visible(hWnd), 4);
        switch (i)
        {
            case 0:
                SetWindowRgn(hWnd, CreateRectRgn(0, 0, 310, 210), TRUE);
                break;
            case 1:
                s_SetAttribute(hWnd, ATTR_NCRENDERING_POLICY, &Policy, sizeof(Policy));
                break;
            case 2:
                SetWindowLongW(hWnd, GWL_STYLE, WS_CHILD | WS_CAPTION | WS_VISIBLE);
                SetParent(hWnd, hParent);
                SetWindowPos(hWnd, HWND_TOP, 20, 20, 320, 220, SWP_FRAMECHANGED);
                break;
            case 3:
                /* (no WM_NCPAINT) */
                SetWindowRgn(hWnd, CreateRectRgn(0, 0, 310, 210), FALSE);
                break;
        }
        Pump(200);
        FillDC(hWnd, hDC);
        Found = Visible(hWnd);
        ok(Found == 7, "change %u: %u, expected 7\n", i, Found);
        ReleaseDC(hWnd, hDC);
        DestroyWindow(hWnd);
    }
    DestroyWindow(hParent);

    /* Kept from before the first frame */
    s_Mode = FILL_LATER;
    hWnd = CreateWindowExW(WS_EX_TOPMOST, L"WindowDCFrame", L"frame", WS_OVERLAPPEDWINDOW, 60, 60, 320, 220, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "No window\n");
    if (!hWnd)
        return;
    hDC = GetWindowDC(hWnd);
    ShowWindow(hWnd, SW_SHOWNORMAL);
    UpdateWindow(hWnd);
    Pump(100);
    FillDC(hWnd, hDC);
    ok_int(Visible(hWnd), 4);

    ReleaseDC(hWnd, hDC);
    RedrawWindow(hWnd, NULL, NULL, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
    ok_int(Visible(hWnd), 0);

    /* Kept from a frame of the system: the program draws the frame with it for the first time */
    hDC = GetWindowDC(hWnd);
    s_hKeptDC = hDC;
    s_Mode = FILL_KEPT_DC;
    RedrawWindow(hWnd, NULL, NULL, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
    s_Mode = FILL_LATER;
    ok_int(Visible(hWnd) & 3, 3);
    ReleaseDC(hWnd, hDC);
    DestroyWindow(hWnd);
}

/* How many of the points near the corners and edges of the client area have the colour on the screen */
static UINT
ClientPoints(HWND hWnd, COLORREF Color)
{
    POINT Client = { 0, 0 };
    UINT Found = 0;
    RECT Rect;
    int x, y;

    Pump(200);
    GetClientRect(hWnd, &Rect);
    ClientToScreen(hWnd, &Client);
    for (y = 0; y < 3; y++)
    {
        for (x = 0; x < 3; x++)
        {
            if (ScreenPixel(Client.x + 2 + x * (Rect.right - 5) / 2, Client.y + 2 + y * (Rect.bottom - 5) / 2) == Color)
                Found++;
        }
    }
    return Found;
}

/* The one DC of a CS_OWNDC window, for the window and for the client area in turn, without a paint in between */
static void
Test_OwnDC(void)
{
    HWND hWnd = Create(FILL_LATER, L"WindowDCFrameOwn", WS_OVERLAPPEDWINDOW, WS_EX_TOPMOST, NULL, FALSE);
    static const COLORREF Colors[] = { RGB(0, 160, 0), RGB(0, 0, 200), RGB(200, 120, 0) };
    HDC hDC, hWindowDC;
    HBRUSH hBrush;
    HGDIOBJ hOld;
    RECT Rect, Small = { 60, 60, 70, 70 };
    HRGN hRgn;
    UINT i, Found, Paints;

    if (!hWnd)
        return;
    Pump(200);
    Paints = s_Paints;
    for (i = 0; i < _countof(Colors); i++)
    {
        hBrush = CreateSolidBrush(Colors[i]);

        hWindowDC = GetDCEx(hWnd, NULL, DCX_WINDOW);
        ok(hWindowDC != NULL, "No DC\n");
        FillRect(hWindowDC, &Small, hBrush);
        ReleaseDC(hWnd, hWindowDC);

        hDC = GetDC(hWnd);
        ok(hDC == hWindowDC, "GetDC %p, GetDCEx %p\n", hDC, hWindowDC);
        GetClientRect(hWnd, &Rect);
        switch (i)
        {
            case 0:
                hRgn = CreateRectRgnIndirect(&Rect);
                FillRgn(hDC, hRgn, hBrush);
                DeleteObject(hRgn);
                break;
            case 1:
                IntersectClipRect(hDC, 0, 0, Rect.right, Rect.bottom);
                hOld = SelectObject(hDC, hBrush);
                PatBlt(hDC, 0, 0, Rect.right, Rect.bottom, PATCOPY);
                SelectObject(hDC, hOld);
                SelectClipRgn(hDC, NULL);
                break;
            case 2:
                FillRect(hDC, &Rect, hBrush);
                break;
        }
        GdiFlush();
        ReleaseDC(hWnd, hDC);
        DeleteObject(hBrush);
        Found = ClientPoints(hWnd, Colors[i]);
        ok(Found == 9, "%u: %u of 9 points of the client area are drawn\n", i, Found);

        /* And from the client area to the window */
        hWindowDC = GetDCEx(hWnd, NULL, DCX_WINDOW);
        FillDC(hWnd, hWindowDC);
        ReleaseDC(hWnd, hWindowDC);
        ok_int(Visible(hWnd), 4);
        Found = ClientPoints(hWnd, MARK);
        ok(Found == 9, "%u: %u of 9 points of the client area are drawn through the window\n", i, Found);
    }
    ok(s_Paints == Paints, "%u paints, expected %u\n", s_Paints, Paints);
    DestroyWindow(hWnd);
}

/* A new frame of a child window sends WM_NCPAINT to its parent, which destroys itself there */
static void
Test_DestroyInPaint(void)
{
    HWND hWnd, hChild;
    UINT i;

    s_Destroyed = 0;
    for (i = 0; i < 8; i++)
    {
        hWnd = Create(FILL_LATER, L"WindowDCFrame", WS_OVERLAPPEDWINDOW, WS_EX_TOPMOST, NULL, FALSE);
        hChild = CreateWindowExW(0, L"static", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 10, 10, 50, 50, hWnd, NULL,
                                 NULL, NULL);
        Pump(20);
        s_Mode = DESTROY_IN_PAINT;
        SetWindowPos(hChild, NULL, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        s_Mode = FILL_LATER;
        ok(!IsWindow(hWnd), "%u: the parent is still there\n", i);
        ok(!IsWindow(hChild), "%u: the child is still there\n", i);
        if (IsWindow(hWnd))
            DestroyWindow(hWnd);
    }
    ok_int(s_Destroyed, 8);

    hWnd = Create(FILL_LATER, L"WindowDCFrame", WS_OVERLAPPEDWINDOW, WS_EX_TOPMOST, NULL, FALSE);
    Fill(hWnd);
    ok_int(Visible(hWnd), 4);
    DestroyWindow(hWnd);
}

START_TEST(WindowDCFrame)
{
    HMODULE hDwm = LoadLibraryW(L"dwmapi.dll");
    WNDCLASSW wc = { 0 };
    BOOL Kept, Limited;
    char **argv;
    HWND hWnd;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 5 && !strcmp(argv[2], "child"))
    {
        OtherProcess(argv[3], UlongToHandle(strtoul(argv[4], NULL, 10)));
        return;
    }

    if (hDwm)
        s_SetAttribute = (PVOID)GetProcAddress(hDwm, "DwmSetWindowAttribute");
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (PCWSTR)IDC_ARROW);
    wc.lpszClassName = L"WindowDCFrame";
    ok(RegisterClassW(&wc) != 0, "No class\n");
    wc.style = CS_OWNDC;
    wc.lpszClassName = L"WindowDCFrameOwn";
    ok(RegisterClassW(&wc) != 0, "No class\n");

    Test_Frame(L"WindowDCFrame", WS_OVERLAPPEDWINDOW, 0);
    Test_Frame(L"WindowDCFrame", WS_POPUP | WS_CAPTION, WS_EX_TOOLWINDOW);
    Test_Frame(L"WindowDCFrameOwn", WS_OVERLAPPEDWINDOW, 0);
    Test_Modes();
    Test_OwnDrawing();
    Kept = Test_OwnFrame();
    Test_KeptDC();
    Test_OwnDC();

    hWnd = Create(FILL_LATER, L"WindowDCFrame", WS_OVERLAPPEDWINDOW, WS_EX_TOPMOST, NULL, FALSE);
    Fill(hWnd);
    Limited = (Visible(hWnd) == 4);
    DestroyWindow(hWnd);
    /* (a system that fails either check may write to the freed window) */
    if (Limited && Kept)
        Test_DestroyInPaint();
    else
        skip("The frame does not stay on top, or not only the frame of the system\n");
}
