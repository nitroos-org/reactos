/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/frontends/gui/conwnd.c
 * PURPOSE:         GUI Console Window Class
 * PROGRAMMERS:     Gé van Geldorp
 *                  Johannes Anderwald
 *                  Jeffrey Morlan
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 *                  Katayama Hirofumi MZ (katayama.hirofumi.mz@gmail.com)
 */

/* INCLUDES *******************************************************************/

#include <consrv.h>
#include <intrin.h>
#include <windowsx.h>
#include <shellapi.h>

#define NDEBUG
#include <debug.h>

#include "concfg/font.h"
#include "guiterm.h"
#include "cliptext.h"
#include "resource.h"

/* GLOBALS ********************************************************************/

// #define PM_CREATE_CONSOLE       (WM_APP + 1)
// #define PM_DESTROY_CONSOLE      (WM_APP + 2)

// See guiterm.c
#define CONGUI_MIN_WIDTH      10
#define CONGUI_MIN_HEIGHT     10
#define CONGUI_BLINK_TIMER    1

#define CURSOR_BLINK_TIME 500


/**************************************************************\
\** Define the Console Leader Process for the console window **/
#define GWLP_CONWND_ALLOC      (2 * sizeof(LONG_PTR))
#define GWLP_CONSOLE_LEADER_PID 0
#define GWLP_CONSOLE_LEADER_TID 4

/**************************************************************/

HICON   ghDefaultIcon = NULL;
HICON   ghDefaultIconSm = NULL;
HCURSOR ghDefaultCursor = NULL;

typedef struct _GUICONSOLE_MENUITEM
{
    UINT uID;
    const struct _GUICONSOLE_MENUITEM *SubMenu;
    WORD wCmdID;
} GUICONSOLE_MENUITEM, *PGUICONSOLE_MENUITEM;

static const GUICONSOLE_MENUITEM GuiConsoleEditMenuItems[] =
{
    { IDS_MARK,         NULL, ID_SYSTEM_EDIT_MARK       },
    { IDS_COPY,         NULL, ID_SYSTEM_EDIT_COPY       },
    { IDS_PASTE,        NULL, ID_SYSTEM_EDIT_PASTE      },
    { IDS_SELECTALL,    NULL, ID_SYSTEM_EDIT_SELECTALL  },
    { IDS_SCROLL,       NULL, ID_SYSTEM_EDIT_SCROLL     },
    { IDS_FIND,         NULL, ID_SYSTEM_EDIT_FIND       },

    { 0, NULL, 0 } /* End of list */
};

static const GUICONSOLE_MENUITEM GuiConsoleMainMenuItems[] =
{
    { IDS_EDIT,         GuiConsoleEditMenuItems, 0 },
    { IDS_DEFAULTS,     NULL, ID_SYSTEM_DEFAULTS   },
    { IDS_PROPERTIES,   NULL, ID_SYSTEM_PROPERTIES },

    { 0, NULL, 0 } /* End of list */
};

/*
 * Default 16-color palette for foreground and background
 * (corresponding flags in comments).
 */
const COLORREF s_Colors[16] =
{
    RGB(0, 0, 0),       // (Black)
    RGB(0, 0, 128),     // BLUE
    RGB(0, 128, 0),     // GREEN
    RGB(0, 128, 128),   // BLUE  | GREEN
    RGB(128, 0, 0),     // RED
    RGB(128, 0, 128),   // BLUE  | RED
    RGB(128, 128, 0),   // GREEN | RED
    RGB(192, 192, 192), // BLUE  | GREEN | RED

    RGB(128, 128, 128), // (Grey)  INTENSITY
    RGB(0, 0, 255),     // BLUE  | INTENSITY
    RGB(0, 255, 0),     // GREEN | INTENSITY
    RGB(0, 255, 255),   // BLUE  | GREEN | INTENSITY
    RGB(255, 0, 0),     // RED   | INTENSITY
    RGB(255, 0, 255),   // BLUE  | RED   | INTENSITY
    RGB(255, 255, 0),   // GREEN | RED   | INTENSITY
    RGB(255, 255, 255)  // BLUE  | GREEN | RED | INTENSITY
};

/* FUNCTIONS ******************************************************************/

static LRESULT CALLBACK
ConWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

BOOLEAN
RegisterConWndClass(IN HINSTANCE hInstance)
{
    WNDCLASSEXW WndClass;
    ATOM WndClassAtom;

    ghDefaultIcon   = LoadImageW(hInstance,
                                 MAKEINTRESOURCEW(IDI_TERMINAL),
                                 IMAGE_ICON,
                                 GetSystemMetrics(SM_CXICON),
                                 GetSystemMetrics(SM_CYICON),
                                 LR_SHARED);
    ghDefaultIconSm = LoadImageW(hInstance,
                                 MAKEINTRESOURCEW(IDI_TERMINAL),
                                 IMAGE_ICON,
                                 GetSystemMetrics(SM_CXSMICON),
                                 GetSystemMetrics(SM_CYSMICON),
                                 LR_SHARED);
    ghDefaultCursor = LoadCursorW(NULL, IDC_ARROW);

    WndClass.cbSize = sizeof(WNDCLASSEXW);
    WndClass.lpszClassName = GUI_CONWND_CLASS;
    WndClass.lpfnWndProc = ConWndProc;
    WndClass.style = CS_DBLCLKS /* | CS_HREDRAW | CS_VREDRAW */;
    WndClass.hInstance = hInstance;
    WndClass.hIcon = ghDefaultIcon;
    WndClass.hIconSm = ghDefaultIconSm;
    WndClass.hCursor = ghDefaultCursor;
    WndClass.hbrBackground = NULL;
    WndClass.lpszMenuName = NULL;
    WndClass.cbClsExtra = 0;
    WndClass.cbWndExtra = GWLP_CONWND_ALLOC;

    WndClassAtom = RegisterClassExW(&WndClass);
    if (WndClassAtom == 0)
    {
        DPRINT1("Failed to register GUI console class\n");
    }
    else
    {
        NtUserConsoleControl(GuiConsoleWndClassAtom, &WndClassAtom, sizeof(ATOM));
    }

    return (WndClassAtom != 0);
}

BOOLEAN
UnRegisterConWndClass(HINSTANCE hInstance)
{
    return !!UnregisterClassW(GUI_CONWND_CLASS, hInstance);
}

static VOID
AppendMenuItems(HMENU hMenu,
                const GUICONSOLE_MENUITEM *Items)
{
    UINT i = 0;
    WCHAR szMenuString[255];
    HMENU hSubMenu;

    do
    {
        if (Items[i].uID != (UINT)-1)
        {
            if (LoadStringW(ConSrvDllInstance,
                            Items[i].uID,
                            szMenuString,
                            ARRAYSIZE(szMenuString)) > 0)
            {
                if (Items[i].SubMenu != NULL)
                {
                    hSubMenu = CreatePopupMenu();
                    if (hSubMenu != NULL)
                    {
                        AppendMenuItems(hSubMenu, Items[i].SubMenu);

                        if (!AppendMenuW(hMenu,
                                         MF_STRING | MF_POPUP,
                                         (UINT_PTR)hSubMenu,
                                         szMenuString))
                        {
                            DestroyMenu(hSubMenu);
                        }
                    }
                }
                else
                {
                    AppendMenuW(hMenu,
                                MF_STRING,
                                Items[i].wCmdID,
                                szMenuString);
                }
            }
        }
        else
        {
            AppendMenuW(hMenu,
                        MF_SEPARATOR,
                        0,
                        NULL);
        }
        i++;
    } while (!(Items[i].uID == 0 && Items[i].SubMenu == NULL && Items[i].wCmdID == 0));
}

//static
VOID
CreateSysMenu(HWND hWnd)
{
    MENUITEMINFOW mii;
    HMENU hMenu;
    PWCHAR ptrTab;
    WCHAR szMenuStringBack[255];

    hMenu = GetSystemMenu(hWnd, FALSE);
    if (hMenu == NULL)
        return;

    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_STRING;
    mii.dwTypeData = szMenuStringBack;
    mii.cch = ARRAYSIZE(szMenuStringBack);

    GetMenuItemInfoW(hMenu, SC_CLOSE, FALSE, &mii);

    ptrTab = wcschr(szMenuStringBack, L'\t');
    if (ptrTab)
    {
        *ptrTab = L'\0';
        mii.cch = (UINT)wcslen(szMenuStringBack);

        SetMenuItemInfoW(hMenu, SC_CLOSE, FALSE, &mii);
    }

    AppendMenuItems(hMenu, GuiConsoleMainMenuItems);
    DrawMenuBar(hWnd);
}

static VOID
SendMenuEvent(PCONSRV_CONSOLE Console, UINT CmdId)
{
    INPUT_RECORD er;

    DPRINT("Menu item ID: %d\n", CmdId);

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) return;

    /* Send a menu event */
    er.EventType = MENU_EVENT;
    er.Event.MenuEvent.dwCommandId = CmdId;
    ConioProcessInputEvent(Console, &er);

    LeaveCriticalSection(&Console->Lock);
}

static VOID
CopySelection(PGUI_CONSOLE_DATA GuiData, PCONSOLE_SCREEN_BUFFER Buffer,
              PUINT Format, PHANDLE Data);
static VOID
PutClipboard(PGUI_CONSOLE_DATA GuiData, UINT Format, HANDLE Data);
static VOID
PasteFromClipboard(PGUI_CONSOLE_DATA GuiData);
static VOID
UpdateSelection(PGUI_CONSOLE_DATA GuiData,
                PCOORD SelectionAnchor OPTIONAL,
                PCOORD coord);

/*
 * A change of the width of the screen buffer re-wraps its text, so the cells of a selection are not where they were:
 * the selection is cleared (as on Windows 10, and not given back when the width comes back). A change of the height
 * alone keeps it. The console must be locked.
 */
static VOID
ClearSelectionOnWidthChange(PGUI_CONSOLE_DATA GuiData)
{
    PCONSOLE_SCREEN_BUFFER Buff = GuiData->ActiveBuffer;

    if (!Buff || GetType(Buff) != TEXTMODE_BUFFER) return;
    if (GuiData->SelectionBufferWidth != 0 && GuiData->SelectionBufferWidth != Buff->ScreenBufferSize.X &&
        GuiData->Selection.dwFlags != CONSOLE_NO_SELECTION)
    {
        UpdateSelection(GuiData, NULL, NULL);
    }
    GuiData->SelectionBufferWidth = Buff->ScreenBufferSize.X;
}

/* The console must be locked */
static VOID
Mark(PGUI_CONSOLE_DATA GuiData, PCONSOLE_SCREEN_BUFFER ActiveBuffer)
{
    /* Clear the old selection */
    GuiData->Selection.dwFlags = CONSOLE_NO_SELECTION;

    /* Restart a new selection */
    GuiData->dwSelectionCursor = ActiveBuffer->ViewOrigin;
    UpdateSelection(GuiData,
                    &GuiData->dwSelectionCursor,
                    &GuiData->dwSelectionCursor);
}

/* The console must be locked */
static VOID
SelectAll(PGUI_CONSOLE_DATA GuiData, PCONSOLE_SCREEN_BUFFER ActiveBuffer)
{
    COORD SelectionAnchor;

    /* Clear the old selection */
    GuiData->Selection.dwFlags = CONSOLE_NO_SELECTION;

    /*
     * The selection area extends to the whole screen buffer's width.
     */
    SelectionAnchor.X = SelectionAnchor.Y = 0;
    GuiData->dwSelectionCursor.X = ActiveBuffer->ScreenBufferSize.X - 1;

    /*
     * Determine whether the selection must extend to just some part
     * (for text-mode screen buffers) or to all of the screen buffer's
     * height (for graphics ones).
     */
    if (GetType(ActiveBuffer) == TEXTMODE_BUFFER)
    {
        /*
         * We select all the characters from the first line
         * to the line where the cursor is positioned.
         */
        GuiData->dwSelectionCursor.Y = ActiveBuffer->CursorPosition.Y;
    }
    else /* if (GetType(ActiveBuffer) == GRAPHICS_BUFFER) */
    {
        /*
         * We select all the screen buffer area.
         */
        GuiData->dwSelectionCursor.Y = ActiveBuffer->ScreenBufferSize.Y - 1;
    }

    /* Restart a new selection */
    GuiData->Selection.dwFlags |= CONSOLE_MOUSE_SELECTION;
    UpdateSelection(GuiData, &SelectionAnchor, &GuiData->dwSelectionCursor);
}

static LRESULT
OnCommand(PGUI_CONSOLE_DATA GuiData, WPARAM wParam, LPARAM lParam)
{
    LRESULT Ret = TRUE;
    PCONSRV_CONSOLE Console = GuiData->Console;

    /*
     * In case the selected menu item belongs to the user-reserved menu id range,
     * send to him a menu event and return directly. The user must handle those
     * reserved menu commands...
     */
    if (GuiData->CmdIdLow <= (UINT)wParam && (UINT)wParam <= GuiData->CmdIdHigh)
    {
        SendMenuEvent(Console, (UINT)wParam);
        goto Quit;
    }

    /* ... otherwise, perform actions. */
    switch (wParam)
    {
        /* The screen buffer is used only with the console locked, the clipboard only without */
        case ID_SYSTEM_EDIT_MARK:
        case ID_SYSTEM_EDIT_SELECTALL:
        case ID_SYSTEM_EDIT_COPY:
        {
            UINT Format = 0;
            HANDLE Data = NULL;

            if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) break;
            if (GuiData->ActiveBuffer)
            {
                if (wParam == ID_SYSTEM_EDIT_MARK)
                    Mark(GuiData, GuiData->ActiveBuffer);
                else if (wParam == ID_SYSTEM_EDIT_SELECTALL)
                    SelectAll(GuiData, GuiData->ActiveBuffer);
                else
                    CopySelection(GuiData, GuiData->ActiveBuffer, &Format, &Data);
            }
            LeaveCriticalSection(&Console->Lock);

            PutClipboard(GuiData, Format, Data);
            break;
        }

        case ID_SYSTEM_EDIT_PASTE:
            PasteFromClipboard(GuiData);
            break;

        case ID_SYSTEM_EDIT_SCROLL:
            DPRINT1("Scrolling is not handled yet\n");
            break;

        case ID_SYSTEM_EDIT_FIND:
            DPRINT1("Finding is not handled yet\n");
            break;

        case ID_SYSTEM_DEFAULTS:
            GuiConsoleShowConsoleProperties(GuiData, TRUE);
            break;

        case ID_SYSTEM_PROPERTIES:
            GuiConsoleShowConsoleProperties(GuiData, FALSE);
            break;

        default:
            Ret = FALSE;
            break;
    }

Quit:
    if (!Ret)
        Ret = DefWindowProcW(GuiData->hWindow, WM_SYSCOMMAND, wParam, lParam);

    return Ret;
}

static PGUI_CONSOLE_DATA
GuiGetGuiData(HWND hWnd)
{
    /* This function ensures that the console pointer is not NULL */
    PGUI_CONSOLE_DATA GuiData = (PGUI_CONSOLE_DATA)GetWindowLongPtrW(hWnd, GWLP_USERDATA);
    return ( ((GuiData == NULL) || (GuiData->hWindow == hWnd && GuiData->Console != NULL)) ? GuiData : NULL );
}

HBITMAP
CreateFrameBufferBitmap(HDC hDC, int width, int height);

/* What the window needs to know of the active buffer, copied under the console lock */
typedef struct _CONWND_GEOMETRY
{
    UINT WidthUnit, HeightUnit;
    COORD ScreenBufferSize, ViewSize, ViewOrigin;
} CONWND_GEOMETRY, *PCONWND_GEOMETRY;

static VOID
GetConWndGeometry(PGUI_CONSOLE_DATA GuiData, PCONSOLE_SCREEN_BUFFER Buff, PCONWND_GEOMETRY Geo)
{
    GetScreenBufferSizeUnits(Buff, GuiData, &Geo->WidthUnit, &Geo->HeightUnit);
    Geo->ScreenBufferSize = Buff->ScreenBufferSize;
    Geo->ViewSize   = Buff->ViewSize;
    Geo->ViewOrigin = Buff->ViewOrigin;
}

