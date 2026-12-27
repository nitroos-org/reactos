
#include <precomp.h>
#include "gdi_private.h"
#undef SetWorldTransform

#define NDEBUG
#include <debug.h>

static
GDILOOBJTYPE
ConvertObjectType(
    WORD wType)
{
    /* Get the GDI object type */
    switch (wType)
    {
        case OBJ_PEN: return GDILoObjType_LO_PEN_TYPE;
        case OBJ_BRUSH: return GDILoObjType_LO_BRUSH_TYPE;
        case OBJ_DC: return GDILoObjType_LO_DC_TYPE;
        case OBJ_METADC: return GDILoObjType_LO_METADC16_TYPE;
        case OBJ_PAL: return GDILoObjType_LO_PALETTE_TYPE;
        case OBJ_FONT: return GDILoObjType_LO_FONT_TYPE;
        case OBJ_BITMAP: return GDILoObjType_LO_BITMAP_TYPE;
        case OBJ_REGION: return GDILoObjType_LO_REGION_TYPE;
        case OBJ_METAFILE: return GDILoObjType_LO_METAFILE16_TYPE;
        case OBJ_MEMDC: return GDILoObjType_LO_DC_TYPE;
        case OBJ_EXTPEN: return GDILoObjType_LO_EXTPEN_TYPE;
        case OBJ_ENHMETADC: return GDILoObjType_LO_ALTDC_TYPE;
        case OBJ_ENHMETAFILE: return GDILoObjType_LO_METAFILE_TYPE;
        case OBJ_COLORSPACE: return GDILoObjType_LO_ICMLCS_TYPE;
        default: return 0;
    }
}

HGDIOBJ
alloc_gdi_handle(
    PVOID pvObject,
    WORD wType,
    const struct gdi_obj_funcs *funcs)
{
    GDILOOBJTYPE eObjType;

    /* Get the GDI object type */
    eObjType = ConvertObjectType(wType);
    if ((eObjType != GDILoObjType_LO_METAFILE_TYPE) &&
        (eObjType != GDILoObjType_LO_METAFILE16_TYPE) &&
        (eObjType != GDILoObjType_LO_METADC16_TYPE))
    {
        /* This is not supported! */
        ASSERT(FALSE);
        return NULL;
    }

    /* Insert the client object */
    return GdiCreateClientObj(pvObject, eObjType);
}

PVOID
free_gdi_handle(HGDIOBJ hobj)
{
    /* Should be a client object */
    return GdiDeleteClientObj(hobj);
}

PVOID
GDI_GetObjPtr(
    HGDIOBJ hobj,
    WORD wType)
{
    GDILOOBJTYPE eObjType;

    /* Check if the object type matches */
    eObjType = ConvertObjectType(wType);
    if ((eObjType == 0) || (GDI_HANDLE_GET_TYPE(hobj) != eObjType))
    {
        return NULL;
    }

    /* Check if we have an ALTDC */
    if (eObjType == GDILoObjType_LO_ALTDC_TYPE)
    {
        /* Object is stored as LDC */
        return GdiGetLDC(hobj);
    }

    /* Check for client objects */
    if ((eObjType == GDILoObjType_LO_METAFILE_TYPE) ||
        (eObjType == GDILoObjType_LO_METAFILE16_TYPE) ||
        (eObjType == GDILoObjType_LO_METADC16_TYPE))
    {
        return GdiGetClientObjLink(hobj);
    }

    /* This should never happen! */
    ASSERT(FALSE);
    return NULL;
}

VOID
GDI_ReleaseObj(HGDIOBJ hobj)
{
    /* We don't do any reference-counting */
}

