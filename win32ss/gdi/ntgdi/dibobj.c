/*
 * PROJECT:         ReactOS win32 kernel mode subsystem
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            win32ss/gdi/ntgdi/dibobj.c
 * PURPOSE:         Dib object functions
 * PROGRAMMER:
 */

#include <win32k.h>

#define NDEBUG
#include <debug.h>

static const RGBQUAD DefLogPaletteQuads[20] =   /* Copy of Default Logical Palette */
{
    /* rgbBlue, rgbGreen, rgbRed, rgbReserved */
    { 0x00, 0x00, 0x00, 0x00 },
    { 0x00, 0x00, 0x80, 0x00 },
    { 0x00, 0x80, 0x00, 0x00 },
    { 0x00, 0x80, 0x80, 0x00 },
    { 0x80, 0x00, 0x00, 0x00 },
    { 0x80, 0x00, 0x80, 0x00 },
    { 0x80, 0x80, 0x00, 0x00 },
    { 0xc0, 0xc0, 0xc0, 0x00 },
    { 0xc0, 0xdc, 0xc0, 0x00 },
    { 0xf0, 0xca, 0xa6, 0x00 },
    { 0xf0, 0xfb, 0xff, 0x00 },
    { 0xa4, 0xa0, 0xa0, 0x00 },
    { 0x80, 0x80, 0x80, 0x00 },
    { 0x00, 0x00, 0xff, 0x00 },
    { 0x00, 0xff, 0x00, 0x00 },
    { 0x00, 0xff, 0xff, 0x00 },
    { 0xff, 0x00, 0x00, 0x00 },
    { 0xff, 0x00, 0xff, 0x00 },
    { 0xff, 0xff, 0x00, 0x00 },
    { 0xff, 0xff, 0xff, 0x00 }
};

/* Largest BITMAPINFO we ever look at: a V5 header plus a full colour table */
#define CJ_MAX_BITMAPINFO (sizeof(BITMAPV5HEADER) + 256 * sizeof(RGBQUAD))

/* NtGdiCreateDIBSection accepts headers larger than a V5 header (the extra
   bytes are ignored), so it needs a larger, but still fixed, upper bound */
#define CJ_MAX_DIBSECTION_HEADER 4096
#define CJ_MAX_DIBSECTION_INFO (CJ_MAX_DIBSECTION_HEADER + 256 * sizeof(RGBQUAD))

/*
 * Creates a palette for a DIB.
 * cjInfo is the number of valid bytes at pbmi (header + colour table). All reads
 * are bounded by it; colour table entries beyond it are left black.
 * The colour table is read under SEH, so pbmi may also point to user memory.
 */
PPALETTE
NTAPI
CreateDIBPalette(
    _In_ const BITMAPINFO *pbmi,
    _In_ ULONG cjInfo,
    _In_ PDC pdc,
    _In_ ULONG iUsage)
{
    PPALETTE ppal;
    ULONG i, cBitsPixel, cColors, cjHeader, cjTable;
    BOOLEAN bCore;

    /* We need at least a BITMAPCOREHEADER to look at anything */
    if (cjInfo < sizeof(BITMAPCOREHEADER))
    {
        return NULL;
    }

    /* Validate the header size against what we were given */
    cjHeader = pbmi->bmiHeader.biSize;
    if (cjHeader == sizeof(BITMAPCOREHEADER))
    {
        PBITMAPCOREINFO pbci = (PBITMAPCOREINFO)pbmi;
        cBitsPixel = pbci->bmciHeader.bcBitCount;
        bCore = TRUE;
    }
    else if ((cjHeader >= sizeof(BITMAPINFOHEADER)) && (cjHeader <= cjInfo))
    {
        cBitsPixel = pbmi->bmiHeader.biBitCount;
        bCore = FALSE;
    }
    else
    {
        DPRINT1("Invalid biSize %lu (cjInfo %lu)\n", cjHeader, cjInfo);
        return NULL;
    }

    /* Number of bytes available for the colour table / masks */
    cjTable = cjInfo - cjHeader;

    /* Check if the colors are indexed */
    if (cBitsPixel <= 8)
    {
        ULONG cjEntry, cEntries, cjCopy;
        UCHAR abTable[256 * sizeof(RGBQUAD)];

        /* We create a "full" palette */
        cColors = 1 << cBitsPixel;

        /* Allocate the palette */
        ppal = PALETTE_AllocPalette(PAL_INDEXED | PAL_DIBSECTION,
                                    cColors,
                                    NULL,
                                    0,
                                    0,
                                    0);
        if (ppal == NULL)
        {
            DPRINT1("Failed to allocate palette.\n");
            return NULL;
        }

        /* Check if the BITMAPINFO specifies how many colors to use */
        if (!bCore && (pbmi->bmiHeader.biClrUsed != 0))
        {
            /* This is how many colors we can actually process */
            cColors = min(cColors, pbmi->bmiHeader.biClrUsed);
        }

        /* Size of one colour table entry */
        if ((iUsage == DIB_PAL_COLORS) || (iUsage == DIB_PAL_BRUSHHACK))
            cjEntry = sizeof(WORD);
        else if (!bCore)
            cjEntry = sizeof(RGBQUAD);
        else
            cjEntry = sizeof(RGBTRIPLE);

        /* Only process the entries that are within the given info size */
        cEntries = min(cColors, cjTable / cjEntry);
        cjCopy = cEntries * cjEntry;
        ASSERT(cjCopy <= sizeof(abTable));

        /* Capture the colour table, it might be user mode memory */
        _SEH2_TRY
        {
            RtlCopyMemory(abTable, (PCHAR)pbmi + cjHeader, cjCopy);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            cEntries = (ULONG)-1;
        }
        _SEH2_END;

        if (cEntries == (ULONG)-1)
        {
            PALETTE_ShareUnlockPalette(ppal);
            return NULL;
        }

        /* Check how to use the colors */
        if (iUsage == DIB_PAL_COLORS)
        {
            COLORREF crColor;

            /* The colors are an array of WORD indices into the DC palette */
            PWORD pwColors = (PWORD)abTable;

            /* Use the DCs palette or, if no DC is given, the default one */
            PPALETTE ppalDC = pdc ? pdc->dclevel.ppal : gppalDefault;

            if (ppalDC->NumColors == 0)
            {
                PALETTE_ShareUnlockPalette(ppal);
                return NULL;
            }

            /* Loop all color indices in the DIB */
            for (i = 0; i < cEntries; i++)
            {
                /* Get the palette index and handle wraparound when exceeding
                   the number of colors in the DC palette */
                WORD wIndex = pwColors[i] % ppalDC->NumColors;

                /* USe the RGB value from the DC palette */
                crColor = PALETTE_ulGetRGBColorFromIndex(ppalDC, wIndex);
                PALETTE_vSetRGBColorForIndex(ppal, i, crColor);
            }
        }
        else if (iUsage == DIB_PAL_BRUSHHACK)
        {
            /* The colors are an array of WORD indices into the DC palette */
            PWORD pwColors = (PWORD)abTable;

            /* Loop all color indices in the DIB */
            for (i = 0; i < cEntries; i++)
            {
                /* Set the index directly as the RGB color, the real palette
                   containing RGB values will be calculated when the brush is
                   realized */
                PALETTE_vSetRGBColorForIndex(ppal, i, pwColors[i]);
            }

            /* Mark the palette as a brush hack palette */
            ppal->flFlags |= PAL_BRUSHHACK;
        }
//        else if (iUsage == 2)
//        {
            // FIXME: this one is undocumented
//            ASSERT(FALSE);
//        }
        else if (!bCore)
        {
            /* The colors are an array of RGBQUAD values */
            RGBQUAD *prgb = (RGBQUAD*)abTable;

            // FIXME: do we need to handle PALETTEINDEX / PALETTERGB macro?

            for (i = 0; i < cEntries; ++i)
            {
                /* Get the color value and translate it to a COLORREF */
                COLORREF crColor = RGB(prgb[i].rgbRed, prgb[i].rgbGreen, prgb[i].rgbBlue);

                /* Set the RGB value in the palette */
                PALETTE_vSetRGBColorForIndex(ppal, i, crColor);
            }
        }
        else
        {
            /* The colors are an array of RGBTRIPLE values */
            RGBTRIPLE *prgb = (RGBTRIPLE*)abTable;

            /* Loop all color indices in the DIB */
            for (i = 0; i < cEntries; i++)
            {
                /* Get the color value and translate it to a COLORREF */
                RGBTRIPLE rgb = prgb[i];
                COLORREF crColor = RGB(rgb.rgbtRed, rgb.rgbtGreen, rgb.rgbtBlue);

                /* Set the RGB value in the palette */
                PALETTE_vSetRGBColorForIndex(ppal, i, crColor);
            }
        }
    }
    else
    {
        /* This is a bitfield / RGB palette */
        ULONG flRedMask, flGreenMask, flBlueMask;
        ULONG adwMasks[3];
        BOOLEAN bHaveMasks = FALSE;

        /* Check if the DIB contains bitfield values */
        if (!bCore && (pbmi->bmiHeader.biCompression == BI_BITFIELDS))
        {
            /* Check if we have a v4/v5 header */
            if (cjHeader >= sizeof(BITMAPV4HEADER))
            {
                /* The masks are dedicated fields in the header */
                PBITMAPV4HEADER pbmV4Header = (PBITMAPV4HEADER)&pbmi->bmiHeader;
                flRedMask = pbmV4Header->bV4RedMask;
                flGreenMask = pbmV4Header->bV4GreenMask;
                flBlueMask = pbmV4Header->bV4BlueMask;
                bHaveMasks = TRUE;
            }
            else if (cjTable >= sizeof(adwMasks))
            {
                /* The masks are the first 3 values in the DIB color table */
                _SEH2_TRY
                {
                    RtlCopyMemory(adwMasks, (PCHAR)pbmi + cjHeader, sizeof(adwMasks));
                    bHaveMasks = TRUE;
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    bHaveMasks = FALSE;
                }
                _SEH2_END;

                if (!bHaveMasks)
                    return NULL;

                flRedMask = adwMasks[0];
                flGreenMask = adwMasks[1];
                flBlueMask = adwMasks[2];
            }
        }

        if (!bHaveMasks)
        {
            /* Check what bit depth we have. Note: optimization flags are
               calculated in PALETTE_AllocPalette()  */
            if (cBitsPixel == 16)
            {
                /* This is an RGB 555 palette */
                flRedMask = 0x7C00;
                flGreenMask = 0x03E0;
                flBlueMask = 0x001F;
            }
            else
            {
                /* This is an RGB 888 palette */
                flRedMask = 0xFF0000;
                flGreenMask = 0x00FF00;
                flBlueMask = 0x0000FF;
            }
        }

        /* Allocate the bitfield palette */
        ppal = PALETTE_AllocPalette(PAL_BITFIELDS | PAL_DIBSECTION,
                                    0,
                                    NULL,
                                    flRedMask,
                                    flGreenMask,
                                    flBlueMask);
    }

    /* We're done, return the palette */
    return ppal;
}

// Converts a DIB to a device-dependent bitmap
static INT
FASTCALL
IntSetDIBits(
    PDC   DC,
    HBITMAP  hBitmap,
    UINT  StartScan,
    UINT  ScanLines,
    CONST VOID  *Bits,
    ULONG cjMaxBits,
    CONST BITMAPINFO  *bmi,
    ULONG cjInfo,
    UINT  ColorUse)
{
    HBITMAP     SourceBitmap;
    PSURFACE    psurfDst, psurfSrc;
    INT         result = 0;
    RECT		rcDst;
    POINTL		ptSrc;
    EXLATEOBJ	exlo;
    PPALETTE    ppalDIB = 0;
    ULONG cjSizeImage;

    if (!bmi || !Bits) return 0;

    /* We read the BITMAPINFOHEADER fields below, make sure they are valid */
    if ((cjInfo < sizeof(BITMAPINFOHEADER)) ||
        (bmi->bmiHeader.biSize < sizeof(BITMAPINFOHEADER)) ||
        (bmi->bmiHeader.biSize > cjInfo))
    {
        DPRINT1("Invalid bitmap info (cjInfo %lu)\n", cjInfo);
        return 0;
    }

    /* Check for uncompressed formats */
    if ((bmi->bmiHeader.biCompression == BI_RGB) ||
             (bmi->bmiHeader.biCompression == BI_BITFIELDS))
    {
        /* Calculate the image size */
        cjSizeImage = DIB_GetDIBImageBytes(bmi->bmiHeader.biWidth,
                                           ScanLines,
                                           bmi->bmiHeader.biBitCount);
    }
    /* Check if the header provided an image size */
    else if (bmi->bmiHeader.biSizeImage != 0)
    {
        /* Use the given size */
        cjSizeImage = bmi->bmiHeader.biSizeImage;
    }
    else
    {
        /* Compressed format without a size. This is invalid. */
        DPRINT1("Compressed format without a size\n");
        return 0;
    }

    /* Check if the size that we have is ok */
    if ((cjSizeImage > cjMaxBits) || (cjSizeImage == 0))
    {
        DPRINT1("Invalid bitmap size! cjSizeImage = %lu, cjMaxBits = %lu\n",
                cjSizeImage, cjMaxBits);
        return 0;
    }

    SourceBitmap = GreCreateBitmapEx(bmi->bmiHeader.biWidth,
                                     ScanLines,
                                     0,
                                     BitmapFormat(bmi->bmiHeader.biBitCount,
                                                  bmi->bmiHeader.biCompression),
                                     bmi->bmiHeader.biHeight < 0 ? BMF_TOPDOWN : 0,
                                     cjSizeImage,
                                     (PVOID)Bits,
                                     0);
    if (!SourceBitmap)
    {
        DPRINT1("Error: Could not create a bitmap.\n");
        EngSetLastError(ERROR_NO_SYSTEM_RESOURCES);
        return 0;
    }

    psurfDst = SURFACE_ShareLockSurfaceForCaller(hBitmap);
    psurfSrc = SURFACE_ShareLockSurface(SourceBitmap);

    if(!(psurfSrc && psurfDst))
    {
        DPRINT1("Error: Could not lock surfaces\n");
        goto cleanup;
    }

    /* Create a palette for the DIB */
    ppalDIB = CreateDIBPalette(bmi, cjInfo, DC, ColorUse);
    if (!ppalDIB)
    {
        EngSetLastError(ERROR_NO_SYSTEM_RESOURCES);
        goto cleanup;
    }

    /* Initialize EXLATEOBJ */
    EXLATEOBJ_vInitialize(&exlo,
                          ppalDIB,
                          psurfDst->ppal,
                          RGB(0xff, 0xff, 0xff),
                          RGB(0xff, 0xff, 0xff), //DC->pdcattr->crBackgroundClr,
                          0); // DC->pdcattr->crForegroundClr);

    rcDst.top = StartScan;
    rcDst.left = 0;
    rcDst.bottom = rcDst.top + ScanLines;
    rcDst.right = psurfDst->SurfObj.sizlBitmap.cx;
    ptSrc.x = 0;
    ptSrc.y = 0;

    result = IntEngCopyBits(&psurfDst->SurfObj,
                            &psurfSrc->SurfObj,
                            NULL,
                            &exlo.xlo,
                            &rcDst,
                            &ptSrc);
    if(result)
        result = ScanLines;

    EXLATEOBJ_vCleanup(&exlo);

cleanup:
    if (ppalDIB) PALETTE_ShareUnlockPalette(ppalDIB);
    if(psurfSrc) SURFACE_ShareUnlockSurface(psurfSrc);
    if(psurfDst) SURFACE_ShareUnlockSurface(psurfDst);
    GreDeleteObject(SourceBitmap);

    return result;
}