static VOID
ResizeConWnd(PGUI_CONSOLE_DATA GuiData, PCONWND_GEOMETRY Geo)
{
    SCROLLINFO sInfo;

    DWORD Width, Height;

    /* The width in characters the console set the window to; a size message narrower than this is the user's (see OnSize) */
    if (!GuiData->GuiInfo.FullScreen)
        GuiData->WindowViewWidth = Geo->ViewSize.X;

    /* A full screen window has no frame and no caption */
    Width  = Geo->ViewSize.X * Geo->WidthUnit;
    Height = Geo->ViewSize.Y * Geo->HeightUnit;
    if (!GuiData->GuiInfo.FullScreen)
    {
        Width  += 2 * (GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXEDGE));
        Height += 2 * (GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CYEDGE)) + GetSystemMetrics(SM_CYCAPTION);
    }

    /* Set scrollbar sizes */
    sInfo.cbSize = sizeof(sInfo);
    sInfo.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    sInfo.nMin = 0;
    if (Geo->ScreenBufferSize.Y > Geo->ViewSize.Y)
    {
        sInfo.nMax  = Geo->ScreenBufferSize.Y - 1;
        sInfo.nPage = Geo->ViewSize.Y;
        sInfo.nPos  = Geo->ViewOrigin.Y;
        SetScrollInfo(GuiData->hWindow, SB_VERT, &sInfo, TRUE);
        Width += GetSystemMetrics(SM_CXVSCROLL);
        ShowScrollBar(GuiData->hWindow, SB_VERT, TRUE);
    }
    else
    {
        ShowScrollBar(GuiData->hWindow, SB_VERT, FALSE);
    }

    if (Geo->ScreenBufferSize.X > Geo->ViewSize.X)
    {
        sInfo.nMax  = Geo->ScreenBufferSize.X - 1;
        sInfo.nPage = Geo->ViewSize.X;
        sInfo.nPos  = Geo->ViewOrigin.X;
        SetScrollInfo(GuiData->hWindow, SB_HORZ, &sInfo, TRUE);
        Height += GetSystemMetrics(SM_CYHSCROLL);
        ShowScrollBar(GuiData->hWindow, SB_HORZ, TRUE);
    }
    else
    {
        ShowScrollBar(GuiData->hWindow, SB_HORZ, FALSE);
    }

    /* Resize the window; full screen: in the middle of the screen, on the black backdrop (see fullscreen.c) */
    if (GuiData->GuiInfo.FullScreen)
    {
        int X = (GetSystemMetrics(SM_CXSCREEN) - (int)Width) / 2;
        int Y = (GetSystemMetrics(SM_CYSCREEN) - (int)Height) / 2;

        SetWindowPos(GuiData->hWindow, NULL, max(X, 0), max(Y, 0), Width, Height,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    }
    else
    {
        SetWindowPos(GuiData->hWindow, NULL, 0, 0, Width, Height,
                     SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    }
    // NOTE: The SWP_NOCOPYBITS flag can be replaced by a subsequent call
    // to: InvalidateRect(GuiData->hWindow, NULL, TRUE);
}

/*
 * The framebuffer covers the view (and one more cell for a partial one), not the whole
 * screen buffer: the default 120x9001 buffer would be a 540 MB bitmap committed in CSRSS
 * for every console window. Painting composes only the part of the view that is dirty
 * (see GuiPaintTextModeBuffer), at view coordinates. Window thread only.
 */
static VOID
GuiSetFrameSize(PGUI_CONSOLE_DATA GuiData, HDC hDC, PCONWND_GEOMETRY Geo)
{
    int Width  = (int)(Geo->ViewSize.X + 1) * (int)Geo->WidthUnit;
    int Height = (int)(Geo->ViewSize.Y + 1) * (int)Geo->HeightUnit;
    HBITMAP hnew, hold;

    if (GuiData->hBitmap && GuiData->FrameWidth == Width && GuiData->FrameHeight == Height)
        return;

    hnew = CreateFrameBufferBitmap(hDC, Width, Height);
    if (!hnew) return;
    hold = SelectObject(GuiData->hMemDC, hnew);
    if (GuiData->hBitmap)
    {
        if (hold == GuiData->hBitmap) DeleteObject(GuiData->hBitmap);
    }
    GuiData->hBitmap = hnew;
    GuiData->FrameWidth  = Width;
    GuiData->FrameHeight = Height;
}

/* Rebuild the framebuffer for the active buffer and resize the window to it. Window thread only. */
static VOID
GuiResizeFrame(PGUI_CONSOLE_DATA GuiData)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    CONWND_GEOMETRY Geo;
    HDC hDC;

    /* Do nothing if the window is hidden */
    if (!GuiData->IsWindowVisible) return;

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) return;
    if (!GuiData->ActiveBuffer)
    {
        LeaveCriticalSection(&Console->Lock);
        return;
    }
    GetConWndGeometry(GuiData, GuiData->ActiveBuffer, &Geo);
    LeaveCriticalSection(&Console->Lock);

    /* Recreate the framebuffer */
    hDC = GetDC(GuiData->hWindow);
    GuiSetFrameSize(GuiData, hDC, &Geo);
    ReleaseDC(GuiData->hWindow, hDC);

    /* Resize the window to the user's values */
    GuiData->WindowSizeLock = TRUE;
    ResizeConWnd(GuiData, &Geo);
    GuiData->WindowSizeLock = FALSE;
}


VOID
DeleteFonts(PGUI_CONSOLE_DATA GuiData)
{
    ULONG i;
    for (i = 0; i < ARRAYSIZE(GuiData->Font); ++i)
    {
        if (GuiData->Font[i] != NULL) DeleteObject(GuiData->Font[i]);
        GuiData->Font[i] = NULL;
    }
}

static HFONT
CreateDerivedFont(HFONT OrgFont,
                  // COORD   FontSize,
                  ULONG   FontWeight,
                  // BOOLEAN bItalic,
                  BOOLEAN bUnderline,
                  BOOLEAN bStrikeOut)
{
    LOGFONTW lf;

    /* Initialize the LOGFONT structure */
    RtlZeroMemory(&lf, sizeof(lf));

    /* Retrieve the details of the current font */
    if (GetObjectW(OrgFont, sizeof(lf), &lf) == 0)
        return NULL;

    /* Change the font attributes */
    // lf.lfHeight = FontSize.Y;
    // lf.lfWidth  = FontSize.X;
    lf.lfWeight = FontWeight;
    // lf.lfItalic = bItalic;
    lf.lfUnderline = bUnderline;
    lf.lfStrikeOut = bStrikeOut;

    /* Build a new font */
    return CreateFontIndirectW(&lf);
}

static INT
GetScreenDpi(VOID)
{
    HDC hDC = GetDC(NULL);
    INT Dpi = hDC ? GetDeviceCaps(hDC, LOGPIXELSY) : 0;

    if (hDC) ReleaseDC(NULL, hDC);
    return Dpi > 0 ? Dpi : USER_DEFAULT_SCREEN_DPI;
}

/* A font size from one DPI to another, within what a COORD can hold */
static SHORT
ScaleFontSize(
    _In_ INT Size,
    _In_ INT ToDpi,
    _In_ INT FromDpi)
{
    return (SHORT)max(-MAXSHORT, min(MAXSHORT, MulDiv(Size, ToDpi, FromDpi)));
}

BOOL
InitFonts(
    _Inout_ PGUI_CONSOLE_DATA GuiData,
    _In_reads_or_z_(LF_FACESIZE)
         PCWSTR FaceName,
    _In_ ULONG FontWeight,
    _In_ ULONG FontFamily,
    _In_ COORD FontSize,
    _In_opt_ UINT CodePage,
    _In_ BOOL UseDefaultFallback)
{
    HDC hDC;
    HFONT hFont;
    FONT_DATA FontData;
    HFONT hOldFont;
    TEXTMETRICW tm;
    UINT OldCharWidth  = GuiData->CharWidth;
    UINT OldCharHeight = GuiData->CharHeight;
    COORD OldFontSize  = GuiData->GuiInfo.FontSize;
    COORD DrawnSize;
    WCHAR NewFaceName[LF_FACESIZE];
    INT Dpi;

    /* Default to current code page if none has been provided */
    if (!CodePage)
        CodePage = GuiData->Console->OutputCodePage;

    /*
     * Initialize a new NORMAL font.
     */

    /* Copy the requested face name into the local buffer.
     * It will be modified in output by CreateConsoleFontEx()
     * to hold a possible fallback font face name. */
    StringCchCopyNW(NewFaceName, ARRAYSIZE(NewFaceName),
                    FaceName, LF_FACESIZE);

    /* NOTE: FontSize is always in cell height/width units (pixels at 96 DPI). Only the
     * font that is drawn with follows the DPI of the screen: programs and the stored
     * settings of the console see the size for 96 DPI, whatever the DPI is. */
    Dpi = GetScreenDpi();
    DrawnSize.X = ScaleFontSize(FontSize.X, Dpi, USER_DEFAULT_SCREEN_DPI);
    DrawnSize.Y = ScaleFontSize(FontSize.Y, Dpi, USER_DEFAULT_SCREEN_DPI);
    hFont = CreateConsoleFontEx(DrawnSize.Y,
                                DrawnSize.X,
                                NewFaceName,
                                FontWeight,
                                FontFamily,
                                CodePage,
                                UseDefaultFallback,
                                &FontData);
    if (!hFont)
    {
        DPRINT1("InitFonts: CreateConsoleFontEx('%S') failed\n", NewFaceName);
        return FALSE;
    }

    /* Retrieve its character cell size */
    hDC = GetDC(GuiData->hWindow);
    if (!GetFontCellSize(hDC, hFont, &GuiData->CharHeight, &GuiData->CharWidth))
    {
        DPRINT1("InitFonts: GetFontCellSize failed\n");
        ReleaseDC(GuiData->hWindow, hDC);
        DeleteObject(hFont);
        return FALSE;
    }

    /* The font is reported with the family it has, whatever was asked for */
    GuiData->FontFamily = FontData.Family;
    hOldFont = SelectObject(hDC, hFont);
    if (hOldFont)
    {
        if (GetTextMetricsW(hDC, &tm))
            GuiData->FontFamily = tm.tmPitchAndFamily;
        SelectObject(hDC, hOldFont);
    }
    ReleaseDC(GuiData->hWindow, hDC);

    /*
     * Initialization succeeded.
     */
    // Delete all the old fonts first.
    DeleteFonts(GuiData);
    GuiData->Font[FONT_NORMAL] = hFont;

    /*
     * Now build the optional fonts (bold, underlined, mixed).
     * Do not error in case they fail to be created.
     */
    GuiData->Font[FONT_BOLD] =
        CreateDerivedFont(GuiData->Font[FONT_NORMAL],
                          max(FW_BOLD, FontData.Weight),
                          FALSE,
                          FALSE);
    GuiData->Font[FONT_UNDERLINE] =
        CreateDerivedFont(GuiData->Font[FONT_NORMAL],
                          FontData.Weight,
                          TRUE,
                          FALSE);
    GuiData->Font[FONT_BOLD | FONT_UNDERLINE] =
        CreateDerivedFont(GuiData->Font[FONT_NORMAL],
                          max(FW_BOLD, FontData.Weight),
                          TRUE,
                          FALSE);

    /*
     * Save the new font characteristics.
     */
    StringCchCopyNW(GuiData->GuiInfo.FaceName,
                    ARRAYSIZE(GuiData->GuiInfo.FaceName),
                    NewFaceName, ARRAYSIZE(NewFaceName));
    GuiData->GuiInfo.FontWeight = FontData.Weight;
    GuiData->GuiInfo.FontFamily = FontData.Family;
    GuiData->FontDpi = Dpi;

    /* A font that replaces the one asked for can have a size of its own. The size asked
     * for is kept as it is otherwise: scaling it back could change it by a pixel. */
    if (FontData.Size.X != DrawnSize.X)
        FontSize.X = ScaleFontSize(FontData.Size.X, USER_DEFAULT_SCREEN_DPI, Dpi);
    if (FontData.Size.Y != DrawnSize.Y)
        FontSize.Y = ScaleFontSize(FontData.Size.Y, USER_DEFAULT_SCREEN_DPI, Dpi);
    GuiData->GuiInfo.FontSize = FontSize;

    /* Resize the terminal, in case the new font has a different size */
    if ((OldCharWidth  != GuiData->CharWidth)  ||
        (OldCharHeight != GuiData->CharHeight) ||
        (OldFontSize.X != FontSize.X ||
         OldFontSize.Y != FontSize.Y))
    {
        TermResizeTerminal(GuiData->Console);
    }

    return TRUE;
}


static BOOL
OnNcCreate(HWND hWnd, LPCREATESTRUCTW Create)
{
    PGUI_CONSOLE_DATA GuiData = (PGUI_CONSOLE_DATA)Create->lpCreateParams;
    PCONSRV_CONSOLE Console;

    if (GuiData == NULL)
    {
        DPRINT1("GuiConsoleNcCreate: No GUI data\n");
        return FALSE;
    }

    Console = GuiData->Console;

    GuiData->hWindow = hWnd;

    /* The ids of the leader are in the window before the creator of the console is told that it exists */
    GuiSetWindowLeader(hWnd, &GuiData->InitialLeader);

    GuiData->hSysMenu = GetSystemMenu(hWnd, FALSE);
    GuiData->IsWindowActive = FALSE;

    /* Initialize the fonts */
    if (!InitFonts(GuiData,
                   GuiData->GuiInfo.FaceName,
                   GuiData->GuiInfo.FontWeight,
                   GuiData->GuiInfo.FontFamily,
                   GuiData->GuiInfo.FontSize,
                   0, FALSE))
    {
        /* Reset only the output code page if we don't have a suitable
         * font for it, possibly falling back to "United States (OEM)". */
        UINT AltCodePage = GetOEMCP();

        if (AltCodePage == Console->OutputCodePage)
            AltCodePage = CP_USA;

        DPRINT1("Could not initialize font '%S' for code page %d - Resetting CP to %d\n",
                GuiData->GuiInfo.FaceName, Console->OutputCodePage, AltCodePage);

        CON_SET_OUTPUT_CP(Console, AltCodePage);

        /* We will use a fallback font if we cannot find
         * anything for this replacement code page. */
        if (!InitFonts(GuiData,
                       GuiData->GuiInfo.FaceName,
                       GuiData->GuiInfo.FontWeight,
                       GuiData->GuiInfo.FontFamily,
                       GuiData->GuiInfo.FontSize,
                       0, TRUE))
        {
            DPRINT1("Failed to initialize font '%S' for code page %d\n",
                    GuiData->GuiInfo.FaceName, Console->OutputCodePage);

            DPRINT1("GuiConsoleNcCreate: InitFonts failed\n");
            GuiData->hWindow = NULL;
            GuiData->InitEventSet = TRUE;
            NtSetEvent(GuiData->hGuiInitEvent, NULL);
            return FALSE;
        }
    }

    /* Initialize the terminal framebuffer */
    GuiData->hMemDC  = CreateCompatibleDC(NULL);
    GuiData->hBitmap = NULL;
    GuiData->hSysPalette = NULL; /* Original system palette */

    /* Update the icons of the window */
    if (GuiData->hIcon != ghDefaultIcon)
    {
        DefWindowProcW(GuiData->hWindow, WM_SETICON, ICON_BIG  , (LPARAM)GuiData->hIcon  );
        DefWindowProcW(GuiData->hWindow, WM_SETICON, ICON_SMALL, (LPARAM)GuiData->hIconSm);
    }

    // FIXME: Keep these instructions here ? ///////////////////////////////////
    Console->ActiveBuffer->CursorBlinkOn = TRUE;
    Console->ActiveBuffer->ForceCursorOff = FALSE;
    ////////////////////////////////////////////////////////////////////////////

    SetWindowLongPtrW(GuiData->hWindow, GWLP_USERDATA, (DWORD_PTR)GuiData);

    if (GuiData->IsWindowVisible)
    {
        SetTimer(GuiData->hWindow, CONGUI_BLINK_TIMER, CURSOR_BLINK_TIME, NULL);
        GuiData->BlinkRestartTick = GetTickCount();
    }

    // FIXME: HACK: Potential HACK for CORE-8129; see revision 63595.
    //CreateSysMenu(GuiData->hWindow);

    DPRINT("OnNcCreate - setting start event\n");
    GuiData->InitEventSet = TRUE;
    NtSetEvent(GuiData->hGuiInitEvent, NULL);

    /* We accept dropped files */
    DragAcceptFiles(GuiData->hWindow, TRUE);

    return (BOOL)DefWindowProcW(GuiData->hWindow, WM_NCCREATE, 0, (LPARAM)Create);
}

static VOID
OnActivate(PGUI_CONSOLE_DATA GuiData, WPARAM wParam)
{
    WORD ActivationState = LOWORD(wParam);

    DPRINT("WM_ACTIVATE - ActivationState = %d\n", ActivationState);

    GuiData->IsWindowActive = (ActivationState != WA_INACTIVE);

    if ( ActivationState == WA_ACTIVE ||
         ActivationState == WA_CLICKACTIVE )
    {
        if (GuiData->GuiInfo.FullScreen)
        {
            EnterFullScreen(GuiData);
            // // PostMessageW(GuiData->hWindow, WM_SYSCOMMAND, SC_RESTORE, 0);
            // SendMessageW(GuiData->hWindow, WM_SYSCOMMAND, SC_RESTORE, 0);
        }
    }
    else // if (ActivationState == WA_INACTIVE)
    {
        if (GuiData->GuiInfo.FullScreen)
        {
            SendMessageW(GuiData->hWindow, WM_SYSCOMMAND, SC_MINIMIZE, 0);
            LeaveFullScreen(GuiData);
            // // PostMessageW(GuiData->hWindow, WM_SYSCOMMAND, SC_MINIMIZE, 0);
            // SendMessageW(GuiData->hWindow, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        }
    }

    /*
     * Ignore the next mouse event when we are going to be enabled again via
     * the mouse, in order to prevent, e.g. when we are in Edit mode, erroneous
     * mouse actions from the user that could spoil text selection or copy/pastes.
     */
    if (ActivationState == WA_CLICKACTIVE)
        GuiData->IgnoreNextMouseEvent = TRUE;
}

static VOID
OnFocus(PGUI_CONSOLE_DATA GuiData, BOOL SetFocus)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    INPUT_RECORD er;

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) return;

    /* Set console focus state */
    Console->HasFocus = SetFocus;

    /*
     * Set the priority of the processes of this console
     * in accordance with the console focus state.
     */
    ConSrvSetConsoleProcessFocus(Console, SetFocus);

    /* Send a focus event */
    er.EventType = FOCUS_EVENT;
    er.Event.FocusEvent.bSetFocus = SetFocus;
    ConioProcessInputEvent(Console, &er);

    LeaveCriticalSection(&Console->Lock);

    if (SetFocus)
        DPRINT("TODO: Create console caret\n");
    else
        DPRINT("TODO: Destroy console caret\n");
}

