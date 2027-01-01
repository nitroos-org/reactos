/*
 * PROJECT:     ReactOS win32k
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Per-pixel alpha for GDI output to "glass" windows
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Programs written for the Desktop Window Manager (Firefox and Chromium popups, shaped
 * by DwmExtendFrameIntoClientArea) draw premultiplied ARGB with an ordinary BitBlt of a
 * 32 bpp DIB section into the window and expect the compositor to blend the window with
 * what lies below. There is no compositor here, so the pixels would land with their
 * alpha ignored, and every transparent pixel (rounded corners, the shadow margin of a
 * panel) would show as black.
 *
 * For a window marked as glass (user32 NitroSetWindowGlass, called by dwmapi), a copy
 * of a 32 bpp DIB section onto its DC that has pixels with alpha below 255 is blended
 * over a snapshot of the screen as it was before the window drew anything, not over
 * the previous contents of the window, so that repeated paints do not accumulate.
 * The snapshot is taken when the window is shown, before it is visible (on the desktop
 * that has the input), or else at the first such copy after the window's rectangle
 * changed, and dropped when the window is hidden or destroyed. Where the window next below it draws into its
 * surface, the snapshot takes what that window shows now, and the glass window paints there (GlassBackdropRefresh).
 *
 * A window that extends the frame into the top of its client area (DwmExtendFrameIntoClientArea with a top margin
 * only) is glass for that strip only, over a backdrop of one colour instead of a snapshot of the screen (the strip
 * of its frame, the colour DwmGetColorizationColor answers). Its child windows that draw over the strip share it.
 * Programs draw the frame into a bitmap of their own and copy that: where the copy meets the strip, pixels with
 * alpha are blended over the frame, black that GDI drew (no alpha) shows the frame, and any other colour that GDI
 * drew is kept; what is outside the strip is copied as it is.
 *
 * A fill with black on such a window (the way programs clear a sheet of glass: black that GDI draws there has alpha 0
 * and is transparent with the Desktop Window Manager) draws the snapshot instead (GlassBackdropFill).
 *
 * UpdateLayeredWindow(ULW_ALPHA) has the same need: each call replaces the content of
 * the window, blended once with what is below it, not with what the window showed after
 * the previous call. It takes the same snapshot (GlassBackdropPrepare, before the window
 * moves or draws) and reads it back as the base of the blend (GlassBackdropCopyTo).
 */

#include <win32k.h>

#define GLASS_TAG 'gsLG'
#define GLASS_MAX_ENTRIES 8
#define GLASS_MAX_PIXELS (16 * 1024 * 1024)
#define GLASS_MAX_DECORS 32
/* The picture under a strip: 1M pixels (4 MB) is far above any caption strip (an 8K wide screen by 128) */
#define GLASS_MAX_DECOR_PIXELS (1024 * 1024)

/* The colour that the strip of a window's frame has, opaque BGRX: the colour dwmapi answers from DwmGetColorizationColor */
#define GLASS_FRAME_COLOR 0xFF006FC7

typedef struct _GLASS_BACKDROP
{
    LIST_ENTRY Entry;
    HWND hwnd;
    RECTL rcWnd;        /* the window, in screen coordinates */
    SURFACE *psurf;     /* the size of rcWnd (GreRedirAllocSurface: no process can use its handle); NULL for a mark that the window is hidden */
} GLASS_BACKDROP, *PGLASS_BACKDROP;

/*
 * What a program has put under the strip of its frame: the buttons of the caption (dwmapi draws them, see
 * DwmDefWindowProc), at the size of the strip, from its top left corner.
 */
typedef struct _GLASS_DECOR
{
    LIST_ENTRY Entry;
    HWND hwnd;
    LONG cx, cy;
    ULONG Pixels[1];
} GLASS_DECOR, *PGLASS_DECOR;

static LIST_ENTRY gDecorList = { &gDecorList, &gDecorList };
static LIST_ENTRY gGlassList = { &gGlassList, &gGlassList };
static FAST_MUTEX gGlassLock;
static BOOLEAN gGlassInit;

VOID
NTAPI
GlassBackdropInit(VOID)
{
    ExInitializeFastMutex(&gGlassLock);
    gGlassInit = TRUE;
}

static
VOID
GlassFreeEntry(PGLASS_BACKDROP pbk)
{
    RemoveEntryList(&pbk->Entry);
    if (pbk->psurf)
        GreRedirDeleteSurface(pbk->psurf);
    ExFreePoolWithTag(pbk, GLASS_TAG);
}

/* The window is shown, hidden, destroyed or no longer glass: the next copy takes a new snapshot */
VOID
NTAPI
GlassBackdropDrop(HWND hwnd)
{
    PLIST_ENTRY pe;

    if (!gGlassInit)
        return;

    ExAcquireFastMutex(&gGlassLock);
    for (pe = gGlassList.Flink; pe != &gGlassList; pe = pe->Flink)
    {
        PGLASS_BACKDROP pbk = CONTAINING_RECORD(pe, GLASS_BACKDROP, Entry);
        if (pbk->hwnd == hwnd)
        {
            GlassFreeEntry(pbk);
            break;
        }
    }
    ExReleaseFastMutex(&gGlassLock);
}