static
HBITMAP
IntGdiCreateMaskFromRLE(
    DWORD Width,
    DWORD Height,
    ULONG Compression,
    const BYTE* Bits,
    DWORD BitsSize,
    BOOL bTopDown)
{
    HBITMAP Mask;
    DWORD x, y;
/* The run length data starts with the first line in memory, which is the bottom line of a bottom-up
   image (DecompressBitmap fills the source surface that way); the mask must mark the same lines */
#define MASK_LINE(_y) (bTopDown ? (_y) : (Height - 1 - (_y)))
    SURFOBJ* SurfObj;
    UINT i = 0;
    BYTE Data, NumPixels;
    UINT ToSkip; /* up to 256: an absolute run of 255 pixels is padded to 256 bytes */

    ASSERT((Compression == BI_RLE8) || (Compression == BI_RLE4));

    /* Create the bitmap */
    Mask = GreCreateBitmapEx(Width, Height, 0, BMF_1BPP, 0, 0, NULL, 0);
    if (!Mask)
        return NULL;

    SurfObj = EngLockSurface((HSURF)Mask);
    if (!SurfObj)
    {
        GreDeleteObject(Mask);
        return NULL;
    }
    ASSERT(SurfObj->pvBits != NULL);

    x = y = 0;

    /* Every code is two bytes: stop when the second one is not there */
    while ((BitsSize >= 2) && (i < BitsSize - 1))
    {
        NumPixels = Bits[i];
        Data = Bits[i + 1];
        i += 2;

        if (NumPixels != 0)
        {
            if ((x + NumPixels) > Width)
                NumPixels = Width - x;

            if (NumPixels == 0)
                continue;

            DIB_1BPP_HLine(SurfObj, x, x + NumPixels, MASK_LINE(y), 1);
            x += NumPixels;
            continue;
        }

        if (Data < 3)
        {
            switch (Data)
            {
                case 0:
                    /* End of line */
                    y++;
                    if (y == Height)
                        goto done;
                    x = 0;
                    break;
                case 1:
                    /* End of file */
                    goto done;
                case 2:
                    /* Jump */
                    if (i >= (BitsSize - 1))
                        goto done;
                    x += Bits[i];
                    if (x > Width)
                        x = Width;
                    y += Bits[i + 1];
                    if (y >= Height)
                        goto done;
                    i += 2;
                    break;
            }
            /* Done for this run */
            continue;
        }

        /* Embedded data into the RLE */
        NumPixels = Data;
        if (Compression == BI_RLE8)
            ToSkip = NumPixels;
        else
            ToSkip = (NumPixels / 2) + (NumPixels & 1);

        if ((i + ToSkip) > BitsSize)
            goto done;
        ToSkip = (ToSkip + 1) & ~1u;

        if ((x + NumPixels) > Width)
            NumPixels = Width - x;

        if (NumPixels != 0)
        {
            DIB_1BPP_HLine(SurfObj, x, x + NumPixels, MASK_LINE(y), 1);
            x += NumPixels;
        }
        i += ToSkip;
    }

done:
    EngUnlockSurface(SurfObj);
    return Mask;
#undef MASK_LINE
}

W32KAPI
INT
APIENTRY
NtGdiSetDIBitsToDeviceInternal(
    IN HDC hDC,
    IN INT XDest,
    IN INT YDest,
    IN DWORD Width,
    IN DWORD Height,
    IN INT XSrc,
    IN INT YSrc,
    IN DWORD StartScan,
    IN DWORD ScanLines,
    IN LPBYTE Bits,
    IN LPBITMAPINFO bmi,
    IN DWORD ColorUse,
    IN UINT cjMaxBits,
    IN UINT cjMaxInfo,
    IN BOOL bTransformCoordinates,
    IN OPTIONAL HANDLE hcmXform)
{
    INT ret;
    PDC pDC = NULL;
    HBITMAP hSourceBitmap = NULL, hMaskBitmap = NULL;
    SURFOBJ *pDestSurf, *pSourceSurf = NULL, *pMaskSurf = NULL;
    SURFACE *pSurf;
    RECTL rcDest;
    POINTL ptSource;
    //INT DIBWidth;
    SIZEL SourceSize;
    EXLATEOBJ exlo;
    PPALETTE ppalDIB = NULL;
    LPBITMAPINFO pbmiSafe;
    PVOID pvBitsSafe;
    BOOL bResult;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOL bRle, bScans;
    INT LinesDrawn = 0;

    if (!Bits || !bmi) return 0;

    /* We need at least a full BITMAPINFOHEADER and some bits. A zero length
       probe is a no-op, so lengths must be checked explicitly. */
    if ((cjMaxInfo < sizeof(BITMAPINFOHEADER)) || (cjMaxBits == 0))
    {
        return 0;
    }

    /* We never need more than a V5 header and a full colour table */
    cjMaxInfo = min(cjMaxInfo, CJ_MAX_BITMAPINFO);

    pbmiSafe = ExAllocatePoolWithTag(PagedPool, cjMaxInfo, 'pmTG');
    if (!pbmiSafe) return 0;

    pvBitsSafe = ExAllocatePoolWithTag(PagedPool, cjMaxBits, TAG_DIB);
    if (!pvBitsSafe)
    {
        ExFreePoolWithTag(pbmiSafe, 'pmTG');
        return 0;
    }

    /* Capture the header and the bits. The bits are used as surface memory
       below, so they must not stay in user memory. */
    _SEH2_TRY
    {
        ProbeForRead(bmi, cjMaxInfo, 1);
        ProbeForRead(Bits, cjMaxBits, 1);
        RtlCopyMemory(pbmiSafe, bmi, cjMaxInfo);
        RtlCopyMemory(pvBitsSafe, Bits, cjMaxBits);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        ret = 0;
        goto Exit;
    }

    bmi = pbmiSafe;
    Bits = pvBitsSafe;

    /* Validate the captured header */
    if ((pbmiSafe->bmiHeader.biSize < sizeof(BITMAPINFOHEADER)) ||
        (pbmiSafe->bmiHeader.biSize > cjMaxInfo) ||
        (pbmiSafe->bmiHeader.biWidth <= 0) ||
        (pbmiSafe->bmiHeader.biHeight == 0) ||
        (pbmiSafe->bmiHeader.biHeight == MINLONG) ||
        ((LONG)ScanLines <= 0))
    {
        ret = 0;
        goto Exit;
    }

    DPRINT("StartScan %d ScanLines %d Bits %p bmi %p ColorUse %d\n"
           "    Height %d Width %d biSizeImage %d\n"
           "    biHeight %d biWidth %d biBitCount %d\n"
           "    XSrc %d YSrc %d XDest %d YDest %d\n",
           StartScan, ScanLines, Bits, bmi, ColorUse,
           Height, Width, bmi->bmiHeader.biSizeImage,
           bmi->bmiHeader.biHeight, bmi->bmiHeader.biWidth,
           bmi->bmiHeader.biBitCount,
           XSrc, YSrc, XDest, YDest);

    bRle = (bmi->bmiHeader.biCompression == BI_RLE8) || (bmi->bmiHeader.biCompression == BI_RLE4);
    /* Which calls have their scan lines placed here, and get them unchanged from gdi32: SetDIBitsToDevice there makes
       the same test. A negative width or height, a StartScan past 6000 (10000 for an image of no more than 10000
       lines) and a DC handle of another type take the older way below */
    bScans = !bRle && (LONG)Width >= 0 && (LONG)Height >= 0 &&
             (StartScan <= 6000 || (StartScan <= 10000 && abs(bmi->bmiHeader.biHeight) <= 10000)) &&
             GDI_HANDLE_GET_TYPE(hDC) == GDILoObjType_LO_DC_TYPE;

    if (YDest < 0 && !bScans)
    {
        ScanLines = min(ScanLines, abs(bmi->bmiHeader.biHeight) - StartScan);
    }

    if (ScanLines == 0)
    {
        DPRINT1("ScanLines == 0\n");
        ret = 0;
        goto Exit;
    }

    pDC = DC_LockDc(hDC);
    if (!pDC)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        ret = 0;
        goto Exit;
    }

    /* A mirrored DC takes the older way too */
    if (bScans && (pDC->dwLayout & LAYOUT_RTL))
    {
        bScans = FALSE;
        if (YDest < 0)
            ScanLines = min(ScanLines, abs(bmi->bmiHeader.biHeight) - StartScan);
        if (ScanLines == 0)
        {
            ret = 0;
            goto Exit;
        }
    }

    if (pDC->dctype == DCTYPE_INFO && !bScans)
    {
        /* An information DC takes the call and draws nothing: the line count is the result */
        ret = ScanLines;
        goto Exit;
    }

    rcDest.left = XDest;
    rcDest.top = YDest;
    if (bTransformCoordinates)
    {
        /* In the right-to-left layout the picture starts at the place of its last column, with the columns in their order */
        if (DC_bMirrored(pDC))
            rcDest.left = (LONG)((ULONG)XDest + Width - 1);
        IntLPtoDP(pDC, (LPPOINT)&rcDest, 2);
    }
    rcDest.left += pDC->ptlDCOrig.x;
    rcDest.top += pDC->ptlDCOrig.y;
    rcDest.right = rcDest.left + Width;
    rcDest.bottom = rcDest.top + Height;
    ptSource.x = XSrc;
    ptSource.y = YSrc;

    if (bScans)
    {
        /* The caller's buffer holds the scan lines StartScan .. StartScan + LinesDrawn - 1 of the image, counted from
           the bottom as YSrc is, in the buffer order of the image (top-down: the highest line first). Line YSrc lands on
           the last row of the destination rectangle. Measured on Windows 10 */
        const BOOL bTopDown = bmi->bmiHeader.biHeight < 0;
        const LONG ImageLines = abs(bmi->bmiHeader.biHeight);
        LONGLONG SourceTop = (LONGLONG)YSrc + Height;
        LONGLONG FirstRow, Top, Bottom;

        if (bTopDown)
            LinesDrawn = ScanLines;
        else if (StartScan < (DWORD)ImageLines)
            LinesDrawn = min(ScanLines, ImageLines - StartScan);

        /* The return value: the lines passed, but for a bottom-up image at most those from StartScan up to the top of the
           source rectangle or the image (a StartScan above that leaves it unchanged, as Windows does) */
        if (!bTopDown)
            SourceTop = min(SourceTop, ImageLines);
        if (SourceTop <= 0)
            ret = 0;
        else if (bTopDown)
            ret = ScanLines;
        else
            ret = min(ScanLines, (DWORD)(SourceTop - StartScan));

        /* An information DC returns what a memory DC does and draws nothing (Windows 10) */
        if (pDC->dctype == DCTYPE_INFO)
            goto Exit;

        /* Destination row of the first scan line in the buffer, and the rows both it and the rectangle cover */
        FirstRow = rcDest.top + (LONGLONG)Height + YSrc - StartScan - LinesDrawn;
        Top = max((LONGLONG)rcDest.top, FirstRow);
        Bottom = min((LONGLONG)rcDest.bottom, FirstRow + LinesDrawn);
        if (Top >= Bottom)
        {
            goto Exit;
        }
        rcDest.top = (LONG)Top;
        rcDest.bottom = (LONG)Bottom;
        ptSource.y = (LONG)(Top - FirstRow);
    }
    else
    {
        rcDest.top += StartScan;
    }

    if (pDC->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
    {
       IntUpdateBoundsRect(pDC, &rcDest);
    }

    /* Run length data is decoded as a whole image of ScanLines lines, bottom-up. The source rectangle
       counts its lines from the bottom of the image and the destination rectangle from its top: the
       line YSrc + Height - 1 lines above the bottom of the image is drawn on the first line of the
       destination rectangle. Lines the rectangle asks for beyond the image are not drawn. */
    if ((bmi->bmiHeader.biCompression == BI_RLE8) || (bmi->bmiHeader.biCompression == BI_RLE4))
    {
        LONGLONG llTop, llSkip, llFirst, llRows;

        if (bmi->bmiHeader.biHeight < 0)
        {
            ret = 0;
            goto Exit;
        }

        llTop = (LONGLONG)ScanLines - YSrc - (LONGLONG)Height;
        llSkip = (llTop < 0) ? -llTop : 0;
        llFirst = (llTop < 0) ? 0 : llTop;
        llRows = min((LONGLONG)Height - llSkip, (LONGLONG)ScanLines - llFirst);
        if (llRows < 0 || llSkip > Height)
        {
            llSkip = 0;
            llRows = 0;
        }
        ptSource.y = (LONG)llFirst;
        rcDest.top += (LONG)llSkip;
        rcDest.bottom = rcDest.top + (LONG)llRows;
    }

    SourceSize.cx = bmi->bmiHeader.biWidth;
    SourceSize.cy = bScans ? LinesDrawn : ScanLines;

    //DIBWidth = WIDTH_BYTES_ALIGN32(SourceSize.cx, bmi->bmiHeader.biBitCount);

    hSourceBitmap = GreCreateBitmapEx(bmi->bmiHeader.biWidth,
                                      SourceSize.cy,
                                      0,
                                      BitmapFormat(bmi->bmiHeader.biBitCount,
                                                   bmi->bmiHeader.biCompression),
                                      bmi->bmiHeader.biHeight < 0 ? BMF_TOPDOWN : 0,
                                      cjMaxBits,
                                      Bits,
                                      0);

    if (!hSourceBitmap)
    {
        EngSetLastError(ERROR_NO_SYSTEM_RESOURCES);
        ret = 0;
        goto Exit;
    }

    pSourceSurf = EngLockSurface((HSURF)hSourceBitmap);
    if (!pSourceSurf)
    {
        ret = 0;
        goto Exit;
    }

    /* HACK: If this is a RLE bitmap, only the relevant pixels must be set. */
    if ((bmi->bmiHeader.biCompression == BI_RLE8) || (bmi->bmiHeader.biCompression == BI_RLE4))
    {
        hMaskBitmap = IntGdiCreateMaskFromRLE(bmi->bmiHeader.biWidth,
            ScanLines,
            bmi->bmiHeader.biCompression,
            Bits,
            cjMaxBits,
            bmi->bmiHeader.biHeight < 0);
        if (!hMaskBitmap)
        {
            EngSetLastError(ERROR_NO_SYSTEM_RESOURCES);
            ret = 0;
            goto Exit;
        }
        pMaskSurf = EngLockSurface((HSURF)hMaskBitmap);
        if (!pMaskSurf)
        {
            ret = 0;
            goto Exit;
        }
    }

    /* Create a palette for the DIB */
    ppalDIB = CreateDIBPalette(bmi, cjMaxInfo, pDC, ColorUse);
    if (!ppalDIB)
    {
        EngSetLastError(ERROR_NO_SYSTEM_RESOURCES);
        ret = 0;
        goto Exit;
    }

    /* This is actually a blit */
    DC_vPrepareDCsForBlitEx(pDC, &rcDest, NULL, NULL, DCPREP_EXACT_DEST);
    pSurf = pDC->dclevel.pSurface;
    if (!pSurf)
    {
        DC_vFinishBlit(pDC, NULL);
        if (!bScans)
            ret = ScanLines;
        goto Exit;
    }

    ASSERT(pSurf->ppal);

    /* Initialize EXLATEOBJ */
    EXLATEOBJ_vInitialize(&exlo,
                          ppalDIB,
                          pSurf->ppal,
                          RGB(0xff, 0xff, 0xff),
                          pDC->pdcattr->crBackgroundClr,
                          pDC->pdcattr->crForegroundClr);

    pDestSurf = &pSurf->SurfObj;

    /* Copy the bits */
    DPRINT("BitsToDev with rcDest=(%d|%d) (%d|%d), ptSource=(%d|%d) w=%d h=%d\n",
           rcDest.left, rcDest.top, rcDest.right, rcDest.bottom,
           ptSource.x, ptSource.y, SourceSize.cx, SourceSize.cy);

    /* This fixes the large Google text on Google.com from being upside down */
    if (rcDest.top > rcDest.bottom)
    {
        RECTL_vMakeWellOrdered(&rcDest);
        ptSource.y -= SourceSize.cy;
    }

    bResult = IntEngBitBlt(pDestSurf,
                          pSourceSurf,
                          pMaskSurf,
                          (CLIPOBJ *)&pDC->co,
                          &exlo.xlo,
                          &rcDest,
                          &ptSource,
                          pMaskSurf ? &ptSource : NULL,
                          NULL,
                          NULL,
                          pMaskSurf ? ROP4_MASK : ROP4_FROM_INDEX(R3_OPINDEX_SRCCOPY));

    /* Cleanup EXLATEOBJ */
    EXLATEOBJ_vCleanup(&exlo);

    /* We're done */
    DC_vFinishBlit(pDC, NULL);

    if (!bScans)
        ret = bResult ? ScanLines : 0;
    else if (!bResult)
        ret = 0;

Exit:

    if (ppalDIB) PALETTE_ShareUnlockPalette(ppalDIB);
    if (pSourceSurf) EngUnlockSurface(pSourceSurf);
    if (hSourceBitmap) EngDeleteSurface((HSURF)hSourceBitmap);
    if (pMaskSurf) EngUnlockSurface(pMaskSurf);
    if (hMaskBitmap) EngDeleteSurface((HSURF)hMaskBitmap);
    if (pDC) DC_UnlockDc(pDC);
    ExFreePoolWithTag(pbmiSafe, 'pmTG');
    ExFreePoolWithTag(pvBitsSafe, TAG_DIB);

    return ret;
}

