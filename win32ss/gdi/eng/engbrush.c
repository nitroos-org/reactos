/*
 * COPYRIGHT:         See COPYING in the top level directory
 * PROJECT:           ReactOS kernel
 * PURPOSE:           GDI Driver Brush Functions
 * FILE:              win32ss/gdi/eng/engbrush.c
 * PROGRAMER:         Jason Filby
 *                    Timo Kreuzer
 */

#include <win32k.h>

DBG_DEFAULT_CHANNEL(EngBrush);

static const ULONG gaulHatchBrushes[HS_DDI_MAX][8] =
{
    {0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0xFF, 0xFF, 0xFF}, /* HS_HORIZONTAL */
    {0xF7, 0xF7, 0xF7, 0xF7, 0xF7, 0xF7, 0xF7, 0xF7}, /* HS_VERTICAL   */
    {0xFE, 0xFD, 0xFB, 0xF7, 0xEF, 0xDF, 0xBF, 0x7F}, /* HS_FDIAGONAL  */
    {0x7F, 0xBF, 0xDF, 0xEF, 0xF7, 0xFB, 0xFD, 0xFE}, /* HS_BDIAGONAL  */
    {0xF7, 0xF7, 0xF7, 0xF7, 0x00, 0xF7, 0xF7, 0xF7}, /* HS_CROSS      */
    {0x7E, 0xBD, 0xDB, 0xE7, 0xE7, 0xDB, 0xBD, 0x7E}  /* HS_DIAGCROSS  */
};

HSURF gahsurfHatch[HS_DDI_MAX];

/** Internal functions ********************************************************/

CODE_SEG("INIT")
NTSTATUS
NTAPI
InitBrushImpl(VOID)
{
    ULONG i;
    SIZEL sizl = {8, 8};

    /* Loop all hatch styles */
    for (i = 0; i < HS_DDI_MAX; i++)
    {
        /* Create a default hatch bitmap */
        gahsurfHatch[i] = (HSURF)EngCreateBitmap(sizl,
                                                 0,
                                                 BMF_1BPP,
                                                 0,
                                                 (PVOID)gaulHatchBrushes[i]);
    }

    return STATUS_SUCCESS;
}

/* The RGB colour of a COLORREF: PALETTEINDEX is an entry of the palette of the DC, whatever else is in the high byte, and
   DIBINDEX is an entry of the palette of the surface, black when it has none */
COLORREF
FASTCALL
EBRUSHOBJ_crTranslateColor(EBRUSHOBJ *pebo, COLORREF crColor)
{
    PPALETTE ppal;
    ULONG index;

    /* CLR_INVALID and CLR_NONE are indices too, which no palette has: the color is that of the first entry */
    if (crColor & 0x01000000)
    {
        ppal = pebo->ppalDC;
        index = crColor & 0xFFFF;
    }
    else if ((crColor & 0xFFFF0000) == 0x10FF0000)
    {
        ppal = pebo->ppalSurf;
        index = crColor & 0xFF;
        if (!(ppal->flFlags & PAL_INDEXED))
            return RGB(0, 0, 0);
    }
    else
    {
        return crColor & 0xFFFFFF;
    }

    if (index >= ppal->NumColors)
        index = 0;
    return PALETTE_ulGetRGBColorFromIndex(ppal, index);
}

/* The colour a brush or pen was made with */
static
COLORREF
EBRUSHOBJ_crGetBrushColor(EBRUSHOBJ *pebo, PBRUSH pbrush)
{
    return EBRUSHOBJ_crTranslateColor(pebo, pbrush->BrushAttr.lbColor);
}