WINEDC*
alloc_dc_ptr(WORD magic)
{
    WINEDC* pWineDc;

    /* Allocate the Wine DC */
    pWineDc = HeapAlloc(GetProcessHeap(), 0, sizeof(*pWineDc));
    if (pWineDc == NULL)
    {
        return NULL;
    }

    ZeroMemory(pWineDc, sizeof(*pWineDc));
    pWineDc->hBrush = GetStockObject(WHITE_BRUSH);
    pWineDc->hPen = GetStockObject(BLACK_PEN);

    if (magic == OBJ_ENHMETADC)
    {
        /* We create a metafile DC, but we ignore the reference DC, this is
           handled by the wine code */
        pWineDc->hdc = NtGdiCreateMetafileDC(NULL);
        if (pWineDc->hdc == NULL)
        {
            HeapFree(GetProcessHeap(), 0, pWineDc);
            return NULL;
        }

        pWineDc->iType = LDC_EMFLDC;

        /* Set the Wine DC as LDC */
        GdiSetLDC(pWineDc->hdc, pWineDc);
    }
    else
    {
        // nothing else supported!
        ASSERT(FALSE);
    }

    return pWineDc;
}

WINEDC*
get_dc_ptr(HDC hdc)
{
    /* Check for EMF DC */
    if (GDI_HANDLE_GET_TYPE(hdc) == GDILoObjType_LO_ALTDC_TYPE)
    {
        /* The Wine DC is stored as the LDC */
        return (WINEDC*)GdiGetLDC(hdc);
    }

    /* Check for METADC16 */
    if (GDI_HANDLE_GET_TYPE(hdc) == GDILoObjType_LO_METADC16_TYPE)
    {
        return GdiGetClientObjLink(hdc);
    }

    return NULL;
}

VOID
GDI_hdc_using_object(
    HGDIOBJ hobj,
    HDC hdc)
{
    /* Record that we have an object in use by a METADC. We simply link the
       object to the HDC that we use. Wine API does not give us a way to
       respond to failure, so we silently ignore it */
    if (!GdiCreateClientObjLink(hobj, hdc))
    {
        /* Ignore failure, and return */
        DPRINT1("Failed to create link for selected METADC object.\n");
        return;
    }
}

VOID
GDI_hdc_not_using_object(
    HGDIOBJ hobj,
    HDC hdc)
{
    HDC hdcLink;

    /* Remove the HDC link for the object */
    hdcLink = GdiRemoveClientObjLink(hobj);
    ASSERT(hdcLink == NULL || hdcLink == hdc);
}

/***********************************************************************
 *           bitmap_info_size
 *
 * Return the size of the bitmap info structure including color table.
 */
int
bitmap_info_size(
    const BITMAPINFO * info,
    WORD coloruse)
{
    unsigned int colors, size, masks = 0;

    if (info->bmiHeader.biSize == sizeof(BITMAPCOREHEADER))
    {
        const BITMAPCOREHEADER *core = (const BITMAPCOREHEADER *)info;
        colors = (core->bcBitCount <= 8) ? 1 << core->bcBitCount : 0;
        return sizeof(BITMAPCOREHEADER) + colors *
             ((coloruse == DIB_RGB_COLORS) ? sizeof(RGBTRIPLE) : sizeof(WORD));
    }
    else  /* assume BITMAPINFOHEADER */
    {
        if (info->bmiHeader.biClrUsed) colors = min( info->bmiHeader.biClrUsed, 256 );
        else colors = info->bmiHeader.biBitCount > 8 ? 0 : 1 << info->bmiHeader.biBitCount;
        if (info->bmiHeader.biCompression == BI_BITFIELDS) masks = 3;
        size = max( info->bmiHeader.biSize, sizeof(BITMAPINFOHEADER) + masks * sizeof(DWORD) );
        return size + colors * ((coloruse == DIB_RGB_COLORS) ? sizeof(RGBQUAD) : sizeof(WORD));
    }
}

/* A BITMAPINFO with room for the largest color table */
typedef union
{
    BITMAPINFO bmi;
    BYTE Buffer[FIELD_OFFSET(BITMAPINFO, bmiColors[256])];
} BRUSH_BITMAPINFO;

