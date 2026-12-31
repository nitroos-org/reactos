/*
 * Dwmapi
 *
 * Copyright 2007 Andras Kovacs
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 *
 */

#include <stdarg.h>

#ifdef __REACTOS__
#include <rtlfuncs.h>
#else
#include "winternl.h"
#endif

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "dwmapi.h"
#ifdef __REACTOS__
#include "uxtheme.h"
#include "vssym32.h"
#endif
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(dwmapi);

#ifdef __REACTOS__
/*
 * Composition is reported only while a visual style is loaded in this process (uxtheme IsAppThemed, which lets
 * user32 load the theme hooks first). Without one, windows have the classic frame that user32 draws, and there is
 * nothing a program could extend its frame into: a program that asks draws its caption itself, as it does on a
 * system where composition is off. The registry value that says a style should be active is not asked: when the
 * Themes service is stopped the hooks are gone, no window is themed and composition is off whatever the registry
 * says. uxtheme announces a change of this state with WM_DWMCOMPOSITIONCHANGED to the top-level windows.
 */
static BOOL visual_style_active(void)
{
    typedef BOOL (WINAPI *PFN_ISAPPTHEMED)(void);
    static PFN_ISAPPTHEMED pIsAppThemed;
    static BOOL once;
    DWORD err = GetLastError();
    BOOL active;

    if (!once)
    {
        HMODULE hUxtheme = GetModuleHandleW(L"uxtheme.dll");

        if (!hUxtheme)
            hUxtheme = LoadLibraryW(L"uxtheme.dll");
        if (hUxtheme)
            pIsAppThemed = (PFN_ISAPPTHEMED)GetProcAddress(hUxtheme, "IsAppThemed");
        once = TRUE;
    }
    active = pIsAppThemed && pIsAppThemed();
    /* IsAppThemed sets the last error */
    SetLastError(err);
    return active;
}

/* The marks win32k keeps for a glass window of this process (the strip, its buttons, the sheet of glass) are taken off */
static void drop_glass(HWND hwnd);
#endif

/**********************************************************************
 *           DwmIsCompositionEnabled         (DWMAPI.@)
 */
HRESULT WINAPI DwmIsCompositionEnabled(BOOL *enabled)
{

#ifdef __REACTOS__
    RTL_OSVERSIONINFOW version;
#else
    RTL_OSVERSIONINFOEXW version;
#endif

    TRACE("%p\n", enabled);

    if (!enabled)
        return E_INVALIDARG;

    *enabled = FALSE;
    version.dwOSVersionInfoSize = sizeof(version);
    if (!RtlGetVersion(&version))
        *enabled = (version.dwMajorVersion > 6 || (version.dwMajorVersion == 6 && version.dwMinorVersion >= 3));
#ifdef __REACTOS__
    if (*enabled && !visual_style_active())
        *enabled = FALSE;
#endif

    return S_OK;
}

/**********************************************************************
 *           DwmEnableComposition         (DWMAPI.102)
 */
HRESULT WINAPI DwmEnableComposition(UINT uCompositionAction)
{
    FIXME("(%d) stub\n", uCompositionAction);

    return S_OK;
}

#ifdef __REACTOS__
/*
 * The caption buttons of a window whose frame reaches into the top of the client area (DwmExtendFrameIntoClientArea
 * with a top margin only). The program took the caption into its client area, so what a window of the classic frame
 * draws in its caption is not there: the buttons are drawn here, into the picture that win32k keeps under the strip
 * (NitroSetWindowGlassImage), and DwmDefWindowProc answers WM_NCHITTEST for them.
 *
 * The size, place and look of the buttons that the Desktop Window Manager draws were not measured. Size and place
 * are the ones of the classic frame (the metrics of win32k's caption buttons). The look is the one of the loaded
 * visual style's caption buttons, as on the frames uxtheme draws: composition is only reported while a style is
 * loaded. A style that cannot draw them leaves the classic buttons (DrawFrameControl).
 */
#define NITRO_PROP_STRIP L"NitroDwmStripHeight"
#define NITRO_PROP_SIG   L"NitroDwmStripSig"

typedef BOOL (WINAPI *PFN_SETGLASSIMAGE)(HWND, HBITMAP);