/*
 * The glass window is hidden: its snapshot is dropped, and a mark takes its place until the window is shown (or
 * destroyed, or no longer glass), so that a blend onto its DC in between (a program that keeps its DC and
 * copies to the hidden window) does not take a snapshot of the screen that the next show drops again.
 */
VOID
NTAPI
GlassBackdropHide(HWND hwnd)
{
    PLIST_ENTRY pe;
    PGLASS_BACKDROP pbk;
    ULONG cEntries = 0;

    if (!gGlassInit)
        return;

    ExAcquireFastMutex(&gGlassLock);
    for (pe = gGlassList.Flink; pe != &gGlassList; pe = pe->Flink)
    {
        pbk = CONTAINING_RECORD(pe, GLASS_BACKDROP, Entry);
        if (pbk->hwnd == hwnd)
        {
            GlassFreeEntry(pbk);
            break;
        }
    }
    for (pe = gGlassList.Flink; pe != &gGlassList; pe = pe->Flink)
        cEntries++;
    if (cEntries >= GLASS_MAX_ENTRIES)
        GlassFreeEntry(CONTAINING_RECORD(gGlassList.Blink, GLASS_BACKDROP, Entry));

    pbk = ExAllocatePoolWithTag(PagedPool, sizeof(*pbk), GLASS_TAG);
    if (pbk)
    {
        RtlZeroMemory(pbk, sizeof(*pbk));
        pbk->hwnd = hwnd;
        InsertHeadList(&gGlassList, &pbk->Entry);
    }
    ExReleaseFastMutex(&gGlassLock);
}

/* Called with the lock held: the window is marked as hidden by GlassBackdropHide */
static
BOOL
GlassIsHidden(HWND hwnd)
{
    PLIST_ENTRY pe;

    for (pe = gGlassList.Flink; pe != &gGlassList; pe = pe->Flink)
    {
        PGLASS_BACKDROP pbk = CONTAINING_RECORD(pe, GLASS_BACKDROP, Entry);

        if (pbk->hwnd == hwnd)
            return pbk->psurf == NULL;
    }
    return FALSE;
}

/* 32 bpp, bytes B, G, R and a fourth one: the screen (device managed, no bits to read), and a DIB section */
static
BOOL
GlassIsBgr32(SURFACE *psurf, BOOL bNeedBits)
{
    PPALETTE ppal = psurf->ppal;

    if (psurf->SurfObj.iBitmapFormat != BMF_32BPP || (bNeedBits && psurf->SurfObj.pvScan0 == NULL) || ppal == NULL ||
        (ppal->flFlags & PAL_INDEXED))
    {
        return FALSE;
    }
    if (ppal->flFlags & PAL_BGR)
        return TRUE;
    return (ppal->flFlags & PAL_BITFIELDS) &&
           ppal->RedMask == 0x00FF0000 && ppal->GreenMask == 0x0000FF00 && ppal->BlueMask == 0x000000FF;
}

