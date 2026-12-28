/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/frontends/gui/graphics.c
 * PURPOSE:         GUI Terminal Front-End - Support for graphics-mode screen-buffers
 * PROGRAMMERS:     Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *******************************************************************/

#include <consrv.h>

#define NDEBUG
#include <debug.h>

#include "guiterm.h"

/* FUNCTIONS ******************************************************************/

/*
 * The selected area as a CF_BITMAP bitmap for the clipboard, or NULL.
 * The console must be locked; the clipboard is not touched.
 */
HBITMAP
GuiCopyFromGraphicsBuffer(PGRAPHICS_SCREEN_BUFFER Buffer,
                          PGUI_CONSOLE_DATA GuiData)
{
    HDC hMemDC;
    HBITMAP  hBitmapTarget, hBitmapOld;
    HPALETTE hPalette, hPaletteOld;
    ULONG selWidth, selHeight;

    if (Buffer->BitMap == NULL) return NULL;

    selWidth  = ConioRectWidth(&GuiData->Selection.srSelection);
    selHeight = ConioRectHeight(&GuiData->Selection.srSelection);
    DPRINT("Selection is (%d|%d) to (%d|%d)\n",
           GuiData->Selection.srSelection.Left,
           GuiData->Selection.srSelection.Top,
           GuiData->Selection.srSelection.Right,
           GuiData->Selection.srSelection.Bottom);

    hMemDC = CreateCompatibleDC(GuiData->hMemDC);
    if (hMemDC == NULL) return NULL;

    /* Allocate a bitmap to be given to the clipboard, so it will not be freed here */
    hBitmapTarget = CreateCompatibleBitmap(GuiData->hMemDC, selWidth, selHeight);
    if (hBitmapTarget == NULL)
    {
        DeleteDC(hMemDC);
        return NULL;
    }

    /* Select the new bitmap */
    hBitmapOld = SelectObject(hMemDC, hBitmapTarget);

    /* Change the palette in hMemDC if the current palette does exist */
    if (Buffer->PaletteHandle == NULL)
        hPalette = GuiData->hSysPalette;
    else
        hPalette = Buffer->PaletteHandle;

    if (hPalette) hPaletteOld = SelectPalette(hMemDC, hPalette, FALSE);

    /* Grab the mutex */
    NtWaitForSingleObject(Buffer->Mutex, FALSE, NULL);

    // The equivalent of a SetDIBitsToDevice call...
    // It seems to be broken: it does not copy the tail of the bitmap.
    // http://wiki.allegro.cc/index.php?title=StretchDIBits
#if 0
    StretchDIBits(hMemDC,
                  0, 0,
                  selWidth, selHeight,
                  GuiData->Selection.srSelection.Left,
                  GuiData->Selection.srSelection.Top,
                  selWidth, selHeight,
                  Buffer->BitMap,
                  Buffer->BitMapInfo,
                  Buffer->BitMapUsage,
                  SRCCOPY);
#else
    SetDIBitsToDevice(hMemDC,
                      /* Coordinates / size of the repainted rectangle, in the framebuffer's frame */
                      0, 0,
                      selWidth, selHeight,
                      /* Coordinates / size of the corresponding image portion, in the graphics screen-buffer's frame.
                         YSrc counts from the bottom of the image */
                      GuiData->Selection.srSelection.Left,
                      Buffer->ScreenBufferSize.Y - GuiData->Selection.srSelection.Top - (LONG)selHeight,
                      0,
                      Buffer->ScreenBufferSize.Y, // == Buffer->BitMapInfo->bmiHeader.biHeight
                      Buffer->BitMap,
                      Buffer->BitMapInfo,
                      Buffer->BitMapUsage);
#endif

    /* Release the mutex */
    NtReleaseMutant(Buffer->Mutex, NULL);

    /* Restore the palette and the old bitmap */
    if (hPalette) SelectPalette(hMemDC, hPaletteOld, FALSE);
    SelectObject(hMemDC, hBitmapOld);

    DeleteDC(hMemDC);
    return hBitmapTarget;
}

VOID
GuiPasteToGraphicsBuffer(PGRAPHICS_SCREEN_BUFFER Buffer,
                         PGUI_CONSOLE_DATA GuiData)
{
    /*
     * This function supposes that the system clipboard was opened.
     */

    // PCONSRV_CONSOLE Console = Buffer->Header.Console;

    UNIMPLEMENTED;
}

/*
 * Compose the framebuffer. The console must be locked.
 * The framebuffer holds the view only; rcFramebuffer is returned in view coordinates (rcView).
 */
BOOL
GuiPaintGraphicsBuffer(PGRAPHICS_SCREEN_BUFFER Buffer,
                       PGUI_CONSOLE_DATA GuiData,
                       PRECT rcView,
                       PRECT rcFramebuffer)
{
    ConioInitLongRect(rcFramebuffer, 0, 0, 0, 0);

    if (Buffer->BitMap == NULL)
        return FALSE;

    ConioInitLongRect(rcFramebuffer,
                      Buffer->ViewOrigin.Y * 1 + rcView->top,
                      Buffer->ViewOrigin.X * 1 + rcView->left,
                      Buffer->ViewOrigin.Y * 1 + rcView->bottom,
                      Buffer->ViewOrigin.X * 1 + rcView->right);

    /* The part of the rectangle that is in the bitmap now (the buffer can be smaller than when it was recorded) */
    {
        LONG L = rcFramebuffer->left, T = rcFramebuffer->top;
        LONG R = rcFramebuffer->right - 1, B = rcFramebuffer->bottom - 1;

        if (!ConioClampCellRect(&L, &T, &R, &B, Buffer->ScreenBufferSize))
        {
            *rcFramebuffer = *rcView;
            return TRUE;
        }
        ConioInitLongRect(rcFramebuffer, T, L, B + 1, R + 1);
    }

    /* Grab the mutex */
    NtWaitForSingleObject(Buffer->Mutex, FALSE, NULL);

    /*
     * The seventh parameter (YSrc) of SetDIBitsToDevice always designates
     * the Y-coordinate of the "lower-left corner" of the image, be the DIB
     * in bottom-up or top-down mode.
     */
    SetDIBitsToDevice(GuiData->hMemDC,
                      /* Coordinates / size of the repainted rectangle, in the framebuffer's frame (the view) */
                      rcView->left,
                      rcView->top,
                      rcFramebuffer->right  - rcFramebuffer->left,
                      rcFramebuffer->bottom - rcFramebuffer->top,
                      /* Coordinates / size of the corresponding image portion, in the graphics screen-buffer's frame */
                      rcFramebuffer->left,
                      Buffer->ScreenBufferSize.Y - rcFramebuffer->bottom,
                      0,
                      Buffer->ScreenBufferSize.Y, // == Buffer->BitMapInfo->bmiHeader.biHeight
                      Buffer->BitMap,
                      Buffer->BitMapInfo,
                      Buffer->BitMapUsage);

    /* Release the mutex */
    NtReleaseMutant(Buffer->Mutex, NULL);

    /* What goes to the screen is the same rectangle of the view */
    *rcFramebuffer = *rcView;

    return TRUE;
}

/* EOF */