VOID
GetSelectionBeginEnd(PCOORD Begin, PCOORD End,
                     PCOORD SelectionAnchor,
                     PSMALL_RECT SmallRect)
{
    if (Begin == NULL || End == NULL) return;

    *Begin = *SelectionAnchor;
    End->X = (SelectionAnchor->X == SmallRect->Left) ? SmallRect->Right
              /* Case X != Left, must be == Right */ : SmallRect->Left;
    End->Y = (SelectionAnchor->Y == SmallRect->Top ) ? SmallRect->Bottom
              /* Case Y != Top, must be == Bottom */ : SmallRect->Top;

    /* Exchange Begin / End if Begin > End lexicographically */
    if (Begin->Y > End->Y || (Begin->Y == End->Y && Begin->X > End->X))
    {
        End->X = _InterlockedExchange16(&Begin->X, End->X);
        End->Y = _InterlockedExchange16(&Begin->Y, End->Y);
    }
}

static HRGN
CreateSelectionRgn(PGUI_CONSOLE_DATA GuiData,
                   BOOL LineSelection,
                   PCOORD SelectionAnchor,
                   PSMALL_RECT SmallRect)
{
    if (!LineSelection)
    {
        RECT rect;
        SmallRectToRect(GuiData, &rect, SmallRect);
        return CreateRectRgnIndirect(&rect);
    }
    else
    {
        HRGN SelRgn;
        COORD Begin, End;

        GetSelectionBeginEnd(&Begin, &End, SelectionAnchor, SmallRect);

        if (Begin.Y == End.Y)
        {
            SMALL_RECT sr;
            RECT       r ;

            sr.Left   = Begin.X;
            sr.Top    = Begin.Y;
            sr.Right  = End.X;
            sr.Bottom = End.Y;

            // Debug thingie to see whether I can put this corner case
            // together with the previous one.
            if (SmallRect->Left   != sr.Left  ||
                SmallRect->Top    != sr.Top   ||
                SmallRect->Right  != sr.Right ||
                SmallRect->Bottom != sr.Bottom)
            {
                DPRINT1("\n"
                        "SmallRect = (%d, %d, %d, %d)\n"
                        "sr = (%d, %d, %d, %d)\n"
                        "\n",
                        SmallRect->Left, SmallRect->Top, SmallRect->Right, SmallRect->Bottom,
                        sr.Left, sr.Top, sr.Right, sr.Bottom);
            }

            SmallRectToRect(GuiData, &r, &sr);
            SelRgn = CreateRectRgnIndirect(&r);
        }
        else
        {
            PCONSOLE_SCREEN_BUFFER ActiveBuffer = GuiData->ActiveBuffer;

            HRGN       rg1, rg2, rg3;
            SMALL_RECT sr1, sr2, sr3;
            RECT       r1 , r2 , r3 ;

            sr1.Left   = Begin.X;
            sr1.Top    = Begin.Y;
            sr1.Right  = ActiveBuffer->ScreenBufferSize.X - 1;
            sr1.Bottom = Begin.Y;

            sr2.Left   = 0;
            sr2.Top    = Begin.Y + 1;
            sr2.Right  = ActiveBuffer->ScreenBufferSize.X - 1;
            sr2.Bottom = End.Y - 1;

            sr3.Left   = 0;
            sr3.Top    = End.Y;
            sr3.Right  = End.X;
            sr3.Bottom = End.Y;

            SmallRectToRect(GuiData, &r1, &sr1);
            SmallRectToRect(GuiData, &r2, &sr2);
            SmallRectToRect(GuiData, &r3, &sr3);

            rg1 = CreateRectRgnIndirect(&r1);
            rg2 = CreateRectRgnIndirect(&r2);
            rg3 = CreateRectRgnIndirect(&r3);

            CombineRgn(rg1, rg1, rg2, RGN_XOR);
            CombineRgn(rg1, rg1, rg3, RGN_XOR);
            DeleteObject(rg3);
            DeleteObject(rg2);

            SelRgn = rg1;
        }

        return SelRgn;
    }
}

/* The part of the selection to invert in this paint. The console must be locked. */
static HRGN
CreatePaintSelectionRgn(PGUI_CONSOLE_DATA GuiData, PPAINTSTRUCT pps)
{
    HRGN rgnPaint = CreateRectRgnIndirect(&pps->rcPaint);
    HRGN rgnSel   = CreateSelectionRgn(GuiData, GuiData->LineSelection,
                                       &GuiData->Selection.dwSelectionAnchor,
                                       &GuiData->Selection.srSelection);

    int ErrorCode = CombineRgn(rgnPaint, rgnPaint, rgnSel, RGN_AND);
    DeleteObject(rgnSel);
    if (ErrorCode == ERROR || ErrorCode == NULLREGION)
    {
        DeleteObject(rgnPaint);
        return NULL;
    }
    return rgnPaint;
}

static VOID
UpdateSelection(PGUI_CONSOLE_DATA GuiData,
                PCOORD SelectionAnchor OPTIONAL,
                PCOORD coord)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    HRGN oldRgn = CreateSelectionRgn(GuiData, GuiData->LineSelection,
                                     &GuiData->Selection.dwSelectionAnchor,
                                     &GuiData->Selection.srSelection);

    /* Update the anchor if needed (use the old one if NULL) */
    if (SelectionAnchor)
        GuiData->Selection.dwSelectionAnchor = *SelectionAnchor;

    // TODO: Scroll buffer to bring 'coord' into view

    if (coord != NULL)
    {
        SMALL_RECT rc;
        HRGN newRgn;

        /*
         * With "Enable line wrapping selection" (Windows 10 default) the
         * selection follows the line wraps like a text editor's, and the
         * Alt key switches to a block selection. Without it, selections are
         * blocks, and pressing the Control key while selecting text allows
         * us to enter into line-selection mode, the selection mode of
         * *nix terminals.
         */
        BOOL OldLineSel = GuiData->LineSelection;
        if (Console->LineSelection)
            GuiData->LineSelection = !(GetKeyState(VK_MENU) & KEY_PRESSED);
        else
            GuiData->LineSelection = !!(GetKeyState(VK_CONTROL) & KEY_PRESSED);

        /* Exchange left/top with right/bottom if required */
        rc.Left   = min(GuiData->Selection.dwSelectionAnchor.X, coord->X);
        rc.Top    = min(GuiData->Selection.dwSelectionAnchor.Y, coord->Y);
        rc.Right  = max(GuiData->Selection.dwSelectionAnchor.X, coord->X);
        rc.Bottom = max(GuiData->Selection.dwSelectionAnchor.Y, coord->Y);

        newRgn = CreateSelectionRgn(GuiData, GuiData->LineSelection,
                                    &GuiData->Selection.dwSelectionAnchor,
                                    &rc);

        if (GuiData->Selection.dwFlags & CONSOLE_SELECTION_NOT_EMPTY)
        {
            if (OldLineSel != GuiData->LineSelection ||
                memcmp(&rc, &GuiData->Selection.srSelection, sizeof(SMALL_RECT)) != 0)
            {
                /* Calculate the region that needs to be updated */
                if (oldRgn && newRgn && CombineRgn(newRgn, newRgn, oldRgn, RGN_XOR) != ERROR)
                {
                    InvalidateRgn(GuiData->hWindow, newRgn, FALSE);
                }
            }
        }
        else
        {
            InvalidateRgn(GuiData->hWindow, newRgn, FALSE);
        }

        DeleteObject(newRgn);

        GuiData->Selection.dwFlags |= CONSOLE_SELECTION_NOT_EMPTY;
        GuiData->Selection.srSelection = rc;
        GuiData->dwSelectionCursor = *coord;

        if ((GuiData->Selection.dwFlags & CONSOLE_SELECTION_IN_PROGRESS) == 0)
        {
            LPWSTR SelTypeStr = NULL   , WindowTitle = NULL;
            SIZE_T SelTypeStrLength = 0, Length = 0;

            /* Clear the old selection */
            if (GuiData->Selection.dwFlags & CONSOLE_SELECTION_NOT_EMPTY)
            {
                InvalidateRgn(GuiData->hWindow, oldRgn, FALSE);
            }

            /*
             * When passing a zero-length buffer size, LoadString(...) returns
             * a read-only pointer buffer to the program's resource string.
             */
            SelTypeStrLength =
                LoadStringW(ConSrvDllInstance,
                            (GuiData->Selection.dwFlags & CONSOLE_MOUSE_SELECTION)
                                ? IDS_SELECT_TITLE : IDS_MARK_TITLE,
                            (LPWSTR)&SelTypeStr, 0);

            /*
             * Prepend the selection type string to the current console title
             * if we succeeded in retrieving a valid localized string.
             */
            if (SelTypeStr)
            {
                // 3 for " - " and 1 for NULL
                Length = Console->Title.Length + (SelTypeStrLength + 3 + 1) * sizeof(WCHAR);
                WindowTitle = ConsoleAllocHeap(0, Length);

                wcsncpy(WindowTitle, SelTypeStr, SelTypeStrLength);
                WindowTitle[SelTypeStrLength] = UNICODE_NULL;
                wcscat(WindowTitle, L" - ");
                wcscat(WindowTitle, Console->Title.Buffer);

                SetWindowTextW(GuiData->hWindow, WindowTitle);
                ConsoleFreeHeap(WindowTitle);
            }

            GuiData->Selection.dwFlags |= CONSOLE_SELECTION_IN_PROGRESS;
            if (GuiData->ActiveBuffer) GuiData->SelectionBufferWidth = GuiData->ActiveBuffer->ScreenBufferSize.X;
            ConioPause(Console, PAUSED_FROM_SELECTION);
        }
    }
    else
    {
        /* Clear the selection */
        if (GuiData->Selection.dwFlags & CONSOLE_SELECTION_NOT_EMPTY)
        {
            InvalidateRgn(GuiData->hWindow, oldRgn, FALSE);
        }

        GuiData->Selection.dwFlags = CONSOLE_NO_SELECTION;
        ConioUnpause(Console, PAUSED_FROM_SELECTION);

        /* Restore the console title */
        SetWindowTextW(GuiData->hWindow, Console->Title.Buffer);
    }

    DeleteObject(oldRgn);
}

static VOID
OnPaint(PGUI_CONSOLE_DATA GuiData)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    PCONSOLE_SCREEN_BUFFER ActiveBuffer;
    PAINTSTRUCT ps;
    RECT rcPaint;
    HRGN rgnSel = NULL;
    BOOL Composed = FALSE;
    DWORD Start;

    /* Do nothing if the window is hidden */
    if (!GuiData->IsWindowVisible) return;

    Start = GetTickCount();
    BeginPaint(GuiData->hWindow, &ps);
    if (ps.hdc != NULL &&
        ps.rcPaint.left < ps.rcPaint.right &&
        ps.rcPaint.top < ps.rcPaint.bottom &&
        ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE))
    {
        /*
         * The console lock first, then the terminal lock (see guiterm.c).
         * The buffer is used only until the console lock is released:
         * it cannot be switched away or destroyed before.
         */
        EnterCriticalSection(&GuiData->Lock);
        ActiveBuffer = GuiData->ActiveBuffer;
        LeaveCriticalSection(&GuiData->Lock);

        if (ActiveBuffer)
        {
            /* The view may have been resized (by the user, or by a request not processed yet) */
            CONWND_GEOMETRY Geo;
            GetConWndGeometry(GuiData, ActiveBuffer, &Geo);
            GuiSetFrameSize(GuiData, ps.hdc, &Geo);

            /* Compose the current screen-buffer on-memory */
            if (GetType(ActiveBuffer) == TEXTMODE_BUFFER)
            {
                Composed = GuiPaintTextModeBuffer((PTEXTMODE_SCREEN_BUFFER)ActiveBuffer,
                                                  GuiData, &ps.rcPaint, &rcPaint);
            }
            else /* if (GetType(ActiveBuffer) == GRAPHICS_BUFFER) */
            {
                Composed = GuiPaintGraphicsBuffer((PGRAPHICS_SCREEN_BUFFER)ActiveBuffer,
                                                  GuiData, &ps.rcPaint, &rcPaint);
            }

            /* The selection region depends on the view origin */
            if (Composed && (GuiData->Selection.dwFlags & CONSOLE_SELECTION_NOT_EMPTY))
                rgnSel = CreatePaintSelectionRgn(GuiData, &ps);
        }

        LeaveCriticalSection(&Console->Lock);

        /* Send it to screen, without any lock: only this thread draws the framebuffer */
        if (Composed)
        {
            BitBlt(ps.hdc,
                   ps.rcPaint.left,
                   ps.rcPaint.top,
                   rcPaint.right  - rcPaint.left,
                   rcPaint.bottom - rcPaint.top,
                   GuiData->hMemDC,
                   rcPaint.left,
                   rcPaint.top,
                   SRCCOPY);

            /* Draw the selection region if needed */
            if (rgnSel) InvertRgn(ps.hdc, rgnSel);
        }
        if (rgnSel) DeleteObject(rgnSel);

        // TODO: Move cursor display here!
    }
    EndPaint(GuiData->hWindow, &ps);

    /* For the repaint rate limit (see GuiProcessAllWork in guiterm.c) */
    GuiData->PaintEndTick = GetTickCount();
    GuiData->PaintCost = GuiData->PaintEndTick - Start;
}

static VOID
OnPaletteChanged(PGUI_CONSOLE_DATA GuiData)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    PCONSOLE_SCREEN_BUFFER ActiveBuffer;

    /* Do nothing if the window is hidden */
    if (!GuiData->IsWindowVisible) return;

    // See WM_PALETTECHANGED message
    // if ((HWND)wParam == hWnd) break;

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) return;

    // if (GetType(ActiveBuffer) == GRAPHICS_BUFFER)
    ActiveBuffer = GuiData->ActiveBuffer;
    if (ActiveBuffer && ActiveBuffer->PaletteHandle)
    {
        DPRINT("WM_PALETTECHANGED changing palette\n");

        /* Specify the use of the system palette for the framebuffer */
        SetSystemPaletteUse(GuiData->hMemDC, ActiveBuffer->PaletteUsage);

        /* Realize the (logical) palette */
        RealizePalette(GuiData->hMemDC);
    }

    LeaveCriticalSection(&Console->Lock);
}

static BOOL
IsSystemKey(WORD VirtualKeyCode)
{
    switch (VirtualKeyCode)
    {
        /* From MSDN, "Virtual-Key Codes" */
        case VK_RETURN:
        case VK_SHIFT:
        case VK_CONTROL:
        case VK_MENU:
        case VK_PAUSE:
        case VK_CAPITAL:
        case VK_ESCAPE:
        case VK_LWIN:
        case VK_RWIN:
        case VK_NUMLOCK:
        case VK_SCROLL:
            return TRUE;
        default:
            return FALSE;
    }
}

/*
 * The character at a position of the screen buffer, linearly numbered row after row.
 * A blank is a NUL, a space or a tab.
 */
static BOOL
IsBlankCellAt(PTEXTMODE_SCREEN_BUFFER Buffer, LONG Index)
{
    WCHAR Char = ConioCoordToPointer(Buffer,
                                     Index % Buffer->ScreenBufferSize.X,
                                     Index / Buffer->ScreenBufferSize.X)->Char.UnicodeChar;
    return (Char == L'\0' || Char == L' ' || Char == L'\t');
}

/*
 * Move the selection cursor to the start of the previous word or past the end of
 * the next one. The movement runs on over the line ends, as on Windows 10: from
 * blank rows it stops at the end of the screen buffer.
 */
static VOID
MoveSelectionCursorByWord(PCONSOLE_SCREEN_BUFFER ActiveBuffer, PCOORD Cursor, BOOL Forward)
{
    PTEXTMODE_SCREEN_BUFFER Buffer;
    LONG Width, Last, Index;

    if (GetType(ActiveBuffer) != TEXTMODE_BUFFER) return;
    Buffer = (PTEXTMODE_SCREEN_BUFFER)ActiveBuffer;
    Width = Buffer->ScreenBufferSize.X;
    Last  = Width * Buffer->ScreenBufferSize.Y - 1;
    if (Cursor->X < 0 || Cursor->Y < 0 || Cursor->X >= Width || Cursor->Y >= Buffer->ScreenBufferSize.Y) return;
    Index = Cursor->Y * Width + Cursor->X;

    if (Forward)
    {
        while (Index < Last && !IsBlankCellAt(Buffer, Index)) Index++;  /* the rest of this word */
        while (Index < Last &&  IsBlankCellAt(Buffer, Index)) Index++;  /* the blanks after it */
    }
    else
    {
        while (Index > 0 &&  IsBlankCellAt(Buffer, Index - 1)) Index--; /* the blanks before */
        while (Index > 0 && !IsBlankCellAt(Buffer, Index - 1)) Index--; /* the word itself */
    }

    Cursor->X = (SHORT)(Index % Width);
    Cursor->Y = (SHORT)(Index / Width);
}