/* The colour of the lines of a hatched brush or pen */
static
COLORREF
EBRUSHOBJ_crGetHatchColor(EBRUSHOBJ *pebo, PBRUSH pbrush)
{
    /* On a surface of 1 bpp the lines of a hatch have the colour that the background has not. Only a hatch in the very colour
       of the background is plain */
    if (pebo->psurfTrg->SurfObj.iBitmapFormat == BMF_1BPP)
    {
        ULONG iIndex = PALETTE_ulGetNearestPaletteIndex(pebo->ppalSurf, pebo->crCurrentBack);

        if (pbrush->BrushAttr.lbColor != pebo->crCurrentBack)
            iIndex ^= 1;
        return PALETTE_ulGetRGBColorFromIndex(pebo->ppalSurf, iIndex);
    }

    return EBRUSHOBJ_crGetBrushColor(pebo, pbrush);
}

/* Whether the pattern of a brush has a colour table. A pattern of more than 8 bpp has none */
static
BOOL
EBRUSHOBJ_bHasColorIndices(PBRUSH pbrush)
{
    PSURFACE psurfPattern = SURFACE_ShareLockSurface(pbrush->hbmPattern);
    BOOL bResult;

    if (psurfPattern == NULL)
        return FALSE;

    bResult = (psurfPattern->ppal->NumColors != 0);
    SURFACE_ShareUnlockSurface(psurfPattern);
    return bResult;
}

VOID
NTAPI
EBRUSHOBJ_vInit(EBRUSHOBJ *pebo,
    PBRUSH pbrush,
    PSURFACE psurf,
    COLORREF crBackgroundClr,
    COLORREF crForegroundClr,
    PPALETTE ppalDC)
{
    ASSERT(pebo);
    ASSERT(pbrush);

    pebo->BrushObject.flColorType = 0;
    pebo->BrushObject.pvRbrush = NULL;
    pebo->pbrush = pbrush;
    pebo->pengbrush = NULL;
    pebo->flattrs = pbrush->flAttrs;
    pebo->psoMask = NULL;

    /* Initialize 1 bpp fore and back colors */
    pebo->crCurrentBack = crBackgroundClr;
    pebo->crCurrentText = crForegroundClr;

    pebo->psurfTrg = psurf;
    /* We are initializing for a new memory DC */
    if(!pebo->psurfTrg)
        pebo->psurfTrg = psurfDefaultBitmap;
    ASSERT(pebo->psurfTrg);
    ASSERT(pebo->psurfTrg->ppal);

    /* Initialize palettes */
    pebo->ppalSurf = pebo->psurfTrg->ppal;
    GDIOBJ_vReferenceObjectByPointer(&pebo->ppalSurf->BaseObject);
    pebo->ppalDC = ppalDC;
    if(!pebo->ppalDC)
        pebo->ppalDC = gppalDefault;
    GDIOBJ_vReferenceObjectByPointer(&pebo->ppalDC->BaseObject);
    pebo->ppalDIB = NULL;

    if (pbrush->flAttrs & BR_IS_NULL)
    {
        /* NULL brushes don't need a color */
        pebo->BrushObject.iSolidColor = 0;
    }
    else if (pbrush->flAttrs & BR_IS_SOLID)
    {
        /* Set the RGB color */
        EBRUSHOBJ_vSetSolidRGBColor(pebo, EBRUSHOBJ_crGetBrushColor(pebo, pbrush));
    }
    else
    {
        /* This is a pattern brush that needs realization */
        pebo->BrushObject.iSolidColor = 0xFFFFFFFF;

        /* A monochrome pattern has the text colour of the DC, which can be an index too. On a surface of 1 bpp an index
           is dark, whatever its entry holds */
        if ((crForegroundClr & 0x01000000) && (pebo->psurfTrg->SurfObj.iBitmapFormat == BMF_1BPP))
            pebo->crCurrentText = RGB(0, 0, 0);
        else
            pebo->crCurrentText = EBRUSHOBJ_crTranslateColor(pebo, crForegroundClr);

        /* The background is in the set bits of a monochrome pattern and in the gaps of a hatch */
        if ((pbrush->flAttrs & BR_IS_HATCH) || (pebo->psurfTrg->SurfObj.iBitmapFormat != BMF_1BPP))
            pebo->crCurrentBack = EBRUSHOBJ_crTranslateColor(pebo, crBackgroundClr);

        /* Use foreground color of hatch brushes */
        if (pbrush->flAttrs & BR_IS_HATCH)
            pebo->crCurrentText = EBRUSHOBJ_crGetHatchColor(pebo, pbrush);

        /* On a surface of 1 bpp a pattern of palette indices is plain, in the darker of the two colours, unless text and
           background of the DC are the same COLORREF: PALETTERGB(0, 0, 0) and RGB(0, 0, 0) are not. It is plain
           for PALETTEINDEX and DIBINDEX colours */
        if ((pbrush->flAttrs & BR_IS_DIBPALCOLORS) &&
            ((crForegroundClr != crBackgroundClr) || (crForegroundClr & 0x11000000)) &&
            (pebo->psurfTrg->SurfObj.iBitmapFormat == BMF_1BPP) &&
            EBRUSHOBJ_bHasColorIndices(pbrush))
        {
            pebo->BrushObject.iSolidColor = PALETTE_ulGetNearestPaletteIndex(pebo->ppalSurf, RGB(0, 0, 0));
        }
    }
}