/* Converts a device-dependent bitmap to a DIB */
INT
APIENTRY
GreGetDIBitsInternal(
    HDC hDC,
    HBITMAP hBitmap,
    UINT StartScan,
    UINT ScanLines,
    LPBYTE Bits,
    LPBITMAPINFO Info,
    UINT Usage,
    UINT MaxBits,
    UINT MaxInfo)
{
    BITMAPCOREINFO* pbmci = NULL;
    PSURFACE psurf = NULL;
    PDC pDC;
    LONG width, height;
    WORD planes, bpp;
    DWORD compr, size;
    USHORT i;
    int bitmap_type;
    RGBQUAD* rgbQuads;
    VOID* colorPtr;

    DPRINT("Entered GreGetDIBitsInternal()\n");

    if ((Usage && Usage != DIB_PAL_COLORS) || !Info || !hBitmap)
        return 0;

    pDC = DC_LockDc(hDC);
    if (pDC == NULL)
    {
        /* Windows 10 answers the question "what is this bitmap" (no bits, bit count 0 in a full header) without a DC;
           everything that reads pixels or colours needs one. An information DC reads a bitmap like any other DC. */
        if ((Bits != NULL) ||
            (Info->bmiHeader.biSize < sizeof(BITMAPINFOHEADER)) ||
            (Info->bmiHeader.biBitCount != 0))
        {
            ScanLines = 0;
            goto done;
        }
    }

    /* Get a pointer to the source bitmap object */
    psurf = SURFACE_ShareLockSurfaceForCaller(hBitmap);
    if (psurf == NULL)
    {
        ScanLines = 0;
        goto done;
    }

    /*
     * The bitmap of a screen DC (GetCurrentObject OBJ_BITMAP) is the screen's own surface: its pixels are not read
     * by a thread whose desktop does not have the input (the lock screen's content), through any DC.
     */
    if (Bits && gpmdev && gpmdev->ppdevGlobal && psurf == gpmdev->ppdevGlobal->pSurface &&
        UserCurrentThreadLacksInput())
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        ScanLines = 0;
        goto done;
    }

    colorPtr = (LPBYTE)Info + Info->bmiHeader.biSize;
    rgbQuads = colorPtr;

    bitmap_type = DIB_GetBitmapInfo(&Info->bmiHeader,
                                    &width,
                                    &height,
                                    &planes,
                                    &bpp,
                                    &compr,
                                    &size);
    if(bitmap_type == -1)
    {
        DPRINT1("Wrong bitmap format\n");
        EngSetLastError(ERROR_INVALID_PARAMETER);
        ScanLines = 0;
        goto done;
    }
    else if(bitmap_type == 0)
    {
        /* We need a BITMAPINFO to create a DIB, but we have to fill
         * the BITMAPCOREINFO we're provided */
        pbmci = (BITMAPCOREINFO*)Info;
        /* fill in the the bit count, so we can calculate the right ColorsSize during the conversion */
        pbmci->bmciHeader.bcBitCount = BitsPerFormat(psurf->SurfObj.iBitmapFormat);
        Info = DIB_ConvertBitmapInfo((BITMAPINFO*)pbmci, Usage);
        if(Info == NULL)
        {
            /* Nothing was converted, so there is nothing to convert back at done:
               DIB_FreeConvertedBitmapInfo would read the NULL info (a core header with
               DIB_PAL_COLORS on a bitmap of more than 8 bpp got here) */
            DPRINT1("Error, could not convert the BITMAPCOREINFO!\n");
            pbmci = NULL;
            ScanLines = 0;
            goto done;
        }
        rgbQuads = Info->bmiColors;
    }

    /* Validate input:
       - non-null Bits and negative width is an invalid combination
       - non-null Bits and zero bpp is an invalid combination
       - only check the rest of the input params if either bpp is non-zero or Bits are set */
    if (Bits != NULL)
    {
        if ((width < 0) || (bpp == 0))
        {
            ScanLines = 0;
            goto done;
        }
    }

    if (Bits || bpp)
    {
        /* abs(MINLONG) is MINLONG: the scan line arithmetic below would go negative */
        if ((height == 0 || width == 0 || height == MINLONG) ||
            (compr && compr != BI_BITFIELDS && compr != BI_RGB))
        {
            ScanLines = 0;
            goto done;
        }
    }

    Info->bmiHeader.biClrUsed = 0;
    Info->bmiHeader.biClrImportant = 0;

    /* Fill in the structure */
    switch(bpp)
    {
    case 0: /* Only info */
        Info->bmiHeader.biWidth = psurf->SurfObj.sizlBitmap.cx;
        Info->bmiHeader.biHeight = (psurf->SurfObj.fjBitmap & BMF_TOPDOWN) ?
                                   -psurf->SurfObj.sizlBitmap.cy :
                                   psurf->SurfObj.sizlBitmap.cy;
        Info->bmiHeader.biPlanes = 1;
        Info->bmiHeader.biBitCount = BitsPerFormat(psurf->SurfObj.iBitmapFormat);
        Info->bmiHeader.biSizeImage = DIB_GetDIBImageBytes( Info->bmiHeader.biWidth,
                                      Info->bmiHeader.biHeight,
                                      Info->bmiHeader.biBitCount);
        Info->bmiHeader.biCompression = (Info->bmiHeader.biBitCount == 16 || Info->bmiHeader.biBitCount == 32) ?
                                        BI_BITFIELDS : BI_RGB;
        Info->bmiHeader.biXPelsPerMeter = 0;
        Info->bmiHeader.biYPelsPerMeter = 0;

        if (Info->bmiHeader.biBitCount <= 8 && Info->bmiHeader.biClrUsed == 0)
            Info->bmiHeader.biClrUsed = 1 << Info->bmiHeader.biBitCount;

        ScanLines = 1;
        goto done;

    case 1:
    case 4:
    case 8:
        Info->bmiHeader.biClrUsed = 1 << bpp;

        /* If the bitmap is a DIB section and has the same format as what
         * is requested, go ahead! */
        if((psurf->hSecure) &&
                (BitsPerFormat(psurf->SurfObj.iBitmapFormat) == bpp))
        {
            if(Usage == DIB_RGB_COLORS)
            {
                ULONG colors = min(psurf->ppal->NumColors, 1UL << bpp);
                if(colors != 256) Info->bmiHeader.biClrUsed = colors;
                for(i = 0; i < colors; i++)
                {
                    rgbQuads[i].rgbRed = psurf->ppal->IndexedColors[i].peRed;
                    rgbQuads[i].rgbGreen = psurf->ppal->IndexedColors[i].peGreen;
                    rgbQuads[i].rgbBlue = psurf->ppal->IndexedColors[i].peBlue;
                    rgbQuads[i].rgbReserved = 0;
                }
            }
            else
            {
                for(i = 0; i < 256; i++)
                    ((WORD*)rgbQuads)[i] = i;
            }
        }
        else
        {
            if(Usage == DIB_PAL_COLORS)
            {
                for(i = 0; i < 256; i++)
                {
                    ((WORD*)rgbQuads)[i] = i;
                }
            }
            else if(bpp > 1 && bpp == BitsPerFormat(psurf->SurfObj.iBitmapFormat))
            {
                /* For color DDBs in native depth (mono DDBs always have
                   a black/white palette):
                   Generate the color map from the selected palette */
                PPALETTE pDcPal = PALETTE_ShareLockPalette(pDC->dclevel.hpal);
                ULONG cColors;
                if(!pDcPal)
                {
                    ScanLines = 0 ;
                    goto done ;
                }
                /* A logical palette can have far more entries than the colour table has room
                   for (1 << bpp, at most 256): copy no more than that */
                cColors = min(pDcPal->NumColors, 1UL << bpp);
                for (i = 0; i < cColors; i++)
                {
                    rgbQuads[i].rgbRed      = pDcPal->IndexedColors[i].peRed;
                    rgbQuads[i].rgbGreen    = pDcPal->IndexedColors[i].peGreen;
                    rgbQuads[i].rgbBlue     = pDcPal->IndexedColors[i].peBlue;
                    rgbQuads[i].rgbReserved = 0;
                }
                PALETTE_ShareUnlockPalette(pDcPal);
            }
            else
            {
                switch (bpp)
                {
                case 1:
                    rgbQuads[0].rgbRed = rgbQuads[0].rgbGreen = rgbQuads[0].rgbBlue = 0;
                    rgbQuads[0].rgbReserved = 0;
                    rgbQuads[1].rgbRed = rgbQuads[1].rgbGreen = rgbQuads[1].rgbBlue = 0xff;
                    rgbQuads[1].rgbReserved = 0;
                    break;

                case 4:
                    /* The EGA palette is the first and last 8 colours of the default palette
                       with the innermost pair swapped */
                    RtlCopyMemory(rgbQuads,     DefLogPaletteQuads,      7 * sizeof(RGBQUAD));
                    RtlCopyMemory(rgbQuads + 7, DefLogPaletteQuads + 12, 1 * sizeof(RGBQUAD));
                    RtlCopyMemory(rgbQuads + 8, DefLogPaletteQuads +  7, 1 * sizeof(RGBQUAD));
                    RtlCopyMemory(rgbQuads + 9, DefLogPaletteQuads + 13, 7 * sizeof(RGBQUAD));
                    break;

                case 8:
                {
                    INT i;

                    memcpy(rgbQuads, DefLogPaletteQuads, 10 * sizeof(RGBQUAD));
                    memcpy(rgbQuads + 246, DefLogPaletteQuads + 10, 10 * sizeof(RGBQUAD));

                    for (i = 10; i < 246; i++)
                    {
                        rgbQuads[i].rgbRed = (i & 0x07) << 5;
                        rgbQuads[i].rgbGreen = (i & 0x38) << 2;
                        rgbQuads[i].rgbBlue = i & 0xc0;
                        rgbQuads[i].rgbReserved = 0;
                    }
                }
                }
            }
        }
        break;

    case 15:
        if (Info->bmiHeader.biCompression == BI_BITFIELDS)
        {
            ((PDWORD)Info->bmiColors)[0] = 0x7c00;
            ((PDWORD)Info->bmiColors)[1] = 0x03e0;
            ((PDWORD)Info->bmiColors)[2] = 0x001f;
        }
        break;

    case 16:
        if (Info->bmiHeader.biCompression == BI_BITFIELDS)
        {
            if (psurf->hSecure)
            {
                ((PDWORD)Info->bmiColors)[0] = psurf->ppal->RedMask;
                ((PDWORD)Info->bmiColors)[1] = psurf->ppal->GreenMask;
                ((PDWORD)Info->bmiColors)[2] = psurf->ppal->BlueMask;
            }
            else
            {
                ((PDWORD)Info->bmiColors)[0] = 0xf800;
                ((PDWORD)Info->bmiColors)[1] = 0x07e0;
                ((PDWORD)Info->bmiColors)[2] = 0x001f;
            }
        }
        break;

    case 24:
    case 32:
        if (Info->bmiHeader.biCompression == BI_BITFIELDS)
        {
            if (psurf->hSecure)
            {
                ((PDWORD)Info->bmiColors)[0] = psurf->ppal->RedMask;
                ((PDWORD)Info->bmiColors)[1] = psurf->ppal->GreenMask;
                ((PDWORD)Info->bmiColors)[2] = psurf->ppal->BlueMask;
            }
            else
            {
                ((PDWORD)Info->bmiColors)[0] = 0xff0000;
                ((PDWORD)Info->bmiColors)[1] = 0x00ff00;
                ((PDWORD)Info->bmiColors)[2] = 0x0000ff;
            }
        }
        break;

    default:
        ScanLines = 0;
        goto done;
    }

    Info->bmiHeader.biSizeImage = DIB_GetDIBImageBytes(width, height, bpp);
    Info->bmiHeader.biPlanes = 1;

    if(Bits && ScanLines)
    {
        /* Create a DIBSECTION, blt it, profit */
        PVOID pDIBits ;
        HBITMAP hBmpDest;
        PSURFACE psurfDest;
        EXLATEOBJ exlo;
        RECT rcDest;
        POINTL srcPoint;
        BOOL ret ;
        int newLines = -1;

        if (StartScan >= abs(Info->bmiHeader.biHeight))
        {
            ScanLines = 1;
            goto done;
        }
        else
        {
            ScanLines = min(ScanLines, abs(Info->bmiHeader.biHeight) - StartScan);
        }

        if (abs(Info->bmiHeader.biHeight) < psurf->SurfObj.sizlBitmap.cy)
        {
            StartScan += psurf->SurfObj.sizlBitmap.cy - abs(Info->bmiHeader.biHeight);
        }
        /* Fixup values */
        Info->bmiHeader.biHeight = (height < 0) ?
                                   -(LONG)ScanLines : ScanLines;
        /* Create the DIB */
        hBmpDest = DIB_CreateDIBSection(pDC, Info, Usage, &pDIBits, NULL, 0, 0);
        /* Restore them */
        Info->bmiHeader.biHeight = height;

        if(!hBmpDest)
        {
            DPRINT1("Unable to create a DIB Section!\n");
            EngSetLastError(ERROR_INVALID_PARAMETER);
            ScanLines = 0;
            goto done ;
        }

        psurfDest = SURFACE_ShareLockSurface(hBmpDest);

        RECTL_vSetRect(&rcDest, 0, 0, Info->bmiHeader.biWidth, ScanLines);
        Info->bmiHeader.biWidth = width;
        srcPoint.x = 0;

        if (abs(Info->bmiHeader.biHeight) <= psurf->SurfObj.sizlBitmap.cy)
        {
            srcPoint.y = psurf->SurfObj.sizlBitmap.cy - StartScan - ScanLines;
        }
        else
        {
            /*  Determine the actual number of lines copied from the  */
            /*  original bitmap. It might be different from ScanLines. */
            newLines = abs(Info->bmiHeader.biHeight) - psurf->SurfObj.sizlBitmap.cy;
            newLines = min((int)(StartScan + ScanLines - newLines), psurf->SurfObj.sizlBitmap.cy);
            if (newLines > 0)
            {
                srcPoint.y = psurf->SurfObj.sizlBitmap.cy - newLines;
                if (StartScan > psurf->SurfObj.sizlBitmap.cy)
                {
                    newLines -= (StartScan - psurf->SurfObj.sizlBitmap.cy);
                }
            }
            else
            {
                newLines = 0;
                srcPoint.y = psurf->SurfObj.sizlBitmap.cy;
            }
        }

        EXLATEOBJ_vInitialize(&exlo, psurf->ppal, psurfDest->ppal, 0xffffff, 0xffffff, 0);

        ret = IntEngCopyBits(&psurfDest->SurfObj,
                             &psurf->SurfObj,
                             NULL,
                             &exlo.xlo,
                             &rcDest,
                             &srcPoint);

        SURFACE_ShareUnlockSurface(psurfDest);

        if(!ret)
            ScanLines = 0;
        else
        {
            INT cjImage = DIB_GetDIBImageBytes(width, ScanLines, bpp);
            UINT cjCopy = (cjImage > 0) ? min(MaxBits, (UINT)cjImage) : 0;

            if (cjImage <= 0 || MaxBits < (UINT)cjImage)
            {
                ScanLines = 0;
                ret = FALSE;
            }
            else
            {
                _SEH2_TRY
                {
                    RtlCopyMemory(Bits, pDIBits, cjCopy);
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    ScanLines = 0;
                    ret = FALSE;
                }
                _SEH2_END;
            }
        }
        /* Update if line count has changed */
        if (ret && newLines != -1)
        {
            ScanLines = (UINT)newLines;
        }
        GreDeleteObject(hBmpDest);
        EXLATEOBJ_vCleanup(&exlo);
    }
    else
    {
        if (width < 0 || Info->bmiHeader.biSizeImage == 0)
            ScanLines = 0;
        else
            /* Signals success and not the actual number of scan lines*/
            ScanLines = 1;
    }