/* The rectangles of the three buttons in window coordinates (an empty one: the button is not there) */
static void
GetStripButtons(HWND hwnd, RECT *close, RECT *max, RECT *min)
{
    DWORD style = GetWindowLongW(hwnd, GWL_STYLE), exstyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
    RECT wnd, base, r;
    int border = 0, cxb, cyb, cx = GetSystemMetrics(SM_CXSIZE), cy = GetSystemMetrics(SM_CYSIZE);
    BOOL edge;

    SetRectEmpty(close);
    SetRectEmpty(max);
    SetRectEmpty(min);
    if (!(style & WS_SYSMENU) || !GetWindowRect(hwnd, &wnd))
        return;

    /* The border that the classic frame has outside the caption */
    if (style & WS_MINIMIZE)
        edge = TRUE;
    else if (exstyle & WS_EX_DLGMODALFRAME)
        edge = TRUE;
    else if (exstyle & WS_EX_STATICEDGE)
        edge = FALSE;
    else if (style & WS_THICKFRAME)
        edge = TRUE;
    else
        edge = (style & WS_CAPTION) == WS_DLGFRAME || (style & WS_CAPTION) == WS_CAPTION;
    if (edge)
        border += 2;
    else if ((exstyle & (WS_EX_STATICEDGE | WS_EX_DLGMODALFRAME)) == WS_EX_STATICEDGE)
        border += 1;
    if ((style & WS_CAPTION) || (exstyle & WS_EX_DLGMODALFRAME))
        border++;
    cxb = cyb = border;
    if ((style & WS_THICKFRAME) && !(style & WS_MINIMIZE))
    {
        cxb += GetSystemMetrics(SM_CXFRAME) - GetSystemMetrics(SM_CXDLGFRAME);
        cyb += GetSystemMetrics(SM_CYFRAME) - GetSystemMetrics(SM_CYDLGFRAME);
    }
    cxb *= GetSystemMetrics(SM_CXBORDER);
    cyb *= GetSystemMetrics(SM_CYBORDER);

    base.left = cxb;
    base.top = cyb;
    base.right = wnd.right - wnd.left - cxb;
    base.bottom = wnd.bottom - wnd.top - cyb;

    /* Close */
    r = base;
    if (exstyle & WS_EX_TOOLWINDOW)
    {
        r.left = r.right - GetSystemMetrics(SM_CXSMSIZE);
        r.bottom = r.top + GetSystemMetrics(SM_CYSMSIZE) - 2;
    }
    else
    {
        r.left = r.right - cx;
        r.bottom = r.top + cy - 2;
    }
    r.top += 2;
    r.right -= 2;
    *close = r;
    if (exstyle & WS_EX_TOOLWINDOW)
        return;

    /* Maximize */
    r = base;
    r.right -= cx + 1;
    r.left = r.right - cx + 1;
    r.bottom = r.top + cy - 2;
    r.top += 2;
    r.right -= 1;
    *max = r;

    /* Minimize */
    r = base;
    r.right -= cx + 1;
    if (style & (WS_MAXIMIZEBOX | WS_MINIMIZEBOX))
        r.right -= cx - 2;
    r.left = r.right - cx + 1;
    r.bottom = r.top + cy - 2;
    r.top += 2;
    r.right -= 1;
    *min = r;
}

typedef HANDLE (WINAPI *PFN_OPENTHEMEEX)(HWND, LPCWSTR, DWORD);
typedef HRESULT (WINAPI *PFN_DRAWTHEMEBG)(HANDLE, HDC, int, int, const RECT *, const RECT *);
typedef HRESULT (WINAPI *PFN_CLOSETHEME)(HANDLE);

/* The caption button in the look of the style (part of its WINDOW class), or of the classic frame without one */
static void
DrawStripButton(HANDLE theme, PFN_DRAWTHEMEBG draw, HDC hdc, const RECT *rc, int part, UINT type, BOOL active)
{
    RECT r = *rc;

    if (IsRectEmpty(&r))
        return;
    /* The first state of a button part is the normal one, the fourth the disabled one. The art of a button may be
     * wider than the rectangle: it is clipped, so that it does not reach into the button beside it */
    if (theme && SUCCEEDED(draw(theme, hdc, part, active ? MINBS_NORMAL : MINBS_DISABLED, &r, &r)))
        return;
    DrawFrameControl(hdc, &r, DFC_CAPTION, type | (active ? 0 : DFCS_INACTIVE));
}