/*
 * Move the selection cursor for an arrow, Home, End, Page Up or Page Down key.
 * Returns FALSE for any other key.
 */
static BOOL
MoveSelectionCursor(PGUI_CONSOLE_DATA GuiData, PCONSOLE_SCREEN_BUFFER ActiveBuffer,
                    WORD VirtualKeyCode, BOOL Ctrl)
{
    switch (VirtualKeyCode)
    {
        case VK_LEFT:
            if (Ctrl)
                MoveSelectionCursorByWord(ActiveBuffer, &GuiData->dwSelectionCursor, FALSE);
            else if (GuiData->dwSelectionCursor.X > 0)
                GuiData->dwSelectionCursor.X--;
            return TRUE;

        case VK_RIGHT:
            if (Ctrl)
                MoveSelectionCursorByWord(ActiveBuffer, &GuiData->dwSelectionCursor, TRUE);
            else if (GuiData->dwSelectionCursor.X < ActiveBuffer->ScreenBufferSize.X - 1)
                GuiData->dwSelectionCursor.X++;
            return TRUE;

        case VK_UP:
            if (GuiData->dwSelectionCursor.Y > 0)
                GuiData->dwSelectionCursor.Y--;
            return TRUE;

        case VK_DOWN:
            if (GuiData->dwSelectionCursor.Y < ActiveBuffer->ScreenBufferSize.Y - 1)
                GuiData->dwSelectionCursor.Y++;
            return TRUE;

        case VK_HOME:
            GuiData->dwSelectionCursor.X = 0;
            if (Ctrl) GuiData->dwSelectionCursor.Y = 0;
            return TRUE;

        case VK_END:
            GuiData->dwSelectionCursor.X = ActiveBuffer->ScreenBufferSize.X - 1;
            if (Ctrl) GuiData->dwSelectionCursor.Y = ActiveBuffer->ScreenBufferSize.Y - 1;
            return TRUE;

        case VK_PRIOR:
            GuiData->dwSelectionCursor.Y -= ActiveBuffer->ViewSize.Y;
            if (GuiData->dwSelectionCursor.Y < 0)
                GuiData->dwSelectionCursor.Y = 0;
            return TRUE;

        case VK_NEXT:
            /* Compared before the addition: a cursor left below a buffer made lower since must not wrap around */
            if (GuiData->dwSelectionCursor.Y < ActiveBuffer->ScreenBufferSize.Y - ActiveBuffer->ViewSize.Y)
                GuiData->dwSelectionCursor.Y += ActiveBuffer->ViewSize.Y;
            else
                GuiData->dwSelectionCursor.Y  = ActiveBuffer->ScreenBufferSize.Y - 1;
            return TRUE;

        default:
            return FALSE;
    }
}

/* The keys that start or extend a keyboard selection with Shift held, as on Windows 10 */
static BOOL
IsSelectionKey(WORD VirtualKeyCode)
{
    switch (VirtualKeyCode)
    {
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
            return TRUE;
        default:
            return FALSE;
    }
}

/* Select from Begin to End as a selection that the next key clears and passes on, like a mouse one */
static VOID
SelectRange(PGUI_CONSOLE_DATA GuiData, COORD Begin, COORD End)
{
    GuiData->Selection.dwFlags = CONSOLE_NO_SELECTION;
    GuiData->dwSelectionCursor = End;
    GuiData->Selection.dwFlags |= CONSOLE_MOUSE_SELECTION;
    UpdateSelection(GuiData, &Begin, &End);
}

/*
 * Ctrl+A as on Windows 10: in a line read with text typed, the typed text first, and then
 * (or when there is none) everything from the top of the screen buffer to the end of the
 * text, or to the cursor.
 * The console must be locked.
 */
static VOID
SelectAllShortcut(PGUI_CONSOLE_DATA GuiData, PCONSOLE_SCREEN_BUFFER ActiveBuffer)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    PTEXTMODE_SCREEN_BUFFER Buffer;
    COORD Origin = {0, 0}, Begin, End;
    LONG Width, CursorIndex;
    BOOL Selecting = !!(GuiData->Selection.dwFlags & CONSOLE_SELECTION_IN_PROGRESS);

    if (GetType(ActiveBuffer) != TEXTMODE_BUFFER)
    {
        SelectAll(GuiData, ActiveBuffer);
        return;
    }

    Buffer = (PTEXTMODE_SCREEN_BUFFER)ActiveBuffer;
    Width = Buffer->ScreenBufferSize.X;
    CursorIndex = Buffer->CursorPosition.Y * Width + Buffer->CursorPosition.X;
    End = Buffer->CursorPosition;

    if (Console->LineBuffer && !Console->LineComplete && Console->LineSize > 0 &&
        (ULONG)CursorIndex >= Console->LinePos)
    {
        /* The typed text is [Start, Start + LineSize - 1] */
        LONG Start = CursorIndex - Console->LinePos;
        LONG Stop  = Start + Console->LineSize - 1;

        if (Stop < Width * Buffer->ScreenBufferSize.Y)
        {
            Begin.X = (SHORT)(Start % Width); Begin.Y = (SHORT)(Start / Width);
            End.X   = (SHORT)(Stop  % Width); End.Y   = (SHORT)(Stop  / Width);

            /* A second Ctrl+A, with the typed text already selected, widens to everything */
            if (!(Selecting &&
                  GuiData->Selection.dwSelectionAnchor.X == Begin.X &&
                  GuiData->Selection.dwSelectionAnchor.Y == Begin.Y &&
                  GuiData->dwSelectionCursor.X == End.X &&
                  GuiData->dwSelectionCursor.Y == End.Y))
            {
                SelectRange(GuiData, Begin, End);
                return;
            }
        }
    }

    SelectRange(GuiData, Origin, End);
}

static VOID
OnKey(PGUI_CONSOLE_DATA GuiData, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    PCONSOLE_SCREEN_BUFFER ActiveBuffer;
    UINT ClipFormat = 0;
    HANDLE ClipData = NULL;
    BOOL DoPaste = FALSE;
    WORD VirtualKeyCode = LOWORD(wParam);
    BOOL Ctrl, Shift, Alt;
    BOOL Shortcuts;

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) return;

    ActiveBuffer = GuiData->ActiveBuffer;

    /*
     * The character that follows a shortcut we took (the ^C of a Ctrl+C that copied,
     * the ^V of a Ctrl+V that pasted...) is not for the program: it would be a break.
     */
    if (GuiData->SwallowKey)
    {
        if (msg == WM_CHAR || msg == WM_DEADCHAR)
        {
            goto Quit;
        }
        else if (msg == WM_KEYUP && VirtualKeyCode == GuiData->SwallowKey)
        {
            GuiData->SwallowKey = 0;    /* the key-up itself goes on to the program, as on Windows */
        }
        else if (msg == WM_KEYDOWN && VirtualKeyCode != GuiData->SwallowKey &&
                 VirtualKeyCode != VK_CONTROL && VirtualKeyCode != VK_SHIFT && VirtualKeyCode != VK_MENU)
        {
            GuiData->SwallowKey = 0;
        }
    }

    Ctrl  = !!(GetKeyState(VK_CONTROL) & KEY_PRESSED);
    Shift = !!(GetKeyState(VK_SHIFT) & KEY_PRESSED);
    Alt   = !!(GetKeyState(VK_MENU) & KEY_PRESSED);
    Shortcuts = !Console->CtrlKeyShortcutsDisabled && msg == WM_KEYDOWN && !Alt;

    /*
     * Windows 10 Ctrl key shortcuts (HKCU\Console CtrlKeyShortcutsDisabled = 0),
     * measured on Windows 10 22H2:
     * - Ctrl+C (also Ctrl+Shift+C, Ctrl+Insert) copies when there is a selection.
     *   Without one it is not a shortcut: it stays the break key, or a key event
     *   when the program turned off processed input.
     * - Ctrl+V and Shift+Insert paste, Ctrl+A selects all, Shift+arrows, Home, End,
     *   Page Up and Page Down select from the cursor; but only while the program has
     *   processed input on, and Ctrl+V (and here Ctrl+A) not with virtual terminal
     *   input either: a program that reads raw keys gets them as keys.
     *   Ctrl+Shift+V is not a paste.
     */
    if (Shortcuts)
    {
        BOOL Selecting = !!(GuiData->Selection.dwFlags & CONSOLE_SELECTION_IN_PROGRESS);
        ULONG Mode = GetConsoleInputBufferMode(Console);
        BOOL Processed = !!(Mode & ENABLE_PROCESSED_INPUT);
        BOOL VtInput   = !!(Mode & ENABLE_VIRTUAL_TERMINAL_INPUT);

        if (Selecting && Ctrl && (VirtualKeyCode == 'C' || VirtualKeyCode == VK_INSERT))
        {
            /* Copy (and clear) the selection; Ctrl+Shift+C keeps the blanks that end the lines */
            GuiData->CopyNoTrim = (Shift && VirtualKeyCode == 'C');
            CopySelection(GuiData, ActiveBuffer, &ClipFormat, &ClipData);
            GuiData->CopyNoTrim = FALSE;
            GuiData->SwallowKey = VirtualKeyCode;
            goto Quit;
        }
        else if (Processed && !VtInput &&
                 ((Ctrl && !Shift && VirtualKeyCode == 'V') || (Shift && !Ctrl && VirtualKeyCode == VK_INSERT)))
        {
            /* Paste. The selection, if any, is dropped first */
            if (Selecting) UpdateSelection(GuiData, NULL, NULL);
            DoPaste = TRUE;
            GuiData->SwallowKey = VirtualKeyCode;
            goto Quit;
        }
        else if (Processed && !VtInput && Ctrl && !Shift && VirtualKeyCode == 'A')
        {
            SelectAllShortcut(GuiData, ActiveBuffer);
            GuiData->SwallowKey = VirtualKeyCode;
            goto Quit;
        }
        else if (Processed && Shift && IsSelectionKey(VirtualKeyCode) &&
                 GetType(ActiveBuffer) == TEXTMODE_BUFFER &&
                 (!Selecting || (GuiData->Selection.dwFlags & CONSOLE_MOUSE_SELECTION)))
        {
            if (!Selecting)
            {
                /* The first key selects the cell at the cursor, and nothing more */
                COORD Start = ActiveBuffer->CursorPosition;
                SelectRange(GuiData, Start, Start);
            }
            else
            {
                /* The next ones move the end of the selection */
                MoveSelectionCursor(GuiData, ActiveBuffer, VirtualKeyCode, Ctrl);
                UpdateSelection(GuiData, NULL, &GuiData->dwSelectionCursor);
            }
            GuiData->SwallowKey = VirtualKeyCode;
            goto Quit;
        }
    }

    if (GuiData->Selection.dwFlags & CONSOLE_SELECTION_IN_PROGRESS)
    {
        if (msg != WM_KEYDOWN) goto Quit;

        if (VirtualKeyCode == VK_RETURN)
        {
            /* Copy (and clear) selection if ENTER is pressed; its character is not the program's */
            CopySelection(GuiData, ActiveBuffer, &ClipFormat, &ClipData);
            GuiData->SwallowKey = VirtualKeyCode;
            goto Quit;
        }
        else if ( VirtualKeyCode == VK_ESCAPE ||
                 (VirtualKeyCode == 'C' && Ctrl) )
        {
            /* Cancel selection if ESC or Ctrl-C are pressed; nor are their characters */
            UpdateSelection(GuiData, NULL, NULL);
            GuiData->SwallowKey = VirtualKeyCode;
            goto Quit;
        }

        if ((GuiData->Selection.dwFlags & CONSOLE_MOUSE_SELECTION) == 0)
        {
            /* Keyboard selection mode (Edit > Mark) */
            BOOL Interpreted = MoveSelectionCursor(GuiData, ActiveBuffer, VirtualKeyCode, Ctrl);

            if (Interpreted)
            {
                UpdateSelection(GuiData,
                                !Shift ? &GuiData->dwSelectionCursor : NULL,
                                &GuiData->dwSelectionCursor);
            }
            else if (!IsSystemKey(VirtualKeyCode))
            {
                /* Emit an error beep sound */
                GuiRequestWork(GuiData, GUI_WORK_BEEP);
            }

            goto Quit;
        }
        else
        {
            /* Mouse selection mode */

            if (!IsSystemKey(VirtualKeyCode))
            {
                /* Clear the selection and send the key into the input buffer */
                UpdateSelection(GuiData, NULL, NULL);
            }
            else
            {
                goto Quit;
            }
        }
    }

    if ((GuiData->Selection.dwFlags & CONSOLE_SELECTION_IN_PROGRESS) == 0)
    {
        MSG Message;

        Message.hwnd = GuiData->hWindow;
        Message.message = msg;
        Message.wParam = wParam;
        Message.lParam = lParam;

        ConioProcessKey(Console, &Message);
    }

Quit:
    LeaveCriticalSection(&Console->Lock);

    /* The clipboard owner may be waiting for this console: never under its lock */
    PutClipboard(GuiData, ClipFormat, ClipData);
    if (DoPaste) PasteFromClipboard(GuiData);
}


/* Two 32-bit slots, side by side: each one is written with its own width */
VOID
GuiSetWindowLeader(HWND hWnd, const CLIENT_ID *Leader)
{
    SetWindowLongW(hWnd, GWLP_CONSOLE_LEADER_PID, (LONG)(ULONG_PTR)Leader->UniqueProcess);
    SetWindowLongW(hWnd, GWLP_CONSOLE_LEADER_TID, (LONG)(ULONG_PTR)Leader->UniqueThread);
}

/*
 * Run the work recorded by the writers and the frontend callbacks, and blink
 * the caret on a blink tick. The work is copied under the console lock and
 * USER is called after releasing it (see "Locking" in guiterm.c).
 * Window thread only.
 */