/* Called with the lock held; the snapshot of the window rectangle, or NULL */
static
PGLASS_BACKDROP
GlassGetBackdrop(
    HWND hwnd,
    const RECTL *prcWnd,
    PPDEVOBJ ppdev,
    SURFACE *psurfScreen,
    BOOL bSolid)
{
    PLIST_ENTRY pe;
    PGLASS_BACKDROP pbk = NULL, pbkOld = NULL;
    ULONG cEntries = 0;
    SIZEL sizl;
    RECTL rcCopy, rcDst, rcScreen, rcKeep;
    POINTL ptlSrc;
    SURFACE *psurfBk;
    BOOL bOk;

    for (pe = gGlassList.Flink; pe != &gGlassList; pe = pe->Flink)
    {
        PGLASS_BACKDROP p = CONTAINING_RECORD(pe, GLASS_BACKDROP, Entry);
        if (p->hwnd == hwnd && p->psurf == NULL)
        {
            /* The mark of a hidden window: this caller wants a snapshot anyway (GlassBlendSource does not ask) */
            GlassFreeEntry(p);
            break;
        }
        cEntries++;
        if (p->hwnd == hwnd)
        {
            if (RtlEqualMemory(&p->rcWnd, prcWnd, sizeof(RECTL)))
                return p;
            pbkOld = p;
            break;
        }
    }
    /*
     * The window was moved or resized after it drew (Gecko shows a popup at one size and grows it once its
     * content is laid out). What is on the screen under the old rectangle is no longer the backdrop: the window
     * painted there, and the resize erases it. The old snapshot stays valid for the part of the rectangle that
     * both have in common, and only the rest is read from the screen.
     */
    if (pbkOld)
    {
        RemoveEntryList(&pbkOld->Entry);
        cEntries--;
    }
    if (cEntries >= GLASS_MAX_ENTRIES)
        GlassFreeEntry(CONTAINING_RECORD(gGlassList.Blink, GLASS_BACKDROP, Entry));

    sizl.cx = prcWnd->right - prcWnd->left;
    sizl.cy = prcWnd->bottom - prcWnd->top;
    if (sizl.cx <= 0 || sizl.cy <= 0 || (ULONGLONG)sizl.cx * sizl.cy > GLASS_MAX_PIXELS)
        goto fail;

    psurfBk = GreRedirAllocSurface(sizl.cx, sizl.cy, 0);
    if (!psurfBk)
        goto fail;

    if (bSolid)
    {
        /* A strip of the frame: one colour, there is no screen to read */
        LONG xs, ys;

        for (ys = 0; ys < sizl.cy; ys++)
        {
            ULONG *pul = (ULONG *)((PBYTE)psurfBk->SurfObj.pvScan0 + ys * psurfBk->SurfObj.lDelta);

            for (xs = 0; xs < sizl.cx; xs++)
                pul[xs] = GLASS_FRAME_COLOR;
        }
        for (pe = gDecorList.Flink; pe != &gDecorList; pe = pe->Flink)
        {
            PGLASS_DECOR pd = CONTAINING_RECORD(pe, GLASS_DECOR, Entry);

            if (pd->hwnd == hwnd)
            {
                LONG cyCopy = min(sizl.cy, pd->cy), cxCopy = min(sizl.cx, pd->cx);

                for (ys = 0; ys < cyCopy; ys++)
                {
                    ULONG *pul = (ULONG *)((PBYTE)psurfBk->SurfObj.pvScan0 + ys * psurfBk->SurfObj.lDelta);

                    RtlCopyMemory(pul, &pd->Pixels[(SIZE_T)ys * pd->cx], cxCopy * sizeof(ULONG));
                }
                break;
            }
        }
        goto have_bitmap;
    }

    /* What is on the screen now, the part of the window that is on it; the pointer is taken off while it is read */
    rcScreen.left = rcScreen.top = 0;
    rcScreen.right = psurfScreen->SurfObj.sizlBitmap.cx;
    rcScreen.bottom = psurfScreen->SurfObj.sizlBitmap.cy;
    bOk = RECTL_bIntersectRect(&rcCopy, prcWnd, &rcScreen);
    if (bOk)
    {
        rcDst.left = rcCopy.left - prcWnd->left;
        rcDst.top = rcCopy.top - prcWnd->top;
        rcDst.right = rcCopy.right - prcWnd->left;
        rcDst.bottom = rcCopy.bottom - prcWnd->top;
        ptlSrc.x = rcCopy.left;
        ptlSrc.y = rcCopy.top;
        MouseSafetyOnDrawStart(ppdev, rcCopy.left, rcCopy.top, rcCopy.right, rcCopy.bottom);
        bOk = EngCopyBits(&psurfBk->SurfObj, &psurfScreen->SurfObj, NULL, NULL, &rcDst, &ptlSrc);
        MouseSafetyOnDrawEnd(ppdev);
    }

    /* Overlay the part that the previous snapshot covers (same screen coordinates) */
    if (bOk && pbkOld && RECTL_bIntersectRect(&rcKeep, &pbkOld->rcWnd, prcWnd))
    {
        rcDst.left = rcKeep.left - prcWnd->left;
        rcDst.top = rcKeep.top - prcWnd->top;
        rcDst.right = rcKeep.right - prcWnd->left;
        rcDst.bottom = rcKeep.bottom - prcWnd->top;
        ptlSrc.x = rcKeep.left - pbkOld->rcWnd.left;
        ptlSrc.y = rcKeep.top - pbkOld->rcWnd.top;
        EngCopyBits(&psurfBk->SurfObj, &pbkOld->psurf->SurfObj, NULL, NULL, &rcDst, &ptlSrc);
    }
    if (!bOk)
    {
        GreRedirDeleteSurface(psurfBk);
        goto fail;
    }

have_bitmap:
    pbk = ExAllocatePoolWithTag(PagedPool, sizeof(*pbk), GLASS_TAG);
    if (!pbk)
    {
        GreRedirDeleteSurface(psurfBk);
        goto fail;
    }
    pbk->hwnd = hwnd;
    pbk->rcWnd = *prcWnd;
    pbk->psurf = psurfBk;
    InsertHeadList(&gGlassList, &pbk->Entry);
    if (pbkOld)
    {
        GreRedirDeleteSurface(pbkOld->psurf);
        ExFreePoolWithTag(pbkOld, GLASS_TAG);
    }
    return pbk;

fail:
    if (pbkOld)
    {
        GreRedirDeleteSurface(pbkOld->psurf);
        ExFreePoolWithTag(pbkOld, GLASS_TAG);
    }
    return NULL;
}

/*
 * The rectangle of the glass of a DC in the coordinates of what the DC draws on: the screen, or the surface of the
 * window when the DC draws into one (the strip of a window that has a surface).
 */
VOID
NTAPI
GlassGetDcRect(PDC pdc, RECTL *prcOut)
{
    *prcOut = pdc->rclGlass;
    if (pdc->fs & DC_REDIRECTION)
        RECTL_vOffsetRect(prcOut, -pdc->ptlRedirScreen.x, -pdc->ptlRedirScreen.y);
}

