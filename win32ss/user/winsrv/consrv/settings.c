/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/settings.c
 * PURPOSE:         Console settings management
 * PROGRAMMERS:     Johannes Anderwald
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *******************************************************************/

#include "consrv.h"
#include "history.h"
#include "../concfg/font.h"

#define NDEBUG
#include <debug.h>

/* Largest history size and number of history buffers console properties may set: those SetConsoleHistoryInfo takes */
#define CONSRV_PROPERTIES_HISTORY_MAX   32767

/* GLOBALS ********************************************************************/

extern const COLORREF s_Colors[16];


/* FUNCTIONS ******************************************************************/

NTSTATUS NTAPI
ConDrvChangeScreenBufferAttributes(IN PCONSOLE Console,
                                   IN PTEXTMODE_SCREEN_BUFFER Buffer,
                                   IN USHORT NewScreenAttrib,
                                   IN USHORT NewPopupAttrib);
/*
 * NOTE: This function explicitly references Console->ActiveBuffer.
 * It is possible that it should go into some frontend...
 */
VOID
ConSrvApplyUserSettings(
    IN PCONSRV_CONSOLE Console,
    IN PCONSOLE_STATE_INFO ConsoleInfo,
    IN SIZE_T InfoSize)
{
    PCONSOLE_SCREEN_BUFFER ActiveBuffer = Console->ActiveBuffer;
    PCONSOLE_STATE_INFO_EX ConsoleInfoEx = ConCfgGetStateInfoEx(ConsoleInfo, InfoSize);

    /*
     * Apply terminal-edition settings:
     * - QuickEdit and Insert modes,
     * - History settings.
     */
    Console->QuickEdit  = !!ConsoleInfo->QuickEdit;
    Console->InsertMode = !!ConsoleInfo->InsertMode;
    /* A sender without the extension block (a Windows console.dll) keeps the current values */
    if (ConsoleInfoEx)
    {
        Console->CtrlKeyShortcutsDisabled = !!ConsoleInfoEx->CtrlKeyShortcutsDisabled;
        Console->LineSelection = !!ConsoleInfoEx->LineSelection;
        Console->FilterOnPaste = !!ConsoleInfoEx->FilterOnPaste;
    }
    /// Console->InputBufferSize = 0;
    /* History values above the limits are refused as SetConsoleHistoryInfo refuses them: the history stays as it was */
    if (ConsoleInfo->HistoryBufferSize <= CONSRV_PROPERTIES_HISTORY_MAX &&
        ConsoleInfo->NumberOfHistoryBuffers <= CONSRV_PROPERTIES_HISTORY_MAX)
    {
        HistoryReshapeAllBuffers(Console,
                                 ConsoleInfo->HistoryBufferSize,
                                 ConsoleInfo->NumberOfHistoryBuffers,
                                 ConsoleInfo->HistoryNoDup);
    }

    /* Copy the new console palette */
    // FIXME: Possible buffer overflow if s_colors is bigger than ConsoleInfo->ColorTable.
    RtlCopyMemory(Console->Colors, ConsoleInfo->ColorTable, sizeof(s_Colors));

    /* Apply cursor size */
    ActiveBuffer->CursorInfo.bVisible = (ConsoleInfo->CursorSize != 0);
    ActiveBuffer->CursorInfo.dwSize   = min(max(ConsoleInfo->CursorSize, 0), 100);

    /* Update the code page */
    if ((Console->OutputCodePage != ConsoleInfo->CodePage) &&
        IsValidCodePage(ConsoleInfo->CodePage))
    {
        // ConDrvSetConsoleCP(Console, ConsoleInfo->CodePage, TRUE);    // Output
        // ConDrvSetConsoleCP(Console, ConsoleInfo->CodePage, FALSE);   // Input
        if (TermSetCodePage(Console, ConsoleInfo->CodePage))
        {
            CON_SET_OUTPUT_CP(Console, ConsoleInfo->CodePage);
            Console->InputCodePage = ConsoleInfo->CodePage;
        }
    }

    /* The window is never larger than the largest console window the terminal allows */
    {
        COORD Largest = {0, 0};

        TermGetLargestConsoleWindowSize((PCONSOLE)Console, &Largest);
        if (Largest.X > 0 && ConsoleInfo->WindowSize.X > Largest.X) ConsoleInfo->WindowSize.X = Largest.X;
        if (Largest.Y > 0 && ConsoleInfo->WindowSize.Y > Largest.Y) ConsoleInfo->WindowSize.Y = Largest.Y;
    }

    /*
     * The same bounds as at console creation: a window of at least one cell
     * (a size that is not positive keeps the current one), a buffer not
     * smaller than the window, whose cells fit in CONIO_BUFFER_MAX_BYTES
     * (otherwise the buffer keeps its size and the window fits in it).
     */
    if (ConsoleInfo->WindowSize.X <= 0) ConsoleInfo->WindowSize.X = ActiveBuffer->ViewSize.X;
    if (ConsoleInfo->WindowSize.Y <= 0) ConsoleInfo->WindowSize.Y = ActiveBuffer->ViewSize.Y;
    if (ConsoleInfo->ScreenBufferSize.X < ConsoleInfo->WindowSize.X)
        ConsoleInfo->ScreenBufferSize.X = ConsoleInfo->WindowSize.X;
    if (ConsoleInfo->ScreenBufferSize.Y < ConsoleInfo->WindowSize.Y)
        ConsoleInfo->ScreenBufferSize.Y = ConsoleInfo->WindowSize.Y;
    if ((ULONGLONG)ConsoleInfo->ScreenBufferSize.X * ConsoleInfo->ScreenBufferSize.Y *
            sizeof(CHAR_INFO) > CONIO_BUFFER_MAX_BYTES)
    {
        ConsoleInfo->ScreenBufferSize = ActiveBuffer->ScreenBufferSize;
        ConsoleInfo->WindowSize.X = min(ConsoleInfo->WindowSize.X, ConsoleInfo->ScreenBufferSize.X);
        ConsoleInfo->WindowSize.Y = min(ConsoleInfo->WindowSize.Y, ConsoleInfo->ScreenBufferSize.Y);
    }

    if (GetType(ActiveBuffer) == TEXTMODE_BUFFER)
    {
        /* Resize its active screen-buffer */
        PTEXTMODE_SCREEN_BUFFER Buffer = (PTEXTMODE_SCREEN_BUFFER)ActiveBuffer;
        COORD BufSize = ConsoleInfo->ScreenBufferSize;

        if (Console->FixedSize)
        {
            /*
             * The console is in fixed-size mode, so we cannot resize anything
             * at the moment. However, keep those settings somewhere so that
             * we can try to set them up when we will be allowed to do so.
             */
            if (ConsoleInfo->WindowSize.X != ActiveBuffer->OldViewSize.X ||
                ConsoleInfo->WindowSize.Y != ActiveBuffer->OldViewSize.Y)
            {
                ActiveBuffer->OldViewSize = ConsoleInfo->WindowSize;
            }

            /* The buffer size is not allowed to be smaller than the view size */
            if (BufSize.X >= ActiveBuffer->OldViewSize.X && BufSize.Y >= ActiveBuffer->OldViewSize.Y)
            {
                if (BufSize.X != ActiveBuffer->OldScreenBufferSize.X ||
                    BufSize.Y != ActiveBuffer->OldScreenBufferSize.Y)
                {
                    /*
                     * The console is in fixed-size mode, so we cannot resize anything
                     * at the moment. However, keep those settings somewhere so that
                     * we can try to set them up when we will be allowed to do so.
                     */
                    ActiveBuffer->OldScreenBufferSize = BufSize;
                }
            }
        }
        else
        {
            BOOL SizeChanged = FALSE;

            /* Resize the console */
            if (ConsoleInfo->WindowSize.X != ActiveBuffer->ViewSize.X ||
                ConsoleInfo->WindowSize.Y != ActiveBuffer->ViewSize.Y)
            {
                ActiveBuffer->ViewSize = ConsoleInfo->WindowSize;
                SizeChanged = TRUE;
            }

            /* Resize the screen-buffer */
            if (BufSize.X != ActiveBuffer->ScreenBufferSize.X ||
                BufSize.Y != ActiveBuffer->ScreenBufferSize.Y)
            {
                if (NT_SUCCESS(ConioResizeBuffer((PCONSOLE)Console, Buffer, BufSize)))
                    SizeChanged = TRUE;
            }

            /* If the buffer could not take the new size, the window still fits in the buffer */
            if (ActiveBuffer->ViewSize.X > ActiveBuffer->ScreenBufferSize.X ||
                ActiveBuffer->ViewSize.Y > ActiveBuffer->ScreenBufferSize.Y)
            {
                ActiveBuffer->ViewSize.X = min(ActiveBuffer->ViewSize.X, ActiveBuffer->ScreenBufferSize.X);
                ActiveBuffer->ViewSize.Y = min(ActiveBuffer->ViewSize.Y, ActiveBuffer->ScreenBufferSize.Y);
                SizeChanged = TRUE;
            }
            ActiveBuffer->ViewOrigin.X = min(ActiveBuffer->ViewOrigin.X,
                                             ActiveBuffer->ScreenBufferSize.X - ActiveBuffer->ViewSize.X);
            ActiveBuffer->ViewOrigin.Y = min(ActiveBuffer->ViewOrigin.Y,
                                             ActiveBuffer->ScreenBufferSize.Y - ActiveBuffer->ViewSize.Y);

            if (SizeChanged) TermResizeTerminal(Console);
        }

        /* Apply foreground and background colors for both screen and popup */
        ConDrvChangeScreenBufferAttributes((PCONSOLE)Console,
                                           Buffer,
                                           ConsoleInfo->ScreenAttributes,
                                           ConsoleInfo->PopupAttributes);
    }
    else // if (GetType(ActiveBuffer) == GRAPHICS_BUFFER)
    {
        /*
         * In any case we do NOT modify the size of the graphics screen-buffer.
         * We just allow resizing the view only if the new size is smaller
         * than the older one. The view stays within the buffer.
         */
        ConsoleInfo->WindowSize.X = min(ConsoleInfo->WindowSize.X, ActiveBuffer->ScreenBufferSize.X);
        ConsoleInfo->WindowSize.Y = min(ConsoleInfo->WindowSize.Y, ActiveBuffer->ScreenBufferSize.Y);

        if (Console->FixedSize)
        {
            /*
             * The console is in fixed-size mode, so we cannot resize anything
             * at the moment. However, keep those settings somewhere so that
             * we can try to set them up when we will be allowed to do so.
             */
            if (ConsoleInfo->WindowSize.X <= ActiveBuffer->ViewSize.X ||
                ConsoleInfo->WindowSize.Y <= ActiveBuffer->ViewSize.Y)
            {
                ActiveBuffer->OldViewSize = ConsoleInfo->WindowSize;
            }
        }
        else
        {
            /* Resize the view if its size is bigger than the specified size */
            if (ConsoleInfo->WindowSize.X <= ActiveBuffer->ViewSize.X ||
                ConsoleInfo->WindowSize.Y <= ActiveBuffer->ViewSize.Y)
            {
                ActiveBuffer->ViewSize = ConsoleInfo->WindowSize;
                // SizeChanged = TRUE;
            }
        }
    }
}

/* EOF */