VOID
GuiProcessWork(PGUI_CONSOLE_DATA GuiData, BOOLEAN BlinkTick)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    PCONSOLE_SCREEN_BUFFER Buff;
    LONG Work = InterlockedExchange(&GuiData->PendingWork, 0);
    LONG ModeRequest = GuiData->DisplayModeRequest;
    RECT DirtyRect, CaretRect;
    BOOL InvalidateAll = FALSE, InvalidateDirty = FALSE, InvalidateCaret = FALSE;
    BOOL RestartBlink = FALSE, SetLeader = FALSE, FullScreen = FALSE, CloseEnabled = TRUE;
    INT NewScrollX = -1, NewScrollY = -1;
    PWCHAR Title = NULL;
    CLIENT_ID Leader = {NULL, NULL};
    SCROLLINFO sInfo;
    GUI_WINEVENT Events[GUI_EVENT_BATCH_MAX];
    UINT EventCount = 0;

    /* The geometry first, so that the repaint below uses the new one */
    if (Work & GUI_WORK_RESIZE) GuiResizeFrame(GuiData);

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) goto Done;

    /* The buffer may have got another width (SetConsoleScreenBufferSize): the selection does not survive it */
    ClearSelectionOnWidthChange(GuiData);

    /* A hidden window keeps its title and leader information, but is not painted */
    Buff = GuiData->IsWindowVisible ? GuiData->ActiveBuffer : NULL;
    if (Buff)
    {
        if (GuiData->DirtyView)
        {
            InvalidateAll = TRUE;
        }
        else if (GuiData->DirtyCells)
        {
            SmallRectToRect(GuiData, &DirtyRect, &GuiData->DirtyRegion);
            InvalidateDirty = TRUE;
        }

        if (GetType(Buff) == TEXTMODE_BUFFER)
        {
            SMALL_RECT CursorCell = { Buff->CursorPosition.X, Buff->CursorPosition.Y,
                                      Buff->CursorPosition.X, Buff->CursorPosition.Y };

            if (GuiData->ShowCaret)
            {
                /* Output keeps the caret on, and its blink restarts from now */
                Buff->CursorBlinkOn = TRUE;
                InvalidateCaret = RestartBlink = TRUE;
            }
            else if (BlinkTick && (GuiData->IsWindowActive || Buff->CursorBlinkOn))
            {
                Buff->CursorBlinkOn = !Buff->CursorBlinkOn;
                InvalidateCaret = TRUE;
            }
            if (InvalidateCaret) SmallRectToRect(GuiData, &CaretRect, &CursorCell);

            /* The writers moved the view to the cursor (GuiShowCursorInView): follow with the scroll bars */
            if (GuiData->ViewMoved)
            {
                if (Buff->ScreenBufferSize.X > Buff->ViewSize.X) NewScrollX = Buff->ViewOrigin.X;
                if (Buff->ScreenBufferSize.Y > Buff->ViewSize.Y) NewScrollY = Buff->ViewOrigin.Y;
            }
        }
    }
    GuiData->DirtyView = GuiData->DirtyCells = GuiData->ShowCaret = GuiData->ViewMoved = FALSE;

    if (Work & GUI_WORK_TITLE)
    {
        Title = ConsoleAllocHeap(0, Console->Title.Length + sizeof(UNICODE_NULL));
        if (Title)
        {
            RtlCopyMemory(Title, Console->Title.Buffer, Console->Title.Length);
            Title[Console->Title.Length / sizeof(WCHAR)] = UNICODE_NULL;
        }
    }

    if (Work & GUI_WORK_LEADER)
    {
        SetLeader = TRUE;
        if (!IsListEmpty(&Console->ProcessList))
        {
            PCONSOLE_PROCESS_DATA ProcessData = ConSrvGetConsoleLeaderProcess(Console);
            if (ProcessData->Process) Leader = ProcessData->Process->ClientId;
        }
    }

    if (Work & GUI_WORK_DISPLAY_MODE) FullScreen = GuiData->RequestedFullScreen;
    if (Work & GUI_WORK_CLOSE_MENU) CloseEnabled = GuiData->IsCloseButtonEnabled;
    if (Work & GUI_WORK_EVENTS) EventCount = GuiTakeWinEvents(GuiData, Events, FALSE);

    LeaveCriticalSection(&Console->Lock);

    /* Console window events, in the order they were recorded */
    if (EventCount) GuiRaiseWinEvents(GuiData, Events, EventCount);

    /* Now USER, with no console server lock held */
    sInfo.cbSize = sizeof(sInfo);
    sInfo.fMask = SIF_POS;
    if (NewScrollX >= 0)
    {
        sInfo.nPos = NewScrollX;
        SetScrollInfo(GuiData->hWindow, SB_HORZ, &sInfo, TRUE);
    }
    if (NewScrollY >= 0)
    {
        sInfo.nPos = NewScrollY;
        SetScrollInfo(GuiData->hWindow, SB_VERT, &sInfo, TRUE);
    }

    /* Do not erase the background: it speeds up redrawing and reduces flickering */
    if (InvalidateAll)
    {
        InvalidateRect(GuiData->hWindow, NULL, FALSE);
    }
    else
    {
        if (InvalidateDirty) InvalidateRect(GuiData->hWindow, &DirtyRect, FALSE);
        if (InvalidateCaret) InvalidateRect(GuiData->hWindow, &CaretRect, FALSE);
    }

    if (RestartBlink)
    {
        SetTimer(GuiData->hWindow, CONGUI_BLINK_TIMER, CURSOR_BLINK_TIME, NULL);
        GuiData->BlinkRestartTick = GetTickCount();
    }

    if (Title)
    {
        SetWindowTextW(GuiData->hWindow, Title);
        ConsoleFreeHeap(Title);
    }

    if (SetLeader)
    {
        GuiSetWindowLeader(GuiData->hWindow, &Leader);
        {
            CONSOLE_WINDOW_CREATOR WindowCreator;

            WindowCreator.hWnd = GuiData->hWindow;
            WindowCreator.ProcessId = Leader.UniqueProcess;
            NtUserConsoleControl(NitroConsoleWindowCreator, &WindowCreator, sizeof(WindowCreator));
        }
    }

    if ((Work & GUI_WORK_CLOSE_MENU) && GuiData->hSysMenu)
    {
        EnableMenuItem(GuiData->hSysMenu, SC_CLOSE,
                       MF_BYCOMMAND | (CloseEnabled ? MF_ENABLED : MF_GRAYED));
    }

    /* Show, hide or change the mouse cursor (special values for (w|l)Param) */
    if (Work & GUI_WORK_CURSOR)
        SendMessageW(GuiData->hWindow, WM_SETCURSOR, -1, -1);

    if (Work & GUI_WORK_DISPLAY_MODE)
        GuiConsoleSetFullScreen(GuiData, FullScreen);

    if (Work & GUI_WORK_BEEP)
    {
        DPRINT1("Beep\n");
        Beep(800, 200);
    }

Done:
    /* Release GuiSetDisplayMode, even if the console went away */
    if ((Work & GUI_WORK_DISPLAY_MODE) && GuiData->hDisplayModeEvent)
    {
        InterlockedExchange(&GuiData->DisplayModeDone, ModeRequest);
        NtSetEvent(GuiData->hDisplayModeEvent, NULL);
    }
}

static VOID
OnTimer(PGUI_CONSOLE_DATA GuiData)
{
    /*
     * A tick fetched before a work pass restarted the blink is stale: it
     * must not turn off the caret that the output just showed. A real tick
     * comes CURSOR_BLINK_TIME after the restart.
     */
    BOOLEAN BlinkTick = (GetTickCount() - GuiData->BlinkRestartTick) >= CURSOR_BLINK_TIME / 2;

    /* The blink timer also runs the work while a modal loop replaces the input thread's loop */
    GuiProcessWork(GuiData, BlinkTick);
}

static BOOL
OnClose(PGUI_CONSOLE_DATA GuiData)
{
    PCONSRV_CONSOLE Console = GuiData->Console;

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE))
        return TRUE;

    // TODO: Prompt for termination ? (Warn the user about possible apps running in this console)

    /*
     * The events are queued and delivered by a worker, since the console lock
     * is entered here: it waits up to HungAppTimeout (5 seconds) for each
     * handler and terminates the process if the handler took the event or
     * did not return in time, as Windows does.
     */
    ConSrvConsoleProcessCtrlEvent(Console, 0, CTRL_CLOSE_EVENT);

    LeaveCriticalSection(&Console->Lock);
    return FALSE;
}

static LRESULT
OnNcDestroy(HWND hWnd)
{
    PGUI_CONSOLE_DATA GuiData = GuiGetGuiData(hWnd);

    /* Free the GuiData registration */
    SetWindowLongPtrW(hWnd, GWLP_USERDATA, (DWORD_PTR)NULL);

    /* Reset the system menu back to default and destroy the previous menu */
    GetSystemMenu(hWnd, TRUE);

    if (GuiData)
    {
        if (GuiData->IsWindowVisible)
            KillTimer(hWnd, CONGUI_BLINK_TIMER);

        /* The black window behind a full-screen console */
        if (GuiData->hBackdrop) DestroyWindow(GuiData->hBackdrop);

        /* Free the terminal framebuffer */
        if (GuiData->hMemDC ) DeleteDC(GuiData->hMemDC);
        if (GuiData->hBitmap) DeleteObject(GuiData->hBitmap);
        GuiData->hMemDC  = NULL;
        GuiData->hBitmap = NULL;
        // if (GuiData->hSysPalette) DeleteObject(GuiData->hSysPalette);
        DeleteFonts(GuiData);

        /* The drop blocks no drop has taken */
        while (GuiData->DropBlockCount > 0)
        {
            GlobalFree(GuiData->DropBlocks[--GuiData->DropBlockCount]);
            GuiData->DropBlocks[GuiData->DropBlockCount] = NULL;
        }
    }

    return DefWindowProcW(hWnd, WM_NCDESTROY, 0, 0);
}

static VOID
OnScroll(PGUI_CONSOLE_DATA GuiData, INT nBar, WORD sbCode)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    PCONSOLE_SCREEN_BUFFER Buff;
    SCROLLINFO sInfo;
    INT oldPos, Maximum;
    BOOL Moved = FALSE;

    ASSERT(nBar == SB_HORZ || nBar == SB_VERT);

    /* Read the scroll bar before locking the console: only this thread changes it */
    sInfo.cbSize = sizeof(sInfo);
    sInfo.fMask = SIF_RANGE | SIF_POS | SIF_PAGE | SIF_TRACKPOS;

    if (!GetScrollInfo(GuiData->hWindow, nBar, &sInfo)) return;

    oldPos = sInfo.nPos;

    switch (sbCode)
    {
        case SB_LINEUP:   // SB_LINELEFT:
            sInfo.nPos--;
            break;

        case SB_LINEDOWN: // SB_LINERIGHT:
            sInfo.nPos++;
            break;

        case SB_PAGEUP:   // SB_PAGELEFT:
            sInfo.nPos -= sInfo.nPage;
            break;

        case SB_PAGEDOWN: // SB_PAGERIGHT:
            sInfo.nPos += sInfo.nPage;
            break;

        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            sInfo.nPos = sInfo.nTrackPos;
            break;

        case SB_TOP:    // SB_LEFT:
            sInfo.nPos = sInfo.nMin;
            break;

        case SB_BOTTOM: // SB_RIGHT:
            sInfo.nPos = sInfo.nMax;
            break;

        default:
            break;
    }

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) return;

    if (sbCode == SB_THUMBTRACK)
        ConioPause(Console, PAUSED_FROM_SCROLLBAR);
    else if (sbCode == SB_THUMBPOSITION)
        ConioUnpause(Console, PAUSED_FROM_SCROLLBAR);

    Buff = GuiData->ActiveBuffer;
    if (Buff)
    {
        PSHORT pOriginXY;

        if (nBar == SB_HORZ)
        {
            Maximum = Buff->ScreenBufferSize.X - Buff->ViewSize.X;
            pOriginXY = &Buff->ViewOrigin.X;
        }
        else // if (nBar == SB_VERT)
        {
            Maximum = Buff->ScreenBufferSize.Y - Buff->ViewSize.Y;
            pOriginXY = &Buff->ViewOrigin.Y;
        }

        sInfo.nPos = min(max(sInfo.nPos, 0), Maximum);

        if (oldPos != sInfo.nPos)
        {
            /* We now modify Buff->ViewOrigin */
            *pOriginXY = sInfo.nPos;
            Moved = TRUE;
        }
    }

    LeaveCriticalSection(&Console->Lock);

    if (Moved)
    {
        sInfo.fMask = SIF_POS;
        SetScrollInfo(GuiData->hWindow, nBar, &sInfo, TRUE);

        /* Repaint the view from the buffer (no pixel copy), with the console unlocked */
        InvalidateRect(GuiData->hWindow, NULL, FALSE);
        UpdateWindow(GuiData->hWindow);
    }
}

static COORD
PointToCoord(PGUI_CONSOLE_DATA GuiData, LPARAM lParam)
{
    PCONSOLE_SCREEN_BUFFER Buffer = GuiData->ActiveBuffer;
    COORD Coord;
    UINT  WidthUnit, HeightUnit;

    GetScreenBufferSizeUnits(Buffer, GuiData, &WidthUnit, &HeightUnit);

    Coord.X = Buffer->ViewOrigin.X + ((SHORT)LOWORD(lParam) / (int)WidthUnit );
    Coord.Y = Buffer->ViewOrigin.Y + ((SHORT)HIWORD(lParam) / (int)HeightUnit);

    /* Clip coordinate to ensure it's inside buffer */
    if (Coord.X < 0)
        Coord.X = 0;
    else if (Coord.X >= Buffer->ScreenBufferSize.X)
        Coord.X = Buffer->ScreenBufferSize.X - 1;

    if (Coord.Y < 0)
        Coord.Y = 0;
    else if (Coord.Y >= Buffer->ScreenBufferSize.Y)
        Coord.Y = Buffer->ScreenBufferSize.Y - 1;

    return Coord;
}