/* The picture under the strip is made again when something it shows has changed (or always: bForce) */
static void
RenderStripButtons(HWND hwnd, BOOL bForce)
{
    static PFN_SETGLASSIMAGE pfnSetImage;
    static BOOL once;
    INT_PTR cyTop = (INT_PTR)GetPropW(hwnd, NITRO_PROP_STRIP);
    RECT wnd, client, close, max, min;
    POINT org = { 0, 0 };
    DWORD style, exstyle, sig;
    BITMAPINFO bmi;
    HBITMAP hbm, hbmOld;
    HDC hdc;
    void *bits;
    HBRUSH hbr;
    HMENU hSys;
    BOOL bCloseOk, bTool;
    HMODULE hUxtheme;
    PFN_OPENTHEMEEX pOpenTheme = NULL;
    PFN_DRAWTHEMEBG pDraw = NULL;
    PFN_CLOSETHEME pClose = NULL;
    HANDLE theme = NULL;

    /* The property is a plain window property that any process can set: the height is checked here as win32k checks its own */
    if (cyTop <= 0 || cyTop > 0x7FFF || !GetWindowRect(hwnd, &wnd) || !GetClientRect(hwnd, &client) || !ClientToScreen(hwnd, &org))
        return;
    if (!once)
    {
        HMODULE hUser = GetModuleHandleW(L"user32.dll");

        if (hUser)
            pfnSetImage = (PFN_SETGLASSIMAGE)GetProcAddress(hUser, "NitroSetWindowGlassImage");
        once = TRUE;
    }
    if (!pfnSetImage || client.right <= 0)
        return;

    style = GetWindowLongW(hwnd, GWL_STYLE);
    exstyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
    sig = ((DWORD)client.right * 2654435761u) ^ ((DWORD)(wnd.right - wnd.left) * 40503u) ^
          (style & (WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_MAXIMIZE | WS_MINIMIZE | WS_THICKFRAME)) ^
          ((exstyle & WS_EX_TOOLWINDOW) ? 0x5555 : 0);
    if (!bForce && (DWORD)(INT_PTR)GetPropW(hwnd, NITRO_PROP_SIG) == (sig | 1))
        return;

    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = client.right;
    bmi.bmiHeader.biHeight = -(LONG)cyTop;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!hbm)
        return;
    hdc = CreateCompatibleDC(NULL);
    if (!hdc)
    {
        DeleteObject(hbm);
        return;
    }
    hbmOld = SelectObject(hdc, hbm);

    /* The colour of the frame, which win32k fills the strip with, and the buttons on it (in strip coordinates) */
    hbr = CreateSolidBrush(RGB(0x00, 0x6F, 0xC7));
    {
        RECT all = { 0, 0, client.right, (LONG)cyTop };

        FillRect(hdc, &all, hbr);
    }
    DeleteObject(hbr);

    GetStripButtons(hwnd, &close, &max, &min);
    OffsetRect(&close, wnd.left - org.x, wnd.top - org.y);
    OffsetRect(&max, wnd.left - org.x, wnd.top - org.y);
    OffsetRect(&min, wnd.left - org.x, wnd.top - org.y);

    hSys = GetSystemMenu(hwnd, FALSE);
    bCloseOk = !(GetClassLongW(hwnd, GCL_STYLE) & CS_NOCLOSE);
    if (bCloseOk && hSys)
    {
        UINT state = GetMenuState(hSys, SC_CLOSE, MF_BYCOMMAND);

        if (state != (UINT)-1 && (state & (MF_GRAYED | MF_DISABLED)))
            bCloseOk = FALSE;
    }
    /* No window is given: the handle must not become the theme of the program's window */
    hUxtheme = GetModuleHandleW(L"uxtheme.dll");
    if (hUxtheme)
    {
        pOpenTheme = (PFN_OPENTHEMEEX)GetProcAddress(hUxtheme, "OpenThemeDataEx");
        pDraw = (PFN_DRAWTHEMEBG)GetProcAddress(hUxtheme, "DrawThemeBackground");
        pClose = (PFN_CLOSETHEME)GetProcAddress(hUxtheme, "CloseThemeData");
    }
    if (pOpenTheme && pDraw && pClose)
        theme = pOpenTheme(NULL, L"WINDOW", OTD_NONCLIENT);
    bTool = (exstyle & WS_EX_TOOLWINDOW) != 0;

    DrawStripButton(theme, pDraw, hdc, &close, bTool ? WP_SMALLCLOSEBUTTON : WP_CLOSEBUTTON, DFCS_CAPTIONCLOSE, bCloseOk);
    DrawStripButton(theme, pDraw, hdc, &max, (style & WS_MAXIMIZE) ? WP_RESTOREBUTTON : WP_MAXBUTTON,
                    (style & WS_MAXIMIZE) ? DFCS_CAPTIONRESTORE : DFCS_CAPTIONMAX, (style & WS_MAXIMIZEBOX) != 0);
    DrawStripButton(theme, pDraw, hdc, &min, (style & WS_MINIMIZE) ? WP_RESTOREBUTTON : WP_MINBUTTON,
                    (style & WS_MINIMIZE) ? DFCS_CAPTIONRESTORE : DFCS_CAPTIONMIN, (style & WS_MINIMIZEBOX) != 0);
    if (theme)
        pClose(theme);

    GdiFlush();
    SelectObject(hdc, hbmOld);
    DeleteDC(hdc);
    if (pfnSetImage(hwnd, hbm))
    {
        RECT strip = { 0, 0, client.right, (LONG)cyTop };

        SetPropW(hwnd, NITRO_PROP_SIG, (HANDLE)(INT_PTR)(sig | 1));
        if (IsWindowVisible(hwnd))
            InvalidateRect(hwnd, &strip, FALSE);
    }
    DeleteObject(hbm);
}

static void drop_glass(HWND hwnd)
{
    typedef BOOL (WINAPI *PFN_SETGLASS)(HWND, BOOL);
    static PFN_SETGLASS pfnSetGlass;
    static BOOL once;
    DWORD pid = 0;

    if (!once)
    {
        HMODULE hUser = GetModuleHandleW(L"user32.dll");

        if (hUser)
            pfnSetGlass = (PFN_SETGLASS)GetProcAddress(hUser, "NitroSetWindowGlass");
        once = TRUE;
    }

    /* win32k marks only windows of the calling process, and only those have the properties */
    if (!GetWindowThreadProcessId(hwnd, &pid) || pid != GetCurrentProcessId())
        return;
    RemovePropW(hwnd, NITRO_PROP_STRIP);
    RemovePropW(hwnd, NITRO_PROP_SIG);
    if (pfnSetGlass)
        pfnSetGlass(hwnd, FALSE);
}
#endif /* __REACTOS__ */

/**********************************************************************
 *           DwmExtendFrameIntoClientArea    (DWMAPI.@)
 */
