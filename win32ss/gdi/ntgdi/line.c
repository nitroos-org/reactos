/*
 * PROJECT:         ReactOS Win32k Subsystem
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            win32ss/gdi/ntgdi/line.c
 * PURPOSE:         Line functions
 * PROGRAMMERS:     ...
 */

#include <win32k.h>

#define NDEBUG
#include <debug.h>

DBG_DEFAULT_CHANNEL(GdiLine);

// Some code from the WINE project source (www.winehq.com)

VOID FASTCALL
AddPenLinesBounds(PDC dc, int count, POINT *points)
{
    DWORD join, endcap;
    RECTL bounds, rect;
    LONG lWidth, lPen, lPenX, lPenY;
    PBRUSH pbrLine;

    /* Get BRUSH from current pen. */
    pbrLine = dc->dclevel.pbrLine;
    ASSERT(pbrLine);

    lWidth = 0;

    // Setup bounds
    bounds.left = bounds.top = INT_MAX;
    bounds.right = bounds.bottom = INT_MIN;

    /* The width of the pen is in logical units: the mapping mode and the world transform scale it (the larger extent
       of an elliptical pen counts) */
    PATH_GetPenDeviceWidths(dc, pbrLine, &lPenX, &lPenY);
    lPen = max(lPenX, lPenY);

    if (((pbrLine->ulPenStyle & PS_TYPE_MASK) & PS_GEOMETRIC) || lPen > 1)
    {
        /* Windows uses some heuristics to estimate the distance from the point that will be painted */
        lWidth = lPen + 2;
        endcap = (PS_ENDCAP_MASK & pbrLine->ulPenStyle);
        join   = (PS_JOIN_MASK   & pbrLine->ulPenStyle);
        if (join == PS_JOIN_MITER)
        {
           lWidth *= 5;
           if (endcap == PS_ENDCAP_SQUARE) lWidth = (lWidth * 3 + 1) / 2;
        }
        else
        {
           if (endcap == PS_ENDCAP_SQUARE) lWidth -= lWidth / 4;
           else lWidth = (lWidth + 1) / 2;
        }
    }

    while (count-- > 0)
    {
        rect.left   = points->x - lWidth;
        rect.top    = points->y - lWidth;
        rect.right  = points->x + lWidth + 1;
        rect.bottom = points->y + lWidth + 1;
        RECTL_bUnionRect(&bounds, &bounds, &rect);
        points++;
    }

    DPRINT("APLB dc %p l %d t %d\n",dc,rect.left,rect.top);
    DPRINT("                 r %d b %d\n",rect.right,rect.bottom);

    {
       RECTL rcRgn = dc->erclClip; // Use the clip box for now.

       if (RECTL_bIntersectRect( &rcRgn, &rcRgn, &bounds ))
           IntUpdateBoundsRect(dc, &rcRgn);
       else
           IntUpdateBoundsRect(dc, &bounds);
    }
}

// Should use Fx in Point
//
BOOL FASTCALL
IntGdiMoveToEx(DC      *dc,
               int     X,
               int     Y,
               LPPOINT Point)
{
    PDC_ATTR pdcattr = dc->pdcattr;
    if ( Point )
    {
        if ( pdcattr->ulDirty_ & DIRTY_PTLCURRENT ) // Double hit!
        {
            Point->x = pdcattr->ptfxCurrent.x; // ret prev before change.
            Point->y = pdcattr->ptfxCurrent.y;
            IntDPtoLP ( dc, Point, 1);         // Reconvert back.
        }
        else
        {
            Point->x = pdcattr->ptlCurrent.x;
            Point->y = pdcattr->ptlCurrent.y;
        }
    }
    pdcattr->ptlCurrent.x = X;
    pdcattr->ptlCurrent.y = Y;
    pdcattr->ptfxCurrent = pdcattr->ptlCurrent;
    CoordLPtoDP(dc, &pdcattr->ptfxCurrent); // Update fx
    pdcattr->ulDirty_ &= ~(DIRTY_PTLCURRENT|DIRTY_PTFXCURRENT|DIRTY_STYLESTATE);

    return TRUE;
}

BOOL FASTCALL
GreMoveTo( HDC hdc,
           INT x,
           INT y,
           LPPOINT pptOut)
{
   BOOL Ret;
   PDC dc;
   if (!(dc = DC_LockDc(hdc)))
   {
      EngSetLastError(ERROR_INVALID_HANDLE);
      return FALSE;
   }
   Ret = IntGdiMoveToEx(dc, x, y, pptOut);
   DC_UnlockDc(dc);
   return Ret;
}

