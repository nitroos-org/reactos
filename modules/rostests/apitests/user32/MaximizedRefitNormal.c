/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Windows that are not maximized, restore rectangles of maximized ones and the message order after a mode change
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (one monitor, taskbar at the bottom) over the pairs of modes 800x600, 1024x768 and 1440x900 in
 * both directions: a window that is not maximized and the restore rectangle of a maximized window go to the position
 * scaled by the ratio of the modes (the cells of Cells[]), keep their size, and are kept inside the work area (the far edge
 * at most 7 beyond it, 8 for a restore rectangle); a window that does not fit the work area at all is resized; a
 * negative start goes to the corner. After WM_DISPLAYCHANGE a maximized window gets WM_WINDOWPOSCHANGING (flags 0x14) first,
 * then WM_GETMINMAXINFO, then WM_WINDOWPOSCHANGED and WM_SIZE.
 * The cells of Cells[] do not depend on the work area; the cells that do (clamp, oversize, negative start) are checked
 * against the work area of the display the test runs on. Only the pairs of modes the display offers are run; the test
 * is skipped when it offers none of them. The mode is restored on every exit path.
 */

#include "precomp.h"

typedef struct
{
    DWORD FromW, FromH, ToW, ToH;
    LONG x, y, w, h;        /* the start rectangle */
    LONG ex, ey;            /* the expected position (the size is kept) */
} CELL;

static const CELL Cells[] =
{
    { 1440, 900,  800, 600,  10,  10, 400, 300,   7,   8 },
    { 1440, 900,  800, 600,  50,  50, 400, 300,  29,  34 },
    { 1440, 900,  800, 600,  70,  70, 700, 500,  40,  48 },
    { 1440, 900,  800, 600, 100, 200, 400, 300,  57, 134 },
    { 1440, 900,  800, 600, 333, 217, 400, 300, 186, 146 },
    {  800, 600, 1440, 900,  10,  10, 400, 300,  18,  15 },
    {  800, 600, 1440, 900,  50,  50, 400, 300,  90,  75 },
    {  800, 600, 1440, 900,  70,  70, 700, 500, 126, 105 },
    {  800, 600, 1440, 900, 100, 200, 400, 300, 180, 300 },
    {  800, 600, 1440, 900, 333, 217, 400, 300, 599, 326 },
    { 1440, 900, 1024, 768,  10,  10, 400, 300,   8,  10 },
    { 1440, 900, 1024, 768,  50,  50, 400, 300,  37,  44 },
    { 1440, 900, 1024, 768,  70,  70, 700, 500,  51,  61 },
    { 1440, 900, 1024, 768, 100, 200, 400, 300,  72, 172 },
    { 1440, 900, 1024, 768, 333, 217, 400, 300, 238, 186 },
    { 1024, 768, 1440, 900,  10,  10, 400, 300,  14,  12 },
    { 1024, 768, 1440, 900,  50,  50, 400, 300,  70,  59 },
    { 1024, 768, 1440, 900,  70,  70, 700, 500,  98,  82 },
    { 1024, 768, 1440, 900, 100, 200, 400, 300, 141, 234 },
    { 1024, 768, 1440, 900, 333, 217, 400, 300, 468, 254 },
    { 1024, 768,  800, 600,  10,  10, 400, 300,   9,   9 },
    { 1024, 768,  800, 600,  50,  50, 400, 300,  40,  40 },
    { 1024, 768,  800, 600,  70,  70, 700, 500,  56,  56 },
    { 1024, 768,  800, 600, 100, 200, 400, 300,  79, 157 },
    { 1024, 768,  800, 600, 333, 217, 400, 300, 261, 171 },
    {  800, 600, 1024, 768,  10,  10, 400, 300,  13,  13 },
    {  800, 600, 1024, 768,  50,  50, 400, 300,  64,  64 },
    {  800, 600, 1024, 768,  70,  70, 700, 500,  90,  90 },
    {  800, 600, 1024, 768, 100, 200, 400, 300, 128, 256 },
    {  800, 600, 1024, 768, 333, 217, 400, 300, 426, 278 },
};

#define NUM_CELLS 30
C_ASSERT(sizeof(Cells) == NUM_CELLS * sizeof(Cells[0]));
/* three more windows per kind that depend on the work area: a clamped one, an oversize one, a negative start */
#define EXTRA 3