HRESULT WINAPI DwmExtendFrameIntoClientArea(HWND hwnd, const MARGINS* margins)
{
    typedef BOOL (WINAPI *PFN_SETGLASS)(HWND, BOOL);
    typedef BOOL (WINAPI *PFN_SETGLASSTOP)(HWND, int);
    static PFN_SETGLASS pfnSetGlass;
    static PFN_SETGLASSTOP pfnSetGlassTop;
    static BOOL once;
    BOOL glass, none, composition;

    TRACE("(%p, %p)\n", hwnd, margins);

    if (!margins)
        return E_POINTER;
    if (!IsWindow(hwnd))
        return E_HANDLE;
    glass = margins->cxLeftWidth == -1 && margins->cxRightWidth == -1 &&
            margins->cyTopHeight == -1 && margins->cyBottomHeight == -1;
    /*
     * Composition off (no visual style): there is no frame to extend, DWM_E_COMPOSITIONDISABLED, the answer Windows 10
     * gave in a session without a desktop (see the dwmapi apitest DwmExtendFrame). A mark left from before the style
     * went is taken off.
     * The sheet of glass is not refused: it needs no frame, win32k blends the window with or without a style. Programs
     * written for Windows 8 and later, where composition is always on, do not ask and do not look at the answer
     * (Firefox): without the mark the transparent margin of their popups is black. Taking the glass off (no margins)
     * is not refused either.
     */
    none = margins->cxLeftWidth == 0 && margins->cxRightWidth == 0 &&
           margins->cyTopHeight == 0 && margins->cyBottomHeight == 0;
    if (!glass && !none && (DwmIsCompositionEnabled(&composition) != S_OK || !composition))
    {
        drop_glass(hwnd);
        return DWM_E_COMPOSITIONDISABLED;
    }

    /*
     * There is no compositor to blend a "sheet of glass" window with what lies below it. Programs that
     * use one for a shaped or translucent popup (Firefox, Chromium) draw premultiplied ARGB into it:
     * mark the window, and win32k blends their copies of a 32 bpp DIB with alpha over what is below.
     */
    if (!once)
    {
        HMODULE hUser = GetModuleHandleW(L"user32.dll");
        if (hUser)
        {
            pfnSetGlass = (PFN_SETGLASS)GetProcAddress(hUser, "NitroSetWindowGlass");
            pfnSetGlassTop = (PFN_SETGLASSTOP)GetProcAddress(hUser, "NitroSetWindowGlassTop");
        }
        once = TRUE;
    }
    /*
     * A program that takes its caption into the client area and extends the frame into the top of it (only a top
     * margin) clears that strip with black, which the Desktop Window Manager shows as the frame: the strip is glass.
     * win32k only marks a window of the calling process. The answer for a window of another process is
     * S_OK all the same, with the window left as it was: what Windows answers for one was not observed.
     */
    if (!glass && pfnSetGlassTop && margins->cyTopHeight > 0 && margins->cxLeftWidth == 0 &&
        margins->cxRightWidth == 0 && margins->cyBottomHeight == 0)
    {
        if (pfnSetGlassTop(hwnd, margins->cyTopHeight))
        {
            SetPropW(hwnd, NITRO_PROP_STRIP, (HANDLE)(INT_PTR)margins->cyTopHeight);
            RenderStripButtons(hwnd, TRUE);
        }
    }
    else if (pfnSetGlass)
    {
        RemovePropW(hwnd, NITRO_PROP_STRIP);
        RemovePropW(hwnd, NITRO_PROP_SIG);
        pfnSetGlass(hwnd, glass);
    }

    return S_OK;
}

/**********************************************************************
 *           DwmGetColorizationColor      (DWMAPI.@)
 */
HRESULT WINAPI DwmGetColorizationColor(DWORD *colorization, BOOL *opaque_blend)
{
#ifdef __REACTOS__
    /* Windows 10 22H2 in an interactive session: S_OK, ARGB 0xe3006fc7 and opaque TRUE (the default accent) */
    TRACE("(%p, %p)\n", colorization, opaque_blend);

    if (!colorization || !opaque_blend)
        return E_INVALIDARG;
    *colorization = 0xe3006fc7;
    *opaque_blend = TRUE;
    return S_OK;
#else
    FIXME("(%p, %p) stub\n", colorization, opaque_blend);

    return E_NOTIMPL;
#endif
}

#ifdef __REACTOS__
static int get_display_frequency(void);
#endif

/**********************************************************************
 *                  DwmFlush              (DWMAPI.@)
 */
HRESULT WINAPI DwmFlush(void)
{
#ifdef __REACTOS__
    /* DwmFlush blocks until the next composition pass, at most one refresh
     * period. Applications pace their vsync threads with it (Firefox ESR 128
     * D3DVsyncSource: NotifyVsync, DwmFlush, repeat): an immediate return
     * turns that thread into a busy loop that floods the refresh driver and
     * the content processes. Wait for the next vblank boundary on the grid
     * DwmGetCompositionTimingInfo reports (qpcVBlank + qpcRefreshPeriod). */
    LARGE_INTEGER frequency, qpc;
    LONGLONG period, next;
    DWORD ms;
    int hz;

    TRACE("()\n");

    /* 0 and 1 mean "hardware default"; never wait a second or spin */
    hz = get_display_frequency();
    if (hz < 2 || hz > 1000)
        hz = 60;

    QueryPerformanceFrequency(&frequency);
    period = frequency.QuadPart / hz;
    if (period <= 0)
        period = 1;

    QueryPerformanceCounter(&qpc);
    next = (qpc.QuadPart / period + 1) * period;
    ms = (DWORD)(((next - qpc.QuadPart) * 1000 + frequency.QuadPart - 1) / frequency.QuadPart);
    Sleep(ms ? ms : 1);

    return S_OK;
#else
    static BOOL once;

    if (!once++) FIXME("() stub\n");

    return S_OK;
#endif
}

/**********************************************************************
 *        DwmInvalidateIconicBitmaps      (DWMAPI.@)
 */
HRESULT WINAPI DwmInvalidateIconicBitmaps(HWND hwnd)
{
    static BOOL once;

    if (!once++) FIXME("(%p) stub\n", hwnd);

    return E_NOTIMPL;
}

/**********************************************************************
 *           DwmSetWindowAttribute         (DWMAPI.@)
 */
#ifdef __REACTOS__
/*
 * DWMWA_NCRENDERING_POLICY (2), measured on Windows 10 22H2: a DWORD, S_OK for any value (also 3), E_INVALIDARG
 * for a size other than 4 or a NULL pointer. DWMNCRP_DISABLED (1) turns the non-client rendering off for the
 * window, DWMNCRP_ENABLED (2) on even for a window without a caption, DWMNCRP_USEWINDOWSTYLE (0) leaves it to
 * the window style; DWMWA_NCRENDERING_ENABLED and the caption button bounds follow it, also for a hidden window.
 * The policy is kept by win32k, set and read with private calls of user32: it is not a window property that a
 * program can reach. What happens when it changes (the frame change and WM_DWMNCRENDERINGCHANGED) is decided by
 * win32k when the window's thread takes the message posted here, see IntDwmNcResolve: Windows too does it a
 * moment after the call has returned.
 */