VOID
NTAPI
EBRUSHOBJ_vInitFromDC(EBRUSHOBJ *pebo,
    PBRUSH pbrush, PDC pdc)
{
    EBRUSHOBJ_vInit(pebo, pbrush, pdc->dclevel.pSurface,
        pdc->pdcattr->crBackgroundClr, pdc->pdcattr->crForegroundClr,
        pdc->dclevel.ppal);
}

/* The brush of a geometric pen: the hatch or the pattern the pen was made with, else its colour */
VOID
NTAPI
EBRUSHOBJ_vInitPenFromDC(EBRUSHOBJ *pebo,
    PBRUSH pbrPen, PDC pdc)
{
    EBRUSHOBJ_vInitFromDC(pebo, pbrPen, pdc);

    if ((pbrPen->iBrushStyle == BS_HATCHED) && (pbrPen->iHatch < HS_DDI_MAX))
    {
        pebo->flattrs = (pbrPen->flAttrs & ~BR_IS_SOLID) | BR_IS_HATCH;
        pebo->BrushObject.iSolidColor = 0xFFFFFFFF;
        pebo->crCurrentBack = EBRUSHOBJ_crTranslateColor(pebo, pebo->crCurrentBack);
        pebo->crCurrentText = EBRUSHOBJ_crGetHatchColor(pebo, pbrPen);
    }
    else if (pbrPen->hbmPattern != NULL)
    {
        pebo->flattrs = (pbrPen->flAttrs & ~BR_IS_SOLID) | BR_IS_BITMAP;
        pebo->BrushObject.iSolidColor = 0xFFFFFFFF;
    }
}

VOID
FASTCALL
EBRUSHOBJ_vSetSolidRGBColor(EBRUSHOBJ *pebo, COLORREF crColor)
{
    ULONG iSolidColor;
    EXLATEOBJ exlo;

    /* Never use with non-solid brushes */
    ASSERT(pebo->flattrs & BR_IS_SOLID);

    /* Set the RGB color */
    crColor &= 0xFFFFFF;
    pebo->crRealize = crColor;
    pebo->ulRGBColor = crColor;

    /* Special handling for mono-surfaces */
    if (pebo->ppalSurf->flFlags & PAL_MONOCHROME)
    {
        /* Determine the indices for back and fore color */
        ULONG iBackIndex =
            PALETTE_ulGetNearestPaletteIndex(pebo->ppalSurf, pebo->crCurrentBack);
        ULONG iForeIndex = iBackIndex ^ 1;

        /* Get the translated back color */
        ULONG rgbBack = PALETTE_ulGetRGBColorFromIndex(pebo->ppalSurf, iBackIndex);

        /* Match the pen color against RGB and translated background color */
        if ((crColor == rgbBack) || (crColor == pebo->crCurrentBack))
                pebo->BrushObject.iSolidColor = iBackIndex;
        else
            pebo->BrushObject.iSolidColor = iForeIndex;

        pebo->flattrs |= BR_NEED_BK_CLR;
    }
    else
    {
        /* Initialize an XLATEOBJ RGB -> surface */
        EXLATEOBJ_vInitialize(&exlo,
                              &gpalRGB,
                              pebo->ppalSurf,
                              pebo->crCurrentBack,
                              0,
                              0);

        /* Translate the brush color to the target format */
        iSolidColor = XLATEOBJ_iXlate(&exlo.xlo, crColor);
        pebo->BrushObject.iSolidColor = iSolidColor;

        /* Clean up the XLATEOBJ */
        EXLATEOBJ_vCleanup(&exlo);
    }
}