typedef struct
{
    UINT Events[16];
    UINT Count;
    DWORD ChangingFlags;
} LOG;

static LOG g_Log;
static BOOL g_Logging;

static LRESULT CALLBACK
NormalRefitProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    /* only the windows that are maximized are logged: the changes of the others carry other flags */
    if (g_Logging && hWnd == (HWND)GetWindowLongPtrW(hWnd, GWLP_USERDATA) && IsZoomed(hWnd) &&
        g_Log.Count < ARRAYSIZE(g_Log.Events))
    {
        if (Msg == WM_WINDOWPOSCHANGING)
        {
            g_Log.Events[g_Log.Count++] = Msg;
            g_Log.ChangingFlags = ((WINDOWPOS *)lParam)->flags;
        }
        else if (Msg == WM_GETMINMAXINFO || Msg == WM_WINDOWPOSCHANGED || (Msg == WM_SIZE && wParam == SIZE_MAXIMIZED))
        {
            g_Log.Events[g_Log.Count++] = Msg;
        }
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void
Pump(DWORD Ms)
{
    MSG Msg;
    DWORD End = GetTickCount() + Ms;

    while ((LONG)(End - GetTickCount()) > 0)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        Sleep(10);
    }
}

static BOOL
FindMode(DWORD Width, DWORD Height, const DEVMODEW *Like, DEVMODEW *Out)
{
    DWORD i;

    for (i = 0; ; i++)
    {
        DEVMODEW Mode = { 0 };

        Mode.dmSize = sizeof(Mode);
        if (!EnumDisplaySettingsW(NULL, i, &Mode))
            return FALSE;
        if (Mode.dmPelsWidth == Width && Mode.dmPelsHeight == Height &&
            Mode.dmBitsPerPel == Like->dmBitsPerPel && Mode.dmDisplayFrequency == Like->dmDisplayFrequency)
        {
            *Out = Mode;
            return TRUE;
        }
    }
}

static BOOL
SetMode(const DEVMODEW *Mode)
{
    DEVMODEW Test = *Mode;

    Test.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    return ChangeDisplaySettingsW(&Test, CDS_FULLSCREEN) == DISP_CHANGE_SUCCESSFUL;
}

