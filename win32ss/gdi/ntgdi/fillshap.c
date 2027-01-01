/*
 * PROJECT:         ReactOS win32 kernel mode subsystem
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            win32ss/gdi/ntgdi/fillshap.c
 * PURPOSE:         fillshap
 * PROGRAMMER:
 */

#include <win32k.h>

#define NDEBUG
#include <debug.h>

#define Rsin(d) ((d) == 0.0 ? 0.0 : ((d) == 90.0 ? 1.0 : sin(d*M_PI/180.0)))
#define Rcos(d) ((d) == 0.0 ? 1.0 : ((d) == 90.0 ? 0.0 : cos(d*M_PI/180.0)))

/* How the interior of a shape is combined with what is there: SetROP2 applies to the pen and to the brush, mix is its
 * operation. In the transparent background mode the gaps of a hatched brush leave the destination as it is. */
ROP4
FASTCALL
IntGetShapeFillRop(PDC dc, MIX mix)
{
    mix |= (dc->pdcattr->jBkMode == OPAQUE ? mix : R2_NOP) << 8;
    return MIX_TO_ROP4(mix);
}

/* The smallest rectangle that has all points in it or on its edges */
static
VOID
IntGetPointBounds(const POINT *Points, ULONG Count, RECTL *Bounds)
{
    ULONG i;

    Bounds->left = Bounds->right = Points[0].x;
    Bounds->top = Bounds->bottom = Points[0].y;
    for (i = 1; i < Count; i++)
    {
        Bounds->left = min(Bounds->left, Points[i].x);
        Bounds->right = max(Bounds->right, Points[i].x);
        Bounds->top = min(Bounds->top, Points[i].y);
        Bounds->bottom = max(Bounds->bottom, Points[i].y);
    }
}

/* Draws the edges of a polygon with the current pen. The points are device coordinates plus the DC origin. */
static
BOOL
IntStrokePolygon(
    PDC dc,
    SURFACE *psurf,
    PBRUSH pbrLine,
    const POINT *Points,
    int Count,
    RECTL *DestRect)
{
    BOOL ret = FALSE;
    PPATH pPath;
    BOOL bPathOk;
    INT i;
    BOOL bThin = PATH_IsThinBrushedPen(dc, pbrLine);

    if (bThin || PATH_IsWidePen(dc, pbrLine))
    {
        /* A pen of one pixel draws a closed figure, a wide pen lines that go back to the first point */
        INT cEntries = bThin ? Count : Count + 1;

        /* Clear the path */
        PATH_Delete(dc->dclevel.hPath);
        dc->dclevel.hPath = NULL;

        /* Begin a path. Points are device coordinates plus the DC origin by now, and a path holds device
           coordinates without the origin: add the entries as they are (PATH_LineTo would transform them again). */
        pPath = PATH_CreatePath(cEntries);
        if (!pPath)
        {
            /* No memory for the outline: the polygon is filled but not outlined */
            return FALSE;
        }
        dc->dclevel.flPath |= DCPATH_ACTIVE;
        dc->dclevel.hPath = pPath->BaseObject.hHmgr;
        for (i = 0; i < cEntries; ++i)
        {
            POINT ptDev = Points[i % Count];

            ptDev.x -= dc->ptlDCOrig.x;
            ptDev.y -= dc->ptlDCOrig.y;
            if (!PATH_AddEntry(pPath, &ptDev,
                               (i == 0) ? PT_MOVETO : (bThin && i == Count - 1) ? PT_LINETO | PT_CLOSEFIGURE : PT_LINETO))
                break;
        }
        bPathOk = (i == cEntries);
        if (bPathOk)
            pPath->pos = pPath->pPoints[0];

        /* Close the path */
        pPath->state = PATH_Closed;
        dc->dclevel.flPath &= ~DCPATH_ACTIVE;

        /* Actually stroke a path */
        ret = bPathOk && PATH_StrokePath(dc, pPath);

        /* Clear the path */
        PATH_UnlockPath(pPath);
        PATH_Delete(dc->dclevel.hPath);
        dc->dclevel.hPath = NULL;
    }
    else
    {
        /* The edges are one pattern around the polygon, from its first point */
        ULONGLONG ullPos = 0;

        for (i = 0; i < Count-1; i++)
        {
            ret = IntGdiStyledLineTo(dc, psurf,
                                     Points[i].x,          /* From */
                                     Points[i].y,
                                     Points[i+1].x,        /* To */
                                     Points[i+1].y,
                                     DestRect,
                                     &ullPos);
            if (!ret) break;
        }
        /* Close the polygon */
        if (ret)
        {
            ret = IntGdiStyledLineTo(dc, psurf,
                                     Points[Count-1].x, /* From */
                                     Points[Count-1].y,
                                     Points[0].x,       /* To */
                                     Points[0].y,
                                     DestRect,
                                     &ullPos);
        }
    }

    return ret;
}

/* The points of polygons in 1/16 pixel, for the fill. FALSE if the numbers do not fit: far outside of any surface.
   bRectangle: the points are the corners of a rectangle, and the third one completes the parallelogram of the others. */
static
BOOL
IntPolygonPointsToFix(
    _In_ PDC dc,
    _In_reads_(Count) const POINT *Points,
    _In_ ULONG Count,
    _In_ BOOL bRectangle,
    _Out_writes_(Count) POINT *Fix,
    _Out_ RECTL *Bounds)
{
    MATRIX mx = *DC_pmxWorldToDevice(dc);
    LONGLONG x, y;
    ULONG i;

    FLOATOBJ_MulLong(&mx.efM11, LONG2FIX(1));
    FLOATOBJ_MulLong(&mx.efM12, LONG2FIX(1));
    FLOATOBJ_MulLong(&mx.efM21, LONG2FIX(1));
    FLOATOBJ_MulLong(&mx.efM22, LONG2FIX(1));
    FLOATOBJ_MulLong(&mx.efDx, LONG2FIX(1));
    FLOATOBJ_MulLong(&mx.efDy, LONG2FIX(1));
    mx.flAccel = 0;

    RtlCopyMemory(Fix, Points, Count * sizeof(POINT));
    if (!INTERNAL_APPLY_MATRIX(&mx, Fix, Count))
        return FALSE;

    for (i = 0; i < Count; i++)
    {
        x = Fix[i].x;
        y = Fix[i].y;
        if (bRectangle && i == 2)
        {
            /* The first two are moved by the origin already */
            x = (LONGLONG)Fix[1].x - Fix[0].x + Fix[3].x;
            y = (LONGLONG)Fix[1].y - Fix[0].y + Fix[3].y;
        }
        x += (LONGLONG)dc->ptlDCOrig.x * LONG2FIX(1);
        y += (LONGLONG)dc->ptlDCOrig.y * LONG2FIX(1);
        if (x != (LONG)x || y != (LONG)y)
            return FALSE;
        Fix[i].x = (LONG)x;
        Fix[i].y = (LONG)y;
    }
    IntGetPointBounds(Fix, Count, Bounds);
    return TRUE;
}

/* What IntFillPolygon may cost for a polygon under a scale, in steps through its lists. An edge that is drawn in a
   scanline costs as much as SCANLINE_EDGE_WORK steps on top of them, and one more for each rectangle of the clip. */
#define MAX_SCANLINE_WORK   16000000
#define SCANLINE_EDGE_WORK  64

/* Whether IntFillPolygon is soon done with the polygon, in device coordinates. It goes through all edges in every
   scanline, and for each edge that crosses the scanline through the ones that it has found before, at most all.
   Its edges are between the wrapped points. */
static
BOOL
IntIsScanlineFillCheap(
    const POINT *Points,
    ULONG Count,
    ULONG ClipRects)
{
    LONG yPrev = IntWrapShapeCoord(Points[Count - 1].y);
    LONG yMin = yPrev, yMax = yPrev;
    ULONGLONG Rows, Crossings = 0;
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        /* At most 2^27 on both sides of 0: the difference fits */
        LONG y = IntWrapShapeCoord(Points[i].y);

        Crossings += abs(y - yPrev);
        if (Crossings > MAX_SCANLINE_WORK)
            return FALSE;
        yMin = min(yMin, y);
        yMax = max(yMax, y);
        yPrev = y;
    }
    Rows = yMax - yMin;
    return Rows * Count + Crossings * ((ULONGLONG)Count + SCANLINE_EDGE_WORK + ClipRects) <= MAX_SCANLINE_WORK;
}

/* Scales of 1 and other whole numbers, which leave the points on whole pixels, and of a half; the sign does not matter */
static
BOOL
IntIsWholeOrHalf(
    FLOATOBJ Scale)
{
    if (FLOATOBJ_IsLong(&Scale))
        return TRUE;

    FLOATOBJ_MulLong(&Scale, 2);
    return FLOATOBJ_EqualLong(&Scale, 1) || FLOATOBJ_EqualLong(&Scale, -1);
}