#define NITRO_NC_POLICY_MASK 3
#define NITRO_NC_POLICY_POSTED_LPARAM 0x4E4D5745 /* DWMNC_POLICY of win32k */

typedef BOOL (WINAPI *PFN_SETNCPOLICY)(HWND, DWORD);
typedef DWORD (WINAPI *PFN_GETNCPOLICY)(HWND);

static ULONG_PTR get_nc_data(HWND hwnd)
{
    static PFN_GETNCPOLICY pfnGet;
    static BOOL once;

    if (!once)
    {
        HMODULE hUser = GetModuleHandleW(L"user32.dll");

        if (hUser)
            pfnGet = (PFN_GETNCPOLICY)GetProcAddress(hUser, "NitroGetWindowNcPolicy");
        once = TRUE;
    }
    return pfnGet ? pfnGet(hwnd) : 0;
}

/* The state of the non-client rendering of a window for the policy in the low bits of data */
static BOOL nc_rendering_enabled(HWND hwnd, ULONG_PTR data)
{
    switch (data & NITRO_NC_POLICY_MASK)
    {
        case 1: return FALSE;
        case 2: return TRUE;
        default: return (GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION;
    }
}

static HRESULT set_ncrendering_policy(HWND hwnd, DWORD policy)
{
    static PFN_SETNCPOLICY pfnSet;
    static BOOL once;

    if (!once)
    {
        HMODULE hUser = GetModuleHandleW(L"user32.dll");

        if (hUser)
            pfnSet = (PFN_SETNCPOLICY)GetProcAddress(hUser, "NitroSetWindowNcPolicy");
        once = TRUE;
    }
    if (pfnSet)
        pfnSet(hwnd, policy == 1 || policy == 2 ? policy : 0);
    PostMessageW(hwnd, WM_DWMNCRENDERINGCHANGED, 0, NITRO_NC_POLICY_POSTED_LPARAM);
    return S_OK;
}

#define NITRO_PROP_CLOAK L"NitroDwmCloaked"

/*
 * Cloaking is not implemented, a cloaked window stays on screen. A program cloaks a window that it shows for the
 * first time and may fill it through GetWindowDC meanwhile. With a compositor the frame is drawn apart from that
 * picture; here the fill goes over the caption and borders, so they are drawn again when the cloak is taken off.
 */
static void repaint_frame_after_cloak(HWND hwnd, BOOL cloak)
{
    RECT window, client;
    HRGN frame, inner;

    if (cloak)
    {
        SetPropW(hwnd, NITRO_PROP_CLOAK, (HANDLE)1);
        return;
    }
    if (!RemovePropW(hwnd, NITRO_PROP_CLOAK))
        return;

    GetWindowRect(hwnd, &window);
    MapWindowPoints(NULL, hwnd, (POINT *)&window, 2);
    GetClientRect(hwnd, &client);
    frame = CreateRectRgnIndirect(&window);
    inner = CreateRectRgnIndirect(&client);
    if (frame && inner && CombineRgn(frame, frame, inner, RGN_DIFF) > NULLREGION)
        RedrawWindow(hwnd, NULL, frame, RDW_INVALIDATE | RDW_FRAME | RDW_ERASENOW | RDW_NOCHILDREN);
    DeleteObject(frame);
    DeleteObject(inner);
}
#endif

HRESULT WINAPI DwmSetWindowAttribute(HWND hwnd, DWORD attributenum, LPCVOID attribute, DWORD size)
{
#ifdef __REACTOS__
    TRACE("(%p, %lx, %p, %lx)\n", hwnd, attributenum, attribute, size);

    if (attributenum == 2 /* DWMWA_NCRENDERING_POLICY */)
    {
        if (!IsWindow(hwnd))
            return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
        if (!attribute || size != sizeof(DWORD))
            return E_INVALIDARG;
        return set_ncrendering_policy(hwnd, *(const DWORD *)attribute);
    }
    /*
     * DWMWA_BORDER_COLOR (34) and DWMWA_CAPTION_COLOR (35), measured on Windows 10 22H2 build 19045: E_INVALIDARG.
     * DWMWA_TEXT_COLOR (36) belongs to the same Windows 11 family and is treated alike, it was not measured.
     * DWMWA_USE_IMMERSIVE_DARK_MODE (20) returns S_OK there and below. Applications fall back to their own
     * caption painting on the failure.
     */
    if (attributenum >= 34 && attributenum <= 36)
        return E_INVALIDARG;
    if (attributenum == 13 /* DWMWA_CLOAK */ && attribute && size == sizeof(BOOL) && IsWindow(hwnd))
        repaint_frame_after_cloak(hwnd, *(const BOOL *)attribute);
#endif
    {
        static BOOL once;

        if (!once++) FIXME("(%p, %lx, %p, %lx) stub\n", hwnd, attributenum, attribute, size);
    }

    return S_OK;
}

/**********************************************************************
 *           DwmGetGraphicsStreamClient         (DWMAPI.@)
 */
HRESULT WINAPI DwmGetGraphicsStreamClient(UINT uIndex, UUID *pClientUuid)
{
    FIXME("(%d, %p) stub\n", uIndex, pClientUuid);

    return E_NOTIMPL;
}

/**********************************************************************
 *           DwmGetTransportAttributes         (DWMAPI.@)
 */
HRESULT WINAPI DwmGetTransportAttributes(BOOL *pfIsRemoting, BOOL *pfIsConnected, DWORD *pDwGeneration)
{
#ifdef __REACTOS__
    /* Windows 10 22H2 in an interactive session: S_OK, not remoting, connected, generation 1 (a session
     * without a desktop answers DWM_E_COMPOSITIONDISABLED) */
    TRACE("(%p, %p, %p)\n", pfIsRemoting, pfIsConnected, pDwGeneration);

    if (!pfIsRemoting || !pfIsConnected || !pDwGeneration)
        return E_INVALIDARG;
    *pfIsRemoting = FALSE;
    *pfIsConnected = TRUE;
    *pDwGeneration = 1;
    return S_OK;
#else
    FIXME("(%p, %p, %p) stub\n", pfIsRemoting, pfIsConnected, pDwGeneration);

    return DWM_E_COMPOSITIONDISABLED;
#endif
}

/**********************************************************************
 *           DwmUnregisterThumbnail         (DWMAPI.@)
 */
HRESULT WINAPI DwmUnregisterThumbnail(HTHUMBNAIL thumbnail)
{
    FIXME("(%p) stub\n", thumbnail);

    return E_NOTIMPL;
}

/**********************************************************************
 *           DwmEnableMMCSS         (DWMAPI.@)
 */
HRESULT WINAPI DwmEnableMMCSS(BOOL enableMMCSS)
{
    FIXME("(%d) stub\n", enableMMCSS);

    return S_OK;
}

/**********************************************************************
 *           DwmGetGraphicsStreamTransformHint         (DWMAPI.@)
 */
HRESULT WINAPI DwmGetGraphicsStreamTransformHint(UINT uIndex, MilMatrix3x2D *pTransform)
{
    FIXME("(%d, %p) stub\n", uIndex, pTransform);

    return E_NOTIMPL;
}

/**********************************************************************
 *           DwmEnableBlurBehindWindow         (DWMAPI.@)
 */
HRESULT WINAPI DwmEnableBlurBehindWindow(HWND hWnd, const DWM_BLURBEHIND *pBlurBuf)
{
#ifdef __REACTOS__
    BOOL composition;

    /* Like DwmExtendFrameIntoClientArea: nothing to blur behind while composition is off */
    if (DwmIsCompositionEnabled(&composition) != S_OK || !composition)
        return DWM_E_COMPOSITIONDISABLED;
#endif
    FIXME("%p %p\n", hWnd, pBlurBuf);

    return E_NOTIMPL;
}

/**********************************************************************
 *           DwmDefWindowProc         (DWMAPI.@)
 */
BOOL WINAPI DwmDefWindowProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam, LRESULT *plResult)
{
#ifdef __REACTOS__
    /*
     * The frame of a window that reaches into the top of its client area (DwmExtendFrameIntoClientArea): the buttons
     * of its caption are the frame's. A program calls this first for the messages of its window, and for the hit test
     * over the buttons takes the answer given here; the mouse messages over them go on to DefWindowProc, whose
     * handling of a hit on a button follows the click.
     */
    if (plResult && hWnd && GetPropW(hWnd, NITRO_PROP_STRIP))
    {
        BOOL composition;

        /* The style is off (it was switched off, or its hooks went): the strip goes, the program draws its caption itself */
        if (DwmIsCompositionEnabled(&composition) != S_OK || !composition)
        {
            drop_glass(hWnd);
            return FALSE;
        }
        switch (Msg)
        {
            case WM_NCHITTEST:
            {
                RECT wnd, close, max, min;
                POINT pt;

                pt.x = (short)LOWORD(lParam);
                pt.y = (short)HIWORD(lParam);
                if (!GetWindowRect(hWnd, &wnd))
                    break;
                GetStripButtons(hWnd, &close, &max, &min);
                OffsetRect(&close, wnd.left, wnd.top);
                OffsetRect(&max, wnd.left, wnd.top);
                OffsetRect(&min, wnd.left, wnd.top);
                if (PtInRect(&close, pt))
                    *plResult = HTCLOSE;
                else if (PtInRect(&max, pt))
                    *plResult = HTMAXBUTTON;
                else if (PtInRect(&min, pt))
                    *plResult = HTMINBUTTON;
                else
                    break;
                return TRUE;
            }
            case WM_WINDOWPOSCHANGED:
            case WM_STYLECHANGED:
            case WM_SETTINGCHANGE:
            case WM_NCACTIVATE:
                RenderStripButtons(hWnd, FALSE);
                break;
            case WM_THEMECHANGED:
                /* Another style: its buttons */
                RenderStripButtons(hWnd, TRUE);
                break;
        }
        return FALSE;
    }
#else
    static int i;

    if (!i++) FIXME("stub\n");
#endif

    return FALSE;
}