static LRESULT
OnMouse(PGUI_CONSOLE_DATA GuiData, UINT msg, WPARAM wParam, LPARAM lParam)
{
    BOOL DoDefault = FALSE, DoPaste = FALSE;
    UINT ClipFormat = 0;
    HANDLE ClipData = NULL;
    PCONSRV_CONSOLE Console = GuiData->Console;

    /*
     * HACK FOR CORE-8394 (Part 2):
     *
     * Check whether we should ignore the next mouse move event.
     * In either case we reset the HACK flag.
     *
     * See Part 1 of this hack below.
     */
    if (GuiData->HackCORE8394IgnoreNextMove && msg == WM_MOUSEMOVE)
    {
        GuiData->HackCORE8394IgnoreNextMove = FALSE;
        goto Quit;
    }
    GuiData->HackCORE8394IgnoreNextMove = FALSE;

    // FIXME: It's here that we need to check whether we have focus or not
    // and whether we are or not in edit mode, in order to know if we need
    // to deal with the mouse.

    if (GuiData->IgnoreNextMouseEvent)
    {
        if (msg != WM_LBUTTONDOWN &&
            msg != WM_MBUTTONDOWN &&
            msg != WM_RBUTTONDOWN &&
            msg != WM_XBUTTONDOWN)
        {
            /*
             * If this mouse event is not a button-down action
             * then this is the last one being ignored.
             */
            GuiData->IgnoreNextMouseEvent = FALSE;
        }
        else
        {
            /*
             * This mouse event is a button-down action.
             * Ignore it and perform default action.
             */
            DoDefault = TRUE;
        }
        goto Quit;
    }

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE))
    {
        DoDefault = TRUE;
        goto Quit;
    }

    if ( (GuiData->Selection.dwFlags & CONSOLE_SELECTION_IN_PROGRESS) ||
         (Console->QuickEdit) )
    {
        switch (msg)
        {
            case WM_LBUTTONDOWN:
            {
                /* Check for selection state */
                if ( (GuiData->Selection.dwFlags & CONSOLE_SELECTION_IN_PROGRESS) &&
                     (GuiData->Selection.dwFlags & CONSOLE_MOUSE_SELECTION)       &&
                     (GetKeyState(VK_SHIFT) & KEY_PRESSED) )
                {
                    /*
                     * A mouse selection is currently in progress and the user
                     * has pressed the SHIFT key and clicked somewhere, update
                     * the selection.
                     */
                    GuiData->dwSelectionCursor = PointToCoord(GuiData, lParam);
                    UpdateSelection(GuiData, NULL, &GuiData->dwSelectionCursor);
                }
                else
                {
                    /* Clear the old selection */
                    GuiData->Selection.dwFlags = CONSOLE_NO_SELECTION;

                    /* Restart a new selection */
                    GuiData->dwSelectionCursor = PointToCoord(GuiData, lParam);
                    SetCapture(GuiData->hWindow);
                    GuiData->Selection.dwFlags |= CONSOLE_MOUSE_SELECTION | CONSOLE_MOUSE_DOWN;
                    UpdateSelection(GuiData,
                                    &GuiData->dwSelectionCursor,
                                    &GuiData->dwSelectionCursor);
                }

                break;
            }

            case WM_LBUTTONUP:
            {
                if (!(GuiData->Selection.dwFlags & CONSOLE_MOUSE_DOWN)) break;

                // GuiData->dwSelectionCursor = PointToCoord(GuiData, lParam);
                GuiData->Selection.dwFlags &= ~CONSOLE_MOUSE_DOWN;
                // UpdateSelection(GuiData, NULL, &GuiData->dwSelectionCursor);
                ReleaseCapture();

                break;
            }

            case WM_LBUTTONDBLCLK:
            {
                PCONSOLE_SCREEN_BUFFER Buffer = GuiData->ActiveBuffer;

                if (GetType(Buffer) == TEXTMODE_BUFFER)
                {
#define IS_WORD_SEP(c)  \
    ((c) == L'\0' || (c) == L' ' || (c) == L'\t' || (c) == L'\r' || (c) == L'\n')

                    PTEXTMODE_SCREEN_BUFFER TextBuffer = (PTEXTMODE_SCREEN_BUFFER)Buffer;
                    COORD cL, cR;
                    PCHAR_INFO ptrL, ptrR;

                    /* Starting point */
                    cL = cR = PointToCoord(GuiData, lParam);
                    ptrL = ptrR = ConioCoordToPointer(TextBuffer, cL.X, cL.Y);

                    /* Enlarge the selection by checking for whitespace */
                    while ((0 < cL.X) && !IS_WORD_SEP(ptrL->Char.UnicodeChar)
                                      && !IS_WORD_SEP((ptrL-1)->Char.UnicodeChar))
                    {
                        --cL.X;
                        --ptrL;
                    }
                    while ((cR.X < TextBuffer->ScreenBufferSize.X - 1) &&
                           !IS_WORD_SEP(ptrR->Char.UnicodeChar)        &&
                           !IS_WORD_SEP((ptrR+1)->Char.UnicodeChar))
                    {
                        ++cR.X;
                        ++ptrR;
                    }

                    /*
                     * Update the selection started with the single
                     * left-click that preceded this double-click.
                     */
                    GuiData->Selection.dwFlags |= CONSOLE_MOUSE_SELECTION | CONSOLE_MOUSE_DOWN;
                    UpdateSelection(GuiData, &cL, &cR);

                    /* Ignore the next mouse move event */
                    GuiData->IgnoreNextMouseEvent = TRUE;
#undef IS_WORD_SEP
                }

                break;
            }

            case WM_RBUTTONDOWN:
            case WM_RBUTTONDBLCLK:
            {
                if (!(GuiData->Selection.dwFlags & CONSOLE_SELECTION_NOT_EMPTY))
                {
                    DoPaste = TRUE;
                }
                else
                {
                    CopySelection(GuiData, GuiData->ActiveBuffer, &ClipFormat, &ClipData);
                }

                /* Ignore the next mouse move event */
                GuiData->IgnoreNextMouseEvent = TRUE;
                break;
            }

            case WM_MOUSEMOVE:
            {
                if (!(GET_KEYSTATE_WPARAM(wParam) & MK_LBUTTON)) break;
                if (!(GuiData->Selection.dwFlags & CONSOLE_MOUSE_DOWN)) break;

                GuiData->dwSelectionCursor = PointToCoord(GuiData, lParam);
                UpdateSelection(GuiData, NULL, &GuiData->dwSelectionCursor);
                break;
            }

            default:
                DoDefault = TRUE; // FALSE;
                break;
        }

        /*
         * HACK FOR CORE-8394 (Part 1):
         *
         * It appears that when running ReactOS on VBox with Mouse Integration
         * enabled, the next mouse event coming after a button-down action is
         * a mouse-move. However it is NOT always a rule, so that we cannot use
         * the IgnoreNextMouseEvent flag to just "ignore" the next mouse event,
         * thinking it would always be a mouse-move event.
         *
         * To work around this problem (that should really be fixed in Win32k),
         * we use a second flag to ignore this possible next mouse move event.
         */
        switch (msg)
        {
            case WM_LBUTTONDOWN:
            case WM_MBUTTONDOWN:
            case WM_RBUTTONDOWN:
            case WM_XBUTTONDOWN:
                GuiData->HackCORE8394IgnoreNextMove = TRUE;
            default:
                break;
        }
    }
    else if (GetConsoleInputBufferMode(Console) & ENABLE_MOUSE_INPUT)
    {
        INPUT_RECORD er;
        WORD  wKeyState         = GET_KEYSTATE_WPARAM(wParam);
        DWORD dwButtonState     = 0;
        DWORD dwControlKeyState = 0;
        DWORD dwEventFlags      = 0;

        switch (msg)
        {
            case WM_LBUTTONDOWN:
                SetCapture(GuiData->hWindow);
                dwButtonState = FROM_LEFT_1ST_BUTTON_PRESSED;
                dwEventFlags  = 0;
                break;

            case WM_MBUTTONDOWN:
                SetCapture(GuiData->hWindow);
                dwButtonState = FROM_LEFT_2ND_BUTTON_PRESSED;
                dwEventFlags  = 0;
                break;

            case WM_RBUTTONDOWN:
                SetCapture(GuiData->hWindow);
                dwButtonState = RIGHTMOST_BUTTON_PRESSED;
                dwEventFlags  = 0;
                break;

            case WM_XBUTTONDOWN:
            {
                /* Get which X-button was pressed */
                WORD wButton = GET_XBUTTON_WPARAM(wParam);

                /* Check for X-button validity */
                if (wButton & ~(XBUTTON1 | XBUTTON2))
                {
                    DPRINT1("X-button 0x%04x invalid\n", wButton);
                    DoDefault = TRUE;
                    break;
                }

                SetCapture(GuiData->hWindow);
                dwButtonState = (wButton == XBUTTON1 ? FROM_LEFT_3RD_BUTTON_PRESSED
                                                     : FROM_LEFT_4TH_BUTTON_PRESSED);
                dwEventFlags  = 0;
                break;
            }

            case WM_LBUTTONUP:
                ReleaseCapture();
                dwButtonState = 0;
                dwEventFlags  = 0;
                break;

            case WM_MBUTTONUP:
                ReleaseCapture();
                dwButtonState = 0;
                dwEventFlags  = 0;
                break;

            case WM_RBUTTONUP:
                ReleaseCapture();
                dwButtonState = 0;
                dwEventFlags  = 0;
                break;

            case WM_XBUTTONUP:
            {
                /* Get which X-button was released */
                WORD wButton = GET_XBUTTON_WPARAM(wParam);

                /* Check for X-button validity */
                if (wButton & ~(XBUTTON1 | XBUTTON2))
                {
                    DPRINT1("X-button 0x%04x invalid\n", wButton);
                    /* Ok, just release the button anyway... */
                }

                ReleaseCapture();
                dwButtonState = 0;
                dwEventFlags  = 0;
                break;
            }

            case WM_LBUTTONDBLCLK:
                dwButtonState = FROM_LEFT_1ST_BUTTON_PRESSED;
                dwEventFlags  = DOUBLE_CLICK;
                break;

            case WM_MBUTTONDBLCLK:
                dwButtonState = FROM_LEFT_2ND_BUTTON_PRESSED;
                dwEventFlags  = DOUBLE_CLICK;
                break;

            case WM_RBUTTONDBLCLK:
                dwButtonState = RIGHTMOST_BUTTON_PRESSED;
                dwEventFlags  = DOUBLE_CLICK;
                break;

            case WM_XBUTTONDBLCLK:
            {
                /* Get which X-button was double-clicked */
                WORD wButton = GET_XBUTTON_WPARAM(wParam);

                /* Check for X-button validity */
                if (wButton & ~(XBUTTON1 | XBUTTON2))
                {
                    DPRINT1("X-button 0x%04x invalid\n", wButton);
                    DoDefault = TRUE;
                    break;
                }

                dwButtonState = (wButton == XBUTTON1 ? FROM_LEFT_3RD_BUTTON_PRESSED
                                                     : FROM_LEFT_4TH_BUTTON_PRESSED);
                dwEventFlags  = DOUBLE_CLICK;
                break;
            }

            case WM_MOUSEMOVE:
                dwButtonState = 0;
                dwEventFlags  = MOUSE_MOVED;
                break;

            case WM_MOUSEWHEEL:
                dwButtonState = GET_WHEEL_DELTA_WPARAM(wParam) << 16;
                dwEventFlags  = MOUSE_WHEELED;
                break;

            case WM_MOUSEHWHEEL:
                dwButtonState = GET_WHEEL_DELTA_WPARAM(wParam) << 16;
                dwEventFlags  = MOUSE_HWHEELED;
                break;

            default:
                DoDefault = TRUE;
                break;
        }

        /*
         * HACK FOR CORE-8394 (Part 1):
         *
         * It appears that when running ReactOS on VBox with Mouse Integration
         * enabled, the next mouse event coming after a button-down action is
         * a mouse-move. However it is NOT always a rule, so that we cannot use
         * the IgnoreNextMouseEvent flag to just "ignore" the next mouse event,
         * thinking it would always be a mouse-move event.
         *
         * To work around this problem (that should really be fixed in Win32k),
         * we use a second flag to ignore this possible next mouse move event.
         */
        switch (msg)
        {
            case WM_LBUTTONDOWN:
            case WM_MBUTTONDOWN:
            case WM_RBUTTONDOWN:
            case WM_XBUTTONDOWN:
                GuiData->HackCORE8394IgnoreNextMove = TRUE;
            default:
                break;
        }

        if (!DoDefault)
        {
            if (wKeyState & MK_LBUTTON)
                dwButtonState |= FROM_LEFT_1ST_BUTTON_PRESSED;
            if (wKeyState & MK_MBUTTON)
                dwButtonState |= FROM_LEFT_2ND_BUTTON_PRESSED;
            if (wKeyState & MK_RBUTTON)
                dwButtonState |= RIGHTMOST_BUTTON_PRESSED;
            if (wKeyState & MK_XBUTTON1)
                dwButtonState |= FROM_LEFT_3RD_BUTTON_PRESSED;
            if (wKeyState & MK_XBUTTON2)
                dwButtonState |= FROM_LEFT_4TH_BUTTON_PRESSED;

            if (GetKeyState(VK_RMENU) & KEY_PRESSED)
                dwControlKeyState |= RIGHT_ALT_PRESSED;
            if (GetKeyState(VK_LMENU) & KEY_PRESSED)
                dwControlKeyState |= LEFT_ALT_PRESSED;
            if (GetKeyState(VK_RCONTROL) & KEY_PRESSED)
                dwControlKeyState |= RIGHT_CTRL_PRESSED;
            if (GetKeyState(VK_LCONTROL) & KEY_PRESSED)
                dwControlKeyState |= LEFT_CTRL_PRESSED;
            if (GetKeyState(VK_SHIFT) & KEY_PRESSED)
                dwControlKeyState |= SHIFT_PRESSED;
            if (GetKeyState(VK_NUMLOCK) & KEY_TOGGLED)
                dwControlKeyState |= NUMLOCK_ON;
            if (GetKeyState(VK_SCROLL) & KEY_TOGGLED)
                dwControlKeyState |= SCROLLLOCK_ON;
            if (GetKeyState(VK_CAPITAL) & KEY_TOGGLED)
                dwControlKeyState |= CAPSLOCK_ON;
            /* See WM_CHAR MSDN documentation for instance */
            if (HIWORD(lParam) & KF_EXTENDED)
                dwControlKeyState |= ENHANCED_KEY;

            /* Send a mouse event */
            er.EventType = MOUSE_EVENT;
            er.Event.MouseEvent.dwMousePosition   = PointToCoord(GuiData, lParam);
            er.Event.MouseEvent.dwButtonState     = dwButtonState;
            er.Event.MouseEvent.dwControlKeyState = dwControlKeyState;
            er.Event.MouseEvent.dwEventFlags      = dwEventFlags;

            ConioProcessInputEvent(Console, &er);
        }
    }
    else
    {
        DoDefault = TRUE;
    }

    LeaveCriticalSection(&Console->Lock);

    /* The clipboard owner may be waiting for this console: never under its lock */
    PutClipboard(GuiData, ClipFormat, ClipData);
    if (DoPaste) PasteFromClipboard(GuiData);

Quit:
    if (!DoDefault)
        return 0;

    if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL)
    {
        INT   nBar;
        WORD  sbCode;
        // WORD  wKeyState = GET_KEYSTATE_WPARAM(wParam);
        SHORT wDelta    = GET_WHEEL_DELTA_WPARAM(wParam);

        if (msg == WM_MOUSEWHEEL)
            nBar = SB_VERT;
        else // if (msg == WM_MOUSEHWHEEL)
            nBar = SB_HORZ;

        // NOTE: We currently do not support zooming...
        // if (wKeyState & MK_CONTROL)

        // FIXME: For some reason our win32k does not set the key states
        // when sending WM_MOUSEWHEEL or WM_MOUSEHWHEEL ...
        // if (wKeyState & MK_SHIFT)
        if (GetKeyState(VK_SHIFT) & KEY_PRESSED)
            sbCode = (wDelta >= 0 ? SB_PAGEUP : SB_PAGEDOWN);
        else
            sbCode = (wDelta >= 0 ? SB_LINEUP : SB_LINEDOWN);

        OnScroll(GuiData, nBar, sbCode);
    }

    return DefWindowProcW(GuiData->hWindow, msg, wParam, lParam);
}


/*
 * Take the selection as clipboard data and clear it. The console must be
 * locked; the clipboard is set later, without the lock (PutClipboard).
 */
static VOID
CopySelection(PGUI_CONSOLE_DATA GuiData, PCONSOLE_SCREEN_BUFFER Buffer,
              PUINT Format, PHANDLE Data)
{
    *Format = 0;
    *Data = NULL;

    if (Buffer && (GuiData->Selection.dwFlags & CONSOLE_SELECTION_NOT_EMPTY))
    {
        if (GetType(Buffer) == TEXTMODE_BUFFER)
        {
            *Format = CF_UNICODETEXT;
            *Data = GuiCopyFromTextModeBuffer((PTEXTMODE_SCREEN_BUFFER)Buffer, GuiData);
        }
        else /* if (GetType(Buffer) == GRAPHICS_BUFFER) */
        {
            *Format = CF_BITMAP;
            *Data = GuiCopyFromGraphicsBuffer((PGRAPHICS_SCREEN_BUFFER)Buffer, GuiData);
        }
    }

    /* Clear the selection */
    UpdateSelection(GuiData, NULL, NULL);
}

/* The console must not be locked: the clipboard calls can wait for its owner */
static VOID
PutClipboard(PGUI_CONSOLE_DATA GuiData, UINT Format, HANDLE Data)
{
    if (!Data) return;

    if (OpenClipboard(GuiData->hWindow))
    {
        EmptyClipboard();
        if (SetClipboardData(Format, Data)) Data = NULL;
        CloseClipboard();
    }

    if (Data)
    {
        if (Format == CF_BITMAP) DeleteObject(Data);
        else GlobalFree(Data);
    }
}

/* The console must not be locked: the clipboard calls can wait for its owner */
static VOID
PasteFromClipboard(PGUI_CONSOLE_DATA GuiData)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    PWCHAR Text = NULL;
    HANDLE hData;
    LPWSTR pszText;
    SIZE_T Length;

    if (!OpenClipboard(GuiData->hWindow)) return;
    hData = GetClipboardData(CF_UNICODETEXT);
    if (hData && (pszText = GlobalLock(hData)))
    {
        /* The clipboard text need not be NUL-terminated: stay inside the block */
        Length = ConGetBoundedTextLength(pszText, GlobalSize(hData));
        Text = ConsoleAllocHeap(0, (Length + 1) * sizeof(WCHAR));
        if (Text)
        {
            RtlCopyMemory(Text, pszText, Length * sizeof(WCHAR));
            Text[Length] = UNICODE_NULL;
        }
        GlobalUnlock(hData);
    }
    CloseClipboard();
    if (!Text) return;

    DPRINT("Got data <%S> from clipboard\n", Text);
    if (ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE))
    {
        /* Pasting into a graphics screen buffer is not implemented */
        if (GuiData->ActiveBuffer && GetType(GuiData->ActiveBuffer) == TEXTMODE_BUFFER)
            PasteText(Console, Text, wcslen(Text));
        LeaveCriticalSection(&Console->Lock);
    }
    ConsoleFreeHeap(Text);
}

static VOID
OnGetMinMaxInfo(PGUI_CONSOLE_DATA GuiData, PMINMAXINFO minMaxInfo)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    PCONSOLE_SCREEN_BUFFER ActiveBuffer;
    DWORD windx, windy;
    UINT  WidthUnit, HeightUnit;

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) return;

    ActiveBuffer = GuiData->ActiveBuffer;

    GetScreenBufferSizeUnits(ActiveBuffer, GuiData, &WidthUnit, &HeightUnit);

    windx = CONGUI_MIN_WIDTH  * WidthUnit  + 2 * (GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXEDGE));
    windy = CONGUI_MIN_HEIGHT * HeightUnit + 2 * (GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CYEDGE)) + GetSystemMetrics(SM_CYCAPTION);

    minMaxInfo->ptMinTrackSize.x = windx;
    minMaxInfo->ptMinTrackSize.y = windy;

    windx = (ActiveBuffer->ScreenBufferSize.X) * WidthUnit  + 2 * (GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXEDGE));
    windy = (ActiveBuffer->ScreenBufferSize.Y) * HeightUnit + 2 * (GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CYEDGE)) + GetSystemMetrics(SM_CYCAPTION);

    if (ActiveBuffer->ViewSize.X < ActiveBuffer->ScreenBufferSize.X) windy += GetSystemMetrics(SM_CYHSCROLL); // Window currently has a horizontal scrollbar
    if (ActiveBuffer->ViewSize.Y < ActiveBuffer->ScreenBufferSize.Y) windx += GetSystemMetrics(SM_CXVSCROLL); // Window currently has a vertical scrollbar

    /*
     * The window may get wider than the screen buffer: the buffer then follows the window (see OnSize).
     * It is not wider than the largest console window.
     */
    if (GetType(ActiveBuffer) == TEXTMODE_BUFFER)
    {
        COORD Largest = {0, 0};

        TermGetLargestConsoleWindowSize((PCONSOLE)Console, &Largest);
        if (Largest.X > (SHORT)ActiveBuffer->ScreenBufferSize.X)
        {
            windx = Largest.X * WidthUnit + 2 * (GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXEDGE));
            if (ActiveBuffer->ViewSize.Y < ActiveBuffer->ScreenBufferSize.Y) windx += GetSystemMetrics(SM_CXVSCROLL);
        }
    }

    minMaxInfo->ptMaxTrackSize.x = windx;
    minMaxInfo->ptMaxTrackSize.y = windy;

    LeaveCriticalSection(&Console->Lock);
}

/*
 * The user let go of the window frame: a window that is narrower than the buffer it was dragged to narrows the
 * buffer once, to the width the drag ended at, and the text is re-wrapped to it (ConioResizeBuffer). Only a narrow
 * that was recorded for the buffer as it still is applies: a program that set a size, or switched the active buffer,
 * since the window was resized has cancelled it.
 */
static VOID
OnExitSizeMove(PGUI_CONSOLE_DATA GuiData)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    PCONSOLE_SCREEN_BUFFER Buff;
    SHORT Chars = GuiData->PendingNarrowChars;

    GuiData->InSizeMove = FALSE;
    GuiData->PendingNarrowChars = 0;
    if (Chars <= 0) return;

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) return;

    Buff = GuiData->ActiveBuffer;
    if (!GuiData->WindowSizeLock && !GuiData->GuiInfo.FullScreen && Buff && Buff == GuiData->PendingNarrowBuffer &&
        GetType(Buff) == TEXTMODE_BUFFER &&
        Buff->ScreenBufferSize.X == GuiData->PendingNarrowFrom && Chars < Buff->ScreenBufferSize.X)
    {
        COORD NewSize;
        CONWND_GEOMETRY Geo;

        GuiData->WindowSizeLock = TRUE;
        NewSize.X = Chars;
        NewSize.Y = Buff->ScreenBufferSize.Y;
        /* The buffer is never narrower than the view: the view narrows first */
        if (NewSize.X < Buff->ViewSize.X)
            Buff->ViewSize.X = NewSize.X;
        if (!NT_SUCCESS(ConioResizeBuffer((PCONSOLE)Console, (PTEXTMODE_SCREEN_BUFFER)Buff, NewSize)))
            DPRINT1("Cannot change the screen buffer to %d columns\n", NewSize.X);
        ClearSelectionOnWidthChange(GuiData);
        if (Buff->ViewOrigin.X > Buff->ScreenBufferSize.X - Buff->ViewSize.X)
            Buff->ViewOrigin.X = Buff->ScreenBufferSize.X - Buff->ViewSize.X;
        GetConWndGeometry(GuiData, Buff, &Geo);
        ResizeConWnd(GuiData, &Geo);
        InvalidateRect(GuiData->hWindow, NULL, TRUE);
        GuiData->WindowSizeLock = FALSE;
    }

    LeaveCriticalSection(&Console->Lock);
}