done:

    if (pbmci)
        DIB_FreeConvertedBitmapInfo(Info, (BITMAPINFO*)pbmci, Usage);

    if (psurf)
        SURFACE_ShareUnlockSurface(psurf);

    if (pDC)
        DC_UnlockDc(pDC);

    return ScanLines;
}

_Success_(return!=0)
__kernel_entry
INT
APIENTRY
NtGdiGetDIBitsInternal(
    _In_ HDC hdc,
    _In_ HBITMAP hbm,
    _In_ UINT iStartScan,
    _In_ UINT cScans,
    _Out_writes_bytes_opt_(cjMaxBits) LPBYTE pjBits,
    _Inout_ LPBITMAPINFO pbmi,
    _In_ UINT iUsage,
    _In_ UINT cjMaxBits,
    _In_ UINT cjMaxInfo)
{
    PBITMAPINFO pbmiSafe;
    HANDLE hSecure = NULL;
    INT iResult = 0;
    UINT cjAlloc;

    /* Check for bad iUsage */
    if (iUsage > 2) return 0;

    /* Without a size the caller's header says how much there is (Windows 10): only the header is read and written back */
    if (cjMaxInfo == 0)
    {
        DWORD dwSize = 0;

        _SEH2_TRY
        {
            ProbeForRead(pbmi, sizeof(DWORD), 1);
            dwSize = pbmi->bmiHeader.biSize;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            return 0;
        }
        _SEH2_END;

        cjMaxInfo = dwSize;
    }

    /* Check if the size of the bitmap info is large enough */
    if (cjMaxInfo < sizeof(BITMAPCOREHEADER))
    {
        return 0;
    }

    /* Use maximum size */
    cjMaxInfo = min(cjMaxInfo, CJ_MAX_BITMAPINFO);

    /* GreGetDIBitsInternal writes a colour table of up to 256 entries behind the header, wherever
       biSize puts it, and biSize may be as large as cjMaxInfo. Make room for a full table behind
       the largest header we accept, so those writes stay inside the buffer. */
    cjAlloc = CJ_MAX_BITMAPINFO + 256 * sizeof(RGBQUAD);

    /* Allocate a buffer the bitmapinfo */
    pbmiSafe = ExAllocatePoolWithTag(PagedPool, cjAlloc, 'imBG');
    if (!pbmiSafe)
    {
        /* Fail */
        return 0;
    }

    /* Nothing behind the captured bytes may be uninitialized pool */
    RtlZeroMemory(pbmiSafe, cjAlloc);

    /* Use SEH */
    _SEH2_TRY
    {
        /* Probe and copy the BITMAPINFO */
        ProbeForRead(pbmi, cjMaxInfo, 1);
        RtlCopyMemory(pbmiSafe, pbmi, cjMaxInfo);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        goto cleanup;
    }
    _SEH2_END;

    /* Check if the header size is large enough */
    if ((pbmiSafe->bmiHeader.biSize < sizeof(BITMAPCOREHEADER)) ||
        (pbmiSafe->bmiHeader.biSize > cjMaxInfo))
    {
        goto cleanup;
    }

    /* Check if the caller provided bitmap bits */
    if (pjBits)
    {
        /* Secure the user mode memory */
        hSecure = EngSecureMem(pjBits, cjMaxBits);
        if (!hSecure)
        {
            goto cleanup;
        }
    }

    /* Now call the internal function */
    iResult = GreGetDIBitsInternal(hdc,
                                   hbm,
                                   iStartScan,
                                   cScans,
                                   pjBits,
                                   pbmiSafe,
                                   iUsage,
                                   cjMaxBits,
                                   cjMaxInfo);

    /* Check for success */
    if (iResult)
    {
        /* Use SEH to copy back to user mode */
        _SEH2_TRY
        {
            /* Copy the data back */
            cjMaxInfo = min(cjMaxInfo, (UINT)DIB_BitmapInfoSize(pbmiSafe, (WORD)iUsage));
            ProbeForWrite(pbmi, cjMaxInfo, 1);
            RtlCopyMemory(pbmi, pbmiSafe, cjMaxInfo);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Ignore */
            (VOID)0;
        }
        _SEH2_END;
    }

cleanup:
    if (hSecure) EngUnsecureMem(hSecure);
    ExFreePoolWithTag(pbmiSafe, 'imBG');

    return iResult;
}