/* Fills the polygons as one shape and draws the edges of each */
static
BOOL
IntDrawPolygons(
    PDC dc,
    PPOINT Points,
    const ULONG *PolyCounts,
    ULONG Count,
    BOOL bRectangle)
{
    POINT FixBuffer[8], *Fix = NULL;
    RECTL FixBounds;
    BOOL bFix = FALSE, bRotated, bScanlines;
    PMATRIX pmxWorldToDevice;
    ROP4 rop4;
    SURFACE *psurf;
    PBRUSH pbrLine, pbrFill;
    BOOL ret = FALSE; // Default to failure
    RECTL DestRect, Bounds;
    ULONG i, iPoly, Total = 0;
    PDC_ATTR pdcattr;
    POINTL BrushOrigin;
    RECTL rclOuter;

    ASSERT(dc); // Caller's responsibility to pass a valid dc

    for (iPoly = 0; Points && iPoly < Count; iPoly++)
    {
        if (PolyCounts[iPoly] < 2 || !NT_SUCCESS(RtlULongAdd(Total, PolyCounts[iPoly], &Total)))
            break;
    }
    if (!Points || !Count || iPoly < Count)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    pdcattr = dc->pdcattr;

    if (pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
        DC_vUpdateFillBrush(dc);

    if (pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
        DC_vUpdateLineBrush(dc);

    /* Special locking order to avoid lock-ups */
    pbrFill = dc->dclevel.pbrFill;
    pbrLine = dc->dclevel.pbrLine;

    /* A rotated or sheared polygon without an outline is filled between the points in 1/16 pixel. An outline goes through
       whole pixels, and the fill with it; one polygon is then filled from edge to edge in each scanline (ALTERNATE). */
    pmxWorldToDevice = DC_pmxWorldToDevice(dc);
    bRotated = !(pmxWorldToDevice->flAccel & XFORM_SCALE);
    bScanlines = Count == 1 && !(pbrLine->flAttrs & BR_IS_NULL) && IntGetFillMode(dc) != WINDING;
    if (bRotated && (pbrLine->flAttrs & BR_IS_NULL))
    {
        Fix = FixBuffer;
        if (Total > RTL_NUMBER_OF(FixBuffer))
        {
            /* Without the memory the points are taken in whole pixels */
            Fix = NULL;
            if (Total <= MAXLONG / sizeof(POINT))
                Fix = ExAllocatePoolWithTag(PagedPool, Total * sizeof(POINT), TAG_SHAPE);
        }
        bFix = Fix && IntPolygonPointsToFix(dc, Points, Total, bRectangle, Fix, &FixBounds);
    }

    /* Convert to screen coordinates */
    IntLPtoDP(dc, Points, Total);
    for (i = 0; i < Total; i++)
    {
        /* Device coordinates beyond +-2^27 wrap around to 28 bits, as on Windows (see IntWrapShapeCoord) */
        Points[i].x = IntWrapShapeCoord(Points[i].x) + dc->ptlDCOrig.x;
        Points[i].y = IntWrapShapeCoord(Points[i].y) + dc->ptlDCOrig.y;
    }
    IntGetPointBounds(Points, Total, &Bounds);

    /* That is also the way under other scales than by whole numbers and by a half, unless it takes long */
    if (bScanlines && !bRotated)
    {
        bScanlines = !(IntIsWholeOrHalf(pmxWorldToDevice->efM11) && IntIsWholeOrHalf(pmxWorldToDevice->efM22)) &&
                     IntIsScanlineFillCheap(Points, Total, dc->co.RectCount);
    }

    psurf = dc->dclevel.pSurface;
    if (psurf == NULL)
    {
        /* Memory DC without a bitmap selected, nothing to do. */
        ret = TRUE;
        goto Exit;
    }

    /* What the polygons write is added below, from their bounds: device coordinates, as the points are by now. The
       stroke of a wide pen prepares the DC again and replaces what was counted before, so keep it. */
    rclOuter = dc->rclRedirDraw;

    /* Now fill the polygons with the current fill brush. */
    if (!(pbrFill->flAttrs & BR_IS_NULL))
    {
        BrushOrigin = *((PPOINTL)&pbrFill->ptOrigin);
        BrushOrigin.x += dc->ptlDCOrig.x;
        BrushOrigin.y += dc->ptlDCOrig.y;
        rop4 = IntGetShapeFillRop(dc, FIXUP_ROP2(pdcattr->jROP2));
        if (bScanlines)
        {
            ret = IntFillPolygon(dc,
                                 psurf,
                                 &dc->eboFill.BrushObject,
                                 Points,
                                 Total,
                                 Bounds,
                                 &BrushOrigin,
                                 rop4);
        }
        else
        {
            ret = IntFillPolyPolygon(dc,
                                     psurf,
                                     &dc->eboFill.BrushObject,
                                     bFix ? Fix : Points,
                                     PolyCounts,
                                     Count,
                                     bFix ? &FixBounds : &Bounds,
                                     bFix,
                                     &BrushOrigin,
                                     rop4);
        }
    }

    // Draw the Polygon Edges with the current pen ( if not a NULL pen )
    if (!(pbrLine->flAttrs & BR_IS_NULL))
    {
        for (iPoly = 0; iPoly < Count; iPoly++)
        {
            IntGetPointBounds(Points, PolyCounts[iPoly], &DestRect);
            ret = IntStrokePolygon(dc, psurf, pbrLine, Points, PolyCounts[iPoly], &DestRect);
            if (!ret) break;
            Points += PolyCounts[iPoly];
        }
    }

    /*
     * A redirected window presents what was drawn: the fill and a one-pixel pen lie in the device bounds of the
     * points (the right and bottom points are drawn too, a pixel around for the pen), a wide pen reaches past
     * them and takes the clip bounds. Nothing is added when no DC is bound to a window.
     */
    if (DC_REDIR_TRACKS(dc))
    {
        DC_vRedirKeepOuter(dc, &rclOuter);
        if (!(pbrLine->flAttrs & BR_IS_NULL) && PATH_IsWidePen(dc, pbrLine))
            DC_vRedirAddDrawn(dc, &dc->erclClip);
        else
            DC_vRedirAddInclusive(dc, &Bounds, 1);
    }

Exit:
    if (Fix && Fix != FixBuffer)
        ExFreePoolWithTag(Fix, TAG_SHAPE);
    return ret;
}

BOOL FASTCALL
IntGdiPolygon(PDC    dc,
              PPOINT Points,
              int    Count)
{
    ULONG PolyCount = max(Count, 0);

    return IntDrawPolygons(dc, Points, &PolyCount, 1, FALSE);
}

/* Without an outline the polygons are always filled together. With one, the raster operation decides whether they are
   filled together and outlined after that, or each polygon is filled and outlined before the next one. */
static
BOOL
IntIsOneShape(PDC dc)
{
    if (dc->dclevel.pbrLine->flAttrs & BR_IS_NULL)
        return TRUE;

    switch (dc->pdcattr->jROP2)
    {
        case R2_NOTCOPYPEN:
        case R2_NOT:
        case R2_XORPEN:
        case R2_COPYPEN:
        case R2_MERGEPEN:
            return TRUE;
        default:
            return FALSE;
    }
}

BOOL FASTCALL
IntGdiPolyPolygon(DC      *dc,
                  LPPOINT Points,
                  PULONG  PolyCounts,
                  int     Count)
{
    ULONG Total = 0;
    int i;

    if (PATH_IsPathOpen(dc->dclevel))
        return PATH_PolyPolygon ( dc, Points, (PINT)PolyCounts, Count);

    if (dc->pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
        DC_vUpdateLineBrush(dc);

    for (i = 0; i < Count; i++)
    {
        if (PolyCounts[i] < 2 || !NT_SUCCESS(RtlULongAdd(Total, PolyCounts[i], &Total)))
            break;
    }
    if (i == Count && Count > 0 && IntIsOneShape(dc))
        return IntDrawPolygons(dc, Points, PolyCounts, Count, FALSE);

    /* One after the other, up to a count that is not valid */
    for (i = 0; i < Count; i++)
    {
        if (!IntDrawPolygons(dc, Points, &PolyCounts[i], 1, FALSE))
            return FALSE;
        Points += PolyCounts[i];
    }
    return TRUE;
}

BOOL FASTCALL
IntPolygon(HDC hdc, POINT *Point, int Count)
{
    BOOL bResult;
    PDC pdc;

    pdc = DC_LockDc(hdc);
    if (pdc == NULL)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    /* What the polygon writes is added by IntGdiPolygon (a redirected window presents only that) */
    DC_vPrepareDCsForBlitEx(pdc, NULL, NULL, NULL, DCPREP_ACCUM_DEST);
    bResult = IntGdiPolygon(pdc, Point, Count);
    DC_vFinishBlit(pdc, NULL);

    DC_UnlockDc(pdc);
    return bResult;
}


/******************************************************************************/

/*
 * NtGdiEllipse
 *
 * Author
 *    Filip Navara
 *
 * Remarks
 *    This function uses optimized Bresenham's ellipse algorithm. It draws
 *    four lines of the ellipse in one pass.
 *
 */

BOOL APIENTRY
NtGdiEllipse(
    HDC hDC,
    int Left,
    int Top,
    int Right,
    int Bottom)
{
    PDC dc;
    PDC_ATTR pdcattr;
    RECTL RectBounds;
    PBRUSH pbrush;
    BOOL ret = TRUE;
    LONG PenWidth, PenOrigWidth, PenWidthY;
    LONG RadiusX, RadiusY, CenterX, CenterY;
    PBRUSH pFillBrushObj;
    BRUSH tmpFillBrushObj;
    BOOL bStroke, bRot, bWrapped, bEmptyWrapped, bNoPen;

    dc = DC_LockDc(hDC);
    if (dc == NULL)
    {
       EngSetLastError(ERROR_INVALID_HANDLE);
       return FALSE;
    }

    if (PATH_IsPathOpen(dc->dclevel))
    {
        ret = PATH_Ellipse(dc, Left, Top, Right, Bottom);
        DC_UnlockDc(dc);
        return ret;
    }

    ////
    //// Could this use PATH_CheckCorners ?
    ////
    if ((Left == Right) || (Top == Bottom))
    {
       DC_UnlockDc(dc);
       return TRUE;
    }

    /* A DC without a surface (the DC of a metafile, for one) draws nothing, but the call succeeds */
    if (NULL == dc->dclevel.pSurface)
    {
       DC_UnlockDc(dc);
       return TRUE;
    }

    if (Right < Left)
    {
       INT tmp = Right; Right = Left; Left = tmp;
    }
    if (Bottom < Top)
    {
       INT tmp = Bottom; Bottom = Top; Top = tmp;
    }
    ////

    pdcattr = dc->pdcattr;

    if (pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
        DC_vUpdateFillBrush(dc);

    if (pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
        DC_vUpdateLineBrush(dc);

    pbrush = PEN_ShareLockPen(pdcattr->hpen);
    if (!pbrush)
    {
        DPRINT1("Ellipse Fail 1\n");
        DC_UnlockDc(dc);
        EngSetLastError(ERROR_INTERNAL_ERROR);
        return FALSE;
    }

    PenOrigWidth = PenWidth = pbrush->lWidth;
    if (pbrush->ulPenStyle == PS_NULL) PenWidth = 0;
    PenWidthY = PenWidth;
    /* The width of the pen is in logical units: the mapping mode and the world transform scale it */
    if (PenWidth)
        PATH_GetPenDeviceWidths(dc, pbrush, &PenWidth, &PenWidthY);

    RectBounds.left   = Left;
    RectBounds.right  = Right;
    RectBounds.top    = Top;
    RectBounds.bottom = Bottom;

    IntLPtoDPShape(dc, &RectBounds);

    /* Device coordinates beyond +-2^27 wrap around to 28 bits, as on Windows (see IntWrapShapeCoord). The result also
       keeps the ring rasterisers and the rectangles derived from the box inside the int range */
    {
        LONG wl = IntWrapShapeCoord(RectBounds.left), wr = IntWrapShapeCoord(RectBounds.right);
        LONG wt = IntWrapShapeCoord(RectBounds.top), wb = IntWrapShapeCoord(RectBounds.bottom);
        bWrapped = (wl != RectBounds.left) || (wr != RectBounds.right) || (wt != RectBounds.top) || (wb != RectBounds.bottom);
        RectBounds.left = wl; RectBounds.right = wr; RectBounds.top = wt; RectBounds.bottom = wb;
    }

    /* A mapping mode or a world transform that flips an axis turns the box around */
    if (RectBounds.left > RectBounds.right)
    {
        INT tmp = RectBounds.right; RectBounds.right = RectBounds.left; RectBounds.left = tmp;
    }
    if (RectBounds.top > RectBounds.bottom)
    {
        INT tmp = RectBounds.bottom; RectBounds.bottom = RectBounds.top; RectBounds.top = tmp;
    }

    /* A box the wrap left no wider or higher than one pixel draws nothing (oracle: 1 pixel wide boxes of the wrap,
       VERIFY ON ORACLE for such boxes that were not wrapped) */
    bEmptyWrapped = bWrapped && (((LONGLONG)RectBounds.right - RectBounds.left <= 1) ||
                                 ((LONGLONG)RectBounds.bottom - RectBounds.top <= 1));

    /* The pen of a PS_INSIDEFRAME pen lies inside the box, in device pixels */
    if (pbrush->ulPenStyle == PS_INSIDEFRAME)
    {
       if (2*(LONGLONG)PenWidth > (LONGLONG)RectBounds.right - RectBounds.left) PenWidth = (RectBounds.right - RectBounds.left + 1)/2;
       if (2*(LONGLONG)PenWidthY > (LONGLONG)RectBounds.bottom - RectBounds.top) PenWidthY = (RectBounds.bottom - RectBounds.top + 1)/2;
       RectBounds.left   += PenWidth / 2;
       RectBounds.right  -= (PenWidth - 1) / 2;
       RectBounds.top    += PenWidthY / 2;
       RectBounds.bottom -= (PenWidthY - 1) / 2;
    }

    if (!PenWidth) PenWidth = 1;
    if (!PenWidthY) PenWidthY = 1;

    /* A wide pen is centred on the outline: the outline is a stroked path. So is the outline under a rotation of the world
       transform, which turns the shape (and its fill) as well. The ring rasteriser draws the other pens, with the pen as wide
       as it is on the device */
    bRot = PATH_IsWorldRotated(dc);
    bStroke = bRot || PATH_IsShapeStroked(dc, pbrush);
    if (bEmptyWrapped && !bStroke)
    {
        PEN_ShareUnlockPen(pbrush);
        DC_UnlockDc(dc);
        return TRUE;
    }
    if (!bStroke)
        pbrush->lWidth = PenWidth;

    // Setup for dynamic width and height. The centre is rounded before the DC origin is added: the division
    // truncates towards zero, so with the origin first a window DC and a memory DC would round negative sums
    // differently and get ellipses one pixel apart.
    RadiusX = max((RectBounds.right - RectBounds.left) / 2, 2); // Needs room
    RadiusY = max((RectBounds.bottom - RectBounds.top) / 2, 2);
    CenterX = (RectBounds.right + RectBounds.left) / 2 + dc->ptlDCOrig.x;
    CenterY = (RectBounds.bottom + RectBounds.top) / 2 + dc->ptlDCOrig.y;

    RectBounds.left += dc->ptlDCOrig.x;
    RectBounds.right += dc->ptlDCOrig.x;
    RectBounds.top += dc->ptlDCOrig.y;
    RectBounds.bottom += dc->ptlDCOrig.y;

    DPRINT("Ellipse 1: Left: %d, Top: %d, Right: %d, Bottom: %d\n",
               RectBounds.left,RectBounds.top,RectBounds.right,RectBounds.bottom);

    DPRINT("Ellipse 2: XLeft: %d, YLeft: %d, Width: %d, Height: %d\n",
               CenterX - RadiusX, CenterY + RadiusY, RadiusX*2, RadiusY*2);

    bNoPen = (pbrush->flAttrs & BR_IS_NULL) || (pbrush->ulPenStyle & PS_STYLE_MASK) == PS_NULL;

    /* In GM_ADVANCED the right column and the bottom row belong to the box, and without a pen the inside is as large as
       that of an ellipse with a pen: one more pixel each */
    if (pdcattr->iGraphicsMode == GM_ADVANCED)
    {
        RectBounds.right += bNoPen ? 2 : 1;
        RectBounds.bottom += bNoPen ? 2 : 1;
    }

    pFillBrushObj = BRUSH_ShareLockBrush(pdcattr->hbrush);
    if (NULL == pFillBrushObj)
    {
        DPRINT1("FillEllipse Fail\n");
        EngSetLastError(ERROR_INTERNAL_ERROR);
        ret = FALSE;
    }
    else
    {
        RtlCopyMemory(&tmpFillBrushObj, pFillBrushObj, sizeof(tmpFillBrushObj));
        //tmpFillBrushObj.ptOrigin.x += RectBounds.left - Left;
        //tmpFillBrushObj.ptOrigin.y += RectBounds.top - Top;
        tmpFillBrushObj.ptOrigin.x += dc->ptlDCOrig.x;
        tmpFillBrushObj.ptOrigin.y += dc->ptlDCOrig.y;

        /* The spans of the shape add what they write (IntFillRect); a stroked shape is a path that counts itself */
        DC_vPrepareDCsForBlitEx(dc, &RectBounds, NULL, NULL, DCPREP_ACCUM_DEST);

        if (bStroke)
        {
            ret = TRUE;
        }
        else if ((bNoPen || (PenWidth == 1 && PenWidthY == 1)) &&
                 ((tmpFillBrushObj.flAttrs & BR_IS_NULL) ||
                  IntFillThinEllipse( dc,
                                      RectBounds.left,
                                      RectBounds.top,
                                      RectBounds.right - RectBounds.left,
                                      RectBounds.bottom - RectBounds.top,
                                      !bNoPen,
                                      &tmpFillBrushObj)))
        {
            /* The inside of the outline that is drawn below, or of the smaller one without a pen, is filled. Boxes that are
               too large for this keep the fill below */
            ret = TRUE;
        }
        else
        {
            ret = IntFillEllipse( dc,
                                  CenterX - RadiusX,
                                  CenterY - RadiusY,
                                  RadiusX*2, // Width
                                  RadiusY*2, // Height
                                  &tmpFillBrushObj);
        }
        BRUSH_ShareUnlockBrush(pFillBrushObj);

        if (ret && !bStroke && !bNoPen && PenWidth == 1 && PenWidthY == 1 &&
            IntDrawThinEllipse( dc,
                                RectBounds.left,
                                RectBounds.top,
                                RectBounds.right - RectBounds.left,
                                RectBounds.bottom - RectBounds.top,
                                pbrush))
        {
            /* The outline is drawn */
        }
        else if (ret && !bStroke && !bNoPen)
        {
           ret = IntDrawEllipse( dc,
                                 CenterX - RadiusX,
                                 CenterY - RadiusY,
                                 RadiusX*2, // Width
                                 RadiusY*2, // Height
                                 pbrush,
                                 PenWidthY);
        }

        DC_vFinishBlit(dc, NULL);

        if (ret && bStroke)
            ret = PATH_DrawShape(dc, PATH_SHAPE_ELLIPSE, Left, Top, Right, Bottom, 0, 0, 0, 0, GdiTypeArc, bRot);
    }

    pbrush->lWidth = PenOrigWidth;
    PEN_ShareUnlockPen(pbrush);
    DC_UnlockDc(dc);
    DPRINT("Ellipse Exit.\n");
    return ret;
}

#if 0

// When the fill mode is ALTERNATE, GDI fills the area between odd-numbered and
// even-numbered polygon sides on each scan line. That is, GDI fills the area between the
// first and second side, between the third and fourth side, and so on.

// WINDING Selects winding mode (fills any region with a nonzero winding value).
// When the fill mode is WINDING, GDI fills any region that has a nonzero winding value.
// This value is defined as the number of times a pen used to draw the polygon would go around the region.
// The direction of each edge of the polygon is important.


#endif


ULONG_PTR
APIENTRY
NtGdiPolyPolyDraw( IN HDC hDC,
                   IN PPOINT UnsafePoints,
                   IN PULONG UnsafeCounts,
                   IN ULONG Count,
                   IN INT iFunc )
{
    DC *dc;
    PVOID pTemp;
    PULONG pCounts;
    LPPOINT SafePoints;
    PULONG SafeCounts;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOL Ret = TRUE;
    ULONG nPoints = 0, nMaxPoints = 0, nInvalid = 0, i;
    ULONG cjCounts, cjPoints, cjTotal;

    if (!UnsafePoints || !UnsafeCounts ||
        Count == 0 || iFunc == 0 || iFunc > GdiPolyPolyRgn)
    {
        /* Windows doesn't set last error */
        return FALSE;
    }

    /* Capture the counts exactly once; everything below uses the kernel copy */
    if (!NT_SUCCESS(RtlULongMult(Count, sizeof(ULONG), &cjCounts)))
    {
        /* Overflow, windows doesn't set last error */
        return FALSE;
    }

    pCounts = ExAllocatePoolWithTag(PagedPool, cjCounts, TAG_SHAPE);
    if (!pCounts)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    _SEH2_TRY
    {
        ProbeForRead(UnsafeCounts, cjCounts, 1);
        RtlCopyMemory(pCounts, UnsafeCounts, cjCounts);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        /* Windows doesn't set last error */
        ExFreePoolWithTag(pCounts, TAG_SHAPE);
        return FALSE;
    }

    /* Count points (overflow safe) and validate polygons */
    for (i = 0; i < Count; i++)
    {
        if (pCounts[i] < 2)
        {
            nInvalid++;
        }

        if (!NT_SUCCESS(RtlULongAdd(nPoints, pCounts[i], &nPoints)))
        {
            /* Overflow of the point count: ERROR_INVALID_PARAMETER (measured on Windows 10) */
            ExFreePoolWithTag(pCounts, TAG_SHAPE);
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        nMaxPoints = max(nMaxPoints, pCounts[i]);
    }

    if (nPoints < nMaxPoints ||
        (nPoints == 0 && iFunc != GdiPolyPolygon && iFunc != GdiPolyPolyLine))
    {
        /* If all polygon counts are zero, return without setting a last
           error code. The poly polygon and the poly polyline go on to the DC
           check and fail with ERROR_INVALID_PARAMETER like any count below 2
           (measured on Windows 10, valid DC). */
        ExFreePoolWithTag(pCounts, TAG_SHAPE);
        return FALSE;
    }

    /* A count of 0 or 1 fails with ERROR_INVALID_PARAMETER, but after the DC check for the drawing functions
       (measured on Windows 10: an invalid DC is reported first) */
    if (nInvalid != 0 && iFunc == GdiPolyPolyRgn)
    {
        ExFreePoolWithTag(pCounts, TAG_SHAPE);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Calculate the sizes (overflow safe) */
    if (!NT_SUCCESS(RtlULongMult(nPoints, sizeof(POINT), &cjPoints)) ||
        !NT_SUCCESS(RtlULongAdd(cjCounts, cjPoints, &cjTotal)))
    {
        ExFreePoolWithTag(pCounts, TAG_SHAPE);
        return FALSE;
    }

    /* Allocate one buffer for both counts and points */
    pTemp = ExAllocatePoolWithTag(PagedPool, cjTotal, TAG_SHAPE);
    if (!pTemp)
    {
        ExFreePoolWithTag(pCounts, TAG_SHAPE);
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    SafeCounts = pTemp;
    SafePoints = (PVOID)(SafeCounts + Count);
    RtlCopyMemory(SafeCounts, pCounts, cjCounts);
    ExFreePoolWithTag(pCounts, TAG_SHAPE);

    _SEH2_TRY
    {
        /* Probe the number of points we are actually going to read */
        ProbeForRead(UnsafePoints, cjPoints, 1);
        RtlCopyMemory(SafePoints, UnsafePoints, cjPoints);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(pTemp, TAG_SHAPE);
        return FALSE;
    }

    /* Special handling for GdiPolyPolyRgn */
    if (iFunc == GdiPolyPolyRgn)
    {
        INT iMode = (INT)(UINT_PTR)hDC;
        HRGN hrgn;

        hrgn = GreCreatePolyPolygonRgn(SafePoints, SafeCounts, Count, iMode);

        ExFreePoolWithTag(pTemp, TAG_SHAPE);
        return (ULONG_PTR)hrgn;
    }

    dc = DC_LockDc(hDC);
    if (!dc)
    {
        /* Measured on Windows 10: ERROR_INVALID_HANDLE for the poly polygon and poly polyline, the last error
           untouched for the Bezier and line-to functions */
        if (iFunc == GdiPolyPolygon || iFunc == GdiPolyPolyLine)
            EngSetLastError(ERROR_INVALID_HANDLE);
        ExFreePoolWithTag(pTemp, TAG_SHAPE);
        return FALSE;
    }

    if (nInvalid != 0)
    {
        DC_UnlockDc(dc);
        ExFreePoolWithTag(pTemp, TAG_SHAPE);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* What the shapes write is added after them (a redirected window presents only that) */
    DC_vPrepareDCsForBlitEx(dc, NULL, NULL, NULL, DCPREP_ACCUM_DEST);

    if (dc->pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
        DC_vUpdateFillBrush(dc);

    if (dc->pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
        DC_vUpdateLineBrush(dc);

    /* Perform the actual work */
    switch (iFunc)
    {
        case GdiPolyPolygon:
            Ret = IntGdiPolyPolygon(dc, SafePoints, SafeCounts, Count);
            break;
        case GdiPolyPolyLine:
            Ret = IntGdiPolyPolyline(dc, SafePoints, SafeCounts, Count);
            break;
        case GdiPolyBezier:
            /* These three take exactly one count: more fail without a last error (measured on Windows 10) */
            Ret = (Count == 1) && IntGdiPolyBezier(dc, SafePoints, *SafeCounts);
            break;
        case GdiPolyLineTo:
            Ret = (Count == 1) && IntGdiPolylineTo(dc, SafePoints, *SafeCounts);
            break;
        case GdiPolyBezierTo:
            if (Count != 1)
            {
                Ret = FALSE;
                break;
            }
            /* From Wine 10.0 dlls/win32u/painting.c NtGdiPolyPolyDraw
             * the count must be 3 * n + 1 (where n >= 1) */
            if (Count == 1 && SafeCounts[0] != 1 && SafeCounts[0] % 3 == 1)
            {
                /* The first point is the current position (gdi32 prepends it): the curve starts at the DC's own
                   current position, the points after it are the control and end points */
                SafeCounts[0]--;
                Ret = IntGdiPolyBezierTo(dc, SafePoints + 1, *SafeCounts);
            }
            else
            {
                EngSetLastError(ERROR_INVALID_PARAMETER);
                Ret = FALSE;
            }
            break;
        default:
            EngSetLastError(ERROR_INVALID_PARAMETER);
            Ret = FALSE;
    }

    /*
     * A redirected window presents what the shapes wrote: IntGdiPolygon adds its device bounds, the polylines and
     * Beziers add their own (IntGdiPolyline); everything lands in the prepare above, which marks it below.
     */

    /* Cleanup and return */
    DC_vFinishBlit(dc, NULL);
    DC_UnlockDc(dc);
    ExFreePoolWithTag(pTemp, TAG_SHAPE);

    return (ULONG_PTR)Ret;
}


BOOL
FASTCALL
IntRectangle(PDC dc,
             int LeftRect,
             int TopRect,
             int RightRect,
             int BottomRect)
{
    SURFACE *psurf = NULL;
    PBRUSH pbrLine, pbrFill;
    BOOL       ret = FALSE; // Default to failure
    RECTL      DestRect;
    PDC_ATTR pdcattr;
    POINTL BrushOrigin;
    PPATH pPath;
    POINT ptCorner[4];
    BOOL bPathOk, bTurned;
    INT i;
    RECTL rclOuter;

    ASSERT ( dc ); // Caller's responsibility to set this up

    pdcattr = dc->pdcattr;

    // Rectangle Path only.
    if ( PATH_IsPathOpen(dc->dclevel) )
    {
        return PATH_Rectangle ( dc, LeftRect, TopRect, RightRect, BottomRect );
    }

    /* Transform the corners, then make sure the rectangle is not inverted: a flipped axis (a negative extent, MM_LOENGLISH)
       reverses the device edges, ordering the logical corners first leaves the device rectangle inverted. */
    DestRect.left   = LeftRect;
    DestRect.top    = TopRect;
    DestRect.right  = RightRect;
    DestRect.bottom = BottomRect;

    IntLPtoDPShape(dc, &DestRect);
    /* A box whose sides are exchanged, and not because the mapping turns them round */
    bTurned = (LeftRect > RightRect && DestRect.left > DestRect.right) || (TopRect > BottomRect && DestRect.top > DestRect.bottom);
    RECTL_vMakeWellOrdered(&DestRect);

    DestRect.left   += dc->ptlDCOrig.x;
    DestRect.right  += dc->ptlDCOrig.x;
    DestRect.top    += dc->ptlDCOrig.y;
    DestRect.bottom += dc->ptlDCOrig.y;

    if (dc->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
    {
       IntUpdateBoundsRect(dc, &DestRect);
    }

    /* In GM_COMPATIBLE, don't include bottom and right edges */
    if (pdcattr->iGraphicsMode == GM_COMPATIBLE)
    {
        DestRect.right--;
        DestRect.bottom--;
    }

    /* What the rectangle writes is added below (a redirected window presents only that) */
    DC_vPrepareDCsForBlitEx(dc, &DestRect, NULL, NULL, DCPREP_ACCUM_DEST);

    if (pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
        DC_vUpdateFillBrush(dc);

    if (pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
        DC_vUpdateLineBrush(dc);

    pbrFill = dc->dclevel.pbrFill;
    pbrLine = dc->dclevel.pbrLine;
    if (!pbrLine)
    {
        ret = FALSE;
        goto cleanup;
    }

    psurf = dc->dclevel.pSurface;
    if (!psurf)
    {
        ret = TRUE;
        goto cleanup;
    }

    /* The box and a one-pixel pen on its edges; a wide pen reaches further: the clip bounds */
    if (!(pbrLine->flAttrs & BR_IS_NULL) && PATH_IsWidePen(dc, pbrLine))
    {
        DC_vRedirAddDrawn(dc, &dc->erclClip);
    }
    else
    {
        DC_vRedirAddInclusive(dc, &DestRect, 1);
    }

    if (pbrFill)
    {
        if (!(pbrFill->flAttrs & BR_IS_NULL))
        {
            RECTL rcFill = DestRect;
            MIX mix = FIXUP_ROP2(pdcattr->jROP2);
            ROP4 rop4 = IntGetShapeFillRop(dc, mix);

            /* The fill does not lie under the outline of a one-pixel pen: each pixel is combined once, and the gaps of
               a dashed pen show the background (in the opaque mode they are painted over anyway) */
            if (!(pbrLine->flAttrs & BR_IS_NULL) &&
                (pbrLine->dwStyleCount == 0 || (pbrLine->flAttrs & BR_IS_OLDSTYLEPEN)) && !PATH_IsWidePen(dc, pbrLine))
            {
                rcFill.left++;
                rcFill.top++;
            }

            /* An operation that does not depend on the brush has no gaps in a rectangle, unless its pen is wide or
               geometric (as on Windows 10) */
            if ((mix == R2_BLACK || mix == R2_NOT || mix == R2_WHITE) &&
                ((pbrLine->flAttrs & BR_IS_NULL) ||
                 ((pbrLine->ulPenStyle & PS_TYPE_MASK) != PS_GEOMETRIC && !PATH_IsWidePen(dc, pbrLine))))
                rop4 = MIX_TO_ROP4(ROP2_TO_MIX(mix));

            BrushOrigin = *((PPOINTL)&pbrFill->ptOrigin);
            BrushOrigin.x += dc->ptlDCOrig.x;
            BrushOrigin.y += dc->ptlDCOrig.y;
            if (rcFill.left < rcFill.right && rcFill.top < rcFill.bottom)
                ret = IntEngBitBlt(&psurf->SurfObj,
                                   NULL,
                                   NULL,
                                   (CLIPOBJ *)&dc->co,
                                   NULL,
                                   &rcFill,
                                   NULL,
                                   NULL,
                                   &dc->eboFill.BrushObject,
                                   &BrushOrigin,
                                   rop4);
        }
    }

    // Draw the rectangle with the current pen

    ret = TRUE; // Change default to success

    if (!(pbrLine->flAttrs & BR_IS_NULL))
    {
        BOOL bThin = PATH_IsThinBrushedPen(dc, pbrLine);

        if (bThin || PATH_IsWidePen(dc, pbrLine))
        {
            /* Clear the path */
            PATH_Delete(dc->dclevel.hPath);
            dc->dclevel.hPath = NULL;

            /* Begin a path: the four corners and back to the first, in device coordinates (PATH_MoveTo would start
               at the current position, and PATH_LineTo would move it, which Rectangle must not do) */
            if (bThin)
            {
                /* The dashes start at the top right corner and go to the left */
                ptCorner[0].x = DestRect.right - dc->ptlDCOrig.x; ptCorner[0].y = DestRect.top - dc->ptlDCOrig.y;
                ptCorner[1].x = DestRect.left - dc->ptlDCOrig.x;  ptCorner[1].y = ptCorner[0].y;
                ptCorner[2].x = ptCorner[1].x;                    ptCorner[2].y = DestRect.bottom - dc->ptlDCOrig.y;
                ptCorner[3].x = ptCorner[0].x;                    ptCorner[3].y = ptCorner[2].y;
            }
            else if (!bTurned && DestRect.left < DestRect.right && DestRect.top < DestRect.bottom &&
                     (pbrLine->flAttrs & BR_IS_SOLID) &&
                     !(pbrLine->ulPenStyle & (PS_STYLE_MASK | PS_ENDCAP_MASK | PS_JOIN_MASK)))
            {
                /* The middle of a solid round pen goes over the pixels that a pen of one pixel draws (measured) */
                ptCorner[0].x = DestRect.left - dc->ptlDCOrig.x;  ptCorner[0].y = DestRect.top - dc->ptlDCOrig.y;
                ptCorner[1].x = DestRect.right - dc->ptlDCOrig.x; ptCorner[1].y = ptCorner[0].y;
                ptCorner[2].x = ptCorner[1].x;                    ptCorner[2].y = DestRect.bottom - dc->ptlDCOrig.y;
                ptCorner[3].x = ptCorner[0].x;                    ptCorner[3].y = ptCorner[2].y;
                if (DC_bMirrored(dc))
                {
                    /* A wide pen lies one more logical unit towards the start of the line */
                    POINT ptUnit[2] = { { 0, 0 }, { -1, 0 } };

                    IntLPtoDP(dc, (PPOINTL)ptUnit, 2);
                    for (i = 0; i < 4; i++) ptCorner[i].x += ptUnit[1].x - ptUnit[0].x;
                }
            }
            else
            {
                /* The corners as they are given, with the right and the bottom edge. Not known on Windows: other pens, and boxes
                   whose sides are exchanged or that have no area on the device */
                ptCorner[0].x = LeftRect;  ptCorner[0].y = TopRect;
                ptCorner[1].x = RightRect; ptCorner[1].y = TopRect;
                ptCorner[2].x = RightRect; ptCorner[2].y = BottomRect;
                ptCorner[3].x = LeftRect;  ptCorner[3].y = BottomRect;
                if (DC_bMirrored(dc))
                {
                    /* The outline lies where the box is, see IntLPtoDPShape */
                    for (i = 0; i < 4; i++)
                    {
                        if (ptCorner[i].x != LONG_MIN) ptCorner[i].x--;
                    }
                }
                IntLPtoDP(dc, (PPOINTL)ptCorner, 4);
            }

            pPath = PATH_CreatePath(5);
            if (!pPath)
            {
                /* No memory for the outline: the rectangle is filled but not outlined */
                ret = FALSE;
                goto cleanup;
            }
            dc->dclevel.flPath |= DCPATH_ACTIVE;
            dc->dclevel.hPath = pPath->BaseObject.hHmgr;
            for (i = 0; i < (bThin ? 4 : 5); i++)
            {
                if (!PATH_AddEntry(pPath, &ptCorner[i & 3],
                                   (i == 0) ? PT_MOVETO : (bThin && i == 3) ? PT_LINETO | PT_CLOSEFIGURE : PT_LINETO))
                    break;
            }
            bPathOk = (i == (bThin ? 4 : 5));
            if (bPathOk)
                pPath->pos = ptCorner[0];

            /* Close the path */
            pPath->state = PATH_Closed;
            dc->dclevel.flPath &= ~DCPATH_ACTIVE;

            /* Actually stroke a path. The stroke prepares the DC again and counts only its own bounds as drawn: what the
               rectangle counted before (its fill can lie outside the outline of the stroke) is added back. */
            rclOuter = dc->rclRedirDraw;
            ret = bPathOk && PATH_StrokePath(dc, pPath);
            DC_vRedirKeepOuter(dc, &rclOuter);

            /* Clear the path */
            PATH_UnlockPath(pPath);
            PATH_Delete(dc->dclevel.hPath);
            dc->dclevel.hPath = NULL;
        }
        else
        {
            /* One pattern around the box: from the top right corner to the left, then down, to the right, and up */
            ULONGLONG ullPos = 0;

            ret = ret && IntGdiStyledLineTo(dc, psurf, DestRect.right, DestRect.top, DestRect.left, DestRect.top,
                                            &DestRect, &ullPos);
            ret = ret && IntGdiStyledLineTo(dc, psurf, DestRect.left, DestRect.top, DestRect.left, DestRect.bottom,
                                            &DestRect, &ullPos);
            ret = ret && IntGdiStyledLineTo(dc, psurf, DestRect.left, DestRect.bottom, DestRect.right, DestRect.bottom,
                                            &DestRect, &ullPos);
            ret = ret && IntGdiStyledLineTo(dc, psurf, DestRect.right, DestRect.bottom, DestRect.right, DestRect.top,
                                            &DestRect, &ullPos);
        }
    }

cleanup:
    DC_vFinishBlit(dc, NULL);

    /* Move current position in DC?
       MSDN: The current position is neither used nor updated by Rectangle. */

    return ret;
}

BOOL
APIENTRY
NtGdiRectangle(HDC  hDC,
               int  LeftRect,
               int  TopRect,
               int  RightRect,
               int  BottomRect)
{
    DC   *dc;
    BOOL ret; // Default to failure

    dc = DC_LockDc(hDC);
    if (!dc)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    /* Do we rotate or shear? mxWorldToDevice (and its flAccel) is recalculated on demand: bring it up to date before
       reading the flag, it can still describe the previous transform (a scale under a new rotation). */
    DC_vUpdateWorldToDevice(dc);
    if (!(dc->pdcattr->mxWorldToDevice.flAccel & XFORM_SCALE))
    {
        POINTL DestCoords[4];
        ULONG PolyCounts = 4;

        /* What the polygon writes is added by IntGdiPolygon (a redirected window presents only that) */
        DC_vPrepareDCsForBlitEx(dc, NULL, NULL, NULL, DCPREP_ACCUM_DEST);

        DestCoords[0].x = DestCoords[3].x = LeftRect;
        DestCoords[0].y = DestCoords[1].y = TopRect;
        DestCoords[1].x = DestCoords[2].x = RightRect;
        DestCoords[2].y = DestCoords[3].y = BottomRect;
        if (PATH_IsPathOpen(dc->dclevel))
            ret = PATH_PolyPolygon(dc, DestCoords, (PINT)&PolyCounts, 1);
        else
            ret = IntDrawPolygons(dc, DestCoords, &PolyCounts, 1, TRUE);
        DC_vFinishBlit(dc, NULL);
    }
    else
    {
        ret = IntRectangle(dc, LeftRect, TopRect, RightRect, BottomRect );
    }

    DC_UnlockDc(dc);

    return ret;
}


BOOL
FASTCALL
IntRoundRect(
    PDC  dc,
    int  Left,
    int  Top,
    int  Right,
    int  Bottom,
    int  xCurveDiameter,
    int  yCurveDiameter)
{
    PDC_ATTR pdcattr;
    PBRUSH   pbrLine, pbrFill;
    RECTL RectBounds;
    LONG PenWidth, PenOrigWidth, PenWidthY;
    BOOL ret = TRUE; // Default to success
    BOOL bStroke, bRot, bWrapped, bEmptyWrapped;
    BRUSH brushTemp;

    ASSERT ( dc ); // Caller's responsibility to set this up

    if ( PATH_IsPathOpen(dc->dclevel) )
        return PATH_RoundRect ( dc, Left, Top, Right, Bottom,
                                xCurveDiameter, yCurveDiameter );

    if ((Left == Right) || (Top == Bottom)) return TRUE;

    /* A DC without a surface (the DC of a metafile, for one) draws nothing, but the call succeeds */
    if (NULL == dc->dclevel.pSurface)
        return TRUE;

    xCurveDiameter = max(abs( xCurveDiameter ), 1);
    yCurveDiameter = max(abs( yCurveDiameter ), 1);

    if (Right < Left)
    {
       INT tmp = Right; Right = Left; Left = tmp;
    }
    if (Bottom < Top)
    {
       INT tmp = Bottom; Bottom = Top; Top = tmp;
    }

    pdcattr = dc->pdcattr;

    if (pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
        DC_vUpdateFillBrush(dc);

    if (pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
        DC_vUpdateLineBrush(dc);

    pbrLine = PEN_ShareLockPen(pdcattr->hpen);
    if (!pbrLine)
    {
        /* Nothing to do, as we don't have a bitmap */
        EngSetLastError(ERROR_INTERNAL_ERROR);
        return FALSE;
    }

    PenOrigWidth = PenWidth = pbrLine->lWidth;
    if (pbrLine->ulPenStyle == PS_NULL) PenWidth = 0;
    PenWidthY = PenWidth;
    /* The width of the pen is in logical units: the mapping mode and the world transform scale it */
    if (PenWidth)
        PATH_GetPenDeviceWidths(dc, pbrLine, &PenWidth, &PenWidthY);

    RectBounds.left = Left;
    RectBounds.top = Top;
    RectBounds.right = Right;
    RectBounds.bottom = Bottom;

    IntLPtoDPShape(dc, &RectBounds);

    /* Device coordinates beyond +-2^27 wrap around to 28 bits, as on Windows (see IntWrapShapeCoord). The result also
       keeps the ring rasterisers and the rectangles derived from the box inside the int range */
    {
        LONG wl = IntWrapShapeCoord(RectBounds.left), wr = IntWrapShapeCoord(RectBounds.right);
        LONG wt = IntWrapShapeCoord(RectBounds.top), wb = IntWrapShapeCoord(RectBounds.bottom);
        bWrapped = (wl != RectBounds.left) || (wr != RectBounds.right) || (wt != RectBounds.top) || (wb != RectBounds.bottom);
        RectBounds.left = wl; RectBounds.right = wr; RectBounds.top = wt; RectBounds.bottom = wb;
    }

    /* A mapping mode or a world transform that flips an axis turns the box around */
    if (RectBounds.left > RectBounds.right)
    {
        INT tmp = RectBounds.right; RectBounds.right = RectBounds.left; RectBounds.left = tmp;
    }
    if (RectBounds.top > RectBounds.bottom)
    {
        INT tmp = RectBounds.bottom; RectBounds.bottom = RectBounds.top; RectBounds.top = tmp;
    }

    /* A box the wrap left no wider or higher than one pixel draws nothing (oracle: 1 pixel wide boxes of the wrap,
       VERIFY ON ORACLE for such boxes that were not wrapped) */
    bEmptyWrapped = bWrapped && (((LONGLONG)RectBounds.right - RectBounds.left <= 1) ||
                                 ((LONGLONG)RectBounds.bottom - RectBounds.top <= 1));

    /* The pen of a PS_INSIDEFRAME pen lies inside the box, in device pixels */
    if (pbrLine->ulPenStyle == PS_INSIDEFRAME)
    {
       if (2*(LONGLONG)PenWidth > (LONGLONG)RectBounds.right - RectBounds.left) PenWidth = (RectBounds.right - RectBounds.left + 1)/2;
       if (2*(LONGLONG)PenWidthY > (LONGLONG)RectBounds.bottom - RectBounds.top) PenWidthY = (RectBounds.bottom - RectBounds.top + 1)/2;
       RectBounds.left   += PenWidth / 2;
       RectBounds.right  -= (PenWidth - 1) / 2;
       RectBounds.top    += PenWidthY / 2;
       RectBounds.bottom -= (PenWidthY - 1) / 2;
    }

    if (!PenWidth) PenWidth = 1;
    if (!PenWidthY) PenWidthY = 1;

    /* A wide pen is centred on the outline: the outline is a stroked path. So is the outline under a rotation of the world
       transform, which turns the shape (and its fill) as well. The ring rasteriser draws the other pens, with the pen as wide
       as it is on the device */
    bRot = PATH_IsWorldRotated(dc);
    bStroke = bRot || PATH_IsShapeStroked(dc, pbrLine);
    if (bEmptyWrapped && !bStroke)
    {
        PEN_ShareUnlockPen(pbrLine);
        return TRUE;
    }
    if (!bStroke)
        pbrLine->lWidth = PenWidth;

    RectBounds.left   += dc->ptlDCOrig.x;
    RectBounds.top    += dc->ptlDCOrig.y;
    RectBounds.right  += dc->ptlDCOrig.x;
    RectBounds.bottom += dc->ptlDCOrig.y;

    pbrFill = BRUSH_ShareLockBrush(pdcattr->hbrush);
    if (!pbrFill)
    {
        DPRINT1("FillRound Fail\n");
        EngSetLastError(ERROR_INTERNAL_ERROR);
        ret = FALSE;
    }
    else
    {

        /* As the ellipse */
        DC_vPrepareDCsForBlitEx(dc, &RectBounds, NULL, NULL, DCPREP_ACCUM_DEST);

        RtlCopyMemory(&brushTemp, pbrFill, sizeof(brushTemp));
        brushTemp.ptOrigin.x += RectBounds.left - Left;
        brushTemp.ptOrigin.y += RectBounds.top - Top;
        ret = bStroke ? TRUE : IntFillRoundRect( dc,
                                RectBounds.left,
                                RectBounds.top,
                                RectBounds.right,
                                RectBounds.bottom,
                                xCurveDiameter,
                                yCurveDiameter,
                                &brushTemp);
        BRUSH_ShareUnlockBrush(pbrFill);

        if (ret && !bStroke)
        {
           ret = IntDrawRoundRect( dc,
                      RectBounds.left,
                       RectBounds.top,
                     RectBounds.right,
                    RectBounds.bottom,
                       xCurveDiameter,
                       yCurveDiameter,
                       pbrLine,
                       PenWidthY);
        }

        DC_vFinishBlit(dc, NULL);

        if (ret && bStroke)
            ret = PATH_DrawShape(dc, PATH_SHAPE_ROUNDRECT, Left, Top, Right, Bottom,
                                 xCurveDiameter, yCurveDiameter, 0, 0, GdiTypeArc, bRot);
    }


    pbrLine->lWidth = PenOrigWidth;
    PEN_ShareUnlockPen(pbrLine);
    return ret;
}

BOOL
APIENTRY
NtGdiRoundRect(
    HDC  hDC,
    int  LeftRect,
    int  TopRect,
    int  RightRect,
    int  BottomRect,
    int  Width,
    int  Height)
{
    DC   *dc = DC_LockDc(hDC);
    BOOL  ret = FALSE; /* Default to failure */

    DPRINT("NtGdiRoundRect(0x%p,%i,%i,%i,%i,%i,%i)\n",hDC,LeftRect,TopRect,RightRect,BottomRect,Width,Height);
    if ( !dc )
    {
        DPRINT1("NtGdiRoundRect() - hDC is invalid\n");
        EngSetLastError(ERROR_INVALID_HANDLE);
    }
    else
    {
        ret = IntRoundRect ( dc, LeftRect, TopRect, RightRect, BottomRect, Width, Height );
        DC_UnlockDc ( dc );
    }

    return ret;
}

BOOL
NTAPI
GreGradientFill(
    HDC hdc,
    PTRIVERTEX pVertex,
    ULONG nVertex,
    PVOID pMesh,
    ULONG nMesh,
    ULONG ulMode)
{
    PDC pdc;
    SURFACE *psurf;
    EXLATEOBJ exlo;
    RECTL rclExtent;
    POINTL ptlDitherOrg;
    ULONG i;
    BOOL bRet, bMirror = FALSE;

    /* Check parameters */
    if (ulMode == GRADIENT_FILL_TRIANGLE)
    {
        PGRADIENT_TRIANGLE pTriangle = (PGRADIENT_TRIANGLE)pMesh;

        for (i = 0; i < nMesh; i++, pTriangle++)
        {
            if (pTriangle->Vertex1 >= nVertex ||
                pTriangle->Vertex2 >= nVertex ||
                pTriangle->Vertex3 >= nVertex)
            {
                EngSetLastError(ERROR_INVALID_PARAMETER);
                return FALSE;
            }
        }
    }
    else
    {
        PGRADIENT_RECT pRect = (PGRADIENT_RECT)pMesh;
        for (i = 0; i < nMesh; i++, pRect++)
        {
            if (pRect->UpperLeft >= nVertex || pRect->LowerRight >= nVertex)
            {
                EngSetLastError(ERROR_INVALID_PARAMETER);
                return FALSE;
            }
        }
    }

    /* Lock the output DC */
    pdc = DC_LockDc(hdc);
    if(!pdc)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (!pdc->dclevel.pSurface)
    {
        /* Memory DC with no surface selected */
        DC_UnlockDc(pdc);
        return TRUE; // CHECKME
    }

    /* Calculate extent */
    rclExtent.left = rclExtent.right = pVertex->x;
    rclExtent.top = rclExtent.bottom = pVertex->y;
    for (i = 0; i < nVertex; i++)
    {
        rclExtent.left = min(rclExtent.left, (pVertex + i)->x);
        rclExtent.right = max(rclExtent.right, (pVertex + i)->x);
        rclExtent.top = min(rclExtent.top, (pVertex + i)->y);
        rclExtent.bottom = max(rclExtent.bottom, (pVertex + i)->y);
    }
    IntLPtoDPBox(pdc, &rclExtent);
    if (DC_bMirrored(pdc))
    {
        bMirror = rclExtent.left > rclExtent.right;
        RECTL_vMakeWellOrdered(&rclExtent);
    }

    rclExtent.left   += pdc->ptlDCOrig.x;
    rclExtent.right  += pdc->ptlDCOrig.x;
    rclExtent.top    += pdc->ptlDCOrig.y;
    rclExtent.bottom += pdc->ptlDCOrig.y;

    if (RECTL_bIsEmptyRect(&rclExtent))
    {
        DC_UnlockDc(pdc);
        return TRUE;
    }

    /* Offset vertex for rectangles */
    if (ulMode == GRADIENT_FILL_RECT_H ||
        ulMode == GRADIENT_FILL_RECT_V)
    {
        for (i = 0; i < nVertex; i++)
        {
            /* The corners of a rectangle, as IntLPtoDPBox takes them */
            IntLPtoDP(pdc, (LPPOINT)&pVertex[i], 1);
            if (DC_bMirrored(pdc) && pVertex[i].x != LONG_MAX)
                pVertex[i].x++;
            pVertex[i].x += pdc->ptlDCOrig.x;
            pVertex[i].y += pdc->ptlDCOrig.y;
        }
    }

    ptlDitherOrg.x = ptlDitherOrg.y = 0;
    IntLPtoDP(pdc, (LPPOINT)&ptlDitherOrg, 1);

    ptlDitherOrg.x += pdc->ptlDCOrig.x;
    ptlDitherOrg.y += pdc->ptlDCOrig.y;

   if (pdc->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
   {
      IntUpdateBoundsRect(pdc, &rclExtent);
   }

    /* A redirected window presents what the fill writes: the rectangles lie within the bounds of their device
       vertices; triangles count the clip bounds */
    DC_vPrepareDCsForBlitEx(pdc, &rclExtent, NULL, NULL, DCPREP_ACCUM_DEST);
    if (ulMode == GRADIENT_FILL_RECT_H || ulMode == GRADIENT_FILL_RECT_V)
    {
        RECTL rcDrawn;

        rcDrawn.left = rcDrawn.right = pVertex[0].x;
        rcDrawn.top = rcDrawn.bottom = pVertex[0].y;
        for (i = 1; i < nVertex; i++)
        {
            rcDrawn.left = min(rcDrawn.left, pVertex[i].x);
            rcDrawn.right = max(rcDrawn.right, pVertex[i].x);
            rcDrawn.top = min(rcDrawn.top, pVertex[i].y);
            rcDrawn.bottom = max(rcDrawn.bottom, pVertex[i].y);
        }
        DC_vRedirAddInclusive(pdc, &rcDrawn, 0);
    }
    else
    {
        DC_vRedirAddDrawn(pdc, &pdc->erclClip);
    }

    psurf = pdc->dclevel.pSurface;

    EXLATEOBJ_vInitialize(&exlo, &gpalRGB, psurf->ppal, 0, 0, 0);

    /* The engine starts with the first vertex on the left side */
    if (ulMode == GRADIENT_FILL_RECT_H && bMirror)
    {
        PGRADIENT_RECT pgr = pMesh;

        for (i = 0; i < nMesh; i++)
        {
            ULONG ulFirst = pgr[i].UpperLeft;

            pgr[i].UpperLeft = pgr[i].LowerRight;
            pgr[i].LowerRight = ulFirst;
        }
    }

    bRet = IntEngGradientFill(&psurf->SurfObj,
                             (CLIPOBJ *)&pdc->co,
                             &exlo.xlo,
                             pVertex,
                             nVertex,
                             pMesh,
                             nMesh,
                             &rclExtent,
                             &ptlDitherOrg,
                             ulMode);

    EXLATEOBJ_vCleanup(&exlo);
    DC_vFinishBlit(pdc, NULL);
    DC_UnlockDc(pdc);

    return bRet;
}

BOOL
APIENTRY
NtGdiGradientFill(
    HDC hdc,
    PTRIVERTEX pVertex,
    ULONG nVertex,
    PVOID pMesh,
    ULONG nMesh,
    ULONG ulMode)
{
    BOOL bRet;
    PTRIVERTEX SafeVertex;
    PVOID SafeMesh;
    ULONG cbVertex, cbMesh, cbTotal;
    NTSTATUS Status;

    /* Validate parameters */
    if (!pVertex || !nVertex || !pMesh || !nMesh)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    switch (ulMode)
    {
        case GRADIENT_FILL_RECT_H:
        case GRADIENT_FILL_RECT_V:
            Status = RtlULongMult(nMesh, sizeof(GRADIENT_RECT), &cbMesh);
            break;
        case GRADIENT_FILL_TRIANGLE:
            Status = RtlULongMult(nMesh, sizeof(GRADIENT_TRIANGLE), &cbMesh);
            break;
        default:
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
    }

    /* Each size, and their sum, has to fit in a ULONG: GreGradientFill walks nVertex and nMesh entries
       of the copy */
    if (!NT_SUCCESS(Status) ||
        !NT_SUCCESS(RtlULongMult(nVertex, sizeof(TRIVERTEX), &cbVertex)) ||
        !NT_SUCCESS(RtlULongAdd(cbVertex, cbMesh, &cbTotal)))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Allocate a kernel mode buffer */
    SafeVertex = ExAllocatePoolWithTag(PagedPool, cbTotal, TAG_SHAPE);
    if(!SafeVertex)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    SafeMesh = (PVOID)((ULONG_PTR)SafeVertex + cbVertex);

    /* Copy the parameters to kernel mode */
    _SEH2_TRY
    {
        ProbeForRead(pVertex, cbVertex, 1);
        ProbeForRead(pMesh, cbMesh, 1);
        RtlCopyMemory(SafeVertex, pVertex, cbVertex);
        RtlCopyMemory(SafeMesh, pMesh, cbMesh);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ExFreePoolWithTag(SafeVertex, TAG_SHAPE);
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(return FALSE;)
    }
    _SEH2_END;

    /* Call the internal function */
    bRet = GreGradientFill(hdc, SafeVertex, nVertex, SafeMesh, nMesh, ulMode);

    /* Cleanup and return result */
    ExFreePoolWithTag(SafeVertex, TAG_SHAPE);
    return bRet;
}

BOOL APIENTRY
NtGdiExtFloodFill(
    HDC  hDC,
    INT  XStart,
    INT  YStart,
    COLORREF  Color,
    UINT  FillType)
{
    PDC dc;
#if 0
    PDC_ATTR   pdcattr;
#endif
    SURFACE    *psurf;
    EXLATEOBJ  exlo;
    BOOL       Ret = FALSE;
    RECTL      DestRect, SurfRect;
    POINTL     Pt;
    ULONG      ConvColor;
    PREGION    prgn;
    INTENG_ENTER_LEAVE EnterLeave;
    POINTL     Translate;
    SURFOBJ    *psoOutput;

    dc = DC_LockDc(hDC);
    if (!dc)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (!dc->dclevel.pSurface)
    {
        Ret = TRUE;
        goto cleanup;
    }

#if 0
    pdcattr = dc->pdcattr;
#endif

    Pt.x = XStart;
    Pt.y = YStart;
    IntLPtoDP(dc, (LPPOINT)&Pt, 1);

    /* The fill can reach the whole DC */
    RECTL_vSetRect(&DestRect, 0, 0, dc->dclevel.sizl.cx, dc->dclevel.sizl.cy);
    DC_vPrepareDCsForBlit(dc, &DestRect, NULL, NULL);

    psurf = dc->dclevel.pSurface;

    prgn = dc->prgnRao ? dc->prgnRao : dc->prgnVis;
    if (prgn)
    {
        Ret = REGION_PtInRegion(prgn, Pt.x, Pt.y);
        if (Ret)
            REGION_GetRgnBox(prgn, (LPRECT)&DestRect);
        else
        {
            DC_vFinishBlit(dc, NULL);
            goto cleanup;
        }
    }
    else
    {
        RECTL_vSetRect(&DestRect, 0, 0, psurf->SurfObj.sizlBitmap.cx, psurf->SurfObj.sizlBitmap.cy);
    }

    if (dc->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
    {
       IntUpdateBoundsRect(dc, &DestRect);
    }

    EXLATEOBJ_vInitialize(&exlo, &gpalRGB, psurf->ppal, 0, 0xffffff, 0);

    /* Only solid fills supported for now
     * How to support pattern brushes and non standard surfaces (not offering dib functions):
     * Version a (most likely slow): call DrvPatBlt for every pixel
     * Version b: create a flood mask and let MaskBlt blit a masked brush */
    ConvColor = XLATEOBJ_iXlate(&exlo.xlo, Color);

    /* From here on in the coordinates of the surface, and nothing outside it: the fill writes the pixels itself */
    RECTL_vOffsetRect(&DestRect, dc->ptlDCOrig.x, dc->ptlDCOrig.y);
    Pt.x += dc->ptlDCOrig.x;
    Pt.y += dc->ptlDCOrig.y;
    RECTL_vSetRect(&SurfRect, 0, 0, psurf->SurfObj.sizlBitmap.cx, psurf->SurfObj.sizlBitmap.cy);

    /* A device managed surface has no bits: fill a copy of the area, which
     * IntEngEnter gets and IntEngLeave puts back through DrvCopyBits */
    if (RECTL_bIntersectRect(&DestRect, &DestRect, &SurfRect) &&
        RECTL_bPointInRect(&DestRect, Pt.x, Pt.y) &&
        IntEngEnter(&EnterLeave, &psurf->SurfObj, &DestRect, FALSE, &Translate, &psoOutput))
    {
        RECTL_vOffsetRect(&DestRect, Translate.x, Translate.y);
        Pt.x += Translate.x;
        Pt.y += Translate.y;
        Ret = DIB_XXBPP_FloodFillSolid(psoOutput, &dc->eboFill.BrushObject, &DestRect, &Pt, ConvColor, FillType);
        if (!IntEngLeave(&EnterLeave))
            Ret = FALSE;
    }
    else
    {
        Ret = FALSE;
    }

    DC_vFinishBlit(dc, NULL);

    EXLATEOBJ_vCleanup(&exlo);

cleanup:
    DC_UnlockDc(dc);
    return Ret;
}

/* EOF */
