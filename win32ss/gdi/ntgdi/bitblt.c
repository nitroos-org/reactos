/*
 * COPYRIGHT:        GNU GPL, See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * PURPOSE:          Bit blit functions
 * FILE:             win32ss/gdi/ntgdi/bitblt.c
 * PROGRAMER:        Unknown
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(GdiBlt);

/*
 * The part of the screen a scaled IntEngStretchBlt can write: IntEngStretchBlt moves the destination of some flipped
 * stretches by a pixel (left one pixel for the cases 0010 and 0111, right for 0000 and 0101, down for 0000 and 1010, named
 * by the signs of the destination and source sizes as in stretchblt.c), so the destination is made wider on those edges only.
 * At the end of the coordinate range the engine's pixel wraps, see below.
 */
VOID
FASTCALL
IntStretchHazard(
    const RECTL *prclDest,
    const RECTL *prclSrc,
    RECTL *prclHazard)
{
    /* the sizes wrap the way they do in the engine, in 32 bits */
    LONG cxD = (LONG)((ULONG)prclDest->right - (ULONG)prclDest->left), cyD = (LONG)((ULONG)prclDest->bottom - (ULONG)prclDest->top);
    LONG cxS = (LONG)((ULONG)prclSrc->right - (ULONG)prclSrc->left), cyS = (LONG)((ULONG)prclSrc->bottom - (ULONG)prclSrc->top);
    BOOL c0000 = (cxD < 0 && cyD < 0 && cxS < 0 && cyS < 0);
    BOOL c0010 = (cxD < 0 && cyD < 0 && cxS > 0 && cyS < 0);
    BOOL c0101 = (cxD < 0 && cyD > 0 && cxS < 0 && cyS > 0);
    BOOL c0111 = (cxD < 0 && cyD > 0 && cxS > 0 && cyS > 0);
    BOOL c1010 = (cxD > 0 && cyD < 0 && cxS > 0 && cyS < 0);

    *prclHazard = *prclDest;
    RECTL_vMakeWellOrdered(prclHazard);

    /* An edge at the end of the range wraps in the engine, which turns the destination into one that can lie anywhere on
     * that axis, so then the whole axis is the hazard */
    if (c0010 || c0111)
    {
        if (prclHazard->left == LONG_MIN)
            prclHazard->left = LONG_MIN, prclHazard->right = LONG_MAX;
        else
            prclHazard->left--;
    }
    if (c0000 || c0101)
    {
        if (prclHazard->right == LONG_MAX)
            prclHazard->left = LONG_MIN, prclHazard->right = LONG_MAX;
        else
            prclHazard->right++;
    }
    if (c0000 || c1010)
    {
        if (prclHazard->bottom == LONG_MAX)
            prclHazard->top = LONG_MIN, prclHazard->bottom = LONG_MAX;
        else
            prclHazard->bottom++;
    }
}

/* The pixels that a copy to the (prepared) DC can reach: the clip of the DC as the engine call treats it, on its surface */
VOID
FASTCALL
IntGetReachOfCopy(
    _In_ PDC pdcDest,
    _In_ CLIPLIMIT kind,
    _Out_ RECTL *prclReach)
{
    SURFACE *psurfDest = pdcDest->dclevel.pSurface;

    DC_vGetClipLimit(pdcDest, kind, prclReach);
    prclReach->left = max(prclReach->left, 0);
    prclReach->top = max(prclReach->top, 0);
    prclReach->right = min(prclReach->right, psurfDest->SurfObj.sizlBitmap.cx);
    prclReach->bottom = min(prclReach->bottom, psurfDest->SurfObj.sizlBitmap.cy);
}

/* One axis of IntGetNeededSource */
static
BOOL
IntGetNeededSpan(
    _In_ LONG lDest0,
    _In_ LONG lDest1,
    _In_ LONG lReach0,
    _In_ LONG lReach1,
    _In_ BOOL bReversed,
    _Inout_ LONG *plSrc0,
    _Inout_ LONG *plSrc1)
{
    LONGLONG cDest = (LONGLONG)lDest1 - lDest0, cSrc = (LONGLONG)*plSrc1 - *plSrc0;
    LONGLONG llFirst = (LONGLONG)max(lReach0, lDest0) - lDest0, llLast = (LONGLONG)min(lReach1, lDest1) - lDest0;
    LONGLONG llTmp, cMore, llSrc = *plSrc0;

    /* The engine refuses sides that do not fit into a LONG */
    if (llFirst >= llLast || cSrc <= 0 || cDest > MAXLONG || cSrc > MAXLONG)
        return FALSE;

    if (bReversed)
    {
        llTmp = llFirst;
        llFirst = cDest - llLast;
        llLast = cDest - llTmp;
    }

    /* A stretch rounds each piece that it draws */
    cMore = cSrc == cDest ? 0 : cSrc / cDest + 3;
    *plSrc0 = (LONG)max(llSrc + llFirst * cSrc / cDest - cMore, llSrc);
    *plSrc1 = (LONG)min(llSrc + llLast * cSrc / cDest + cMore, llSrc + cSrc);
    return TRUE;
}

/*
 * The part of the source rectangle that a copy to prclDest reads when it draws only inside prclReach and turns the columns
 * round, also the rows with bUpsideDown. Both rectangles can have their sides in any order. Empty when nothing is drawn.
 */
VOID
FASTCALL
IntGetNeededSource(
    _In_ const RECTL *prclDest,
    _In_ const RECTL *prclReach,
    _In_ const RECTL *prclSrc,
    _In_ BOOL bUpsideDown,
    _Out_ RECTL *prclNeeded)
{
    RECTL rclDest = *prclDest;

    RECTL_vMakeWellOrdered(&rclDest);
    *prclNeeded = *prclSrc;
    RECTL_vMakeWellOrdered(prclNeeded);
    if (!IntGetNeededSpan(rclDest.left, rclDest.right, prclReach->left, prclReach->right, TRUE,
                          &prclNeeded->left, &prclNeeded->right) ||
        !IntGetNeededSpan(rclDest.top, rclDest.bottom, prclReach->top, prclReach->bottom, bUpsideDown,
                          &prclNeeded->top, &prclNeeded->bottom))
    {
        RECTL_vSetEmptyRect(prclNeeded);
    }
}

/*
 * Cut a blend of a mirrored source to what the clip of the DC lets through. The blend refuses a source rectangle that
 * reaches out of the source, so both rectangles have to go along with the copy. They are cut as EngAlphaBlend does it.
 */
static
VOID
IntCutMirroredBlend(
    _In_ PDC pdcDest,
    _In_ PSURFACE psurfSrc,
    _Inout_ RECTL *prclDest,
    _Inout_ RECTL *prclSrc)
{
    RECTL rclReach, rclCut;
    LONGLONG cxDest, cyDest;
    LONG cxSrc, cySrc, lRight;

    /* The engine puts the sides in order, too */
    RECTL_vMakeWellOrdered(prclDest);
    RECTL_vMakeWellOrdered(prclSrc);
    if (prclSrc->left < 0 || prclSrc->top < 0 ||
        prclSrc->right > psurfSrc->SurfObj.sizlBitmap.cx || prclSrc->bottom > psurfSrc->SurfObj.sizlBitmap.cy)
    {
        /* It is refused as a whole, so any rectangle outside will do */
        RECTL_vSetRect(prclSrc, -1, -1, 0, 0);
        return;
    }

    cxDest = (LONGLONG)prclDest->right - prclDest->left;
    cyDest = (LONGLONG)prclDest->bottom - prclDest->top;
    cxSrc = prclSrc->right - prclSrc->left;
    cySrc = prclSrc->bottom - prclSrc->top;
    lRight = prclSrc->right;
    if (cxSrc == 0 || cySrc == 0)
        return;

    IntGetReachOfCopy(pdcDest, CLIPLIM_ALPHA, &rclReach);
    if (cxDest > MAXLONG || cyDest > MAXLONG || !RECTL_bIntersectRect(&rclCut, prclDest, &rclReach))
    {
        /* Nothing is drawn, the engine still looks at the call */
        prclSrc->right = prclSrc->left + 1;
        prclSrc->bottom = prclSrc->top + 1;
        return;
    }

    /* The left side of the target shows the right side of the source */
    prclSrc->right = lRight - (LONG)(((LONGLONG)rclCut.left - prclDest->left) * cxSrc / cxDest);
    prclSrc->left += (LONG)(((LONGLONG)prclDest->right - rclCut.right) * cxSrc / cxDest);
    prclSrc->bottom -= (LONG)(((LONGLONG)prclDest->bottom - rclCut.bottom) * cySrc / cyDest);
    prclSrc->top += (LONG)(((LONGLONG)rclCut.top - prclDest->top) * cySrc / cyDest);
    *prclDest = rclCut;
}

/*
 * A copy of the part of psurfSrc that lies in prclSrc (well ordered), with its columns in the other order: a source that is
 * drawn mirrored. Only what lies in prclNeeded, too, is copied. prclSrc is the rectangle in the copy afterwards; what is not
 * in the copy lies outside of it.
 */
PSURFACE
FASTCALL
IntMirrorSource(
    _In_ PSURFACE psurfSrc,
    _In_ const RECTL *prclNeeded,
    _Inout_ RECTL *prclSrc)
{
    SURFOBJ *psoSrc = &psurfSrc->SurfObj, *psoCopy;
    PFN_DIB_GetPixel pfnGetPixel;
    PFN_DIB_PutPixel pfnPutPixel;
    PSURFACE psurfCopy;
    RECTL rcl, rclCopy;
    LONG x, y, cx, cy;

    rcl.left = max(max(prclSrc->left, prclNeeded->left), 0);
    rcl.top = max(max(prclSrc->top, prclNeeded->top), 0);
    rcl.right = min(min(prclSrc->right, prclNeeded->right), psoSrc->sizlBitmap.cx);
    rcl.bottom = min(min(prclSrc->bottom, prclNeeded->bottom), psoSrc->sizlBitmap.cy);
    if (rcl.left >= rcl.right || rcl.top >= rcl.bottom)
    {
        /* Nothing of the source is there: one pixel, and the rectangle beside it */
        rcl.left = rcl.top = 0;
        rcl.right = rcl.bottom = 1;
    }
    cx = rcl.right - rcl.left;
    cy = rcl.bottom - rcl.top;

    /* The formats of a device independent surface */
    if (psoSrc->iBitmapFormat < BMF_1BPP || psoSrc->iBitmapFormat > BMF_32BPP)
        return NULL;

    psurfCopy = SURFACE_AllocSurface(STYPE_BITMAP, cx, cy, psoSrc->iBitmapFormat, BMF_TOPDOWN, 0, 0, NULL);
    if (!psurfCopy)
        return NULL;

    SURFACE_vSetPalette(psurfCopy, psurfSrc->ppal);
    psoCopy = &psurfCopy->SurfObj;
    RECTL_vSetRect(&rclCopy, 0, 0, cx, cy);
    if (!IntEngCopyBits(psoCopy, psoSrc, NULL, NULL, &rclCopy, (POINTL*)&rcl))
    {
        GDIOBJ_vDeleteObject(&psurfCopy->BaseObject);
        return NULL;
    }

    pfnGetPixel = DibFunctionsForBitmapFormat[psoCopy->iBitmapFormat].DIB_GetPixel;
    pfnPutPixel = DibFunctionsForBitmapFormat[psoCopy->iBitmapFormat].DIB_PutPixel;
    for (y = 0; y < cy; y++)
    {
        PULONG pulRow = (PULONG)((PBYTE)psoCopy->pvScan0 + y * psoCopy->lDelta);

        for (x = 0; x < cx / 2; x++)
        {
            ULONG ulLeft;

            if (psoCopy->iBitmapFormat == BMF_32BPP)
            {
                ulLeft = pulRow[x];
                pulRow[x] = pulRow[cx - 1 - x];
                pulRow[cx - 1 - x] = ulLeft;
            }
            else
            {
                ulLeft = pfnGetPixel(psoCopy, x, y);
                pfnPutPixel(psoCopy, x, y, pfnGetPixel(psoCopy, cx - 1 - x, y));
                pfnPutPixel(psoCopy, cx - 1 - x, y, ulLeft);
            }
        }
    }

    x = prclSrc->left;
    prclSrc->left = rcl.right - prclSrc->right;
    prclSrc->right = rcl.right - x;
    prclSrc->top -= rcl.top;
    prclSrc->bottom -= rcl.top;
    return psurfCopy;
}

/*
 * The device rectangle of a copy between two DCs. A DC with the right-to-left layout covers the mirrored pixels, and its
 * rectangle comes back with the left and the right side in order. A window with this layout is drawn from the left side here,
 * but a copy between it and a mirrored memory DC keeps the pixels as they are, so it takes the mirrored place in the window.
 * Returns whether x runs from the right to the left in the DC.
 */