W32KAPI
INT
APIENTRY
NtGdiStretchDIBitsInternal(
    IN HDC hdc,
    IN INT xDst,
    IN INT yDst,
    IN INT cxDst,
    IN INT cyDst,
    IN INT xSrc,
    IN INT ySrc,
    IN INT cxSrc,
    IN INT cySrc,
    IN OPTIONAL LPBYTE pjInit,
    IN LPBITMAPINFO pbmi,
    IN DWORD dwUsage,
    IN DWORD dwRop, // MS ntgdi.h says dwRop4(?)
    IN UINT cjMaxInfo,
    IN UINT cjMaxBits,
    IN HANDLE hcmXform)
{
    RECTL rcSrc, rcDst, rcHazard, rclReach, rclNeeded;
    PDC pdc;
    HBITMAP hbmTmp = 0;
    PSURFACE psurfTmp = 0, psurfDst = 0, psurfMirror = NULL;
    BOOL bMirror = FALSE, bFailed = FALSE;
    PPALETTE ppalDIB = 0;
    EXLATEOBJ exlo;
    PBYTE pvBits;

    LPBITMAPINFO pbmiSafe;
    UINT cjAlloc;
    HBITMAP hBitmap = NULL, hOldBitmap = NULL;
    HDC hdcMem = NULL;
    HPALETTE hPal = NULL;
    ULONG BmpFormat = 0;
    INT LinesCopied = 0;

    /* Check for bad iUsage */
    if (dwUsage > 2) return 0;

    /* We must have LPBITMAPINFO */
    if (!pbmi)
    {
        DPRINT1("Error, Invalid Parameter.\n");
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }

    /* Check if the size of the bitmap info is large enough */
    if (cjMaxInfo < sizeof(BITMAPCOREHEADER))
    {
        return 0;
    }

    /* Use maximum size */
    cjMaxInfo = min(cjMaxInfo, sizeof(BITMAPV5HEADER) + 256 * sizeof(RGBQUAD));

    // HACK: the underlying code sucks and doesn't care for the size, so we
    // give it the maximum ever needed
    cjAlloc = sizeof(BITMAPV5HEADER) + 256 * sizeof(RGBQUAD);

    /* Allocate a buffer the bitmapinfo */
    pbmiSafe = ExAllocatePoolWithTag(PagedPool, cjAlloc, 'imBG');
    if (!pbmiSafe)
    {
        /* Fail */
        return 0;
    }

    /* Nothing behind the captured bytes may be uninitialized pool */
    RtlZeroMemory(pbmiSafe, cjAlloc);

    /* Use SEH */
    _SEH2_TRY
    {
        /* Probe and copy the BITMAPINFO */
        ProbeForRead(pbmi, cjMaxInfo, 1);
        RtlCopyMemory(pbmiSafe, pbmi, cjMaxInfo);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ExFreePoolWithTag(pbmiSafe, 'imBG');
        return 0;
    }
    _SEH2_END;

    /* Check if the header size is large enough */
    if ((pbmiSafe->bmiHeader.biSize < sizeof(BITMAPCOREHEADER)) ||
        (pbmiSafe->bmiHeader.biSize > cjMaxInfo))
    {
        ExFreePoolWithTag(pbmiSafe, 'imBG');
        return 0;
    }

    if (!(pdc = DC_LockDc(hdc)))
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        ExFreePoolWithTag(pbmiSafe, 'imBG');
        return 0;
    }

    /* An information DC takes the call and draws nothing; the result is the same line count as for a drawing DC
       (Windows 10: cySrc lines, as for a memory DC) */
    if (!pdc->dclevel.pSurface)
    {
        LinesCopied = (dwRop == SRCCOPY) ? abs(pbmiSafe->bmiHeader.biHeight) : pbmiSafe->bmiHeader.biHeight;
        DC_UnlockDc(pdc);
        ExFreePoolWithTag(pbmiSafe, 'imBG');
        return LinesCopied;
    }

    DC_UnlockDc(pdc);

    if (pjInit && (cjMaxBits > 0))
    {
        pvBits = ExAllocatePoolWithTag(PagedPool, cjMaxBits, TAG_DIB);
        if (!pvBits)
        {
            ExFreePoolWithTag(pbmiSafe, 'imBG');
            return 0;
        }

        _SEH2_TRY
        {
            ProbeForRead(pjInit, cjMaxBits, 1);
            RtlCopyMemory(pvBits, pjInit, cjMaxBits);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            ExFreePoolWithTag(pvBits, TAG_DIB);
            pvBits = NULL;
        }
        _SEH2_END;

        if (!pvBits)
        {
            ExFreePoolWithTag(pbmiSafe, 'imBG');
            return 0;
        }
    }
    else
    {
        pvBits = NULL;
    }

    if (dwRop == SRCCOPY)
    {
        /* Nothing may be locked here, NtGdiSelectBitmap relies on it */
        hdcMem = NtGdiCreateCompatibleDC(hdc);
        if (hdcMem == NULL)
        {
            DPRINT1("NtGdiCreateCompatibleDC failed to create hdc.\n");
            EngSetLastError(ERROR_NO_SYSTEM_RESOURCES);
            if (pvBits) ExFreePoolWithTag(pvBits, TAG_DIB);
            ExFreePoolWithTag(pbmiSafe, 'imBG');
            return 0;
        }

        hBitmap = NtGdiCreateCompatibleBitmap(hdc,
                                              abs(pbmiSafe->bmiHeader.biWidth),
                                              abs(pbmiSafe->bmiHeader.biHeight));
        if (hBitmap == NULL)
        {
            DPRINT1("NtGdiCreateCompatibleBitmap failed to create bitmap.\n");
            DPRINT1("hdc : 0x%08x \n", hdc);
            DPRINT1("width : 0x%08x \n", pbmiSafe->bmiHeader.biWidth);
            DPRINT1("height : 0x%08x \n", pbmiSafe->bmiHeader.biHeight);
            EngSetLastError(ERROR_NO_SYSTEM_RESOURCES);
            NtGdiDeleteObjectApp(hdcMem);
            if (pvBits) ExFreePoolWithTag(pvBits, TAG_DIB);
            ExFreePoolWithTag(pbmiSafe, 'imBG');
            return 0;
        }

        /* Select the bitmap into hdcMem, and save a handle to the old bitmap */
        hOldBitmap = NtGdiSelectBitmap(hdcMem, hBitmap);

        if (dwUsage == DIB_PAL_COLORS)
        {
            hPal = NtGdiGetDCObject(hdc, GDI_OBJECT_TYPE_PALETTE);
            hPal = GdiSelectPalette(hdcMem, hPal, FALSE);
        }

        pdc = DC_LockDc(hdcMem);
        if (pdc != NULL)
        {
            IntSetDIBits(pdc, hBitmap, 0, abs(pbmiSafe->bmiHeader.biHeight), pvBits,
                         cjMaxBits, pbmiSafe, cjMaxInfo, dwUsage);
            DC_UnlockDc(pdc);
        }
    }

    /* The layout of the DC decides about the way */
    pdc = DC_LockDc(hdc);
    if (!pdc || !pdc->dclevel.pSurface)
    {
        /* Another thread has deleted it or made an information DC of it */
        if (!pdc)
            EngSetLastError(ERROR_INVALID_HANDLE);
        bFailed = TRUE;
    }
    /* LAYOUT_BITMAPORIENTATIONPRESERVED does not count here: the columns are turned round below */
    else if (dwRop == SRCCOPY &&
             !(cxSrc > 0 && cySrc > 0 && DC_bMirrored(pdc) && (pdc->dwLayout & LAYOUT_BITMAPORIENTATIONPRESERVED)))
    {
        /* The copy locks both DCs itself, in their order: none may be locked here */
        DC_UnlockDc(pdc);
        pdc = NULL;

        /* Origin for DIBitmap may be bottom left (positive biHeight) or top
           left (negative biHeight) */
        if (cxSrc == cxDst && cySrc == cyDst)
        {
            NtGdiBitBlt(hdc, xDst, yDst, cxDst, cyDst,
                        hdcMem, xSrc, abs(pbmiSafe->bmiHeader.biHeight) - cySrc - ySrc,
                        dwRop, CLR_INVALID, 0);
        }
        else
        {
            NtGdiStretchBlt(hdc, xDst, yDst, cxDst, cyDst,
                            hdcMem, xSrc, abs(pbmiSafe->bmiHeader.biHeight) - cySrc - ySrc,
                            cxSrc, cySrc, dwRop, CLR_INVALID);
        }
    }
    else
    {
        /* Calculate source and destination rect */
        rcSrc.left = xSrc;
        rcSrc.top = ySrc;
        rcSrc.right = xSrc + abs(cxSrc);
        rcSrc.bottom = ySrc + abs(cySrc);
        rcDst.left = xDst;
        rcDst.top = yDst;
        rcDst.right = rcDst.left + cxDst;
        rcDst.bottom = rcDst.top + cyDst;
        IntLPtoDPBox(pdc, &rcDst);
        if (DC_bMirrored(pdc))
        {
            bMirror = rcDst.left > rcDst.right;
            RECTL_vMakeWellOrdered(&rcDst);
        }
        RECTL_vOffsetRect(&rcDst, pdc->ptlDCOrig.x, pdc->ptlDCOrig.y);

        if (pdc->fs & (DC_ACCUM_APP|DC_ACCUM_WMGR))
        {
           IntUpdateBoundsRect(pdc, &rcDst);
        }

        BmpFormat = BitmapFormat(pbmiSafe->bmiHeader.biBitCount,
                                 pbmiSafe->bmiHeader.biCompression);

        hbmTmp = GreCreateBitmapEx(pbmiSafe->bmiHeader.biWidth,
                                   abs(pbmiSafe->bmiHeader.biHeight),
                                   0,
                                   BmpFormat,
                                   pbmiSafe->bmiHeader.biHeight < 0 ? BMF_TOPDOWN : 0,
                                   cjMaxBits,
                                   pvBits,
                                   0);

        if (!hbmTmp)
        {
            goto cleanup;
        }

        psurfTmp = SURFACE_ShareLockSurface(hbmTmp);
        if (!psurfTmp)
        {
            goto cleanup;
        }

        /* Create a palette for the DIB */
        ppalDIB = CreateDIBPalette(pbmiSafe, cjMaxInfo, pdc, dwUsage);
        if (!ppalDIB)
        {
            goto cleanup;
        }

        /* Prepare DC for blit. A flipped stretch writes a pixel beside rcDst (stretchblt.c), as in GreStretchBltMask. */
        IntStretchHazard(&rcDst, &rcSrc, &rcHazard);
        DC_vPrepareDCsForBlitEx(pdc, &rcHazard, NULL, NULL, DCPREP_EXACT_DEST);

        psurfDst = pdc->dclevel.pSurface;

        if (bMirror)
        {
            /* The columns run from the right to the left. A flipped stretch writes a pixel beside rcDst */
            IntGetReachOfCopy(pdc, CLIPLIM_NOTRIVIAL, &rclReach);
            RECTL_vInflateRect(&rclReach, 1, 1);
            IntGetNeededSource(&rcDst, &rclReach, &rcSrc, FALSE, &rclNeeded);
            psurfMirror = IntMirrorSource(psurfTmp, &rclNeeded, &rcSrc);
            if (!psurfMirror)
            {
                EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
                DC_vFinishBlit(pdc, NULL);
                goto cleanup;
            }
        }

        /* Initialize XLATEOBJ */
        EXLATEOBJ_vInitialize(&exlo,
                              ppalDIB,
                              psurfDst->ppal,
                              RGB(0xff, 0xff, 0xff),
                              pdc->pdcattr->crBackgroundClr,
                              pdc->pdcattr->crForegroundClr);

        /* Perform the stretch operation */
        IntEngStretchBlt(&psurfDst->SurfObj,
                         psurfMirror ? &psurfMirror->SurfObj : &psurfTmp->SurfObj,
                         NULL,
                         (CLIPOBJ *)&pdc->co,
                         &exlo.xlo,
                         &pdc->dclevel.ca,
                         &rcDst,
                         &rcSrc,
                         NULL,
                         &pdc->eboFill.BrushObject,
                         NULL,
                         WIN32_ROP3_TO_ENG_ROP4(dwRop));

        /* Cleanup */
        DC_vFinishBlit(pdc, NULL);
        EXLATEOBJ_vCleanup(&exlo);

    cleanup:
        if (ppalDIB) PALETTE_ShareUnlockPalette(ppalDIB);
        if (psurfTmp) SURFACE_ShareUnlockSurface(psurfTmp);
        if (psurfMirror) GDIOBJ_vDeleteObject(&psurfMirror->BaseObject);
        if (hbmTmp) GreDeleteObject(hbmTmp);
    }

    if (pdc) DC_UnlockDc(pdc);

    if (hdcMem)
    {
        if (hPal)
            GdiSelectPalette(hdcMem, hPal, FALSE);

        if (hOldBitmap)
            NtGdiSelectBitmap(hdcMem, hOldBitmap);

        NtGdiDeleteObjectApp(hdcMem);
        GreDeleteObject(hBitmap);
    }

    if (pvBits) ExFreePoolWithTag(pvBits, TAG_DIB);

    if (bFailed)
    {
        ExFreePoolWithTag(pbmiSafe, 'imBG');
        return 0;
    }

    /* This is not what MSDN says is returned from this function, but it
     * follows Wine's dlls/gdi32/dib.c function nulldrv_StretchDIBits
     * and it fixes over 100 gdi32:dib regression tests. */
    if (dwRop == SRCCOPY)
    {
        LinesCopied = abs(pbmiSafe->bmiHeader.biHeight);
    }
    else
    {
        LinesCopied = pbmiSafe->bmiHeader.biHeight;
    }

    ExFreePoolWithTag(pbmiSafe, 'imBG');

    return LinesCopied;
}

HBITMAP
FASTCALL
IntCreateDIBitmap(
    PDC Dc,
    INT width,
    INT height,
    UINT planes,
    UINT bpp,
    ULONG compression,
    DWORD init,
    LPBYTE bits,
    ULONG cjMaxBits,
    PBITMAPINFO data,
    ULONG cjInfo,
    DWORD coloruse)
{
    HBITMAP handle;
    BOOL fColor;
    ULONG BmpFormat = 0;

    if (planes && bpp)
        BmpFormat = BitmapFormat(planes * bpp, compression);

    // Check if we should create a monochrome or color bitmap. We create a monochrome bitmap only if it has exactly 2
    // colors, which are black followed by white, nothing else. In all other cases, we create a color bitmap.

    if (BmpFormat != BMF_1BPP) fColor = TRUE;
    else if (coloruse == DIB_PAL_BRUSHHACK)
    {
        /* The pattern of a brush: keep the two indices into the palette of the DC, whatever they are */
        fColor = TRUE;
    }
    else if ((coloruse > DIB_RGB_COLORS) || ((init & CBM_INIT) == 0) || !data) fColor = FALSE;
    else if ((data->bmiHeader.biSize > cjInfo) ||
             ((cjInfo - data->bmiHeader.biSize) < 2 * sizeof(RGBQUAD)))
    {
        /* There is no (complete) colour table to look at */
        fColor = TRUE;
    }
    else
    {
        const RGBQUAD *rgb = (RGBQUAD*)((PBYTE)data + data->bmiHeader.biSize);
        DWORD col = RGB(rgb->rgbRed, rgb->rgbGreen, rgb->rgbBlue);

        // Check if the first color of the colormap is black
        if (col == RGB(0, 0, 0))
        {
            rgb++;
            col = RGB(rgb->rgbRed, rgb->rgbGreen, rgb->rgbBlue);

            // If the second color is white, create a monochrome bitmap
            fColor = (col != RGB(0xff,0xff,0xff));
        }
        else fColor = TRUE;
    }

    // Now create the bitmap
    if (fColor)
    {
        if ((init & CBM_CREATDIB) && data)
        {
            PSURFACE Surface;
            PPALETTE Palette;

            /* Undocumented flag which creates a DDB of the format specified by the bitmap info. */
            handle = IntCreateCompatibleBitmap(Dc, width, height, planes, bpp);
            if (!handle)
            {
                DPRINT1("IntCreateCompatibleBitmap() failed!\n");
                return NULL;
            }

            /* The palette must also match the given data */
            Surface = SURFACE_ShareLockSurface(handle);
            ASSERT(Surface);
            Palette = CreateDIBPalette(data, cjInfo, Dc, coloruse);
            if (Palette == NULL)
            {
                SURFACE_ShareUnlockSurface(Surface);
                GreDeleteObject(handle);
                return NULL;
            }

            SURFACE_vSetPalette(Surface, Palette);

            PALETTE_ShareUnlockPalette(Palette);
            SURFACE_ShareUnlockSurface(Surface);
        }
        else
        {
            /* Create a regular compatible bitmap, in the same format as the device */
            handle = IntCreateCompatibleBitmap(Dc, width, height, 0, 0);
        }
    }
    else
    {
        handle = GreCreateBitmap(width,
                                 abs(height),
                                 1,
                                 1,
                                 NULL);
    }

    if (height < 0)
        height = -height;

    if ((NULL != handle) && (CBM_INIT & init))
    {
        IntSetDIBits(Dc, handle, 0, height, bits, cjMaxBits, data, cjInfo, coloruse);
    }

    return handle;
}

static
HBITMAP
NTAPI
GreCreateDIBitmapSized(
    IN HDC hDc,
    IN INT cx,
    IN INT cy,
    IN DWORD fInit,
    IN OPTIONAL LPBYTE pjInit,
    IN OPTIONAL PBITMAPINFO pbmi,
    IN ULONG cjInfo,
    IN DWORD iUsage,
    IN FLONG fl,
    IN UINT cjMaxBits,
    IN HANDLE hcmXform);