/* Gets the colors of the pixels, from the bottom to the top. The caller frees them. */
static
RGBQUAD *
get_brush_pixels(
    HDC hdc,
    HBITMAP hbmp,
    LONG cx,
    LONG cy)
{
    BRUSH_BITMAPINFO Info32;
    ULONGLONG cjPixels = (ULONGLONG)cx * cy * sizeof(RGBQUAD);
    RGBQUAD *pPixels;

    if (cjPixels > MAXLONG)
        return NULL;

    pPixels = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)cjPixels);
    if (pPixels == NULL)
        return NULL;

    ZeroMemory(&Info32, sizeof(Info32));
    Info32.bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    Info32.bmi.bmiHeader.biWidth = cx;
    Info32.bmi.bmiHeader.biHeight = cy;
    Info32.bmi.bmiHeader.biPlanes = 1;
    Info32.bmi.bmiHeader.biBitCount = 32;
    Info32.bmi.bmiHeader.biCompression = BI_RGB;
    if (!GetDIBits(hdc, hbmp, 0, cy, pPixels, &Info32.bmi, DIB_RGB_COLORS))
    {
        HeapFree(GetProcessHeap(), 0, pPixels);
        return NULL;
    }

    return pPixels;
}

/*
 * GetDIBits gives a bitmap of 16 bits that is not a DIB section 6 bits of green. Returns whether
 * 5 bits hold every green there is: then the pixels are those of a DIB without masks.
 */
static
BOOL
is_brush_555(
    const RGBQUAD *pPixels,
    SIZE_T cPixels)
{
    /* The 8 bits win32k makes of 5 bits */
    static const BYTE aj5to8[32] =
    {
          0,   8,  16,  25,  33,  41,  49,  58,  66,  74,  82,  90,  99, 107, 115, 123,
        132, 140, 148, 156, 165, 173, 181, 189, 197, 206, 214, 222, 231, 239, 247, 255
    };
    SIZE_T i;

    for (i = 0; i < cPixels; i++)
    {
        if (aj5to8[pPixels[i].rgbGreen >> 3] != pPixels[i].rgbGreen)
            return FALSE;
    }

    return TRUE;
}

/*
 * GetDIBits gives a bitmap of 1, 4 or 8 bits that is not a DIB section a standard color table, or
 * the one of the DC, and not the one the brush was made with. If a pixel has another color than
 * this table says, the table and the bits are made from the colors of the pixels.
 */
static
BOOL
get_brush_colors(
    const RGBQUAD *pPixels,
    PBITMAPINFO pbmi,
    PBYTE pjBits,
    UINT uUsage)
{
    const UINT cBits = pbmi->bmiHeader.biBitCount;
    const UINT cx = pbmi->bmiHeader.biWidth, cy = pbmi->bmiHeader.biHeight;
    const UINT cjLine = pbmi->bmiHeader.biSizeImage / cy;
    const UINT cMaxColors = 1 << cBits;
    PWORD pwColors = (PWORD)pbmi->bmiColors;
    COLORREF acrColors[256], crPixel;
    const RGBQUAD *pPixel;
    UINT x, y, i, iShift, cColors = 0;
    BOOL bSame = (uUsage == DIB_RGB_COLORS);

    /* Keep a table that is right */
    for (y = 0, pPixel = pPixels; bSame && y < cy; y++)
    {
        for (x = 0; bSame && x < cx; x++, pPixel++)
        {
            iShift = 8 - cBits - ((x * cBits) & 7);
            i = (pjBits[y * cjLine + x * cBits / 8] >> iShift) & (cMaxColors - 1);
            bSame = (pPixel->rgbRed == pbmi->bmiColors[i].rgbRed &&
                     pPixel->rgbGreen == pbmi->bmiColors[i].rgbGreen &&
                     pPixel->rgbBlue == pbmi->bmiColors[i].rgbBlue);
        }
    }

    if (bSame)
        return TRUE;

    ZeroMemory(pbmi->bmiColors, 256 * sizeof(RGBQUAD));
    ZeroMemory(pjBits, pbmi->bmiHeader.biSizeImage);

    for (y = 0, pPixel = pPixels; y < cy; y++)
    {
        for (x = 0, i = 0; x < cx; x++, pPixel++)
        {
            crPixel = RGB(pPixel->rgbRed, pPixel->rgbGreen, pPixel->rgbBlue);

            /* Most pixels have the color of the one before */
            if (i >= cColors || acrColors[i] != crPixel)
            {
                for (i = 0; i < cColors && acrColors[i] != crPixel; i++);
            }

            if (i == cColors)
            {
                if (cColors == cMaxColors)
                    return FALSE;

                acrColors[cColors++] = crPixel;
                if (uUsage == DIB_PAL_COLORS)
                {
                    /* The colors of such a brush are its palette indices */
                    pwColors[i] = LOWORD(crPixel);
                }
                else
                {
                    pbmi->bmiColors[i] = *pPixel;
                    pbmi->bmiColors[i].rgbReserved = 0;
                }
            }

            iShift = 8 - cBits - ((x * cBits) & 7);
            pjBits[y * cjLine + x * cBits / 8] |= i << iShift;
        }
    }

    return TRUE;
}