static
BOOL
IntCopyRectLPtoDP(
    _In_ PDC pdc,
    _In_opt_ PDC pdcOther,
    _Inout_ RECTL *prcl)
{
    LONG lLeft = prcl->left;
    BOOL bFlipped = prcl->left > prcl->right, bMirrored = TRUE;

    if (DC_bMirrored(pdc))
    {
        /* Extents or a world transform that turn x round once more leave the columns in their order */
        IntLPtoDPBox(pdc, prcl);
        if (prcl->left != prcl->right)
            bMirrored = (prcl->left > prcl->right) != bFlipped;
    }
    else
    {
        IntLPtoDP(pdc, (PPOINTL)prcl, 2);
        if (!pdcOther || !DC_bMirrored(pdcOther) || !(pdc->dwLayout & LAYOUT_RTL))
            return FALSE;

        lLeft = prcl->left;
        prcl->left = DC_lMirrorWidth(pdc) - prcl->right;
        prcl->right = DC_lMirrorWidth(pdc) - lLeft;
    }

    if (prcl->left > prcl->right)
    {
        lLeft = prcl->left;
        prcl->left = prcl->right;
        prcl->right = lLeft;
    }
    return bMirrored;
}

/* Whether a copy to the DC keeps the order of the columns: asked for by the caller, or for all copies by the right-to-left
   layout */
static
BOOL
IntKeepsBitmapOrder(
    _In_ PDC pdcDest,
    _In_ BOOL bKeepBits)
{
    const DWORD dwKeeps = LAYOUT_RTL | LAYOUT_BITMAPORIENTATIONPRESERVED;

    return bKeepBits || (pdcDest->dwLayout & dwKeeps) == dwKeeps;
}

/* A copy that keeps the order of the columns lies one pixel further to the left than a mirrored one. The window origin does not
   move it, and the viewport origin moves it to the right (measured on Windows 10). */
static
VOID
IntPlaceKeptBitmap(
    _In_ PDC pdcDest,
    _Inout_ RECTL *prclDest)
{
    PDC_ATTR pdcattr = pdcDest->pdcattr;
    LONGLONG llOffset = pdcattr->ptlWindowOrg.x;
    LONG cxWindow = *(volatile LONG *)&pdcattr->szlWindowExt.cx; /* Read once, user mode can write it */

    if (cxWindow != 0)
        llOffset = llOffset * pdcattr->szlViewportExt.cx / cxWindow;

    llOffset += 2 * (LONGLONG)pdcattr->ptlViewportOrg.x + 1;
    prclDest->left = (LONG)(prclDest->left - llOffset);
    prclDest->right = (LONG)(prclDest->right - llOffset);
}

/* The whole source rectangle lies inside the bitmap of the source DC: the engine rejects the whole call otherwise, which pieces would not */
static
BOOL
IntSourceInSurface(
    PDC pdcSrc,
    const RECTL *prclSrc)
{
    SURFACE *psurf = pdcSrc->dclevel.pSurface;

    return psurf != NULL &&
           prclSrc->left >= 0 && prclSrc->top >= 0 &&
           prclSrc->right <= psurf->SurfObj.sizlBitmap.cx &&
           prclSrc->bottom <= psurf->SurfObj.sizlBitmap.cy;
}

/* AlphaBlend and TransparentBlt refuse a source rectangle that reaches out of the bitmap of a memory DC, whatever the
   clip of the target lets through.
   FIXME: a source that is a window, and a flipped or empty source rectangle, are not looked at. */
static
BOOL
IntSourceReachesOutOfBitmap(
    PDC pdcSrc,
    const RECTL *prclSrc)
{
    return pdcSrc->dctype == DCTYPE_MEMORY &&
           prclSrc->right > prclSrc->left && prclSrc->bottom > prclSrc->top &&
           !IntSourceInSurface(pdcSrc, prclSrc);
}

/*
 * Draw a rectangle on a direct DC in pieces, so that the pointer is removed
 * only while the piece under it is drawn and the rest of the rectangle never
 * takes it away. The DC must have been prepared with DCPREP_SPLIT_DEST, the
 * source (if any) must not be on the screen, and the call must be one whose
 * pieces only touch what the whole operation touches (a copy, blend or fill
 * that does not scale or flip). prclDest is well ordered.
 *
 * pfnPiece draws one piece: psoDest and pco are what to draw on and with
 * (the saved pixels under the pointer with no clip, or the screen with the
 * DC clip), prclPiece the piece in psoDest coordinates, pptlOffset where the
 * piece lies in prclDest and pptlOrigin where psoDest's top left lies on the
 * screen (0,0 for the screen itself).
 */
typedef BOOL (*PFN_DRAWPIECE)(PVOID pvCtx, SURFOBJ *psoDest, CLIPOBJ *pco, RECTL *prclPiece,
                              const POINTL *pptlOffset, const POINTL *pptlOrigin);

static
BOOL
IntDrawAroundPointer(
    PDC pdc,
    SURFOBJ *psoScreen,
    RECTL *prclDest,
    CLIPLIMIT kind,
    PFN_DRAWPIECE pfnPiece,
    PVOID pvCtx)
{
    static const POINTL ptlZero = {0, 0};
    RECTL rcHit, rcLimit, rcPiece[5];
    POINTL ptlOffset, ptlOrigin;
    SURFOBJ *psoSave;
    BOOL bRet = TRUE;
    ULONG i;

    /* A DC on a blank surface (its desktop has no input) has no pointer over it, and must not touch the pixels saved under the real one */
    if (pdc->fs & DC_BLINDED)
        return pfnPiece(pvCtx, psoScreen, (CLIPOBJ *)&pdc->co, prclDest, &ptlZero, &ptlZero);

    /* The clip object is what the engine clips to, also when its last update failed */
    DC_vGetClipLimit(pdc, kind, &rcLimit);
    if (!MouseSafetyGetPointerHit(pdc->ppdev, prclDest, &rcLimit, &rcHit))
    {
        return pfnPiece(pvCtx, psoScreen, (CLIPOBJ *)&pdc->co, prclDest, &ptlZero, &ptlZero);
    }

    /* Around the pointer first, the part under it last */
    rcPiece[0] = (RECTL){prclDest->left, prclDest->top, prclDest->right, rcHit.top};
    rcPiece[1] = (RECTL){prclDest->left, rcHit.bottom, prclDest->right, prclDest->bottom};
    rcPiece[2] = (RECTL){prclDest->left, rcHit.top, rcHit.left, rcHit.bottom};
    rcPiece[3] = (RECTL){rcHit.right, rcHit.top, prclDest->right, rcHit.bottom};
    rcPiece[4] = rcHit;

    for (i = 0; i < 5; i++)
    {
        if (rcPiece[i].left >= rcPiece[i].right || rcPiece[i].top >= rcPiece[i].bottom)
            continue;

        ptlOffset.x = rcPiece[i].left - prclDest->left;
        ptlOffset.y = rcPiece[i].top - prclDest->top;

        if (i < 4)
        {
            if (!pfnPiece(pvCtx, psoScreen, (CLIPOBJ *)&pdc->co, &rcPiece[i], &ptlOffset, &ptlZero))
                bRet = FALSE;
            continue;
        }

        /* The part under the pointer. A clip of one rectangle lets it draw into the pixels saved
         * under the pointer, which the pointer is then put over again. Otherwise take the pointer off. */
        if (pdc->co.iDComplexity == DC_RECT && MouseSafetyBeginUnderDraw(pdc->ppdev, &psoSave, &ptlOrigin))
        {
            RECTL rcSave;

            rcSave.left = rcHit.left - ptlOrigin.x;
            rcSave.top = rcHit.top - ptlOrigin.y;
            rcSave.right = rcHit.right - ptlOrigin.x;
            rcSave.bottom = rcHit.bottom - ptlOrigin.y;

            if (!pfnPiece(pvCtx, psoSave, NULL, &rcSave, &ptlOffset, &ptlOrigin))
                bRet = FALSE;

            MouseSafetyEndUnderDraw(pdc->ppdev);
            continue;
        }

        MouseSafetyOnDrawStart(pdc->ppdev, rcHit.left, rcHit.top, rcHit.right, rcHit.bottom);

        if (!pfnPiece(pvCtx, psoScreen, (CLIPOBJ *)&pdc->co, &rcPiece[i], &ptlOffset, &ptlZero))
            bRet = FALSE;

        MouseSafetyOnDrawEnd(pdc->ppdev);
    }

    return bRet;
}

typedef struct _BITBLTPIECE
{
    SURFOBJ *psoSource;
    SURFOBJ *psoMask;
    XLATEOBJ *pxlo;
    POINTL *pptlSource;
    POINTL *pptlMask;
    BRUSHOBJ *pbo;
    POINTL *pptlBrush;
    ROP4 rop4;
} BITBLTPIECE;

static
BOOL
IntBitBltPiece(
    PVOID pvCtx,
    SURFOBJ *psoDest,
    CLIPOBJ *pco,
    RECTL *prclPiece,
    const POINTL *pptlOffset,
    const POINTL *pptlOrigin)
{
    BITBLTPIECE *p = pvCtx;
    POINTL ptlSource, ptlMask, ptlBrush;

    if (p->pptlSource)
    {
        ptlSource.x = p->pptlSource->x + pptlOffset->x;
        ptlSource.y = p->pptlSource->y + pptlOffset->y;
    }
    if (p->pptlMask)
    {
        ptlMask.x = p->pptlMask->x + pptlOffset->x;
        ptlMask.y = p->pptlMask->y + pptlOffset->y;
    }
    if (p->pptlBrush)
    {
        /* The brush origin is in the coordinates of the surface that is drawn on */
        ptlBrush.x = p->pptlBrush->x - pptlOrigin->x;
        ptlBrush.y = p->pptlBrush->y - pptlOrigin->y;
    }

    return IntEngBitBlt(psoDest, p->psoSource, p->psoMask, pco, p->pxlo, prclPiece,
                        p->pptlSource ? &ptlSource : NULL,
                        p->pptlMask ? &ptlMask : NULL,
                        p->pbo, p->pptlBrush ? &ptlBrush : NULL, p->rop4);
}

static
BOOL
IntEngBitBltAvoidPointer(
    PDC pdc,
    SURFOBJ *psoDest,
    SURFOBJ *psoSource,
    SURFOBJ *psoMask,
    XLATEOBJ *pxlo,
    RECTL *prclDest,
    POINTL *pptlSource,
    POINTL *pptlMask,
    BRUSHOBJ *pbo,
    POINTL *pptlBrush,
    ROP4 rop4)
{
    BITBLTPIECE piece = {psoSource, psoMask, pxlo, pptlSource, pptlMask, pbo, pptlBrush, rop4};

    return IntDrawAroundPointer(pdc, psoDest, prclDest, CLIPLIM_BITBLT, IntBitBltPiece, &piece);
}

typedef struct _BLENDPIECE
{
    SURFOBJ *psoSource;
    XLATEOBJ *pxlo;
    RECTL rclSource;
    BLENDOBJ *pBlendObj;
    ULONG iTransColor;
    BOOL bTransparent;
} BLENDPIECE;

static
BOOL
IntBlendPiece(
    PVOID pvCtx,
    SURFOBJ *psoDest,
    CLIPOBJ *pco,
    RECTL *prclPiece,
    const POINTL *pptlOffset,
    const POINTL *pptlOrigin)
{
    BLENDPIECE *p = pvCtx;
    RECTL rclSource;

    /* The source and the destination have the same size */
    rclSource.left = p->rclSource.left + pptlOffset->x;
    rclSource.top = p->rclSource.top + pptlOffset->y;
    rclSource.right = rclSource.left + (prclPiece->right - prclPiece->left);
    rclSource.bottom = rclSource.top + (prclPiece->bottom - prclPiece->top);

    if (p->bTransparent)
    {
        return IntEngTransparentBlt(psoDest, p->psoSource, pco, p->pxlo, prclPiece, &rclSource, p->iTransColor, 0);
    }

    return IntEngAlphaBlend(psoDest, p->psoSource, pco, p->pxlo, prclPiece, &rclSource, p->pBlendObj);
}