/* The width in characters a size message gives the window (what OnSize derives from it) */
static DWORD
WindowCharsOfSizeMessage(PGUI_CONSOLE_DATA GuiData, PCONSOLE_SCREEN_BUFFER Buff, LPARAM lParam)
{
    DWORD windx = LOWORD(lParam), charx;
    UINT WidthUnit, HeightUnit;
    COORD Largest = {0, 0};

    GetScreenBufferSizeUnits(Buff, GuiData, &WidthUnit, &HeightUnit);
    if (Buff->ViewSize.Y < Buff->ScreenBufferSize.Y) windx += GetSystemMetrics(SM_CXVSCROLL);
    charx = windx / (int)WidthUnit;
    if ((windx % WidthUnit) >= (WidthUnit / 2)) ++charx;
    TermGetLargestConsoleWindowSize((PCONSOLE)GuiData->Console, &Largest);
    if (Largest.X > 0 && charx > (DWORD)Largest.X) charx = Largest.X;
    return charx;
}

static VOID
OnSize(PGUI_CONSOLE_DATA GuiData, WPARAM wParam, LPARAM lParam)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    BOOL WindowNarrower = FALSE;
    BOOL WindowStale = FALSE, WindowFirst = FALSE;

    /* Do nothing if the window is hidden */
    if (!GuiData->IsWindowVisible || IsIconic(GuiData->hWindow)) return;

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) return;

    /*
     * The window is narrower than it was at the previous size message: whoever made it so (the user, a program through
     * SetWindowPos), not the console asking for a width the screen cannot give. A window that the console resized
     * itself (the lock is held) and the full screen switch only set the width that the next message is compared with.
     */
    if ((wParam == SIZE_RESTORED || wParam == SIZE_MAXIMIZED) && GuiData->ActiveBuffer &&
        GetType(GuiData->ActiveBuffer) == TEXTMODE_BUFFER)
    {
        DWORD Seen = WindowCharsOfSizeMessage(GuiData, GuiData->ActiveBuffer, lParam);

        if (GuiData->LastWindowChars != 0 && Seen < (DWORD)GuiData->LastWindowChars &&
            !GuiData->WindowSizeLock && !GuiData->GuiInfo.FullScreen)
            WindowNarrower = TRUE;
        GuiData->LastWindowChars = GuiData->GuiInfo.FullScreen ? 0 : (SHORT)min(Seen, (DWORD)0x7FFF);
    }

    if (!GuiData->WindowSizeLock &&
        (wParam == SIZE_RESTORED || wParam == SIZE_MAXIMIZED || wParam == SIZE_MINIMIZED))
    {
        PCONSOLE_SCREEN_BUFFER Buff = GuiData->ActiveBuffer;
        DWORD windx, windy, charx, chary;
        UINT  WidthUnit, HeightUnit;

        GetScreenBufferSizeUnits(Buff, GuiData, &WidthUnit, &HeightUnit);

        GuiData->WindowSizeLock = TRUE;

        /*
         * A program may change the buffer or the window while a size message is on its way (the window of a console
         * that was just created is shown, with the console's default size, after the program set a narrower buffer).
         * The message then carries the size of the window from before, the window thread is about to resize the
         * window to what the console now asks for (GUI_WORK_RESIZE is pending), and the message must not widen the
         * buffer the program set: Windows keeps the width a program set.
         */
        WindowStale = (GuiData->PendingWork & GUI_WORK_RESIZE) != 0;

        /*
         * The same for the first size message after the window was shown: the console may have asked for a new size
         * while the window was hidden, and that request was consumed without a window to resize. A size loop of the
         * user and a maximize are the user's at once.
         */
        if (!(GuiData->NarrowReady && GuiData->ShownSizeSeen) && !GuiData->InSizeMove && wParam != SIZE_MAXIMIZED)
            WindowFirst = TRUE;
        if (GuiData->NarrowReady)
            GuiData->ShownSizeSeen = TRUE;

        windx = LOWORD(lParam);
        windy = HIWORD(lParam);

        /* Compensate for existing scroll bars (because lParam values do not accommodate scroll bar) */
        if (Buff->ViewSize.X < Buff->ScreenBufferSize.X) windy += GetSystemMetrics(SM_CYHSCROLL); // Window currently has a horizontal scrollbar
        if (Buff->ViewSize.Y < Buff->ScreenBufferSize.Y) windx += GetSystemMetrics(SM_CXVSCROLL); // Window currently has a vertical scrollbar

        charx = windx / (int)WidthUnit ;
        chary = windy / (int)HeightUnit;

        /* Character alignment (round size up or down) */
        if ((windx % WidthUnit ) >= (WidthUnit  / 2)) ++charx;
        if ((windy % HeightUnit) >= (HeightUnit / 2)) ++chary;

        /* Compensate for added scroll bars in window */
        if (Buff->ViewSize.X < Buff->ScreenBufferSize.X) windy -= GetSystemMetrics(SM_CYHSCROLL); // Window will have a horizontal scroll bar
        if (Buff->ViewSize.Y < Buff->ScreenBufferSize.Y) windx -= GetSystemMetrics(SM_CXVSCROLL); // Window will have a vertical scroll bar

        charx = windx / (int)WidthUnit ;
        chary = windy / (int)HeightUnit;

        /* Character alignment (round size up or down) */
        if ((windx % WidthUnit ) >= (WidthUnit  / 2)) ++charx;
        if ((windy % HeightUnit) >= (HeightUnit / 2)) ++chary;

        /*
         * The view is never larger than the largest console window the console reports. A size message of a window
         * that was created larger than that (the default 120x30 window on a small screen) can arrive after the
         * view has been cut to the largest window and would give the larger view back for a moment.
         */
        {
            COORD Largest = {0, 0};

            TermGetLargestConsoleWindowSize((PCONSOLE)Console, &Largest);
            if (Largest.X > 0 && charx > (DWORD)Largest.X) charx = Largest.X;
            if (Largest.Y > 0 && chary > (DWORD)Largest.Y) chary = Largest.Y;
        }

        /*
         * The screen buffer follows the width of the window, as Windows does, and the text is re-wrapped to it
         * (ConioResizeBuffer): a wider window widens the buffer, a window that the user made narrower than
         * the console had set it narrows it, even when the buffer was wider than the window already (measured on Windows 10: a
         * 300 column buffer is cut to the window width). A size message that is not narrower than the width the console set
         * the window to (the default 120 columns on a small screen, the transitional sizes while the console leaves full
         * screen) leaves the buffer as it is. The program is told with one WINDOW_BUFFER_SIZE_EVENT. A change of the height alone changes
         * nothing in the buffer. The width is bounded here: a size message is not trusted to be a width a SHORT can hold.
         */
        if (!GuiData->GuiInfo.FullScreen && GetType(Buff) == TEXTMODE_BUFFER && !WindowStale && !WindowFirst &&
            charx > 0 && charx <= (DWORD)0x7FFF && charx > (DWORD)Buff->ScreenBufferSize.X)
        {
            COORD NewSize;

            NewSize.X = (SHORT)charx;
            NewSize.Y = Buff->ScreenBufferSize.Y;
            if (!NT_SUCCESS(ConioResizeBuffer((PCONSOLE)Console, (PTEXTMODE_SCREEN_BUFFER)Buff, NewSize)))
                DPRINT1("Cannot change the screen buffer to %d columns\n", NewSize.X);
            ClearSelectionOnWidthChange(GuiData);
        }

        /*
         * A window that is made narrower than the buffer narrows the buffer, as Windows does even when the buffer
         * was wider than the window already (measured: a 300 column buffer in a window of 80 columns, the window made
         * 20 columns narrower: 60 columns). Only a size message that made the window narrower than it was counts (the
         * width the console asked for and the screen did not give is not a narrowing), and the window must have been shown
         * (the sizes a window comes out with while it is created are not the user's). Inside the user's size loop the narrow is
         * recorded and applied once, when the loop ends (OnExitSizeMove); a size message outside of it applies at once.
         * A size the program sets through the API never narrows anything: it is not a size message.
         */
        if (!GuiData->GuiInfo.FullScreen && GuiData->NarrowReady && GetType(Buff) == TEXTMODE_BUFFER &&
            charx > 0 && charx <= (DWORD)0x7FFF && charx < (DWORD)Buff->ScreenBufferSize.X && WindowNarrower)
        {
            if (GuiData->InSizeMove)
            {
                GuiData->PendingNarrowChars  = (SHORT)charx;
                GuiData->PendingNarrowBuffer = Buff;
                GuiData->PendingNarrowFrom   = Buff->ScreenBufferSize.X;
            }
            else
            {
                COORD NewSize;

                NewSize.X = (SHORT)charx;
                NewSize.Y = Buff->ScreenBufferSize.Y;
                if (NewSize.X < Buff->ViewSize.X)
                    Buff->ViewSize.X = NewSize.X;
                if (!NT_SUCCESS(ConioResizeBuffer((PCONSOLE)Console, (PTEXTMODE_SCREEN_BUFFER)Buff, NewSize)))
                    DPRINT1("Cannot change the screen buffer to %d columns\n", NewSize.X);
                ClearSelectionOnWidthChange(GuiData);
            }
        }
        else
        {
            GuiData->PendingNarrowChars = 0;
        }

        /*
         * Resize window (the view of a full screen console is set by the switch, see SwitchFullScreen).
         * A size message whose client area holds no character cell (sent by a program, or a size set
         * without the size checks) leaves the view as it is: the view is at least one cell.
         */
        if (!GuiData->GuiInfo.FullScreen && !WindowStale && charx > 0 && chary > 0 &&
            ((charx != Buff->ViewSize.X) || (chary != Buff->ViewSize.Y)))
        {
            /* The first message of a shown window may make the view smaller (the screen cannot hold it), never larger */
            if (WindowFirst)
            {
                if (charx > (DWORD)Buff->ViewSize.X) charx = Buff->ViewSize.X;
                if (chary > (DWORD)Buff->ViewSize.Y) chary = Buff->ViewSize.Y;
            }
            Buff->ViewSize.X = (charx <= (DWORD)Buff->ScreenBufferSize.X) ? charx : Buff->ScreenBufferSize.X;
            Buff->ViewSize.Y = (chary <= (DWORD)Buff->ScreenBufferSize.Y) ? chary : Buff->ScreenBufferSize.Y;
        }

        {
            CONWND_GEOMETRY Geo;
            GetConWndGeometry(GuiData, Buff, &Geo);
            ResizeConWnd(GuiData, &Geo);
        }

        /* Adjust the start of the visible area if we are attempting to show nonexistent areas */
        if ((Buff->ScreenBufferSize.X - Buff->ViewOrigin.X) < Buff->ViewSize.X) Buff->ViewOrigin.X = Buff->ScreenBufferSize.X - Buff->ViewSize.X;
        if ((Buff->ScreenBufferSize.Y - Buff->ViewOrigin.Y) < Buff->ViewSize.Y) Buff->ViewOrigin.Y = Buff->ScreenBufferSize.Y - Buff->ViewSize.Y;
        InvalidateRect(GuiData->hWindow, NULL, TRUE);

        GuiData->WindowSizeLock = FALSE;
    }

    LeaveCriticalSection(&Console->Lock);
}

static VOID
OnMove(PGUI_CONSOLE_DATA GuiData)
{
    RECT rcWnd;

    // TODO: Simplify the code.
    // See: GuiConsoleNotifyWndProc() PM_CREATE_CONSOLE.

    /* Retrieve our real position */
    GetWindowRect(GuiData->hWindow, &rcWnd);
    GuiData->GuiInfo.WindowOrigin.x = rcWnd.left;
    GuiData->GuiInfo.WindowOrigin.y = rcWnd.top;
}

/* The header of a drop block (DROPFILES of shlobj.h) */
typedef struct _CONWND_DROPFILES
{
    DWORD pFiles;   /* offset of the file list from the start of the block */
    POINT pt;
    BOOL fNC;
    BOOL fWide;     /* the names are WCHAR */
} CONWND_DROPFILES;

/*
 * A drop block of this process with the first name of the drop block hBlock only, as WCHAR, at most MAX_PATH
 * characters (a longer name is cut there). The name is taken only when hBlock holds a whole header, its file list
 * starts after the header and inside the block, and the first name ends inside the block; otherwise the new block
 * has an empty name. NULL if no block can be made.
 */
static HGLOBAL
MakeFirstNameBlock(HGLOBAL hBlock)
{
    SIZE_T Size = GlobalSize(hBlock), Left, Count = 0, i;
    const CONWND_DROPFILES *Drop;
    const BYTE *Name;
    WCHAR Path[MAX_PATH + 1];
    CONWND_DROPFILES *NewDrop;
    HGLOBAL hNew;
    BOOL Ended = FALSE;

    Path[0] = UNICODE_NULL;
    Drop = (Size >= sizeof(CONWND_DROPFILES)) ? GlobalLock(hBlock) : NULL;
    if (Drop != NULL)
    {
        if (Drop->pFiles >= sizeof(CONWND_DROPFILES) && Drop->pFiles < Size)
        {
            Name = (const BYTE*)Drop + Drop->pFiles;
            Left = Size - Drop->pFiles;
            if (Drop->fWide)
            {
                for (i = 0; i + 1 < Left; i += sizeof(WCHAR))
                {
                    WCHAR Char = (WCHAR)(Name[i] | (Name[i + 1] << 8));
                    if (Char == UNICODE_NULL) { Ended = TRUE; break; }
                    if (Count < MAX_PATH) Path[Count++] = Char;
                }
                Path[Ended ? Count : 0] = UNICODE_NULL;
            }
            else
            {
                for (i = 0; i < Left; ++i)
                {
                    if (Name[i] == 0) { Ended = TRUE; break; }
                }
                /* The ANSI name is converted as DragQueryFileW does it, cut at MAX_PATH characters */
                if (Ended && i > 0)
                {
                    Count = MultiByteToWideChar(CP_ACP, 0, (LPCSTR)Name, (int)i, Path, MAX_PATH);
                    if (Count == 0)
                    {
                        /* Longer than MAX_PATH characters: the first MAX_PATH of them */
                        Count = MultiByteToWideChar(CP_ACP, 0, (LPCSTR)Name, (int)min(i, MAX_PATH), Path, MAX_PATH);
                    }
                }
                Path[min(Count, MAX_PATH)] = UNICODE_NULL;
            }
        }
        GlobalUnlock(hBlock);
    }

    Count = wcslen(Path);
    hNew = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT,
                       sizeof(CONWND_DROPFILES) + (Count + 2) * sizeof(WCHAR));
    if (hNew == NULL) return NULL;
    NewDrop = GlobalLock(hNew);
    if (NewDrop == NULL)
    {
        GlobalFree(hNew);
        return NULL;
    }
    NewDrop->pFiles = sizeof(CONWND_DROPFILES);
    NewDrop->fWide = TRUE;
    RtlCopyMemory(NewDrop + 1, Path, Count * sizeof(WCHAR));
    GlobalUnlock(hNew);
    return hNew;
}

/*
 * WM_COPYGLOBALDATA: USER has copied the file names of a drop from the dropping process into a new movable block of
 * this process, and the dropping process posts WM_DROPFILES with the answer next. The window keeps only the first
 * name, in a small block of its own (MakeFirstNameBlock), and frees USER's block at once; the small block is the
 * answer, so the drop is posted with it, and it is kept so the drop can be recognised. At most GUI_DROP_BLOCKS_MAX
 * blocks are kept: the oldest (never posted) is freed to make room.
 */
static HGLOBAL
OnCopyGlobalData(PGUI_CONSOLE_DATA GuiData, HGLOBAL hBlock)
{
    HGLOBAL hFirst;

    if (hBlock == NULL) return NULL;

    hFirst = MakeFirstNameBlock(hBlock);
    GlobalFree(hBlock);
    if (hFirst == NULL) return NULL;

    if (GuiData->DropBlockCount == GUI_DROP_BLOCKS_MAX)
    {
        GlobalFree(GuiData->DropBlocks[0]);
        RtlMoveMemory(&GuiData->DropBlocks[0], &GuiData->DropBlocks[1],
                      (GUI_DROP_BLOCKS_MAX - 1) * sizeof(GuiData->DropBlocks[0]));
        GuiData->DropBlocks[--GuiData->DropBlockCount] = NULL;
    }
    GuiData->DropBlocks[GuiData->DropBlockCount++] = hFirst;
    return hFirst;
}