// The CreateDIBitmap function creates a device-dependent bitmap (DDB) from a DIB and, optionally, sets the bitmap bits
// The DDB that is created will be whatever bit depth your reference DC is
HBITMAP
APIENTRY
NtGdiCreateDIBitmapInternal(
    IN HDC hDc,
    IN INT cx,
    IN INT cy,
    IN DWORD fInit,
    IN OPTIONAL LPBYTE pjInit,
    IN OPTIONAL LPBITMAPINFO pbmi,
    IN DWORD iUsage,
    IN UINT cjMaxInitInfo,
    IN UINT cjMaxBits,
    IN FLONG fl,
    IN HANDLE hcmXform)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PBYTE safeBits = NULL;
    PBITMAPINFO pbmiSafe = NULL;
    HBITMAP hbmResult = NULL;

    if (pjInit == NULL)
    {
        fInit &= ~CBM_INIT;
    }

    if (pbmi)
    {
        /* A zero length probe is a no-op, so the length must be checked
           explicitly. We need at least the size field and a core header. */
        if (cjMaxInitInfo < sizeof(BITMAPCOREHEADER))
        {
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return NULL;
        }

        /* We never need more than a V5 header and a full colour table */
        cjMaxInitInfo = min(cjMaxInitInfo, CJ_MAX_BITMAPINFO);

        pbmiSafe = ExAllocatePoolWithTag(PagedPool, cjMaxInitInfo, 'imBG');
        if (!pbmiSafe)
        {
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return NULL;
        }
    }

    if(pjInit && (fInit & CBM_INIT))
    {
        if (cjMaxBits == 0) goto cleanup;
        safeBits = ExAllocatePoolWithTag(PagedPool, cjMaxBits, TAG_DIB);
        if(!safeBits)
        {
            DPRINT1("Failed to allocate %lu bytes\n", cjMaxBits);
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            goto cleanup;
        }
    }

    _SEH2_TRY
    {
        /* Capture the BITMAPINFO once, everything below uses the kernel copy */
        if (pbmi)
        {
            ProbeForRead(pbmi, cjMaxInitInfo, 1);
            RtlCopyMemory(pbmiSafe, pbmi, cjMaxInitInfo);
        }
        if(pjInit && (fInit & CBM_INIT))
        {
            ProbeForRead(pjInit, cjMaxBits, 1);
            RtlCopyMemory(safeBits, pjInit, cjMaxBits);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if(!NT_SUCCESS(Status))
    {
        DPRINT1("Got an exception! pjInit = %p\n", pjInit);
        SetLastNtError(Status);
        goto cleanup;
    }

    /* Validate the captured header against the captured length */
    if (pbmiSafe)
    {
        ULONG cjHeader = pbmiSafe->bmiHeader.biSize;

        if (((cjHeader != sizeof(BITMAPCOREHEADER)) &&
             (cjHeader < sizeof(BITMAPINFOHEADER))) ||
            (cjHeader > cjMaxInitInfo))
        {
            DPRINT1("Invalid biSize %lu, cjMaxInitInfo %lu\n", cjHeader, cjMaxInitInfo);
            EngSetLastError(ERROR_INVALID_PARAMETER);
            goto cleanup;
        }
    }

    hbmResult = GreCreateDIBitmapSized(hDc,
                                       cx,
                                       cy,
                                       fInit,
                                       safeBits,
                                       pbmiSafe,
                                       pbmiSafe ? cjMaxInitInfo : 0,
                                       iUsage,
                                       fl,
                                       cjMaxBits,
                                       hcmXform);

cleanup:
    if (safeBits) ExFreePoolWithTag(safeBits, TAG_DIB);
    if (pbmiSafe) ExFreePoolWithTag(pbmiSafe, 'imBG');
    return hbmResult;
}

/* For callers that pass a trusted kernel mode BITMAPINFO */
HBITMAP
NTAPI
GreCreateDIBitmapInternal(
    IN HDC hDc,
    IN INT cx,
    IN INT cy,
    IN DWORD fInit,
    IN OPTIONAL LPBYTE pjInit,
    IN OPTIONAL PBITMAPINFO pbmi,
    IN DWORD iUsage,
    IN FLONG fl,
    IN UINT cjMaxBits,
    IN HANDLE hcmXform)
{
    ULONG cjInfo = 0;

    if (pbmi)
    {
        cjInfo = DIB_BitmapInfoSize(pbmi, (WORD)iUsage);
    }

    return GreCreateDIBitmapSized(hDc, cx, cy, fInit, pjInit, pbmi, cjInfo,
                                  iUsage, fl, cjMaxBits, hcmXform);
}

static
HBITMAP
NTAPI
GreCreateDIBitmapSized(
    IN HDC hDc,
    IN INT cx,
    IN INT cy,
    IN DWORD fInit,
    IN OPTIONAL LPBYTE pjInit,
    IN OPTIONAL PBITMAPINFO pbmi,
    IN ULONG cjInfo,
    IN DWORD iUsage,
    IN FLONG fl,
    IN UINT cjMaxBits,
    IN HANDLE hcmXform)
{
    PDC Dc;
    HBITMAP Bmp;
    USHORT bpp, planes;
    DWORD compression;
    HDC hdcDest;

    if (!hDc) /* 1bpp monochrome bitmap */
    {
        // Should use System Bitmap DC hSystemBM, with CreateCompatibleDC for this.
        hdcDest = NtGdiCreateCompatibleDC(0);
        if(!hdcDest)
        {
            DPRINT1("NtGdiCreateCompatibleDC failed\n");
            return NULL;
        }
    }
    else
    {
        hdcDest = hDc;
    }

    Dc = DC_LockDc(hdcDest);
    if (!Dc)
    {
        DPRINT1("Failed to lock hdcDest %p\n", hdcDest);
        EngSetLastError(ERROR_INVALID_HANDLE);
        return NULL;
    }
    /* It's OK to set bpp=0 here, as IntCreateDIBitmap will create a compatible Bitmap
     * if bpp != 1 and ignore the real value that was passed */
    if (pbmi)
    {
        if (pbmi->bmiHeader.biSize == sizeof(BITMAPCOREHEADER))
        {
            BITMAPCOREHEADER* CoreHeader = (BITMAPCOREHEADER*)&pbmi->bmiHeader;
            bpp = CoreHeader->bcBitCount;
            planes = CoreHeader->bcPlanes ? CoreHeader->bcPlanes : 1;
            compression = BI_RGB;
        }
        else
        {
            bpp = pbmi->bmiHeader.biBitCount;
            planes = pbmi->bmiHeader.biPlanes ? pbmi->bmiHeader.biPlanes : 1;
            compression = pbmi->bmiHeader.biCompression;
        }
    }
    else
    {
        bpp = 0;
        planes = 0;
        compression = 0;
    }
    Bmp = IntCreateDIBitmap(Dc, cx, cy, planes, bpp, compression, fInit, pjInit, cjMaxBits, pbmi, cjInfo, iUsage);
    DC_UnlockDc(Dc);

    if(!hDc)
    {
        NtGdiDeleteObjectApp(hdcDest);
    }
    return Bmp;
}

HBITMAP
NTAPI
GreCreateDIBitmapFromPackedDIB(
    _In_reads_(cjPackedDIB )PVOID pvPackedDIB,
    _In_ UINT cjPackedDIB,
    _In_ ULONG uUsage)
{
    PBITMAPINFO pbmi;
    PBYTE pjBits;
    UINT cjInfo, cjBits;
    HBITMAP hbm;

    /* We only support BITMAPINFOHEADER, make sure the size is ok */
    if (cjPackedDIB < sizeof(BITMAPINFOHEADER))
    {
        return NULL;
    }

    /* The packed DIB starts with the BITMAPINFOHEADER */
    pbmi = pvPackedDIB;

    if (cjPackedDIB < pbmi->bmiHeader.biSize)
    {
        return NULL;
    }

    /* Calculate the info size and make sure the packed DIB is large enough */
    cjInfo = DIB_BitmapInfoSize(pbmi, uUsage);
    if (cjPackedDIB <= cjInfo)
    {
        return NULL;
    }

    /* The bitmap bits start after the header */
    pjBits = (PBYTE)pvPackedDIB + cjInfo;
    cjBits = cjPackedDIB - cjInfo;

    hbm = GreCreateDIBitmapInternal(NULL,
                                    pbmi->bmiHeader.biWidth,
                                    abs(pbmi->bmiHeader.biHeight),
                                    CBM_INIT | CBM_CREATDIB,
                                    pjBits,
                                    pbmi,
                                    uUsage,
                                    0,
                                    cjBits,
                                    NULL);

    return hbm;
}

HBITMAP
APIENTRY
NtGdiCreateDIBSection(
    IN HDC hDC,
    IN OPTIONAL HANDLE hSection,
    IN DWORD dwOffset,
    IN BITMAPINFO* bmi,
    IN DWORD Usage,
    IN UINT cjHeader,
    IN FLONG fl,
    IN ULONG_PTR dwColorSpace,
    OUT PVOID *Bits)
{
    HBITMAP hbitmap = 0;
    DC *dc;
    NTSTATUS Status = STATUS_SUCCESS;
    LPBITMAPINFO pbmiSafe;
    PVOID pvBitsSafe = NULL;
    BOOLEAN bBadHeader = FALSE;
    DWORD cjHdr, cjInfo, cjInfo2, cjExpect;
    /* An unknown usage is sized like DIB_RGB_COLORS, and only then refused (Windows 10) */
    WORD wSizeUsage = (Usage > DIB_PAL_INDICES) ? DIB_RGB_COLORS : (WORD)Usage;
    union
    {
        BITMAPCOREHEADER core;
        BITMAPINFOHEADER info;
    } hdr;

    if (!bmi) return hbitmap; // Make sure.

    /* Capture the header once. All later decisions are made on the kernel
       copy, never on the user mode memory, so it can neither fault outside
       of SEH nor change between the size check and its use. */
    pbmiSafe = ExAllocatePoolWithTag(PagedPool, CJ_MAX_DIBSECTION_INFO, 'imBG');
    if (!pbmiSafe)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    RtlZeroMemory(pbmiSafe, CJ_MAX_DIBSECTION_INFO);

    _SEH2_TRY
    {
        /* First fetch: biSize plus enough to size the header */
        ProbeForRead(bmi, sizeof(BITMAPCOREHEADER), 1);
        RtlCopyMemory(&hdr, bmi, sizeof(BITMAPCOREHEADER));
        cjHdr = hdr.core.bcSize;

        if (cjHdr != sizeof(BITMAPCOREHEADER))
        {
            if ((cjHdr < sizeof(BITMAPINFOHEADER)) || (cjHdr > CJ_MAX_DIBSECTION_HEADER))
            {
                bBadHeader = TRUE;
                _SEH2_LEAVE;
            }
            ProbeForRead(bmi, sizeof(BITMAPINFOHEADER), 1);
            RtlCopyMemory(&hdr, bmi, sizeof(BITMAPINFOHEADER));
        }

        /* Size the header + colour table from the kernel copy of the header */
        RtlCopyMemory(pbmiSafe, &hdr, (cjHdr == sizeof(BITMAPCOREHEADER)) ?
                                      sizeof(BITMAPCOREHEADER) : sizeof(BITMAPINFOHEADER));
        cjInfo = (DWORD)DIB_BitmapInfoSize(pbmiSafe, wSizeUsage);
        if ((cjInfo < cjHdr) || (cjInfo > CJ_MAX_DIBSECTION_INFO))
        {
            bBadHeader = TRUE;
            _SEH2_LEAVE;
        }

        /* Second fetch: the whole thing, bounded by cjInfo */
        ProbeForRead(bmi, cjInfo, 1);
        RtlCopyMemory(pbmiSafe, bmi, cjInfo);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (NT_SUCCESS(Status) && !bBadHeader)
    {
        /* The user may have changed the header between the two fetches.
           Everything must still agree with what we sized the copy for. */
        if ((pbmiSafe->bmiHeader.biSize != cjHdr) ||
            ((cjInfo2 = (DWORD)DIB_BitmapInfoSize(pbmiSafe, wSizeUsage)) > cjInfo))
        {
            bBadHeader = TRUE;
        }
    }

    if (!NT_SUCCESS(Status) || bBadHeader)
    {
        ExFreePoolWithTag(pbmiSafe, 'imBG');
        /* A malformed header fails quietly, like before; a faulting
           user pointer is ERROR_INVALID_PARAMETER (Windows 10) */
        if (!NT_SUCCESS(Status)) EngSetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    /* Windows 10 refuses these without touching the last error: a header size that is not the one the header
       implies, and then with ERROR_INVALID_PARAMETER an unknown usage and a missing place for the bits pointer */
    cjExpect = cjInfo2;
    if (cjHdr != sizeof(BITMAPCOREHEADER))
    {
        ULONG cColors = min(pbmiSafe->bmiHeader.biClrUsed, 256);
        ULONG cjColor = (wSizeUsage == DIB_RGB_COLORS) ? sizeof(RGBQUAD) :
                        (wSizeUsage == DIB_PAL_INDICES) ? 0 : sizeof(WORD);

        /* The caller passes the header size rounded up to 4 (Windows 10; gdi32 does) */
        cjExpect += (4 - (cjHdr & 3)) & 3;
        if (pbmiSafe->bmiHeader.biBitCount > 8)
        {
            /* Above 8 bits per pixel biClrUsed adds nothing to the size the header must have */
            cjExpect -= cColors * cjColor;
        }
        else if ((pbmiSafe->bmiHeader.biBitCount != 0) &&
                 (cColors > (1UL << pbmiSafe->bmiHeader.biBitCount)))
        {
            /* A palette bitmap has no more colors than its bit count allows (gdi32 clamps the same way) */
            cjExpect -= (cColors - (1UL << pbmiSafe->bmiHeader.biBitCount)) * cjColor;
        }
    }
    if (cjHeader != cjExpect)
    {
        ExFreePoolWithTag(pbmiSafe, 'imBG');
        return NULL;
    }
    if ((Usage > DIB_PAL_INDICES) || (Bits == NULL))
    {
        ExFreePoolWithTag(pbmiSafe, 'imBG');
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    /* A NULL DC, and a handle that is no DC at all, take the desktop DC (Windows 10). The DC only gives the palette
       for DIB_PAL_COLORS, and that of a new DC is the default palette, which no DC stands for: none is made here, as
       it would take one of the GDI objects the process may have */
    dc = (hDC != 0) ? DC_LockDc(hDC) : NULL;
    hbitmap = DIB_CreateDIBSection(dc,
                                   pbmiSafe,
                                   Usage,
                                   &pvBitsSafe,
                                   hSection,
                                   dwOffset,
                                   0);
    if (dc)
        DC_UnlockDc(dc);

    /* Hand the bits pointer back to user mode under SEH */
    if (hbitmap && Bits)
    {
        _SEH2_TRY
        {
            ProbeForWrite(Bits, sizeof(PVOID), 1);
            *Bits = pvBitsSafe;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
        {
            GreDeleteObject(hbitmap);
            hbitmap = NULL;
            SetLastNtError(Status);
        }
    }

    ExFreePoolWithTag(pbmiSafe, 'imBG');
    return hbitmap;
}

/*
 * Maps a view of the section a DIB section's bits come from into the current process.
 * The handle is looked up in the caller's mode: it must name a section in the caller's
 * own handle table. As measured on Windows 10, the bitmap is made only from a handle with
 * both read and write mapping access to a read-write section: a handle with read-only or
 * write-only mapping access is refused, and so is a read-only or copy-on-write section
 * (the read-write view below cannot be made of it).
 * An image section is refused before it is mapped (as measured on Windows 10: NULL and
 * ERROR_INVALID_PARAMETER).
 * The bitmap is drawn into by the engine, so the view must also hold the whole range the
 * bitmap claims, and every page of it must be committed read-write. Pages of a SEC_RESERVE
 * section that are not committed yet are committed read-write through the view first, in the
 * calling process (Windows 10 makes a bitmap of such a section, measured at offsets 0 and
 * 65536); the caller could commit them itself through its own read-write view. The engine
 * thus never touches a page the caller could not write. A view that still does not satisfy
 * this is unmapped and refused.
 */
static
NTSTATUS
DIB_CheckViewReadWrite(
    _In_ PVOID Base,
    _In_ SIZE_T Size)
{
    ULONG_PTR Address = (ULONG_PTR)Base;
    ULONG_PTR End = Address + Size;
    MEMORY_BASIC_INFORMATION Info;
    NTSTATUS Status;

    while (Address < End)
    {
        Status = ZwQueryVirtualMemory(NtCurrentProcess(),
                                      (PVOID)Address,
                                      MemoryBasicInformation,
                                      &Info,
                                      sizeof(Info),
                                      NULL);
        if (!NT_SUCCESS(Status))
            return Status;

        /* A page that is only reserved (a SEC_RESERVE section): the caller may commit it */
        if (Info.State == MEM_RESERVE && Info.RegionSize != 0)
            return STATUS_NOT_COMMITTED;

        /* Committed, read-write; not read-only, copy-on-write, executable or guarded */
        if (Info.State != MEM_COMMIT ||
            (Info.Protect & ~(PAGE_NOCACHE | PAGE_WRITECOMBINE)) != PAGE_READWRITE ||
            Info.RegionSize == 0)
        {
            return STATUS_SECTION_PROTECTION;
        }

        Address = (ULONG_PTR)Info.BaseAddress + Info.RegionSize;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
DIB_MapCallerSection(
    _In_ HANDLE hSection,
    _Inout_ PLARGE_INTEGER SectionOffset,
    _Inout_ PSIZE_T ViewSize,
    _Out_ PVOID *ViewBase)
{
    const ACCESS_MASK Access = SECTION_MAP_READ | SECTION_MAP_WRITE;
    const ULONG Protect = PAGE_READWRITE;
    const SIZE_T Needed = *ViewSize;
    PVOID SectionObject;
    HANDLE hKernelSection;
    SECTION_BASIC_INFORMATION BasicInfo;
    PVOID CommitBase;
    SIZE_T CommitSize;
    NTSTATUS Status;

    *ViewBase = NULL;

    Status = ObReferenceObjectByHandle(hSection,
                                       Access,
                                       MmSectionObjectType,
                                       ExGetPreviousMode(),
                                       &SectionObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The view is made through a kernel handle to the object that was just
       checked, so the handle value cannot be replaced meanwhile and the view
       is created exactly as before */
    Status = ObOpenObjectByPointer(SectionObject,
                                   OBJ_KERNEL_HANDLE,
                                   NULL,
                                   Access,
                                   MmSectionObjectType,
                                   KernelMode,
                                   &hKernelSection);
    ObDereferenceObject(SectionObject);
    if (!NT_SUCCESS(Status))
        return Status;

    /* No bitmap of an image section */
    Status = ZwQuerySection(hKernelSection, SectionBasicInformation, &BasicInfo, sizeof(BasicInfo), NULL);
    if (NT_SUCCESS(Status) && (BasicInfo.Attributes & SEC_IMAGE))
        Status = STATUS_INVALID_IMAGE_FORMAT;
    if (!NT_SUCCESS(Status))
    {
        ZwClose(hKernelSection);
        return Status;
    }

    Status = ZwMapViewOfSection(hKernelSection,
                                NtCurrentProcess(),
                                ViewBase,
                                0,
                                0,
                                SectionOffset,
                                ViewSize,
                                ViewShare,
                                0,
                                Protect);
    ZwClose(hKernelSection);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The range the bitmap claims (from the start of the view: the offset part and the bits) */
    if (*ViewSize < Needed)
    {
        Status = STATUS_INVALID_VIEW_SIZE;
    }
    else
    {
        Status = DIB_CheckViewReadWrite(*ViewBase, Needed);
        if (Status == STATUS_NOT_COMMITTED)
        {
            /* Commit the reserved pages of the range read-write through the view, then check again */
            CommitBase = *ViewBase;
            CommitSize = Needed;
            Status = ZwAllocateVirtualMemory(NtCurrentProcess(),
                                             &CommitBase,
                                             0,
                                             &CommitSize,
                                             MEM_COMMIT,
                                             PAGE_READWRITE);
            if (NT_SUCCESS(Status))
                Status = DIB_CheckViewReadWrite(*ViewBase, Needed);
            if (Status == STATUS_NOT_COMMITTED)
                Status = STATUS_SECTION_PROTECTION;
        }
    }

    if (!NT_SUCCESS(Status))
    {
        ZwUnmapViewOfSection(NtCurrentProcess(), *ViewBase);
        *ViewBase = NULL;
    }
    return Status;
}

HBITMAP
APIENTRY
DIB_CreateDIBSection(
    PDC dc,
    CONST BITMAPINFO *bmi,
    UINT usage,
    LPVOID *bits,
    HANDLE section,
    DWORD offset,
    DWORD ovr_pitch)
{
    HBITMAP res = 0;
    SURFACE *bmp = NULL;
    void *mapBits = NULL;
    PPALETTE ppalDIB = NULL;

    // Fill BITMAP32 structure with DIB data
    CONST BITMAPINFOHEADER *bi = &bmi->bmiHeader;
    INT effHeight;
    ULONG totalSize, ulPitch;
    ULONGLONG ullPitch;
    BITMAP bm;
    //SIZEL Size;
    HANDLE hSecure = NULL;

    DPRINT("format (%ld,%ld), planes %u, bpp %u, size %lu, colors %lu (%s)\n",
           bi->biWidth, bi->biHeight, bi->biPlanes, bi->biBitCount,
           bi->biSizeImage, bi->biClrUsed, usage == DIB_PAL_COLORS? "PAL" : "RGB");

    /* CreateDIBSection should fail for compressed formats */
    if (bi->biCompression == BI_RLE4 || bi->biCompression == BI_RLE8)
    {
        DPRINT1("no compressed format allowed\n");
        return (HBITMAP)NULL;
    }

    /* The header is user controlled. Do the size arithmetic in a wider type and
       reject anything that does not fit, instead of wrapping into an undersized
       allocation behind a surface that claims the full dimensions. */
    if ((bi->biWidth < 0) || (bi->biHeight == (LONG)MINLONG))
    {
        DPRINT1("Invalid dimensions %ld x %ld\n", bi->biWidth, bi->biHeight);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return (HBITMAP)NULL;
    }

    /* The pitch below is computed from biBitCount and the surface format must have the same
       number of bits per pixel, or the surface rows are wider than the pitch (biBitCount 3 made a
       4 bpp surface on a 3 bpp pitch, biPlanes 2 an 8 bpp surface on a 4 bpp pitch) and drawing
       runs past the end of the bits. A DIB has one plane; only the bit counts a DIB can have are
       accepted, with a non-zero plane count (as the Wine gdi32 bitmap test expects of Windows). */
    if ((bi->biPlanes == 0) ||
        ((bi->biBitCount != 1) && (bi->biBitCount != 4) && (bi->biBitCount != 8) &&
         (bi->biBitCount != 16) && (bi->biBitCount != 24) && (bi->biBitCount != 32)) ||
        ((ULONG)bi->biPlanes * bi->biBitCount > 32))
    {
        DPRINT1("Invalid format: %u planes, %u bits\n", bi->biPlanes, bi->biBitCount);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return (HBITMAP)NULL;
    }

    /* A DIB section without pixels has nothing to map */
    if ((bi->biWidth == 0) || (bi->biHeight == 0))
    {
        DPRINT1("Empty DIB section %ld x %ld\n", bi->biWidth, bi->biHeight);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return (HBITMAP)NULL;
    }

    effHeight = bi->biHeight >= 0 ? bi->biHeight : -bi->biHeight;

    if (ovr_pitch)
    {
        ulPitch = ovr_pitch;
    }
    else
    {
        /* width * bpp is at most 2^31 * 2^16, aligned to 32 bits */
        ullPitch = (((ULONGLONG)bi->biWidth * bi->biBitCount + 31) & ~31ULL) >> 3;
        if (ullPitch > 0xFFFFFFFFULL)
            ulPitch = MAXULONG;
        else
            ulPitch = (ULONG)ullPitch;
    }

    /* SURFACE_AllocSurface converts the pitch back to a pixel count with
       (pitch << 3), so a pitch of 512MB or more would wrap there and leave
       a surface whose rows are shorter than its width. */
    if (ulPitch >= 0x20000000)
    {
        DPRINT1("Pitch too large: %lu\n", ulPitch);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return (HBITMAP)NULL;
    }

    bm.bmType = 0;
    bm.bmWidth = bi->biWidth;
    bm.bmHeight = effHeight;
    bm.bmWidthBytes = (LONG)ulPitch;

    bm.bmPlanes = bi->biPlanes;
    bm.bmBitsPixel = bi->biBitCount;
    bm.bmBits = NULL;

    // Get storage location for DIB bits.  Only use biSizeImage if it's valid and
    // we're dealing with a compressed bitmap.  Otherwise, use width * height.
    if (bi->biSizeImage && (bi->biCompression != BI_RGB) && (bi->biCompression != BI_BITFIELDS))
    {
        totalSize = bi->biSizeImage;
    }
    else if (!NT_SUCCESS(RtlULongMult(ulPitch, (ULONG)effHeight, &totalSize)) ||
             (totalSize > MAXLONG))
    {
        /* A surface holds at most MAXLONG bytes (SURFACE_AllocSurface): refuse before
           allocating the user memory */
        DPRINT1("Size overflow: pitch %lu, height %d\n", ulPitch, effHeight);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return (HBITMAP)NULL;
    }

    if (section)
    {
        SYSTEM_BASIC_INFORMATION Sbi;
        NTSTATUS Status;
        DWORD mapOffset;
        LARGE_INTEGER SectionOffset;
        SIZE_T mapSize;

        Status = ZwQuerySystemInformation(SystemBasicInformation,
                                          &Sbi,
                                          sizeof Sbi,
                                          0);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("ZwQuerySystemInformation failed (0x%lx)\n", Status);
            return NULL;
        }

        mapOffset = offset - (offset % Sbi.AllocationGranularity);
        mapSize = (SIZE_T)totalSize + (offset - mapOffset);
        if (mapSize < totalSize)
        {
            DPRINT1("Section view size overflow\n");
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return NULL;
        }

        SectionOffset.LowPart  = mapOffset;
        SectionOffset.HighPart = 0;

        Status = DIB_MapCallerSection(section, &SectionOffset, &mapSize, &mapBits);
        if (!NT_SUCCESS(Status))
        {
            DPRINT("The caller's section was not mapped (0x%lx)\n", Status);
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return NULL;
        }

        if (mapBits) bm.bmBits = (char *)mapBits + (offset - mapOffset);

        /* The engine uses the bits outside any exception frame: while the DIB section lives the process must not
           unmap the view or make the bits less than read-write (Windows 10 19045 refuses both, measured). Ended,
           with the unmap of this same view, in SURFACE_vCleanup (EngUnmapSectionView) */
        hSecure = MmSecureVirtualMemory(bm.bmBits, totalSize, PAGE_READWRITE);
        if (!hSecure)
        {
            /* The view was changed since it was checked, or no memory: the address is unmapped as it was mapped */
            DPRINT1("The view of the DIB section could not be secured\n");
            ZwUnmapViewOfSection(NtCurrentProcess(), mapBits);
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return NULL;
        }
    }
    else if (ovr_pitch && offset)
        bm.bmBits = UlongToPtr(offset);
    else
    {
        offset = 0;
        bm.bmBits = EngAllocUserMem(totalSize, 0);
        if(!bm.bmBits)
        {
            DPRINT1("Failed to allocate memory\n");
            goto cleanup;
        }

        /* The engine uses these bits outside any exception frame: the process must not be able to free them,
           decommit them or make them less than read-write while the DIB section lives. Ended in SURFACE_vCleanup. */
        hSecure = MmSecureVirtualMemory(bm.bmBits, totalSize, PAGE_READWRITE);
        if (!hSecure)
        {
            DPRINT1("The bits of the DIB section could not be secured\n");
            EngFreeUserMem(bm.bmBits);
            bm.bmBits = NULL;
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            goto cleanup;
        }
    }

    /* Bits the caller gave (ovr_pitch): not secured. The non-NULL value marks the surface as a DIB section for the
       code that tests hSecure for that. */
    if (!hSecure)
        hSecure = DIB_SECTION_NOT_SECURED;

    // Create Device Dependent Bitmap and add DIB pointer
    //Size.cx = bm.bmWidth;
    //Size.cy = abs(bm.bmHeight);
    res = GreCreateBitmapEx(bm.bmWidth,
                            abs(bm.bmHeight),
                            bm.bmWidthBytes,
                            BitmapFormat(bi->biBitCount, bi->biCompression),
                            BMF_DONTCACHE | BMF_USERMEM | BMF_NOZEROINIT |
                            ((bi->biHeight < 0) ? BMF_TOPDOWN : 0),
                            totalSize,
                            bm.bmBits,
                            0);
    if (!res)
    {
        DPRINT1("GreCreateBitmapEx failed\n");
        /* At the limit of GDI objects of the process Windows 10 says ERROR_INVALID_PARAMETER (measured) */
        EngSetLastError(GDIOBJ_bProcessAtHandleQuota() ? ERROR_INVALID_PARAMETER : ERROR_NO_SYSTEM_RESOURCES);
        goto cleanup;
    }
    bmp = SURFACE_ShareLockSurface(res); // HACK
    if (NULL == bmp)
    {
        DPRINT1("SURFACE_LockSurface failed\n");
        EngSetLastError(ERROR_INVALID_HANDLE);
        goto cleanup;
    }

    /* WINE NOTE: WINE makes use of a colormap, which is a color translation
                  table between the DIB and the X physical device. Obviously,
                  this is left out of the ReactOS implementation. Instead,
                  we call NtGdiSetDIBColorTable. */
    bmp->hDIBSection = section;
    bmp->hSecure = hSecure;
    bmp->dwOffset = offset;
    bmp->flags = API_BITMAP;
    bmp->biClrImportant = bi->biClrImportant;

    /* Create a palette for the DIB */
    ppalDIB = CreateDIBPalette(bmi, (ULONG)DIB_BitmapInfoSize(bmi, (WORD)usage), dc, usage);

    // Clean up in case of errors
cleanup:
    if (!res || !bmp || !bm.bmBits || !ppalDIB)
    {
        DPRINT("Got an error res=%p, bmp=%p, bm.bmBits=%p\n", res, bmp, bm.bmBits);
        if (bm.bmBits)
        {
            if (section)
            {
                /* The view is unmapped once, through its secured range: by the surface's cleanup when the surface
                   took it (bmp locked, its fields set above), or below once the surface is gone */
                if (bmp)
                    hSecure = NULL;
                bm.bmBits = NULL;
            }
            else if (!offset)
            {
                if (res)
                {
                    /* The surface holds the bits, and deleting it below gives them back (SURFACE_vCleanup ends the
                       secured range it was given; one it was not given is ended here first) */
                    if (!bmp && DIB_IS_SECURE_HANDLE(hSecure))
                        MmUnsecureVirtualMemory(hSecure);
                }
                else
                {
                    if (DIB_IS_SECURE_HANDLE(hSecure))
                        MmUnsecureVirtualMemory(hSecure);
                    EngFreeUserMem(bm.bmBits);
                }
                bm.bmBits = NULL;
            }
        }

        if (bmp)
        {
            SURFACE_ShareUnlockSurface(bmp);
            bmp = NULL;
        }

        if (res)
        {
            GreDeleteObject(res);
            res = 0;
        }

        /* A view the surface did not take */
        if (section && DIB_IS_SECURE_HANDLE(hSecure))
        {
            MmUnmapSecuredView(hSecure);
            hSecure = NULL;
        }

        if(ppalDIB)
        {
            PALETTE_ShareUnlockPalette(ppalDIB);
        }
    }

    if (bmp)
    {
        /* If we're here, everything went fine */
        SURFACE_vSetPalette(bmp, ppalDIB);
        PALETTE_ShareUnlockPalette(ppalDIB);
        SURFACE_ShareUnlockSurface(bmp);
    }

    // Return BITMAP handle and storage location
    if (NULL != bm.bmBits && NULL != bits)
    {
        *bits = bm.bmBits;
    }

    return res;
}

/***********************************************************************
 *           DIB_GetBitmapInfo
 *
 * Get the info from a bitmap header.
 * Return 0 for COREHEADER, 1 for INFOHEADER, -1 for error.
 */
int
FASTCALL
DIB_GetBitmapInfo( const BITMAPINFOHEADER *header, LONG *width,
                   LONG *height, WORD *planes, WORD *bpp, DWORD *compr, DWORD *size )
{
    if (header->biSize == sizeof(BITMAPCOREHEADER))
    {
        const BITMAPCOREHEADER *core = (const BITMAPCOREHEADER *)header;
        *width  = core->bcWidth;
        *height = core->bcHeight;
        *planes = core->bcPlanes;
        *bpp    = core->bcBitCount;
        *compr  = BI_RGB;
        *size   = 0;
        return 0;
    }
    if (header->biSize >= sizeof(BITMAPINFOHEADER)) /* Assume BITMAPINFOHEADER */
    {
        *width  = header->biWidth;
        *height = header->biHeight;
        *planes = header->biPlanes;
        *bpp    = header->biBitCount;
        *compr  = header->biCompression;
        *size   = header->biSizeImage;
        return 1;
    }
    DPRINT1("(%u): unknown/wrong size for header\n", header->biSize );
    return -1;
}

/***********************************************************************
 *           DIB_GetDIBImageBytes
 *
 * Return the number of bytes used to hold the image in a DIB bitmap.
 * 11/16/1999 (RJJ) lifted from wine
 */

INT APIENTRY DIB_GetDIBImageBytes(INT  width, INT height, INT depth)
{
    ULONGLONG cjRow, cjImage, cLines;

    /* The header fields are user controlled: compute in 64 bits and return 0 (no image) for
       anything that is negative or does not fit, instead of a wrapped, too small size */
    if ((width < 0) || (depth <= 0))
        return 0;

    cLines = (height < 0) ? (ULONGLONG)(-(LONGLONG)height) : (ULONGLONG)height;
    cjRow = (((ULONGLONG)width * (ULONG)depth + 31) & ~31ULL) >> 3;
    if ((cLines != 0) && (cjRow > (ULONGLONG)MAXLONG / cLines))
        return 0;

    cjImage = cjRow * cLines;
    return (INT)cjImage;
}

/***********************************************************************
 *           DIB_BitmapInfoSize
 *
 * Return the size of the bitmap info structure including color table.
 * 11/16/1999 (RJJ) lifted from wine
 */

INT FASTCALL DIB_BitmapInfoSize(const BITMAPINFO * info, WORD coloruse)
{
    unsigned int colors, size, masks = 0;
    unsigned int colorsize;

    colorsize = (coloruse == DIB_RGB_COLORS) ? sizeof(RGBQUAD) :
                (coloruse == DIB_PAL_INDICES) ? 0 :
                sizeof(WORD);

    if (info->bmiHeader.biSize == sizeof(BITMAPCOREHEADER))
    {
        const BITMAPCOREHEADER *core = (const BITMAPCOREHEADER *)info;
        if (core->bcBitCount == 0)
        {
            return sizeof(BITMAPCOREHEADER);
        }
        colors = (core->bcBitCount <= 8) ? 1 << core->bcBitCount : 0;
        return sizeof(BITMAPCOREHEADER) + colors * colorsize;
    }
    else  /* Assume BITMAPINFOHEADER */
    {
        if (info->bmiHeader.biBitCount == 0)
        {
            return info->bmiHeader.biSize;
        } 
        colors = info->bmiHeader.biClrUsed;
        if (colors > 256) colors = 256;
        if (!colors && (info->bmiHeader.biBitCount <= 8))
            colors = 1 << info->bmiHeader.biBitCount;
        if (info->bmiHeader.biCompression == BI_BITFIELDS) masks = 3;
        size = max( info->bmiHeader.biSize, sizeof(BITMAPINFOHEADER) + masks * sizeof(DWORD) );
        return size + colors * colorsize;
    }
}

HPALETTE
FASTCALL
DIB_MapPaletteColors(PPALETTE ppalDc, CONST BITMAPINFO* lpbmi)
{
    PPALETTE ppalNew;
    ULONG nNumColors,i;
    USHORT *lpIndex;
    HPALETTE hpal;

    if (!(ppalDc->flFlags & PAL_INDEXED))
    {
        return NULL;
    }

    nNumColors = 1 << lpbmi->bmiHeader.biBitCount;
    if (lpbmi->bmiHeader.biClrUsed)
    {
        nNumColors = min(nNumColors, lpbmi->bmiHeader.biClrUsed);
    }

    ppalNew = PALETTE_AllocPalWithHandle(PAL_INDEXED, nNumColors, NULL, 0, 0, 0);
    if (ppalNew == NULL)
    {
        DPRINT1("Could not allocate palette\n");
        return NULL;
    }

    lpIndex = (USHORT *)((PBYTE)lpbmi + lpbmi->bmiHeader.biSize);

    for (i = 0; i < nNumColors; i++)
    {
        ULONG iColorIndex = *lpIndex % ppalDc->NumColors;
        ppalNew->IndexedColors[i] = ppalDc->IndexedColors[iColorIndex];
        lpIndex++;
    }

    hpal = ppalNew->BaseObject.hHmgr;
    PALETTE_UnlockPalette(ppalNew);

    return hpal;
}

/* Converts a BITMAPCOREINFO to a BITMAPINFO structure,
 * or does nothing if it's already a BITMAPINFO (or V4 or V5) */
BITMAPINFO*
FASTCALL
DIB_ConvertBitmapInfo (CONST BITMAPINFO* pbmi, DWORD Usage)
{
    CONST BITMAPCOREINFO* pbmci = (BITMAPCOREINFO*)pbmi;
    BITMAPINFO* pNewBmi ;
    UINT numColors = 0, ColorsSize = 0;

    if(pbmi->bmiHeader.biSize >= sizeof(BITMAPINFOHEADER)) return (BITMAPINFO*)pbmi;
    if(pbmi->bmiHeader.biSize != sizeof(BITMAPCOREHEADER)) return NULL;

    if(pbmci->bmciHeader.bcBitCount <= 8)
    {
        numColors = 1 << pbmci->bmciHeader.bcBitCount;
        if(Usage == DIB_PAL_COLORS)
        {
            ColorsSize = numColors * sizeof(WORD);
        }
        else
        {
            ColorsSize = numColors * sizeof(RGBQUAD);
        }
    }
    else if (Usage == DIB_PAL_COLORS)
    {
        /* Invalid at high-res */
        return NULL;
    }

    /* Room for a full colour table, whatever the bit count: GreGetDIBitsInternal fills up to 256
       entries (or 256 WORD indices) into the converted info */
    pNewBmi = ExAllocatePoolWithTag(PagedPool, sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD), TAG_DIB);
    if(!pNewBmi) return NULL;

    RtlZeroMemory(pNewBmi, sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD));

    pNewBmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    pNewBmi->bmiHeader.biBitCount = pbmci->bmciHeader.bcBitCount;
    pNewBmi->bmiHeader.biWidth = pbmci->bmciHeader.bcWidth;
    pNewBmi->bmiHeader.biHeight = pbmci->bmciHeader.bcHeight;
    pNewBmi->bmiHeader.biPlanes = pbmci->bmciHeader.bcPlanes;
    pNewBmi->bmiHeader.biCompression = BI_RGB ;
    pNewBmi->bmiHeader.biSizeImage = DIB_GetDIBImageBytes(pNewBmi->bmiHeader.biWidth,
                                     pNewBmi->bmiHeader.biHeight,
                                     pNewBmi->bmiHeader.biBitCount);
    pNewBmi->bmiHeader.biClrUsed = numColors;

    if(Usage == DIB_PAL_COLORS)
    {
        RtlCopyMemory(pNewBmi->bmiColors, pbmci->bmciColors, ColorsSize);
    }
    else
    {
        UINT i;
        for(i=0; i<numColors; i++)
        {
            pNewBmi->bmiColors[i].rgbRed = pbmci->bmciColors[i].rgbtRed;
            pNewBmi->bmiColors[i].rgbGreen = pbmci->bmciColors[i].rgbtGreen;
            pNewBmi->bmiColors[i].rgbBlue = pbmci->bmciColors[i].rgbtBlue;
        }
    }

    return pNewBmi ;
}

/* Frees a BITMAPINFO created with DIB_ConvertBitmapInfo */
VOID
FASTCALL
DIB_FreeConvertedBitmapInfo(BITMAPINFO* converted, BITMAPINFO* orig, DWORD usage)
{
    BITMAPCOREINFO* pbmci;
    if((converted == NULL) || (converted == orig))
        return;

    if(usage == -1)
    {
        /* Caller don't want any conversion */
        ExFreePoolWithTag(converted, TAG_DIB);
        return;
    }

    /* Perform inverse conversion */
    pbmci = (BITMAPCOREINFO*)orig;

    ASSERT(pbmci->bmciHeader.bcSize == sizeof(BITMAPCOREHEADER));
    pbmci->bmciHeader.bcBitCount = converted->bmiHeader.biBitCount;
    pbmci->bmciHeader.bcWidth = converted->bmiHeader.biWidth;
    pbmci->bmciHeader.bcHeight = converted->bmiHeader.biHeight;
    pbmci->bmciHeader.bcPlanes = converted->bmiHeader.biPlanes;

    if(pbmci->bmciHeader.bcBitCount <= 8)
    {
        UINT numColors = converted->bmiHeader.biClrUsed;
        if(!numColors) numColors = 1 << pbmci->bmciHeader.bcBitCount;
        if(usage == DIB_PAL_COLORS)
        {
            RtlZeroMemory(pbmci->bmciColors, ((SIZE_T)1 << pbmci->bmciHeader.bcBitCount) * sizeof(WORD));
            RtlCopyMemory(pbmci->bmciColors, converted->bmiColors, numColors * sizeof(WORD));
        }
        else
        {
            UINT i;
            RtlZeroMemory(pbmci->bmciColors, ((SIZE_T)1 << pbmci->bmciHeader.bcBitCount) * sizeof(RGBTRIPLE));
            for(i=0; i<numColors; i++)
            {
                pbmci->bmciColors[i].rgbtRed = converted->bmiColors[i].rgbRed;
                pbmci->bmciColors[i].rgbtGreen = converted->bmiColors[i].rgbGreen;
                pbmci->bmciColors[i].rgbtBlue = converted->bmiColors[i].rgbBlue;
            }
        }
    }
    /* Now free it, it's not needed anymore */
    ExFreePoolWithTag(converted, TAG_DIB);
}

/* EOF */