#ifdef __REACTOS__
/*
 * DwmGetWindowAttribute. The answers below were measured on Windows 10 22H2 (interactive session, 96 DPI)
 * for attributes 0..40 with buffer sizes 0, 1, 4, 8 and 16, on an overlapped, a maximized, a minimized,
 * a hidden, a layered, a tool, a popup-with-caption, a dialog-modal-frame and a caption-less popup window,
 * and on the shell's windows:
 *   - an invalid or NULL window is E_HANDLE, a NULL buffer E_INVALIDARG;
 *   - NCRENDERING_ENABLED (1), CLOAKED (14), FREEZE_REPRESENTATION (15), PASSIVE_UPDATE_MODE (16) and
 *     USE_IMMERSIVE_DARK_MODE (20) are DWORDs: S_OK with any size from 4 up, E_INVALIDARG below. Every
 *     window answers 0 for the last four; NCRENDERING_ENABLED is 1 for a window with a caption and 0 for
 *     one without (a caption-less popup, the taskbar, the desktop);
 *   - CAPTION_BUTTON_BOUNDS (5) and EXTENDED_FRAME_BOUNDS (9) are RECTs: S_OK with 16 bytes,
 *     HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) with 4 or 8, E_INVALIDARG with 0 or 1;
 *   - every other attribute 0..40 (2, 3, 4, 6, 7, 8, 10, 11, 12, 13, 17..19, 21..40) is E_INVALIDARG.
 * Sizes 2, 3, 5..15 and above 16 were not measured: below 4 is taken as invalid, 4..15 as too small for a
 * RECT, above 16 as enough.
 *
 * CAPTION_BUTTON_BOUNDS is the rectangle of the system caption buttons, in window coordinates. Measured
 * (frame fw = 8 for a sizing frame, 3 for a fixed one, SM_CYCAPTION 23, 96 DPI): top 0, bottom fw + 23 - 1
 * (30 / 25); right = the right edge of EXTENDED_FRAME_BOUNDS (width - 7 with the 7 invisible pixels of a
 * sizing frame, width - 2 for a fixed frame), and width - fw - 1 for a maximized window; left = right - 146
 * for the three buttons of a window with a system menu and a minimize or maximize box, right - 49 for the
 * close button alone (no such box, or a tool window). A window without a caption, and one whose non-client
 * rendering is disabled by DwmSetWindowAttribute(DWMWA_NCRENDERING_POLICY, DWMNCRP_DISABLED), has an all-zero RECT. It is
 * the same for a hidden and for a minimized window (the right edge follows the minimized rectangle).
 *
 * EXTENDED_FRAME_BOUNDS is the window rectangle in screen coordinates without the invisible resize border
 * of Windows 10 and, for a maximized window, without its off-screen overhang (the work area). ReactOS draws
 * no invisible border, so its frame bounds are the window rectangle, except for a maximized window.
 * Not measured here: a window with another DPI than the system's (button width and caption scale with
 * the DPI as on Windows is assumed), WS_EX_CONTEXTHELP's third button, a window without WS_SYSMENU (zero
 * RECT assumed), a window with only WS_DLGFRAME.
 */
