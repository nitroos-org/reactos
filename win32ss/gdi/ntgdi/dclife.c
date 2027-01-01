/*
 * COPYRIGHT:         See COPYING in the top level directory
 * PROJECT:           ReactOS kernel
 * PURPOSE:           Functions for creation and destruction of DCs
 * FILE:              win32ss/gdi/ntgdi/dclife.c
 * PROGRAMER:         Timo Kreuzer (timo.kreuzer@rectos.org)
 */

#include <win32k.h>

#define NDEBUG
#include <debug.h>

// FIXME: Windows uses 0x0012009f

PSURFACE psurfDefaultBitmap = NULL;
PBRUSH pbrDefaultBrush = NULL;

const MATRIX gmxWorldToDeviceDefault =
{
    FLOATOBJ_16, FLOATOBJ_0,
    FLOATOBJ_0, FLOATOBJ_16,
    FLOATOBJ_0, FLOATOBJ_0,
    0, 0, 0x4b
};

const MATRIX gmxDeviceToWorldDefault =
{
    FLOATOBJ_1_16, FLOATOBJ_0,
    FLOATOBJ_0, FLOATOBJ_1_16,
    FLOATOBJ_0, FLOATOBJ_0,
    0, 0, 0x53
};

const MATRIX gmxWorldToPageDefault =
{
    FLOATOBJ_1, FLOATOBJ_0,
    FLOATOBJ_0, FLOATOBJ_1,
    FLOATOBJ_0, FLOATOBJ_0,
    0, 0, 0x63
};

static const gxf_long gxfMiterLimitDefault = { 10.0f };

// HACK!! Fix XFORMOBJ then use 1:16 / 16:1
#define gmxWorldToDeviceDefault gmxWorldToPageDefault
#define gmxDeviceToWorldDefault gmxWorldToPageDefault

/** Internal functions ********************************************************/

CODE_SEG("INIT")
NTSTATUS
NTAPI
InitDcImpl(VOID)
{
    psurfDefaultBitmap = SURFACE_ShareLockSurface(StockObjects[DEFAULT_BITMAP]);
    if (!psurfDefaultBitmap)
        return STATUS_UNSUCCESSFUL;

    pbrDefaultBrush = BRUSH_ShareLockBrush(StockObjects[BLACK_BRUSH]);
    if (!pbrDefaultBrush)
        return STATUS_UNSUCCESSFUL;

    return STATUS_SUCCESS;
}


PDC
NTAPI
DC_AllocDcWithHandle(GDILOOBJTYPE eDcObjType)
{
    PDC pdc;

    NT_ASSERT((eDcObjType == GDILoObjType_LO_DC_TYPE) ||
              (eDcObjType == GDILoObjType_LO_ALTDC_TYPE));

    /* Allocate the object */
    pdc = (PDC)GDIOBJ_AllocateObject(GDIObjType_DC_TYPE,
                                     sizeof(DC),
                                     BASEFLAG_LOOKASIDE);
    if (!pdc)
    {
        DPRINT1("Could not allocate a DC.\n");
        return NULL;
    }

    /* Set the actual DC type */
    pdc->BaseObject.hHmgr = UlongToHandle(eDcObjType);

    pdc->pdcattr = &pdc->dcattr;

    /* Insert the object */
    if (!GDIOBJ_hInsertObject(&pdc->BaseObject, GDI_OBJ_HMGR_POWNED))
    {
        DPRINT1("Could not insert DC into handle table.\n");
        GDIOBJ_vFreeObject(&pdc->BaseObject);
        return NULL;
    }

    return pdc;
}


void
DC_InitHack(PDC pdc)
{
    if (defaultDCstate == NULL)
    {
        defaultDCstate = ExAllocatePoolWithTag(PagedPool, sizeof(DC), TAG_DC);
        ASSERT(defaultDCstate);
        RtlZeroMemory(defaultDCstate, sizeof(DC));
        defaultDCstate->pdcattr = &defaultDCstate->dcattr;
        DC_vCopyState(pdc, defaultDCstate, TRUE);
    }

    if (prgnDefault == NULL)
    {
        prgnDefault = IntSysCreateRectpRgn(0, 0, 0, 0);
    }

    TextIntRealizeFont(pdc->pdcattr->hlfntNew,NULL);
    pdc->pdcattr->iCS_CP = ftGdiGetTextCharsetInfo(pdc,NULL,0);

    /* This should never fail */
    ASSERT(pdc->dclevel.ppal);
}