/*
 * A copy of a 32 bpp DIB section (the source rectangle) to the screen (the destination rectangle) on the DC of a
 * glass window. When the source has pixels that are not opaque, returns TRUE with a surface that holds the blended
 * pixels, to be copied instead of the source, with the source's palette; release it with GlassBlendDone. The device
 * lock is held, as for the copy itself.
 */
BOOL
NTAPI
GlassBlendSource(
    PDC pdc,
    SURFACE *psurfDest,
    SURFACE *psurfSrc,
    const RECTL *prcDest,
    const RECTL *prcSrc,
    SURFACE **ppsurfOut)
{
    LONG cx = prcDest->right - prcDest->left, cy = prcDest->bottom - prcDest->top, x, y;
    BOOL bTranslucent = FALSE;
    PGLASS_BACKDROP pbk;
    SURFACE *psurfBk, *psurfOut;
    RECTL rcBl, rcGlass;
    BOOL bStrip = pdc->bGlassStrip;

    GlassGetDcRect(pdc, &rcGlass);

    /*
     * The strip of a frame is blended where the copy overlaps it, whatever the source is (a program draws the frame
     * into a bitmap of its own first, and copies that), and the rest of the copy is drawn as it is.
     */
    if (!gGlassInit || !pdc->hwndGlass || cx <= 0 || cy <= 0 ||
        (!psurfSrc->hSecure && !bStrip) || !GlassIsBgr32(psurfSrc, TRUE) || !GlassIsBgr32(psurfDest, FALSE) ||
        prcSrc->right - prcSrc->left != cx || prcSrc->bottom - prcSrc->top != cy ||
        prcSrc->left < 0 || prcSrc->top < 0 ||
        prcSrc->right > psurfSrc->SurfObj.sizlBitmap.cx || prcSrc->bottom > psurfSrc->SurfObj.sizlBitmap.cy)
    {
        return FALSE;
    }
    if (bStrip)
    {
        if (!RECTL_bIntersectRect(&rcBl, prcDest, &rcGlass))
            return FALSE;
    }
    else
    {
        if (prcDest->left < rcGlass.left || prcDest->top < rcGlass.top ||
            prcDest->right > rcGlass.right || prcDest->bottom > rcGlass.bottom)
        {
            return FALSE;
        }
        rcBl = *prcDest;
    }

    for (y = rcBl.top - prcDest->top; y < rcBl.bottom - prcDest->top && !bTranslucent; y++)
    {
        const BYTE *pj = (const BYTE *)psurfSrc->SurfObj.pvScan0 + (prcSrc->top + y) * psurfSrc->SurfObj.lDelta + prcSrc->left * 4;
        for (x = rcBl.left - prcDest->left; x < rcBl.right - prcDest->left; x++)
        {
            if (pj[x * 4 + 3] != 0xFF)
            {
                bTranslucent = TRUE;
                break;
            }
        }
    }
    if (!bTranslucent)
        return FALSE;

    ExAcquireFastMutex(&gGlassLock);
    /* A hidden window shows nothing: the copy is drawn as it is, and no snapshot is taken that the next show drops */
    if (GlassIsHidden(pdc->hwndGlass))
    {
        ExReleaseFastMutex(&gGlassLock);
        return FALSE;
    }
    pbk = GlassGetBackdrop(pdc->hwndGlass, &rcGlass, pdc->ppdev, psurfDest, pdc->bGlassStrip);
    if (!pbk)
    {
        ExReleaseFastMutex(&gGlassLock);
        return FALSE;
    }
    psurfBk = pbk->psurf;

    psurfOut = GreRedirAllocSurface(cx, cy, BMF_NOZEROINIT);
    if (!psurfOut)
    {
        ExReleaseFastMutex(&gGlassLock);
        return FALSE;
    }

    /* source + backdrop * (255 - alpha) / 255, on every byte (the pixels are premultiplied) */
    for (y = 0; y < cy; y++)
    {
        const BYTE *pjSrc = (const BYTE *)psurfSrc->SurfObj.pvScan0 + (prcSrc->top + y) * psurfSrc->SurfObj.lDelta + prcSrc->left * 4;
        const BYTE *pjBk = (const BYTE *)psurfBk->SurfObj.pvScan0 +
                           (prcDest->top + y - pbk->rcWnd.top) * psurfBk->SurfObj.lDelta +
                           (prcDest->left - pbk->rcWnd.left) * 4;
        BYTE *pjOut = (BYTE *)psurfOut->SurfObj.pvScan0 + y * psurfOut->SurfObj.lDelta;
        BOOL bRow = prcDest->top + y >= rcBl.top && prcDest->top + y < rcBl.bottom;

        for (x = 0; x < cx; x++)
        {
            UINT a = pjSrc[x * 4 + 3], inv = 255 - a, c;
            INT i;

            if (bStrip && (!bRow || prcDest->left + x < rcBl.left || prcDest->left + x >= rcBl.right))
            {
                /* outside the strip: as it is */
                RtlCopyMemory(pjOut + x * 4, pjSrc + x * 4, 4);
                continue;
            }
            if (bStrip && a == 0)
            {
                /*
                 * What GDI drew has no alpha: black is the transparent glass, any other colour is what it is
                 * (the alpha of a program that draws with alpha is not zero where it draws).
                 */
                if (pjSrc[x * 4] || pjSrc[x * 4 + 1] || pjSrc[x * 4 + 2])
                    RtlCopyMemory(pjOut + x * 4, pjSrc + x * 4, 3);
                else
                    RtlCopyMemory(pjOut + x * 4, pjBk + x * 4, 3);
                pjOut[x * 4 + 3] = 0xFF;
                continue;
            }
            for (i = 0; i < 3; i++)
            {
                c = pjSrc[x * 4 + i] + (pjBk[x * 4 + i] * inv + 127) / 255;
                pjOut[x * 4 + i] = c > 255 ? 255 : (BYTE)c;
            }
            pjOut[x * 4 + 3] = 0xFF;
        }
    }
    ExReleaseFastMutex(&gGlassLock);

    /* The pixels have the layout of the source: the palette that describes it goes with them */
    if (psurfOut->ppal)
        PALETTE_ShareUnlockPalette(psurfOut->ppal);
    *(PPALETTE *)&psurfOut->ppal = psurfSrc->ppal;
    GDIOBJ_vReferenceObjectByPointer(&psurfOut->ppal->BaseObject);

    *ppsurfOut = psurfOut;
    return TRUE;
}