VOID
NTAPI
EBRUSHOBJ_vCleanup(EBRUSHOBJ *pebo)
{
    /* Check if there's a GDI realisation */
    if (pebo->pengbrush)
    {
        /* Unlock the bitmap again */
        SURFACE_ShareUnlockSurface(pebo->pengbrush);
        pebo->pengbrush = NULL;
    }

    /* Check if there's a driver's realisation */
    if (pebo->BrushObject.pvRbrush)
    {
        /* Free allocated driver memory */
        EngFreeMem(pebo->BrushObject.pvRbrush);
        pebo->BrushObject.pvRbrush = NULL;
    }

    if (pebo->psoMask != NULL)
    {
        SURFACE_ShareUnlockSurface(pebo->psoMask);
        pebo->psoMask = NULL;
    }

    /* Dereference the palettes (and forget them: a DC cleans its brushes again later) */
    if (pebo->ppalSurf)
    {
        PALETTE_ShareUnlockPalette(pebo->ppalSurf);
        pebo->ppalSurf = NULL;
    }
    if (pebo->ppalDC)
    {
        PALETTE_ShareUnlockPalette(pebo->ppalDC);
        pebo->ppalDC = NULL;
    }
    if (pebo->ppalDIB)
    {
        PALETTE_ShareUnlockPalette(pebo->ppalDIB);
        pebo->ppalDIB = NULL;
    }
}

VOID
NTAPI
EBRUSHOBJ_vUpdateFromDC(
    EBRUSHOBJ *pebo,
    PBRUSH pbrush,
    PDC pdc)
{
    /* Cleanup the brush */
    EBRUSHOBJ_vCleanup(pebo);

    /* Reinitialize */
    EBRUSHOBJ_vInitFromDC(pebo, pbrush, pdc);
}

#if DBG
INT
FASTCALL
EngDbgArmBrushRealizeFailure(
    _In_reads_bytes_opt_(cjIn) PVOID pvIn,
    _In_ INT cjIn)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    LONG lArm;
    INT iRet;

    if (!pti || !pvIn || cjIn != sizeof(LONG))
        return -1;

    _SEH2_TRY
    {
        ProbeForRead(pvIn, sizeof(LONG), 1);
        lArm = *(LONG *)pvIn;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return -1);
    }
    _SEH2_END;

    /* Returns 2 when a failure was injected since the previous arming, else 1 */
    iRet = pti->bDbgBrushFailFired ? 2 : 1;
    pti->bDbgBrushFailFired = FALSE;
    pti->bDbgBrushFailArmed = (lArm >= 0);
    return iRet;
}

static
BOOL
EngDbgFailBrushRealize(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    if (!pti || !pti->bDbgBrushFailArmed)
        return FALSE;

    /* One failure per arming */
    pti->bDbgBrushFailArmed = FALSE;
    pti->bDbgBrushFailFired = TRUE;
    ERR("Injected brush realization failure\n");
    return TRUE;
}
#endif

/**
 * This function is not exported, because it makes no sense for
 * The driver to punt back to this function */
