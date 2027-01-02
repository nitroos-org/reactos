/*
 * PROJECT:         ReactOS VGA display driver
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            win32ss/drivers/displays/vga/objects/copybits.c
 * PURPOSE:
 * PROGRAMMERS:
 */

#include <vgaddi.h>

#include "bitblt.h"

BOOL APIENTRY
DrvCopyBits(
    OUT SURFOBJ*  DestObj,
    IN  SURFOBJ*  SourceObj,
    IN  CLIPOBJ*  ClipObj,
    IN  XLATEOBJ* XLateObj,
    IN  RECTL*    DestRectL,
    IN  POINTL*   SrcPointL)
{
    if (STYPE_BITMAP == DestObj->iType && BMF_4BPP == DestObj->iBitmapFormat &&
        STYPE_DEVICE == SourceObj->iType &&
        (!ClipObj || ClipObj->iDComplexity == DC_TRIVIAL) &&
        (!XLateObj || (XLateObj->flXlate & XO_TRIVIAL)) &&
        DestRectL->left == 0 && DestRectL->top == 0 &&
        DestRectL->right == DestObj->sizlBitmap.cx &&
        DestRectL->bottom > 0 && DestRectL->bottom <= DestObj->sizlBitmap.cy &&
        SrcPointL->x >= 0 && SrcPointL->x <= SourceObj->sizlBitmap.cx - DestRectL->right &&
        SrcPointL->y >= 0 && SrcPointL->y <= SourceObj->sizlBitmap.cy - DestRectL->bottom)
    {
        /* Screen to all of a 4 BPP DIB: whole bytes, the rest of each line is cleared */
        DIB_BltFromVGA(SrcPointL->x, SrcPointL->y,
                       DestRectL->right, DestRectL->bottom,
                       DestObj->pvScan0, DestObj->lDelta);
        return TRUE;
    }

    return DrvBitBlt(DestObj, SourceObj, NULL, ClipObj, XLateObj, DestRectL, SrcPointL,
                     NULL, NULL, NULL, ROP3_TO_ROP4(SRCCOPY));
}
