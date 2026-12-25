/*
 * PROJECT:     ReactOS Console Server DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Front-end of a console that has no window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * For a program that wants no console window and whose window station or
 * desktop refuses it. The screen buffers, the input buffer and the modes are kept
 * by the console itself: only what shows them is missing here. As on Windows 10 the
 * calls that would change it fail.
 */

/* INCLUDES *******************************************************************/

#include <consrv.h>

#define NDEBUG
#include <debug.h>

/* FUNCTIONS ******************************************************************/

static NTSTATUS NTAPI
WindowlessInitFrontEnd(IN OUT PFRONTEND This,
                       IN PCONSRV_CONSOLE Console)
{
    if (This == NULL || Console == NULL)
        return STATUS_INVALID_PARAMETER;

    /* As on Windows 10: SetConsoleScreenBufferSize fails. The host of a pseudoconsole lifts this, see SrvGetConsoleScrollback */
    Console->FixedSize = TRUE;
    return STATUS_SUCCESS;
}

static VOID NTAPI
WindowlessDeinitFrontEnd(IN OUT PFRONTEND This)
{
}

static VOID NTAPI
WindowlessDrawRegion(IN OUT PFRONTEND This,
                     SMALL_RECT* Region)
{
}

static VOID NTAPI
WindowlessWriteStream(IN OUT PFRONTEND This,
                      SMALL_RECT* Region,
                      SHORT CursorStartX,
                      SHORT CursorStartY,
                      UINT ScrolledLines,
                      PWCHAR Buffer,
                      UINT Length)
{
}

static VOID NTAPI
WindowlessRingBell(IN OUT PFRONTEND This)
{
}

static BOOL NTAPI
WindowlessSetCursorInfo(IN OUT PFRONTEND This,
                        PCONSOLE_SCREEN_BUFFER ScreenBuffer)
{
    return TRUE;
}

static BOOL NTAPI
WindowlessSetScreenInfo(IN OUT PFRONTEND This,
                        PCONSOLE_SCREEN_BUFFER ScreenBuffer,
                        SHORT OldCursorX,
                        SHORT OldCursorY)
{
    return TRUE;
}

static VOID NTAPI
WindowlessResizeTerminal(IN OUT PFRONTEND This)
{
}

static VOID NTAPI
WindowlessSetActiveScreenBuffer(IN OUT PFRONTEND This)
{
}

static VOID NTAPI
WindowlessReleaseScreenBuffer(IN OUT PFRONTEND This,
                              IN PCONSOLE_SCREEN_BUFFER ScreenBuffer)
{
}

static VOID NTAPI
WindowlessRefreshInternalInfo(IN OUT PFRONTEND This)
{
}

static VOID NTAPI
WindowlessChangeTitle(IN OUT PFRONTEND This)
{
}

static BOOL NTAPI
WindowlessChangeIcon(IN OUT PFRONTEND This,
                     HICON IconHandle)
{
    return FALSE;
}

static HDESK NTAPI
WindowlessGetThreadConsoleDesktop(IN OUT PFRONTEND This)
{
    return NULL;
}

static HWND NTAPI
WindowlessGetConsoleWindowHandle(IN OUT PFRONTEND This)
{
    return NULL;
}

static VOID NTAPI
WindowlessGetLargestConsoleWindowSize(IN OUT PFRONTEND This,
                                      PCOORD pSize)
{
    if (!pSize) return;

    if (This->Console->FixedSize)
    {
        /* Windows 10 gives this whatever the size of the screen is */
        pSize->X = 640;
        pSize->Y = 18;
    }
    else
    {
        /* The window follows the terminal of the pseudoconsole, the caller still bounds it by the screen buffer */
        pSize->X = pSize->Y = 0x7FFF;
    }
}

static BOOL NTAPI
WindowlessGetSelectionInfo(IN OUT PFRONTEND This,
                           PCONSOLE_SELECTION_INFO pSelectionInfo)
{
    if (pSelectionInfo == NULL) return FALSE;

    /* Nothing is selected */
    ZeroMemory(pSelectionInfo, sizeof(*pSelectionInfo));
    return TRUE;
}

static BOOL NTAPI
WindowlessSetPalette(IN OUT PFRONTEND This,
                     HPALETTE PaletteHandle,
                     UINT PaletteUsage)
{
    return FALSE;
}

static BOOL NTAPI
WindowlessSetCodePage(IN OUT PFRONTEND This,
                      UINT CodePage)
{
    /* No font has to support it */
    return TRUE;
}

static ULONG NTAPI
WindowlessGetDisplayMode(IN OUT PFRONTEND This)
{
    return CONSOLE_WINDOWED;
}

static BOOL NTAPI
WindowlessSetDisplayMode(IN OUT PFRONTEND This,
                         ULONG NewMode)
{
    return FALSE;
}

static INT NTAPI
WindowlessShowMouseCursor(IN OUT PFRONTEND This,
                          BOOL Show)
{
    return 0;
}

static BOOL NTAPI
WindowlessSetMouseCursor(IN OUT PFRONTEND This,
                         HCURSOR CursorHandle)
{
    return FALSE;
}

static HMENU NTAPI
WindowlessMenuControl(IN OUT PFRONTEND This,
                      UINT CmdIdLow,
                      UINT CmdIdHigh)
{
    return NULL;
}

static BOOL NTAPI
WindowlessSetMenuClose(IN OUT PFRONTEND This,
                       BOOL Enable)
{
    return FALSE;
}

static FRONTEND_VTBL WindowlessVtbl =
{
    WindowlessInitFrontEnd,
    WindowlessDeinitFrontEnd,
    WindowlessDrawRegion,
    WindowlessWriteStream,
    WindowlessRingBell,
    WindowlessSetCursorInfo,
    WindowlessSetScreenInfo,
    WindowlessResizeTerminal,
    WindowlessSetActiveScreenBuffer,
    WindowlessReleaseScreenBuffer,
    WindowlessRefreshInternalInfo,
    WindowlessChangeTitle,
    WindowlessChangeIcon,
    WindowlessGetThreadConsoleDesktop,
    WindowlessGetConsoleWindowHandle,
    WindowlessGetLargestConsoleWindowSize,
    WindowlessGetSelectionInfo,
    WindowlessSetPalette,
    WindowlessSetCodePage,
    WindowlessGetDisplayMode,
    WindowlessSetDisplayMode,
    WindowlessShowMouseCursor,
    WindowlessSetMouseCursor,
    WindowlessMenuControl,
    WindowlessSetMenuClose,
    /* No window, no window events */
    NULL,
    NULL,
};

static NTSTATUS NTAPI
WindowlessUnloadFrontEnd(IN OUT PFRONTEND FrontEnd)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
WindowlessLoadFrontEnd(IN OUT PFRONTEND FrontEnd)
{
    FrontEnd->Vtbl     = &WindowlessVtbl;
    FrontEnd->Context  = NULL;
    FrontEnd->Context2 = NULL;
    FrontEnd->UnloadFrontEnd = WindowlessUnloadFrontEnd;

    return STATUS_SUCCESS;
}

/* EOF */