VOID
NTAPI
DC_vInitDc(
    PDC pdc,
    DCTYPE dctype,
    PPDEVOBJ ppdev)
{
    /* Setup some basic fields */
    pdc->dctype = dctype;
    pdc->ppdev = ppdev;
    pdc->dhpdev = ppdev->dhpdev;
    pdc->hsem = ppdev->hsemDevLock;
    pdc->flGraphicsCaps = ppdev->devinfo.flGraphicsCaps;
    pdc->flGraphicsCaps2 = ppdev->devinfo.flGraphicsCaps2;
    pdc->fs = DC_DIRTY_RAO;

    /* Setup dc attribute */
    pdc->pdcattr = &pdc->dcattr;
    pdc->dcattr.pvLDC = NULL;
    pdc->dcattr.ulDirty_ = DIRTY_DEFAULT;
    if (ppdev == gpmdev->ppdevGlobal)
        pdc->dcattr.ulDirty_ |= DC_PRIMARY_DISPLAY;

    /* Setup the DC size */
    if (dctype == DCTYPE_MEMORY)
    {
        /* Memory DCs have a 1 x 1 bitmap by default */
        pdc->dclevel.sizl.cx = 1;
        pdc->dclevel.sizl.cy = 1;
    }
    else
    {
        /* Other DC's are as big as the related PDEV */
	    pdc->dclevel.sizl.cx = ppdev->gdiinfo.ulHorzRes;
	    pdc->dclevel.sizl.cy = ppdev->gdiinfo.ulVertRes;
    }

    /* Setup Window rect based on DC size */
    pdc->erclWindow.left = 0;
    pdc->erclWindow.top = 0;
    pdc->erclWindow.right = pdc->dclevel.sizl.cx;
    pdc->erclWindow.bottom = pdc->dclevel.sizl.cy;

    if (dctype == DCTYPE_DIRECT)
    {
        /* Direct DCs get the surface from the PDEV */
        pdc->dclevel.pSurface = PDEVOBJ_pSurface(ppdev);

        pdc->erclBounds.left = 0x7fffffff;
        pdc->erclBounds.top = 0x7fffffff;
        pdc->erclBounds.right = 0x80000000;
        pdc->erclBounds.bottom = 0x80000000;
        pdc->erclBoundsApp.left = 0xffffffff;
        pdc->erclBoundsApp.top = 0xfffffffc;
        pdc->erclBoundsApp.right = 0x00007ffc; // FIXME
        pdc->erclBoundsApp.bottom = 0x00000333; // FIXME
        pdc->erclClip = pdc->erclBounds;
        pdc->co = gxcoTrivial;
    }
    else
    {
        /* Non-direct DCs don't have a surface by default */
        pdc->dclevel.pSurface = NULL;

        pdc->erclBounds.left = 0;
        pdc->erclBounds.top = 0;
        pdc->erclBounds.right = 0;
        pdc->erclBounds.bottom = 0;
        pdc->erclBoundsApp = pdc->erclBounds;
        pdc->erclClip = pdc->erclWindow;
        pdc->co = gxcoTrivial;
    }

      //pdc->dcattr.VisRectRegion:

    /* Setup coordinate transformation data */
	pdc->dclevel.mxWorldToDevice = gmxWorldToDeviceDefault;
	pdc->dclevel.mxDeviceToWorld = gmxDeviceToWorldDefault;
	pdc->dclevel.mxWorldToPage = gmxWorldToPageDefault;
	pdc->dclevel.efM11PtoD = gef16;
	pdc->dclevel.efM22PtoD = gef16;
	pdc->dclevel.efDxPtoD = gef0;
	pdc->dclevel.efDyPtoD = gef0;
	pdc->dclevel.efM11_TWIPS = gef0;
	pdc->dclevel.efM22_TWIPS = gef0;
	pdc->dclevel.efPr11 = gef0;
	pdc->dclevel.efPr22 = gef0;
	pdc->dcattr.mxWorldToDevice = pdc->dclevel.mxWorldToDevice;
	pdc->dcattr.mxDeviceToWorld = pdc->dclevel.mxDeviceToWorld;
	pdc->dcattr.mxWorldToPage = pdc->dclevel.mxWorldToPage;
	pdc->dcattr.efM11PtoD = pdc->dclevel.efM11PtoD;
	pdc->dcattr.efM22PtoD = pdc->dclevel.efM22PtoD;
	pdc->dcattr.efDxPtoD = pdc->dclevel.efDxPtoD;
	pdc->dcattr.efDyPtoD = pdc->dclevel.efDyPtoD;
	pdc->dcattr.iMapMode = MM_TEXT;
	pdc->dcattr.dwLayout = 0;
	DC_vUseLayout(pdc, 0);
	pdc->dcattr.flXform = PAGE_TO_DEVICE_SCALE_IDENTITY |
	                      PAGE_TO_DEVICE_IDENTITY |
	                      WORLD_TO_PAGE_IDENTITY;

    /* Setup more coordinates */
    pdc->ptlDCOrig.x = 0;
    pdc->ptlDCOrig.y = 0;
    pdc->ptlDrawShift.x = pdc->ptlDrawShift.y = 0;
	pdc->dcattr.lWindowOrgx = 0;
	pdc->dcattr.ptlWindowOrg.x = 0;
	pdc->dcattr.ptlWindowOrg.y = 0;
	pdc->dcattr.szlWindowExt.cx = 1;
	pdc->dcattr.szlWindowExt.cy = 1;
	pdc->dcattr.ptlViewportOrg.x = 0;
	pdc->dcattr.ptlViewportOrg.y = 0;
	pdc->dcattr.szlViewportExt.cx = 1;
	pdc->dcattr.szlViewportExt.cy = 1;
    pdc->dcattr.szlVirtualDevicePixel.cx = ppdev->gdiinfo.ulHorzRes;
    pdc->dcattr.szlVirtualDevicePixel.cy = ppdev->gdiinfo.ulVertRes;
    pdc->dcattr.szlVirtualDeviceMm.cx = ppdev->gdiinfo.ulHorzSize;
    pdc->dcattr.szlVirtualDeviceMm.cy = ppdev->gdiinfo.ulVertSize;
    pdc->dcattr.szlVirtualDeviceSize.cx = 0;
    pdc->dcattr.szlVirtualDeviceSize.cy = 0;

    /* Setup regions */
    pdc->prgnAPI = NULL;
	pdc->prgnRao = NULL;
    pdc->prgnDraw = NULL;
	pdc->dclevel.prgnClip = NULL;
	pdc->dclevel.prgnMeta = NULL;
    /* Allocate a Vis region */
    pdc->prgnVis = IntSysCreateRectpRgn(0, 0, pdc->dclevel.sizl.cx, pdc->dclevel.sizl.cy);
    if (!pdc->prgnVis)
    {
        /* Out of memory: the DC draws nothing until a Vis region can be allocated */
        pdc->prgnVis = prgnDefault;
    }

    /* Setup Vis Region Attribute information */
    UpdateVisRgn(pdc);

	/* Initialize Clip object */
	IntEngInitClipObj(&pdc->co);

    /* Setup palette */
    pdc->dclevel.hpal = StockObjects[DEFAULT_PALETTE];
    pdc->dclevel.ppal = PALETTE_ShareLockPalette(pdc->dclevel.hpal);

    /* Setup path */
	pdc->dclevel.hPath = NULL;
    pdc->dclevel.flPath = 0;
    /* The miter limit of a new DC is 10.0 */
    DC_vSetMiterLimit(pdc, gxfMiterLimitDefault.l);

    /* Setup colors */
	pdc->dcattr.crBackgroundClr = RGB(0xff, 0xff, 0xff);
	pdc->dcattr.ulBackgroundClr = RGB(0xff, 0xff, 0xff);
	pdc->dcattr.crForegroundClr = RGB(0, 0, 0);
	pdc->dcattr.ulForegroundClr = RGB(0, 0, 0);
	pdc->dcattr.crBrushClr = RGB(0xff, 0xff, 0xff);
	pdc->dcattr.ulBrushClr = RGB(0xff, 0xff, 0xff);
	pdc->dcattr.crPenClr = RGB(0, 0, 0);
	pdc->dcattr.ulPenClr = RGB(0, 0, 0);

    /* Select the default fill and line brush */
	pdc->dcattr.hbrush = StockObjects[WHITE_BRUSH];
	pdc->dcattr.hpen = StockObjects[BLACK_PEN];
    pdc->dclevel.pbrFill = BRUSH_ShareLockBrush(pdc->pdcattr->hbrush);
    pdc->dclevel.pbrLine = PEN_ShareLockPen(pdc->pdcattr->hpen);
	pdc->dclevel.ptlBrushOrigin.x = 0;
	pdc->dclevel.ptlBrushOrigin.y = 0;
	pdc->dcattr.ptlBrushOrigin = pdc->dclevel.ptlBrushOrigin;

    /* Initialize EBRUSHOBJs */
    EBRUSHOBJ_vInitFromDC(&pdc->eboFill, pdc->dclevel.pbrFill, pdc);
    EBRUSHOBJ_vInitFromDC(&pdc->eboLine, pdc->dclevel.pbrLine, pdc);
    EBRUSHOBJ_vInitFromDC(&pdc->eboText, pbrDefaultBrush, pdc);
    EBRUSHOBJ_vInitFromDC(&pdc->eboBackground, pbrDefaultBrush, pdc);

    /* Setup fill data */
	pdc->dcattr.jROP2 = R2_COPYPEN;
	pdc->dcattr.jBkMode = 2;
	pdc->dcattr.lBkMode = 2;
	pdc->dcattr.jFillMode = ALTERNATE;
	pdc->dcattr.lFillMode = 1;
	pdc->dcattr.jStretchBltMode = 1;
	pdc->dcattr.lStretchBltMode = 1;
    pdc->ptlFillOrigin.x = 0;
    pdc->ptlFillOrigin.y = 0;

    /* Setup drawing position */
	pdc->dcattr.ptlCurrent.x = 0;
	pdc->dcattr.ptlCurrent.y = 0;
	pdc->dcattr.ptfxCurrent.x = 0;
	pdc->dcattr.ptfxCurrent.y = 0;

	/* Setup ICM data */
	pdc->dclevel.lIcmMode = 0;
	pdc->dcattr.lIcmMode = 0;
	pdc->dcattr.hcmXform = NULL;
	pdc->dcattr.flIcmFlags = 0;
	pdc->dcattr.IcmBrushColor = CLR_INVALID;
	pdc->dcattr.IcmPenColor = CLR_INVALID;
	pdc->dcattr.pvLIcm = NULL;
    /* The default colour space is the stock one (Windows 10); the DC holds a reference on it like on any other */
    pdc->dcattr.hColorSpace = NULL;
    pdc->dclevel.pColorSpace = NULL;
    if (hStockColorSpace != NULL)
    {
        PCOLORSPACE pcsStock = COLORSPACEOBJ_ShareLockCS(hStockColorSpace);

        if (pcsStock != NULL)
        {
            DC_vSelectColorSpace(pdc, pcsStock);
            COLORSPACEOBJ_ShareUnlockCS(pcsStock);
        }
    }
    pdc->pClrxFormLnk = NULL;
//	pdc->dclevel.ca =

	/* Setup font data */
    pdc->hlfntCur = NULL; // FIXME: 2f0a0cf8
    pdc->pPFFList = NULL;
    pdc->flSimulationFlags = 0;
    pdc->lEscapement = 0;
    pdc->prfnt = NULL;
	pdc->dcattr.flFontMapper = 0;
	pdc->dcattr.flTextAlign = 0;
	pdc->dcattr.lTextAlign = 0;
	pdc->dcattr.lTextExtra = 0;
	pdc->dcattr.lRelAbs = 1;
	pdc->dcattr.lBreakExtra = 0;
	pdc->dcattr.cBreak = 0;
    pdc->dcattr.hlfntNew = StockObjects[SYSTEM_FONT];
    pdc->dclevel.plfnt = LFONT_SelectFont(pdc->dcattr.hlfntNew);

    /* Other stuff */
    pdc->hdcNext = NULL;
    pdc->hdcPrev = NULL;
    pdc->ipfdDevMax = 0;
    pdc->ulCopyCount = -1;
    pdc->ptlDoBanding.x = 0;
    pdc->ptlDoBanding.y = 0;
	pdc->dclevel.lSaveDepth = 1;
	pdc->dclevel.hdcSave = NULL;
	pdc->dcattr.iGraphicsMode = GM_COMPATIBLE;
	pdc->dcattr.iCS_CP = 0;
    pdc->pSurfInfo = NULL;
}