// Should use Fx in pt
//
VOID FASTCALL
IntGetCurrentPositionEx(PDC dc, LPPOINT pt)
{
    PDC_ATTR pdcattr = dc->pdcattr;

    if ( pt )
    {
        if (pdcattr->ulDirty_ & DIRTY_PTFXCURRENT)
        {
            pdcattr->ptfxCurrent = pdcattr->ptlCurrent;
            CoordLPtoDP(dc, &pdcattr->ptfxCurrent); // Update fx
            pdcattr->ulDirty_ &= ~(DIRTY_PTFXCURRENT|DIRTY_STYLESTATE);
        }
        pt->x = pdcattr->ptlCurrent.x;
        pt->y = pdcattr->ptlCurrent.y;
    }
}

/*
 * One line of the current pen between device points. A pen made by CreatePen with a dash pattern paints the gaps of the
 * pattern in the background colour while the background mode is OPAQUE. *pStylePos is where the pattern is: the lines of one
 * Polyline or Rectangle, and LineTo after LineTo, go on with it.
 */
BOOL
FASTCALL
IntGdiStyledLineTo(
    _In_ PDC dc,
    _In_ SURFACE *psurf,
    _In_ LONG x1,
    _In_ LONG y1,
    _In_ LONG x2,
    _In_ LONG y2,
    _In_ RECTL *prcBounds,
    _Inout_ ULONGLONG *pStylePos)
{
    PDC_ATTR pdcattr = dc->pdcattr;
    PBRUSH pbrLine = dc->dclevel.pbrLine;
    BOOLEAN bGaps = FALSE;

    if (pbrLine->dwStyleCount != 0 && (pbrLine->flAttrs & BR_IS_OLDSTYLEPEN) && pdcattr->jBkMode == OPAQUE)
    {
        if (pdcattr->ulDirty_ & DIRTY_BACKGROUND)
            DC_vUpdateBackgroundBrush(dc);
        bGaps = TRUE;
    }

    return IntEngLineToStyled(&psurf->SurfObj,
                              (CLIPOBJ *)&dc->co,
                              &dc->eboLine.BrushObject,
                              x1, y1, x2, y2,
                              prcBounds,
                              ROP2_TO_MIX(pdcattr->jROP2),
                              pStylePos,
                              dc->eboBackground.BrushObject.iSolidColor,
                              bGaps);
}