/*
 * A fill with black (PatBlt with a black solid brush, or BLACKNESS) on the DC of a glass window: the destination
 * rectangle (screen coordinates). With the Desktop Window Manager what GDI draws into a sheet of glass has alpha 0, and
 * black with alpha 0 is transparent, so programs clear such a window with a black brush (Firefox does, after it shows a
 * panel again and before it copies the panel's pixels). Returns TRUE with a surface of the size of the destination that
 * holds the snapshot of what is below it, to be copied instead of the fill, with no colour translation; release it
 * with GlassBlendDone. Taking the snapshot here, when there is none yet, also keeps the black out of it.
 */
BOOL
NTAPI
GlassBackdropFill(
    PDC pdc,
    SURFACE *psurfDest,
    const RECTL *prcDest,
    SURFACE **ppsurfOut)
{
    LONG cx = prcDest->right - prcDest->left, cy = prcDest->bottom - prcDest->top;
    PGLASS_BACKDROP pbk;
    SURFACE *psurfBk, *psurfOut;
    RECTL rcOut, rcGlass;
    POINTL ptlSrc;
    BOOL bOk;

    GlassGetDcRect(pdc, &rcGlass);
    if (!gGlassInit || !pdc->hwndGlass || cx <= 0 || cy <= 0 || !GlassIsBgr32(psurfDest, FALSE) ||
        prcDest->left < rcGlass.left || prcDest->top < rcGlass.top ||
        prcDest->right > rcGlass.right || prcDest->bottom > rcGlass.bottom)
    {
        return FALSE;
    }

    ExAcquireFastMutex(&gGlassLock);
    if (GlassIsHidden(pdc->hwndGlass))
    {
        ExReleaseFastMutex(&gGlassLock);
        return FALSE;
    }
    pbk = GlassGetBackdrop(pdc->hwndGlass, &rcGlass, pdc->ppdev, psurfDest, pdc->bGlassStrip);
    if (!pbk)
    {
        ExReleaseFastMutex(&gGlassLock);
        return FALSE;
    }
    psurfBk = pbk->psurf;

    psurfOut = GreRedirAllocSurface(cx, cy, BMF_NOZEROINIT);
    if (!psurfOut)
    {
        ExReleaseFastMutex(&gGlassLock);
        return FALSE;
    }

    rcOut.left = rcOut.top = 0;
    rcOut.right = cx;
    rcOut.bottom = cy;
    ptlSrc.x = prcDest->left - pbk->rcWnd.left;
    ptlSrc.y = prcDest->top - pbk->rcWnd.top;
    bOk = EngCopyBits(&psurfOut->SurfObj, &psurfBk->SurfObj, NULL, NULL, &rcOut, &ptlSrc);
    ExReleaseFastMutex(&gGlassLock);

    if (!bOk)
    {
        GlassBlendDone(psurfOut);
        return FALSE;
    }
    *ppsurfOut = psurfOut;
    return TRUE;
}

VOID
NTAPI
GlassBlendDone(SURFACE *psurf)
{
    GreRedirDeleteSurface(psurf);
}

/*
 * UpdateLayeredWindow: the snapshot of the screen under the window's rectangle (screen coordinates), taken before
 * the window moves or draws, or kept from the previous call (for the part the rectangles have in common).
 * Returns FALSE when there is none (no device, a screen that is not 32 bpp BGR, too large): the caller then blends
 * on the screen as before.
 */
