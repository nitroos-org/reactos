/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A display mode change that names a panning size succeeds or is refused, and the display stays usable
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * dmPanningWidth and dmPanningHeight name a screen that is smaller than the desktop. What the system answers is left
 * open here (it was not measured on Windows): a change that succeeds gives a desktop of the requested size, a change
 * that is refused keeps the mode, and in both cases windows are drawn, the pointer moves and the mode can be set back.
 */

#include "precomp.h"

static DEVMODEW g_Original;

static VOID
PumpMessages(VOID)
{
    MSG msg;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

static BOOL
GetCurrentMode(DEVMODEW *Mode)
{
    ZeroMemory(Mode, sizeof(*Mode));
    Mode->dmSize = sizeof(*Mode);
    return EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, Mode);
}

static VOID
CheckMode(PCSTR What, DWORD Width, DWORD Height)
{
    DEVMODEW Current;

    ok(GetCurrentMode(&Current), "%s: no current mode\n", What);
    ok(Current.dmPelsWidth == Width && Current.dmPelsHeight == Height, "%s: the mode is %lux%lu, expected %lux%lu\n",
       What, Current.dmPelsWidth, Current.dmPelsHeight, Width, Height);
    ok(GetSystemMetrics(SM_CXSCREEN) == (int)Width && GetSystemMetrics(SM_CYSCREEN) == (int)Height,
       "%s: the screen is %dx%d, expected %lux%lu\n",
       What, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), Width, Height);
}

/* Draw on a window and on the screen, and move the pointer from corner to corner */
static VOID
UseDisplay(PCSTR What)
{
    LONG cx = GetSystemMetrics(SM_CXSCREEN), cy = GetSystemMetrics(SM_CYSCREEN), i;
    TRIVERTEX Vertex[2] = { { 0, 0, 0xff00, 0, 0, 0 }, { 100, 50, 0, 0, 0xff00, 0 } };
    GRADIENT_RECT Gradient = { 0, 1 };
    BLENDFUNCTION Blend = { AC_SRC_OVER, 0, 128, 0 };
    RECT rc = { 0, 0, 100, 50 };
    HWND hWnd;
    HDC hdc;

    hWnd = CreateWindowExW(WS_EX_TOPMOST, L"STATIC", L"Panning", WS_POPUP | WS_VISIBLE | WS_BORDER,
                           cx - 210, cy - 160, 200, 150, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hWnd != NULL, "%s: CreateWindowEx failed: %lu\n", What, GetLastError());
    if (!hWnd)
        return;
    PumpMessages();

    hdc = GetDC(hWnd);
    ok(hdc != NULL, "%s: GetDC failed\n", What);
    if (hdc)
    {
        ok(FillRect(hdc, &rc, GetStockObject(GRAY_BRUSH)), "%s: FillRect failed\n", What);
        ok(TextOutW(hdc, 4, 4, L"panning", 7), "%s: TextOut failed\n", What);
        ok(MoveToEx(hdc, 0, 0, NULL) && LineTo(hdc, 100, 50), "%s: LineTo failed\n", What);
        ok(GdiGradientFill(hdc, Vertex, 2, &Gradient, 1, GRADIENT_FILL_RECT_H), "%s: GradientFill failed\n", What);
        ok(BitBlt(hdc, 20, 60, 100, 50, hdc, 0, 0, SRCCOPY), "%s: BitBlt failed\n", What);
        ok(StretchBlt(hdc, 120, 0, 50, 100, hdc, 0, 0, 100, 50, SRCCOPY), "%s: StretchBlt failed\n", What);
        ok(GdiAlphaBlend(hdc, 0, 90, 100, 50, hdc, 0, 0, 100, 50, Blend), "%s: AlphaBlend failed\n", What);
        ReleaseDC(hWnd, hdc);
    }

    for (i = 0; i <= 10; i++)
    {
        SetCursorPos((cx - 1) * i / 10, (cy - 1) * i / 10);
        PumpMessages();
        Sleep(10);
    }
    DestroyWindow(hWnd);
    PumpMessages();
}

/* Back to the mode of the start */
static VOID
Restore(PCSTR What)
{
    DEVMODEW Mode;
    LONG Ret;

    GetCurrentMode(&Mode);
    if (Mode.dmPelsWidth != g_Original.dmPelsWidth || Mode.dmPelsHeight != g_Original.dmPelsHeight ||
        Mode.dmBitsPerPel != g_Original.dmBitsPerPel)
    {
        Mode = g_Original;
        Mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
        Ret = ChangeDisplaySettingsExW(NULL, &Mode, NULL, 0, NULL);
        ok(Ret == DISP_CHANGE_SUCCESSFUL, "%s: setting the mode back returned %ld\n", What, Ret);
        PumpMessages();
    }
    CheckMode(What, g_Original.dmPelsWidth, g_Original.dmPelsHeight);
}