static HWND
Make(LONG x, LONG y, LONG w, LONG h, BOOL Maximize)
{
    HWND hWnd = CreateWindowW(L"MaximizedRefitNormalClass", L"refit", WS_OVERLAPPEDWINDOW, x, y, w, h, NULL, NULL,
                              GetModuleHandleW(NULL), NULL);

    if (hWnd == NULL)
        return NULL;
    SetWindowLongPtrW(hWnd, GWLP_USERDATA, (LONG_PTR)hWnd);
    ShowWindow(hWnd, Maximize ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    return hWnd;
}

static BOOL g_Order;

/* one direction of one pair: the windows are made in the From mode, the mode changes, the cells are read */
static void
RunPair(const DEVMODEW *From, const DEVMODEW *To)
{
    HWND hN[NUM_CELLS + EXTRA] = { 0 }, hM[NUM_CELLS + EXTRA] = { 0 };
    UINT i, n = 0;
    RECT r, Work;
    WINDOWPLACEMENT Wp = { sizeof(Wp) };
    LONG wr, wb;
    struct { LONG x, y, w, h; } Extra[EXTRA];

    if (!SetMode(From))
    {
        skip("cannot set %lux%lu\n", From->dmPelsWidth, From->dmPelsHeight);
        return;
    }
    Pump(800);

    for (i = 0; i < NUM_CELLS; i++)
    {
        if (Cells[i].FromW != From->dmPelsWidth || Cells[i].FromH != From->dmPelsHeight ||
            Cells[i].ToW != To->dmPelsWidth || Cells[i].ToH != To->dmPelsHeight)
            continue;
        hN[i] = Make(Cells[i].x, Cells[i].y, Cells[i].w, Cells[i].h, FALSE);
        hM[i] = Make(Cells[i].x, Cells[i].y, Cells[i].w, Cells[i].h, TRUE);
        n++;
    }
    Extra[0].x = 333; Extra[0].y = 217; Extra[0].w = 700; Extra[0].h = 500;   /* clamped when the screen shrinks a lot */
    Extra[1].x = 0;   Extra[1].y = 0;   Extra[1].w = 1000; Extra[1].h = 700;  /* does not fit an 800x600 work area */
    Extra[2].x = -100; Extra[2].y = -50; Extra[2].w = 400; Extra[2].h = 300;  /* negative start */
    for (i = 0; i < EXTRA; i++)
    {
        hN[NUM_CELLS + i] = Make(Extra[i].x, Extra[i].y, Extra[i].w, Extra[i].h, FALSE);
        hM[NUM_CELLS + i] = Make(Extra[i].x, Extra[i].y, Extra[i].w, Extra[i].h, TRUE);
    }
    Pump(500);

    memset(&g_Log, 0, sizeof(g_Log));
    g_Logging = g_Order;
    if (!SetMode(To))
    {
        skip("the mode change to %lux%lu was refused\n", To->dmPelsWidth, To->dmPelsHeight);
        goto Cleanup;
    }
    Pump(2000);
    g_Logging = FALSE;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    wr = Work.right;
    wb = Work.bottom;

    for (i = 0; i < NUM_CELLS; i++)
    {
        if (!hN[i])
            continue;
        GetWindowRect(hN[i], &r);
        ok(r.left == Cells[i].ex && r.top == Cells[i].ey && r.right - r.left == Cells[i].w && r.bottom - r.top == Cells[i].h,
           "%lux%lu -> %lux%lu: window (%ld,%ld,%ld,%ld) is at %ld,%ld,%ld,%ld, expected %ld,%ld size kept\n",
           From->dmPelsWidth, From->dmPelsHeight, To->dmPelsWidth, To->dmPelsHeight, Cells[i].x, Cells[i].y,
           Cells[i].w, Cells[i].h, r.left, r.top, r.right, r.bottom, Cells[i].ex, Cells[i].ey);
        GetWindowPlacement(hM[i], &Wp);
        ok(Wp.rcNormalPosition.left == Cells[i].ex && Wp.rcNormalPosition.top == Cells[i].ey &&
           Wp.rcNormalPosition.right - Wp.rcNormalPosition.left == Cells[i].w &&
           Wp.rcNormalPosition.bottom - Wp.rcNormalPosition.top == Cells[i].h,
           "%lux%lu -> %lux%lu: restore rectangle of (%ld,%ld) is %ld,%ld,%ld,%ld, expected %ld,%ld size kept\n",
           From->dmPelsWidth, From->dmPelsHeight, To->dmPelsWidth, To->dmPelsHeight, Cells[i].x, Cells[i].y,
           Wp.rcNormalPosition.left, Wp.rcNormalPosition.top, Wp.rcNormalPosition.right, Wp.rcNormalPosition.bottom,
           Cells[i].ex, Cells[i].ey);
    }

    /* the cells that depend on the work area */
    if (hN[NUM_CELLS + 0])
    {
        /* a window that is too far right/down for the new work area ends at most 7 beyond it (8: a restore rectangle) */
        GetWindowRect(hN[NUM_CELLS + 0], &r);
        ok(r.right <= wr + 7 && r.bottom <= wb + 7, "the window is not kept inside the work area: %ld,%ld,%ld,%ld (work area right %ld bottom %ld)\n",
           r.left, r.top, r.right, r.bottom, wr, wb);
        GetWindowPlacement(hM[NUM_CELLS + 0], &Wp);
        ok(Wp.rcNormalPosition.right <= wr + 8 && Wp.rcNormalPosition.bottom <= wb + 8,
           "the restore rectangle is not kept inside the work area: %ld,%ld,%ld,%ld\n", Wp.rcNormalPosition.left,
           Wp.rcNormalPosition.top, Wp.rcNormalPosition.right, Wp.rcNormalPosition.bottom);
    }
    if (hN[NUM_CELLS + 1] && To->dmPelsWidth == 800)
    {
        GetWindowRect(hN[NUM_CELLS + 1], &r);
        ok(r.left == -6 && r.top == 1 && r.right == wr + 6 && r.bottom == wb + 6,
           "the window that does not fit is at %ld,%ld,%ld,%ld, expected -6,1,%ld,%ld\n", r.left, r.top, r.right, r.bottom, wr + 6, wb + 6);
        GetWindowPlacement(hM[NUM_CELLS + 1], &Wp);
        ok(Wp.rcNormalPosition.left == -7 && Wp.rcNormalPosition.top == -7 && Wp.rcNormalPosition.right == wr + 7 &&
           Wp.rcNormalPosition.bottom == wb + 7, "its restore rectangle is %ld,%ld,%ld,%ld, expected -7,-7,%ld,%ld\n",
           Wp.rcNormalPosition.left, Wp.rcNormalPosition.top, Wp.rcNormalPosition.right, Wp.rcNormalPosition.bottom, wr + 7, wb + 7);
    }
    if (hN[NUM_CELLS + 2])
    {
        GetWindowRect(hN[NUM_CELLS + 2], &r);
        ok(r.left == -7 && r.top == 0 && r.right - r.left == 400 && r.bottom - r.top == 300,
           "the window with a negative start is at %ld,%ld,%ld,%ld, expected -7,0,393,300\n", r.left, r.top, r.right, r.bottom);
        GetWindowPlacement(hM[NUM_CELLS + 2], &Wp);
        ok(Wp.rcNormalPosition.left == -8 && Wp.rcNormalPosition.top == -8 && Wp.rcNormalPosition.right == 392 &&
           Wp.rcNormalPosition.bottom == 292, "its restore rectangle is %ld,%ld,%ld,%ld, expected -8,-8,392,292\n",
           Wp.rcNormalPosition.left, Wp.rcNormalPosition.top, Wp.rcNormalPosition.right, Wp.rcNormalPosition.bottom);
    }

    if (g_Order && n)
    {
        UINT k = 0, j;

        for (j = 0; j < g_Log.Count && k < 4; j++)
        {
            UINT Msg = g_Log.Events[j];

            if ((k == 0 && Msg == WM_WINDOWPOSCHANGING) || (k == 1 && Msg == WM_GETMINMAXINFO) ||
                (k == 2 && Msg == WM_WINDOWPOSCHANGED) || (k == 3 && Msg == WM_SIZE))
                k++;
        }
        ok(k == 4, "a maximized window did not get CHANGING, GETMINMAXINFO, CHANGED, SIZE in this order (%u of 4; %u events)\n", k, g_Log.Count);
        ok(g_Log.ChangingFlags == (SWP_NOZORDER | SWP_NOACTIVATE), "WM_WINDOWPOSCHANGING flags %#lx, expected 0x14\n", g_Log.ChangingFlags);
    }

Cleanup:
    g_Logging = FALSE;
    for (i = 0; i < NUM_CELLS + EXTRA; i++)
    {
        if (hN[i]) DestroyWindow(hN[i]);
        if (hM[i]) DestroyWindow(hM[i]);
    }
}

START_TEST(MaximizedRefitNormal)
{
    static const DWORD Sizes[3][2] = { { 800, 600 }, { 1024, 768 }, { 1440, 900 } };
    WNDCLASSW Class = { 0 };
    DEVMODEW Orig = { 0 }, Modes[3];
    BOOL Have[3];
    UINT a, b, Pairs = 0;

    Orig.dmSize = sizeof(Orig);
    if (!EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &Orig))
    {
        skip("no current display mode\n");
        return;
    }
    for (a = 0; a < 3; a++)
        Have[a] = FindMode(Sizes[a][0], Sizes[a][1], &Orig, &Modes[a]);

    Class.lpfnWndProc = NormalRefitProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"MaximizedRefitNormalClass";
    Class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&Class);

    for (a = 0; a < 3; a++)
    {
        for (b = 0; b < 3; b++)
        {
            if (a == b || !Have[a] || !Have[b])
                continue;
            g_Order = (Pairs == 0);     /* the message order once */
            RunPair(&Modes[a], &Modes[b]);
            Pairs++;
        }
    }
    ChangeDisplaySettingsW(NULL, 0);
    if (!Pairs)
        skip("the display offers fewer than two of 800x600, 1024x768 and 1440x900\n");
    UnregisterClassW(L"MaximizedRefitNormalClass", GetModuleHandleW(NULL));
}