BOOL
NTAPI
GlassBackdropPrepare(
    HWND hwnd,
    const RECTL *prcWnd)
{
    PPDEVOBJ ppdev;
    SURFACE *psurfScreen;
    BOOL bRet = FALSE;

    if (!gGlassInit || !gpmdev || !(ppdev = gpmdev->ppdevGlobal))
        return FALSE;

    EngAcquireSemaphore(ppdev->hsemDevLock);
    psurfScreen = ppdev->pSurface;
    if (psurfScreen && GlassIsBgr32(psurfScreen, FALSE))
    {
        ExAcquireFastMutex(&gGlassLock);
        bRet = GlassGetBackdrop(hwnd, prcWnd, ppdev, psurfScreen, FALSE) != NULL;
        ExReleaseFastMutex(&gGlassLock);
    }
    EngReleaseSemaphore(ppdev->hsemDevLock);
    return bRet;
}

/*
 * A glass window that has a snapshot is moved or resized: the snapshot is made for the new rectangle now, before the
 * window's bits are copied to it. The part that the old and new rectangles share is kept from the old snapshot, the
 * rest is read from the screen, which has not changed yet (once the bits are copied, that part of the screen holds
 * the window's own old pixels and no longer what lies behind it). Without a snapshot there is nothing to keep and
 * nothing is done: the first blend takes it.
 */
VOID
NTAPI
GlassBackdropMove(
    HWND hwnd,
    const RECTL *prcWnd)
{
    PPDEVOBJ ppdev;
    SURFACE *psurfScreen;
    PLIST_ENTRY pe;
    BOOL bHeld = FALSE;

    if (!gGlassInit || !gpmdev || !(ppdev = gpmdev->ppdevGlobal))
        return;

    EngAcquireSemaphore(ppdev->hsemDevLock);
    psurfScreen = ppdev->pSurface;
    if (psurfScreen && GlassIsBgr32(psurfScreen, FALSE))
    {
        ExAcquireFastMutex(&gGlassLock);
        for (pe = gGlassList.Flink; pe != &gGlassList; pe = pe->Flink)
        {
            PGLASS_BACKDROP p = CONTAINING_RECORD(pe, GLASS_BACKDROP, Entry);

            if (p->hwnd == hwnd)
            {
                bHeld = p->psurf != NULL;
                break;
            }
        }
        if (bHeld)
            GlassGetBackdrop(hwnd, prcWnd, ppdev, psurfScreen, FALSE);
        ExReleaseFastMutex(&gGlassLock);
    }
    EngReleaseSemaphore(ppdev->hsemDevLock);
}

/*
 * redir.c: copies the part Rgn (screen coordinates) of the snapshot of the window into the frame buffer of a compose
 * pass, whose pixel 0, 0 is at xFB, yFB on the screen. FALSE: there is no snapshot of exactly this rectangle.
 */
BOOL
NTAPI
GlassBackdropCompose(
    HWND hwnd,
    const RECTL *prcWnd,
    SURFACE *psurfFB,
    LONG xFB,
    LONG yFB,
    PREGION Rgn)
{
    PLIST_ENTRY pe;
    BOOL bRet = FALSE;

    if (!gGlassInit)
        return FALSE;

    ExAcquireFastMutex(&gGlassLock);
    for (pe = gGlassList.Flink; pe != &gGlassList; pe = pe->Flink)
    {
        PGLASS_BACKDROP pbk = CONTAINING_RECORD(pe, GLASS_BACKDROP, Entry);

        if (pbk->hwnd == hwnd && pbk->psurf && RtlEqualMemory(&pbk->rcWnd, prcWnd, sizeof(RECTL)))
        {
            REDIR_LAYER Layer;

            RtlZeroMemory(&Layer, sizeof(Layer));
            Layer.psurf = pbk->psurf;
            Layer.x = prcWnd->left;
            Layer.y = prcWnd->top;
            Layer.Mode = REDIRMODE_COPY;
            bRet = GreRedirComposeLayer(psurfFB, xFB, yFB, &Layer, Rgn);
            break;
        }
    }
    ExReleaseFastMutex(&gGlassLock);
    return bRet;
}

/* Whether there is a snapshot of exactly this rectangle (at most GLASS_MAX_ENTRIES windows have one) */
BOOL
NTAPI
GlassBackdropHas(
    HWND hwnd,
    const RECTL *prcWnd)
{
    PLIST_ENTRY pe;
    BOOL bRet = FALSE;

    if (!gGlassInit)
        return FALSE;

    ExAcquireFastMutex(&gGlassLock);
    for (pe = gGlassList.Flink; pe != &gGlassList && !bRet; pe = pe->Flink)
    {
        PGLASS_BACKDROP pbk = CONTAINING_RECORD(pe, GLASS_BACKDROP, Entry);

        bRet = pbk->hwnd == hwnd && pbk->psurf && RtlEqualMemory(&pbk->rcWnd, prcWnd, sizeof(RECTL));
    }
    ExReleaseFastMutex(&gGlassLock);
    return bRet;
}

/*
 * redir.c: a window below the glass window drew. The part Rgn (screen coordinates) of the snapshot is taken from psurf, the
 * surface of that window, whose pixel 0, 0 is at xSurf, ySurf on the screen. The screen cannot be read for it: the glass
 * window is there. Returns TRUE with the bounds of the pixels that are not what they were (screen coordinates); FALSE:
 * nothing changed, or there is no snapshot of exactly this rectangle.
 */