BOOL APIENTRY
NtGdiAlphaBlend(
    HDC hDCDest,
    LONG XOriginDest,
    LONG YOriginDest,
    LONG WidthDest,
    LONG HeightDest,
    HDC hDCSrc,
    LONG XOriginSrc,
    LONG YOriginSrc,
    LONG WidthSrc,
    LONG HeightSrc,
    BLENDFUNCTION BlendFunc,
    HANDLE hcmXform)
{
    PDC DCDest;
    PDC DCSrc;
    HDC ahDC[2];
    PGDIOBJ apObj[2];
    SURFACE *psurfMirror = NULL;
    BOOL bMirrorDest, bMirror, bKeepBits;
    SURFACE *BitmapDest, *BitmapSrc;
    RECTL DestRect, SourceRect;
    BOOL bResult;
    EXLATEOBJ exlo;
    BLENDOBJ BlendObj;
    BOOL bSplit;
    BlendObj.BlendFunction = BlendFunc;

    if (WidthDest < 0 || HeightDest < 0 || WidthSrc < 0 || HeightSrc < 0)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if ((hDCDest == NULL) || (hDCSrc == NULL))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    TRACE("Locking DCs\n");
    ahDC[0] = hDCDest;
    ahDC[1] = hDCSrc ;
    if (!GDIOBJ_bLockMultipleObjects(2, (HGDIOBJ*)ahDC, apObj, GDIObjType_DC_TYPE))
    {
        WARN("Invalid dc handle (dest=0x%p, src=0x%p) passed to NtGdiAlphaBlend\n", hDCDest, hDCSrc);
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    DC_vReadLayouts(apObj, 2);
    DCDest = apObj[0];
    DCSrc = apObj[1];

    if (DCSrc->dctype == DCTYPE_INFO || DCDest->dctype == DCTYPE_INFO)
    {
        GDIOBJ_vUnlockObject(&DCSrc->BaseObject);
        GDIOBJ_vUnlockObject(&DCDest->BaseObject);
        /* Yes, Windows really returns TRUE in this case */
        return TRUE;
    }

    DestRect.left   = XOriginDest;
    DestRect.top    = YOriginDest;
    DestRect.right  = XOriginDest + WidthDest;
    DestRect.bottom = YOriginDest + HeightDest;
    bMirrorDest = IntCopyRectLPtoDP(DCDest, DCSrc, &DestRect);
    bKeepBits = IntKeepsBitmapOrder(DCDest, FALSE);
    if (bKeepBits && DC_bMirrored(DCDest) && !DC_bMirrored(DCSrc))
        IntPlaceKeptBitmap(DCDest, &DestRect);

    DestRect.left   += DCDest->ptlDCOrig.x;
    DestRect.top    += DCDest->ptlDCOrig.y;
    DestRect.right  += DCDest->ptlDCOrig.x;
    DestRect.bottom += DCDest->ptlDCOrig.y;

    if (DCDest->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
    {
       IntUpdateBoundsRect(DCDest, &DestRect);
    }

    SourceRect.left   = XOriginSrc;
    SourceRect.top    = YOriginSrc;
    SourceRect.right  = XOriginSrc + WidthSrc;
    SourceRect.bottom = YOriginSrc + HeightSrc;
    bMirror = IntCopyRectLPtoDP(DCSrc, DCDest, &SourceRect) != bMirrorDest;

    SourceRect.left   += DCSrc->ptlDCOrig.x;
    SourceRect.top    += DCSrc->ptlDCOrig.y;
    SourceRect.right  += DCSrc->ptlDCOrig.x;
    SourceRect.bottom += DCSrc->ptlDCOrig.y;

    if (!DestRect.right ||
        !DestRect.bottom ||
        !SourceRect.right ||
        !SourceRect.bottom)
    {
        GDIOBJ_vUnlockObject(&DCSrc->BaseObject);
        GDIOBJ_vUnlockObject(&DCDest->BaseObject);
        return TRUE;
    }

    /* A blend that does not scale is drawn in pieces around the pointer; a source on the screen can show it */
    bSplit = DC_IS_SCREEN(DCDest) && !DC_IS_SCREEN(DCSrc) &&
             (DestRect.right > DestRect.left) && (DestRect.bottom > DestRect.top) &&
             (SourceRect.right - SourceRect.left == DestRect.right - DestRect.left) &&
             (SourceRect.bottom - SourceRect.top == DestRect.bottom - DestRect.top) &&
             IntSourceInSurface(DCSrc, &SourceRect);

    /* Prepare DCs for blit */
    TRACE("Preparing DCs for blit\n");
    DC_vPrepareDCsForBlitEx(DCDest, &DestRect, DCSrc, &SourceRect, (bSplit ? DCPREP_SPLIT_DEST : DCPREP_CLIP_ALPHA) | DCPREP_EXACT_DEST);

    /* A DC of a desktop without the input: nothing is read or drawn, the call fails as on Windows */
    if (DC_IS_BLIND(DCDest) || DC_IS_BLIND(DCSrc))
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        bResult = FALSE;
        goto leave;
    }

    /* Determine surfaces to be used in the bitblt */
    BitmapDest = DCDest->dclevel.pSurface;
    if (!BitmapDest)
    {
        bResult = FALSE ;
        goto leave ;
    }

    BitmapSrc = DCSrc->dclevel.pSurface;
    if (!BitmapSrc)
    {
        bResult = FALSE;
        goto leave;
    }

    /* The engine refuses it as well, but not when an empty clip leaves it nothing to draw */
    if ((DestRect.right > DestRect.left) && (DestRect.bottom > DestRect.top) &&
        IntSourceReachesOutOfBitmap(DCSrc, &SourceRect))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        bResult = FALSE;
        goto leave;
    }

    if (bMirror && !bKeepBits)
    {
        RECTL rclNeeded;

        IntCutMirroredBlend(DCDest, BitmapSrc, &DestRect, &SourceRect);
        rclNeeded = SourceRect;
        psurfMirror = IntMirrorSource(BitmapSrc, &rclNeeded, &SourceRect);
        if (!psurfMirror)
        {
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            bResult = FALSE;
            goto leave;
        }
        BitmapSrc = psurfMirror;
    }

    /* Create the XLATEOBJ. */
    EXLATEOBJ_vInitXlateFromDCs(&exlo, DCSrc, DCDest);

    /* Perform the alpha blend operation */
    TRACE("Performing the alpha blend\n");
    if (bSplit)
    {
        BLENDPIECE piece = {&BitmapSrc->SurfObj, &exlo.xlo, SourceRect, &BlendObj, 0, FALSE};

        bResult = IntDrawAroundPointer(DCDest, &BitmapDest->SurfObj, &DestRect, CLIPLIM_ALPHA, IntBlendPiece, &piece);
    }
    else
    {
        bResult = IntEngAlphaBlend(&BitmapDest->SurfObj,
                                   &BitmapSrc->SurfObj,
                                   (CLIPOBJ *)&DCDest->co,
                                   &exlo.xlo,
                                   &DestRect,
                                   &SourceRect,
                                   &BlendObj);
    }

    EXLATEOBJ_vCleanup(&exlo);
leave :
    if (psurfMirror)
        GDIOBJ_vDeleteObject(&psurfMirror->BaseObject);
    TRACE("Finishing blit\n");
    DC_vFinishBlit(DCDest, DCSrc);
    GDIOBJ_vUnlockObject(&DCSrc->BaseObject);
    GDIOBJ_vUnlockObject(&DCDest->BaseObject);

    return bResult;
}

static BOOL IntMaskBlt(HDC, INT, INT, INT, INT, HDC, INT, INT, HBITMAP, INT, INT, DWORD, DWORD, BOOL);

BOOL APIENTRY
NtGdiBitBlt(
    HDC hDCDest,
    INT XDest,
    INT YDest,
    INT Width,
    INT Height,
    HDC hDCSrc,
    INT XSrc,
    INT YSrc,
    DWORD dwRop,
    IN DWORD crBackColor,
    IN FLONG fl)
{
    BOOL bKeepBits;

    if (dwRop & CAPTUREBLT)
    {
       return NtGdiStretchBlt(hDCDest,
                              XDest,
                              YDest,
                              Width,
                              Height,
                              hDCSrc,
                              XSrc,
                              YSrc,
                              Width,
                              Height,
                              dwRop,
                              crBackColor);
    }

    bKeepBits = (dwRop & NOMIRRORBITMAP) != 0;
    dwRop = dwRop & ~(NOMIRRORBITMAP|CAPTUREBLT);

    /* Forward to IntMaskBlt */
    // TODO: What's fl for? LOL not to send this to MaskBit!
    return IntMaskBlt(hDCDest,
                      XDest,
                      YDest,
                      Width,
                      Height,
                      hDCSrc,
                      XSrc,
                      YSrc,
                      NULL,
                      0,
                      0,
                      MAKEROP4(dwRop, dwRop),
                      crBackColor,
                      bKeepBits);
}

BOOL APIENTRY
NtGdiTransparentBlt(
    HDC hdcDst,
    INT xDst,
    INT yDst,
    INT cxDst,
    INT cyDst,
    HDC hdcSrc,
    INT xSrc,
    INT ySrc,
    INT cxSrc,
    INT cySrc,
    COLORREF TransColor)
{
    PDC DCDest, DCSrc;
    HDC ahDC[2];
    PGDIOBJ apObj[2];
    RECTL rcDest, rcSrc;
    SURFACE *BitmapDest, *BitmapSrc = NULL;
    ULONG TransparentColor = 0;
    BOOL Ret = FALSE;
    BOOL bSplit;
    EXLATEOBJ exlo;

    if ((hdcDst == NULL) || (hdcSrc == NULL))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    TRACE("Locking DCs\n");
    ahDC[0] = hdcDst;
    ahDC[1] = hdcSrc ;
    if (!GDIOBJ_bLockMultipleObjects(2, (HGDIOBJ*)ahDC, apObj, GDIObjType_DC_TYPE))
    {
        WARN("Invalid dc handle (dest=0x%p, src=0x%p) passed to NtGdiAlphaBlend\n", hdcDst, hdcSrc);
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    DC_vReadLayouts(apObj, 2);
    DCDest = apObj[0];
    DCSrc = apObj[1];

    if (DCSrc->dctype == DCTYPE_INFO || DCDest->dctype == DCTYPE_INFO)
    {
        GDIOBJ_vUnlockObject(&DCSrc->BaseObject);
        GDIOBJ_vUnlockObject(&DCDest->BaseObject);
        /* Yes, Windows really returns TRUE in this case */
        return TRUE;
    }

    rcDest.left   = xDst;
    rcDest.top    = yDst;
    rcDest.right  = rcDest.left + cxDst;
    rcDest.bottom = rcDest.top + cyDst;
    /* The columns keep their order, also in a copy between a mirrored and a plain DC (measured on Windows 10) */
    IntCopyRectLPtoDP(DCDest, DCSrc, &rcDest);

    rcDest.left   += DCDest->ptlDCOrig.x;
    rcDest.top    += DCDest->ptlDCOrig.y;
    rcDest.right  += DCDest->ptlDCOrig.x;
    rcDest.bottom += DCDest->ptlDCOrig.y;

    rcSrc.left   = xSrc;
    rcSrc.top    = ySrc;
    rcSrc.right  = rcSrc.left + cxSrc;
    rcSrc.bottom = rcSrc.top + cySrc;
    IntCopyRectLPtoDP(DCSrc, DCDest, &rcSrc);

    rcSrc.left   += DCSrc->ptlDCOrig.x;
    rcSrc.top    += DCSrc->ptlDCOrig.y;
    rcSrc.right  += DCSrc->ptlDCOrig.x;
    rcSrc.bottom += DCSrc->ptlDCOrig.y;

    if (DCDest->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
    {
       IntUpdateBoundsRect(DCDest, &rcDest);
    }

    /* A copy that does not scale or flip is drawn in pieces around the pointer; a source on the screen can show it */
    bSplit = DC_IS_SCREEN(DCDest) && !DC_IS_SCREEN(DCSrc) &&
             (rcDest.right > rcDest.left) && (rcDest.bottom > rcDest.top) &&
             (rcSrc.right - rcSrc.left == rcDest.right - rcDest.left) &&
             (rcSrc.bottom - rcSrc.top == rcDest.bottom - rcDest.top) &&
             IntSourceInSurface(DCSrc, &rcSrc);

    /* Prepare for blit */
    DC_vPrepareDCsForBlitEx(DCDest, &rcDest, DCSrc, &rcSrc, (bSplit ? DCPREP_SPLIT_DEST : DCPREP_CLIP_NOTRIVIAL) | DCPREP_EXACT_DEST);

    /* A DC of a desktop without the input: nothing is read or drawn, the call fails as on Windows */
    if (DC_IS_BLIND(DCDest) || DC_IS_BLIND(DCSrc))
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        goto done;
    }

    BitmapDest = DCDest->dclevel.pSurface;
    if (!BitmapDest)
    {
        goto done;
    }

    BitmapSrc = DCSrc->dclevel.pSurface;
    if (!BitmapSrc)
    {
        goto done;
    }

    /* The engine would draw the part of the source that exists. A copy that flips still does */
    if ((rcDest.right > rcDest.left) && (rcDest.bottom > rcDest.top) &&
        IntSourceReachesOutOfBitmap(DCSrc, &rcSrc))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto done;
    }

    if (BitmapSrc->SurfObj.iBitmapFormat == BMF_1BPP &&
        BitmapSrc->ppal != NULL && (BitmapSrc->ppal->flFlags & PAL_INDEXED))
    {
        /* The two colours of a 1 bpp source are the entries of its palette (black and white for a bitmap):
           the key stands for the bit whose colour is the nearest to it. The conversion to a colour surface
           below would take black for the background and so swap the two. */
        TransparentColor = PALETTE_ulGetNearestPaletteIndex(BitmapSrc->ppal, (ULONG)TransColor & 0x00FFFFFF);
    }
    else
    {
        /* Translate Transparent (RGB) Color to the source palette */
        EXLATEOBJ_vInitialize(&exlo, &gpalRGB, BitmapSrc->ppal, 0, 0, 0);
        TransparentColor = XLATEOBJ_iXlate(&exlo.xlo, (ULONG)TransColor);
        EXLATEOBJ_vCleanup(&exlo);
    }

    EXLATEOBJ_vInitXlateFromDCs(&exlo, DCSrc, DCDest);

    if (bSplit)
    {
        BLENDPIECE piece = {&BitmapSrc->SurfObj, &exlo.xlo, rcSrc, NULL, TransparentColor, TRUE};

        Ret = IntDrawAroundPointer(DCDest, &BitmapDest->SurfObj, &rcDest, CLIPLIM_NOTRIVIAL, IntBlendPiece, &piece);
    }
    else
    {
        Ret = IntEngTransparentBlt(&BitmapDest->SurfObj, &BitmapSrc->SurfObj,
            (CLIPOBJ *)&DCDest->co, &exlo.xlo, &rcDest, &rcSrc,
            TransparentColor, 0);
    }

    EXLATEOBJ_vCleanup(&exlo);

done:
    DC_vFinishBlit(DCDest, DCSrc);
    GDIOBJ_vUnlockObject(&DCDest->BaseObject);
    GDIOBJ_vUnlockObject(&DCSrc->BaseObject);

    return Ret;
}