VOID
NTAPI
DC_vCleanup(PVOID ObjectBody)
{
    PDC pdc = (PDC)ObjectBody;

    /* No primitive runs on a DC that goes: it is locked while one runs, and every one finishes it before the unlock */
    ASSERT(pdc->cPrepared == 0);

    /* Free DC_ATTR */
    DC_vFreeDcAttr(pdc);

    /* A redirected DC lets go of its window's redirection record */
    if (DC_REDIR_TRACKS(pdc))
    {
        UserRedirDcRelease(pdc->pvRedir);
        pdc->pvRedir = NULL;
    }

    /* Delete saved DCs */
    DC_vRestoreDC(pdc, 1);

    /* Deselect dc objects */
    if (pdc->dclevel.pSurface)
    {
        /* A saved state is not the DC that the bitmap is marked with, so this leaves its bitmap alone */
        InterlockedCompareExchangePointer((PVOID*)&pdc->dclevel.pSurface->hdc, NULL, pdc->BaseObject.hHmgr);
    }
    DC_vSelectSurface(pdc, NULL);
    DC_vSelectFillBrush(pdc, NULL);
    DC_vSelectLineBrush(pdc, NULL);
    DC_vSelectPalette(pdc, NULL);
    DC_vSelectColorSpace(pdc, NULL);

    /* Cleanup the dc brushes */
    EBRUSHOBJ_vCleanup(&pdc->eboFill);
    EBRUSHOBJ_vCleanup(&pdc->eboLine);
    EBRUSHOBJ_vCleanup(&pdc->eboText);
    EBRUSHOBJ_vCleanup(&pdc->eboBackground);

    /* Release font */
    if (pdc->dclevel.plfnt)
        LFONT_vDeselect(pdc->dclevel.plfnt);

    /*  Free regions */
    if (pdc->dclevel.prgnClip)
        REGION_Delete(pdc->dclevel.prgnClip);
    if (pdc->dclevel.prgnMeta)
        REGION_Delete(pdc->dclevel.prgnMeta);
    if (pdc->prgnVis)
        REGION_Delete(pdc->prgnVis);
    if (pdc->prgnRao)
        REGION_Delete(pdc->prgnRao);
    if (pdc->prgnDraw)
        REGION_Delete(pdc->prgnDraw);
    if (pdc->prgnAPI)
        REGION_Delete(pdc->prgnAPI);

    /* Free CLIPOBJ resources */
    IntEngFreeClipResources(&pdc->co);

    if (pdc->dclevel.hPath)
    {
       DPRINT("DC_vCleanup Path\n");
       PATH_Delete(pdc->dclevel.hPath);
       pdc->dclevel.hPath = 0;
       pdc->dclevel.flPath = 0;
    }
    if (pdc->dclevel.pSurface)
        SURFACE_ShareUnlockSurface(pdc->dclevel.pSurface);

    if (pdc->ppdev)
        PDEVOBJ_vRelease(pdc->ppdev);
}

VOID
NTAPI
DC_vSetOwner(PDC pdc, ULONG ulOwner)
{
    /* Delete saved DCs */
    DC_vRestoreDC(pdc, 1);

    if (pdc->dclevel.hPath)
    {
        GreSetObjectOwner(pdc->dclevel.hPath, ulOwner);
    }

    /* Dereference current brush and pen (none when a lock below failed at an earlier owner change) */
    if (pdc->dclevel.pbrFill)
        BRUSH_ShareUnlockBrush(pdc->dclevel.pbrFill);
    if (pdc->dclevel.pbrLine)
        BRUSH_ShareUnlockBrush(pdc->dclevel.pbrLine);

    /*
     * Select the default fill and line brush: the stock objects themselves. The attribute in use may still be the
     * old owner's (user memory of a process that may not be the current one, and whose brushes may be gone): a
     * brush read from there could not be locked, and the DC kept no brush.
     */
    pdc->dcattr.hbrush = StockObjects[WHITE_BRUSH];
    pdc->dcattr.hpen = StockObjects[BLACK_PEN];
    pdc->dclevel.pbrFill = BRUSH_ShareLockBrush(StockObjects[WHITE_BRUSH]);
    pdc->dclevel.pbrLine = PEN_ShareLockPen(StockObjects[BLACK_PEN]);

    /* Mark them as dirty */
    pdc->pdcattr->ulDirty_ |= DIRTY_FILL|DIRTY_LINE;

    /* Allocate or free DC attribute */
    if (ulOwner == GDI_OBJ_HMGR_PUBLIC || ulOwner == GDI_OBJ_HMGR_NONE)
    {
        if (pdc->pdcattr != &pdc->dcattr)
            DC_vFreeDcAttr(pdc);
    }
    else if (ulOwner == GDI_OBJ_HMGR_POWNED)
    {
        if (pdc->pdcattr == &pdc->dcattr)
            DC_bAllocDcAttr(pdc);
    }

    /* Set the DC's ownership */
    GDIOBJ_vSetObjectOwner(&pdc->BaseObject, ulOwner);
}

BOOL
NTAPI
GreSetDCOwner(HDC hdc, ULONG ulOwner)
{
    PDC pdc;

    pdc = DC_LockDc(hdc);
    if (!pdc)
    {
        DPRINT1("GreSetDCOwner: Could not lock DC\n");
        return FALSE;
    }

    /* Call the internal DC function */
    DC_vSetOwner(pdc, ulOwner);

    DC_UnlockDc(pdc);
    return TRUE;
}

static
void
DC_vUpdateDCSurface(PDC pdc)
{
    // PREGION VisRgn ;
    PPDEVOBJ ppdev = pdc->ppdev;

    pdc->dhpdev = ppdev->dhpdev;

    SURFACE_ShareUnlockSurface(pdc->dclevel.pSurface);
    pdc->dclevel.pSurface = PDEVOBJ_pSurface(ppdev);

    PDEVOBJ_sizl(pdc->ppdev, &pdc->dclevel.sizl);

    /* The clip region is limited to the surface, which may now be smaller */
    pdc->fs |= DC_DIRTY_RAO;
#if 0
    VisRgn = IntSysCreateRectpRgn(0, 0, pdc->dclevel.sizl.cx, pdc->dclevel.sizl.cy);
    ASSERT(VisRgn);
    GdiSelectVisRgn(pdc->BaseObject.hHmgr, VisRgn);
    REGION_Delete(VisRgn);
#endif

    pdc->flGraphicsCaps = ppdev->devinfo.flGraphicsCaps;
    pdc->flGraphicsCaps2 = ppdev->devinfo.flGraphicsCaps2;
}

static
void
DC_vUpdateDC(PDC pdc)
{
    DC_vUpdateDCSurface(pdc);

    /* Mark EBRUSHOBJs as dirty */
    pdc->pdcattr->ulDirty_ |= DIRTY_DEFAULT ;
}

/*
 * A DC that draws on the screen belongs to the desktop its program got it for (ullScreenDesk). The screen is that
 * desktop's only while the desktop has the input: with the logon, lock or elevation-prompt desktop (or any other)
 * shown, a program of another desktop must neither read what is on the monitor nor put anything on it. A primitive
 * on such a DC therefore runs on a black surface of the screen's size (what is read is black, what is drawn is
 * lost: DC_vSeeOnScreen clears it): DC_vPrepareDCsForBlitEx swaps it in, DC_vFinishBlit puts the screen back (the first prepare and the last finish of the DC, see DC_vPrepareOne). Decided at every primitive, so a
 * DC got while its desktop had the input is blind from the switch on and sees again when the input returns.
 * DC_BLINDED also keeps the pointer logic (which draws into the pixels saved under the pointer) away from it.
 * Without memory for the surface the DC gets the default 1 x 1 bitmap of a memory DC (its primitives clip to it).
 */
static PSURFACE gpsurfBlank = NULL;
static KSPIN_LOCK gsplBlank;    /* gpsurfBlank and its size; held only to take a reference or to swap the pointer */

/* The blank surface of cx x cy, referenced for the caller (GDIOBJ_vDereferenceObject), or NULL */
static
PSURFACE
DC_psurfGetBlank(LONG cx, LONG cy)
{
    PSURFACE psurf, psurfNew = NULL, psurfOld;
    KIRQL OldIrql;

    for (;;)
    {
        KeAcquireSpinLock(&gsplBlank, &OldIrql);
        psurf = gpsurfBlank;
        if (!psurf || psurf->SurfObj.sizlBitmap.cx != cx || psurf->SurfObj.sizlBitmap.cy != cy)
        {
            /* A new size (first use, mode change): the old surface stays alive in the DCs that hold it */
            psurf = psurfNew;
            if (psurf)
            {
                psurfOld = gpsurfBlank;
                gpsurfBlank = psurf;
                psurfNew = NULL;
                GDIOBJ_vReferenceObjectByPointer(&psurf->BaseObject);
                KeReleaseSpinLock(&gsplBlank, OldIrql);
                if (psurfOld)
                    GreRedirDeleteSurface(psurfOld);
                return psurf;
            }
            KeReleaseSpinLock(&gsplBlank, OldIrql);
            psurfNew = GreRedirCreateSurface(cx, cy, NULL);
            if (!psurfNew)
                return NULL;
            continue;
        }
        GDIOBJ_vReferenceObjectByPointer(&psurf->BaseObject);
        KeReleaseSpinLock(&gsplBlank, OldIrql);
        /* Another primitive made the same surface meanwhile: ours goes */
        if (psurfNew)
            GreRedirDeleteSurface(psurfNew);
        return psurf;
    }
}