BOOL
NTAPI
GlassBackdropRefresh(
    HWND hwnd,
    const RECTL *prcWnd,
    SURFACE *psurf,
    LONG xSurf,
    LONG ySurf,
    PREGION Rgn,
    RECTL *prcChanged)
{
    PLIST_ENTRY pe;
    PGLASS_BACKDROP pbk = NULL;
    SURFOBJ *psoBk, *psoSrc = &psurf->SurfObj;
    RECTL rc, rcRow;
    ULONG i;
    LONG x, y;

    RECTL_vSetEmptyRect(prcChanged);
    if (!gGlassInit || !Rgn || psoSrc->iBitmapFormat != BMF_32BPP || !psoSrc->pvScan0)
        return FALSE;

    ExAcquireFastMutex(&gGlassLock);
    for (pe = gGlassList.Flink; pe != &gGlassList; pe = pe->Flink)
    {
        pbk = CONTAINING_RECORD(pe, GLASS_BACKDROP, Entry);
        if (pbk->hwnd == hwnd)
            break;
    }
    if (pe == &gGlassList || !pbk->psurf || !RtlEqualMemory(&pbk->rcWnd, prcWnd, sizeof(RECTL)))
    {
        ExReleaseFastMutex(&gGlassLock);
        return FALSE;
    }

    psoBk = &pbk->psurf->SurfObj;
    for (i = 0; i < Rgn->rdh.nCount; i++)
    {
        /* Where the snapshot and the surface both have pixels; 64-bit, as in GreRedirComposeLayer */
        rc = Rgn->Buffer[i];
        rc.left = max(rc.left, max(prcWnd->left, xSurf));
        rc.top = max(rc.top, max(prcWnd->top, ySurf));
        rc.right = (LONG)min((LONGLONG)min(rc.right, prcWnd->right), (LONGLONG)xSurf + psoSrc->sizlBitmap.cx);
        rc.bottom = (LONG)min((LONGLONG)min(rc.bottom, prcWnd->bottom), (LONGLONG)ySurf + psoSrc->sizlBitmap.cy);

        for (y = rc.top; y < rc.bottom && rc.left < rc.right; y++)
        {
            ULONG *pBk = (ULONG *)((PBYTE)psoBk->pvScan0 + (LONG_PTR)(y - prcWnd->top) * psoBk->lDelta) + (rc.left - prcWnd->left);
            const ULONG *pSrc = (const ULONG *)((PBYTE)psoSrc->pvScan0 + (LONG_PTR)(y - ySurf) * psoSrc->lDelta) + (rc.left - xSurf);
            LONG First = -1, Last = -1;

            for (x = 0; x < rc.right - rc.left; x++)
            {
                if (((pBk[x] ^ pSrc[x]) & 0x00FFFFFF) == 0)
                    continue;
                pBk[x] = pSrc[x];
                if (First < 0)
                    First = x;
                Last = x;
            }
            if (First >= 0)
            {
                RECTL_vSetRect(&rcRow, rc.left + First, y, rc.left + Last + 1, y + 1);
                RECTL_bUnionRect(prcChanged, prcChanged, &rcRow);
            }
        }
    }
    ExReleaseFastMutex(&gGlassLock);
    return !RECTL_bIsEmptyRect(prcChanged);
}

/*
 * Copies the snapshot of the window to a 32 bpp surface of the size of the window (the base of a blend). Only a
 * snapshot of exactly this rectangle is used.
 */
BOOL
NTAPI
GlassBackdropCopyTo(
    HWND hwnd,
    const RECTL *prcWnd,
    SURFACE *psurfDst)
{
    PLIST_ENTRY pe;
    BOOL bRet = FALSE;
    RECTL rcDst;
    POINTL ptlSrc = { 0, 0 };

    if (!gGlassInit || psurfDst->SurfObj.iBitmapFormat != BMF_32BPP || psurfDst->SurfObj.pvScan0 == NULL ||
        psurfDst->SurfObj.sizlBitmap.cx != prcWnd->right - prcWnd->left ||
        psurfDst->SurfObj.sizlBitmap.cy != prcWnd->bottom - prcWnd->top)
    {
        return FALSE;
    }

    rcDst.left = rcDst.top = 0;
    rcDst.right = psurfDst->SurfObj.sizlBitmap.cx;
    rcDst.bottom = psurfDst->SurfObj.sizlBitmap.cy;

    ExAcquireFastMutex(&gGlassLock);
    for (pe = gGlassList.Flink; pe != &gGlassList; pe = pe->Flink)
    {
        PGLASS_BACKDROP pbk = CONTAINING_RECORD(pe, GLASS_BACKDROP, Entry);

        if (pbk->hwnd == hwnd && pbk->psurf && RtlEqualMemory(&pbk->rcWnd, prcWnd, sizeof(RECTL)))
        {
            bRet = EngCopyBits(&psurfDst->SurfObj, &pbk->psurf->SurfObj, NULL, NULL, &rcDst, &ptlSrc);
            break;
        }
    }
    ExReleaseFastMutex(&gGlassLock);
    return bRet;
}

