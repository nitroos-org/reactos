/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/frontends/gui/guiterm.h
 * PURPOSE:         GUI Terminal Front-End
 * PROGRAMMERS:     Gé van Geldorp
 *                  Johannes Anderwald
 *                  Jeffrey Morlan
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

#pragma once

#include "guisettings.h"
#include "conwnd.h"


/* HELPER FUNCTIONS ***********************************************************/

FORCEINLINE
VOID
GetScreenBufferSizeUnits(IN PCONSOLE_SCREEN_BUFFER Buffer,
                         IN PGUI_CONSOLE_DATA GuiData,
                         OUT PUINT WidthUnit,
                         OUT PUINT HeightUnit)
{
    ASSERT(Buffer && GuiData && WidthUnit && HeightUnit);

    if (GetType(Buffer) == TEXTMODE_BUFFER)
    {
        *WidthUnit  = GuiData->CharWidth ;
        *HeightUnit = GuiData->CharHeight;
    }
    else /* if (GetType(Buffer) == GRAPHICS_BUFFER) */
    {
        *WidthUnit  = 1;
        *HeightUnit = 1;
    }
}

/*
 * Limit an inclusive cell rectangle to the screen buffer, as it is now. Every paint or copy that takes cells from a
 * rectangle recorded earlier (the window's, a selection) must go through this: the buffer can have become smaller
 * since. Returns FALSE when nothing of the rectangle is inside the buffer.
 */
FORCEINLINE
BOOLEAN
ConioClampCellRect(PLONG Left, PLONG Top, PLONG Right, PLONG Bottom, COORD Size)
{
    if (*Left < 0) *Left = 0;
    if (*Top  < 0) *Top  = 0;
    if (*Right  >= Size.X) *Right  = Size.X - 1;
    if (*Bottom >= Size.Y) *Bottom = Size.Y - 1;
    return (*Left <= *Right && *Top <= *Bottom);
}

FORCEINLINE
VOID
SmallRectToRect(PGUI_CONSOLE_DATA GuiData, PRECT Rect, PSMALL_RECT SmallRect)
{
    PCONSOLE_SCREEN_BUFFER Buffer = GuiData->ActiveBuffer;
    UINT WidthUnit, HeightUnit;

    GetScreenBufferSizeUnits(Buffer, GuiData, &WidthUnit, &HeightUnit);

    Rect->left   = (SmallRect->Left       - Buffer->ViewOrigin.X) * WidthUnit ;
    Rect->top    = (SmallRect->Top        - Buffer->ViewOrigin.Y) * HeightUnit;
    Rect->right  = (SmallRect->Right  + 1 - Buffer->ViewOrigin.X) * WidthUnit ;
    Rect->bottom = (SmallRect->Bottom + 1 - Buffer->ViewOrigin.Y) * HeightUnit;
}


/* FUNCTIONS ******************************************************************/

/* fullscreen.c */
VOID FullScreenFit(PGUI_CONSOLE_DATA GuiData, PCONSOLE_SCREEN_BUFFER Buff);

/* guiterm.c */

VOID
GuiConsoleMoveWindow(PGUI_CONSOLE_DATA GuiData);

VOID
GuiRequestWork(PGUI_CONSOLE_DATA GuiData, LONG Work);

/* Console window events: take (console locked), then raise (nothing locked); see GuiProcessWork */
#define GUI_EVENT_BATCH_MAX (GUI_EVENT_QUEUE_MAX + 2)

UINT
GuiTakeWinEvents(PGUI_CONSOLE_DATA GuiData, PGUI_WINEVENT Events, BOOLEAN Final);

VOID
GuiRaiseWinEvents(PGUI_CONSOLE_DATA GuiData, PGUI_WINEVENT Events, UINT Count);

VOID
GuiFlushWinEvents(PGUI_CONSOLE_DATA GuiData);

/* TRUE when Param is window data this thread is creating a window for (compared by address, not read) */
BOOLEAN
GuiIsCreatingWindowHere(PVOID Param);

/* TRUE when the message being handled was sent from another thread (send, notify or callback) */
BOOLEAN
GuiInForeignSend(VOID);


/* conwnd.c */

VOID
GuiProcessWork(PGUI_CONSOLE_DATA GuiData, BOOLEAN BlinkTick);

/* Store the leader process id and thread id in the extra bytes of a console window */
VOID
GuiSetWindowLeader(HWND hWnd, const CLIENT_ID *Leader);

INT
GuiGetScreenDpi(VOID);

BOOL
InitFonts(
    _Inout_ PGUI_CONSOLE_DATA GuiData,
    _In_reads_or_z_(LF_FACESIZE)
         PCWSTR FaceName,
    _In_ ULONG FontWeight,
    _In_ ULONG FontFamily,
    _In_ COORD FontSize,
    _In_opt_ UINT CodePage,
    _In_ BOOL UseDefaultFallback);

VOID
DeleteFonts(PGUI_CONSOLE_DATA GuiData);


/* fullscreen.c */

BOOL
EnterFullScreen(PGUI_CONSOLE_DATA GuiData);
VOID
LeaveFullScreen(PGUI_CONSOLE_DATA GuiData);
VOID
SwitchFullScreen(PGUI_CONSOLE_DATA GuiData, BOOL FullScreen);
VOID
GuiConsoleSwitchFullScreen(PGUI_CONSOLE_DATA GuiData);
VOID
GuiConsoleSetFullScreen(PGUI_CONSOLE_DATA GuiData, BOOL FullScreen);


/* graphics.c */

HBITMAP
GuiCopyFromGraphicsBuffer(PGRAPHICS_SCREEN_BUFFER Buffer,
                          PGUI_CONSOLE_DATA GuiData);
VOID
GuiPasteToGraphicsBuffer(PGRAPHICS_SCREEN_BUFFER Buffer,
                         PGUI_CONSOLE_DATA GuiData);
BOOL
GuiPaintGraphicsBuffer(PGRAPHICS_SCREEN_BUFFER Buffer,
                       PGUI_CONSOLE_DATA GuiData,
                       PRECT rcView,
                       PRECT rcFramebuffer);


/* text.c */

VOID
PasteText(
    IN PCONSRV_CONSOLE Console,
    IN PWCHAR Buffer,
    IN SIZE_T cchSize);

HANDLE
GuiCopyFromTextModeBuffer(PTEXTMODE_SCREEN_BUFFER Buffer,
                          PGUI_CONSOLE_DATA GuiData);
BOOL
GuiPaintTextModeBuffer(PTEXTMODE_SCREEN_BUFFER Buffer,
                       PGUI_CONSOLE_DATA GuiData,
                       PRECT rcView,
                       PRECT rcFramebuffer);

/* EOF */