#define NITRO_CAPTION_BUTTON_CX 46
#ifndef SM_CXPADDEDBORDER
#define SM_CXPADDEDBORDER 92
#endif

static UINT get_window_dpi(HWND hwnd)
{
    typedef UINT (WINAPI *PFN_GETDPIFORWINDOW)(HWND);
    static PFN_GETDPIFORWINDOW pGetDpiForWindow;
    static BOOL once;
    UINT dpi = 0;

    if (!once)
    {
        HMODULE hUser = GetModuleHandleW(L"user32.dll");
        if (hUser)
            pGetDpiForWindow = (PFN_GETDPIFORWINDOW)GetProcAddress(hUser, "GetDpiForWindow");
        once = TRUE;
    }
    if (pGetDpiForWindow)
        dpi = pGetDpiForWindow(hwnd);
    return dpi ? dpi : 96;
}

static BOOL window_has_caption(HWND hwnd)
{
    return (GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) != 0;
}

static LONG window_frame_width(HWND hwnd)
{
    if (GetWindowLongW(hwnd, GWL_STYLE) & WS_THICKFRAME)
        return GetSystemMetrics(SM_CXSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
    return GetSystemMetrics(SM_CXFIXEDFRAME);
}

static void get_extended_frame_bounds(HWND hwnd, RECT *bounds)
{
    GetWindowRect(hwnd, bounds);
    if (IsZoomed(hwnd) && IsWindowVisible(hwnd) && window_has_caption(hwnd))
    {
        LONG fw = window_frame_width(hwnd);
        InflateRect(bounds, -fw, -fw);
    }
}

static void get_caption_button_bounds(HWND hwnd, RECT *rect)
{
    LONG style = GetWindowLongW(hwnd, GWL_STYLE), ex = GetWindowLongW(hwnd, GWL_EXSTYLE);
    UINT dpi = get_window_dpi(hwnd);
    LONG fw, width, count, right;
    RECT wr, bounds;

    SetRectEmpty(rect);
    if (!(style & WS_CAPTION) || !(style & WS_SYSMENU))
        return;
    /* No non-client rendering, no system buttons: all zero (Windows 10, also for a hidden window) */
    if ((get_nc_data(hwnd) & NITRO_NC_POLICY_MASK) == 1)
        return;

    GetWindowRect(hwnd, &wr);
    get_extended_frame_bounds(hwnd, &bounds);
    fw = window_frame_width(hwnd);
    count = (!(ex & WS_EX_TOOLWINDOW) && (style & (WS_MINIMIZEBOX | WS_MAXIMIZEBOX))) ? 3 : 1;
    width = MulDiv(count * NITRO_CAPTION_BUTTON_CX, dpi, 96) + fw;

    right = bounds.right - wr.left;
    if (IsZoomed(hwnd))
        right--;
    rect->right = right;
    rect->left = right - width;
    rect->top = 0;
    rect->bottom = fw + GetSystemMetrics(SM_CYCAPTION) - 1;
}
#endif

/**********************************************************************
 *           DwmGetWindowAttribute         (DWMAPI.@)
 */
HRESULT WINAPI DwmGetWindowAttribute(HWND hwnd, DWORD attribute, PVOID pv_attribute, DWORD size)
{
#ifdef __REACTOS__
    RECT rect;

    TRACE("(%p %ld %p %ld)\n", hwnd, attribute, pv_attribute, size);

    if (!IsWindow(hwnd))
        return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
    if (!pv_attribute)
        return E_INVALIDARG;

    switch (attribute)
    {
        case 1: /* DWMWA_NCRENDERING_ENABLED */
        case 14: /* DWMWA_CLOAKED */
        case 15: /* DWMWA_FREEZE_REPRESENTATION */
        case 16: /* DWMWA_PASSIVE_UPDATE_MODE */
        case 20: /* DWMWA_USE_IMMERSIVE_DARK_MODE */
            if (size < sizeof(DWORD))
                return E_INVALIDARG;
            *(DWORD *)pv_attribute = (attribute == 1) ? nc_rendering_enabled(hwnd, get_nc_data(hwnd)) : 0;
            return S_OK;

        case 5: /* DWMWA_CAPTION_BUTTON_BOUNDS */
        case 9: /* DWMWA_EXTENDED_FRAME_BOUNDS */
            if (size < sizeof(DWORD))
                return E_INVALIDARG;
            if (size < sizeof(RECT))
                return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
            if (attribute == 5)
                get_caption_button_bounds(hwnd, &rect);
            else
                get_extended_frame_bounds(hwnd, &rect);
            *(RECT *)pv_attribute = rect;
            return S_OK;

        default:
            return E_INVALIDARG;
    }
#else
    FIXME("(%p %ld %p %ld) stub\n", hwnd, attribute, pv_attribute, size);

    return E_NOTIMPL;
#endif
}

/**********************************************************************
 *           DwmRegisterThumbnail         (DWMAPI.@)
 */
HRESULT WINAPI DwmRegisterThumbnail(HWND dest, HWND src, PHTHUMBNAIL thumbnail_id)
{
    FIXME("(%p %p %p) stub\n", dest, src, thumbnail_id);

    return E_NOTIMPL;
}

static int get_display_frequency(void)
{
    DEVMODEW mode;
    BOOL ret;

    memset(&mode, 0, sizeof(mode));
    mode.dmSize = sizeof(mode);
    ret = EnumDisplaySettingsExW(NULL, ENUM_CURRENT_SETTINGS, &mode, 0);
    if (ret && mode.dmFields & DM_DISPLAYFREQUENCY && mode.dmDisplayFrequency)
    {
        return mode.dmDisplayFrequency;
    }
    else
    {
        WARN("Failed to query display frequency, returning a fallback value.\n");
        return 60;
    }
}

/**********************************************************************
 *           DwmGetCompositionTimingInfo         (DWMAPI.@)
 */
HRESULT WINAPI DwmGetCompositionTimingInfo(HWND hwnd, DWM_TIMING_INFO *info)
{
    LARGE_INTEGER performance_frequency, qpc;
    static int i, display_frequency;

    if (!info)
        return E_INVALIDARG;

    if (info->cbSize != sizeof(DWM_TIMING_INFO))
        return MILERR_MISMATCHED_SIZE;

    if(!i++) FIXME("(%p %p)\n", hwnd, info);

    memset(info, 0, info->cbSize);
    info->cbSize = sizeof(DWM_TIMING_INFO);

    display_frequency = get_display_frequency();
    info->rateRefresh.uiNumerator = display_frequency;
    info->rateRefresh.uiDenominator = 1;
    info->rateCompose.uiNumerator = display_frequency;
    info->rateCompose.uiDenominator = 1;

    QueryPerformanceFrequency(&performance_frequency);
    info->qpcRefreshPeriod = performance_frequency.QuadPart / display_frequency;

    QueryPerformanceCounter(&qpc);
    info->qpcVBlank = (qpc.QuadPart / info->qpcRefreshPeriod) * info->qpcRefreshPeriod;

    return S_OK;
}

/**********************************************************************
 *           DwmAttachMilContent         (DWMAPI.@)
 */
HRESULT WINAPI DwmAttachMilContent(HWND hwnd)
{
    FIXME("(%p) stub\n", hwnd);
    return E_NOTIMPL;
}

/**********************************************************************
 *           DwmDetachMilContent         (DWMAPI.@)
 */
HRESULT WINAPI DwmDetachMilContent(HWND hwnd)
{
    FIXME("(%p) stub\n", hwnd);
    return E_NOTIMPL;
}

/**********************************************************************
 *           DwmUpdateThumbnailProperties         (DWMAPI.@)
 */
HRESULT WINAPI DwmUpdateThumbnailProperties(HTHUMBNAIL thumbnail, const DWM_THUMBNAIL_PROPERTIES *props)
{
    FIXME("(%p, %p) stub\n", thumbnail, props);
    return E_NOTIMPL;
}

/**********************************************************************
 *           DwmSetPresentParameters         (DWMAPI.@)
 */
HRESULT WINAPI DwmSetPresentParameters(HWND hwnd, DWM_PRESENT_PARAMETERS *params)
{
    FIXME("(%p %p) stub\n", hwnd, params);
    return S_OK;
};

/**********************************************************************
 *           DwmSetIconicLivePreviewBitmap         (DWMAPI.@)
 */
HRESULT WINAPI DwmSetIconicLivePreviewBitmap(HWND hwnd, HBITMAP hbmp, POINT *pos, DWORD flags)
{
    FIXME("(%p %p %p %lx) stub\n", hwnd, hbmp, pos, flags);
    return S_OK;
};

/**********************************************************************
 *           DwmSetIconicThumbnail         (DWMAPI.@)
 */
HRESULT WINAPI DwmSetIconicThumbnail(HWND hwnd, HBITMAP hbmp, DWORD flags)
{
    FIXME("(%p %p %lx) stub\n", hwnd, hbmp, flags);
    return S_OK;
};

/**********************************************************************
 *           DwmpGetColorizationParameters         (DWMAPI.@)
 */
HRESULT WINAPI DwmpGetColorizationParameters(void *params)
{
    FIXME("(%p) stub\n", params);
    return E_NOTIMPL;
}