static
VOID
DC_vBlindOnScreen(PDC pdc)
{
    PSURFACE psurfScreen = pdc->dclevel.pSurface, psurf = NULL;

    /* Only a display (a printer's direct DC is no screen); one that was got for no desktop is the system's */
    if ((pdc->fs & DC_BLINDED) || !(pdc->ppdev->flFlags & PDEV_DISPLAY))
        return;

    /*
     * Blind when the desktop the DC was got for lacks the input; and when the caller does not own the DC and its own
     * desktop lacks the input: the system's screen DC and the cache DCs that GetDC hands out and takes back are public
     * (any process finds them in the GDI handle table) and name the system or their last user, not the caller.
     */
    if (!(pdc->ullScreenDesk && UserDesktopLacksInput(pdc->ullScreenDesk)) &&
        !(GreGetObjectOwner(pdc->BaseObject.hHmgr) != GDI_OBJ_HMGR_POWNED && UserCallerLacksInput()))
        return;

    if (psurfScreen)
        psurf = DC_psurfGetBlank(psurfScreen->SurfObj.sizlBitmap.cx, psurfScreen->SurfObj.sizlBitmap.cy);

    if (psurf)
    {
        DC_vSelectSurface(pdc, psurf);
        GDIOBJ_vDereferenceObject(&psurf->BaseObject);
    }
    else
    {
        DC_vSelectSurface(pdc, psurfDefaultBitmap);
    }
    pdc->fs |= DC_BLINDED | DC_REDIR_ATTRDIRTY;
}

/* The screen again after a blind primitive; the brushes were made for the other surface */
static
VOID
DC_vSeeOnScreen(PDC pdc)
{
    if (pdc->fs & DC_BLINDED)
    {
        /*
         * What the primitive drew went nowhere, so nothing of it stays: the blank is one surface for the whole system,
         * and what a blind primitive of one program left on it is what a blind primitive of another one (ExtFloodFill,
         * a path or region built from the pixels) would read. The device lock of the screen is held (DC_vFinishBlit),
         * so no other blind primitive runs on it meanwhile. The default bitmap of the fallback is a memory DC's own.
         */
        PSURFACE psurf = pdc->dclevel.pSurface;

        if (psurf && psurf != psurfDefaultBitmap && psurf->SurfObj.pvBits && psurf->SurfObj.cjBits)
            RtlZeroMemory(psurf->SurfObj.pvBits, psurf->SurfObj.cjBits);

        pdc->fs &= ~DC_BLINDED;
        pdc->fs |= DC_REDIR_ATTRDIRTY;
        DC_vUpdateDCSurface(pdc);
    }
}

/* The part of the surface a draw through pdc->co can reach, as the engine call of the given kind clips it. The bounds are
 * what the clip object holds, also when its last update failed and it is an old one; an empty clip is DC_TRIVIAL with empty
 * bounds. Calls that ignore the bounds of a DC_TRIVIAL clip draw everywhere then. */
VOID
FASTCALL
DC_vGetClipLimit(
    PDC pdc,
    CLIPLIMIT kind,
    RECTL *prcl)
{
    BOOL bWhole = FALSE;

    *prcl = pdc->co.rclBounds;

    if (pdc->co.iDComplexity == DC_TRIVIAL)
    {
        if (kind == CLIPLIM_NOTRIVIAL)
            bWhole = TRUE;
        else if (kind == CLIPLIM_ALPHA && prcl->left < prcl->right && prcl->top < prcl->bottom)
            bWhole = TRUE;
    }

    if (bWhole)
    {
        prcl->left = prcl->top = LONG_MIN;
        prcl->right = prcl->bottom = LONG_MAX;
    }
}

/* Take the pointer out of the way of a blit on a direct DC. With bCount only,
 * the pointer stays and the caller removes it around the part of the blit
 * that reaches it. With a clip kind the destination only reaches the clip limit. */
static
VOID
DC_vMouseSafetyStart(
    PDC pdc,
    const RECT *prc,
    BOOL bCount,
    FLONG flClip)
{
    RECTL rcHazard, rcLimit;

    if (!bCount && flClip && prc)
    {
        rcHazard = *prc;
        RECTL_vMakeWellOrdered(&rcHazard);
        DC_vGetClipLimit(pdc,
                         (flClip & DCPREP_CLIP_NOTRIVIAL) ? CLIPLIM_NOTRIVIAL :
                         (flClip & DCPREP_CLIP_ALPHA) ? CLIPLIM_ALPHA : CLIPLIM_BITBLT,
                         &rcLimit);
        if (RECTL_bIntersectRect(&rcHazard, &rcHazard, &rcLimit))
        {
            prc = &rcHazard;
        }
        else
        {
            bCount = TRUE;
        }
    }

    if (bCount)
    {
        MouseSafetyOnDrawEnter(pdc->ppdev);
        return;
    }

    if (!prc)
        prc = &pdc->erclClip;

    MouseSafetyOnDrawStart(pdc->ppdev, prc->left, prc->top, prc->right, prc->bottom);
}

/* Prepare a blit for up to 2 DCs */
/* rc1 and rc2 are the rectangles where we want to draw or
 * from where we take pixels. */
VOID
FASTCALL
DC_vPrepareDCsForBlit(
    PDC pdcDest,
    const RECT* rcDest,
    PDC pdcSrc,
    const RECT* rcSrc)
{
    DC_vPrepareDCsForBlitEx(pdcDest, rcDest, pdcSrc, rcSrc, 0);
}

/*
 * One DC of a prepare. A primitive can run inside another one on the same DC (a polyline of PolyPolyline, a region
 * fill of a path or of a wide pen), and a blit can have the same DC as source and destination: the DC counts its open
 * prepares. Only the first one takes the device lock, updates the surface and decides whether the DC is blind; only
 * the last finish (DC_vFinishOne) puts the screen back and releases the lock. So the DC stays blind or not for the
 * whole outer primitive. The pointer is still taken out of the way of every prepare's own rectangle when the DC is
 * not blind (MouseSafetyOnDrawStart nests), and put back by the matching finish.
 */
static
VOID
DC_vPrepareOne(
    PDC pdc,
    const RECT *prc,
    BOOL bIsDest,
    FLONG fl)
{
    BOOL bFirst = (pdc->cPrepared == 0);

    pdc->cPrepared++;

    if (DC_IS_SCREEN(pdc))
    {
        if (bFirst)
        {
            EngAcquireSemaphore(pdc->ppdev->hsemDevLock);

            /* Update surface if needed */
            if (!(pdc->fs & DC_BLINDED) && pdc->ppdev->pSurface != pdc->dclevel.pSurface)
            {
                DC_vUpdateDC(pdc);
                if (bIsDest)
                    CLIPPING_UpdateGCRegion(pdc);
            }

            /* The desktop of the DC does not have the input: it reads and draws on a blank surface, not on the screen */
            DC_vBlindOnScreen(pdc);
        }

        if (!(pdc->fs & DC_BLINDED))
        {
            DC_vMouseSafetyStart(pdc, prc, (fl & DCPREP_SPLIT_DEST) && bIsDest, (fl & DCPREP_CLIP_MASK) && bIsDest ? (fl & DCPREP_CLIP_MASK) : 0);
        }
    }

#if DBG
    pdc->fs |= DC_PREPARED;
#endif
}

/* fl: DCPREP_SPLIT_DEST, the caller draws the destination in pieces and removes the
 * pointer only around the piece under it (see IntEngBitBltAvoidPointer);
 * DCPREP_CLIP_*, the destination is drawn through the DC clip object. */