/* Gets the DIB of a pattern brush. Each of pbmi, pvBits and puUsage can be NULL. */
BOOL
get_brush_bitmap_info(
    HBRUSH hbr,
    PBITMAPINFO pbmi,
    PVOID pvBits,
    PUINT puUsage)
{
    BRUSH_BITMAPINFO Info;
    HBITMAP hbmp;
    HDC hdc;
    PVOID Bits = NULL;
    RGBQUAD *pPixels = NULL;
    UINT uUsage;
    BOOL bRet = FALSE;

    /* Call win32k to get the bitmap handle and color usage */
    hbmp = NtGdiGetObjectBitmapHandle(hbr, &uUsage);
    if (hbmp == NULL)
        return FALSE;

    hdc = GetDC(NULL);
    if (hdc == NULL)
        return FALSE;

    /* Initialize the BITMAPINFO */
    ZeroMemory(&Info, sizeof(Info));
    Info.bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);

    /* Retrieve information about the bitmap */
    if (!GetDIBits(hdc, hbmp, 0, 0, NULL, &Info.bmi, uUsage))
        goto Exit;

    /* The lines are always recorded from the bottom to the top */
    Info.bmi.bmiHeader.biHeight = abs(Info.bmi.bmiHeader.biHeight);

    if (Info.bmi.bmiHeader.biBitCount <= 16)
    {
        pPixels = get_brush_pixels(hdc, hbmp, Info.bmi.bmiHeader.biWidth, Info.bmi.bmiHeader.biHeight);
        if (pPixels == NULL)
            goto Exit;

        if (Info.bmi.bmiHeader.biBitCount == 16 &&
            is_brush_555(pPixels, (SIZE_T)Info.bmi.bmiHeader.biWidth * Info.bmi.bmiHeader.biHeight))
        {
            Info.bmi.bmiHeader.biCompression = BI_RGB;
        }
    }

    /* Retrieve the bitmap bits. The color table comes only with them. */
    Bits = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Info.bmi.bmiHeader.biSizeImage);
    if (Bits == NULL)
        goto Exit;

    if (!GetDIBits(hdc, hbmp, 0, Info.bmi.bmiHeader.biHeight, Bits, &Info.bmi, uUsage))
        goto Exit;

    if (Info.bmi.bmiHeader.biBitCount <= 8)
    {
        if (!get_brush_colors(pPixels, &Info.bmi, Bits, uUsage))
            goto Exit;

        /* GetDIBits doesn't set biClrUsed, but wine code needs it, so we set it */
        Info.bmi.bmiHeader.biClrUsed = 1 << Info.bmi.bmiHeader.biBitCount;
    }

    if (pbmi)
        CopyMemory(pbmi, &Info.bmi, get_dib_info_size(&Info.bmi, uUsage));
    if (pvBits)
        CopyMemory(pvBits, Bits, Info.bmi.bmiHeader.biSizeImage);
    if (puUsage)
        *puUsage = uUsage;
    bRet = TRUE;

Exit:
    if (pPixels)
        HeapFree(GetProcessHeap(), 0, pPixels);
    if (Bits)
        HeapFree(GetProcessHeap(), 0, Bits);
    ReleaseDC(NULL, hdc);
    return bRet;
}

BOOL
WINAPI
SetVirtualResolution(
    HDC hdc,
    DWORD cxVirtualDevicePixel,
    DWORD cyVirtualDevicePixel,
    DWORD cxVirtualDeviceMm,
    DWORD cyVirtualDeviceMm)
{
    return NtGdiSetVirtualResolution(hdc,
                                     cxVirtualDevicePixel,
                                     cyVirtualDevicePixel,
                                     cxVirtualDeviceMm,
                                     cyVirtualDeviceMm);
}