BOOL
APIENTRY
EngRealizeBrush(
    BRUSHOBJ *pbo,
    SURFOBJ  *psoDst,
    SURFOBJ  *psoPattern,
    SURFOBJ  *psoMask,
    XLATEOBJ *pxlo,
    ULONG    iHatch)
{
    EBRUSHOBJ *pebo;
    HBITMAP hbmpRealize;
    SURFOBJ *psoRealize;
    PSURFACE psurfRealize;
    POINTL ptlSrc = {0, 0};
    RECTL rclDest;
    ULONG lWidth;

#if DBG
    if (EngDbgFailBrushRealize())
        return FALSE;
#endif

    /* Calculate width in bytes of the realized brush */
    lWidth = WIDTH_BYTES_ALIGN32(psoPattern->sizlBitmap.cx,
                                  BitsPerFormat(psoDst->iBitmapFormat));

    /* Allocate a bitmap */
    hbmpRealize = EngCreateBitmap(psoPattern->sizlBitmap,
                                  lWidth,
                                  psoDst->iBitmapFormat,
                                  BMF_NOZEROINIT,
                                  NULL);
    if (!hbmpRealize)
    {
        return FALSE;
    }

    /* Lock the bitmap */
    psurfRealize = SURFACE_ShareLockEngSurface(hbmpRealize);

    /* Already delete the pattern bitmap (will be kept until dereferenced) */
    EngDeleteSurface((HSURF)hbmpRealize);

    if (!psurfRealize)
    {
        return FALSE;
    }

    /* Copy the bits to the new format bitmap */
    rclDest.left = rclDest.top = 0;
    rclDest.right = psoPattern->sizlBitmap.cx;
    rclDest.bottom = psoPattern->sizlBitmap.cy;
    psoRealize = &psurfRealize->SurfObj;
    EngCopyBits(psoRealize, psoPattern, NULL, pxlo, &rclDest, &ptlSrc);


    pebo = CONTAINING_RECORD(pbo, EBRUSHOBJ, BrushObject);
    pebo->pengbrush = (PVOID)psurfRealize;

    return TRUE;
}

static
PPALETTE
FixupDIBBrushPalette(
    _In_ PPALETTE ppalDIB,
    _In_ PPALETTE ppalDC)
{
    PPALETTE ppalNew;
    ULONG i, iPalIndex, crColor;

    /* A palette without entries has no color for any index */
    if (ppalDC->NumColors == 0)
        return NULL;

    /* Allocate a new palette. It is the colour table of a DIB: a pattern of 1 bpp has these two colours, not the text
       and background colour of the DC */
    ppalNew = PALETTE_AllocPalette(PAL_INDEXED | PAL_DIBSECTION,
                                   ppalDIB->NumColors,
                                   NULL,
                                   0,
                                   0,
                                   0);
    if (ppalNew == NULL)
    {
        ERR("Failed to allcate palette for brush\n");
        return NULL;
    }

    /* Loop all colors */
    for (i = 0; i < ppalDIB->NumColors; i++)
    {
        /* Get the RGB color, which is the index into the DC palette */
        iPalIndex = PALETTE_ulGetRGBColorFromIndex(ppalDIB, i);

        /* Roll over when index is too big */
        iPalIndex %= ppalDC->NumColors;

        /* Set the indexed DC color as the new color */
        crColor = PALETTE_ulGetRGBColorFromIndex(ppalDC, iPalIndex);
        PALETTE_vSetRGBColorForIndex(ppalNew, i, crColor);
    }

    /* Return the new palette */
    return ppalNew;
}