BOOL FASTCALL
IntGdiLineTo(DC  *dc,
             int XEnd,
             int YEnd)
{
    SURFACE *psurf;
    BOOL      Ret = TRUE;
    PBRUSH pbrLine;
    RECTL     Bounds;
    POINT     Points[2];
    PDC_ATTR  pdcattr;
    PPATH     pPath;

    ASSERT_DC_PREPARED(dc);

    pdcattr = dc->pdcattr;

    if (PATH_IsPathOpen(dc->dclevel))
    {
        Ret = PATH_LineTo(dc, XEnd, YEnd);
    }
    else
    {
        psurf = dc->dclevel.pSurface;
        if (NULL == psurf)
        {
            /* A DC without a surface (the DC of a metafile, for one) draws nothing, but the call succeeds
               and the current position moves to the end point */
            Ret = TRUE;
            goto Exit;
        }

        Points[0].x = pdcattr->ptlCurrent.x;
        Points[0].y = pdcattr->ptlCurrent.y;
        Points[1].x = XEnd;
        Points[1].y = YEnd;

        IntLPtoDP(dc, Points, 2);

        /* Device coordinates beyond +-2^27 wrap around to 28 bits, as on Windows (measured for the pens that are not
           solid: a solid pen never gets here with such a coordinate, NtGdiLineTo refuses it) */
        Points[0].x = IntWrapShapeCoord(Points[0].x);
        Points[0].y = IntWrapShapeCoord(Points[0].y);
        Points[1].x = IntWrapShapeCoord(Points[1].x);
        Points[1].y = IntWrapShapeCoord(Points[1].y);

        /* The DCOrg is in device coordinates */
        Points[0].x += dc->ptlDCOrig.x;
        Points[0].y += dc->ptlDCOrig.y;
        Points[1].x += dc->ptlDCOrig.x;
        Points[1].y += dc->ptlDCOrig.y;

        Bounds.left = min(Points[0].x, Points[1].x);
        Bounds.top = min(Points[0].y, Points[1].y);
        Bounds.right = max(Points[0].x, Points[1].x);
        Bounds.bottom = max(Points[0].y, Points[1].y);

        /* Get BRUSH from current pen. */
        pbrLine = dc->dclevel.pbrLine;
        ASSERT(pbrLine);

        if (dc->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
        {
           DPRINT("Bounds dc %p l %d t %d\n",dc,Bounds.left,Bounds.top);
           DPRINT("                   r %d b %d\n",Bounds.right,Bounds.bottom);
           AddPenLinesBounds(dc, 2, Points);
        }

        if (!(pbrLine->flAttrs & BR_IS_NULL))
        {
            if (PATH_IsWidePen(dc, pbrLine) || PATH_IsThinBrushedPen(dc, pbrLine))
            {
                /* A wide pen reaches past the points: the clip bounds count as drawn */
                DC_vRedirAddDrawn(dc, &dc->erclClip);

                /* Clear the path */
                PATH_Delete(dc->dclevel.hPath);
                dc->dclevel.hPath = NULL;

                /* Begin a path */
                pPath = PATH_CreatePath(2);
                if (!pPath)
                {
                    /* No memory: nothing drawn, the current position stays */
                    Ret = FALSE;
                }
                else
                {
                dc->dclevel.flPath |= DCPATH_ACTIVE;
                dc->dclevel.hPath = pPath->BaseObject.hHmgr;
                IntGetCurrentPositionEx(dc, &pPath->pos);
                IntLPtoDP(dc, &pPath->pos, 1);

                PATH_MoveTo(dc, pPath);
                PATH_LineTo(dc, XEnd, YEnd);

                /* Close the path */
                pPath->state = PATH_Closed;
                dc->dclevel.flPath &= ~DCPATH_ACTIVE;

                /* Actually stroke a path */
                Ret = PATH_StrokePath(dc, pPath);

                /* Clear the path */
                PATH_UnlockPath(pPath);
                PATH_Delete(dc->dclevel.hPath);
                dc->dclevel.hPath = NULL;
                }
            }
            else
            {
                DC_vRedirAddPoints(dc, (PPOINTL)Points, 2);
                /* A MoveTo started the pattern again; the lines after it go on with it */
                if (pdcattr->ulDirty_ & DIRTY_STYLESTATE)
                    dc->ullStylePos = 0;
                Ret = IntGdiStyledLineTo(dc, psurf, Points[0].x, Points[0].y, Points[1].x, Points[1].y,
                                         &Bounds, &dc->ullStylePos);
            }
        }
    }

Exit:
    if (Ret)
    {
        pdcattr->ptlCurrent.x = XEnd;
        pdcattr->ptlCurrent.y = YEnd;
        pdcattr->ptfxCurrent = pdcattr->ptlCurrent;
        CoordLPtoDP(dc, &pdcattr->ptfxCurrent); // Update fx
        pdcattr->ulDirty_ &= ~(DIRTY_PTLCURRENT|DIRTY_PTFXCURRENT|DIRTY_STYLESTATE);
    }

    return Ret;
}

/* bContinue: the lines go on with the dash pattern of the lines drawn before them (LineTo, PolylineTo, PolyBezierTo: from
   the current position). Otherwise they start the pattern at their first point. Either way the pattern of the lines
   after them goes on from where these ended. */
static BOOL FASTCALL IntGdiPolylineCont(DC *dc, LPPOINT pt, int Count, BOOL bContinue);

static BOOL FASTCALL
IntGdiPolyBezierCont(DC      *dc,
                     LPPOINT pt,
                     DWORD   Count,
                     BOOL    bContinue)
{
    BOOL ret = FALSE; // Default to FAILURE

    if ( PATH_IsPathOpen(dc->dclevel) )
    {
        return PATH_PolyBezier ( dc, pt, Count );
    }

    /* We'll convert it into line segments and draw them using Polyline */
    {
        POINT *Pts;
        INT nOut;

        Pts = GDI_Bezier ( pt, Count, &nOut );
        if ( Pts )
        {
            ret = IntGdiPolylineCont(dc, Pts, nOut, bContinue);
            ExFreePoolWithTag(Pts, TAG_BEZIER);
        }
    }

    return ret;
}

BOOL FASTCALL
IntGdiPolyBezier(DC      *dc,
                 LPPOINT pt,
                 DWORD   Count)
{
    return IntGdiPolyBezierCont(dc, pt, Count, FALSE);
}

BOOL FASTCALL
IntGdiPolyBezierTo(DC      *dc,
                   LPPOINT pt,
                   DWORD  Count)
{
    BOOL ret = FALSE; // Default to failure
    PDC_ATTR pdcattr = dc->pdcattr;

    if ( PATH_IsPathOpen(dc->dclevel) )
        ret = PATH_PolyBezierTo ( dc, pt, Count );
    else if (Count < MAXLONG / sizeof(POINT)) /* We'll do it using PolyBezier */
    {
        POINT *npt;
        npt = ExAllocatePoolWithTag(PagedPool,
                                    sizeof(POINT) * (Count + 1),
                                    TAG_BEZIER);
        if ( npt )
        {
            npt[0].x = pdcattr->ptlCurrent.x;
            npt[0].y = pdcattr->ptlCurrent.y;
            memcpy(npt + 1, pt, sizeof(POINT) * Count);
            ret = IntGdiPolyBezierCont(dc, npt, Count+1, TRUE);
            ExFreePoolWithTag(npt, TAG_BEZIER);
        }
    }
    if ( ret )
    {
        pdcattr->ptlCurrent.x = pt[Count-1].x;
        pdcattr->ptlCurrent.y = pt[Count-1].y;
        pdcattr->ptfxCurrent = pdcattr->ptlCurrent;
        CoordLPtoDP(dc, &pdcattr->ptfxCurrent); // Update fx
        pdcattr->ulDirty_ &= ~(DIRTY_PTLCURRENT|DIRTY_PTFXCURRENT|DIRTY_STYLESTATE);
    }

    return ret;
}

BOOL FASTCALL
IntGdiPolyline(DC      *dc,
               LPPOINT pt,
               int     Count)
{
    return IntGdiPolylineCont(dc, pt, Count, FALSE);
}

static BOOL FASTCALL
IntGdiPolylineCont(DC      *dc,
                   LPPOINT pt,
                   int     Count,
                   BOOL    bContinue)
{
    SURFACE *psurf;
    BRUSH *pbrLine;
    LPPOINT Points;
    BOOL Ret = TRUE;
    LONG i;
    PPATH pPath;
    BOOL bPathOk;
    RECTL rclOuter;

    /* The copy of the points is allocated with a 32 bit size */
    if (Count < 0 || (ULONG)Count > MAXULONG / sizeof(POINT))
    {
        return FALSE;
    }

    if (!dc->dclevel.pSurface)
    {
        return TRUE;
    }

    /* What the lines write is added below (a redirected window presents only that) */
    rclOuter = dc->rclRedirDraw;
    DC_vPrepareDCsForBlitEx(dc, NULL, NULL, NULL, DCPREP_ACCUM_DEST);
    psurf = dc->dclevel.pSurface;

    /* Get BRUSHOBJ from current pen. */
    pbrLine = dc->dclevel.pbrLine;
    ASSERT(pbrLine);

    if (!(pbrLine->flAttrs & BR_IS_NULL))
    {
        Points = EngAllocMem(0, Count * sizeof(POINT), GDITAG_TEMP);
        if (Points != NULL)
        {
            RtlCopyMemory(Points, pt, Count * sizeof(POINT));
            IntLPtoDP(dc, Points, Count);

            /* Offset the array of points by the DC origin. Device coordinates beyond +-2^27 wrap around to 28 bits as
               on Windows (see IntWrapShapeCoord): this is the path of Polyline, PolyBezier and StrokePath */
            for (i = 0; i < Count; i++)
            {
                Points[i].x = IntWrapShapeCoord(Points[i].x);
                Points[i].y = IntWrapShapeCoord(Points[i].y);
                Points[i].x += dc->ptlDCOrig.x;
                Points[i].y += dc->ptlDCOrig.y;
            }

            if (dc->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
            {
               AddPenLinesBounds(dc, Count, Points);
            }

            if (PATH_IsWidePen(dc, pbrLine) || PATH_IsThinBrushedPen(dc, pbrLine))
            {
                /* A wide pen reaches past the points: the clip bounds count as drawn */
                DC_vRedirAddDrawn(dc, &dc->erclClip);

                /* Clear the path */
                PATH_Delete(dc->dclevel.hPath);
                dc->dclevel.hPath = NULL;

                /* Begin a path. Points are device coordinates plus the DC origin by now, and a path holds device
                   coordinates without the origin: add the entries as they are. PATH_MoveTo/PATH_LineTo would
                   transform them again, replace the first point by the current position when the application has
                   moved it, and move the current position (Polyline neither uses nor changes it). */
                pPath = PATH_CreatePath(Count);
                if (!pPath)
                {
                    /* No memory: nothing drawn */
                    Ret = FALSE;
                    EngFreeMem(Points);
                    goto Exit;
                }
                dc->dclevel.flPath |= DCPATH_ACTIVE;
                dc->dclevel.hPath = pPath->BaseObject.hHmgr;
                for (i = 0; i < Count; ++i)
                {
                    POINT ptDev = Points[i];

                    ptDev.x -= dc->ptlDCOrig.x;
                    ptDev.y -= dc->ptlDCOrig.y;
                    if (!PATH_AddEntry(pPath, &ptDev, (i == 0) ? PT_MOVETO : PT_LINETO))
                        break;
                }
                bPathOk = (i == Count);
                if (bPathOk)
                    pPath->pos = pPath->pPoints[0];

                /* Close the path */
                pPath->state = PATH_Closed;
                dc->dclevel.flPath &= ~DCPATH_ACTIVE;

                /* Actually stroke a path */
                Ret = bPathOk && PATH_StrokePath(dc, pPath);

                /* Clear the path */
                PATH_UnlockPath(pPath);
                PATH_Delete(dc->dclevel.hPath);
                dc->dclevel.hPath = NULL;
            }
            else
            {
                DC_vRedirAddPoints(dc, (PPOINTL)Points, Count);
                /* The lines are one pattern. It goes on with the one of the lines before them when they continue from the
                   current position (a MoveTo started it again), else it starts at their first point. The lines after
                   go on with it from where these ended. */
                {
                    RECTL rcSeg;

                    if (!bContinue || (dc->pdcattr->ulDirty_ & DIRTY_STYLESTATE))
                        dc->ullStylePos = 0;
                    dc->pdcattr->ulDirty_ &= ~DIRTY_STYLESTATE;

                    Ret = FALSE;
                    for (i = 1; i < Count; i++)
                    {
                        rcSeg.left = min(Points[i-1].x, Points[i].x);
                        rcSeg.top = min(Points[i-1].y, Points[i].y);
                        rcSeg.right = max(Points[i-1].x, Points[i].x);
                        rcSeg.bottom = max(Points[i-1].y, Points[i].y);
                        Ret = IntGdiStyledLineTo(dc, psurf, Points[i-1].x, Points[i-1].y, Points[i].x, Points[i].y,
                                                 &rcSeg, &dc->ullStylePos);
                        if (!Ret)
                            break;
                    }
                }
            }
            EngFreeMem(Points);
        }
        else
        {
            Ret = FALSE;
        }
    }

Exit:
    DC_vFinishBlit(dc, NULL);
    DC_vRedirKeepOuter(dc, &rclOuter);

    return Ret;
}

BOOL FASTCALL
IntGdiPolylineTo(DC      *dc,
                 LPPOINT pt,
                 DWORD   Count)
{
    BOOL ret = FALSE; // Default to failure
    PDC_ATTR pdcattr = dc->pdcattr;

    if (PATH_IsPathOpen(dc->dclevel))
    {
        ret = PATH_PolylineTo(dc, pt, Count);
    }
    else if (Count < MAXLONG / sizeof(POINT)) /* Do it using Polyline */
    {
        POINT *pts = ExAllocatePoolWithTag(PagedPool,
                                           sizeof(POINT) * (Count + 1),
                                           TAG_SHAPE);
        if ( pts )
        {
            pts[0].x = pdcattr->ptlCurrent.x;
            pts[0].y = pdcattr->ptlCurrent.y;
            memcpy( pts + 1, pt, sizeof(POINT) * Count);
            ret = IntGdiPolylineCont(dc, pts, Count + 1, TRUE);
            ExFreePoolWithTag(pts, TAG_SHAPE);
        }
    }
    if ( ret )
    {
        pdcattr->ptlCurrent.x = pt[Count-1].x;
        pdcattr->ptlCurrent.y = pt[Count-1].y;
        pdcattr->ptfxCurrent = pdcattr->ptlCurrent;
        CoordLPtoDP(dc, &pdcattr->ptfxCurrent); // Update fx
        pdcattr->ulDirty_ &= ~(DIRTY_PTLCURRENT|DIRTY_PTFXCURRENT|DIRTY_STYLESTATE);
    }

    return ret;
}


BOOL FASTCALL
IntGdiPolyPolyline(DC      *dc,
                   LPPOINT pt,
                   PULONG  PolyPoints,
                   DWORD   Count)
{
    ULONG i;
    LPPOINT pts;
    PULONG pc;
    BOOL ret = FALSE; // Default to failure
    pts = pt;
    pc = PolyPoints;

    if (PATH_IsPathOpen(dc->dclevel))
    {
        return PATH_PolyPolyline( dc, pt, PolyPoints, Count );
    }
    for (i = 0; i < Count; i++)
    {
        ret = IntGdiPolyline ( dc, pts, *pc );
        if (ret == FALSE)
        {
            return ret;
        }
        pts+=*pc++;
    }

    return ret;
}

/******************************************************************************/

BOOL
APIENTRY
NtGdiLineTo(HDC  hDC,
            int  XEnd,
            int  YEnd)
{
    DC *dc;
    BOOL Ret;
    RECT rcLockRect ;

    dc = DC_LockDc(hDC);
    if (!dc)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    rcLockRect.left = dc->pdcattr->ptlCurrent.x;
    rcLockRect.top = dc->pdcattr->ptlCurrent.y;
    rcLockRect.right = XEnd;
    rcLockRect.bottom = YEnd;

    IntLPtoDP(dc, (PPOINT)&rcLockRect, 2);

    /* The line brush is updated lazily (after a pen was selected); the check below needs the current pen */
    if (dc->pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
        DC_vUpdateLineBrush(dc);

    /* A solid pen fails (ERROR_INVALID_PARAMETER, nothing drawn) when a device coordinate of the start or
     * the end point reaches the 28-bit limit; measured on Windows 10.0.19045.2006 at +-(2^27 - 1), before
     * the DC origin is added. Dashed pens do not take this check. */
    if (!PATH_IsPathOpen(dc->dclevel) && dc->dclevel.pbrLine &&
        (dc->dclevel.pbrLine->ulPenStyle & PS_STYLE_MASK) == PS_SOLID &&
        (rcLockRect.left >= MAX_COORD || rcLockRect.left <= -MAX_COORD ||
         rcLockRect.top >= MAX_COORD || rcLockRect.top <= -MAX_COORD ||
         rcLockRect.right >= MAX_COORD || rcLockRect.right <= -MAX_COORD ||
         rcLockRect.bottom >= MAX_COORD || rcLockRect.bottom <= -MAX_COORD))
    {
        DC_UnlockDc(dc);
        /* A 32-bit process on a 64-bit system gets no last error from the failed call (measured), a 64-bit one 87 */
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
        if (!PsGetCurrentProcess()->Wow64Process)
#endif
            EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* IntGdiLineTo draws at the wrapped end points: the rectangle that keeps the mouse pointer away must
     * be the one of the wrapped points */
    rcLockRect.left = IntWrapShapeCoord(rcLockRect.left);
    rcLockRect.top = IntWrapShapeCoord(rcLockRect.top);
    rcLockRect.right = IntWrapShapeCoord(rcLockRect.right);
    rcLockRect.bottom = IntWrapShapeCoord(rcLockRect.bottom);

    /* The DCOrg is in device coordinates */
    rcLockRect.left += dc->ptlDCOrig.x;
    rcLockRect.top += dc->ptlDCOrig.y;
    rcLockRect.right += dc->ptlDCOrig.x;
    rcLockRect.bottom += dc->ptlDCOrig.y;

    /* What the line writes is added by IntGdiLineTo (a redirected window presents only that) */
    DC_vPrepareDCsForBlitEx(dc, &rcLockRect, NULL, NULL, DCPREP_ACCUM_DEST);

    Ret = IntGdiLineTo(dc, XEnd, YEnd);

    DC_vFinishBlit(dc, NULL);

    DC_UnlockDc(dc);
    return Ret;
}

/*
 * The point buffer of GdiPolyDraw: makes sure there is room for cNeeded more points after the cUsed that are
 * in it. A buffer that is too small is replaced by one of at least twice its size with the same points.
 * The number of points stays one whose byte size fits 32 bits, which is what the drawing calls the points
 * are handed to can take (they count in an INT and size their own copy in a ULONG). FALSE: no room can be
 * made, and the buffer is as it was.
 */
#define POLYDRAW_MAX_POINTS ((ULONG)(MAXULONG / sizeof(POINT)))

static
BOOL
PolyDrawReserve(
    _Inout_ PPOINT *ppt,
    _Inout_ PULONG pcSpace,
    _In_ ULONG cUsed,
    _In_ ULONG cNeeded)
{
    ULONG cWanted, cNew;
    SIZE_T cjNew;
    PPOINT pptNew;

    ASSERT(cUsed <= *pcSpace);
    if (cNeeded <= *pcSpace - cUsed)
        return TRUE;

    if (!NT_SUCCESS(RtlULongAdd(cUsed, cNeeded, &cWanted)) || cWanted > POLYDRAW_MAX_POINTS)
        return FALSE;

    cNew = (*pcSpace > POLYDRAW_MAX_POINTS / 2) ? POLYDRAW_MAX_POINTS : *pcSpace * 2;
    if (cNew < cWanted)
        cNew = cWanted;
    if (!NT_SUCCESS(RtlSIZETMult(cNew, sizeof(POINT), &cjNew)))
        return FALSE;

    pptNew = ExAllocatePoolWithTag(PagedPool, cjNew, TAG_SHAPE);
    if (pptNew == NULL)
        return FALSE;

    RtlCopyMemory(pptNew, *ppt, cUsed * sizeof(POINT));
    ExFreePoolWithTag(*ppt, TAG_SHAPE);
    *ppt = pptNew;
    *pcSpace = cNew;
    return TRUE;
}

// FIXME: This function is completely broken
static
BOOL
GdiPolyDraw(
    IN HDC hdc,
    IN LPPOINT lppt,
    IN LPBYTE lpbTypes,
    IN ULONG cCount)
{
    PDC dc;
    PDC_ATTR pdcattr;
    POINT bzr[4];
    PPOINT line_pts, bzr_pts;
    ULONG num_pts, space;
    SIZE_T cjPoints;
    INT num_bzr_pts;
    ULONG i;
    BOOL result = FALSE;

    dc = DC_LockDc(hdc);
    if (!dc) return FALSE;
    pdcattr = dc->pdcattr;

    if (pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
       DC_vUpdateFillBrush(dc);

    if (pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
       DC_vUpdateLineBrush(dc);

    if (!cCount)
    {
       DC_UnlockDc(dc);
       return TRUE;
    }

    line_pts = NULL;
    bzr_pts = NULL;

    {
        if (PATH_IsPathOpen(dc->dclevel))
        {
           result = PATH_PolyDraw(dc, (const POINT *)lppt, (const BYTE *)lpbTypes, cCount);
           goto Cleanup;
        }

        /* Check for valid point types */
        for (i = 0; i < cCount; i++)
        {
           switch (lpbTypes[i])
           {
           case PT_MOVETO:
           case PT_LINETO | PT_CLOSEFIGURE:
           case PT_LINETO:
               break;
           case PT_BEZIERTO:
               if((i + 2 < cCount) && (lpbTypes[i + 1] == PT_BEZIERTO) &&
                  ((lpbTypes[i + 2] & ~PT_CLOSEFIGURE) == PT_BEZIERTO))
               {
                   i += 2;
                   break;
               }
           default:
               goto Cleanup;
           }
        }

        /* Room for the current position and one point per element to begin with. An element can add more
           than one point (a line that closes its figure adds two, a curve as many as its flattening
           gives): every point is added through PolyDrawReserve, which makes the room or fails the call */
        if (!NT_SUCCESS(RtlULongAdd(cCount, 300, &space)) ||
            space > POLYDRAW_MAX_POINTS ||
            !NT_SUCCESS(RtlSIZETMult(space, sizeof(POINT), &cjPoints)))
        {
            goto Cleanup;
        }
        line_pts = ExAllocatePoolWithTag(PagedPool, cjPoints, TAG_SHAPE);
        if (line_pts == NULL)
        {
            result = FALSE;
            goto Cleanup;
        }

        num_pts = 1;

        line_pts[0].x = pdcattr->ptlCurrent.x;
        line_pts[0].y = pdcattr->ptlCurrent.y;

        for ( i = 0; i < cCount; i++ )
        {
           switch (lpbTypes[i])
           {
           case PT_MOVETO:
               if (num_pts >= 2) IntGdiPolyline( dc, line_pts, num_pts );
               /* The buffer never has less than one point of room */
               num_pts = 0;
               line_pts[num_pts++] = lppt[i];
               break;
           case PT_LINETO:
           case (PT_LINETO | PT_CLOSEFIGURE):
               if (!PolyDrawReserve(&line_pts, &space, num_pts, 1)) goto Cleanup;
               line_pts[num_pts++] = lppt[i];
               break;
           case PT_BEZIERTO:
               /* There is always at least one point: the current position or the last move */
               bzr[0].x = line_pts[num_pts - 1].x;
               bzr[0].y = line_pts[num_pts - 1].y;
               RtlCopyMemory( &bzr[1], &lppt[i], 3 * sizeof(POINT) );

               if ((bzr_pts = GDI_Bezier( bzr, 4, &num_bzr_pts )))
               {
                   /* The first point of the flattened curve is the one the buffer already ends with */
                   if (num_bzr_pts > 1)
                   {
                      if (!PolyDrawReserve(&line_pts, &space, num_pts, num_bzr_pts - 1)) goto Cleanup;
                      RtlCopyMemory( &line_pts[num_pts], &bzr_pts[1], (num_bzr_pts - 1) * sizeof(POINT) );
                      num_pts += num_bzr_pts - 1;
                   }
                   ExFreePoolWithTag(bzr_pts, TAG_BEZIER);
                   bzr_pts = NULL;
               }
               i += 2;
               break;
           }
           if (lpbTypes[i] & PT_CLOSEFIGURE)
           {
               if (!PolyDrawReserve(&line_pts, &space, num_pts, 1)) goto Cleanup;
               line_pts[num_pts++] = line_pts[0];
           }
        }

        if (num_pts >= 2) IntGdiPolyline( dc, line_pts, num_pts );
        IntGdiMoveToEx( dc, line_pts[num_pts - 1].x, line_pts[num_pts - 1].y, NULL );
        result = TRUE;
    }

Cleanup:

    if (line_pts != NULL)
    {
        ExFreePoolWithTag(line_pts, TAG_SHAPE);
    }

    if (bzr_pts != NULL)
    {
        ExFreePoolWithTag(bzr_pts, TAG_BEZIER);
    }

    DC_UnlockDc(dc);

    return result;
}

__kernel_entry
W32KAPI
BOOL
APIENTRY
NtGdiPolyDraw(
    _In_ HDC hdc,
    _In_reads_(cpt) LPPOINT ppt,
    _In_reads_(cpt) LPBYTE pjAttr,
    _In_ ULONG cpt)
{
    PBYTE pjBuffer;
    PPOINT pptSafe;
    PBYTE pjSafe;
    SIZE_T cjSizePt;
    BOOL bResult;

    if (cpt == 0)
    {
        ERR("cpt is 0\n");
        return FALSE;
    }

    /* Validate that cpt isn't too large */
    if (cpt > ((MAXULONG - cpt) / sizeof(*ppt)))
    {
        ERR("cpt is too large\n", cpt);
        return FALSE;
    }

    /* Calculate size for a buffer */
    cjSizePt = cpt * sizeof(*ppt);
    ASSERT(cjSizePt + cpt > cjSizePt);

    /* Allocate a buffer for all data */
    pjBuffer = ExAllocatePoolWithTag(PagedPool, cjSizePt + cpt, TAG_SHAPE);
    if (pjBuffer == NULL)
    {
        ERR("Failed to allocate buffer\n");
        return FALSE;
    }

    pptSafe = (PPOINT)pjBuffer;
    pjSafe = pjBuffer + cjSizePt;

    _SEH2_TRY
    {
        ProbeArrayForRead(ppt, sizeof(*ppt), cpt, sizeof(ULONG));
        ProbeArrayForRead(pjAttr, sizeof(*pjAttr), cpt, sizeof(BYTE));

        /* Copy the arrays */
        RtlCopyMemory(pptSafe, ppt, cjSizePt);
        RtlCopyMemory(pjSafe, pjAttr, cpt);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        bResult = FALSE;
        goto Cleanup;
    }
    _SEH2_END;

    /* Call the internal function */
    bResult = GdiPolyDraw(hdc, pptSafe, pjSafe, cpt);

Cleanup:

    /* Free the buffer */
    ExFreePoolWithTag(pjBuffer, TAG_SHAPE);

    return bResult;
}

/*
 * @implemented
 */
_Success_(return != FALSE)
BOOL
APIENTRY
NtGdiMoveTo(
    IN HDC hdc,
    IN INT x,
    IN INT y,
    OUT OPTIONAL LPPOINT pptOut)
{
    PDC pdc;
    BOOL Ret;
    POINT Point;

    pdc = DC_LockDc(hdc);
    if (!pdc) return FALSE;

    Ret = IntGdiMoveToEx(pdc, x, y, &Point);

    if (Ret && pptOut)
    {
       _SEH2_TRY
       {
           ProbeForWrite(pptOut, sizeof(POINT), 1);
           RtlCopyMemory(pptOut, &Point, sizeof(POINT));
       }
       _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
       {
           SetLastNtError(_SEH2_GetExceptionCode());
           Ret = FALSE; // CHECKME: is this correct?
       }
       _SEH2_END;
    }

    DC_UnlockDc(pdc);

    return Ret;
}

/* EOF */