/* The decor of a window is dropped: it is destroyed or not a window with a frame strip any more */
VOID
NTAPI
GlassDecorDrop(HWND hwnd)
{
    PLIST_ENTRY pe;

    if (!gGlassInit)
        return;

    ExAcquireFastMutex(&gGlassLock);
    for (pe = gDecorList.Flink; pe != &gDecorList; pe = pe->Flink)
    {
        PGLASS_DECOR pd = CONTAINING_RECORD(pe, GLASS_DECOR, Entry);

        if (pd->hwnd == hwnd)
        {
            RemoveEntryList(&pd->Entry);
            ExFreePoolWithTag(pd, GLASS_TAG);
            break;
        }
    }
    ExReleaseFastMutex(&gGlassLock);
}

/*
 * The picture under the strip of the frame of the window: the pixels of a 32 bpp DIB section of the calling process
 * (hbm NULL: none). The strip is filled with the colour of the frame first, and the picture is put over it from
 * the top left corner; the next blend onto the strip takes the new picture.
 */
BOOL
NTAPI
GlassDecorSet(HWND hwnd, HBITMAP hbm, LONG cxMax, LONG cyMax)
{
    ULONG cDecor = 0;
    PGLASS_DECOR pd = NULL, pdOld = NULL;
    PLIST_ENTRY pe;
    SURFACE *psurf;
    LONG cx, cy, y, x;
    BOOL bOk = TRUE;

    if (!gGlassInit)
        return FALSE;
    if (hbm)
    {
        if (GreGetObjectOwner(hbm) != GDI_OBJ_HMGR_POWNED)
            return FALSE;
        psurf = SURFACE_ShareLockSurface(hbm);
        if (!psurf)
            return FALSE;
        /* Only what the strip shows is kept: the size of the strip bounds the copy and the pool that holds it */
        cx = min(psurf->SurfObj.sizlBitmap.cx, cxMax);
        cy = min(psurf->SurfObj.sizlBitmap.cy, cyMax);
        if (!psurf->hSecure || !GlassIsBgr32(psurf, TRUE) || cx <= 0 || cy <= 0 || cx > 0x7FFF || cy > 0x7FFF ||
            (ULONGLONG)cx * cy > GLASS_MAX_DECOR_PIXELS)
        {
            SURFACE_ShareUnlockSurface(psurf);
            return FALSE;
        }
        /* charged to the quota of the calling process: a program cannot take the paged pool of the system */
        pd = ExAllocatePoolWithQuotaTag(PagedPool | POOL_QUOTA_FAIL_INSTEAD_OF_RAISE,
                                        FIELD_OFFSET(GLASS_DECOR, Pixels) + (SIZE_T)cx * cy * sizeof(ULONG), GLASS_TAG);
        if (!pd)
        {
            SURFACE_ShareUnlockSurface(psurf);
            return FALSE;
        }
        pd->hwnd = hwnd;
        pd->cx = cx;
        pd->cy = cy;
        _SEH2_TRY
        {
            for (y = 0; y < cy; y++)
            {
                /* the DIB section is top-down in memory or bottom-up: pvScan0 and lDelta say where the row is */
                const ULONG *pul = (const ULONG *)((const BYTE *)psurf->SurfObj.pvScan0 + y * psurf->SurfObj.lDelta);

                for (x = 0; x < cx; x++)
                    pd->Pixels[(SIZE_T)y * cx + x] = pul[x] | 0xFF000000;
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            bOk = FALSE;
        }
        _SEH2_END;
        SURFACE_ShareUnlockSurface(psurf);
        if (!bOk)
        {
            ExFreePoolWithTag(pd, GLASS_TAG);
            return FALSE;
        }
    }

    ExAcquireFastMutex(&gGlassLock);
    for (pe = gDecorList.Flink; pe != &gDecorList; pe = pe->Flink)
    {
        PGLASS_DECOR p = CONTAINING_RECORD(pe, GLASS_DECOR, Entry);

        cDecor++;
        if (p->hwnd == hwnd)
        {
            pdOld = p;
            break;
        }
    }
    /* A window that has none yet gets one only while the list is short: the pictures are paged pool of the system */
    if (pd && !pdOld && cDecor >= GLASS_MAX_DECORS)
    {
        ExReleaseFastMutex(&gGlassLock);
        ExFreePoolWithTag(pd, GLASS_TAG);
        return FALSE;
    }
    if (pdOld)
    {
        RemoveEntryList(&pdOld->Entry);
        ExFreePoolWithTag(pdOld, GLASS_TAG);
    }
    if (pd)
        InsertHeadList(&gDecorList, &pd->Entry);
    /* The strip is made again from the colour and the new picture at the next blend */
    for (pe = gGlassList.Flink; pe != &gGlassList; pe = pe->Flink)
    {
        PGLASS_BACKDROP pbk = CONTAINING_RECORD(pe, GLASS_BACKDROP, Entry);

        if (pbk->hwnd == hwnd)
        {
            GlassFreeEntry(pbk);
            break;
        }
    }
    ExReleaseFastMutex(&gGlassLock);
    return TRUE;
}