BOOL
NTAPI
EBRUSHOBJ_bRealizeBrush(EBRUSHOBJ *pebo, BOOL bCallDriver)
{
    BOOL bResult;
    PFN_DrvRealizeBrush pfnRealizeBrush = NULL;
    PSURFACE psurfPattern;
    SURFOBJ *psoMask;
    PPDEVOBJ ppdev;
    EXLATEOBJ exlo;
    PPALETTE ppalPattern;
    PBRUSH pbr = pebo->pbrush;
    HBITMAP hbmPattern;
    ULONG iHatch, i;

    /* All EBRUSHOBJs have a surface, see EBRUSHOBJ_vInit */
    ASSERT(pebo->psurfTrg);

    ppdev = (PPDEVOBJ)pebo->psurfTrg->SurfObj.hdev;
    if (!ppdev)
        ppdev = gpmdev->ppdevGlobal;

    if (bCallDriver)
    {
        /* Get the Drv function */
        pfnRealizeBrush = ppdev->DriverFunctions.RealizeBrush;
        if (pfnRealizeBrush == NULL)
        {
            ERR("No DrvRealizeBrush. Cannot realize brush\n");
            return FALSE;
        }

        /* Get the mask */
        psoMask = EBRUSHOBJ_psoMask(pebo);
    }
    else
    {
        /* Use the Eng function */
        pfnRealizeBrush = EngRealizeBrush;

        /* We don't handle the mask bitmap here. We do this only on demand */
        psoMask = NULL;
    }

    /* Check if this is a hatch brush */
    if (pebo->flattrs & BR_IS_HATCH)
    {
        /* Get the hatch brush pattern from the PDEV */
        hbmPattern = (HBITMAP)ppdev->ahsurf[pbr->iHatch];
        iHatch = pbr->iHatch;
    }
    else
    {
        /* Use the brushes pattern */
        hbmPattern = pbr->hbmPattern;
        iHatch = -1;
    }

    /* The bitmap of a brush belongs to the process, which can have deleted it by its handle; the hatch bitmaps are made by
       the Eng calls */
    psurfPattern = (iHatch == (ULONG)-1) ? SURFACE_ShareLockSurface(hbmPattern) : SURFACE_ShareLockEngSurface(hbmPattern);
    if (psurfPattern == NULL)
    {
        ERR("The pattern bitmap %p is gone\n", hbmPattern);
        return FALSE;
    }
    ASSERT(psurfPattern->ppal);

    /* DIB brushes with DIB_PAL_COLORS usage need a new palette. A pattern of more than 8 bpp has
       no colour indices to translate (its palette has no entries): use it as it is. */
    if ((pbr->flAttrs & BR_IS_DIBPALCOLORS) && (psurfPattern->ppal->NumColors != 0))
    {
        /* Create a palette with the colors from the DC */
        ppalPattern = FixupDIBBrushPalette(psurfPattern->ppal, pebo->ppalDC);
        if (ppalPattern == NULL)
        {
            ERR("FixupDIBBrushPalette() failed.\n");
            /* Drop the lock taken above, or the pattern bitmap is never freed */
            SURFACE_ShareUnlockSurface(psurfPattern);
            return FALSE;
        }

        pebo->ppalDIB = ppalPattern;
    }
    else
    {
        /* The palette is already as it should be */
        ppalPattern = psurfPattern->ppal;
    }

    /* Initialize XLATEOBJ for the brush */
    if ((pebo->ppalDIB != NULL) && (pebo->psurfTrg->SurfObj.iBitmapFormat == BMF_1BPP))
    {
        /* On a surface of 1 bpp each palette index has the nearest colour, in a DIB and in a monochrome bitmap. The
           translation to a monochrome palette would compare with the background instead */
        EXLATEOBJ_vInitialize(&exlo, ppalPattern, NULL, 0, 0, 0);
        for (i = 0; i < exlo.xlo.cEntries; i++)
            exlo.xlo.pulXlate[i] = PALETTE_ulGetNearestPaletteIndex(pebo->psurfTrg->ppal, exlo.xlo.pulXlate[i]);
    }
    else
    {
        EXLATEOBJ_vInitialize(&exlo,
                              ppalPattern,
                              pebo->psurfTrg->ppal,
                              0,
                              pebo->crCurrentBack,
                              pebo->crCurrentText);
    }

    /* Create the realization */
    bResult = pfnRealizeBrush(&pebo->BrushObject,
                              &pebo->psurfTrg->SurfObj,
                              &psurfPattern->SurfObj,
                              psoMask,
                              &exlo.xlo,
                              iHatch);

    /* Cleanup the XLATEOBJ */
    EXLATEOBJ_vCleanup(&exlo);

    /* Unlock surface */
    SURFACE_ShareUnlockSurface(psurfPattern);

    return bResult;
}