/* Remove hBlock from the kept drop blocks; FALSE if it is not one of them */
static BOOL
TakeDropBlock(PGUI_CONSOLE_DATA GuiData, HGLOBAL hBlock)
{
    UINT i;

    for (i = 0; i < GuiData->DropBlockCount; ++i)
    {
        if (GuiData->DropBlocks[i] != hBlock) continue;

        RtlMoveMemory(&GuiData->DropBlocks[i], &GuiData->DropBlocks[i + 1],
                      (GuiData->DropBlockCount - i - 1) * sizeof(GuiData->DropBlocks[0]));
        GuiData->DropBlocks[--GuiData->DropBlockCount] = NULL;
        return TRUE;
    }
    return FALSE;
}

static VOID
OnDropFiles(PGUI_CONSOLE_DATA GuiData, HDROP hDrop)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    LPWSTR pszPath;
    WCHAR szPath[MAX_PATH + 2];

    /*
     * Only a block the window made itself for a drop onto it (OnCopyGlobalData) is taken; anything else is not read
     * or freed. That block holds the first name only, at most MAX_PATH characters.
     */
    if (!TakeDropBlock(GuiData, (HGLOBAL)hDrop)) return;

    szPath[0] = L'"';
    szPath[1] = UNICODE_NULL;

    DragQueryFileW(hDrop, 0, &szPath[1], ARRAYSIZE(szPath) - 1);
    DragFinish(hDrop);

    if (wcschr(&szPath[1], L' ') != NULL)
    {
        StringCchCatW(szPath, ARRAYSIZE(szPath), L"\"");
        pszPath = szPath;
    }
    else
    {
        pszPath = &szPath[1];
    }

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) return;
    PasteText(Console, pszPath, wcslen(pszPath));
    LeaveCriticalSection(&Console->Lock);
}

/*
// HACK: This functionality is standard for general scrollbars. Don't add it by hand.

VOID
GuiConsoleHandleScrollbarMenu(VOID)
{
    HMENU hMenu;

    hMenu = CreatePopupMenu();
    if (hMenu == NULL)
    {
        DPRINT("CreatePopupMenu failed\n");
        return;
    }

    //InsertItem(hMenu, MIIM_STRING, MIIM_ID | MIIM_FTYPE | MIIM_STRING, 0, NULL, IDS_SCROLLHERE);
    //InsertItem(hMenu, MFT_SEPARATOR, MIIM_FTYPE, 0, NULL, -1);
    //InsertItem(hMenu, MIIM_STRING, MIIM_ID | MIIM_FTYPE | MIIM_STRING, 0, NULL, IDS_SCROLLTOP);
    //InsertItem(hMenu, MIIM_STRING, MIIM_ID | MIIM_FTYPE | MIIM_STRING, 0, NULL, IDS_SCROLLBOTTOM);
    //InsertItem(hMenu, MFT_SEPARATOR, MIIM_FTYPE, 0, NULL, -1);
    //InsertItem(hMenu, MIIM_STRING, MIIM_ID | MIIM_FTYPE | MIIM_STRING, 0, NULL, IDS_SCROLLPAGE_UP);
    //InsertItem(hMenu, MIIM_STRING, MIIM_ID | MIIM_FTYPE | MIIM_STRING, 0, NULL, IDS_SCROLLPAGE_DOWN);
    //InsertItem(hMenu, MFT_SEPARATOR, MIIM_FTYPE, 0, NULL, -1);
    //InsertItem(hMenu, MIIM_STRING, MIIM_ID | MIIM_FTYPE | MIIM_STRING, 0, NULL, IDS_SCROLLUP);
    //InsertItem(hMenu, MIIM_STRING, MIIM_ID | MIIM_FTYPE | MIIM_STRING, 0, NULL, IDS_SCROLLDOWN);
}
*/

HBITMAP
CreateFrameBufferBitmap(HDC hDC, int width, int height)
{
    BITMAPINFO bmi;
    ZeroMemory(&bmi, sizeof(BITMAPINFO));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = GetDeviceCaps(hDC, BITSPIXEL);
    bmi.bmiHeader.biCompression = BI_RGB;
    return CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, NULL, NULL, 0);
}

static LRESULT
ConWndMessage(PGUI_CONSOLE_DATA GuiData, HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

static LRESULT CALLBACK
ConWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    LRESULT Result;
    PGUI_CONSOLE_DATA GuiData = NULL;

    /*
     * - If it's the first time we create a window for the terminal,
     *   just initialize it and return.
     *
     * - If we are destroying the window, just do it and return.
     */
    if (msg == WM_NCCREATE)
    {
        /*
         * Only the creation the input thread makes itself: not a message another thread sent, and the creation
         * parameter is window data this thread is creating a window for right now. Anything else creates nothing.
         */
        if (GuiInForeignSend() || lParam == 0 ||
            !GuiIsCreatingWindowHere(((LPCREATESTRUCTW)lParam)->lpCreateParams))
        {
            return FALSE;
        }
        return (LRESULT)OnNcCreate(hWnd, (LPCREATESTRUCTW)lParam);
    }
    else if (msg == WM_NCDESTROY)
    {
        /*
         * Only the destruction the input thread makes itself (window data set by OnNcCreate is ours): a message sent
         * or posted by anyone else changes nothing. That is the input thread's own DestroyWindow, or USER ending
         * the window inside the thread's own CreateWindowExW when the creation fails after WM_NCCREATE (the window
         * data is then still the one this thread is creating a window for)
         */
        if (GuiInForeignSend()) return 0;
        GuiData = (PGUI_CONSOLE_DATA)GetWindowLongPtrW(hWnd, GWLP_USERDATA);
        if (GuiData && !GuiData->WindowDestroying && !GuiIsCreatingWindowHere(GuiData)) return 0;
        return OnNcDestroy(hWnd);
    }

    /*
     * Now the terminal window is initialized.
     * Get the terminal data via the window's data.
     * If there is no data, just go away.
     */
    GuiData = GuiGetGuiData(hWnd);
    if (GuiData == NULL) return DefWindowProcW(hWnd, msg, wParam, lParam);

    // TEMPORARY HACK until all of the functions can deal with a NULL GuiData->ActiveBuffer ...
    if (GuiData->ActiveBuffer == NULL) return DefWindowProcW(hWnd, msg, wParam, lParam);

    /* The input thread keeps the window and its data until this call has returned */
    GuiData->InputThreadUse++;
    Result = ConWndMessage(GuiData, hWnd, msg, wParam, lParam);
    GuiData->InputThreadUse--;

    return Result;
}

static LRESULT
ConWndMessage(PGUI_CONSOLE_DATA GuiData, HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    LRESULT Result = 0;
    PCONSRV_CONSOLE Console;

    /*
     * Just retrieve a pointer to the console in case somebody needs it.
     * It is not NULL because it was checked in GuiGetGuiData.
     * Each helper function which needs the console has to validate and lock it.
     */
    Console = GuiData->Console;

    /* We have a console, start message dispatching */
    switch (msg)
    {
        case WM_ACTIVATE:
            OnActivate(GuiData, wParam);
            break;

        case WM_CLOSE:
            if (OnClose(GuiData)) goto Default;
            break;

        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
            OnPaint(GuiData);
            break;

        case WM_TIMER:
            OnTimer(GuiData);
            break;

        case WM_ENTERSIZEMOVE:
            GuiData->InSizeMove = TRUE;
            GuiData->PendingNarrowChars = 0;
            break;

        case WM_EXITSIZEMOVE:
            OnExitSizeMove(GuiData);
            break;

        case WM_SHOWWINDOW:
            if (wParam) GuiData->NarrowReady = TRUE;
            goto Default;

        case WM_PALETTECHANGED:
        {
            DPRINT("WM_PALETTECHANGED called\n");

            /*
             * Protects against infinite loops:
             * "... A window that receives this message must not realize
             * its palette, unless it determines that wParam does not contain
             * its own window handle." (WM_PALETTECHANGED description - MSDN)
             *
             * This message is sent to all windows, including the one that
             * changed the system palette and caused this message to be sent.
             * The wParam of this message contains the handle of the window
             * that caused the system palette to change. To avoid an infinite
             * loop, care must be taken to check that the wParam of this message
             * does not match the window's handle.
             */
            if ((HWND)wParam == hWnd) break;

            DPRINT("WM_PALETTECHANGED ok\n");
            OnPaletteChanged(GuiData);
            DPRINT("WM_PALETTECHANGED quit\n");
            break;
        }

        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_CHAR:
        case WM_DEADCHAR:
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
        case WM_SYSCHAR:
        case WM_SYSDEADCHAR:
        {
            /* Detect Alt-Enter presses and switch back and forth to fullscreen mode */
            if (msg == WM_SYSKEYDOWN && (HIWORD(lParam) & KF_ALTDOWN) && wParam == VK_RETURN)
            {
                /* Switch only at first Alt-Enter press, and ignore subsequent key repetitions */
                if ((HIWORD(lParam) & (KF_UP | KF_REPEAT)) != KF_REPEAT)
                    GuiConsoleSwitchFullScreen(GuiData);

                break;
            }
            /* Detect Alt-Esc/Space/Tab/F4 presses defer to DefWindowProc (Alt-F4 posts SC_CLOSE) */
            if ( (HIWORD(lParam) & KF_ALTDOWN) && (wParam == VK_ESCAPE || wParam == VK_SPACE || wParam == VK_TAB || wParam == VK_F4))
            {
                return DefWindowProcW(hWnd, msg, wParam, lParam);
            }
            /* Detect Alt+Shift */
            if (wParam == VK_SHIFT && (msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP))
            {
                return DefWindowProcW(hWnd, msg, wParam, lParam);
            }

            OnKey(GuiData, msg, wParam, lParam);
            break;
        }

        case WM_SETCURSOR:
        {
            /* Do nothing if the window is hidden */
            if (!GuiData->IsWindowVisible) goto Default;

            /*
             * The message was sent because we are manually triggering a change.
             * Check whether the mouse is indeed present on this console window
             * and take appropriate decisions.
             */
            if (wParam == -1 && lParam == -1)
            {
                POINT mouseCoords;
                HWND  hWndHit;

                /* Get the placement of the mouse */
                GetCursorPos(&mouseCoords);

                /* On which window is placed the mouse ? */
                hWndHit = WindowFromPoint(mouseCoords);

                /* It's our window. Perform the hit-test to be used later on. */
                if (hWndHit == hWnd)
                {
                    wParam = (WPARAM)hWnd;
                    lParam = DefWindowProcW(hWndHit, WM_NCHITTEST, 0,
                                            MAKELPARAM(mouseCoords.x, mouseCoords.y));
                }
            }

            /* Set the mouse cursor only when we are in the client area */
            if ((HWND)wParam == hWnd && LOWORD(lParam) == HTCLIENT)
            {
                if (GuiData->MouseCursorRefCount >= 0)
                {
                    /* Show the cursor */
                    SetCursor(GuiData->hCursor);
                }
                else
                {
                    /* Hide the cursor if the reference count is negative */
                    SetCursor(NULL);
                }
                return TRUE;
            }
            else
            {
                goto Default;
            }
        }

        case WM_LBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_XBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_MBUTTONUP:
        case WM_RBUTTONUP:
        case WM_XBUTTONUP:
        case WM_LBUTTONDBLCLK:
        case WM_MBUTTONDBLCLK:
        case WM_RBUTTONDBLCLK:
        case WM_XBUTTONDBLCLK:
        case WM_MOUSEMOVE:
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
        {
            Result = OnMouse(GuiData, msg, wParam, lParam);
            break;
        }

        case WM_HSCROLL:
            OnScroll(GuiData, SB_HORZ, LOWORD(wParam));
            break;

        case WM_VSCROLL:
            OnScroll(GuiData, SB_VERT, LOWORD(wParam));
            break;

        case WM_CONTEXTMENU:
        {
            /* Do nothing if the window is hidden */
            if (!GuiData->IsWindowVisible) break;

            if (DefWindowProcW(hWnd /*GuiData->hWindow*/, WM_NCHITTEST, 0, lParam) == HTCLIENT)
            {
                HMENU hMenu = CreatePopupMenu();
                if (hMenu != NULL)
                {
                    AppendMenuItems(hMenu, GuiConsoleEditMenuItems);
                    TrackPopupMenuEx(hMenu,
                                     TPM_RIGHTBUTTON,
                                     GET_X_LPARAM(lParam),
                                     GET_Y_LPARAM(lParam),
                                     hWnd,
                                     NULL);
                    DestroyMenu(hMenu);
                }
                break;
            }
            else
            {
                goto Default;
            }
        }

        case WM_INITMENU:
        {
            HMENU hMenu = (HMENU)wParam;
            if (hMenu != NULL)
            {
                /* Enable or disable the Close menu item */
                EnableMenuItem(hMenu, SC_CLOSE, MF_BYCOMMAND |
                               (GuiData->IsCloseButtonEnabled ? MF_ENABLED : MF_GRAYED));

                /* Enable or disable the Copy and Paste items */
                EnableMenuItem(hMenu, ID_SYSTEM_EDIT_COPY , MF_BYCOMMAND |
                               ((GuiData->Selection.dwFlags & CONSOLE_SELECTION_IN_PROGRESS) &&
                                (GuiData->Selection.dwFlags & CONSOLE_SELECTION_NOT_EMPTY) ? MF_ENABLED : MF_GRAYED));
                // FIXME: Following whether the active screen buffer is text-mode
                // or graphics-mode, search for CF_UNICODETEXT or CF_BITMAP formats.
                EnableMenuItem(hMenu, ID_SYSTEM_EDIT_PASTE, MF_BYCOMMAND |
                               (!(GuiData->Selection.dwFlags & CONSOLE_SELECTION_IN_PROGRESS) &&
                                IsClipboardFormatAvailable(CF_UNICODETEXT) ? MF_ENABLED : MF_GRAYED));
            }

            SendMenuEvent(Console, WM_INITMENU);
            break;
        }

        case WM_MENUSELECT:
        {
            if (HIWORD(wParam) == 0xFFFF) // Allow all the menu flags
            {
                SendMenuEvent(Console, WM_MENUSELECT);
            }
            break;
        }

        case WM_COMMAND:
        case WM_SYSCOMMAND:
        {
            Result = OnCommand(GuiData, wParam, lParam);
            break;
        }

        case WM_DROPFILES:
            OnDropFiles(GuiData, (HDROP)wParam);
            break;

        case WM_COPYGLOBALDATA:
            /* USER has made the block (lParam) in this process; the result is the window's own first-name block, or NULL */
            Result = DefWindowProcW(hWnd, msg, wParam, lParam);
            Result = (LRESULT)OnCopyGlobalData(GuiData, (HGLOBAL)Result);
            break;

        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            OnFocus(GuiData, (msg == WM_SETFOCUS));
            break;

        case WM_GETMINMAXINFO:
            OnGetMinMaxInfo(GuiData, (PMINMAXINFO)lParam);
            break;

        case WM_MOVE:
            OnMove(GuiData);
            break;

#if 0 // This code is here to prepare & control dynamic console SB resizing.
        case WM_SIZING:
        {
            PRECT dragRect = (PRECT)lParam;
            switch (wParam)
            {
                case WMSZ_LEFT:
                    DPRINT1("WMSZ_LEFT\n");
                    break;
                case WMSZ_RIGHT:
                    DPRINT1("WMSZ_RIGHT\n");
                    break;
                case WMSZ_TOP:
                    DPRINT1("WMSZ_TOP\n");
                    break;
                case WMSZ_TOPLEFT:
                    DPRINT1("WMSZ_TOPLEFT\n");
                    break;
                case WMSZ_TOPRIGHT:
                    DPRINT1("WMSZ_TOPRIGHT\n");
                    break;
                case WMSZ_BOTTOM:
                    DPRINT1("WMSZ_BOTTOM\n");
                    break;
                case WMSZ_BOTTOMLEFT:
                    DPRINT1("WMSZ_BOTTOMLEFT\n");
                    break;
                case WMSZ_BOTTOMRIGHT:
                    DPRINT1("WMSZ_BOTTOMRIGHT\n");
                    break;
                default:
                    DPRINT1("wParam = %d\n", wParam);
                    break;
            }
            DPRINT1("dragRect = {.left = %d ; .top = %d ; .right = %d ; .bottom = %d}\n",
                    dragRect->left, dragRect->top, dragRect->right, dragRect->bottom);
            break;
        }
#endif

        case WM_SIZE:
            OnSize(GuiData, wParam, lParam);
            break;

        case PM_RESIZE_TERMINAL:
            GuiResizeFrame(GuiData);
            break;

        /*
         * Undocumented message sent by Windows' console.dll for applying console info.
         * See https://web.archive.org/web/20160307053337/https://www.catch22.net/sites/default/source/files/setconsoleinfo.c
         * and https://dl.packetstormsecurity.net/papers/win/MSBugPaper.pdf
         * for more information.
         */
        case WM_SETCONSOLEINFO:
        {
            GuiApplyUserSettings(GuiData, (HANDLE)wParam);
            break;
        }

        case PM_CONSOLE_BEEP:
            GuiRequestWork(GuiData, GUI_WORK_BEEP);
            break;

        case PM_CONSOLE_SET_TITLE:
            GuiRequestWork(GuiData, GUI_WORK_TITLE);
            break;

        default: Default:
            Result = DefWindowProcW(hWnd, msg, wParam, lParam);
            break;
    }

    return Result;
}

/* EOF */