static
BOOL
IntMaskBlt(
    HDC hdcDest,
    INT nXDest,
    INT nYDest,
    INT nWidth,
    INT nHeight,
    HDC hdcSrc,
    INT nXSrc,
    INT nYSrc,
    HBITMAP hbmMask,
    INT xMask,
    INT yMask,
    DWORD dwRop4,
    IN DWORD crBackColor,
    _In_ BOOL bKeepBits)
{
    PDC DCDest;
    PDC DCSrc = NULL;
    HDC ahDC[2];
    PGDIOBJ apObj[2];
    PDC_ATTR pdcattr = NULL;
    SURFACE *BitmapDest, *BitmapSrc = NULL, *psurfMask = NULL;
    RECTL DestRect, SourceRect;
    POINTL SourcePoint, MaskPoint, BrushOrigin;
    LONG y;
    BOOL Status = FALSE;
    BOOL bBlind = FALSE, bNoMemory = FALSE;
    EXLATEOBJ exlo;
    XLATEOBJ *XlateObj = NULL;
    BOOL UsesSource, UsesPattern, bSplit;
    BOOL bMirrorDest = FALSE, bMirrorSrc = FALSE;
    SURFACE *psurfMirror = NULL, *psurfMirrorMask = NULL;
    ROP4 rop4;

    rop4 = WIN32_ROP4_TO_ENG_ROP4(dwRop4);

    if (!hdcDest)
    {
        return FALSE;
    }

    UsesSource = ROP4_USES_SOURCE(rop4);
    UsesPattern = ROP4_USES_PATTERN(rop4);
    if (!hdcSrc && (UsesSource || UsesPattern))
        return FALSE;

    /* Check if we need a mask and have a mask bitmap */
    if (ROP4_USES_MASK(rop4) && (hbmMask != NULL))
    {
        /* Reference the mask bitmap */
        psurfMask = SURFACE_ShareLockSurfaceForCaller(hbmMask);
        if (psurfMask == NULL)
        {
            EngSetLastError(ERROR_INVALID_HANDLE);
            return FALSE;
        }

        /* Make sure the mask bitmap is 1 BPP */
        if (gajBitsPerFormat[psurfMask->SurfObj.iBitmapFormat] != 1)
        {
            SURFACE_ShareUnlockSurface(psurfMask);
            EngSetLastError(ERROR_INVALID_HANDLE);
            return FALSE;
        }
    }
    else
    {
        /* We use NULL, if we need a mask, the Eng function will take care of
           that and use the brushobject to get a mask */
        psurfMask = NULL;
    }

    MaskPoint.x = xMask;
    MaskPoint.y = yMask;

    /* Take care of source and destination bitmap */
    TRACE("Locking DCs\n");
    ahDC[0] = hdcDest;
    ahDC[1] = UsesSource ? hdcSrc : NULL;
    if (!GDIOBJ_bLockMultipleObjects(2, (HGDIOBJ*)ahDC, apObj, GDIObjType_DC_TYPE))
    {
        WARN("Invalid dc handle (dest=0x%p, src=0x%p) passed to NtGdiMaskBlt\n", hdcDest, hdcSrc);
        if(psurfMask) SURFACE_ShareUnlockSurface(psurfMask);
        return FALSE;
    }
    DC_vReadLayouts(apObj, 2);
    DCDest = apObj[0];
    DCSrc = apObj[1];

    ASSERT(DCDest);
    if (NULL == DCDest)
    {
        if(DCSrc) DC_UnlockDc(DCSrc);
        WARN("Invalid destination dc handle (0x%p) passed to NtGdiMaskBlt\n", hdcDest);
        if(psurfMask) SURFACE_ShareUnlockSurface(psurfMask);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (DCDest->dctype == DCTYPE_INFO)
    {
        if(DCSrc) DC_UnlockDc(DCSrc);
        DC_UnlockDc(DCDest);
        /* Yes, Windows really returns TRUE in this case */
        if(psurfMask) SURFACE_ShareUnlockSurface(psurfMask);
        return TRUE;
    }

    if (UsesSource)
    {
        ASSERT(DCSrc);
        if (DCSrc->dctype == DCTYPE_INFO)
        {
            DC_UnlockDc(DCDest);
            DC_UnlockDc(DCSrc);
            /* Yes, Windows really returns TRUE in this case */
            if(psurfMask) SURFACE_ShareUnlockSurface(psurfMask);
            return TRUE;
        }
    }

    pdcattr = DCDest->pdcattr;

    /* A mirrored copy counts from the side it starts on */
    if (nWidth < 0 && (DC_bMirrored(DCDest) || (UsesSource && DC_bMirrored(DCSrc))))
    {
        nXDest += nWidth;
        nXSrc += nWidth;
        nWidth = -nWidth;
    }

    DestRect.left   = nXDest;
    DestRect.top    = nYDest;
    DestRect.right  = nXDest + nWidth;
    DestRect.bottom = nYDest + nHeight;
    bMirrorDest = IntCopyRectLPtoDP(DCDest, UsesSource ? DCSrc : NULL, &DestRect);
    /* The layout keeps nothing of a copy through a mask */
    if (!psurfMask)
        bKeepBits = IntKeepsBitmapOrder(DCDest, bKeepBits);
    if (UsesSource && bKeepBits && DC_bMirrored(DCDest) && !DC_bMirrored(DCSrc))
        IntPlaceKeptBitmap(DCDest, &DestRect);

    DestRect.left   += DCDest->ptlDCOrig.x;
    DestRect.top    += DCDest->ptlDCOrig.y;
    DestRect.right  += DCDest->ptlDCOrig.x;
    DestRect.bottom += DCDest->ptlDCOrig.y;

    if (DCDest->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
    {
       IntUpdateBoundsRect(DCDest, &DestRect);
    }

    SourcePoint.x = nXSrc;
    SourcePoint.y = nYSrc;

    if (UsesSource)
    {
        SourceRect.left = SourcePoint.x;
        SourceRect.top = SourceRect.bottom = SourcePoint.y;
        /* The other corner counts in a mirrored DC only */
        SourceRect.right = SourcePoint.x;
        if (DC_bMirrored(DCDest) || DC_bMirrored(DCSrc))
            SourceRect.right = (LONG)((ULONG)SourcePoint.x + (ULONG)nWidth);
        bMirrorSrc = IntCopyRectLPtoDP(DCSrc, DCDest, &SourceRect);
        /* The pixels of the source are as many as those of the destination: they start on the right side of a mirrored one */
        SourcePoint.x = bMirrorSrc ? SourceRect.right - (DestRect.right - DestRect.left) : SourceRect.left;
        SourcePoint.y = SourceRect.top;

        SourcePoint.x += DCSrc->ptlDCOrig.x;
        SourcePoint.y += DCSrc->ptlDCOrig.y;
        /* Calculate Source Rect */
        SourceRect.left = SourcePoint.x;
        SourceRect.top = SourcePoint.y;
        SourceRect.right = SourcePoint.x + DestRect.right - DestRect.left;
        SourceRect.bottom = SourcePoint.y + DestRect.bottom - DestRect.top ;
    }
    else
    {
        SourceRect.left = 0;
        SourceRect.top = 0;
        SourceRect.right = 0;
        SourceRect.bottom = 0;
    }

    /* Prepare blit; a source on the screen can show the pointer, so only a memory source is split */
    bSplit = DC_IS_SCREEN(DCDest) && (!UsesSource || !DC_IS_SCREEN(DCSrc));
    DC_vPrepareDCsForBlitEx(DCDest, &DestRect, DCSrc, &SourceRect, (bSplit ? DCPREP_SPLIT_DEST : DCPREP_CLIP_BITBLT) | DCPREP_EXACT_DEST);

    /* A DC of a desktop without the input: nothing is read or drawn, the call fails as on Windows */
    if (DC_IS_BLIND(DCDest) || (UsesSource && DC_IS_BLIND(DCSrc)))
    {
        bBlind = TRUE;
        goto cleanup;
    }

    if (pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
        DC_vUpdateFillBrush(DCDest);

    /* The brush origin of the DC (SetBrushOrgEx) applies to a pattern ROP, as in IntPatBlt */
    BrushOrigin.x = DCDest->dclevel.pbrFill->ptOrigin.x + DCDest->dclevel.ptlBrushOrigin.x + DCDest->ptlDCOrig.x;
    BrushOrigin.y = DCDest->dclevel.pbrFill->ptOrigin.y + DCDest->dclevel.ptlBrushOrigin.y + DCDest->ptlDCOrig.y;

    /* Determine surfaces to be used in the bitblt */
    BitmapDest = DCDest->dclevel.pSurface;
    if (!BitmapDest)
        goto cleanup;

    if (UsesSource)
    {
        BitmapSrc = DCSrc->dclevel.pSurface;
        if (!BitmapSrc)
            goto cleanup;

        if (bMirrorDest != bMirrorSrc && !bKeepBits)
        {
            RECTL rclReach, rclNeeded;

            IntGetReachOfCopy(DCDest, CLIPLIM_BITBLT, &rclReach);
            SourceRect.top = min(SourcePoint.y, SourcePoint.y + DestRect.bottom - DestRect.top);
            SourceRect.bottom = max(SourcePoint.y, SourcePoint.y + DestRect.bottom - DestRect.top);
            y = SourceRect.top;
            IntGetNeededSource(&DestRect, &rclReach, &SourceRect, FALSE, &rclNeeded);
            psurfMirror = IntMirrorSource(BitmapSrc, &rclNeeded, &SourceRect);
            if (!psurfMirror)
            {
                bNoMemory = TRUE;
                goto cleanup;
            }
            BitmapSrc = psurfMirror;
            SourcePoint.x = SourceRect.left;
            SourcePoint.y += SourceRect.top - y;

            if (psurfMask)
            {
                RECTL rcMask = {MaskPoint.x, MaskPoint.y, MaskPoint.x + DestRect.right - DestRect.left,
                                MaskPoint.y + DestRect.bottom - DestRect.top};

                RECTL_vMakeWellOrdered(&rcMask);
                y = rcMask.top;
                IntGetNeededSource(&DestRect, &rclReach, &rcMask, FALSE, &rclNeeded);
                psurfMirrorMask = IntMirrorSource(psurfMask, &rclNeeded, &rcMask);
                if (!psurfMirrorMask)
                {
                    bNoMemory = TRUE;
                    goto cleanup;
                }
                MaskPoint.x = rcMask.left;
                MaskPoint.y += rcMask.top - y;
            }
        }

        /* Create the XLATEOBJ. */
        EXLATEOBJ_vInitXlateFromDCsEx(&exlo, DCSrc, DCDest, crBackColor);
        XlateObj = &exlo.xlo;
    }

    TRACE("DestRect: (%d,%d)-(%d,%d) and SourcePoint is (%d,%d)\n",
          DestRect.left, DestRect.top, DestRect.right, DestRect.bottom,
          SourcePoint.x, SourcePoint.y);

    TRACE("nWidth is '%d' and nHeight is '%d'.\n", nWidth, nHeight);

    /* Fix BitBlt so that it will not flip left to right */
    if ((DestRect.left > DestRect.right) && (nWidth < 0))
    {
        SourcePoint.x += nWidth;
        nWidth = -nWidth;
    }

    /* Fix BitBlt so that it will not flip top to bottom */
    if ((DestRect.top > DestRect.bottom) && (nHeight < 0))
    {
        SourcePoint.y += nHeight;
        nHeight = -nHeight;
    }

    /* Make Well Ordered so that we don't flip either way */
    RECTL_vMakeWellOrdered(&DestRect);

    /* Perform the bitblt operation */
    if (bSplit)
    {
        SURFACE *psurfGlass = NULL;

        /* A copy of a 32 bpp DIB with alpha to a glass window is blended over what is below it (glassblt.c) */
        if (DCDest->hwndGlass && UsesSource && !psurfMask && rop4 == 0xCCCC && nWidth > 0 && nHeight > 0 &&
            GlassBlendSource(DCDest, BitmapDest, BitmapSrc, &DestRect, &SourceRect, &psurfGlass))
        {
            SourcePoint.x = 0;
            SourcePoint.y = 0;
        }

        Status = IntEngBitBltAvoidPointer(DCDest,
                                          &BitmapDest->SurfObj,
                                          psurfGlass ? &psurfGlass->SurfObj : BitmapSrc ? &BitmapSrc->SurfObj : NULL,
                                          psurfMirrorMask ? &psurfMirrorMask->SurfObj : psurfMask ? &psurfMask->SurfObj : NULL,
                                          XlateObj,
                                          &DestRect,
                                          &SourcePoint,
                                          &MaskPoint,
                                          &DCDest->eboFill.BrushObject,
                                          &BrushOrigin,
                                          rop4);
        if (psurfGlass)
            GlassBlendDone(psurfGlass);
    }
    else
    {
        SURFACE *psurfGlass = NULL;

        /* The strip of a glass frame in the surface of a window: a copy from a memory DC is blended over the colour of
           the frame. A copy from a window (the surface itself, as a scroll is, or another window) is copied as it is,
           as it is from the screen. */
        if (DCDest->hwndGlass && DCDest->bGlassStrip && (DCDest->fs & DC_REDIRECTION) && UsesSource &&
            DCSrc->dctype != DCTYPE_DIRECT &&
            !psurfMask && rop4 == 0xCCCC && nWidth > 0 && nHeight > 0 &&
            GlassBlendSource(DCDest, BitmapDest, BitmapSrc, &DestRect, &SourceRect, &psurfGlass))
        {
            SourcePoint.x = 0;
            SourcePoint.y = 0;
        }

        Status = IntEngBitBlt(&BitmapDest->SurfObj,
                              psurfGlass ? &psurfGlass->SurfObj : BitmapSrc ? &BitmapSrc->SurfObj : NULL,
                              psurfMirrorMask ? &psurfMirrorMask->SurfObj : psurfMask ? &psurfMask->SurfObj : NULL,
                              (CLIPOBJ *)&DCDest->co,
                              XlateObj,
                              &DestRect,
                              &SourcePoint,
                              &MaskPoint,
                              &DCDest->eboFill.BrushObject,
                              &BrushOrigin,
                              rop4);
        if (psurfGlass)
            GlassBlendDone(psurfGlass);
    }

    if (UsesSource)
        EXLATEOBJ_vCleanup(&exlo);
cleanup:
    if (psurfMirror)
        GDIOBJ_vDeleteObject(&psurfMirror->BaseObject);
    if (psurfMirrorMask)
        GDIOBJ_vDeleteObject(&psurfMirrorMask->BaseObject);
    DC_vFinishBlit(DCDest, DCSrc);
    if (UsesSource)
    {
        DC_UnlockDc(DCSrc);
    }
    DC_UnlockDc(DCDest);
    if(psurfMask) SURFACE_ShareUnlockSurface(psurfMask);

    if (!Status)
        EngSetLastError(bBlind ? ERROR_INVALID_HANDLE : bNoMemory ? ERROR_NOT_ENOUGH_MEMORY : ERROR_INVALID_PARAMETER);

    return Status;
}

/* A DC of a bitmap or a window that neither scales nor turns what is drawn: its transform only moves it */
static
BOOL
IntIsPlainDC(
    HDC hdc)
{
    BOOL bResult;
    PDC pdc = DC_LockDc(hdc);

    if (!pdc)
        return FALSE;

    bResult = (pdc->dctype == DCTYPE_MEMORY || pdc->dctype == DCTYPE_DIRECT) &&
              (DC_pmxWorldToDevice(pdc)->flAccel & (XFORM_SCALE | XFORM_UNITY)) == (XFORM_SCALE | XFORM_UNITY);
    DC_UnlockDc(pdc);
    return bResult;
}

BOOL
APIENTRY
NtGdiMaskBlt(
    HDC hdcDest,
    INT nXDest,
    INT nYDest,
    INT nWidth,
    INT nHeight,
    HDC hdcSrc,
    INT nXSrc,
    INT nYSrc,
    HBITMAP hbmMask,
    INT xMask,
    INT yMask,
    DWORD dwRop4,
    IN DWORD crBackColor)
{
    return IntMaskBlt(hdcDest, nXDest, nYDest, nWidth, nHeight, hdcSrc, nXSrc, nYSrc, hbmMask, xMask, yMask, dwRop4,
                      crBackColor, FALSE);
}

BOOL
APIENTRY
NtGdiPlgBlt(
    IN HDC hdcTrg,
    IN LPPOINT pptlTrg,
    IN HDC hdcSrc,
    IN INT xSrc,
    IN INT ySrc,
    IN INT cxSrc,
    IN INT cySrc,
    IN HBITMAP hbmMask,
    IN INT xMask,
    IN INT yMask,
    IN DWORD crBackColor)
{
    POINT aptTrg[3];

    _SEH2_TRY
    {
        ProbeForRead(pptlTrg, sizeof(aptTrg), 1);
        RtlCopyMemory(aptTrg, pptlTrg, sizeof(aptTrg));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    /* A parallelogram that is the upright rectangle of the source at its size is a plain copy: what of the source
       rectangle lies outside the bitmap is clipped and leaves the destination alone */
    if (hbmMask == NULL && cxSrc > 0 && cySrc > 0 &&
        aptTrg[1].y == aptTrg[0].y && aptTrg[2].x == aptTrg[0].x &&
        (LONGLONG)aptTrg[1].x - aptTrg[0].x == cxSrc && (LONGLONG)aptTrg[2].y - aptTrg[0].y == cySrc &&
        IntIsPlainDC(hdcTrg) && IntIsPlainDC(hdcSrc))
    {
        return NtGdiBitBlt(hdcTrg, aptTrg[0].x, aptTrg[0].y, cxSrc, cySrc, hdcSrc, xSrc, ySrc, SRCCOPY, crBackColor, 0);
    }

    FIXME("NtGdiPlgBlt: a mask and a parallelogram that scales, flips or turns the source are unimplemented.\n");
    return FALSE;
}

BOOL
NTAPI
GreStretchBltMask(
    HDC hDCDest,
    INT XOriginDest,
    INT YOriginDest,
    INT WidthDest,
    INT HeightDest,
    HDC hDCSrc,
    INT XOriginSrc,
    INT YOriginSrc,
    INT WidthSrc,
    INT HeightSrc,
    DWORD dwRop4,
    IN DWORD dwBackColor,
    HDC hDCMask,
    INT XOriginMask,
    INT YOriginMask,
    _In_ BOOL bKeepBits)
{
    PDC DCDest;
    PDC DCSrc  = NULL;
    PDC DCMask = NULL;
    HDC ahDC[3];
    PGDIOBJ apObj[3];
    PDC_ATTR pdcattr;
    SURFACE *BitmapDest, *BitmapSrc = NULL;
    SURFACE *BitmapMask = NULL;
    RECTL DestRect, rcHazard;
    RECTL SourceRect;
    POINTL MaskPoint;
    BOOL Status = FALSE;
    EXLATEOBJ exlo;
    XLATEOBJ *XlateObj = NULL;
    POINTL BrushOrigin;
    BOOL UsesSource;
    BOOL UsesMask;
    BOOL bSplit;
    ROP4 rop4;
    BOOL Case0000, Case0101, Case1010, CaseExcept;
    BOOL bMirror = FALSE;
    SURFACE *psurfMirror = NULL;

    rop4 = WIN32_ROP4_TO_ENG_ROP4(dwRop4);

    UsesSource = ROP4_USES_SOURCE(rop4);
    UsesMask = ROP4_USES_MASK(rop4);

    if (0 == WidthDest || 0 == HeightDest || 0 == WidthSrc || 0 == HeightSrc)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return TRUE;
    }

    if (!hDCDest || (UsesSource && !hDCSrc) || (UsesMask && !hDCMask))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    ahDC[0] = hDCDest;
    ahDC[1] = UsesSource ? hDCSrc : NULL;
    ahDC[2] = UsesMask ? hDCMask : NULL;
    if (!GDIOBJ_bLockMultipleObjects(3, (HGDIOBJ*)ahDC, apObj, GDIObjType_DC_TYPE))
    {
        WARN("Invalid dc handle (dest=0x%p, src=0x%p) passed to GreStretchBltMask\n", hDCDest, hDCSrc);
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    DC_vReadLayouts(apObj, 3);
    DCDest = apObj[0];
    DCSrc = apObj[1];
    DCMask = apObj[2];

    if (DCDest->dctype == DCTYPE_INFO)
    {
        if(DCSrc) GDIOBJ_vUnlockObject(&DCSrc->BaseObject);
        if(DCMask) GDIOBJ_vUnlockObject(&DCMask->BaseObject);
        GDIOBJ_vUnlockObject(&DCDest->BaseObject);
        /* Yes, Windows really returns TRUE in this case */
        return TRUE;
    }

    if (UsesSource)
    {
        if (DCSrc->dctype == DCTYPE_INFO)
        {
            GDIOBJ_vUnlockObject(&DCDest->BaseObject);
            GDIOBJ_vUnlockObject(&DCSrc->BaseObject);
            if(DCMask) GDIOBJ_vUnlockObject(&DCMask->BaseObject);
            /* Yes, Windows really returns TRUE in this case */
            return TRUE;
        }
    }


    Case0000 = ((WidthDest < 0) && (HeightDest < 0) && (WidthSrc < 0) && (HeightSrc < 0));
    Case0101 = ((WidthDest < 0) && (HeightDest > 0) && (WidthSrc < 0) && (HeightSrc > 0));
    Case1010 = ((WidthDest > 0) && (HeightDest < 0) && (WidthSrc > 0) && (HeightSrc < 0));
    CaseExcept = (Case0000 || Case0101 || Case1010);

    pdcattr = DCDest->pdcattr;

    DestRect.left   = XOriginDest;
    DestRect.top    = YOriginDest;
    DestRect.right  = XOriginDest+WidthDest;
    DestRect.bottom = YOriginDest+HeightDest;

    /* Account for possible negative span values */
    if ((WidthDest < 0) && !CaseExcept)
    {
        DestRect.left++;
        DestRect.right++;
    }
    if ((HeightDest < 0) && !CaseExcept)
    {
        DestRect.top++;
        DestRect.bottom++;
    }

    if (IntCopyRectLPtoDP(DCDest, UsesSource ? DCSrc : NULL, &DestRect))
        bMirror = !bMirror;
    bKeepBits = IntKeepsBitmapOrder(DCDest, bKeepBits);
    if (UsesSource && bKeepBits && DC_bMirrored(DCDest) && !DC_bMirrored(DCSrc))
        IntPlaceKeptBitmap(DCDest, &DestRect);

    DestRect.left   += DCDest->ptlDCOrig.x;
    DestRect.top    += DCDest->ptlDCOrig.y;
    DestRect.right  += DCDest->ptlDCOrig.x;
    DestRect.bottom += DCDest->ptlDCOrig.y;

    if (DCDest->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
    {
       IntUpdateBoundsRect(DCDest, &DestRect);
    }

    SourceRect.left   = XOriginSrc;
    SourceRect.top    = YOriginSrc;
    SourceRect.right  = XOriginSrc+WidthSrc;
    SourceRect.bottom = YOriginSrc+HeightSrc;

    /* Account for possible negative span values */
    if ((WidthSrc < 0) && !CaseExcept)
    {
        SourceRect.left++;
        SourceRect.right++;
    }
    if ((HeightSrc < 0) && !CaseExcept)
    {
        SourceRect.top++;
        SourceRect.bottom++;
    }

    if (UsesSource)
    {
        if (IntCopyRectLPtoDP(DCSrc, DCDest, &SourceRect))
            bMirror = !bMirror;

        SourceRect.left   += DCSrc->ptlDCOrig.x;
        SourceRect.top    += DCSrc->ptlDCOrig.y;
        SourceRect.right  += DCSrc->ptlDCOrig.x;
        SourceRect.bottom += DCSrc->ptlDCOrig.y;
    }

    /* The DC brush origin (SetBrushOrgEx) applies to a pattern ROP, as in IntPatBlt */
    BrushOrigin.x = DCDest->dclevel.ptlBrushOrigin.x;
    BrushOrigin.y = DCDest->dclevel.ptlBrushOrigin.y;

    /* A copy that does not scale or flip is a BitBlt to IntEngStretchBlt and is split around the
     * pointer like one; a source on the screen can show the pointer, so only a memory source is split */
    bSplit = DC_IS_SCREEN(DCDest) &&
             (!UsesSource || !DC_IS_SCREEN(DCSrc)) &&
             (DestRect.right > DestRect.left) && (DestRect.bottom > DestRect.top) &&
             (SourceRect.right - SourceRect.left == DestRect.right - DestRect.left) &&
             (SourceRect.bottom - SourceRect.top == DestRect.bottom - DestRect.top);

    /* Only prepare Source and Dest, hdcMask represents a DIB. IntEngStretchBlt moves the destination of a flipped
     * stretch by a pixel (stretchblt.c), so the hazard of the unsplit call is the destination wider by that pixel. */
    IntStretchHazard(&DestRect, &SourceRect, &rcHazard);
    DC_vPrepareDCsForBlitEx(DCDest, bSplit ? &DestRect : &rcHazard, DCSrc, &SourceRect, (bSplit ? DCPREP_SPLIT_DEST : DCPREP_CLIP_NOTRIVIAL) | DCPREP_EXACT_DEST);

    /* A DC of a desktop without the input: nothing is read or drawn, the call fails as on Windows */
    if (DC_IS_BLIND(DCDest) || (UsesSource && DC_IS_BLIND(DCSrc)))
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        goto failed;
    }

    if (pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
        DC_vUpdateFillBrush(DCDest);

    /* Determine surfaces to be used in the bitblt */
    BitmapDest = DCDest->dclevel.pSurface;
    if (BitmapDest == NULL)
        goto failed;
    if (UsesSource)
    {
        BitmapSrc = DCSrc->dclevel.pSurface;
        if (BitmapSrc == NULL)
            goto failed;

        /* A source rectangle with its right side first (a source DC that counts from the right, or a negative width)
           turns the columns round in the engine already: they stay as they are without the layout */
        if (bMirror && !bKeepBits && SourceRect.left < SourceRect.right)
        {
            RECTL rcMirror = SourceRect, rclReach, rclNeeded;

            /* A flipped stretch writes a pixel beside the rectangle, see IntStretchHazard */
            IntGetReachOfCopy(DCDest, CLIPLIM_NOTRIVIAL, &rclReach);
            RECTL_vInflateRect(&rclReach, 1, 1);
            IntGetNeededSource(&DestRect, &rclReach, &SourceRect,
                               (SourceRect.top > SourceRect.bottom) != (DestRect.top > DestRect.bottom), &rclNeeded);
            RECTL_vMakeWellOrdered(&rcMirror);
            SourceRect.top -= rcMirror.top;
            SourceRect.bottom -= rcMirror.top;
            psurfMirror = IntMirrorSource(BitmapSrc, &rclNeeded, &rcMirror);
            if (!psurfMirror)
            {
                EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
                goto failed;
            }
            BitmapSrc = psurfMirror;
            SourceRect.left = rcMirror.left;
            SourceRect.right = rcMirror.right;
            SourceRect.top += rcMirror.top;
            SourceRect.bottom += rcMirror.top;
        }

        /* Create the XLATEOBJ. */
        EXLATEOBJ_vInitXlateFromDCsEx(&exlo, DCSrc, DCDest, dwBackColor);
        XlateObj = &exlo.xlo;
    }

    /* Offset the brush */
    BrushOrigin.x += DCDest->ptlDCOrig.x;
    BrushOrigin.y += DCDest->ptlDCOrig.y;

    /* Make mask surface for source surface */
    if (BitmapSrc && DCMask)
    {
        BitmapMask = DCMask->dclevel.pSurface;
        if (BitmapMask &&
            (BitmapMask->SurfObj.sizlBitmap.cx < WidthSrc ||
             BitmapMask->SurfObj.sizlBitmap.cy < HeightSrc))
        {
            WARN("%dx%d mask is smaller than %dx%d bitmap\n",
                    BitmapMask->SurfObj.sizlBitmap.cx, BitmapMask->SurfObj.sizlBitmap.cy,
                    WidthSrc, HeightSrc);
            EXLATEOBJ_vCleanup(&exlo);
            goto failed;
        }
        /* Create mask offset point */
        MaskPoint.x = XOriginMask;
        MaskPoint.y = YOriginMask;
        IntLPtoDP(DCMask, &MaskPoint, 1);
        MaskPoint.x += DCMask->ptlDCOrig.x;
        MaskPoint.y += DCMask->ptlDCOrig.y;
    }

    TRACE("Calling IntEngStrethBlt SourceRect: (%d,%d)-(%d,%d) and DestRect: (%d,%d)-(%d,%d).\n",
          SourceRect.left, SourceRect.top, SourceRect.right, SourceRect.bottom,
          DestRect.left, DestRect.top, DestRect.right, DestRect.bottom);

    /* Perform the bitblt operation */
    if (bSplit)
    {
        POINTL ptlSource = {SourceRect.left, SourceRect.top};
        SURFACE *psurfGlass = NULL;

        /* A copy of a 32 bpp DIB with alpha to a glass window is blended over what is below it (glassblt.c) */
        if (DCDest->hwndGlass && UsesSource && !BitmapMask && rop4 == 0xCCCC &&
            GlassBlendSource(DCDest, BitmapDest, BitmapSrc, &DestRect, &SourceRect, &psurfGlass))
        {
            ptlSource.x = 0;
            ptlSource.y = 0;
        }

        Status = IntEngBitBltAvoidPointer(DCDest,
                                          &BitmapDest->SurfObj,
                                          psurfGlass ? &psurfGlass->SurfObj : BitmapSrc ? &BitmapSrc->SurfObj : NULL,
                                          BitmapMask ? &BitmapMask->SurfObj : NULL,
                                          XlateObj,
                                          &DestRect,
                                          UsesSource ? &ptlSource : NULL,
                                          BitmapMask ? &MaskPoint : NULL,
                                          &DCDest->eboFill.BrushObject,
                                          &BrushOrigin,
                                          rop4);
        if (psurfGlass)
            GlassBlendDone(psurfGlass);
    }
    else
    {
        SURFACE *psurfGlass = NULL;
        POINTL ptlGlassSource = {0, 0};

        /* The strip of a glass frame in the surface of a window: a copy of the same size from a memory DC is blended
           over the colour of the frame, and the blended pixels are copied instead of the source. A copy from a window
           is copied as it is, as it is from the screen. */
        if (DCDest->hwndGlass && DCDest->bGlassStrip && (DCDest->fs & DC_REDIRECTION) && UsesSource &&
            DCSrc->dctype != DCTYPE_DIRECT &&
            !BitmapMask && rop4 == 0xCCCC &&
            GlassBlendSource(DCDest, BitmapDest, BitmapSrc, &DestRect, &SourceRect, &psurfGlass))
        {
            Status = IntEngBitBlt(&BitmapDest->SurfObj,
                                  &psurfGlass->SurfObj,
                                  NULL,
                                  (CLIPOBJ *)&DCDest->co,
                                  XlateObj,
                                  &DestRect,
                                  &ptlGlassSource,
                                  NULL,
                                  &DCDest->eboFill.BrushObject,
                                  &BrushOrigin,
                                  rop4);
            GlassBlendDone(psurfGlass);
        }
        else
        {
            Status = IntEngStretchBlt(&BitmapDest->SurfObj,
                                      BitmapSrc ? &BitmapSrc->SurfObj : NULL,
                                      BitmapMask ? &BitmapMask->SurfObj : NULL,
                                      (CLIPOBJ *)&DCDest->co,
                                      XlateObj,
                                      &DCDest->dclevel.ca,
                                      &DestRect,
                                      &SourceRect,
                                      BitmapMask ? &MaskPoint : NULL,
                                      &DCDest->eboFill.BrushObject,
                                      &BrushOrigin,
                                      rop4);
        }
    }
    if (UsesSource)
    {
        EXLATEOBJ_vCleanup(&exlo);
    }

failed:
    if (psurfMirror)
        GDIOBJ_vDeleteObject(&psurfMirror->BaseObject);
    DC_vFinishBlit(DCDest, DCSrc);
    if (UsesSource)
    {
        DC_UnlockDc(DCSrc);
    }
    if (DCMask)
    {
        DC_UnlockDc(DCMask);
    }
    DC_UnlockDc(DCDest);

    return Status;
}


BOOL APIENTRY
NtGdiStretchBlt(
    HDC hDCDest,
    INT XOriginDest,
    INT YOriginDest,
    INT WidthDest,
    INT HeightDest,
    HDC hDCSrc,
    INT XOriginSrc,
    INT YOriginSrc,
    INT WidthSrc,
    INT HeightSrc,
    DWORD dwRop3,
    IN DWORD dwBackColor)
{
    BOOL bKeepBits = (dwRop3 & NOMIRRORBITMAP) != 0;

    dwRop3 = dwRop3 & ~(NOMIRRORBITMAP|CAPTUREBLT);

    return GreStretchBltMask(
                hDCDest,
                XOriginDest,
                YOriginDest,
                WidthDest,
                HeightDest,
                hDCSrc,
                XOriginSrc,
                YOriginSrc,
                WidthSrc,
                HeightSrc,
                MAKEROP4(dwRop3 & 0xFF0000, dwRop3),
                dwBackColor,
                NULL,
                0,
                0,
                bKeepBits);
}


BOOL FASTCALL
IntPatBlt(
    PDC pdc,
    INT XLeft,
    INT YLeft,
    INT Width,
    INT Height,
    DWORD dwRop3,
    PEBRUSHOBJ pebo)
{
    RECTL DestRect;
    SURFACE *psurf;
    POINTL BrushOrigin;
    BOOL ret;
    PBRUSH pbrush;

    ASSERT(pebo);
    pbrush = pebo->pbrush;
    ASSERT(pbrush);

    /* The null brush draws nothing. An operation without a pattern (WHITENESS, BLACKNESS, DSTINVERT) does not ask for it */
    if ((pbrush->flAttrs & BR_IS_NULL) && ROP4_USES_PATTERN(WIN32_ROP3_TO_ENG_ROP4(dwRop3)))
    {
        return TRUE;
    }

    if (Width >= 0)
    {
        DestRect.left = XLeft;
        DestRect.right = XLeft + Width;
    }
    else
    {
        DestRect.left = XLeft + Width;
        DestRect.right = XLeft;
    }

    if (Height >= 0)
    {
        DestRect.top = YLeft;
        DestRect.bottom = YLeft + Height;
    }
    else
    {
        DestRect.top = YLeft + Height;
        DestRect.bottom = YLeft;
    }

    IntLPtoDPBox(pdc, &DestRect);
    if (DC_bMirrored(pdc))
        RECTL_vMakeWellOrdered(&DestRect);

    DestRect.left   += pdc->ptlDCOrig.x;
    DestRect.top    += pdc->ptlDCOrig.y;
    DestRect.right  += pdc->ptlDCOrig.x;
    DestRect.bottom += pdc->ptlDCOrig.y;

    if (pdc->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
    {
       IntUpdateBoundsRect(pdc, &DestRect);
    }

    /* A mirroring transform swaps the corners; the pointer hit test needs them in order */
    RECTL_vMakeWellOrdered(&DestRect);

#ifdef _USE_DIBLIB_
    BrushOrigin.x = pbrush->ptOrigin.x + pdc->ptlDCOrig.x + XLeft;
    BrushOrigin.y = pbrush->ptOrigin.y + pdc->ptlDCOrig.y + YLeft;
#else
    /* The brush origin the app set with SetBrushOrgEx (a pattern brush aligned to the parent window by a
     * WM_CTLCOLORSTATIC handler, for instance) applies to the fill; pbrush->ptOrigin is never set */
    BrushOrigin.x = pbrush->ptOrigin.x + pdc->dclevel.ptlBrushOrigin.x + pdc->ptlDCOrig.x;
    BrushOrigin.y = pbrush->ptOrigin.y + pdc->dclevel.ptlBrushOrigin.y + pdc->ptlDCOrig.y;
#endif

    DC_vPrepareDCsForBlitEx(pdc, &DestRect, NULL, NULL, (DC_IS_SCREEN(pdc) ? DCPREP_SPLIT_DEST : 0) | DCPREP_EXACT_DEST);

    /* A DC of a desktop without the input: nothing is drawn, the call fails as on Windows */
    if (DC_IS_BLIND(pdc))
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        DC_vFinishBlit(pdc, NULL);
        return FALSE;
    }

    psurf = pdc->dclevel.pSurface;

    if (DC_IS_SCREEN(pdc))
    {
        ROP4 rop4 = WIN32_ROP3_TO_ENG_ROP4(dwRop3);
        SURFACE *psurfGlass = NULL;
        POINTL ptlGlass = { 0, 0 };
        RECTL rcGlass;

        /* Black on a glass window is transparent: what is below the window is drawn instead (glassblt.c). The DC
           draws only inside the window: the part of the fill outside its rectangle is not drawn either way. */
        if (pdc->hwndGlass &&
            (rop4 == ROP4_BLACKNESS || (rop4 == ROP4_PATCOPY && pebo->BrushObject.iSolidColor == 0)) &&
            RECTL_bIntersectRect(&rcGlass, &DestRect, &pdc->rclGlass) &&
            GlassBackdropFill(pdc, psurf, &rcGlass, &psurfGlass))
        {
            BOOL bFilled = TRUE;

            /* A fill that crosses the edge of the strip of a frame is drawn as it is where it is not glass */
            if (pdc->bGlassStrip && !RtlEqualMemory(&rcGlass, &DestRect, sizeof(RECTL)))
            {
                bFilled = IntEngBitBltAvoidPointer(pdc,
                                                   &psurf->SurfObj,
                                                   NULL,
                                                   NULL,
                                                   NULL,
                                                   &DestRect,
                                                   NULL,
                                                   NULL,
                                                   &pebo->BrushObject,
                                                   &BrushOrigin,
                                                   rop4);
            }
            ret = IntEngBitBltAvoidPointer(pdc,
                                           &psurf->SurfObj,
                                           &psurfGlass->SurfObj,
                                           NULL,
                                           &gexloTrivial.xlo,
                                           &rcGlass,
                                           &ptlGlass,
                                           NULL,
                                           &pebo->BrushObject,
                                           &BrushOrigin,
                                           ROP4_SRCCOPY);
            GlassBlendDone(psurfGlass);
            if (!bFilled)
                ret = FALSE;
        }
        else
        {
            ret = IntEngBitBltAvoidPointer(pdc,
                                           &psurf->SurfObj,
                                           NULL,
                                           NULL,
                                           NULL,
                                           &DestRect,
                                           NULL,
                                           NULL,
                                           &pebo->BrushObject,
                                           &BrushOrigin,
                                           rop4);
        }
    }
    else
    {
        ROP4 rop4 = WIN32_ROP3_TO_ENG_ROP4(dwRop3);

        ret = IntEngBitBlt(&psurf->SurfObj,
                           NULL,
                           NULL,
                           (CLIPOBJ *)&pdc->co,
                           NULL,
                           &DestRect,
                           NULL,
                           NULL,
                           &pebo->BrushObject,
                           &BrushOrigin,
                           rop4);

        /* Black in the strip of a glass frame, in the surface of a window, is the colour of the frame (glassblt.c) */
        if (ret && pdc->hwndGlass && pdc->bGlassStrip && (pdc->fs & DC_REDIRECTION) &&
            (rop4 == ROP4_BLACKNESS || (rop4 == ROP4_PATCOPY && pebo->BrushObject.iSolidColor == 0)))
        {
            SURFACE *psurfGlass = NULL;
            POINTL ptlGlass = { 0, 0 };
            RECTL rcGlass, rcStrip;

            GlassGetDcRect(pdc, &rcStrip);
            if (RECTL_bIntersectRect(&rcGlass, &DestRect, &rcStrip) &&
                GlassBackdropFill(pdc, psurf, &rcGlass, &psurfGlass))
            {
                ret = IntEngBitBlt(&psurf->SurfObj,
                                   &psurfGlass->SurfObj,
                                   NULL,
                                   (CLIPOBJ *)&pdc->co,
                                   &gexloTrivial.xlo,
                                   &rcGlass,
                                   &ptlGlass,
                                   NULL,
                                   &pebo->BrushObject,
                                   &BrushOrigin,
                                   ROP4_SRCCOPY);
                GlassBlendDone(psurfGlass);
            }
        }
    }

    DC_vFinishBlit(pdc, NULL);

    return ret;
}

BOOL FASTCALL
IntGdiPolyPatBlt(
    HDC hDC,
    DWORD dwRop,
    PPATRECT pRects,
    INT cRects,
    ULONG Reserved)
{
    INT i;
    PBRUSH pbrush;
    PDC pdc;
    EBRUSHOBJ eboFill;

    pdc = DC_LockDc(hDC);
    if (!pdc)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (pdc->dctype == DCTYPE_INFO)
    {
        DC_UnlockDc(pdc);
        /* Yes, Windows really returns TRUE in this case */
        return TRUE;
    }

    for (i = 0; i < cRects; i++)
    {
        pbrush = BRUSH_ShareLockBrush(pRects->hBrush);

        /* Check if we could lock the brush */
        if (pbrush != NULL)
        {
            /* Initialize a brush object */
            EBRUSHOBJ_vInitFromDC(&eboFill, pbrush, pdc);

            /* A rectangle with the null brush is left out, whatever the operation */
            if (!(pbrush->flAttrs & BR_IS_NULL))
                IntPatBlt(
                    pdc,
                    pRects->r.left,
                    pRects->r.top,
                    pRects->r.right,
                    pRects->r.bottom,
                    dwRop,
                    &eboFill);

            /* Cleanup the brush object and unlock the brush */
            EBRUSHOBJ_vCleanup(&eboFill);
            BRUSH_ShareUnlockBrush(pbrush);
        }
        pRects++;
    }

    DC_UnlockDc(pdc);

    return TRUE;
}

BOOL
APIENTRY
NtGdiPatBlt(
    _In_ HDC hdcDest,
    _In_ INT x,
    _In_ INT y,
    _In_ INT cx,
    _In_ INT cy,
    _In_ DWORD dwRop)
{
    BOOL bResult;
    PDC pdc;

    /* Convert the ROP3 to a ROP4 */
    dwRop = MAKEROP4(dwRop & 0xFF0000, dwRop);

    /* Check if the rop uses a source */
    if (WIN32_ROP4_USES_SOURCE(dwRop))
    {
        /* This is not possible */
        return FALSE;
    }

    /* Lock the DC */
    pdc = DC_LockDc(hdcDest);
    if (pdc == NULL)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    /* Check if the DC has no surface (empty mem or info DC) */
    if (pdc->dclevel.pSurface == NULL)
    {
        /* Nothing to do, Windows returns TRUE! */
        DC_UnlockDc(pdc);
        return TRUE;
    }

    /* Update the fill brush, if necessary */
    if (pdc->pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
        DC_vUpdateFillBrush(pdc);

    /* Call the internal function */
    bResult = IntPatBlt(pdc, x, y, cx, cy, dwRop, &pdc->eboFill);

    /* Unlock the DC and return the result */
    DC_UnlockDc(pdc);
    return bResult;
}

BOOL
APIENTRY
NtGdiPolyPatBlt(
    HDC hDC,
    DWORD dwRop,
    IN PPOLYPATBLT pRects,
    IN DWORD cRects,
    IN DWORD Mode)
{
    PPATRECT rb = NULL;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOL Ret;
    ULONG cjRects = 0;

    if (cRects > 0)
    {
        /* The byte count has to fit in a ULONG: IntGdiPolyPatBlt walks cRects entries of the copy */
        if (!NT_SUCCESS(RtlULongMult(cRects, sizeof(PATRECT), &cjRects)))
        {
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }

        rb = ExAllocatePoolWithTag(PagedPool, cjRects, GDITAG_PLGBLT_DATA);
        if (!rb)
        {
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }
        _SEH2_TRY
        {
            ProbeForRead(pRects, cjRects, 1);
            RtlCopyMemory(rb, pRects, cjRects);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
        {
            ExFreePoolWithTag(rb, GDITAG_PLGBLT_DATA);
            SetLastNtError(Status);
            return FALSE;
        }
    }

    Ret = IntGdiPolyPatBlt(hDC, dwRop, rb, cRects, Mode);

    if (cRects > 0)
        ExFreePoolWithTag(rb, GDITAG_PLGBLT_DATA);

    return Ret;
}

static
BOOL
FASTCALL
REGION_LPTODP(
    _In_ PDC pdc,
    _Inout_ PREGION prgnDest,
    _In_ PREGION prgnSrc)
{
    if (IntGdiCombineRgn(prgnDest, prgnSrc, NULL, RGN_COPY) == ERROR)
        return FALSE;

    return REGION_bXformRgn(prgnDest, DC_pmxWorldToDevice(pdc));
}

BOOL
APIENTRY
IntGdiBitBltRgn(
    _In_ PDC pdc,
    _In_ PREGION prgn,
    _In_opt_ BRUSHOBJ *pbo,
    _In_opt_ POINTL *pptlBrush,
    _In_ ROP4 rop4)
{
    PREGION prgnClip;
    XCLIPOBJ xcoClip;
    BOOL bResult;
    NT_ASSERT((pdc != NULL) && (prgn != NULL));

    /* Check if we have a surface */
    if (pdc->dclevel.pSurface == NULL)
    {
        return TRUE;
    }

    /* Create an empty clip region */
    prgnClip = IntSysCreateRectpRgn(0, 0, 0, 0);
    if (prgnClip == NULL)
    {
        return FALSE;
    }

    /* Transform given region into device coordinates */
    if (!REGION_LPTODP(pdc, prgnClip, prgn))
    {
        REGION_Delete(prgnClip);
        return FALSE;
    }

    /* Bring the RAO region up to date: it is stale after a bitmap was selected into the DC */
    if (pdc->fs & DC_DIRTY_RAO)
        CLIPPING_UpdateGCRegion(pdc);

    /* Intersect with the system or RAO region (these are (atm) without DC-origin) */
    if (pdc->prgnRao)
        IntGdiCombineRgn(prgnClip, prgnClip, pdc->prgnRao, RGN_AND);
    else
        IntGdiCombineRgn(prgnClip, prgnClip, pdc->prgnVis, RGN_AND);
    if (pdc->prgnDraw)
        IntGdiCombineRgn(prgnClip, prgnClip, pdc->prgnDraw, RGN_AND);

    /* Now account for the DC-origin */
    if (!REGION_bOffsetRgn(prgnClip, pdc->ptlDCOrig.x, pdc->ptlDCOrig.y))
    {
        REGION_Delete(prgnClip);
        return FALSE;
    }

    if (pdc->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
    {
        RECTL rcrgn;
        REGION_GetRgnBox(prgnClip, &rcrgn);
        IntUpdateBoundsRect(pdc, &rcrgn);
    }

    /* Prepare the DC */
    DC_vPrepareDCsForBlitEx(pdc, &prgnClip->rdh.rcBound, NULL, NULL, DCPREP_EXACT_DEST);

    /* Initialize a clip object */
    IntEngInitClipObj(&xcoClip);
    IntEngUpdateClipRegion(&xcoClip,
                           prgnClip->rdh.nCount,
                           prgnClip->Buffer,
                           &prgnClip->rdh.rcBound);

    /* Call the Eng or Drv function */
    bResult = IntEngBitBlt(&pdc->dclevel.pSurface->SurfObj,
                           NULL,
                           NULL,
                           (CLIPOBJ *)&xcoClip,
                           NULL,
                           &prgnClip->rdh.rcBound,
                           NULL,
                           NULL,
                           pbo,
                           pptlBrush,
                           rop4);

    /* Cleanup */
    DC_vFinishBlit(pdc, NULL);
    REGION_Delete(prgnClip);
    IntEngFreeClipResources(&xcoClip);

    /* Return the result */
    return bResult;
}

BOOL
IntGdiFillRgn(
    _In_ PDC pdc,
    _In_ PREGION prgn,
    _In_opt_ PBRUSH pbrFill)
{
    PREGION prgnClip;
    XCLIPOBJ xcoClip;
    EBRUSHOBJ eboFill;
    BRUSHOBJ *pbo;
    BOOL bRet;
    DWORD rop2Fg;
    MIX mix;
    NT_ASSERT((pdc != NULL) && (prgn != NULL));

    if (pdc->dclevel.pSurface == NULL)
    {
        return TRUE;
    }

    prgnClip = IntSysCreateRectpRgn(0, 0, 0, 0);
    if (prgnClip == NULL)
    {
        return FALSE;
    }

    /* Transform region into device coordinates */
    if (!REGION_LPTODP(pdc, prgnClip, prgn))
    {
        REGION_Delete(prgnClip);
        return FALSE;
    }

    /* Bring the RAO region up to date: it is stale after a bitmap was selected into the DC */
    if (pdc->fs & DC_DIRTY_RAO)
        CLIPPING_UpdateGCRegion(pdc);

    /* Intersect with the system or RAO region (these are (atm) without DC-origin) */
    if (pdc->prgnRao)
        IntGdiCombineRgn(prgnClip, prgnClip, pdc->prgnRao, RGN_AND);
    else
        IntGdiCombineRgn(prgnClip, prgnClip, pdc->prgnVis, RGN_AND);
    if (pdc->prgnDraw)
        IntGdiCombineRgn(prgnClip, prgnClip, pdc->prgnDraw, RGN_AND);

    /* Now account for the DC-origin */
    if (!REGION_bOffsetRgn(prgnClip, pdc->ptlDCOrig.x, pdc->ptlDCOrig.y))
    {
        REGION_Delete(prgnClip);
        return FALSE;
    }

    if (pdc->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
    {
        RECTL rcrgn;
        REGION_GetRgnBox(prgnClip, &rcrgn);
        IntUpdateBoundsRect(pdc, &rcrgn);
    }

    IntEngInitClipObj(&xcoClip);
    IntEngUpdateClipRegion(&xcoClip,
                           prgnClip->rdh.nCount,
                           prgnClip->Buffer,
                           &prgnClip->rdh.rcBound );

    /* Get the FG rop and create a MIX based on the BK mode */
    rop2Fg = FIXUP_ROP2(pdc->pdcattr->jROP2);
    mix = rop2Fg | (pdc->pdcattr->jBkMode == OPAQUE ? rop2Fg : R2_NOP) << 8;

    /* Prepare DC for blit */
    DC_vPrepareDCsForBlitEx(pdc, &prgnClip->rdh.rcBound, NULL, NULL, DCPREP_EXACT_DEST);

    /* Check if we have a fill brush */
    if (pbrFill != NULL)
    {
        /* Initialize the brush object; a hatched or monochrome pattern brush takes the colours and the palette of the DC */
        if (pbrFill->flAttrs & (BR_IS_PEN | BR_IS_OLDSTYLEPEN))
            EBRUSHOBJ_vInitPenFromDC(&eboFill, pbrFill, pdc);
        else
            EBRUSHOBJ_vInitFromDC(&eboFill, pbrFill, pdc);

        /* On a monochrome surface the background colour decides what a solid colour becomes. Use white for that: with the
           colour of the DC the brush could take the wrong one of the two. */
        if ((eboFill.flattrs & BR_IS_SOLID) && (eboFill.ppalSurf->flFlags & PAL_MONOCHROME))
        {
            eboFill.crCurrentBack = RGB(255, 255, 255);
            EBRUSHOBJ_vSetSolidRGBColor(&eboFill, eboFill.ulRGBColor);
        }
        pbo = &eboFill.BrushObject;
    }
    else
    {
        /* Update the fill brush if needed */
        if (pdc->pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
            DC_vUpdateFillBrush(pdc);

        /* Use the DC brush object */
        pbo = &pdc->eboFill.BrushObject;
    }

    /* Call the internal function */
    bRet = IntEngPaint(&pdc->dclevel.pSurface->SurfObj,
                       (CLIPOBJ *)&xcoClip,
                       pbo,
                       &pdc->ptlFillOrigin,
                       mix);

    /* Release what EBRUSHOBJ_vInit referenced (the palettes of the surface and of the DC) */
    if (pbrFill != NULL)
        EBRUSHOBJ_vCleanup(&eboFill);

    DC_vFinishBlit(pdc, NULL);
    REGION_Delete(prgnClip);
    IntEngFreeClipResources(&xcoClip);

    // Fill the region
    return bRet;
}

BOOL
FASTCALL
IntGdiPaintRgn(
    _In_ PDC pdc,
    _In_ PREGION prgn)
{
    return IntGdiFillRgn(pdc, prgn, NULL);
}

BOOL
APIENTRY
NtGdiFillRgn(
    _In_ HDC hdc,
    _In_ HRGN hrgn,
    _In_ HBRUSH hbrush)
{
    PDC pdc;
    PREGION prgn;
    PBRUSH pbrFill;
    BOOL bResult;

    /* Lock the DC */
    pdc = DC_LockDc(hdc);
    if (pdc == NULL)
    {
        ERR("Failed to lock hdc %p\n", hdc);
        return FALSE;
    }

    /* Check if the DC has no surface (empty mem or info DC) */
    if (pdc->dclevel.pSurface == NULL)
    {
        DC_UnlockDc(pdc);
        return TRUE;
    }

    /* Lock the region */
    prgn = REGION_LockRgn(hrgn);
    if (prgn == NULL)
    {
        ERR("Failed to lock hrgn %p\n", hrgn);
        DC_UnlockDc(pdc);
        return FALSE;
    }

    /* Lock the brush */
    pbrFill = BRUSH_ShareLockBrush(hbrush);
    if (pbrFill == NULL)
    {
        ERR("Failed to lock hbrush %p\n", hbrush);
        REGION_UnlockRgn(prgn);
        DC_UnlockDc(pdc);
        return FALSE;
    }

    /* Call the internal function */
    bResult = IntGdiFillRgn(pdc, prgn, pbrFill);

    /* Cleanup locks */
    BRUSH_ShareUnlockBrush(pbrFill);
    REGION_UnlockRgn(prgn);
    DC_UnlockDc(pdc);

    return bResult;
}

BOOL
APIENTRY
NtGdiFrameRgn(
    _In_ HDC hdc,
    _In_ HRGN hrgn,
    _In_ HBRUSH hbrush,
    _In_ INT xWidth,
    _In_ INT yHeight)
{
    HRGN hrgnFrame;
    BOOL bResult;

    hrgnFrame = GreCreateFrameRgn(hrgn, xWidth, yHeight);
    if (hrgnFrame == NULL)
    {
        return FALSE;
    }

    bResult = NtGdiFillRgn(hdc, hrgnFrame, hbrush);

    GreDeleteObject(hrgnFrame);
    return bResult;
}

BOOL
APIENTRY
NtGdiInvertRgn(
    _In_ HDC hdc,
    _In_ HRGN hrgn)
{
    BOOL bResult;
    PDC pdc;
    PREGION prgn;

    /* Lock the DC */
    pdc = DC_LockDc(hdc);
    if (pdc == NULL)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    /* Check if the DC has no surface (empty mem or info DC) */
    if (pdc->dclevel.pSurface == NULL)
    {
        /* Nothing to do, Windows returns TRUE! */
        DC_UnlockDc(pdc);
        return TRUE;
    }

    /* Lock the region */
    prgn = REGION_LockRgn(hrgn);
    if (prgn == NULL)
    {
        DC_UnlockDc(pdc);
        return FALSE;
    }

    /* Call the internal function */
    bResult = IntGdiBitBltRgn(pdc,
                              prgn,
                              NULL, // pbo
                              NULL, // pptlBrush,
                              ROP4_DSTINVERT);

    /* Unlock the region and DC and return the result */
    REGION_UnlockRgn(prgn);
    DC_UnlockDc(pdc);
    return bResult;
}

COLORREF
APIENTRY
NtGdiSetPixel(
    _In_ HDC hdc,
    _In_ INT x,
    _In_ INT y,
    _In_ COLORREF crColor)
{
    PDC pdc;
    ULONG iOldColor, iSolidColor;
    BOOL bResult;
    PEBRUSHOBJ pebo;
    ULONG ulDirty;
    EXLATEOBJ exlo;

    /* Lock the DC */
    pdc = DC_LockDc(hdc);
    if (!pdc)
    {
        return CLR_INVALID;
    }

    /* Check if the DC has no surface (empty mem or info DC) */
    if (pdc->dclevel.pSurface == NULL)
    {
        /* Fail! */
        DC_UnlockDc(pdc);
        return CLR_INVALID;
    }

    /* A pixel outside of the bitmap of a memory DC is not set and the call fails */
    if (pdc->dctype == DCTYPE_MEMORY)
    {
        POINT ptDevice = { x, y };

        IntLPtoDP(pdc, &ptDevice, 1);
        if ((ptDevice.x < 0) || (ptDevice.y < 0) ||
            (ptDevice.x >= pdc->dclevel.pSurface->SurfObj.sizlBitmap.cx) ||
            (ptDevice.y >= pdc->dclevel.pSurface->SurfObj.sizlBitmap.cy))
        {
            DC_UnlockDc(pdc);
            return CLR_INVALID;
        }
    }

    if (pdc->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
    {
       RECTL rcDst;

       RECTL_vSetRect(&rcDst, x, y, x+1, y+1);

       IntLPtoDP(pdc, (LPPOINT)&rcDst, 2);

       rcDst.left   += pdc->ptlDCOrig.x;
       rcDst.top    += pdc->ptlDCOrig.y;
       rcDst.right  += pdc->ptlDCOrig.x;
       rcDst.bottom += pdc->ptlDCOrig.y;

       IntUpdateBoundsRect(pdc, &rcDst);
    }

    /* Translate the color to the target format */
    iSolidColor = TranslateCOLORREFForSetPixel(pdc, crColor);

    /* Use the DC's text brush, which is always a solid brush */
    pebo = &pdc->eboText;

    /* Save the old solid color and set the one for the pixel */
    iOldColor = EBRUSHOBJ_iSetSolidColor(pebo, iSolidColor);

    /* Save dirty flags and reset dirty text brush flag */
    ulDirty = pdc->pdcattr->ulDirty_;
    pdc->pdcattr->ulDirty_ &= ~DIRTY_TEXT;

    /* Call the internal function */
    bResult = IntPatBlt(pdc, x, y, 1, 1, PATCOPY, pebo);

    /* Restore old text brush color and dirty flags */
    EBRUSHOBJ_iSetSolidColor(pebo, iOldColor);
    pdc->pdcattr->ulDirty_ = ulDirty;

    /// FIXME: we shouldn't dereference pSurface while the PDEV is not locked!
    /* Initialize an XLATEOBJ from the target surface to RGB without using BkColor */
    EXLATEOBJ_vInitialize(&exlo,
                          pdc->dclevel.pSurface->ppal,
                          &gpalRGB,
                          CLR_INVALID,
                          CLR_INVALID,
                          CLR_INVALID);

    /* Translate the color back to RGB */
    crColor = XLATEOBJ_iXlate(&exlo.xlo, iSolidColor);

    /* Cleanup and return the target format color */
    EXLATEOBJ_vCleanup(&exlo);

    /* Unlock the DC */
    DC_UnlockDc(pdc);

    /* Return the new RGB color or CLR_INVALID (-1) on failure */
    return bResult ? crColor : CLR_INVALID;
}

COLORREF
APIENTRY
NtGdiGetPixel(
    _In_ HDC hdc,
    _In_ INT x,
    _In_ INT y)
{
    PDC pdc;
    ULONG ulRGBColor = CLR_INVALID;
    POINTL ptlSrc;
    RECT rcDest;
    PSURFACE psurfSrc, psurfDest;

    /* Lock the DC */
    pdc = DC_LockDc(hdc);
    if (!pdc)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return CLR_INVALID;
    }

    /* Check if the DC has no surface (empty mem or info DC) */
    if (pdc->dclevel.pSurface == NULL)
    {
        /* Fail! (the DC was not prepared) */
        DC_UnlockDc(pdc);
        return CLR_INVALID;
    }

    /* Get the logical coordinates */
    ptlSrc.x = x;
    ptlSrc.y = y;

    /* Translate coordinates to device coordinates */
    IntLPtoDP(pdc, &ptlSrc, 1);
    ptlSrc.x += pdc->ptlDCOrig.x;
    ptlSrc.y += pdc->ptlDCOrig.y;

    rcDest.left = ptlSrc.x;
    rcDest.top = ptlSrc.y;
    rcDest.right = ptlSrc.x + 1;
    rcDest.bottom = ptlSrc.y + 1;

    /* Prepare DC for blit */
    DC_vPrepareDCsForBlitEx(pdc, &rcDest, NULL, NULL, DCPREP_READ_ONLY);

    /* A DC of a desktop without the input: nothing is read, CLR_INVALID as on Windows */
    if (DC_IS_BLIND(pdc))
        goto leave;

    /* Check if the pixel is outside the surface */
    psurfSrc = pdc->dclevel.pSurface;
    if ((ptlSrc.x >= psurfSrc->SurfObj.sizlBitmap.cx) ||
        (ptlSrc.y >= psurfSrc->SurfObj.sizlBitmap.cy) ||
        (ptlSrc.x < 0) ||
        (ptlSrc.y < 0))
    {
        /* Fail! */
        goto leave;
    }

    /* Allocate a surface */
    psurfDest = SURFACE_AllocSurface(STYPE_BITMAP,
                                     1,
                                     1,
                                     BMF_32BPP,
                                     0,
                                     0,
                                     0,
                                     &ulRGBColor);
    if (psurfDest)
    {
        RECTL rclDest = {0, 0, 1, 1};
        EXLATEOBJ exlo;

        /* Translate from the source palette to RGB color without BkColor */
        EXLATEOBJ_vInitialize(&exlo,
                              psurfSrc->ppal,
                              &gpalRGB,
                              CLR_INVALID,
                              CLR_INVALID,
                              CLR_INVALID);

        /* Call the copy bits function */
        EngCopyBits(&psurfDest->SurfObj,
                    &psurfSrc->SurfObj,
                    NULL,
                    &exlo.xlo,
                    &rclDest,
                    &ptlSrc);

        /* Cleanup the XLATEOBJ */
        EXLATEOBJ_vCleanup(&exlo);

        /* Delete the surface */
        GDIOBJ_vDeleteObject(&psurfDest->BaseObject);

        /* The top byte is zero */
        ulRGBColor &= 0x00FFFFFF;
    }

leave:

    /* Unlock the DC */
    DC_vFinishBlit(pdc, NULL);
    DC_UnlockDc(pdc);

    /* Return the new RGB color or -1 on failure */
    return ulRGBColor;
}