PVOID
NTAPI
EBRUSHOBJ_pvGetEngBrush(EBRUSHOBJ *pebo)
{
    BOOL bResult;

    if (!pebo->pengbrush)
    {
        bResult = EBRUSHOBJ_bRealizeBrush(pebo, FALSE);
        if (!bResult)
        {
            if (pebo->pengbrush)
                EngDeleteSurface(pebo->pengbrush);
            pebo->pengbrush = NULL;
        }
    }

    return pebo->pengbrush;
}

SURFOBJ*
NTAPI
EBRUSHOBJ_psoPattern(EBRUSHOBJ *pebo)
{
    PSURFACE psurfPattern;

    psurfPattern = EBRUSHOBJ_pvGetEngBrush(pebo);

    return psurfPattern ? &psurfPattern->SurfObj : NULL;
}

SURFOBJ*
NTAPI
EBRUSHOBJ_psoMask(EBRUSHOBJ *pebo)
{
    HBITMAP hbmMask;
    PSURFACE psurfMask;
    PPDEVOBJ ppdev;

    /* Check if we don't have a mask yet */
    if (pebo->psoMask == NULL)
    {
        /* Check if this is a hatch brush */
        if (pebo->flattrs & BR_IS_HATCH)
        {
            /* Get the PDEV */
            ppdev = (PPDEVOBJ)pebo->psurfTrg->SurfObj.hdev;
            if (!ppdev)
                ppdev = gpmdev->ppdevGlobal;

            /* Use the hatch bitmap as the mask */
            hbmMask = (HBITMAP)ppdev->ahsurf[pebo->pbrush->iHatch];
            psurfMask = SURFACE_ShareLockEngSurface(hbmMask);
            if (psurfMask == NULL)
            {
                ERR("Failed to lock hatch brush for PDEV %p, iHatch %lu\n",
                    ppdev, pebo->pbrush->iHatch);
                return NULL;
            }

            NT_ASSERT(psurfMask->SurfObj.iBitmapFormat == BMF_1BPP);
            pebo->psoMask = &psurfMask->SurfObj;
        }
    }

    return pebo->psoMask;
}

/** Exported DDI functions ****************************************************/

/*
 * @implemented
 */
PVOID APIENTRY
BRUSHOBJ_pvAllocRbrush(
    IN BRUSHOBJ *pbo,
    IN ULONG cj)
{
    pbo->pvRbrush = EngAllocMem(0, cj, GDITAG_RBRUSH);
    return pbo->pvRbrush;
}

/*
 * @implemented
 */
PVOID APIENTRY
BRUSHOBJ_pvGetRbrush(
    IN BRUSHOBJ *pbo)
{
    EBRUSHOBJ *pebo = CONTAINING_RECORD(pbo, EBRUSHOBJ, BrushObject);
    BOOL bResult;

    if (!pbo->pvRbrush)
    {
        bResult = EBRUSHOBJ_bRealizeBrush(pebo, TRUE);
        if (!bResult)
        {
            if (pbo->pvRbrush)
            {
                EngFreeMem(pbo->pvRbrush);
                pbo->pvRbrush = NULL;
            }
        }
    }

    return pbo->pvRbrush;
}

/*
 * @implemented
 */
ULONG APIENTRY
BRUSHOBJ_ulGetBrushColor(
    IN BRUSHOBJ *pbo)
{
    EBRUSHOBJ *pebo = CONTAINING_RECORD(pbo, EBRUSHOBJ, BrushObject);
    return pebo->ulRGBColor;
}

/* EOF */