VOID
FASTCALL
DC_vPrepareDCsForBlitEx(
    PDC pdcDest,
    const RECT* rcDest,
    PDC pdcSrc,
    const RECT* rcSrc,
    FLONG fl)
{
    PDC pdcFirst, pdcSecond;
    const RECT *prcFirst, *prcSecond;
    BOOL bFirstIsDest = TRUE;
    /* Inside another primitive on this DC: what this one draws is added to what that one counts as drawn */
    BOOL bNested = (pdcDest->cPrepared != 0);
    RECTL rclDraw;

    /* Two DCs are locked in device lock order; a second DC that is prepared already would be locked out of that order */
    ASSERT(!pdcSrc || pdcSrc == pdcDest || (pdcSrc->cPrepared == 0 && !bNested));

    /* Update brushes (a DC locked with others did not pass DC_LockDc) */
    DC_vApplyRedirAttrDirty(pdcDest);
    if (pdcDest->pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
        DC_vUpdateFillBrush(pdcDest);
    if (pdcDest->pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
        DC_vUpdateLineBrush(pdcDest);
    if(pdcDest->pdcattr->ulDirty_ & DIRTY_TEXT)
        DC_vUpdateTextBrush(pdcDest);

    /* Lock them in good order */
    if (pdcSrc)
    {
        if((ULONG_PTR)pdcDest->ppdev->hsemDevLock >=
           (ULONG_PTR)pdcSrc->ppdev->hsemDevLock)
        {
            pdcFirst = pdcDest;
            prcFirst = rcDest;
            pdcSecond = pdcSrc;
            prcSecond = rcSrc;
        }
        else
        {
            pdcFirst = pdcSrc;
            prcFirst = rcSrc;
            pdcSecond = pdcDest;
            prcSecond = rcDest;
            bFirstIsDest = FALSE;
        }
    }
    else
    {
        pdcFirst = pdcDest;
        prcFirst = rcDest;
        pdcSecond = NULL;
        prcSecond = NULL;
    }

    if (pdcDest->fs & DC_DIRTY_RAO)
        CLIPPING_UpdateGCRegion(pdcDest);

    /*
     * A redirected window DC draws into its window's surface: where it draws is presented (marked again in
     * DC_vFinishBlit). Blit-class callers give the exact rectangle they write (DCPREP_EXACT_DEST), lines, shapes,
     * paths and text add what they write (DCPREP_ACCUM_DEST); for a primitive that does neither the whole clip bounds
     * count as drawn.
     */
    if (DC_REDIR_TRACKS(pdcDest))
    {
        if (fl & (DCPREP_READ_ONLY | DCPREP_ACCUM_DEST))
        {
            /* Read only: nothing drawn. Accumulated: the primitive adds what it draws (DC_vRedirAddDrawn) */
            RECTL_vSetEmptyRect(&rclDraw);
        }
        else if (rcDest && (fl & DCPREP_EXACT_DEST))
        {
            rclDraw = *(const RECTL *)rcDest;
            RECTL_vMakeWellOrdered(&rclDraw);
            if (!RECTL_bIntersectRect(&rclDraw, &rclDraw, &pdcDest->erclClip))
                RECTL_vSetEmptyRect(&rclDraw);
        }
        else
        {
            rclDraw = pdcDest->erclClip;
        }
        if (!bNested || RECTL_bIsEmptyRect(&pdcDest->rclRedirDraw))
            pdcDest->rclRedirDraw = rclDraw;
        else if (!RECTL_bIsEmptyRect(&rclDraw))
            RECTL_bUnionRect(&pdcDest->rclRedirDraw, &pdcDest->rclRedirDraw, &rclDraw);
        /*
         * A mirror DC (the screen DC of a window of a higher level) copies at the end of the primitive, DC_vFinishBlit. What the
         * primitive meant to draw, before the clip: the exact rectangle where the caller gives one, else the whole window (or
         * client) rectangle of the DC. Where the DC's visible region does not hold it, the surface cannot be given the draw.
         * Inside another primitive the outer one copies at its end: what this one meant to draw is added, and the bounds
         * of both are no exact rectangle any more.
         */
        if (pdcDest->fs & DC_REDIR_MIRROR)
        {
            RECTL rclWant;

            if (fl & DCPREP_READ_ONLY)
            {
                RECTL_vSetEmptyRect(&rclWant);
            }
            else
            {
                rclWant = (rcDest && (fl & DCPREP_EXACT_DEST)) ? *(const RECTL *)rcDest : pdcDest->erclWindow;
                RECTL_vMakeWellOrdered(&rclWant);
            }
            if (!bNested)
            {
                pdcDest->rclMirrorWant = rclWant;
                pdcDest->bMirrorExact = !(fl & (DCPREP_READ_ONLY | DCPREP_ACCUM_DEST)) && rcDest && (fl & DCPREP_EXACT_DEST);
            }
            else if (!(fl & DCPREP_READ_ONLY))
            {
                if (RECTL_bIsEmptyRect(&pdcDest->rclMirrorWant))
                    pdcDest->rclMirrorWant = rclWant;
                else if (!RECTL_bIsEmptyRect(&rclWant))
                    RECTL_bUnionRect(&pdcDest->rclMirrorWant, &pdcDest->rclMirrorWant, &rclWant);
                pdcDest->bMirrorExact = FALSE;
            }
        }
        if ((pdcDest->fs & DC_REDIRECTION) && !RECTL_bIsEmptyRect(&rclDraw))
            UserRedirMarkDirty(pdcDest->pvRedir, &rclDraw);
    }

    DC_vPrepareOne(pdcFirst, prcFirst, bFirstIsDest, fl);
    if (pdcSecond)
        DC_vPrepareOne(pdcSecond, prcSecond, !bFirstIsDest, fl);
}

/* One DC of a finish: the counterpart of DC_vPrepareOne */
static
VOID
DC_vFinishOne(PDC pdc, BOOL bIsDest)
{
    BOOL bLast, bBlind;

    /* A finish without its prepare: nothing of the DC is held, nothing is put back */
    ASSERT(pdc->cPrepared != 0);
    if (pdc->cPrepared == 0)
        return;

    bLast = (--pdc->cPrepared == 0);
    bBlind = (pdc->fs & DC_BLINDED) != 0;

    if (DC_IS_SCREEN(pdc))
    {
        if (!bBlind)
        {
            /* The screen DC of a window of a higher level: what the outer primitive drew goes into the window's surface (redirgdi.c) */
            if (bIsDest && bLast && (pdc->fs & DC_REDIR_MIRROR) && pdc->pvRedir &&
                (!RECTL_bIsEmptyRect(&pdc->rclRedirDraw) || !RECTL_bIsEmptyRect(&pdc->rclMirrorWant)))
                GreRedirMirrorDrawn(pdc);
            MouseSafetyOnDrawEnd(pdc->ppdev);
        }
        if (bLast)
        {
            DC_vSeeOnScreen(pdc);
            EngReleaseSemaphore(pdc->ppdev->hsemDevLock);
            /* The driver may show what was drawn later (GCAPS2_SYNCTIMER) */
            if (bIsDest && !bBlind)
                PDEVOBJ_vArmDisplaySync(pdc->ppdev);
        }
    }
#if DBG
    if (bLast)
        pdc->fs &= ~DC_PREPARED;
#endif
}

/* Finishes a blit for one or two DCs (pdc1 the destination). The second one goes first: when the same DC is both,
 * the destination's finish is the last one and does the work of the end of the primitive. */
VOID
FASTCALL
DC_vFinishBlit(PDC pdc1, PDC pdc2)
{
    /* Drawn: a present that ran meanwhile may have taken the mark of DC_vPrepareDCsForBlitEx */
    if ((pdc1->fs & DC_REDIRECTION) && pdc1->pvRedir && !RECTL_bIsEmptyRect(&pdc1->rclRedirDraw))
        UserRedirMarkDirty(pdc1->pvRedir, &pdc1->rclRedirDraw);

    if (pdc2)
        DC_vFinishOne(pdc2, FALSE);
    DC_vFinishOne(pdc1, TRUE);
}

/*
 * Called by DC_UnlockDc at the last unlock of a DC whose prepares are not all finished: a primitive returned without
 * its DC_vFinishBlit. Left as it is, every later primitive on the DC would count as nested in it and take neither the
 * device lock nor the blind decision (a DC of a desktop without the input would draw on the screen).
 *
 * The thread that unlocks is the one that prepared: a prepare runs only while its thread holds the DC's exclusive
 * lock, which no other thread can take before this last unlock, and the first prepare of the DC took the device lock
 * on that same thread (DC_vPrepareOne). So the finishes below release a device lock this thread holds, put back the
 * pointer it took out of the way and un-blind the DC; checked, and nothing is released if it does not hold it. The
 * finishes are not the destination's: what a broken primitive left half done is not copied to a mirror.
 */
VOID
FASTCALL
DC_vFinishLeakedPrepares(PDC pdc)
{
    static LONG lLogged;

    ASSERT(pdc->BaseObject.cExclusiveLock == 1);

    /* In every build, the first time only; every time in Debug */
    if (InterlockedExchange(&lLogged, 1) == 0)
        DbgPrint("win32k: DC %p unlocked with %lu unfinished prepares, finished (later ones not shown)\n",
                 pdc->BaseObject.hHmgr, pdc->cPrepared);
    else
        DPRINT1("DC %p unlocked with %lu unfinished prepares, finishing them\n", pdc->BaseObject.hHmgr, pdc->cPrepared);

    if (DC_IS_SCREEN(pdc) && !EngIsSemaphoreOwnedByCurrentThread(pdc->ppdev->hsemDevLock))
    {
        /* Not reachable (see above): a device lock of another thread is not released here */
        DbgPrint("win32k: DC %p: the device lock is not held by this thread, the prepares are left\n",
                 pdc->BaseObject.hHmgr);
        ASSERT(FALSE);
        return;
    }

    while (pdc->cPrepared != 0)
        DC_vFinishOne(pdc, FALSE);
}

HDC
NTAPI
GreOpenDCW(
    PUNICODE_STRING pustrDevice,
    DEVMODEW *pdmInit,
    PUNICODE_STRING pustrLogAddr,
    ULONG iType,
    BOOL bDisplay,
    HANDLE hspool,
    VOID *pDriverInfo2,
    PVOID *pUMdhpdev)
{
    PPDEVOBJ ppdev;
    PDC pdc;
    HDC hdc;

    DPRINT("GreOpenDCW(%S, iType=%lu)\n",
           pustrDevice ? pustrDevice->Buffer : NULL, iType);

    /* Get a PDEVOBJ for the device */
    ppdev = EngpGetPDEV(pustrDevice);
    if (!ppdev)
    {
        DPRINT1("Didn't find a suitable PDEV\n");
        return NULL;
    }

    DPRINT("GreOpenDCW - ppdev = %p\n", ppdev);

    pdc = DC_AllocDcWithHandle(GDILoObjType_LO_DC_TYPE);
    if (!pdc)
    {
        DPRINT1("Could not Allocate a DC\n");
        PDEVOBJ_vRelease(ppdev);
        return NULL;
    }
    hdc = pdc->BaseObject.hHmgr;

    /* Lock ppdev and initialize the new DC */
    DC_vInitDc(pdc, iType, ppdev);
    if (pUMdhpdev) *pUMdhpdev = ppdev->dhpdev;
    /* FIXME: HACK! */
    DC_InitHack(pdc);

#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
    if (!DC_bAllocDcAttr(pdc) && Win32kUserViewZeroBits(PsGetCurrentProcess()))
    {
        GDIOBJ_vDeleteObject(&pdc->BaseObject);
        return NULL;
    }
#else
    DC_bAllocDcAttr(pdc);
#endif

    DC_UnlockDc(pdc);

    DPRINT("Returning hdc = %p\n", hdc);

    return hdc;
}

__kernel_entry
HDC
APIENTRY
NtGdiOpenDCW(
    _In_opt_ PUNICODE_STRING pustrDevice,
    _In_ DEVMODEW *pdmInit,
    _In_ PUNICODE_STRING pustrLogAddr,
    _In_ ULONG iType,
    _In_ BOOL bDisplay,
    _In_opt_ HANDLE hspool,
    /*_In_opt_ DRIVER_INFO2W *pdDriverInfo2, Need this soon!!!! */
    _At_((PUMDHPDEV*)pUMdhpdev, _Out_) PVOID pUMdhpdev)
{
    UNICODE_STRING ustrDevice, ustrSource;
    WCHAR awcDevice[CCHDEVICENAME];
    PVOID dhpdev;
    HDC hdc;
    WORD dmSize, dmDriverExtra;
    DWORD Size, AllocSize;
    DEVMODEW * _SEH2_VOLATILE pdmAllocated = NULL;

    /* Only a display, a memory or an information DC can be opened: Windows 10 returns NULL
       for any other type and leaves the last error alone */
    if (iType > DCTYPE_INFO)
        return NULL;

    /* Only if a devicename is given, we need any data */
    if (pustrDevice)
    {
        /* Initialize destination string */
        RtlInitEmptyUnicodeString(&ustrDevice, awcDevice, sizeof(awcDevice));

        _SEH2_TRY
        {
            /* Probe the UNICODE_STRING and capture it once, then probe the buffer */
            ProbeForRead(pustrDevice, sizeof(UNICODE_STRING), 1);
            ustrSource = *pustrDevice;
            ProbeForRead(ustrSource.Buffer, ustrSource.Length, 1);

            /* Copy the string, from the captured header */
            RtlCopyUnicodeString(&ustrDevice, &ustrSource);

            /* Allocate and store pdmAllocated if pdmInit is not NULL */
            if (pdmInit)
            {
                ProbeForRead(pdmInit, sizeof(DEVMODEW), 1);

                dmSize = pdmInit->dmSize;
                dmDriverExtra = pdmInit->dmDriverExtra;

                /* The size must reach the end of the size members, which are stored below */
                if (dmSize < FIELD_OFFSET(DEVMODEW, dmFields))
                {
                    EngSetLastError(ERROR_INVALID_PARAMETER);
                    _SEH2_YIELD(return NULL);
                }

                Size = dmSize + dmDriverExtra;
                ProbeForRead(pdmInit, Size, 1);

                /* The block holds at least a whole DEVMODEW, which the DC reads; what the caller did not give is zero */
                AllocSize = max(Size, sizeof(DEVMODEW));
                pdmAllocated = ExAllocatePoolWithTag(PagedPool | POOL_RAISE_IF_ALLOCATION_FAILURE,
                                                     AllocSize,
                                                     TAG_DC);
                RtlZeroMemory(pdmAllocated, AllocSize);
                RtlCopyMemory(pdmAllocated, pdmInit, Size);
                pdmAllocated->dmSize = dmSize;
                pdmAllocated->dmDriverExtra = dmDriverExtra;
            }

            if (pUMdhpdev)
            {
                ProbeForWrite(pUMdhpdev, sizeof(HANDLE), 1);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            if (pdmAllocated)
            {
                ExFreePoolWithTag(pdmAllocated, TAG_DC);
            }
            SetLastNtError(_SEH2_GetExceptionCode());
            _SEH2_YIELD(return NULL);
        }
        _SEH2_END
    }
    else
    {
        pdmInit = NULL;
        pUMdhpdev = NULL;
        // return UserGetDesktopDC(iType, FALSE, TRUE);
    }

    /* FIXME: HACK! */
    if (pustrDevice)
    {
        UNICODE_STRING ustrDISPLAY = RTL_CONSTANT_STRING(L"DISPLAY");
        if (RtlEqualUnicodeString(&ustrDevice, &ustrDISPLAY, TRUE))
        {
            pustrDevice = NULL;
        }
    }

    /* Call the internal function */
    hdc = GreOpenDCW(pustrDevice ? &ustrDevice : NULL,
                     pdmAllocated,
                     NULL, // FIXME: pwszLogAddress
                     iType,
                     bDisplay,
                     hspool,
                     NULL, // FIXME: pDriverInfo2
                     pUMdhpdev ? &dhpdev : NULL);

    /* A DC of the screen is the screen of the desktop of the thread that opens it (what it reaches depends on that
       desktop having the input, DC_vBlindOnScreen) */
    if (hdc)
    {
        PDC pdcNew = DC_LockDc(hdc);

        if (pdcNew)
        {
            PTHREADINFO ptiOpen = PsGetCurrentThreadWin32Thread();

            if (pdcNew->dctype == DCTYPE_DIRECT)
                pdcNew->ullScreenDesk = UserDesktopScreenId(ptiOpen ? ptiOpen->rpdesk : NULL);
            DC_UnlockDc(pdcNew);
        }
    }

    /* If we got a HDC and a UM dhpdev is requested,... */
    if (hdc && pUMdhpdev)
    {
        /* Copy dhpdev to caller */
        _SEH2_TRY
        {
            /* Pointer was already probed */
            *(HANDLE*)pUMdhpdev = dhpdev;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Ignore error */
            (void)0;
        }
        _SEH2_END
    }

    /* Free the allocated */
    if (pdmAllocated)
    {
        ExFreePoolWithTag(pdmAllocated, TAG_DC);
    }

    return hdc;
}


HDC
APIENTRY
GreCreateCompatibleDC(HDC hdc, BOOL bAltDc)
{
    GDILOOBJTYPE eDcObjType;
    HDC hdcNew;
    PPDEVOBJ ppdev;
    PDC pdc, pdcNew;

    DPRINT("NtGdiCreateCompatibleDC(0x%p)\n", hdc);

    /* Did the caller provide a DC? */
    if (hdc)
    {
        /* Yes, try to lock it */
        pdc = DC_LockDc(hdc);
        if (!pdc)
        {
            DPRINT1("Could not lock source DC %p\n", hdc);
            return NULL;
        }

        /* Get the pdev from the DC */
        ppdev = pdc->ppdev;
        PDEVOBJ_vReference(ppdev);

        /* Unlock the source DC */
        DC_UnlockDc(pdc);
    }
    else
    {
        /* No DC given, get default device */
        ppdev = EngpGetPDEV(NULL);
    }

    if (!ppdev)
    {
        DPRINT1("Didn't find a suitable PDEV\n");
        return NULL;
    }

    /* Allocate a new DC */
    eDcObjType = bAltDc ? GDILoObjType_LO_ALTDC_TYPE : GDILoObjType_LO_DC_TYPE;
    pdcNew = DC_AllocDcWithHandle(eDcObjType);
    if (!pdcNew)
    {
        DPRINT1("Could not allocate a new DC\n");
        PDEVOBJ_vRelease(ppdev);
        return NULL;
    }
    hdcNew = pdcNew->BaseObject.hHmgr;

    /* Lock ppdev and initialize the new DC */
    DC_vInitDc(pdcNew, bAltDc ? DCTYPE_INFO : DCTYPE_MEMORY, ppdev);
    /* FIXME: HACK! */
    DC_InitHack(pdcNew);

    /* Allocate a dc attribute */
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
    if (!DC_bAllocDcAttr(pdcNew) && Win32kUserViewZeroBits(PsGetCurrentProcess()))
    {
        GDIOBJ_vDeleteObject(&pdcNew->BaseObject);
        return NULL;
    }
#else
    DC_bAllocDcAttr(pdcNew);
#endif

    DC_UnlockDc(pdcNew);

    DPRINT("Leave NtGdiCreateCompatibleDC hdcNew = %p\n", hdcNew);

    return hdcNew;
}

HDC
APIENTRY
NtGdiCreateCompatibleDC(HDC hdc)
{
    /* Call the internal function to create a normal memory DC */
    return GreCreateCompatibleDC(hdc, FALSE);
}

BOOL
FASTCALL
IntGdiDeleteDC(HDC hDC, BOOL Force)
{
    PDC DCToDelete = DC_LockDc(hDC);

    if (DCToDelete == NULL)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (!Force)
    {
        /* Windows permits NtGdiDeleteObjectApp to delete a permanent DC
         * For some reason, it's still a valid handle, pointing to some kernel data.
         * Not sure if this is a bug, a feature, some cache stuff... Who knows?
         * See NtGdiDeleteObjectApp test for details */
        if (DCToDelete->fs & DC_PERMANANT)
        {
            BOOL Entered = FALSE, Ret;

            DC_UnlockDc(DCToDelete);

            /* The DCE list and window DCs belong to window management: work on them under the USER lock */
            if (!UserIsEnteredExclusive())
            {
                /* Not held shared either: a shared hold cannot become exclusive */
                ASSERT(!UserIsEntered());
                UserEnterExclusive();
                Entered = TRUE;
            }

            if(UserReleaseDC(NULL, hDC, FALSE))
            {
                /* ReactOS feature: Call UserReleaseDC
                 * I don't think Windows does it.
                 * Still, complain, no one should ever call DeleteDC
                 * on a window DC */
                 DPRINT1("No, you naughty application!\n");
                 Ret = TRUE;
            }
            else
            {
                /* This is not a window owned DC.
                 * Force its deletion */
                Ret = IntGdiDeleteDC(hDC, TRUE);
            }

            if (Entered) UserLeave();
            return Ret;
        }
    }

    DC_UnlockDc(DCToDelete);

    if (GreIsHandleValid(hDC))
    {
        if (!GreDeleteObject(hDC))
        {
            DPRINT1("DC_FreeDC failed\n");
            return FALSE;
        }
    }
    else
    {
        DPRINT1("Attempted to Delete 0x%p currently being destroyed!!!\n", hDC);
        return FALSE;
    }

    return TRUE;
}

BOOL
APIENTRY
NtGdiDeleteObjectApp(HANDLE hobj)
{
    if (GDI_HANDLE_IS_STOCKOBJ(hobj)) return TRUE;

    /* An invalid handle (0, deleted, never created) fails without an error code (Windows 10) */
    if (GreGetObjectOwner(hobj) != GDI_OBJ_HMGR_POWNED)
        return FALSE;

    if (GDI_HANDLE_GET_TYPE(hobj) != GDI_OBJECT_TYPE_DC)
    {
        /* A palette that is selected into a DC cannot be deleted (Windows 10): the call fails and the palette stays */
        if (GDI_HANDLE_GET_TYPE(hobj) == GDI_OBJECT_TYPE_PALETTE)
        {
            PPALETTE ppal = PALETTE_ShareLockPalette(hobj);

            if (ppal != NULL)
            {
                BOOL bSelected = (GDIOBJ_ulReferenceCount(&ppal->BaseObject) > 1); /* more than our own lock: selected into a DC */

                PALETTE_ShareUnlockPalette(ppal);
                if (bSelected)
                    return FALSE;
            }
        }

        /* A font that is selected into a DC stays usable there until it is deselected (Windows 10) */
        if (GDI_HANDLE_GET_TYPE(hobj) == GDI_OBJECT_TYPE_FONT)
            return LFONT_bDeleteFont(hobj);

        return GreDeleteObject(hobj);
    }

    // FIXME: Everything should be callback based
    return IntGdiDeleteDC(hobj, FALSE);
}

/* A DC deleted while in the information state would keep its surface referenced, as DC_vCleanup does not know
   pSurfInfo: solve that before adding a printer device. */
BOOL
FASTCALL
MakeInfoDC(PDC pdc, BOOL bSet)
{
    PSURFACE pSurface;
    SIZEL sizl;

    /* Only for a DC of a printer: its direct DC goes to the information state, and that same DC comes back.
       No device of this tree is a printer's, so every call is refused today. */
    if (!(pdc->ppdev->flFlags & PDEV_PRINTER))
        return FALSE;
    if (bSet)
    {
        if (pdc->fs & DC_TEMPINFODC || pdc->dctype != DCTYPE_DIRECT)
            return FALSE;

        pSurface = pdc->dclevel.pSurface;
        pdc->fs |= DC_TEMPINFODC;
        pdc->pSurfInfo = pSurface;
        pdc->dctype = DCTYPE_INFO;
        pdc->dclevel.pSurface = NULL;

        PDEVOBJ_sizl(pdc->ppdev, &sizl);

        if ( sizl.cx == pdc->dclevel.sizl.cx &&
             sizl.cy == pdc->dclevel.sizl.cy )
            return TRUE;

        pdc->dclevel.sizl.cx = sizl.cx;
        pdc->dclevel.sizl.cy = sizl.cy;
    }
    else
    {
        if (!(pdc->fs & DC_TEMPINFODC) || pdc->dctype != DCTYPE_INFO)
            return FALSE;

        pSurface = pdc->pSurfInfo;
        pdc->fs &= ~DC_TEMPINFODC;
        pdc->dclevel.pSurface = pSurface;
        pdc->dctype = DCTYPE_DIRECT;
        pdc->pSurfInfo = NULL;

        if ( !pSurface ||
             (pSurface->SurfObj.sizlBitmap.cx == pdc->dclevel.sizl.cx &&
              pSurface->SurfObj.sizlBitmap.cy == pdc->dclevel.sizl.cy) )
            return TRUE;

        pdc->dclevel.sizl.cx = pSurface->SurfObj.sizlBitmap.cx;
        pdc->dclevel.sizl.cy = pSurface->SurfObj.sizlBitmap.cy;
    }
    return IntSetDefaultRegion(pdc);
}

/*
* @implemented
*/
BOOL
APIENTRY
NtGdiMakeInfoDC(
    IN HDC hdc,
    IN BOOL bSet)
{
    BOOL Ret;
    PDC pdc = DC_LockDc(hdc);
    if (pdc)
    {
        Ret = MakeInfoDC(pdc, bSet);
        DC_UnlockDc(pdc);
        return Ret;
    }
    return FALSE;
}


HDC FASTCALL
IntGdiCreateDC(
    PUNICODE_STRING Driver,
    PUNICODE_STRING pustrDevice,
    PVOID pUMdhpdev,
    CONST PDEVMODEW pdmInit,
    BOOL CreateAsIC)
{
    HDC hdc;

    hdc = GreOpenDCW(pustrDevice,
                     pdmInit,
                     NULL,
                     CreateAsIC ? DCTYPE_INFO :
                          (Driver ? DCTYPE_DIRECT : DCTYPE_DIRECT),
                     TRUE,
                     NULL,
                     NULL,
                     pUMdhpdev);

    return hdc;
}

HDC FASTCALL
IntGdiCreateDisplayDC(HDEV hDev, ULONG DcType, BOOL EmptyDC)
{
    HDC hDC;
    UNIMPLEMENTED;

    if (DcType == DCTYPE_MEMORY)
        hDC = GreCreateCompatibleDC(NULL, FALSE);
    else
        hDC = IntGdiCreateDC(NULL, NULL, NULL, NULL, (DcType == DCTYPE_INFO));

    return hDC;
}

/*
 * GreSetDCOrg for a window DC whose binding USER changed: from another process or the frame timer, which
 * DC_LockDc refuses for a DC that a process owns. Only kernel fields of the DC are set.
 */
BOOL
NTAPI
GreRedirSetDCOrg(
    _In_ HDC hdc,
    _In_ LONG x,
    _In_ LONG y,
    _In_opt_ PRECTL prcl)
{
    PDC pdc = DC_LockDcAnyOwner(hdc);

    if (!pdc)
        return FALSE;
    pdc->ptlDCOrig.x = x;
    pdc->ptlDCOrig.y = y;
    pdc->ptlFillOrigin.x = pdc->dclevel.ptlBrushOrigin.x + x;
    pdc->ptlFillOrigin.y = pdc->dclevel.ptlBrushOrigin.y + y;
    if (prcl)
        pdc->erclWindow = *prcl;
    DC_UnlockDc(pdc);
    return TRUE;
}

/* A redirected window DC: where its surface's pixel 0, 0 is on the screen (the system region is in screen coordinates) */
VOID
NTAPI
GreRedirSetScreenOrg(
    _In_ HDC hdc,
    _In_ LONG x,
    _In_ LONG y)
{
    PDC pdc = DC_LockDcAnyOwner(hdc);

    if (!pdc)
        return;
    pdc->ptlRedirScreen.x = x;
    pdc->ptlRedirScreen.y = y;
    DC_UnlockDc(pdc);
}

/*
 * Binds a window DC to a redirection surface (ntuser/redir.c), or with psurf NULL back to the screen.
 * pvRedir is USER's record for the window; *ppvOld gets the record the DC had (USER keeps the
 * references). The DC stays DCTYPE_DIRECT; DC_REDIRECTION makes it draw like a memory DC into the surface.
 * Called from any process and from the frame timer: the DC's user-mode attributes (pdcattr, memory of
 * the process that owns the DC) are not touched here (DC_REDIR_ATTRDIRTY, applied by DC_LockDc).
 */
ULONG
NTAPI
GreRedirBindDC(
    _In_ HDC hdc,
    _In_opt_ PVOID pvRedir,
    _In_opt_ PSURFACE psurf,
    _Out_ PVOID *ppvOld)
{
    PDC pdc;

    *ppvOld = NULL;
    /* Fails for a DC another process holds locked for long: the caller keeps the binding and tries again */
    pdc = DC_LockDcAnyOwner(hdc);
    if (!pdc)
        return GreIsHandleValidAnyOwner(hdc) ? REDIRBIND_BUSY : REDIRBIND_GONE;
    if (pdc->dctype != DCTYPE_DIRECT)
    {
        DC_UnlockDc(pdc);
        return REDIRBIND_GONE;
    }

    *ppvOld = DC_REDIR_TRACKS(pdc) ? pdc->pvRedir : NULL;
    RECTL_vSetEmptyRect(&pdc->rclRedirDraw);
    /* A mirror binding ends where a surface is bound (its record reference is the one the code below moves or drops) */
    if (psurf && (pdc->fs & DC_REDIR_MIRROR))
        pdc->fs &= ~DC_REDIR_MIRROR;
    if (psurf)
    {
        /* The DC takes its own reference on the surface (by pointer: the handle has no owner) */
        DC_vSelectSurface(pdc, psurf);
        pdc->dclevel.sizl = pdc->dclevel.pSurface->SurfObj.sizlBitmap;
        pdc->fs |= DC_REDIRECTION | DC_DIRTY_RAO | DC_REDIR_ATTRDIRTY;

        /* And on the record, which it marks dirty until it is bound elsewhere or freed */
        if (pvRedir != *ppvOld)
        {
            if (pvRedir)
                UserRedirAddRef(pvRedir);
            if (*ppvOld)
                UserRedirDcRelease(*ppvOld);
        }
        pdc->pvRedir = pvRedir;
    }
    else if (pdc->fs & DC_REDIRECTION)
    {
        pdc->fs &= ~DC_REDIRECTION;
        pdc->fs |= DC_REDIR_ATTRDIRTY;
        if (pdc->pvRedir)
            UserRedirDcRelease(pdc->pvRedir);
        pdc->pvRedir = NULL;
        /* The screen again (drops the DC's reference on the surface) */
        DC_vUpdateDCSurface(pdc);
    }
    DC_UnlockDc(pdc);
    return REDIRBIND_OK;
}

/*
 * Binds the screen DC of a window of a higher integrity level to the window's redirection record (mirror binding), or with
 * pvRedir NULL ends it. The DC stays a screen DC in every respect (its surface, its visible region, what it reads); only
 * what a drawing primitive just wrote on the screen is copied into the window's surface (GreRedirMirrorDrawn).
 * REDIRBIND_BUSY (also for a DC that is bound to a surface): nothing changed, the caller falls back.
 */
ULONG
NTAPI
GreRedirBindLowDC(
    _In_ HDC hdc,
    _In_opt_ PVOID pvRedir,
    _In_ LONG x,
    _In_ LONG y)
{
    PDC pdc;
    PVOID pvOld;

    pdc = DC_LockDcAnyOwner(hdc);
    if (!pdc)
        return GreIsHandleValidAnyOwner(hdc) ? REDIRBIND_BUSY : REDIRBIND_GONE;
    if (pdc->dctype != DCTYPE_DIRECT)
    {
        DC_UnlockDc(pdc);
        return REDIRBIND_GONE;
    }
    if (pdc->fs & DC_REDIRECTION)
    {
        DC_UnlockDc(pdc);
        return REDIRBIND_BUSY;
    }

    pvOld = (pdc->fs & DC_REDIR_MIRROR) ? pdc->pvRedir : NULL;
    RECTL_vSetEmptyRect(&pdc->rclRedirDraw);
    RECTL_vSetEmptyRect(&pdc->rclMirrorWant);
    pdc->bMirrorExact = FALSE;
    if (pvRedir)
    {
        if (pvRedir != pvOld)
        {
            UserRedirAddRef(pvRedir);
            if (pvOld)
                UserRedirDcRelease(pvOld);
            /* Which windows over it the visible region leaves in is not known until USER computes it (GreRedirSetMirrorForeign): all of the screen may be */
            pdc->rclMirrorForeign.left = MINLONG;
            pdc->rclMirrorForeign.top = MINLONG;
            pdc->rclMirrorForeign.right = MAXLONG;
            pdc->rclMirrorForeign.bottom = MAXLONG;
        }
        pdc->pvRedir = pvRedir;
        pdc->fs |= DC_REDIR_MIRROR;
        /* Where the window (its surface's pixel 0, 0) is on the screen; USER keeps it up to date when the window moves */
        pdc->ptlRedirScreen.x = x;
        pdc->ptlRedirScreen.y = y;
    }
    else if (pdc->fs & DC_REDIR_MIRROR)
    {
        pdc->fs &= ~DC_REDIR_MIRROR;
        if (pdc->pvRedir)
            UserRedirDcRelease(pdc->pvRedir);
        pdc->pvRedir = NULL;
    }
    DC_UnlockDc(pdc);
    return REDIRBIND_OK;
}

/*
 * USER, with a new visible region of a mirror DC: the bounds on the screen of the windows over its window that the region
 * does not take out. Their pixels are on the screen there, and a primitive that does not give its exact rectangle does
 * not copy them into the surface (GreRedirMirrorDrawn).
 */
VOID
NTAPI
GreRedirSetMirrorForeign(
    _In_ HDC hdc,
    _In_ const RECTL *prcl)
{
    PDC pdc;

    pdc = DC_LockDcAnyOwner(hdc);
    if (!pdc)
        return;
    pdc->rclMirrorForeign = *prcl;
    RECTL_vMakeWellOrdered(&pdc->rclMirrorForeign);
    DC_UnlockDc(pdc);
}

/* Copies cx x cy of a redirection surface, from xSrc, ySrc, to hdcDest at 0, 0 (PrintWindow) */
BOOL
NTAPI
GreRedirCopyToDC(
    _In_ PSURFACE psurf,
    _In_ HDC hdcDest,
    _In_ LONG xSrc,
    _In_ LONG ySrc,
    _In_ LONG cx,
    _In_ LONG cy)
{
    HDC hdcMem;
    PDC pdc;
    PREGION prgn;
    BOOL bRet = FALSE;

    hdcMem = GreCreateCompatibleDC(NULL, FALSE);
    if (!hdcMem)
        return FALSE;

    /* By pointer: the surface handle has no owner a process matches */
    pdc = psurf ? DC_LockDc(hdcMem) : NULL;
    if (pdc)
    {
        /* A reference of its own, without the one-DC mark of a selected bitmap */
        DC_vSelectSurface(pdc, psurf);
        pdc->dclevel.sizl = psurf->SurfObj.sizlBitmap;
        pdc->fs |= DC_DIRTY_RAO;
        DC_UnlockDc(pdc);

        prgn = IntSysCreateRectpRgn(0, 0, psurf->SurfObj.sizlBitmap.cx, psurf->SurfObj.sizlBitmap.cy);
        if (prgn)
        {
            GdiSelectVisRgn(hdcMem, prgn);
            REGION_Delete(prgn);
            bRet = NtGdiBitBlt(hdcDest, 0, 0, cx, cy, hdcMem, xSrc, ySrc, SRCCOPY, CLR_INVALID, 0);
        }

        pdc = DC_LockDc(hdcMem);
        if (pdc)
        {
            DC_vSelectSurface(pdc, NULL);
            DC_UnlockDc(pdc);
        }
    }
    IntGdiDeleteDC(hdcMem, TRUE);
    return bRet;
}