BOOL
WINAPI
DeleteColorSpace(
    HCOLORSPACE hcs)
{
    return NtGdiDeleteColorSpace(hcs);
}
void
__cdecl
_assert (
    const char *exp,
    const char *file,
    unsigned line)
{
    DbgRaiseAssertionFailure();
}

/******************************************************************************/
BOOL
WINAPI
METADC_SetD(
     _In_ HDC hdc,
     _In_ DWORD dwIn,
     _In_ USHORT usMF16Id
)
{
    switch(usMF16Id)
    {
    case META_SETMAPMODE:
        return METADC_SetMapMode(hdc, dwIn);
    case META_SETRELABS:
        return METADC_SetRelAbs(hdc, dwIn);
    default:
        return FALSE;
    }
}

BOOL
WINAPI
EMFDC_SetD(
    _In_ PLDC pldc,
    _In_ DWORD dwIn,
    _In_ ULONG ulMFId)
{
    switch(ulMFId)
    {
    case EMR_SETMAPMODE:
        return EMFDC_SetMapMode( pldc, dwIn);
    case EMR_SETARCDIRECTION:
        return EMFDC_SetArcDirection( pldc, dwIn);
    default:
        return FALSE;
    }
}

extern void METADC_DeleteObject( HDC hdc, HGDIOBJ obj );
extern void emfdc_delete_object( HDC hdc, HGDIOBJ obj );

VOID
WINAPI
METADC_RosGlueDeleteObject(HGDIOBJ hobj)
{
    GDILOOBJTYPE eObjectType;
    HDC hdc;

    /* Check for one of the types we actually handle here */
    eObjectType = GDI_HANDLE_GET_TYPE(hobj);
    if ((eObjectType != GDILoObjType_LO_BRUSH_TYPE) &&
        (eObjectType != GDILoObjType_LO_PEN_TYPE) &&
        (eObjectType != GDILoObjType_LO_EXTPEN_TYPE) &&
        (eObjectType != GDILoObjType_LO_PALETTE_TYPE) &&
        (eObjectType != GDILoObjType_LO_FONT_TYPE))
    {
        return;
    }

    /* Check if we have a client object link and remove it if it was found.
       The link is the HDC that the object was selected into. */
    hdc = GdiRemoveClientObjLink(hobj);
    if (hdc == NULL)
    {
        DPRINT1("the link was not found\n");
        /* The link was not found, so we are not handling this object here */
        return;
    }

    if ( GDI_HANDLE_GET_TYPE(hdc) == GDILoObjType_LO_METADC16_TYPE ) METADC_DeleteObject( hdc, hobj );

    if ( GDI_HANDLE_GET_TYPE(hdc) == GDILoObjType_LO_ALTDC_TYPE )
    {
        LDC* pWineDc = GdiGetLDC(hdc);
        if ( pWineDc )
        {
            emfdc_delete_object( hdc, hobj );
        }
    }
}

BOOL
WINAPI
METADC_RosGlueDeleteDC(
    _In_ HDC hdc)
{
    LDC* pWineDc = NULL;

    if ( GDI_HANDLE_GET_TYPE(hdc) == GDILoObjType_LO_METADC16_TYPE )
    {
        return METADC_DeleteDC(hdc);
    }

    if ( GDI_HANDLE_GET_TYPE(hdc) == GDILoObjType_LO_ALTDC_TYPE )
    {
        pWineDc = GdiGetLDC(hdc);

        if ( pWineDc )
        {
            // Handle Printer LDC
            if (pWineDc->iType != LDC_EMFLDC)
            {
               //return IntDeleteDC(hdc);
            }

            EMFDC_DeleteDC( pWineDc );

            /* Get rid of the LDC */
            ASSERT(GdiGetLDC(pWineDc->hDC) == pWineDc);
            GdiSetLDC(pWineDc->hDC, NULL);

            /* Free the Wine DC */
            HeapFree(GetProcessHeap(), 0, pWineDc);
        }
    }

    return NtGdiDeleteObjectApp(hdc);
}