/* One change with a panning size: first as a test, then made with the flags, then set back */
static VOID
TryPanning(PCSTR What, DWORD Width, DWORD Height, DWORD PanWidth, DWORD PanHeight, DWORD Flags)
{
    DEVMODEW Before, Mode;
    LONG RetTest, Ret;

    ok(GetCurrentMode(&Before), "%s: no current mode\n", What);

    ZeroMemory(&Mode, sizeof(Mode));
    Mode.dmSize = sizeof(Mode);
    Mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_PANNINGWIDTH | DM_PANNINGHEIGHT;
    Mode.dmPelsWidth = Width;
    Mode.dmPelsHeight = Height;
    Mode.dmPanningWidth = PanWidth;
    Mode.dmPanningHeight = PanHeight;

    RetTest = ChangeDisplaySettingsExW(NULL, &Mode, NULL, CDS_TEST, NULL);
    CheckMode(What, Before.dmPelsWidth, Before.dmPelsHeight);

    Ret = ChangeDisplaySettingsExW(NULL, &Mode, NULL, Flags, NULL);
    PumpMessages();
    trace("%s: %lux%lu panning %lux%lu: test %ld, change %ld\n", What, Width, Height, PanWidth, PanHeight, RetTest, Ret);
    ok(Ret == DISP_CHANGE_SUCCESSFUL || Ret == DISP_CHANGE_BADMODE || Ret == DISP_CHANGE_FAILED,
       "%s: the change returned %ld\n", What, Ret);
    ok(Ret == RetTest, "%s: the change returned %ld, its test %ld\n", What, Ret, RetTest);

    if (Ret == DISP_CHANGE_SUCCESSFUL)
        CheckMode(What, Width, Height);
    else
        CheckMode(What, Before.dmPelsWidth, Before.dmPelsHeight);
    UseDisplay(What);
    Restore(What);
}

START_TEST(ChangeDisplaySettingsPanning)
{
    DEVMODEW Mode;
    DWORD i, W, H, SmallW = 0, SmallH = 0, LargeW = 0, LargeH = 0;
    POINT Pointer;
    LONG Ret;

    if (!GetCurrentMode(&g_Original))
    {
        skip("No current display settings\n");
        return;
    }
    W = g_Original.dmPelsWidth;
    H = g_Original.dmPelsHeight;
    GetCursorPos(&Pointer);

    /* The smallest listed mode of this color depth, and the largest one up to 1920x1200 */
    for (i = 0; ; i++)
    {
        ZeroMemory(&Mode, sizeof(Mode));
        Mode.dmSize = sizeof(Mode);
        if (!EnumDisplaySettingsW(NULL, i, &Mode))
            break;
        if (Mode.dmBitsPerPel != g_Original.dmBitsPerPel || Mode.dmPelsWidth < 640 || Mode.dmPelsHeight < 480)
            continue;
        if (!SmallW || Mode.dmPelsWidth * Mode.dmPelsHeight < SmallW * SmallH)
        {
            SmallW = Mode.dmPelsWidth;
            SmallH = Mode.dmPelsHeight;
        }
        if (Mode.dmPelsWidth <= 1920 && Mode.dmPelsHeight <= 1200 &&
            Mode.dmPelsWidth * Mode.dmPelsHeight > LargeW * LargeH)
        {
            LargeW = Mode.dmPelsWidth;
            LargeH = Mode.dmPelsHeight;
        }
    }
    if (!SmallW || !LargeW || SmallW >= LargeW || SmallH >= LargeH)
    {
        skip("The display lists no two sizes\n");
        return;
    }

    /* A listed desktop size on a smaller listed screen */
    TryPanning("large on small", LargeW, LargeH, SmallW, SmallH, 0);
    TryPanning("large on small, full screen", LargeW, LargeH, SmallW, SmallH, CDS_FULLSCREEN);

    /* The size of the desktop stays */
    if (W > SmallW && H > SmallH)
        TryPanning("current on small", W, H, SmallW, SmallH, CDS_RESET);

    /* A desktop size that is not listed */
    TryPanning("unlisted on small", LargeW - 3, LargeH - 1, SmallW, SmallH, 0);

    /* The same size for both, and a screen size that is not listed */
    TryPanning("small on small", SmallW, SmallH, SmallW, SmallH, 0);
    TryPanning("large on unlisted", LargeW, LargeH, SmallW + 3, SmallH + 1, 0);

    /* Only one of the two values */
    ZeroMemory(&Mode, sizeof(Mode));
    Mode.dmSize = sizeof(Mode);
    Mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_PANNINGWIDTH;
    Mode.dmPelsWidth = LargeW;
    Mode.dmPelsHeight = LargeH;
    Mode.dmPanningWidth = SmallW;
    Ret = ChangeDisplaySettingsExW(NULL, &Mode, NULL, 0, NULL);
    PumpMessages();
    ok(Ret == DISP_CHANGE_SUCCESSFUL || Ret == DISP_CHANGE_BADMODE, "Only a panning width: %ld\n", Ret);
    UseDisplay("width only");

    /* The mode of the registry */
    Ret = ChangeDisplaySettingsExW(NULL, NULL, NULL, 0, NULL);
    ok(Ret == DISP_CHANGE_SUCCESSFUL, "The mode of the registry: %ld\n", Ret);
    PumpMessages();
    UseDisplay("registry mode");

    Restore("end");
    SetCursorPos(Pointer.x, Pointer.y);
}
