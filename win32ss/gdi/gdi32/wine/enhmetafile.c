/*
 * Enhanced metafile functions
 * Copyright 1998 Douglas Ridgway
 *           1999 Huw D M Davies
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 *
 * NOTES:
 *
 * The enhanced format consists of the following elements:
 *
 *    A header
 *    A table of handles to GDI objects
 *    An array of metafile records
 *    A private palette
 *
 *
 *  The standard format consists of a header and an array of metafile records.
 *
 */

#include "config.h"
#include "wine/port.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winnls.h"
#include "winerror.h"
#include "gdi_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(enhmetafile);


static CRITICAL_SECTION enhmetafile_cs;
static CRITICAL_SECTION_DEBUG critsect_debug =
{
    0, 0, &enhmetafile_cs,
    { &critsect_debug.ProcessLocksList, &critsect_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": enhmetafile_cs") }
};
static CRITICAL_SECTION enhmetafile_cs = { &critsect_debug, -1, 0, 0, 0, 0 };

typedef struct
{
    ENHMETAHEADER  *emh;
    BOOL           on_disk;   /* true if metafile is on disk */
} ENHMETAFILEOBJ;

static const struct emr_name {
    DWORD type;
    const char *name;
} emr_names[] = {
#define X(p) {p, #p}
X(EMR_HEADER),
X(EMR_POLYBEZIER),
X(EMR_POLYGON),
X(EMR_POLYLINE),
X(EMR_POLYBEZIERTO),
X(EMR_POLYLINETO),
X(EMR_POLYPOLYLINE),
X(EMR_POLYPOLYGON),
X(EMR_SETWINDOWEXTEX),
X(EMR_SETWINDOWORGEX),
X(EMR_SETVIEWPORTEXTEX),
X(EMR_SETVIEWPORTORGEX),
X(EMR_SETBRUSHORGEX),
X(EMR_EOF),
X(EMR_SETPIXELV),
X(EMR_SETMAPPERFLAGS),
X(EMR_SETMAPMODE),
X(EMR_SETBKMODE),
X(EMR_SETPOLYFILLMODE),
X(EMR_SETROP2),
X(EMR_SETSTRETCHBLTMODE),
X(EMR_SETTEXTALIGN),
X(EMR_SETCOLORADJUSTMENT),
X(EMR_SETTEXTCOLOR),
X(EMR_SETBKCOLOR),
X(EMR_OFFSETCLIPRGN),
X(EMR_MOVETOEX),
X(EMR_SETMETARGN),
X(EMR_EXCLUDECLIPRECT),
X(EMR_INTERSECTCLIPRECT),
X(EMR_SCALEVIEWPORTEXTEX),
X(EMR_SCALEWINDOWEXTEX),
X(EMR_SAVEDC),
X(EMR_RESTOREDC),
X(EMR_SETWORLDTRANSFORM),
X(EMR_MODIFYWORLDTRANSFORM),
X(EMR_SELECTOBJECT),
X(EMR_CREATEPEN),
X(EMR_CREATEBRUSHINDIRECT),
X(EMR_DELETEOBJECT),
X(EMR_ANGLEARC),
X(EMR_ELLIPSE),
X(EMR_RECTANGLE),
X(EMR_ROUNDRECT),
X(EMR_ARC),
X(EMR_CHORD),
X(EMR_PIE),
X(EMR_SELECTPALETTE),
X(EMR_CREATEPALETTE),
X(EMR_SETPALETTEENTRIES),
X(EMR_RESIZEPALETTE),
X(EMR_REALIZEPALETTE),
X(EMR_EXTFLOODFILL),
X(EMR_LINETO),
X(EMR_ARCTO),
X(EMR_POLYDRAW),
X(EMR_SETARCDIRECTION),
X(EMR_SETMITERLIMIT),
X(EMR_BEGINPATH),
X(EMR_ENDPATH),
X(EMR_CLOSEFIGURE),
X(EMR_FILLPATH),
X(EMR_STROKEANDFILLPATH),
X(EMR_STROKEPATH),
X(EMR_FLATTENPATH),
X(EMR_WIDENPATH),
X(EMR_SELECTCLIPPATH),
X(EMR_ABORTPATH),
X(EMR_GDICOMMENT),
X(EMR_FILLRGN),
X(EMR_FRAMERGN),
X(EMR_INVERTRGN),
X(EMR_PAINTRGN),
X(EMR_EXTSELECTCLIPRGN),
X(EMR_BITBLT),
X(EMR_STRETCHBLT),
X(EMR_MASKBLT),
X(EMR_PLGBLT),
X(EMR_SETDIBITSTODEVICE),
X(EMR_STRETCHDIBITS),
X(EMR_EXTCREATEFONTINDIRECTW),
X(EMR_EXTTEXTOUTA),
X(EMR_EXTTEXTOUTW),
X(EMR_POLYBEZIER16),
X(EMR_POLYGON16),
X(EMR_POLYLINE16),
X(EMR_POLYBEZIERTO16),
X(EMR_POLYLINETO16),
X(EMR_POLYPOLYLINE16),
X(EMR_POLYPOLYGON16),
X(EMR_POLYDRAW16),
X(EMR_CREATEMONOBRUSH),
X(EMR_CREATEDIBPATTERNBRUSHPT),
X(EMR_EXTCREATEPEN),
X(EMR_POLYTEXTOUTA),
X(EMR_POLYTEXTOUTW),
X(EMR_SETICMMODE),
X(EMR_CREATECOLORSPACE),
X(EMR_SETCOLORSPACE),
X(EMR_DELETECOLORSPACE),
X(EMR_GLSRECORD),
X(EMR_GLSBOUNDEDRECORD),
X(EMR_PIXELFORMAT),
X(EMR_DRAWESCAPE),
X(EMR_EXTESCAPE),
X(EMR_STARTDOC),
X(EMR_SMALLTEXTOUT),
X(EMR_FORCEUFIMAPPING),
X(EMR_NAMEDESCAPE),
X(EMR_COLORCORRECTPALETTE),
X(EMR_SETICMPROFILEA),
X(EMR_SETICMPROFILEW),
X(EMR_ALPHABLEND),
X(EMR_SETLAYOUT),
X(EMR_TRANSPARENTBLT),
X(EMR_RESERVED_117),
X(EMR_GRADIENTFILL),
X(EMR_SETLINKEDUFI),
X(EMR_SETTEXTJUSTIFICATION),
X(EMR_COLORMATCHTOTARGETW),
X(EMR_CREATECOLORSPACEW)
#undef X
};

/****************************************************************************
 *         get_emr_name
 */
static const char *get_emr_name(DWORD type)
{
    unsigned int i;
    for(i = 0; i < sizeof(emr_names) / sizeof(emr_names[0]); i++)
        if(type == emr_names[i].type) return emr_names[i].name;
    TRACE("Unknown record type %d\n", type);
   return NULL;
}

/***********************************************************************
 *          emr_dib_in_record
 *
 * Returns whether the BITMAPINFO (offBmi, cbBmi) and the bits (offBits, cbBits) a record
 * carries lie inside the record, and the header with its colour table inside cbBmi.
 * The offsets come from the metafile, which may be anything: without this a record makes
 * the player read before or behind its buffer. An absent block (offset and size 0) is
 * accepted, the callers handle it.
 */
static BOOL emr_dib_in_record_usage( const ENHMETARECORD *mr, DWORD offBmi, DWORD cbBmi,
                                     DWORD offBits, DWORD cbBits, DWORD usage )
{
    /* a usage that does not exist is checked for the largest table */
    const DWORD cbColor = (usage > DIB_PAL_MONO) ? sizeof(RGBQUAD) : get_dib_color_size( usage );
    const BITMAPINFOHEADER *bih;
    ULONGLONG cbInfo, colors;
    DWORD bpp;

    if (!offBmi && !cbBmi && !offBits && !cbBits) return TRUE;

    if ((ULONGLONG)offBmi + cbBmi > mr->nSize || (ULONGLONG)offBits + cbBits > mr->nSize)
        return FALSE;
    if (cbBmi < sizeof(BITMAPCOREHEADER) || offBmi < sizeof(EMR))
        return FALSE;

    bih = (const BITMAPINFOHEADER *)((const BYTE *)mr + offBmi);
    if (bih->biSize == sizeof(BITMAPCOREHEADER))
    {
        bpp = ((const BITMAPCOREHEADER *)bih)->bcBitCount;
        colors = (bpp <= 8) ? (1u << bpp) : 0;
        cbInfo = sizeof(BITMAPCOREHEADER) + colors * sizeof(RGBTRIPLE);
    }
    else if (bih->biSize >= sizeof(BITMAPINFOHEADER) && bih->biSize <= cbBmi)
    {
        bpp = bih->biBitCount;
        colors = bih->biClrUsed;
        if (colors > 256) colors = 256;
        if (!colors && bpp <= 8) colors = 1u << bpp;
        cbInfo = (ULONGLONG)bih->biSize + colors * cbColor;
        if (bih->biCompression == BI_BITFIELDS && bih->biSize < sizeof(BITMAPV4HEADER))
            cbInfo += 3 * sizeof(DWORD);
        /* More than 8 bits: win32k takes all the colors that are counted, up to this size */
        if (bpp > 8 && bih->biClrUsed > 256 && usage != DIB_PAL_MONO)
            cbInfo = min((ULONGLONG)bih->biSize + (ULONGLONG)bih->biClrUsed * sizeof(RGBQUAD),
                         sizeof(BITMAPV5HEADER) + 256 * sizeof(RGBQUAD));
    }
    else
        return FALSE;

    if (cbInfo > cbBmi && (ULONGLONG)offBmi + cbInfo > mr->nSize)
        return FALSE;

    return TRUE;
}

/* DIB_PAL_COLORS tables are smaller, so the RGB size is an upper bound */
static BOOL emr_dib_in_record( const ENHMETARECORD *mr, DWORD offBmi, DWORD cbBmi,
                               DWORD offBits, DWORD cbBits )
{
    return emr_dib_in_record_usage( mr, offBmi, cbBmi, offBits, cbBits, DIB_RGB_COLORS );
}

/* Size of a BITMAPINFO with its colour table (RGB entries or WORD indices), in 64 bits */
static ULONGLONG emr_dib_info_size( const BITMAPINFO *info, DWORD usage )
{
    const BITMAPINFOHEADER *bih = &info->bmiHeader;
    ULONGLONG colors;

    if (bih->biSize == sizeof(BITMAPCOREHEADER))
    {
        DWORD bpp = ((const BITMAPCOREHEADER *)bih)->bcBitCount;
        colors = (bpp <= 8) ? (1u << bpp) : 0;
        return sizeof(BITMAPCOREHEADER) + colors * ((usage == DIB_RGB_COLORS) ? sizeof(RGBTRIPLE) : sizeof(WORD));
    }
    colors = bih->biClrUsed;
    if (colors > 256) colors = 256;
    if (!colors && bih->biBitCount <= 8) colors = 1u << bih->biBitCount;
    return (ULONGLONG)max(bih->biSize, sizeof(BITMAPINFOHEADER) +
                          (bih->biCompression == BI_BITFIELDS ? 3 * sizeof(DWORD) : 0)) +
           colors * get_dib_color_size( usage );
}

/***********************************************************************
 *          emr_dib_sizeimage_fits
 *
 * StretchDIBits and SetDIBitsToDevice on a metafile DC (playing into another metafile) copy
 * biSizeImage bytes of bits into the new record: when the header of a played record gives that
 * size, it must not be more than the record carries (cbBits, already checked to be inside it).
 */
static BOOL emr_dib_sizeimage_fits( const ENHMETARECORD *mr, DWORD offBmi, DWORD cbBits )
{
    const BITMAPINFOHEADER *bih = (const BITMAPINFOHEADER *)((const BYTE *)mr + offBmi);
    if (bih->biSize == sizeof(BITMAPCOREHEADER)) return TRUE;
    return bih->biSizeImage <= cbBits;
}

/* Number of lines of a DIB */
static DWORD emr_dib_height( const BITMAPINFO *info )
{
    if (info->bmiHeader.biSize == sizeof(BITMAPCOREHEADER))
        return ((const BITMAPCOREHEADER *)info)->bcHeight;
    return info->bmiHeader.biHeight < 0 ? 0u - (DWORD)info->bmiHeader.biHeight : (DWORD)info->bmiHeader.biHeight;
}

/***********************************************************************
 *          emr_dib_bits_fit
 *
 * Returns whether cbBits bytes hold that many lines of the image the header describes. The functions that
 * take a DIB get no size and read as many bytes, so a record must have them.
 */
static BOOL emr_dib_bits_fit( const BITMAPINFO *info, DWORD lines, DWORD cbBits )
{
    ULONGLONG width, bpp, planes, cbLine;
    DWORD compr = BI_RGB;

    if (info->bmiHeader.biSize == sizeof(BITMAPCOREHEADER))
    {
        const BITMAPCOREHEADER *core = (const BITMAPCOREHEADER *)info;
        width = core->bcWidth; bpp = core->bcBitCount; planes = core->bcPlanes;
    }
    else
    {
        if (info->bmiHeader.biWidth < 0) return FALSE;
        width = info->bmiHeader.biWidth;
        bpp = info->bmiHeader.biBitCount; planes = info->bmiHeader.biPlanes;
        compr = info->bmiHeader.biCompression;
    }
    if (compr != BI_RGB && compr != BI_BITFIELDS)
        return info->bmiHeader.biSizeImage <= cbBits;
    cbLine = ((width * planes * bpp + 31) & ~31ULL) >> 3;
    return !lines || cbLine <= cbBits / lines;
}

/***********************************************************************
 *          emr_bitmap_bits_fit
 *
 * Returns whether cbBits bytes hold the lines that CreateBitmap reads for the image the header describes: a pixel gets
 * the next number of bits that a bitmap can have, and a line is a multiple of 16 bits.
 */
static BOOL emr_bitmap_bits_fit( const BITMAPINFO *info, DWORD cbBits )
{
    static const BYTE formats[] = { 1, 4, 8, 16, 24, 32 };
    const DWORD height = emr_dib_height( info ), count = (DWORD)info->bmiHeader.biPlanes * info->bmiHeader.biBitCount;
    ULONGLONG cbLine;
    UINT i = 0;

    if (info->bmiHeader.biWidth < 0) return FALSE;
    while (i < ARRAYSIZE(formats) && formats[i] < count) i++;
    if (i == ARRAYSIZE(formats)) return FALSE;
    cbLine = (((ULONGLONG)info->bmiHeader.biWidth * formats[i] + 15) & ~15ULL) >> 3;
    return !height || cbLine <= cbBits / height;
}

/***********************************************************************
 *          emr_dib_image_in_record
 *
 * Returns whether the whole image of a DIB lies between offBits and the end of the record. The header and
 * offBits have been checked by emr_dib_in_record.
 */
static BOOL emr_dib_image_in_record( const ENHMETARECORD *mr, DWORD offBmi, DWORD offBits )
{
    const BITMAPINFO *info = (const BITMAPINFO *)((const BYTE *)mr + offBmi);

    return emr_dib_bits_fit( info, emr_dib_height( info ), mr->nSize - offBits );
}

/***********************************************************************
 *          emr_blt_dib_valid
 *
 * Returns whether the source or the mask of a MaskBlt or PlgBlt record is inside the record, or absent.
 */
static BOOL emr_blt_dib_valid( const ENHMETARECORD *mr, DWORD offBmi, DWORD cbBmi, DWORD offBits, DWORD cbBits )
{
    return emr_dib_in_record( mr, offBmi, cbBmi, offBits, cbBits ) &&
           (!offBmi || emr_dib_image_in_record( mr, offBmi, offBits ));
}

/***********************************************************************
 *          emr_fixed_size
 *
 * Returns how many bytes a record needs at least, so that the player can look at its fields. The records that
 * have a check of their own (objects, regions, escapes and gradients) are not named here.
 */
static DWORD emr_fixed_size( DWORD type )
{
    switch (type)
    {
    case EMR_GDICOMMENT:            return FIELD_OFFSET(EMRGDICOMMENT, Data);
    case EMR_SETMAPMODE:            return sizeof(EMRSETMAPMODE);
    case EMR_SETBKMODE:             return sizeof(EMRSETBKMODE);
    case EMR_SETBKCOLOR:            return sizeof(EMRSETBKCOLOR);
    case EMR_SETPOLYFILLMODE:       return sizeof(EMRSETPOLYFILLMODE);
    case EMR_SETROP2:               return sizeof(EMRSETROP2);
    case EMR_SETSTRETCHBLTMODE:     return sizeof(EMRSETSTRETCHBLTMODE);
    case EMR_SETTEXTALIGN:          return sizeof(EMRSETTEXTALIGN);
    case EMR_SETTEXTCOLOR:          return sizeof(EMRSETTEXTCOLOR);
    case EMR_RESTOREDC:             return sizeof(EMRRESTOREDC);
    case EMR_INTERSECTCLIPRECT:     return sizeof(EMRINTERSECTCLIPRECT);
    case EMR_EXCLUDECLIPRECT:       return sizeof(EMREXCLUDECLIPRECT);
    case EMR_OFFSETCLIPRGN:         return sizeof(EMROFFSETCLIPRGN);
    case EMR_SETWINDOWORGEX:        return sizeof(EMRSETWINDOWORGEX);
    case EMR_SETWINDOWEXTEX:        return sizeof(EMRSETWINDOWEXTEX);
    case EMR_SETVIEWPORTORGEX:      return sizeof(EMRSETVIEWPORTORGEX);
    case EMR_SETVIEWPORTEXTEX:      return sizeof(EMRSETVIEWPORTEXTEX);
    case EMR_SCALEVIEWPORTEXTEX:    return sizeof(EMRSCALEVIEWPORTEXTEX);
    case EMR_SCALEWINDOWEXTEX:      return sizeof(EMRSCALEWINDOWEXTEX);
    case EMR_SETWORLDTRANSFORM:     return sizeof(EMRSETWORLDTRANSFORM);
    case EMR_MODIFYWORLDTRANSFORM:  return sizeof(EMRMODIFYWORLDTRANSFORM);
    case EMR_SETBRUSHORGEX:         return sizeof(EMRSETBRUSHORGEX);
    case EMR_SETPIXELV:             return sizeof(EMRSETPIXELV);
    case EMR_SETMAPPERFLAGS:        return sizeof(EMRSETMAPPERFLAGS);
    case EMR_SETCOLORADJUSTMENT:    return sizeof(EMRSETCOLORADJUSTMENT);
    case EMR_SETARCDIRECTION:       return sizeof(EMRSETARCDIRECTION);
    case EMR_SETMITERLIMIT:         return sizeof(EMRSETMITERLIMIT);
    case EMR_SELECTCLIPPATH:        return sizeof(EMRSELECTCLIPPATH);
    case EMR_SETICMMODE:            return sizeof(EMRSETICMMODE);
    case EMR_SETLAYOUT:             return sizeof(EMRSETLAYOUT);
    case EMR_SETTEXTJUSTIFICATION:  return sizeof(EMRSETTEXTJUSTIFICATION);
    case EMR_PIXELFORMAT:           return sizeof(EMRPIXELFORMAT);
    case EMR_MOVETOEX:              return sizeof(EMRMOVETOEX);
    case EMR_LINETO:                return sizeof(EMRLINETO);
    case EMR_RECTANGLE:             return sizeof(EMRRECTANGLE);
    case EMR_ELLIPSE:               return sizeof(EMRELLIPSE);
    case EMR_ROUNDRECT:             return sizeof(EMRROUNDRECT);
    case EMR_ANGLEARC:              return sizeof(EMRANGLEARC);
    case EMR_ARC:
    case EMR_ARCTO:
    case EMR_CHORD:
    case EMR_PIE:                   return sizeof(EMRARC);
    case EMR_EXTFLOODFILL:          return sizeof(EMREXTFLOODFILL);
    case EMR_POLYBEZIER:
    case EMR_POLYGON:
    case EMR_POLYLINE:
    case EMR_POLYBEZIERTO:
    case EMR_POLYLINETO:            return FIELD_OFFSET(EMRPOLYLINE, aptl);
    case EMR_POLYBEZIER16:
    case EMR_POLYGON16:
    case EMR_POLYLINE16:
    case EMR_POLYBEZIERTO16:
    case EMR_POLYLINETO16:          return FIELD_OFFSET(EMRPOLYLINE16, apts);
    case EMR_POLYDRAW:              return FIELD_OFFSET(EMRPOLYDRAW, aptl);
    case EMR_POLYDRAW16:            return FIELD_OFFSET(EMRPOLYDRAW16, apts);
    case EMR_POLYPOLYLINE:
    case EMR_POLYPOLYGON:           return FIELD_OFFSET(EMRPOLYPOLYLINE, aPolyCounts);
    case EMR_POLYPOLYLINE16:
    case EMR_POLYPOLYGON16:         return FIELD_OFFSET(EMRPOLYPOLYLINE16, aPolyCounts);
    case EMR_EXTTEXTOUTA:           return sizeof(EMREXTTEXTOUTA);
    case EMR_EXTTEXTOUTW:           return sizeof(EMREXTTEXTOUTW);
    case EMR_POLYTEXTOUTA:          return FIELD_OFFSET(EMRPOLYTEXTOUTA, aemrtext);
    case EMR_POLYTEXTOUTW:          return FIELD_OFFSET(EMRPOLYTEXTOUTW, aemrtext);
    case EMR_BITBLT:                return sizeof(EMRBITBLT);
    case EMR_STRETCHBLT:            return sizeof(EMRSTRETCHBLT);
    case EMR_ALPHABLEND:            return sizeof(EMRALPHABLEND);
    case EMR_MASKBLT:               return sizeof(EMRMASKBLT);
    case EMR_PLGBLT:                return sizeof(EMRPLGBLT);
    case EMR_STRETCHDIBITS:         return sizeof(EMRSTRETCHDIBITS);
    case EMR_SETDIBITSTODEVICE:     return sizeof(EMRSETDIBITSTODEVICE);
    default:                        return sizeof(EMR);
    }
}

/***********************************************************************
 *          emr_array_fits
 *
 * Returns whether count entries of size bytes at the given offset lie inside the record.
 */
static BOOL emr_array_fits( const ENHMETARECORD *mr, SIZE_T offset, DWORD count, SIZE_T size )
{
    if (offset <= mr->nSize && count <= (mr->nSize - offset) / size) return TRUE;
    ERR("%s record of %u bytes does not hold %u entries\n", get_emr_name(mr->iType), mr->nSize, count);
    return FALSE;
}

/***********************************************************************
 *          emr_points16
 *
 * Returns a copy of the 16-bit points at the given offset of a record, which the caller frees.
 * Returns NULL if they are not inside the record.
 */
static POINT *emr_points16( const ENHMETARECORD *mr, SIZE_T offset, DWORD count )
{
    const POINTS *src = (const POINTS *)((const BYTE *)mr + offset);
    const ULONGLONG size = (ULONGLONG)count * sizeof(POINT);
    POINT *pts;
    DWORD i;

    if (!emr_array_fits( mr, offset, count, sizeof(POINTS) ) || (SIZE_T)size != size) return NULL;
    if (!(pts = HeapAlloc( GetProcessHeap(), 0, (SIZE_T)size ))) return NULL;
    for (i = 0; i < count; i++)
    {
        pts[i].x = src[i].x;
        pts[i].y = src[i].y;
    }
    return pts;
}

/***********************************************************************
 *          emr_poly_counts_fit
 *
 * Returns whether the polygons or polylines of a record have together no more than the given number of points.
 */
static BOOL emr_poly_counts_fit( const ENHMETARECORD *mr, const DWORD *counts, DWORD polys, DWORD points )
{
    DWORD i;

    for (i = 0; i < polys && counts[i] <= points; i++)
        points -= counts[i];
    if (i == polys) return TRUE;
    ERR("%s record counts more points than it has\n", get_emr_name(mr->iType));
    return FALSE;
}

/***********************************************************************
 *          emr_text_fits
 *
 * Returns whether the characters of a text and their distances lie inside the record. A text without
 * characters (a filled rectangle) has neither.
 */
static BOOL emr_text_fits( const ENHMETARECORD *mr, const EMRTEXT *text, BOOL unicode, BOOL has_dx )
{
    /* Glyph indices are always 16 bits, and with ETO_PDY each character has two distances */
    const SIZE_T char_size = unicode || (text->fOptions & ETO_GLYPH_INDEX) ? sizeof(WCHAR) : sizeof(CHAR);
    const SIZE_T dx_size = (text->fOptions & ETO_PDY) ? 2 * sizeof(INT) : sizeof(INT);

    if (!text->nChars) return TRUE;
    return emr_array_fits( mr, text->offString, text->nChars, char_size ) &&
           (!has_dx || emr_array_fits( mr, text->offDx, text->nChars, dx_size ));
}

/***********************************************************************
 *          emr_object_slot
 *
 * Returns the place in the handle table for the object index at the given offset of a record.
 * Returns NULL if the record is shorter than size bytes or if the index is outside the table.
 * Index 0 is the metafile itself, no record may name it.
 */
static HGDIOBJ *emr_object_slot( HANDLETABLE *table, UINT handles, const ENHMETARECORD *mr,
                                 SIZE_T offset, SIZE_T size )
{
    DWORD index;

    if (mr->nSize < size)
    {
        ERR("%s record has only %u bytes\n", get_emr_name(mr->iType), mr->nSize);
        return NULL;
    }
    index = *(const DWORD *)((const BYTE *)mr + offset);
    if (!index || index >= handles)
    {
        ERR("%s record names object %u of %u\n", get_emr_name(mr->iType), index, handles);
        return NULL;
    }
    return &table->objectHandle[index];
}

/***********************************************************************
 *          emr_brush_style_valid
 *
 * Returns whether a brush of this style is complete with the numbers of a LOGBRUSH32. In a LOGBRUSH of a pattern
 * style lbHatch is a handle or a pointer of the program that made it, which means nothing to the one that plays it.
 */
static BOOL emr_brush_style_valid( const ENHMETARECORD *mr, UINT style )
{
    if (style == BS_SOLID || style == BS_NULL || style == BS_HATCHED) return TRUE;
    ERR("%s record has a brush of style %u\n", get_emr_name(mr->iType), style);
    return FALSE;
}

/***********************************************************************
 *          emr_escape_valid
 *
 * Returns whether an escape record holds the data it counts and, if driver is not NULL, the whole name of a driver
 * behind them, which is returned.
 */
static BOOL emr_escape_valid( const ENHMETARECORD *mr, const WCHAR **driver )
{
    const EMRESCAPE *esc = (const EMRESCAPE *)mr;
    const SIZE_T fixed = FIELD_OFFSET(EMRESCAPE, Data);
    const WCHAR *name;
    SIZE_T space, i;

    if (mr->nSize >= fixed)
    {
        space = mr->nSize - fixed;
        if (esc->cjIn >= 0 && (DWORD)esc->cjIn <= space)
        {
            if (!driver) return TRUE;
            i = ((SIZE_T)esc->cjIn + 3) & ~(SIZE_T)3;
            *driver = name = (const WCHAR *)&esc->Data[i];
            for (; i + sizeof(WCHAR) <= space; i += sizeof(WCHAR))
                if (!*name++) return TRUE;
        }
    }
    ERR("%s record of %u bytes does not hold its data\n", get_emr_name(mr->iType), mr->nSize);
    return FALSE;
}

/***********************************************************************
 *          emr_gradient_valid
 *
 * Returns whether a gradient record holds the vertices and the rectangles or triangles it counts, and whether these
 * name only vertices of the record.
 */
static BOOL emr_gradient_valid( const EMRGRADIENTFILL *grad )
{
    const SIZE_T fixed = FIELD_OFFSET(EMRGRADIENTFILL, Ver);
    const ULONG *mesh;
    SIZE_T space, i;
    DWORD corners;

    if (grad->emr.nSize >= fixed)
    {
        corners = grad->ulMode == GRADIENT_FILL_TRIANGLE ? 3 : 2;
        space = grad->emr.nSize - fixed;
        if (grad->nVer <= space / sizeof(TRIVERTEX))
        {
            space -= grad->nVer * sizeof(TRIVERTEX);
            if (grad->nTri <= space / (corners * sizeof(ULONG)))
            {
                mesh = (const ULONG *)(grad->Ver + grad->nVer);
                for (i = 0; i < (SIZE_T)grad->nTri * corners; i++)
                    if (mesh[i] >= grad->nVer) break;
                if (i == (SIZE_T)grad->nTri * corners) return TRUE;
            }
        }
    }
    ERR("EMR_GRADIENTFILL record of %u bytes does not hold its vertices\n", grad->emr.nSize);
    return FALSE;
}

/***********************************************************************
 *          emr_region_data
 *
 * Returns the region at the given offset of a record. cbRgnData is the size field of the record, NULL if the
 * region may have all that is behind the offset.
 * Returns NULL if a region of that size is not inside the record, or if it does not hold its header and all
 * the rectangles the header counts.
 */
static const RGNDATA *emr_region_data( const ENHMETARECORD *mr, SIZE_T offset, const DWORD *cbRgnData )
{
    const RGNDATA *data = (const RGNDATA *)((const BYTE *)mr + offset);
    SIZE_T space = mr->nSize > offset ? mr->nSize - offset : 0;
    SIZE_T size = space && cbRgnData ? *cbRgnData : space;

    if (size > space || size < sizeof(RGNDATAHEADER) ||
        data->rdh.nCount > (size - sizeof(RGNDATAHEADER)) / sizeof(RECT))
    {
        ERR("%s record of %u bytes does not hold its region\n", get_emr_name(mr->iType), mr->nSize);
        return NULL;
    }
    return data;
}

/***********************************************************************
 *          is_dib_monochrome
 *
 * Returns whether a DIB can be converted to a monochrome DDB.
 *
 * A DIB can be converted if its color table contains only black and
 * white. Black must be the first color in the color table.
 *
 * Note : If the first color in the color table is white followed by
 *        black, we can't convert it to a monochrome DDB with
 *        SetDIBits, because black and white would be inverted.
 */
static inline BOOL is_dib_monochrome( const BITMAPINFO* info )
{
    if (info->bmiHeader.biBitCount != 1) return FALSE;

    if (info->bmiHeader.biSize == sizeof(BITMAPCOREHEADER))
    {
        const RGBTRIPLE *rgb = ((const BITMAPCOREINFO *) info)->bmciColors;

        /* Check if the first color is black */
        if ((rgb->rgbtRed == 0) && (rgb->rgbtGreen == 0) && (rgb->rgbtBlue == 0))
        {
            rgb++;
            /* Check if the second color is white */
            return ((rgb->rgbtRed == 0xff) && (rgb->rgbtGreen == 0xff)
                 && (rgb->rgbtBlue == 0xff));
        }
        else return FALSE;
    }
    else  /* assume BITMAPINFOHEADER */
    {
        const RGBQUAD *rgb = info->bmiColors;

        /* Check if the first color is black */
        if ((rgb->rgbRed == 0) && (rgb->rgbGreen == 0) &&
            (rgb->rgbBlue == 0) && (rgb->rgbReserved == 0))
        {
            rgb++;

            /* Check if the second color is white */
            return ((rgb->rgbRed == 0xff) && (rgb->rgbGreen == 0xff)
                 && (rgb->rgbBlue == 0xff) && (rgb->rgbReserved == 0));
        }
        else return FALSE;
    }
}

/****************************************************************************
 *          EMF_Create_HENHMETAFILE
 */
HENHMETAFILE EMF_Create_HENHMETAFILE(ENHMETAHEADER *emh, DWORD filesize, BOOL on_disk )
{
    HENHMETAFILE hmf;
    ENHMETAFILEOBJ *metaObj;

    /* The first version of the header ends here */
    if (filesize < FIELD_OFFSET(ENHMETAHEADER, cbPixelFormat))
    {
        SetLastError(ERROR_INVALID_DATA);
        return 0;
    }
    if (emh->iType != EMR_HEADER)
    {
        SetLastError(ERROR_INVALID_DATA);
        return 0;
    }
    if (emh->dSignature != ENHMETA_SIGNATURE ||
        (emh->nBytes & 3)) /* refuse to load unaligned EMF as Windows does */
    {
        WARN("Invalid emf header type 0x%08x sig 0x%08x.\n",
             emh->iType, emh->dSignature);
        return 0;
    }
    if (filesize < emh->nBytes)
    {
        WARN("File truncated (got %u bytes, header says %u)\n", emh->nBytes, filesize);
        return 0;
    }

    if (!(metaObj = HeapAlloc( GetProcessHeap(), 0, sizeof(*metaObj) ))) return 0;

    metaObj->emh = emh;
    metaObj->on_disk = on_disk;

    if (!(hmf = alloc_gdi_handle( metaObj, OBJ_ENHMETAFILE, NULL )))
        HeapFree( GetProcessHeap(), 0, metaObj );
    return hmf;
}

/****************************************************************************
 *          EMF_Delete_HENHMETAFILE
 */
static BOOL EMF_Delete_HENHMETAFILE( HENHMETAFILE hmf )
{
    ENHMETAFILEOBJ *metaObj;
    BOOL Ret = FALSE;

    EnterCriticalSection( &enhmetafile_cs );
    metaObj = free_gdi_handle( hmf );
    if(metaObj)
    {
        if(metaObj->on_disk)
            UnmapViewOfFile( metaObj->emh );
        else
            HeapFree( GetProcessHeap(), 0, metaObj->emh );
        HeapFree( GetProcessHeap(), 0, metaObj );
        Ret = TRUE;
    }
    LeaveCriticalSection( &enhmetafile_cs );
    return Ret;
}

/******************************************************************
 *         EMF_GetEnhMetaHeader
 *
 * Returns ptr to ENHMETAHEADER associated with HENHMETAFILE
 */
static ENHMETAHEADER *EMF_GetEnhMetaHeader( HENHMETAFILE hmf )
{
    ENHMETAHEADER *ret = NULL;
    ENHMETAFILEOBJ *metaObj;

    EnterCriticalSection( &enhmetafile_cs );
    metaObj = GDI_GetObjPtr( hmf, OBJ_ENHMETAFILE );
    TRACE("hmf %p -> enhmetaObj %p\n", hmf, metaObj);
    if (metaObj)
    {
        ret = metaObj->emh;
        GDI_ReleaseObj( hmf );
    }
    LeaveCriticalSection( &enhmetafile_cs );
    return ret;
}

/*****************************************************************************
 *         EMF_GetEnhMetaFile
 *
 */
static HENHMETAFILE EMF_GetEnhMetaFile( HANDLE hFile )
{
    ENHMETAHEADER *emh;
    HANDLE hMapping;
    HENHMETAFILE hemf;
    DWORD filesize;

    filesize = GetFileSize( hFile, NULL );

    hMapping = CreateFileMappingA( hFile, NULL, PAGE_READONLY, 0, 0, NULL );
    emh = MapViewOfFile( hMapping, FILE_MAP_READ, 0, 0, 0 );
    CloseHandle( hMapping );

    if (!emh) return 0;

    hemf = EMF_Create_HENHMETAFILE( emh, filesize, TRUE );
    if (!hemf)
        UnmapViewOfFile( emh );
    return hemf;
}


/*****************************************************************************
 *          GetEnhMetaFileA (GDI32.@)
 *
 *
 */
HENHMETAFILE WINAPI GetEnhMetaFileA(
	     LPCSTR lpszMetaFile  /* [in] filename of enhanced metafile */
    )
{
    HENHMETAFILE hmf;
    HANDLE hFile;

    hFile = CreateFileA(lpszMetaFile, GENERIC_READ, FILE_SHARE_READ, 0,
			OPEN_EXISTING, 0, 0);
    if (hFile == INVALID_HANDLE_VALUE) {
        WARN("could not open %s\n", lpszMetaFile);
	return 0;
    }
    hmf = EMF_GetEnhMetaFile( hFile );
    CloseHandle( hFile );
    return hmf;
}

/*****************************************************************************
 *          GetEnhMetaFileW  (GDI32.@)
 */
HENHMETAFILE WINAPI GetEnhMetaFileW(
             LPCWSTR lpszMetaFile)  /* [in] filename of enhanced metafile */
{
    HENHMETAFILE hmf;
    HANDLE hFile;

    hFile = CreateFileW(lpszMetaFile, GENERIC_READ, FILE_SHARE_READ, 0,
			OPEN_EXISTING, 0, 0);
    if (hFile == INVALID_HANDLE_VALUE) {
        WARN("could not open %s\n", debugstr_w(lpszMetaFile));
	return 0;
    }
    hmf = EMF_GetEnhMetaFile( hFile );
    CloseHandle( hFile );
    return hmf;
}

/*****************************************************************************
 *        GetEnhMetaFileHeader  (GDI32.@)
 *
 * Retrieves the record containing the header for the specified
 * enhanced-format metafile.
 *
 * RETURNS
 *  If buf is NULL, returns the size of buffer required.
 *  Otherwise, copy up to bufsize bytes of enhanced metafile header into
 *  buf.
 */
UINT WINAPI GetEnhMetaFileHeader(
       HENHMETAFILE hmf,   /* [in] enhanced metafile */
       UINT bufsize,       /* [in] size of buffer */
       LPENHMETAHEADER buf /* [out] buffer */
    )
{
    LPENHMETAHEADER emh;
    UINT size;

    emh = EMF_GetEnhMetaHeader(hmf);
    if(!emh) return FALSE;
    size = min(emh->nSize, emh->nBytes);
    if (!buf) return size;
    size = min(size, bufsize);
    memmove(buf, emh, size);
    return size;
}


/* Whether the metafile has a description and holds all of it */
static BOOL emh_has_description( const ENHMETAHEADER *emh )
{
    if (emh->nDescription == 0 || emh->offDescription == 0) return FALSE;
    return emh->offDescription <= emh->nBytes &&
           emh->nDescription <= (emh->nBytes - emh->offDescription) / sizeof(WCHAR);
}

/*****************************************************************************
 *          GetEnhMetaFileDescriptionA  (GDI32.@)
 *
 * See GetEnhMetaFileDescriptionW.
 */
UINT WINAPI GetEnhMetaFileDescriptionA(
       HENHMETAFILE hmf, /* [in] enhanced metafile */
       UINT size,        /* [in] size of buf */
       LPSTR buf         /* [out] buffer to receive description */
    )
{
     LPENHMETAHEADER emh = EMF_GetEnhMetaHeader(hmf);
     DWORD len;
     WCHAR *descrW;

     if(!emh) return FALSE;
     if(!emh_has_description( emh )) return 0;
     descrW = (WCHAR *) ((char *) emh + emh->offDescription);
     len = WideCharToMultiByte( CP_ACP, 0, descrW, emh->nDescription, NULL, 0, NULL, NULL );

     if (!buf || !size ) return len;

     len = min( size, len );
     WideCharToMultiByte( CP_ACP, 0, descrW, emh->nDescription, buf, len, NULL, NULL );
     return len;
}

/*****************************************************************************
 *          GetEnhMetaFileDescriptionW  (GDI32.@)
 *
 *  Copies the description string of an enhanced metafile into a buffer
 *  _buf_.
 *
 * RETURNS
 *  If _buf_ is NULL, returns size of _buf_ required. Otherwise, returns
 *  number of characters copied.
 */
UINT WINAPI GetEnhMetaFileDescriptionW(
       HENHMETAFILE hmf, /* [in] enhanced metafile */
       UINT size,        /* [in] size of buf */
       LPWSTR buf        /* [out] buffer to receive description */
    )
{
     LPENHMETAHEADER emh = EMF_GetEnhMetaHeader(hmf);

     if(!emh) return FALSE;
     if(!emh_has_description( emh )) return 0;
     if (!buf || !size ) return emh->nDescription;

     memmove(buf, (char *) emh + emh->offDescription, min(size,emh->nDescription)*sizeof(WCHAR));
     return min(size, emh->nDescription);
}

/****************************************************************************
 *    SetEnhMetaFileBits (GDI32.@)
 *
 *  Creates an enhanced metafile by copying _bufsize_ bytes from _buf_.
 */
HENHMETAFILE WINAPI SetEnhMetaFileBits(UINT bufsize, const BYTE *buf)
{
    ENHMETAHEADER *emh = HeapAlloc( GetProcessHeap(), 0, bufsize );
    HENHMETAFILE hmf;
    if (!emh) return 0;
    memmove(emh, buf, bufsize);
    hmf = EMF_Create_HENHMETAFILE( emh, bufsize, FALSE );
    if (!hmf)
        HeapFree( GetProcessHeap(), 0, emh );
    return hmf;
}

/*****************************************************************************
 *  GetEnhMetaFileBits (GDI32.@)
 *
 */
UINT WINAPI GetEnhMetaFileBits(
    HENHMETAFILE hmf,
    UINT bufsize,
    LPBYTE buf
)
{
    LPENHMETAHEADER emh = EMF_GetEnhMetaHeader( hmf );
    UINT size;

    if(!emh) return 0;

    size = emh->nBytes;
    if( buf == NULL ) return size;

    size = min( size, bufsize );
    memmove(buf, emh, size);
    return size;
}

typedef struct EMF_dc_state
{
    INT   mode;
    XFORM world_transform;
    INT   wndOrgX;
    INT   wndOrgY;
    INT   wndExtX;
    INT   wndExtY;
    INT   vportOrgX;
    INT   vportOrgY;
    INT   vportExtX;
    INT   vportExtY;
    struct EMF_dc_state *next;
} EMF_dc_state;

typedef struct enum_emh_data
{
    XFORM init_transform;
    EMF_dc_state state;
    INT save_level;
    EMF_dc_state *saved_state;
    INT dc_level;   /* level of the destination DC saved for the playback, 0 if none */
} enum_emh_data;

#define ENUM_GET_PRIVATE_DATA(ht) \
    ((enum_emh_data*)(((unsigned char*)(ht))-sizeof (enum_emh_data)))

#define WIDTH(rect) ( (rect).right - (rect).left )
#define HEIGHT(rect) ( (rect).bottom - (rect).top )

#define IS_WIN9X() (GetVersion()&0x80000000)

static void EMF_Update_MF_Xform(HDC hdc, const enum_emh_data *info)
{
    XFORM mapping_mode_trans, final_trans;
    double scaleX, scaleY;

    scaleX = (double)info->state.vportExtX / (double)info->state.wndExtX;
    scaleY = (double)info->state.vportExtY / (double)info->state.wndExtY;
    mapping_mode_trans.eM11 = scaleX;
    mapping_mode_trans.eM12 = 0.0;
    mapping_mode_trans.eM21 = 0.0;
    mapping_mode_trans.eM22 = scaleY;
    mapping_mode_trans.eDx  = (double)info->state.vportOrgX - scaleX * (double)info->state.wndOrgX;
    mapping_mode_trans.eDy  = (double)info->state.vportOrgY - scaleY * (double)info->state.wndOrgY;

    CombineTransform(&final_trans, &info->state.world_transform, &mapping_mode_trans);
    CombineTransform(&final_trans, &final_trans, &info->init_transform);

    if (!SetWorldTransform(hdc, &final_trans))
    {
        ERR("World transform failed!\n");
    }
}

static void EMF_RestoreDC( enum_emh_data *info, INT level )
{
    if (level > info->save_level || level < -info->save_level || level == 0) return;

    if (level < 0) level = info->save_level + level + 1;

    while (info->save_level >= level)
    {
        EMF_dc_state *state = info->saved_state;
        info->saved_state = state->next;
        state->next = NULL;
        if (--info->save_level < level)
            info->state = *state;
        HeapFree( GetProcessHeap(), 0, state );
    }
}

static void EMF_SaveDC( enum_emh_data *info )
{
    EMF_dc_state *state = HeapAlloc( GetProcessHeap(), 0, sizeof(*state));
    if (state)
    {
        *state = info->state;
        state->next = info->saved_state;
        info->saved_state = state;
        info->save_level++;
        TRACE("save_level %d\n", info->save_level);
    }
}

/* does a record restore more levels than the records before it have saved? */
static BOOL EMF_RestoresCallerLevels( const ENHMETAHEADER *emh )
{
    DWORD offset = 0;
    LONG saves = 0;

    while (offset + sizeof(EMR) <= emh->nBytes)
    {
        const ENHMETARECORD *emr = (const ENHMETARECORD *)((const char *)emh + offset);

        if (emr->nSize < sizeof(EMR) || emr->nSize > emh->nBytes - offset)
            break;

        if (emr->iType == EMR_SAVEDC)
        {
            saves++;
        }
        else if (emr->iType == EMR_RESTOREDC && emr->nSize >= sizeof(EMRRESTOREDC))
        {
            LONG relative = ((const EMRRESTOREDC *)emr)->iRelative;

            if (relative > 0 || relative < -saves)
                return TRUE;
            saves += relative;
        }
        offset += emr->nSize;
    }
    return FALSE;
}

static void EMF_SetMapMode(HDC hdc, enum_emh_data *info)
{
    INT horzSize = GetDeviceCaps( hdc, HORZSIZE );
    INT vertSize = GetDeviceCaps( hdc, VERTSIZE );
    INT horzRes  = GetDeviceCaps( hdc, HORZRES );
    INT vertRes  = GetDeviceCaps( hdc, VERTRES );

    TRACE("%d\n", info->state.mode);

    switch(info->state.mode)
    {
    case MM_TEXT:
        info->state.wndExtX   = 1;
        info->state.wndExtY   = 1;
        info->state.vportExtX = 1;
        info->state.vportExtY = 1;
        break;
    case MM_LOMETRIC:
    case MM_ISOTROPIC:
        info->state.wndExtX   = horzSize * 10;
        info->state.wndExtY   = vertSize * 10;
        info->state.vportExtX = horzRes;
        info->state.vportExtY = -vertRes;
        break;
    case MM_HIMETRIC:
        info->state.wndExtX   = horzSize * 100;
        info->state.wndExtY   = vertSize * 100;
        info->state.vportExtX = horzRes;
        info->state.vportExtY = -vertRes;
        break;
    case MM_LOENGLISH:
        info->state.wndExtX   = MulDiv(1000, horzSize, 254);
        info->state.wndExtY   = MulDiv(1000, vertSize, 254);
        info->state.vportExtX = horzRes;
        info->state.vportExtY = -vertRes;
        break;
    case MM_HIENGLISH:
        info->state.wndExtX   = MulDiv(10000, horzSize, 254);
        info->state.wndExtY   = MulDiv(10000, vertSize, 254);
        info->state.vportExtX = horzRes;
        info->state.vportExtY = -vertRes;
        break;
    case MM_TWIPS:
        info->state.wndExtX   = MulDiv(14400, horzSize, 254);
        info->state.wndExtY   = MulDiv(14400, vertSize, 254);
        info->state.vportExtX = horzRes;
        info->state.vportExtY = -vertRes;
        break;
    case MM_ANISOTROPIC:
        break;
    default:
        return;
    }
}

/***********************************************************************
 *           EMF_FixIsotropic
 *
 * Fix viewport extensions for isotropic mode.
 */

static void EMF_FixIsotropic(HDC hdc, enum_emh_data *info)
{
    double xdim = fabs((double)info->state.vportExtX * GetDeviceCaps( hdc, HORZSIZE ) /
                  (GetDeviceCaps( hdc, HORZRES ) * info->state.wndExtX));
    double ydim = fabs((double)info->state.vportExtY * GetDeviceCaps( hdc, VERTSIZE ) /
                  (GetDeviceCaps( hdc, VERTRES ) * info->state.wndExtY));

    if (xdim > ydim)
    {
        INT mincx = (info->state.vportExtX >= 0) ? 1 : -1;
        info->state.vportExtX = floor(info->state.vportExtX * ydim / xdim + 0.5);
        if (!info->state.vportExtX) info->state.vportExtX = mincx;
    }
    else
    {
        INT mincy = (info->state.vportExtY >= 0) ? 1 : -1;
        info->state.vportExtY = floor(info->state.vportExtY * xdim / ydim + 0.5);
        if (!info->state.vportExtY) info->state.vportExtY = mincy;
    }
}

/*****************************************************************************
 *       emr_produces_output
 *
 * Returns TRUE if the record type writes something to the dc.  Used by
 * PlayEnhMetaFileRecord to determine whether it needs to update the
 * dc's xform when in win9x mode.
 *
 * FIXME: need to test which records should be here.
 */
static BOOL emr_produces_output(int type)
{
    switch(type) {
    case EMR_POLYBEZIER:
    case EMR_POLYGON:
    case EMR_POLYLINE:
    case EMR_POLYBEZIERTO:
    case EMR_POLYLINETO:
    case EMR_POLYPOLYLINE:
    case EMR_POLYPOLYGON:
    case EMR_SETPIXELV:
    case EMR_MOVETOEX:
    case EMR_EXCLUDECLIPRECT:
    case EMR_INTERSECTCLIPRECT:
    case EMR_SELECTOBJECT:
    case EMR_ANGLEARC:
    case EMR_ELLIPSE:
    case EMR_RECTANGLE:
    case EMR_ROUNDRECT:
    case EMR_ARC:
    case EMR_CHORD:
    case EMR_PIE:
    case EMR_EXTFLOODFILL:
    case EMR_LINETO:
    case EMR_ARCTO:
    case EMR_POLYDRAW:
    case EMR_GDICOMMENT:
    case EMR_FILLRGN:
    case EMR_FRAMERGN:
    case EMR_INVERTRGN:
    case EMR_PAINTRGN:
    case EMR_BITBLT:
    case EMR_STRETCHBLT:
    case EMR_MASKBLT:
    case EMR_PLGBLT:
    case EMR_SETDIBITSTODEVICE:
    case EMR_STRETCHDIBITS:
    case EMR_EXTTEXTOUTA:
    case EMR_EXTTEXTOUTW:
    case EMR_POLYBEZIER16:
    case EMR_POLYGON16:
    case EMR_POLYLINE16:
    case EMR_POLYBEZIERTO16:
    case EMR_POLYLINETO16:
    case EMR_POLYPOLYLINE16:
    case EMR_POLYPOLYGON16:
    case EMR_POLYDRAW16:
    case EMR_POLYTEXTOUTA:
    case EMR_POLYTEXTOUTW:
    case EMR_SMALLTEXTOUT:
    case EMR_ALPHABLEND:
    case EMR_TRANSPARENTBLT:
        return TRUE;
    default:
        return FALSE;
    }
}


/*****************************************************************************
 *           PlayEnhMetaFileRecord  (GDI32.@)
 *
 *  Render a single enhanced metafile record in the device context hdc.
 *
 *  RETURNS
 *    TRUE (non zero) on success, FALSE on error.
 *  BUGS
 *    Many unimplemented records.
 *    No error handling on record play failures (ie checking return codes)
 *
 * NOTES
 *    WinNT actually updates the current world transform in this function
 *     whereas Win9x does not.
 */
BOOL WINAPI PlayEnhMetaFileRecord(
     HDC hdc,                   /* [in] device context in which to render EMF record */
     LPHANDLETABLE handletable, /* [in] array of handles to be used in rendering record */
     const ENHMETARECORD *mr,   /* [in] EMF record to render */
     UINT handles               /* [in] size of handle array */
     )
{
  int type;
  RECT tmprc;
  enum_emh_data *info = ENUM_GET_PRIVATE_DATA(handletable);

  TRACE("hdc = %p, handletable = %p, record = %p, numHandles = %d\n",
        hdc, handletable, mr, handles);
  if (!mr) return FALSE;

  type = mr->iType;

  TRACE("record %s\n", get_emr_name(type));

  /* A record that does not hold its fields is skipped, like one that does not hold its data */
  if (mr->nSize < emr_fixed_size(type))
  {
      ERR("%s record has only %u bytes\n", get_emr_name(type), mr->nSize);
      return TRUE;
  }

  switch(type)
    {
    case EMR_HEADER:
      break;
    case EMR_EOF:
      break;
    case EMR_GDICOMMENT:
      {
        const EMRGDICOMMENT *lpGdiComment = (const EMRGDICOMMENT *)mr;
        /* In an enhanced metafile, there can be both public and private GDI comments */
        if (!emr_array_fits( mr, FIELD_OFFSET(EMRGDICOMMENT, Data), lpGdiComment->cbData, 1 )) break;
        GdiComment( hdc, lpGdiComment->cbData, lpGdiComment->Data );
        break;
      }
    case EMR_SETMAPMODE:
      {
        const EMRSETMAPMODE *pSetMapMode = (const EMRSETMAPMODE *)mr;

        if (info->state.mode == pSetMapMode->iMode &&
            (info->state.mode == MM_ISOTROPIC || info->state.mode == MM_ANISOTROPIC))
            break;
        info->state.mode = pSetMapMode->iMode;
        EMF_SetMapMode(hdc, info);

        if (!IS_WIN9X())
            EMF_Update_MF_Xform(hdc, info);

	break;
      }
    case EMR_SETBKMODE:
      {
        const EMRSETBKMODE *pSetBkMode = (const EMRSETBKMODE *)mr;
	SetBkMode(hdc, pSetBkMode->iMode);
	break;
      }
    case EMR_SETBKCOLOR:
      {
        const EMRSETBKCOLOR *pSetBkColor = (const EMRSETBKCOLOR *)mr;
	SetBkColor(hdc, pSetBkColor->crColor);
	break;
      }
    case EMR_SETPOLYFILLMODE:
      {
        const EMRSETPOLYFILLMODE *pSetPolyFillMode = (const EMRSETPOLYFILLMODE *)mr;
	SetPolyFillMode(hdc, pSetPolyFillMode->iMode);
	break;
      }
    case EMR_SETROP2:
      {
        const EMRSETROP2 *pSetROP2 = (const EMRSETROP2 *)mr;
	SetROP2(hdc, pSetROP2->iMode);
	break;
      }
    case EMR_SETSTRETCHBLTMODE:
      {
	const EMRSETSTRETCHBLTMODE *pSetStretchBltMode = (const EMRSETSTRETCHBLTMODE *)mr;
	SetStretchBltMode(hdc, pSetStretchBltMode->iMode);
	break;
      }
    case EMR_SETTEXTALIGN:
      {
	const EMRSETTEXTALIGN *pSetTextAlign = (const EMRSETTEXTALIGN *)mr;
	SetTextAlign(hdc, pSetTextAlign->iMode);
	break;
      }
    case EMR_SETTEXTCOLOR:
      {
	const EMRSETTEXTCOLOR *pSetTextColor = (const EMRSETTEXTCOLOR *)mr;
	SetTextColor(hdc, pSetTextColor->crColor);
	break;
      }
    case EMR_SAVEDC:
      {
        if (SaveDC( hdc ))
            EMF_SaveDC( info );
	break;
      }
    case EMR_RESTOREDC:
      {
	const EMRRESTOREDC *pRestoreDC = (const EMRRESTOREDC *)mr;
        TRACE("EMR_RESTORE: %d\n", pRestoreDC->iRelative);
        if (RestoreDC( hdc, pRestoreDC->iRelative ))
            EMF_RestoreDC( info, pRestoreDC->iRelative );
	break;
      }
    case EMR_INTERSECTCLIPRECT:
      {
	const EMRINTERSECTCLIPRECT *pClipRect = (const EMRINTERSECTCLIPRECT *)mr;
        TRACE("EMR_INTERSECTCLIPRECT: rect %d,%d - %d, %d\n",
              pClipRect->rclClip.left, pClipRect->rclClip.top,
              pClipRect->rclClip.right, pClipRect->rclClip.bottom);
        IntersectClipRect(hdc, pClipRect->rclClip.left, pClipRect->rclClip.top,
                          pClipRect->rclClip.right, pClipRect->rclClip.bottom);
	break;
      }
    case EMR_SELECTOBJECT:
      {
	const EMRSELECTOBJECT *pSelectObject = (const EMRSELECTOBJECT *)mr;
	if( mr->nSize >= sizeof(*pSelectObject) && (pSelectObject->ihObject & 0x80000000) ) {
	  /* High order bit is set - it's a stock object
	   * Strip the high bit to get the index.
	   * See MSDN article Q142319
	   */
	  SelectObject( hdc, GetStockObject( pSelectObject->ihObject &
					     0x7fffffff ) );
	} else {
	  /* High order bit wasn't set - not a stock object
	   */
	  HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRSELECTOBJECT, ihObject),
	                                  sizeof(*pSelectObject));
	  if (slot) SelectObject( hdc, *slot );
	}
	break;
      }
    case EMR_DELETEOBJECT:
      {
	HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRDELETEOBJECT, ihObject),
	                                sizeof(EMRDELETEOBJECT));
	if (!slot) break;
	DeleteObject( *slot );
	*slot = 0;
	break;
      }
    case EMR_SETWINDOWORGEX:
      {
    	const EMRSETWINDOWORGEX *pSetWindowOrgEx = (const EMRSETWINDOWORGEX *)mr;

        info->state.wndOrgX = pSetWindowOrgEx->ptlOrigin.x;
        info->state.wndOrgY = pSetWindowOrgEx->ptlOrigin.y;

        TRACE("SetWindowOrgEx: %d,%d\n", info->state.wndOrgX, info->state.wndOrgY);

        if (!IS_WIN9X())
            EMF_Update_MF_Xform(hdc, info);

        break;
      }
    case EMR_SETWINDOWEXTEX:
      {
	const EMRSETWINDOWEXTEX *pSetWindowExtEx = (const EMRSETWINDOWEXTEX *)mr;
	
        if (info->state.mode != MM_ISOTROPIC && info->state.mode != MM_ANISOTROPIC)
	    break;
        info->state.wndExtX = pSetWindowExtEx->szlExtent.cx;
        info->state.wndExtY = pSetWindowExtEx->szlExtent.cy;
        if (info->state.mode == MM_ISOTROPIC)
            EMF_FixIsotropic(hdc, info);

        TRACE("SetWindowExtEx: %d,%d\n",info->state.wndExtX, info->state.wndExtY);

        if (!IS_WIN9X())
            EMF_Update_MF_Xform(hdc, info);

	break;
      }
    case EMR_SETVIEWPORTORGEX:
      {
	const EMRSETVIEWPORTORGEX *pSetViewportOrgEx = (const EMRSETVIEWPORTORGEX *)mr;

        info->state.vportOrgX = pSetViewportOrgEx->ptlOrigin.x;
        info->state.vportOrgY = pSetViewportOrgEx->ptlOrigin.y;
        TRACE("SetViewportOrgEx: %d,%d\n", info->state.vportOrgX, info->state.vportOrgY);

        if (!IS_WIN9X())
            EMF_Update_MF_Xform(hdc, info);

	break;
      }
    case EMR_SETVIEWPORTEXTEX:
      {
	const EMRSETVIEWPORTEXTEX *pSetViewportExtEx = (const EMRSETVIEWPORTEXTEX *)mr;

        if (info->state.mode != MM_ISOTROPIC && info->state.mode != MM_ANISOTROPIC)
	    break;
        info->state.vportExtX = pSetViewportExtEx->szlExtent.cx;
        info->state.vportExtY = pSetViewportExtEx->szlExtent.cy;
        if (info->state.mode == MM_ISOTROPIC)
            EMF_FixIsotropic(hdc, info);
        TRACE("SetViewportExtEx: %d,%d\n", info->state.vportExtX, info->state.vportExtY);

        if (!IS_WIN9X())
            EMF_Update_MF_Xform(hdc, info);

	break;
      }
    case EMR_CREATEPEN:
      {
	const EMRCREATEPEN *pCreatePen = (const EMRCREATEPEN *)mr;
	HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRCREATEPEN, ihPen),
	                                sizeof(*pCreatePen));
	if (slot) *slot = CreatePenIndirect(&pCreatePen->lopn);
	break;
      }
    case EMR_EXTCREATEPEN:
      {
	const EMF_EXTCREATEPEN *pPen = (const EMF_EXTCREATEPEN *)mr;
	const SIZE_T cbFixed = FIELD_OFFSET(EMF_EXTCREATEPEN, elpStyleEntry);
	HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMF_EXTCREATEPEN, ihPen), cbFixed);
	LOGBRUSH lb;

	if (!slot) break;
	if (pPen->elpNumEntries > (mr->nSize - cbFixed) / sizeof(DWORD))
	{
	  ERR("EMR_EXTCREATEPEN: %u style entries in a record of %u bytes\n", pPen->elpNumEntries, mr->nSize);
	  break;
	}
	if (pPen->offBmi || pPen->offBits)
	  FIXME("EMR_EXTCREATEPEN: Need to copy brush bitmap\n");
	if (!emr_brush_style_valid(mr, pPen->elpBrushStyle)) break;

	lb.lbStyle = pPen->elpBrushStyle;
	lb.lbColor = pPen->elpColor;
	lb.lbHatch = pPen->elpHatch;

	*slot = ExtCreatePen(pPen->elpPenStyle, pPen->elpWidth, &lb,
                       pPen->elpNumEntries, pPen->elpNumEntries ? pPen->elpStyleEntry : NULL);
	break;
      }
    case EMR_CREATEBRUSHINDIRECT:
      {
	const EMRCREATEBRUSHINDIRECT *pBrush = (const EMRCREATEBRUSHINDIRECT *)mr;
        HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRCREATEBRUSHINDIRECT, ihBrush),
                                        sizeof(*pBrush));
        LOGBRUSH brush;

        if (!slot || !emr_brush_style_valid(mr, pBrush->lb.lbStyle)) break;
        brush.lbStyle = pBrush->lb.lbStyle;
        brush.lbColor = pBrush->lb.lbColor;
        brush.lbHatch = pBrush->lb.lbHatch;
        *slot = CreateBrushIndirect(&brush);
	break;
      }
    case EMR_EXTCREATEFONTINDIRECTW:
      {
	const EMREXTCREATEFONTINDIRECTW *pFont = (const EMREXTCREATEFONTINDIRECTW *)mr;
	/* The record can be shorter than the structure: only the LOGFONTW is used */
	HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMREXTCREATEFONTINDIRECTW, ihFont),
	                                FIELD_OFFSET(EMREXTCREATEFONTINDIRECTW, elfw) + sizeof(LOGFONTW));
	if (slot) *slot = CreateFontIndirectW(&pFont->elfw.elfLogFont);
	break;
      }
    case EMR_MOVETOEX:
      {
	const EMRMOVETOEX *pMoveToEx = (const EMRMOVETOEX *)mr;
	MoveToEx(hdc, pMoveToEx->ptl.x, pMoveToEx->ptl.y, NULL);
	break;
      }
    case EMR_LINETO:
      {
	const EMRLINETO *pLineTo = (const EMRLINETO *)mr;
        LineTo(hdc, pLineTo->ptl.x, pLineTo->ptl.y);
	break;
      }
    case EMR_RECTANGLE:
      {
	const EMRRECTANGLE *pRect = (const EMRRECTANGLE *)mr;
	Rectangle(hdc, pRect->rclBox.left, pRect->rclBox.top,
		  pRect->rclBox.right, pRect->rclBox.bottom);
	break;
      }
    case EMR_ELLIPSE:
      {
	const EMRELLIPSE *pEllipse = (const EMRELLIPSE *)mr;
	Ellipse(hdc, pEllipse->rclBox.left, pEllipse->rclBox.top,
		pEllipse->rclBox.right, pEllipse->rclBox.bottom);
	break;
      }
    case EMR_POLYGON16:
      {
	const EMRPOLYGON16 *pPoly = (const EMRPOLYGON16 *)mr;
	/* Shouldn't use Polygon16 since pPoly->cpts is DWORD */
	POINT *pts = emr_points16( mr, FIELD_OFFSET(EMRPOLYGON16, apts), pPoly->cpts );
	if (!pts) break;
	Polygon(hdc, pts, pPoly->cpts);
	HeapFree( GetProcessHeap(), 0, pts );
	break;
      }
    case EMR_POLYLINE16:
      {
	const EMRPOLYLINE16 *pPoly = (const EMRPOLYLINE16 *)mr;
	/* Shouldn't use Polyline16 since pPoly->cpts is DWORD */
	POINT *pts = emr_points16( mr, FIELD_OFFSET(EMRPOLYLINE16, apts), pPoly->cpts );
	if (!pts) break;
	Polyline(hdc, pts, pPoly->cpts);
	HeapFree( GetProcessHeap(), 0, pts );
	break;
      }
    case EMR_POLYLINETO16:
      {
	const EMRPOLYLINETO16 *pPoly = (const EMRPOLYLINETO16 *)mr;
	/* Shouldn't use PolylineTo16 since pPoly->cpts is DWORD */
	POINT *pts = emr_points16( mr, FIELD_OFFSET(EMRPOLYLINETO16, apts), pPoly->cpts );
	if (!pts) break;
	PolylineTo(hdc, pts, pPoly->cpts);
	HeapFree( GetProcessHeap(), 0, pts );
	break;
      }
    case EMR_POLYBEZIER16:
      {
	const EMRPOLYBEZIER16 *pPoly = (const EMRPOLYBEZIER16 *)mr;
	/* Shouldn't use PolyBezier16 since pPoly->cpts is DWORD */
	POINT *pts = emr_points16( mr, FIELD_OFFSET(EMRPOLYBEZIER16, apts), pPoly->cpts );
	if (!pts) break;
	PolyBezier(hdc, pts, pPoly->cpts);
	HeapFree( GetProcessHeap(), 0, pts );
	break;
      }
    case EMR_POLYBEZIERTO16:
      {
	const EMRPOLYBEZIERTO16 *pPoly = (const EMRPOLYBEZIERTO16 *)mr;
	/* Shouldn't use PolyBezierTo16 since pPoly->cpts is DWORD */
	POINT *pts = emr_points16( mr, FIELD_OFFSET(EMRPOLYBEZIERTO16, apts), pPoly->cpts );
	if (!pts) break;
	PolyBezierTo(hdc, pts, pPoly->cpts);
	HeapFree( GetProcessHeap(), 0, pts );
	break;
      }
    case EMR_POLYPOLYGON16:
      {
        const EMRPOLYPOLYGON16 *pPolyPoly = (const EMRPOLYPOLYGON16 *)mr;
	/* NB POINTS array doesn't start at pPolyPoly->apts it's actually
	   pPolyPoly->aPolyCounts + pPolyPoly->nPolys */

        const SIZE_T offset = FIELD_OFFSET(EMRPOLYPOLYGON16, aPolyCounts);
        POINT *pt;

        if (!emr_array_fits( mr, offset, pPolyPoly->nPolys, sizeof(DWORD) ) ||
            !emr_poly_counts_fit( mr, pPolyPoly->aPolyCounts, pPolyPoly->nPolys, pPolyPoly->cpts )) break;
        pt = emr_points16( mr, offset + pPolyPoly->nPolys * sizeof(DWORD), pPolyPoly->cpts );
        if (!pt) break;
	PolyPolygon(hdc, pt, (const INT*)pPolyPoly->aPolyCounts, pPolyPoly->nPolys);
	HeapFree( GetProcessHeap(), 0, pt );
	break;
      }
    case EMR_POLYPOLYLINE16:
      {
        const EMRPOLYPOLYLINE16 *pPolyPoly = (const EMRPOLYPOLYLINE16 *)mr;
	/* NB POINTS array doesn't start at pPolyPoly->apts it's actually
	   pPolyPoly->aPolyCounts + pPolyPoly->nPolys */

        const SIZE_T offset = FIELD_OFFSET(EMRPOLYPOLYLINE16, aPolyCounts);
        POINT *pt;

        if (!emr_array_fits( mr, offset, pPolyPoly->nPolys, sizeof(DWORD) ) ||
            !emr_poly_counts_fit( mr, pPolyPoly->aPolyCounts, pPolyPoly->nPolys, pPolyPoly->cpts )) break;
        pt = emr_points16( mr, offset + pPolyPoly->nPolys * sizeof(DWORD), pPolyPoly->cpts );
        if (!pt) break;
	PolyPolyline(hdc, pt, pPolyPoly->aPolyCounts, pPolyPoly->nPolys);
	HeapFree( GetProcessHeap(), 0, pt );
	break;
      }

    case EMR_POLYDRAW16:
    {
        const EMRPOLYDRAW16 *pPolyDraw16 = (const EMRPOLYDRAW16 *)mr;
        POINT *pts;

        /* NB abTypes array doesn't start at pPolyDraw16->abTypes. It's actually
           pPolyDraw16->apts + pPolyDraw16->cpts. */
        const BYTE *types = (BYTE*)(pPolyDraw16->apts + pPolyDraw16->cpts);

        /* A point and its type */
        if (!emr_array_fits( mr, FIELD_OFFSET(EMRPOLYDRAW16, apts), pPolyDraw16->cpts, sizeof(POINTS) + 1 ))
            break;
        pts = emr_points16( mr, FIELD_OFFSET(EMRPOLYDRAW16, apts), pPolyDraw16->cpts );
        if (!pts)
            break;

        PolyDraw(hdc, pts, types, pPolyDraw16->cpts);
        HeapFree(GetProcessHeap(), 0, pts);
        break;
    }

    case EMR_STRETCHDIBITS:
      {
	const EMRSTRETCHDIBITS *pStretchDIBits = (const EMRSTRETCHDIBITS *)mr;

        if (!emr_dib_in_record_usage(mr, pStretchDIBits->offBmiSrc, pStretchDIBits->cbBmiSrc,
                                     pStretchDIBits->offBitsSrc, pStretchDIBits->cbBitsSrc,
                                     pStretchDIBits->iUsageSrc) ||
            !pStretchDIBits->offBmiSrc ||
            !emr_dib_sizeimage_fits(mr, pStretchDIBits->offBmiSrc, pStretchDIBits->cbBitsSrc) ||
            !emr_dib_image_in_record(mr, pStretchDIBits->offBmiSrc, pStretchDIBits->offBitsSrc))
        {
            ERR("Invalid EMR_STRETCHDIBITS record\n");
            break;
        }

	StretchDIBits(hdc,
		      pStretchDIBits->xDest,
		      pStretchDIBits->yDest,
		      pStretchDIBits->cxDest,
		      pStretchDIBits->cyDest,
		      pStretchDIBits->xSrc,
		      pStretchDIBits->ySrc,
		      pStretchDIBits->cxSrc,
		      pStretchDIBits->cySrc,
		      (const BYTE *)mr + pStretchDIBits->offBitsSrc,
		      (const BITMAPINFO *)((const BYTE *)mr + pStretchDIBits->offBmiSrc),
		      pStretchDIBits->iUsageSrc,
		      pStretchDIBits->dwRop);
	break;
      }

    case EMR_EXTTEXTOUTA:
    {
	const EMREXTTEXTOUTA *pExtTextOutA = (const EMREXTTEXTOUTA *)mr;
	RECT rc;
        const INT *dx = NULL;
        int old_mode;

        if (!emr_text_fits( mr, &pExtTextOutA->emrtext, FALSE, pExtTextOutA->emrtext.offDx != 0 )) break;

	rc.left = pExtTextOutA->emrtext.rcl.left;
	rc.top = pExtTextOutA->emrtext.rcl.top;
	rc.right = pExtTextOutA->emrtext.rcl.right;
	rc.bottom = pExtTextOutA->emrtext.rcl.bottom;
        TRACE("EMR_EXTTEXTOUTA: x,y = %d, %d. rect = %s. flags %08x\n",
              pExtTextOutA->emrtext.ptlReference.x, pExtTextOutA->emrtext.ptlReference.y,
              wine_dbgstr_rect(&rc), pExtTextOutA->emrtext.fOptions);

        old_mode = SetGraphicsMode(hdc, pExtTextOutA->iGraphicsMode);
        /* Reselect the font back into the dc so that the transformation
           gets updated. */
        SelectObject(hdc, GetCurrentObject(hdc, OBJ_FONT));

        /* Linux version of pstoedit produces EMFs with offDx set to 0.
         * These files can be enumerated and played under Win98 just
         * fine, but at least Win2k chokes on them.
         */
        if (pExtTextOutA->emrtext.offDx)
            dx = (const INT *)((const BYTE *)mr + pExtTextOutA->emrtext.offDx);

	ExtTextOutA(hdc, pExtTextOutA->emrtext.ptlReference.x, pExtTextOutA->emrtext.ptlReference.y,
	    pExtTextOutA->emrtext.fOptions, &rc,
	    (LPCSTR)((const BYTE *)mr + pExtTextOutA->emrtext.offString), pExtTextOutA->emrtext.nChars,
	    dx);

        SetGraphicsMode(hdc, old_mode);
	break;
    }

    case EMR_EXTTEXTOUTW:
    {
	const EMREXTTEXTOUTW *pExtTextOutW = (const EMREXTTEXTOUTW *)mr;
	RECT rc;
        const INT *dx = NULL;
        int old_mode;

        if (!emr_text_fits( mr, &pExtTextOutW->emrtext, TRUE, pExtTextOutW->emrtext.offDx != 0 )) break;

	rc.left = pExtTextOutW->emrtext.rcl.left;
	rc.top = pExtTextOutW->emrtext.rcl.top;
	rc.right = pExtTextOutW->emrtext.rcl.right;
	rc.bottom = pExtTextOutW->emrtext.rcl.bottom;
        TRACE("EMR_EXTTEXTOUTW: x,y = %d, %d.  rect = %s. flags %08x\n",
              pExtTextOutW->emrtext.ptlReference.x, pExtTextOutW->emrtext.ptlReference.y,
              wine_dbgstr_rect(&rc), pExtTextOutW->emrtext.fOptions);

        old_mode = SetGraphicsMode(hdc, pExtTextOutW->iGraphicsMode);
        /* Reselect the font back into the dc so that the transformation
           gets updated. */
        SelectObject(hdc, GetCurrentObject(hdc, OBJ_FONT));

        /* Linux version of pstoedit produces EMFs with offDx set to 0.
         * These files can be enumerated and played under Win98 just
         * fine, but at least Win2k chokes on them.
         */
        if (pExtTextOutW->emrtext.offDx)
            dx = (const INT *)((const BYTE *)mr + pExtTextOutW->emrtext.offDx);

	ExtTextOutW(hdc, pExtTextOutW->emrtext.ptlReference.x, pExtTextOutW->emrtext.ptlReference.y,
	    pExtTextOutW->emrtext.fOptions, &rc,
	    (LPCWSTR)((const BYTE *)mr + pExtTextOutW->emrtext.offString), pExtTextOutW->emrtext.nChars,
	    dx);

        SetGraphicsMode(hdc, old_mode);
	break;
    }

    case EMR_CREATEPALETTE:
      {
	const EMRCREATEPALETTE *lpCreatePal = (const EMRCREATEPALETTE *)mr;
	const SIZE_T cbFixed = FIELD_OFFSET(EMRCREATEPALETTE, lgpl.palPalEntry);
	HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRCREATEPALETTE, ihPal), cbFixed);

	if (!slot) break;
	if (lpCreatePal->lgpl.palNumEntries > (mr->nSize - cbFixed) / sizeof(PALETTEENTRY))
	{
		ERR("EMR_CREATEPALETTE: %u entries in a record of %u bytes\n",
		    lpCreatePal->lgpl.palNumEntries, mr->nSize);
		break;
	}
	*slot = CreatePalette( &lpCreatePal->lgpl );

	break;
      }

    case EMR_SELECTPALETTE:
      {
	const EMRSELECTPALETTE *lpSelectPal = (const EMRSELECTPALETTE *)mr;

	if( mr->nSize >= sizeof(*lpSelectPal) && (lpSelectPal->ihPal & 0x80000000) ) {
		SelectPalette( hdc, GetStockObject(lpSelectPal->ihPal & 0x7fffffff), TRUE);
	} else {
		HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRSELECTPALETTE, ihPal),
		                                sizeof(*lpSelectPal));
		if (slot) SelectPalette( hdc, *slot, TRUE);
	}
	break;
      }

    case EMR_REALIZEPALETTE:
      {
	RealizePalette( hdc );
	break;
      }

    case EMR_EXTSELECTCLIPRGN:
      {
	const EMREXTSELECTCLIPRGN *lpRgn = (const EMREXTSELECTCLIPRGN *)mr;
	HRGN hRgn = 0;

	if (mr->nSize < FIELD_OFFSET(EMREXTSELECTCLIPRGN, RgnData))
	{
	    ERR("EMR_EXTSELECTCLIPRGN record has only %u bytes\n", mr->nSize);
	    break;
	}
        /* A record without a region takes the clipping away (RGN_COPY) */
        if (mr->nSize >= sizeof(*lpRgn) + sizeof(RGNDATAHEADER))
        {
#ifdef __REACTOS__
            /* The size of the region is that of its rectangles, the size field of the record is not used */
            const RGNDATA *pRgnData = emr_region_data(mr, FIELD_OFFSET(EMREXTSELECTCLIPRGN, RgnData), NULL);

            if (!pRgnData) break;
            hRgn = ExtCreateRegion( &info->init_transform,
                                    sizeof(RGNDATAHEADER) + pRgnData->rdh.nCount * sizeof(RECT), pRgnData );
#else
            hRgn = ExtCreateRegion( &info->init_transform, 0, (const RGNDATA *)lpRgn->RgnData );
#endif
        }
	ExtSelectClipRgn(hdc, hRgn, (INT)(lpRgn->iMode));
	/* ExtSelectClipRgn created a copy of the region */
	DeleteObject(hRgn);
        break;
      }

    case EMR_SETMETARGN:
      {
        SetMetaRgn( hdc );
        break;
      }

    case EMR_SETWORLDTRANSFORM:
      {
        const EMRSETWORLDTRANSFORM *lpXfrm = (const EMRSETWORLDTRANSFORM *)mr;
        info->state.world_transform = lpXfrm->xform;

        if (!IS_WIN9X())
            EMF_Update_MF_Xform(hdc, info);

        break;
      }

    case EMR_POLYBEZIER:
      {
        const EMRPOLYBEZIER *lpPolyBez = (const EMRPOLYBEZIER *)mr;
        if (!emr_array_fits( mr, FIELD_OFFSET(EMRPOLYBEZIER, aptl), lpPolyBez->cptl, sizeof(POINTL) )) break;
        PolyBezier(hdc, (const POINT*)lpPolyBez->aptl, (UINT)lpPolyBez->cptl);
        break;
      }

    case EMR_POLYGON:
      {
        const EMRPOLYGON *lpPoly = (const EMRPOLYGON *)mr;
        if (!emr_array_fits( mr, FIELD_OFFSET(EMRPOLYGON, aptl), lpPoly->cptl, sizeof(POINTL) )) break;
        Polygon( hdc, (const POINT*)lpPoly->aptl, (UINT)lpPoly->cptl );
        break;
      }

    case EMR_POLYLINE:
      {
        const EMRPOLYLINE *lpPolyLine = (const EMRPOLYLINE *)mr;
        if (!emr_array_fits( mr, FIELD_OFFSET(EMRPOLYLINE, aptl), lpPolyLine->cptl, sizeof(POINTL) )) break;
        Polyline(hdc, (const POINT*)lpPolyLine->aptl, (UINT)lpPolyLine->cptl);
        break;
      }

    case EMR_POLYBEZIERTO:
      {
        const EMRPOLYBEZIERTO *lpPolyBezierTo = (const EMRPOLYBEZIERTO *)mr;
        if (!emr_array_fits( mr, FIELD_OFFSET(EMRPOLYBEZIERTO, aptl), lpPolyBezierTo->cptl, sizeof(POINTL) )) break;
        PolyBezierTo( hdc, (const POINT*)lpPolyBezierTo->aptl,
		      (UINT)lpPolyBezierTo->cptl );
        break;
      }

    case EMR_POLYLINETO:
      {
        const EMRPOLYLINETO *lpPolyLineTo = (const EMRPOLYLINETO *)mr;
        if (!emr_array_fits( mr, FIELD_OFFSET(EMRPOLYLINETO, aptl), lpPolyLineTo->cptl, sizeof(POINTL) )) break;
        PolylineTo( hdc, (const POINT*)lpPolyLineTo->aptl,
		    (UINT)lpPolyLineTo->cptl );
        break;
      }

    case EMR_POLYPOLYLINE:
      {
        const EMRPOLYPOLYLINE *pPolyPolyline = (const EMRPOLYPOLYLINE *)mr;
	/* NB Points at pPolyPolyline->aPolyCounts + pPolyPolyline->nPolys */
        const SIZE_T offset = FIELD_OFFSET(EMRPOLYPOLYLINE, aPolyCounts);

        /* cptl is not used: the points are all that is behind the counts */
        if (!emr_array_fits( mr, offset, pPolyPolyline->nPolys, sizeof(DWORD) ) ||
            !emr_poly_counts_fit( mr, pPolyPolyline->aPolyCounts, pPolyPolyline->nPolys,
                                  (mr->nSize - offset - pPolyPolyline->nPolys * sizeof(DWORD)) / sizeof(POINTL) ))
            break;
        PolyPolyline(hdc, (const POINT*)(pPolyPolyline->aPolyCounts +
				    pPolyPolyline->nPolys),
		     pPolyPolyline->aPolyCounts,
		     pPolyPolyline->nPolys );

        break;
      }

    case EMR_POLYPOLYGON:
      {
        const EMRPOLYPOLYGON *pPolyPolygon = (const EMRPOLYPOLYGON *)mr;

	/* NB Points at pPolyPolygon->aPolyCounts + pPolyPolygon->nPolys */
        const SIZE_T offset = FIELD_OFFSET(EMRPOLYPOLYGON, aPolyCounts);

        /* cptl is not used: the points are all that is behind the counts */
        if (!emr_array_fits( mr, offset, pPolyPolygon->nPolys, sizeof(DWORD) ) ||
            !emr_poly_counts_fit( mr, pPolyPolygon->aPolyCounts, pPolyPolygon->nPolys,
                                  (mr->nSize - offset - pPolyPolygon->nPolys * sizeof(DWORD)) / sizeof(POINTL) ))
            break;
        PolyPolygon(hdc, (const POINT*)(pPolyPolygon->aPolyCounts +
				   pPolyPolygon->nPolys),
		    (const INT*)pPolyPolygon->aPolyCounts, pPolyPolygon->nPolys );
        break;
      }

    case EMR_SETBRUSHORGEX:
      {
        const EMRSETBRUSHORGEX *lpSetBrushOrgEx = (const EMRSETBRUSHORGEX *)mr;

        SetBrushOrgEx( hdc,
                       (INT)lpSetBrushOrgEx->ptlOrigin.x,
                       (INT)lpSetBrushOrgEx->ptlOrigin.y,
                       NULL );

        break;
      }

    case EMR_SETPIXELV:
      {
        const EMRSETPIXELV *lpSetPixelV = (const EMRSETPIXELV *)mr;

        SetPixelV( hdc,
                   (INT)lpSetPixelV->ptlPixel.x,
                   (INT)lpSetPixelV->ptlPixel.y,
                   lpSetPixelV->crColor );

        break;
      }

    case EMR_SETMAPPERFLAGS:
      {
        const EMRSETMAPPERFLAGS *lpSetMapperFlags = (const EMRSETMAPPERFLAGS *)mr;

        SetMapperFlags( hdc, lpSetMapperFlags->dwFlags );

        break;
      }

    case EMR_SETCOLORADJUSTMENT:
      {
        const EMRSETCOLORADJUSTMENT *lpSetColorAdjust = (const EMRSETCOLORADJUSTMENT *)mr;

        SetColorAdjustment( hdc, &lpSetColorAdjust->ColorAdjustment );

        break;
      }

    case EMR_OFFSETCLIPRGN:
      {
        const EMROFFSETCLIPRGN *lpOffsetClipRgn = (const EMROFFSETCLIPRGN *)mr;

        OffsetClipRgn( hdc,
                       (INT)lpOffsetClipRgn->ptlOffset.x,
                       (INT)lpOffsetClipRgn->ptlOffset.y );
        FIXME("OffsetClipRgn\n");

        break;
      }

    case EMR_EXCLUDECLIPRECT:
      {
        const EMREXCLUDECLIPRECT *lpExcludeClipRect = (const EMREXCLUDECLIPRECT *)mr;

        ExcludeClipRect( hdc,
                         lpExcludeClipRect->rclClip.left,
                         lpExcludeClipRect->rclClip.top,
                         lpExcludeClipRect->rclClip.right,
                         lpExcludeClipRect->rclClip.bottom  );
        FIXME("ExcludeClipRect\n");

         break;
      }

    case EMR_SCALEVIEWPORTEXTEX:
      {
        const EMRSCALEVIEWPORTEXTEX *lpScaleViewportExtEx = (const EMRSCALEVIEWPORTEXTEX *)mr;

        if ((info->state.mode != MM_ISOTROPIC) && (info->state.mode != MM_ANISOTROPIC))
	    break;
        if (!lpScaleViewportExtEx->xNum || !lpScaleViewportExtEx->xDenom ||
            !lpScaleViewportExtEx->yNum || !lpScaleViewportExtEx->yDenom)
            break;
        info->state.vportExtX = MulDiv(info->state.vportExtX, lpScaleViewportExtEx->xNum,
                                 lpScaleViewportExtEx->xDenom);
        info->state.vportExtY = MulDiv(info->state.vportExtY, lpScaleViewportExtEx->yNum,
                                 lpScaleViewportExtEx->yDenom);
        if (info->state.vportExtX == 0) info->state.vportExtX = 1;
        if (info->state.vportExtY == 0) info->state.vportExtY = 1;
        if (info->state.mode == MM_ISOTROPIC)
            EMF_FixIsotropic(hdc, info);

        TRACE("EMRSCALEVIEWPORTEXTEX %d/%d %d/%d\n",
             lpScaleViewportExtEx->xNum,lpScaleViewportExtEx->xDenom,
             lpScaleViewportExtEx->yNum,lpScaleViewportExtEx->yDenom);

        if (!IS_WIN9X())
            EMF_Update_MF_Xform(hdc, info);

        break;
      }

    case EMR_SCALEWINDOWEXTEX:
      {
        const EMRSCALEWINDOWEXTEX *lpScaleWindowExtEx = (const EMRSCALEWINDOWEXTEX *)mr;

        if ((info->state.mode != MM_ISOTROPIC) && (info->state.mode != MM_ANISOTROPIC))
	    break;
        if (!lpScaleWindowExtEx->xNum || !lpScaleWindowExtEx->xDenom ||
            !lpScaleWindowExtEx->yNum || !lpScaleWindowExtEx->yDenom)
            break;
        info->state.wndExtX = MulDiv(info->state.wndExtX, lpScaleWindowExtEx->xNum,
                               lpScaleWindowExtEx->xDenom);
        info->state.wndExtY = MulDiv(info->state.wndExtY, lpScaleWindowExtEx->yNum,
                               lpScaleWindowExtEx->yDenom);
        if (info->state.wndExtX == 0) info->state.wndExtX = 1;
        if (info->state.wndExtY == 0) info->state.wndExtY = 1;
        if (info->state.mode == MM_ISOTROPIC)
            EMF_FixIsotropic(hdc, info);

        TRACE("EMRSCALEWINDOWEXTEX %d/%d %d/%d\n",
             lpScaleWindowExtEx->xNum,lpScaleWindowExtEx->xDenom,
             lpScaleWindowExtEx->yNum,lpScaleWindowExtEx->yDenom);

        if (!IS_WIN9X())
            EMF_Update_MF_Xform(hdc, info);

        break;
      }

    case EMR_MODIFYWORLDTRANSFORM:
      {
        const EMRMODIFYWORLDTRANSFORM *lpModifyWorldTrans = (const EMRMODIFYWORLDTRANSFORM *)mr;

        switch(lpModifyWorldTrans->iMode) {
        case MWT_IDENTITY:
            info->state.world_transform.eM11 = info->state.world_transform.eM22 = 1;
            info->state.world_transform.eM12 = info->state.world_transform.eM21 = 0;
            info->state.world_transform.eDx  = info->state.world_transform.eDy  = 0;
            if (!IS_WIN9X())
                EMF_Update_MF_Xform(hdc, info);
            break;
        case MWT_LEFTMULTIPLY:
            CombineTransform(&info->state.world_transform, &lpModifyWorldTrans->xform,
                             &info->state.world_transform);
            if (!IS_WIN9X())
                ModifyWorldTransform(hdc, &lpModifyWorldTrans->xform, MWT_LEFTMULTIPLY);
            break;
        case MWT_RIGHTMULTIPLY:
            CombineTransform(&info->state.world_transform, &info->state.world_transform,
                             &lpModifyWorldTrans->xform);
            if (!IS_WIN9X())
                EMF_Update_MF_Xform(hdc, info);
            break;
        default:
            FIXME("Unknown imode %d\n", lpModifyWorldTrans->iMode);
            break;
        }
        break;
      }

    case EMR_ANGLEARC:
      {
        const EMRANGLEARC *lpAngleArc = (const EMRANGLEARC *)mr;

        AngleArc( hdc,
                 (INT)lpAngleArc->ptlCenter.x, (INT)lpAngleArc->ptlCenter.y,
                 lpAngleArc->nRadius, lpAngleArc->eStartAngle,
                 lpAngleArc->eSweepAngle );

        break;
      }

    case EMR_ROUNDRECT:
      {
        const EMRROUNDRECT *lpRoundRect = (const EMRROUNDRECT *)mr;

        RoundRect( hdc,
                   lpRoundRect->rclBox.left,
                   lpRoundRect->rclBox.top,
                   lpRoundRect->rclBox.right,
                   lpRoundRect->rclBox.bottom,
                   lpRoundRect->szlCorner.cx,
                   lpRoundRect->szlCorner.cy );

        break;
      }

    case EMR_ARC:
      {
        const EMRARC *lpArc = (const EMRARC *)mr;

        Arc( hdc,
             (INT)lpArc->rclBox.left,
             (INT)lpArc->rclBox.top,
             (INT)lpArc->rclBox.right,
             (INT)lpArc->rclBox.bottom,
             (INT)lpArc->ptlStart.x,
             (INT)lpArc->ptlStart.y,
             (INT)lpArc->ptlEnd.x,
             (INT)lpArc->ptlEnd.y );

        break;
      }

    case EMR_CHORD:
      {
        const EMRCHORD *lpChord = (const EMRCHORD *)mr;

        Chord( hdc,
             (INT)lpChord->rclBox.left,
             (INT)lpChord->rclBox.top,
             (INT)lpChord->rclBox.right,
             (INT)lpChord->rclBox.bottom,
             (INT)lpChord->ptlStart.x,
             (INT)lpChord->ptlStart.y,
             (INT)lpChord->ptlEnd.x,
             (INT)lpChord->ptlEnd.y );

        break;
      }

    case EMR_PIE:
      {
        const EMRPIE *lpPie = (const EMRPIE *)mr;

        Pie( hdc,
             (INT)lpPie->rclBox.left,
             (INT)lpPie->rclBox.top,
             (INT)lpPie->rclBox.right,
             (INT)lpPie->rclBox.bottom,
             (INT)lpPie->ptlStart.x,
             (INT)lpPie->ptlStart.y,
             (INT)lpPie->ptlEnd.x,
             (INT)lpPie->ptlEnd.y );

       break;
      }

    case EMR_ARCTO:
      {
        const EMRARC *lpArcTo = (const EMRARC *)mr;

        ArcTo( hdc,
               (INT)lpArcTo->rclBox.left,
               (INT)lpArcTo->rclBox.top,
               (INT)lpArcTo->rclBox.right,
               (INT)lpArcTo->rclBox.bottom,
               (INT)lpArcTo->ptlStart.x,
               (INT)lpArcTo->ptlStart.y,
               (INT)lpArcTo->ptlEnd.x,
               (INT)lpArcTo->ptlEnd.y );

        break;
      }

    case EMR_EXTFLOODFILL:
      {
        const EMREXTFLOODFILL *lpExtFloodFill = (const EMREXTFLOODFILL *)mr;

        ExtFloodFill( hdc,
                      (INT)lpExtFloodFill->ptlStart.x,
                      (INT)lpExtFloodFill->ptlStart.y,
                      lpExtFloodFill->crColor,
                      (UINT)lpExtFloodFill->iMode );

        break;
      }

    case EMR_POLYDRAW:
      {
        const EMRPOLYDRAW *lpPolyDraw = (const EMRPOLYDRAW *)mr;

        /* A point and its type */
        if (!emr_array_fits( mr, FIELD_OFFSET(EMRPOLYDRAW, aptl), lpPolyDraw->cptl, sizeof(POINTL) + 1 )) break;
        PolyDraw( hdc,
                  (const POINT*)lpPolyDraw->aptl,
                  lpPolyDraw->abTypes,
                  (INT)lpPolyDraw->cptl );

        break;
      }

    case EMR_SETARCDIRECTION:
      {
        const EMRSETARCDIRECTION *lpSetArcDirection = (const EMRSETARCDIRECTION *)mr;
        SetArcDirection( hdc, (INT)lpSetArcDirection->iArcDirection );
        break;
      }

    case EMR_SETMITERLIMIT:
      {
        const EMRSETMITERLIMIT *lpSetMiterLimit = (const EMRSETMITERLIMIT *)mr;
        SetMiterLimit( hdc, lpSetMiterLimit->eMiterLimit, NULL );
        break;
      }

    case EMR_BEGINPATH:
      {
        BeginPath( hdc );
        break;
      }

    case EMR_ENDPATH:
      {
        EndPath( hdc );
        break;
      }

    case EMR_CLOSEFIGURE:
      {
        CloseFigure( hdc );
        break;
      }

    case EMR_FILLPATH:
      {
        /*const EMRFILLPATH lpFillPath = (const EMRFILLPATH *)mr;*/
        FillPath( hdc );
        break;
      }

    case EMR_STROKEANDFILLPATH:
      {
        /*const EMRSTROKEANDFILLPATH lpStrokeAndFillPath = (const EMRSTROKEANDFILLPATH *)mr;*/
        StrokeAndFillPath( hdc );
        break;
      }

    case EMR_STROKEPATH:
      {
        /*const EMRSTROKEPATH lpStrokePath = (const EMRSTROKEPATH *)mr;*/
        StrokePath( hdc );
        break;
      }

    case EMR_FLATTENPATH:
      {
        FlattenPath( hdc );
        break;
      }

    case EMR_WIDENPATH:
      {
        WidenPath( hdc );
        break;
      }

    case EMR_SELECTCLIPPATH:
      {
        const EMRSELECTCLIPPATH *lpSelectClipPath = (const EMRSELECTCLIPPATH *)mr;
        SelectClipPath( hdc, (INT)lpSelectClipPath->iMode );
        break;
      }

    case EMR_ABORTPATH:
      {
        AbortPath( hdc );
        break;
      }

    case EMR_CREATECOLORSPACE:
      {
        PEMRCREATECOLORSPACE lpCreateColorSpace = (PEMRCREATECOLORSPACE)mr;
        HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRCREATECOLORSPACE, ihCS),
                                        sizeof(*lpCreateColorSpace));
        if (slot) *slot = CreateColorSpaceA( &lpCreateColorSpace->lcs );
        break;
      }

    case EMR_SETCOLORSPACE:
      {
        HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRSETCOLORSPACE, ihCS),
                                        sizeof(EMRSETCOLORSPACE));
        if (slot) SetColorSpace( hdc, *slot );
        break;
      }

    case EMR_DELETECOLORSPACE:
      {
        HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRDELETECOLORSPACE, ihCS),
                                        sizeof(EMRDELETECOLORSPACE));
        if (!slot) break;
        DeleteColorSpace( *slot );
        *slot = 0;
        break;
      }

    case EMR_SETICMMODE:
      {
        const EMRSETICMMODE *lpSetICMMode = (const EMRSETICMMODE *)mr;
        SetICMMode( hdc, (INT)lpSetICMMode->iMode );
        break;
      }

    case EMR_PIXELFORMAT:
      {
        INT iPixelFormat;
        const EMRPIXELFORMAT *lpPixelFormat = (const EMRPIXELFORMAT *)mr;

        iPixelFormat = ChoosePixelFormat( hdc, &lpPixelFormat->pfd );
        SetPixelFormat( hdc, iPixelFormat, &lpPixelFormat->pfd );

        break;
      }

    case EMR_SETPALETTEENTRIES:
      {
        const EMRSETPALETTEENTRIES *lpSetPaletteEntries = (const EMRSETPALETTEENTRIES *)mr;
        const SIZE_T cbFixed = FIELD_OFFSET(EMRSETPALETTEENTRIES, aPalEntries);
        HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRSETPALETTEENTRIES, ihPal), cbFixed);

        if (!slot) break;
        if (lpSetPaletteEntries->cEntries > (mr->nSize - cbFixed) / sizeof(PALETTEENTRY))
        {
            ERR("EMR_SETPALETTEENTRIES: %u entries in a record of %u bytes\n",
                lpSetPaletteEntries->cEntries, mr->nSize);
            break;
        }
        SetPaletteEntries( *slot,
                           (UINT)lpSetPaletteEntries->iStart,
                           (UINT)lpSetPaletteEntries->cEntries,
                           lpSetPaletteEntries->aPalEntries );

        break;
      }

    case EMR_RESIZEPALETTE:
      {
        const EMRRESIZEPALETTE *lpResizePalette = (const EMRRESIZEPALETTE *)mr;
        HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRRESIZEPALETTE, ihPal),
                                        sizeof(*lpResizePalette));

        if (slot) ResizePalette( *slot, (UINT)lpResizePalette->cEntries );

        break;
      }

    case EMR_CREATEDIBPATTERNBRUSHPT:
      {
        const EMRCREATEDIBPATTERNBRUSHPT *lpCreate = (const EMRCREATEDIBPATTERNBRUSHPT *)mr;
        HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRCREATEDIBPATTERNBRUSHPT, ihBrush),
                                        sizeof(*lpCreate));
        LPVOID lpPackedStruct;

        if (!slot) break;

        /* Check that offsets and data are contained within the record
         * (including checking for wrap-arounds).
         */
        if (    lpCreate->offBmi  + lpCreate->cbBmi  > mr->nSize
             || lpCreate->offBits + lpCreate->cbBits > mr->nSize
             || lpCreate->offBmi  + lpCreate->cbBmi  < lpCreate->offBmi
             || lpCreate->offBits + lpCreate->cbBits < lpCreate->offBits
             || lpCreate->cbBmi   + lpCreate->cbBits < lpCreate->cbBmi )
        {
            ERR("Invalid EMR_CREATEDIBPATTERNBRUSHPT record\n");
            break;
        }

        /* The packed DIB is cbBmi + cbBits bytes and CreateDIBPatternBrushPt reads as much as the
           header says: the header and colour table must be in cbBmi, the image in cbBits */
        if (!emr_dib_in_record_usage(mr, lpCreate->offBmi, lpCreate->cbBmi, lpCreate->offBits, lpCreate->cbBits,
                                     lpCreate->iUsage) ||
            !lpCreate->offBmi ||
            emr_dib_info_size((const BITMAPINFO *)((const BYTE *)mr + lpCreate->offBmi), lpCreate->iUsage) > lpCreate->cbBmi ||
            !emr_dib_bits_fit((const BITMAPINFO *)((const BYTE *)mr + lpCreate->offBmi),
                              emr_dib_height((const BITMAPINFO *)((const BYTE *)mr + lpCreate->offBmi)), lpCreate->cbBits))
        {
            ERR("EMR_CREATEDIBPATTERNBRUSHPT record does not hold its DIB\n");
            break;
        }

        /* This is a BITMAPINFO struct followed directly by bitmap bits */
        lpPackedStruct = HeapAlloc( GetProcessHeap(), 0,
                                    lpCreate->cbBmi + lpCreate->cbBits );
        if(!lpPackedStruct)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            break;
        }

        /* Now pack this structure */
        memcpy( lpPackedStruct,
                ((const BYTE *)lpCreate) + lpCreate->offBmi,
                lpCreate->cbBmi );
        memcpy( ((BYTE*)lpPackedStruct) + lpCreate->cbBmi,
                ((const BYTE *)lpCreate) + lpCreate->offBits,
                lpCreate->cbBits );

        *slot = CreateDIBPatternBrushPt( lpPackedStruct, (UINT)lpCreate->iUsage );

        HeapFree(GetProcessHeap(), 0, lpPackedStruct);
        break;
      }

    case EMR_CREATEMONOBRUSH:
    {
        const EMRCREATEMONOBRUSH *pCreateMonoBrush = (const EMRCREATEMONOBRUSH *)mr;
        HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRCREATEMONOBRUSH, ihBrush),
                                        sizeof(*pCreateMonoBrush));
        const BITMAPINFO *pbi;
        HBITMAP hBmp;

        if (!slot) break;
        pbi = (const BITMAPINFO *)((const BYTE *)mr + pCreateMonoBrush->offBmi);
        if (!emr_dib_in_record(mr, pCreateMonoBrush->offBmi, pCreateMonoBrush->cbBmi,
                               pCreateMonoBrush->offBits, pCreateMonoBrush->cbBits) ||
            !pCreateMonoBrush->offBmi ||
            !emr_dib_image_in_record(mr, pCreateMonoBrush->offBmi, pCreateMonoBrush->offBits) ||
            /* The lines of any image are taken as uncompressed ones */
            (pCreateMonoBrush->iUsage == DIB_PAL_MONO &&
             (pbi->bmiHeader.biSize < sizeof(BITMAPINFOHEADER) || pbi->bmiHeader.biCompression != BI_RGB ||
              !pbi->bmiHeader.biWidth ||
              !emr_bitmap_bits_fit(pbi, mr->nSize - pCreateMonoBrush->offBits))))
        {
            ERR("Invalid EMR_CREATEMONOBRUSH record\n");
            break;
        }

        /* Need to check if the bitmap is monochrome, and if the
           two colors are really black and white */
        if (pCreateMonoBrush->iUsage == DIB_PAL_MONO &&
            (pbi->bmiHeader.biPlanes != 1 || pbi->bmiHeader.biBitCount != 1))
        {
            /* Not a mono bitmap: its lines are taken as they are */
            hBmp = CreateBitmap( pbi->bmiHeader.biWidth, emr_dib_height(pbi), pbi->bmiHeader.biPlanes,
                                 pbi->bmiHeader.biBitCount, (const BYTE *)mr + pCreateMonoBrush->offBits );
        }
        else if (pCreateMonoBrush->iUsage == DIB_PAL_MONO)
        {
            const BYTE *bits = (const BYTE *)mr + pCreateMonoBrush->offBits;
            /* The width is not 0, so the record holds that many lines */
            const DWORD width = pbi->bmiHeader.biWidth, height = emr_dib_height(pbi);
            const SIZE_T dib_line = (width + 31) / 32 * 4, bitmap_line = (width + 15) / 16 * 2;
            BYTE *lines;
            DWORD y;

            /* Undocumented iUsage indicates a mono bitmap with no palette table. Its lines are those of
             * a DIB: from the bottom to the top and aligned to 32 bits. A bitmap has them from the top
             * to the bottom and aligned to 16 bits.
             */
            lines = HeapAlloc( GetProcessHeap(), 0, bitmap_line * height );
            if (!lines) break;
            for (y = 0; y < height; y++)
                memcpy( lines + y * bitmap_line,
                        bits + (pbi->bmiHeader.biHeight < 0 ? y : height - 1 - y) * dib_line, bitmap_line );
            hBmp = CreateBitmap( width, height, 1, 1, lines );
            HeapFree( GetProcessHeap(), 0, lines );
        }
        /* Looks at two colors behind a BITMAPINFOHEADER, whatever the header says */
        else if (mr->nSize - pCreateMonoBrush->offBmi >= sizeof(BITMAPINFOHEADER) + 2 * sizeof(RGBQUAD) &&
                 is_dib_monochrome(pbi))
        {
          /* Top-down DIBs have a negative height */
          LONG height = pbi->bmiHeader.biHeight;

          hBmp = CreateBitmap(pbi->bmiHeader.biWidth, abs(height), 1, 1, NULL);
          SetDIBits(hdc, hBmp, 0, pbi->bmiHeader.biHeight,
              (const BYTE *)mr + pCreateMonoBrush->offBits, pbi, pCreateMonoBrush->iUsage);
        }
        else
        {
            hBmp = CreateDIBitmap(hdc, (const BITMAPINFOHEADER *)pbi, CBM_INIT,
              (const BYTE *)mr + pCreateMonoBrush->offBits, pbi, pCreateMonoBrush->iUsage);
        }

	*slot = CreatePatternBrush(hBmp);

	/* CreatePatternBrush created a copy of the bitmap */
	DeleteObject(hBmp);
	break;
    }

    case EMR_BITBLT:
    {
	const EMRBITBLT *pBitBlt = (const EMRBITBLT *)mr;

        if (pBitBlt->offBmiSrc &&
            (!emr_dib_in_record(mr, pBitBlt->offBmiSrc, pBitBlt->cbBmiSrc,
                                pBitBlt->offBitsSrc, pBitBlt->cbBitsSrc) ||
             !emr_dib_image_in_record(mr, pBitBlt->offBmiSrc, pBitBlt->offBitsSrc)))
        {
            ERR("Invalid EMR_BITBLT record\n");
            break;
        }

        if(pBitBlt->offBmiSrc == 0) { /* Record is a PatBlt */
            PatBlt(hdc, pBitBlt->xDest, pBitBlt->yDest, pBitBlt->cxDest, pBitBlt->cyDest,
                   pBitBlt->dwRop);
        } else { /* BitBlt */
            HDC hdcSrc = CreateCompatibleDC(hdc);
            HBRUSH hBrush, hBrushOld;
            HBITMAP hBmp = 0, hBmpOld = 0;
            const BITMAPINFO *pbi = (const BITMAPINFO *)((const BYTE *)mr + pBitBlt->offBmiSrc);

            SetGraphicsMode(hdcSrc, GM_ADVANCED);
            SetWorldTransform(hdcSrc, &pBitBlt->xformSrc);

            hBrush = CreateSolidBrush(pBitBlt->crBkColorSrc);
            hBrushOld = SelectObject(hdcSrc, hBrush);
            PatBlt(hdcSrc, pBitBlt->rclBounds.left, pBitBlt->rclBounds.top,
                   pBitBlt->rclBounds.right - pBitBlt->rclBounds.left,
                   pBitBlt->rclBounds.bottom - pBitBlt->rclBounds.top, PATCOPY);
            SelectObject(hdcSrc, hBrushOld);
            DeleteObject(hBrush);

            hBmp = CreateDIBitmap(hdc, (const BITMAPINFOHEADER *)pbi, CBM_INIT,
                                  (const BYTE *)mr + pBitBlt->offBitsSrc, pbi, pBitBlt->iUsageSrc);
            hBmpOld = SelectObject(hdcSrc, hBmp);

            BitBlt(hdc, pBitBlt->xDest, pBitBlt->yDest, pBitBlt->cxDest, pBitBlt->cyDest,
                   hdcSrc, pBitBlt->xSrc, pBitBlt->ySrc, pBitBlt->dwRop);

            SelectObject(hdcSrc, hBmpOld);
            DeleteObject(hBmp);
            DeleteDC(hdcSrc);
        }
	break;
    }

    case EMR_STRETCHBLT:
    {
	const EMRSTRETCHBLT *pStretchBlt = (const EMRSTRETCHBLT *)mr;

        TRACE("EMR_STRETCHBLT: %d, %d %dx%d -> %d, %d %dx%d. rop %08x offBitsSrc %d\n",
	       pStretchBlt->xSrc, pStretchBlt->ySrc, pStretchBlt->cxSrc, pStretchBlt->cySrc,
	       pStretchBlt->xDest, pStretchBlt->yDest, pStretchBlt->cxDest, pStretchBlt->cyDest,
	       pStretchBlt->dwRop, pStretchBlt->offBitsSrc);

        if (pStretchBlt->offBmiSrc &&
            (!emr_dib_in_record(mr, pStretchBlt->offBmiSrc, pStretchBlt->cbBmiSrc,
                                pStretchBlt->offBitsSrc, pStretchBlt->cbBitsSrc) ||
             !emr_dib_image_in_record(mr, pStretchBlt->offBmiSrc, pStretchBlt->offBitsSrc)))
        {
            ERR("Invalid EMR_STRETCHBLT record\n");
            break;
        }

        if(pStretchBlt->offBmiSrc == 0) { /* Record is a PatBlt */
            PatBlt(hdc, pStretchBlt->xDest, pStretchBlt->yDest, pStretchBlt->cxDest, pStretchBlt->cyDest,
                   pStretchBlt->dwRop);
        } else { /* StretchBlt */
            HDC hdcSrc = CreateCompatibleDC(hdc);
            HBRUSH hBrush, hBrushOld;
            HBITMAP hBmp = 0, hBmpOld = 0;
            const BITMAPINFO *pbi = (const BITMAPINFO *)((const BYTE *)mr + pStretchBlt->offBmiSrc);

            SetGraphicsMode(hdcSrc, GM_ADVANCED);
            SetWorldTransform(hdcSrc, &pStretchBlt->xformSrc);

            hBrush = CreateSolidBrush(pStretchBlt->crBkColorSrc);
            hBrushOld = SelectObject(hdcSrc, hBrush);
            PatBlt(hdcSrc, pStretchBlt->rclBounds.left, pStretchBlt->rclBounds.top,
                   pStretchBlt->rclBounds.right - pStretchBlt->rclBounds.left,
                   pStretchBlt->rclBounds.bottom - pStretchBlt->rclBounds.top, PATCOPY);
            SelectObject(hdcSrc, hBrushOld);
            DeleteObject(hBrush);

            hBmp = CreateDIBitmap(hdc, (const BITMAPINFOHEADER *)pbi, CBM_INIT,
                                  (const BYTE *)mr + pStretchBlt->offBitsSrc, pbi, pStretchBlt->iUsageSrc);
            hBmpOld = SelectObject(hdcSrc, hBmp);

            StretchBlt(hdc, pStretchBlt->xDest, pStretchBlt->yDest, pStretchBlt->cxDest, pStretchBlt->cyDest,
                       hdcSrc, pStretchBlt->xSrc, pStretchBlt->ySrc, pStretchBlt->cxSrc, pStretchBlt->cySrc,
                       pStretchBlt->dwRop);

            SelectObject(hdcSrc, hBmpOld);
            DeleteObject(hBmp);
            DeleteDC(hdcSrc);
        }
	break;
    }

    case EMR_ALPHABLEND:
    {
	const EMRALPHABLEND *pAlphaBlend = (const EMRALPHABLEND *)mr;

        TRACE("EMR_ALPHABLEND: %d, %d %dx%d -> %d, %d %dx%d. blendfn %08x offBitsSrc %d\n",
	       pAlphaBlend->xSrc, pAlphaBlend->ySrc, pAlphaBlend->cxSrc, pAlphaBlend->cySrc,
	       pAlphaBlend->xDest, pAlphaBlend->yDest, pAlphaBlend->cxDest, pAlphaBlend->cyDest,
	       pAlphaBlend->dwRop, pAlphaBlend->offBitsSrc);

        if(pAlphaBlend->offBmiSrc == 0) {
            FIXME("EMR_ALPHABLEND: offBmiSrc == 0\n");
        } else {
            HDC hdcSrc = CreateCompatibleDC(hdc);
            HBITMAP hBmp = 0, hBmpOld = 0;
            const BITMAPINFO *pbi = (const BITMAPINFO *)((const BYTE *)mr + pAlphaBlend->offBmiSrc);
            void *bits;
            DIBSECTION ds;

            SetGraphicsMode(hdcSrc, GM_ADVANCED);
            SetWorldTransform(hdcSrc, &pAlphaBlend->xformSrc);

            if (!emr_dib_in_record(mr, pAlphaBlend->offBmiSrc, pAlphaBlend->cbBmiSrc,
                                   pAlphaBlend->offBitsSrc, pAlphaBlend->cbBitsSrc))
            {
                ERR("Invalid EMR_ALPHABLEND record\n");
                DeleteDC(hdcSrc);
                break;
            }

            hBmp = CreateDIBSection(hdc, pbi, pAlphaBlend->iUsageSrc, &bits, NULL, 0);
            /* Copy no more than the record has and the section holds */
            if (!hBmp || !bits || GetObjectW(hBmp, sizeof(ds), &ds) != sizeof(ds))
            {
                if (hBmp) DeleteObject(hBmp);
                DeleteDC(hdcSrc);
                break;
            }
            memcpy(bits, (const BYTE *)mr + pAlphaBlend->offBitsSrc,
                   min(pAlphaBlend->cbBitsSrc, (DWORD)ds.dsBm.bmWidthBytes * (DWORD)ds.dsBm.bmHeight));
            hBmpOld = SelectObject(hdcSrc, hBmp);

            GdiAlphaBlend(hdc, pAlphaBlend->xDest, pAlphaBlend->yDest, pAlphaBlend->cxDest, pAlphaBlend->cyDest,
                       hdcSrc, pAlphaBlend->xSrc, pAlphaBlend->ySrc, pAlphaBlend->cxSrc, pAlphaBlend->cySrc,
                          *(BLENDFUNCTION *)&pAlphaBlend->dwRop);

            SelectObject(hdcSrc, hBmpOld);
            DeleteObject(hBmp);
            DeleteDC(hdcSrc);
        }
	break;
    }

    case EMR_MASKBLT:
    {
	const EMRMASKBLT *pMaskBlt = (const EMRMASKBLT *)mr;
	HDC hdcSrc;
	HBRUSH hBrush, hBrushOld;
	HBITMAP hBmp, hBmpOld, hBmpMask;
	const BITMAPINFO *pbi;

        if (!emr_blt_dib_valid(mr, pMaskBlt->offBmiSrc, pMaskBlt->cbBmiSrc,
                               pMaskBlt->offBitsSrc, pMaskBlt->cbBitsSrc) ||
            !emr_blt_dib_valid(mr, pMaskBlt->offBmiMask, pMaskBlt->cbBmiMask,
                               pMaskBlt->offBitsMask, pMaskBlt->cbBitsMask))
        {
            ERR("Invalid EMR_MASKBLT record\n");
            break;
        }
        hdcSrc = CreateCompatibleDC(hdc);

        SetGraphicsMode(hdcSrc, GM_ADVANCED);
	SetWorldTransform(hdcSrc, &pMaskBlt->xformSrc);

	hBrush = CreateSolidBrush(pMaskBlt->crBkColorSrc);
	hBrushOld = SelectObject(hdcSrc, hBrush);
	PatBlt(hdcSrc, pMaskBlt->rclBounds.left, pMaskBlt->rclBounds.top,
	       pMaskBlt->rclBounds.right - pMaskBlt->rclBounds.left,
	       pMaskBlt->rclBounds.bottom - pMaskBlt->rclBounds.top, PATCOPY);
	SelectObject(hdcSrc, hBrushOld);
	DeleteObject(hBrush);

	pbi = (const BITMAPINFO *)((const BYTE *)mr + pMaskBlt->offBmiMask);
	hBmpMask = CreateBitmap(pbi->bmiHeader.biWidth, pbi->bmiHeader.biHeight,
	             1, 1, NULL);
	/* An absent block has no header and no bits. FIXME: without a mask this is a BitBlt */
	if (pMaskBlt->offBmiMask)
	    SetDIBits(hdc, hBmpMask, 0, pbi->bmiHeader.biHeight,
	      (const BYTE *)mr + pMaskBlt->offBitsMask, pbi, pMaskBlt->iUsageMask);

	pbi = (const BITMAPINFO *)((const BYTE *)mr + pMaskBlt->offBmiSrc);
	hBmp = !pMaskBlt->offBmiSrc ? NULL :
	       CreateDIBitmap(hdc, (const BITMAPINFOHEADER *)pbi, CBM_INIT,
			      (const BYTE *)mr + pMaskBlt->offBitsSrc, pbi, pMaskBlt->iUsageSrc);
	hBmpOld = SelectObject(hdcSrc, hBmp);
	MaskBlt(hdc,
		pMaskBlt->xDest,
	        pMaskBlt->yDest,
	        pMaskBlt->cxDest,
	        pMaskBlt->cyDest,
	        hdcSrc,
	        pMaskBlt->xSrc,
	        pMaskBlt->ySrc,
	        hBmpMask,
		pMaskBlt->xMask,
		pMaskBlt->yMask,
	        pMaskBlt->dwRop);
	SelectObject(hdcSrc, hBmpOld);
	DeleteObject(hBmp);
	DeleteObject(hBmpMask);
	DeleteDC(hdcSrc);
	break;
    }

    case EMR_PLGBLT:
    {
	const EMRPLGBLT *pPlgBlt = (const EMRPLGBLT *)mr;
	HDC hdcSrc;
	HBRUSH hBrush, hBrushOld;
	HBITMAP hBmp, hBmpOld, hBmpMask;
	const BITMAPINFO *pbi;
	POINT pts[3];

        if (!emr_blt_dib_valid(mr, pPlgBlt->offBmiSrc, pPlgBlt->cbBmiSrc,
                               pPlgBlt->offBitsSrc, pPlgBlt->cbBitsSrc) ||
            !emr_blt_dib_valid(mr, pPlgBlt->offBmiMask, pPlgBlt->cbBmiMask,
                               pPlgBlt->offBitsMask, pPlgBlt->cbBitsMask))
        {
            ERR("Invalid EMR_PLGBLT record\n");
            break;
        }
        hdcSrc = CreateCompatibleDC(hdc);

        SetGraphicsMode(hdcSrc, GM_ADVANCED);
	SetWorldTransform(hdcSrc, &pPlgBlt->xformSrc);

	pts[0].x = pPlgBlt->aptlDest[0].x; pts[0].y = pPlgBlt->aptlDest[0].y;
	pts[1].x = pPlgBlt->aptlDest[1].x; pts[1].y = pPlgBlt->aptlDest[1].y;
	pts[2].x = pPlgBlt->aptlDest[2].x; pts[2].y = pPlgBlt->aptlDest[2].y;

	hBrush = CreateSolidBrush(pPlgBlt->crBkColorSrc);
	hBrushOld = SelectObject(hdcSrc, hBrush);
	PatBlt(hdcSrc, pPlgBlt->rclBounds.left, pPlgBlt->rclBounds.top,
	       pPlgBlt->rclBounds.right - pPlgBlt->rclBounds.left,
	       pPlgBlt->rclBounds.bottom - pPlgBlt->rclBounds.top, PATCOPY);
	SelectObject(hdcSrc, hBrushOld);
	DeleteObject(hBrush);

	pbi = (const BITMAPINFO *)((const BYTE *)mr + pPlgBlt->offBmiMask);
	hBmpMask = CreateBitmap(pbi->bmiHeader.biWidth, pbi->bmiHeader.biHeight,
	             1, 1, NULL);
	/* An absent block has no header and no bits. FIXME: without a mask everything is copied */
	if (pPlgBlt->offBmiMask)
	    SetDIBits(hdc, hBmpMask, 0, pbi->bmiHeader.biHeight,
	      (const BYTE *)mr + pPlgBlt->offBitsMask, pbi, pPlgBlt->iUsageMask);

	pbi = (const BITMAPINFO *)((const BYTE *)mr + pPlgBlt->offBmiSrc);
	hBmp = !pPlgBlt->offBmiSrc ? NULL :
	       CreateDIBitmap(hdc, (const BITMAPINFOHEADER *)pbi, CBM_INIT,
			      (const BYTE *)mr + pPlgBlt->offBitsSrc, pbi, pPlgBlt->iUsageSrc);
	hBmpOld = SelectObject(hdcSrc, hBmp);
	PlgBlt(hdc,
	       pts,
	       hdcSrc,
	       pPlgBlt->xSrc,
	       pPlgBlt->ySrc,
	       pPlgBlt->cxSrc,
	       pPlgBlt->cySrc,
	       hBmpMask,
	       pPlgBlt->xMask,
	       pPlgBlt->yMask);
	SelectObject(hdcSrc, hBmpOld);
	DeleteObject(hBmp);
	DeleteObject(hBmpMask);
	DeleteDC(hdcSrc);
	break;
    }

    case EMR_SETDIBITSTODEVICE:
    {
	const EMRSETDIBITSTODEVICE *pSetDIBitsToDevice = (const EMRSETDIBITSTODEVICE *)mr;
	const BITMAPINFO *pbi = (const BITMAPINFO *)((const BYTE *)mr + pSetDIBitsToDevice->offBmiSrc);
	DWORD cScans = pSetDIBitsToDevice->cScans;

        if (!emr_dib_in_record_usage(mr, pSetDIBitsToDevice->offBmiSrc, pSetDIBitsToDevice->cbBmiSrc,
                                     pSetDIBitsToDevice->offBitsSrc, pSetDIBitsToDevice->cbBitsSrc,
                                     pSetDIBitsToDevice->iUsageSrc) ||
            !pSetDIBitsToDevice->offBmiSrc ||
            !emr_dib_sizeimage_fits(mr, pSetDIBitsToDevice->offBmiSrc, pSetDIBitsToDevice->cbBitsSrc))
        {
            ERR("Invalid EMR_SETDIBITSTODEVICE record\n");
            break;
        }
        /* The record has cScans lines of the image. No more than the image has, if it counts too many */
        if (!emr_dib_bits_fit(pbi, cScans, mr->nSize - pSetDIBitsToDevice->offBitsSrc))
        {
            cScans = min(cScans, emr_dib_height(pbi));
            if (!emr_dib_bits_fit(pbi, cScans, mr->nSize - pSetDIBitsToDevice->offBitsSrc))
            {
                ERR("EMR_SETDIBITSTODEVICE record does not hold its image\n");
                break;
            }
        }

	SetDIBitsToDevice(hdc,
			  pSetDIBitsToDevice->xDest,
			  pSetDIBitsToDevice->yDest,
			  pSetDIBitsToDevice->cxSrc,
			  pSetDIBitsToDevice->cySrc,
			  pSetDIBitsToDevice->xSrc,
			  pSetDIBitsToDevice->ySrc,
			  pSetDIBitsToDevice->iStartScan,
			  cScans,
			  (const BYTE *)mr + pSetDIBitsToDevice->offBitsSrc,
			  pbi,
			  pSetDIBitsToDevice->iUsageSrc);
	break;
    }

    case EMR_POLYTEXTOUTA:
    {
	const EMRPOLYTEXTOUTA *pPolyTextOutA = (const EMRPOLYTEXTOUTA *)mr;
	POLYTEXTA *polytextA;
	LONG i;
	XFORM xform, xformOld;
	int gModeOld;

	if (!emr_array_fits(mr, FIELD_OFFSET(EMRPOLYTEXTOUTA, aemrtext), pPolyTextOutA->cStrings, sizeof(EMRTEXT)))
	    break;
	for (i = 0; i < pPolyTextOutA->cStrings; i++)
	    if (!emr_text_fits(mr, &pPolyTextOutA->aemrtext[i], FALSE, TRUE)) break;
	if (i < pPolyTextOutA->cStrings) break;
	polytextA = HeapAlloc(GetProcessHeap(), 0, pPolyTextOutA->cStrings * sizeof(POLYTEXTA));
	if (!polytextA) break;

	gModeOld = SetGraphicsMode(hdc, pPolyTextOutA->iGraphicsMode);
	GetWorldTransform(hdc, &xformOld);

	xform.eM11 = pPolyTextOutA->exScale;
	xform.eM12 = 0.0;
	xform.eM21 = 0.0;
	xform.eM22 = pPolyTextOutA->eyScale;
	xform.eDx = 0.0;
	xform.eDy = 0.0;
	SetWorldTransform(hdc, &xform);

	/* Set up POLYTEXTA structures */
	for(i = 0; i < pPolyTextOutA->cStrings; i++)
	{
	    polytextA[i].x = pPolyTextOutA->aemrtext[i].ptlReference.x;
	    polytextA[i].y = pPolyTextOutA->aemrtext[i].ptlReference.y;
	    polytextA[i].n = pPolyTextOutA->aemrtext[i].nChars;
	    polytextA[i].lpstr = (LPCSTR)((const BYTE *)mr + pPolyTextOutA->aemrtext[i].offString);
	    polytextA[i].uiFlags = pPolyTextOutA->aemrtext[i].fOptions;
	    polytextA[i].rcl.left = pPolyTextOutA->aemrtext[i].rcl.left;
	    polytextA[i].rcl.right = pPolyTextOutA->aemrtext[i].rcl.right;
	    polytextA[i].rcl.top = pPolyTextOutA->aemrtext[i].rcl.top;
	    polytextA[i].rcl.bottom = pPolyTextOutA->aemrtext[i].rcl.bottom;
	    polytextA[i].pdx = (int *)((BYTE *)mr + pPolyTextOutA->aemrtext[i].offDx);
	}
	PolyTextOutA(hdc, polytextA, pPolyTextOutA->cStrings);
	HeapFree(GetProcessHeap(), 0, polytextA);

	SetWorldTransform(hdc, &xformOld);
	SetGraphicsMode(hdc, gModeOld);
	break;
    }

    case EMR_POLYTEXTOUTW:
    {
	const EMRPOLYTEXTOUTW *pPolyTextOutW = (const EMRPOLYTEXTOUTW *)mr;
	POLYTEXTW *polytextW;
	LONG i;
	XFORM xform, xformOld;
	int gModeOld;

	if (!emr_array_fits(mr, FIELD_OFFSET(EMRPOLYTEXTOUTW, aemrtext), pPolyTextOutW->cStrings, sizeof(EMRTEXT)))
	    break;
	for (i = 0; i < pPolyTextOutW->cStrings; i++)
	    if (!emr_text_fits(mr, &pPolyTextOutW->aemrtext[i], TRUE, TRUE)) break;
	if (i < pPolyTextOutW->cStrings) break;
	polytextW = HeapAlloc(GetProcessHeap(), 0, pPolyTextOutW->cStrings * sizeof(POLYTEXTW));
	if (!polytextW) break;

	gModeOld = SetGraphicsMode(hdc, pPolyTextOutW->iGraphicsMode);
	GetWorldTransform(hdc, &xformOld);

	xform.eM11 = pPolyTextOutW->exScale;
	xform.eM12 = 0.0;
	xform.eM21 = 0.0;
	xform.eM22 = pPolyTextOutW->eyScale;
	xform.eDx = 0.0;
	xform.eDy = 0.0;
	SetWorldTransform(hdc, &xform);

	/* Set up POLYTEXTW structures */
	for(i = 0; i < pPolyTextOutW->cStrings; i++)
	{
	    polytextW[i].x = pPolyTextOutW->aemrtext[i].ptlReference.x;
	    polytextW[i].y = pPolyTextOutW->aemrtext[i].ptlReference.y;
	    polytextW[i].n = pPolyTextOutW->aemrtext[i].nChars;
	    polytextW[i].lpstr = (LPCWSTR)((const BYTE *)mr + pPolyTextOutW->aemrtext[i].offString);
	    polytextW[i].uiFlags = pPolyTextOutW->aemrtext[i].fOptions;
	    polytextW[i].rcl.left = pPolyTextOutW->aemrtext[i].rcl.left;
	    polytextW[i].rcl.right = pPolyTextOutW->aemrtext[i].rcl.right;
	    polytextW[i].rcl.top = pPolyTextOutW->aemrtext[i].rcl.top;
	    polytextW[i].rcl.bottom = pPolyTextOutW->aemrtext[i].rcl.bottom;
	    polytextW[i].pdx = (int *)((BYTE *)mr + pPolyTextOutW->aemrtext[i].offDx);
	}
	PolyTextOutW(hdc, polytextW, pPolyTextOutW->cStrings);
	HeapFree(GetProcessHeap(), 0, polytextW);

	SetWorldTransform(hdc, &xformOld);
	SetGraphicsMode(hdc, gModeOld);
	break;
    }

    case EMR_FILLRGN:
    {
	const EMRFILLRGN *pFillRgn = (const EMRFILLRGN *)mr;
	const SIZE_T cbFixed = FIELD_OFFSET(EMRFILLRGN, RgnData);
	HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRFILLRGN, ihBrush), cbFixed);
	const RGNDATA *pData;
	HRGN hRgn;

	if (!slot) break;
	pData = emr_region_data(mr, cbFixed, &pFillRgn->cbRgnData);
	if (!pData) break;
	hRgn = ExtCreateRegion(NULL, pFillRgn->cbRgnData, pData);
	FillRgn(hdc, hRgn, *slot);
	DeleteObject(hRgn);
	break;
    }

    case EMR_FRAMERGN:
    {
	const EMRFRAMERGN *pFrameRgn = (const EMRFRAMERGN *)mr;
	const SIZE_T cbFixed = FIELD_OFFSET(EMRFRAMERGN, RgnData);
	HGDIOBJ *slot = emr_object_slot(handletable, handles, mr, FIELD_OFFSET(EMRFRAMERGN, ihBrush), cbFixed);
	const RGNDATA *pData;
	HRGN hRgn;

	if (!slot) break;
	pData = emr_region_data(mr, cbFixed, &pFrameRgn->cbRgnData);
	if (!pData) break;
	hRgn = ExtCreateRegion(NULL, pFrameRgn->cbRgnData, pData);
	FrameRgn(hdc,
		 hRgn,
		 *slot,
		 pFrameRgn->szlStroke.cx,
		 pFrameRgn->szlStroke.cy);
	DeleteObject(hRgn);
	break;
    }

    case EMR_INVERTRGN:
    {
	const EMRINVERTRGN *pInvertRgn = (const EMRINVERTRGN *)mr;
	const RGNDATA *pData = emr_region_data(mr, FIELD_OFFSET(EMRINVERTRGN, RgnData), &pInvertRgn->cbRgnData);
	HRGN hRgn;

	if (!pData) break;
	hRgn = ExtCreateRegion(NULL, pInvertRgn->cbRgnData, pData);
	InvertRgn(hdc, hRgn);
	DeleteObject(hRgn);
	break;
    }

    case EMR_PAINTRGN:
    {
	const EMRPAINTRGN *pPaintRgn = (const EMRPAINTRGN *)mr;
	const RGNDATA *pData = emr_region_data(mr, FIELD_OFFSET(EMRPAINTRGN, RgnData), &pPaintRgn->cbRgnData);
	HRGN hRgn;

	if (!pData) break;
	hRgn = ExtCreateRegion(NULL, pPaintRgn->cbRgnData, pData);
	PaintRgn(hdc, hRgn);
	DeleteObject(hRgn);
	break;
    }

    case EMR_SETTEXTJUSTIFICATION:
    {
	const EMRSETTEXTJUSTIFICATION *pSetTextJust = (const EMRSETTEXTJUSTIFICATION *)mr;
	SetTextJustification(hdc, pSetTextJust->nBreakExtra, pSetTextJust->nBreakCount);
	break;
    }

    case EMR_SETLAYOUT:
    {
	const EMRSETLAYOUT *pSetLayout = (const EMRSETLAYOUT *)mr;
	SetLayout(hdc, pSetLayout->iMode);
	break;
    }

    case EMR_GRADIENTFILL:
    {
        EMRGRADIENTFILL *grad = (EMRGRADIENTFILL *)mr;
        if (!emr_gradient_valid( grad )) break;
        GdiGradientFill( hdc, grad->Ver, grad->nVer, grad->Ver + grad->nVer,
                         grad->nTri, grad->ulMode );
        break;
    }

    case EMR_DRAWESCAPE:
    {
        PEMRESCAPE pemr = (PEMRESCAPE)mr;
        if (!emr_escape_valid( mr, NULL )) break;
        DrawEscape( hdc, pemr->iEsc, pemr->cjIn, (LPCSTR)pemr->Data );
        break;
    }

    case EMR_EXTESCAPE:
    {
        PEMRESCAPE pemr = (PEMRESCAPE)mr;
        if (!emr_escape_valid( mr, NULL )) break;
        ExtEscape( hdc, pemr->iEsc, pemr->cjIn, (LPCSTR)pemr->Data, 0, NULL );
        break;
    }

    case EMR_NAMEDESCAPE:
    {
        PEMRNAMEDESCAPE pemr = (PEMRNAMEDESCAPE)mr;
        const WCHAR *driver;

        if (!emr_escape_valid( mr, &driver )) break;
        NamedEscape( hdc, (PWCHAR)driver, pemr->iEsc, pemr->cjIn, (LPSTR)pemr->Data, 0, NULL );
        break;
    }

    case EMR_GLSRECORD:
    case EMR_GLSBOUNDEDRECORD:
    case EMR_STARTDOC:
    case EMR_SMALLTEXTOUT:
    case EMR_FORCEUFIMAPPING:
    case EMR_COLORCORRECTPALETTE:
    case EMR_SETICMPROFILEA:
    case EMR_SETICMPROFILEW:
    case EMR_TRANSPARENTBLT:
    case EMR_SETLINKEDUFI:
    case EMR_COLORMATCHTOTARGETW:
    case EMR_CREATECOLORSPACEW:

    default:
      /* From docs: If PlayEnhMetaFileRecord doesn't recognize a
                    record then ignore and return TRUE. */
      FIXME("type %d is unimplemented\n", type);
      break;
    }
  tmprc.left = tmprc.top = 0;
  tmprc.right = tmprc.bottom = 1000;
  LPtoDP(hdc, (POINT*)&tmprc, 2);
  TRACE("L:0,0 - 1000,1000 -> D:%s\n", wine_dbgstr_rect(&tmprc));

  return TRUE;
}

/*****************************************************************************
 *
 *        EnumEnhMetaFile  (GDI32.@)
 *
 *  Walk an enhanced metafile, calling a user-specified function _EnhMetaFunc_
 *  for each
 *  record. Returns when either every record has been used or
 *  when _EnhMetaFunc_ returns FALSE.
 *
 *
 * RETURNS
 *  TRUE if every record is used, FALSE if any invocation of _EnhMetaFunc_
 *  returns FALSE.
 *
 * BUGS
 *   Ignores rect.
 *
 * NOTES
 *   This function behaves differently in Win9x and WinNT.
 *
 *   In WinNT, the DC's world transform is updated as the EMF changes
 *    the Window/Viewport Extent and Origin or its world transform.
 *    The actual Window/Viewport Extent and Origin are left untouched.
 *
 *   In Win9x, the DC is left untouched, and PlayEnhMetaFileRecord
 *    updates the scaling itself but only just before a record that
 *    writes anything to the DC.
 *
 *   I'm not sure where the data (enum_emh_data) is stored in either
 *    version. For this implementation, it is stored before the handle
 *    table, but it could be stored in the DC, in the EMF handle or in
 *    TLS.
 *             MJM  5 Oct 2002
 */
BOOL WINAPI EnumEnhMetaFile(
     HDC hdc,                /* [in] device context to pass to _EnhMetaFunc_ */
     HENHMETAFILE hmf,       /* [in] EMF to walk */
     ENHMFENUMPROC callback, /* [in] callback function */
     LPVOID data,            /* [in] optional data for callback function */
     const RECT *lpRect      /* [in] bounding rectangle for rendered metafile */
    )
{
    BOOL ret;
    ENHMETAHEADER *emh;
    ENHMETARECORD *emr;
    DWORD offset;
    UINT i;
    HANDLETABLE *ht;
    INT savedMode = 0;
    XFORM savedXform;
    HPEN hPen = NULL;
    HBRUSH hBrush = NULL;
    HFONT hFont = NULL;
    HRGN hRgn = NULL;
    enum_emh_data *info;
    SIZE vp_size, win_size;
    POINT vp_org, win_org;
    INT mapMode = MM_TEXT, old_align = 0, old_rop2 = 0, old_arcdir = 0, old_polyfill = 0, old_stretchblt = 0;
    COLORREF old_text_color = 0, old_bk_color = 0;

    if(!lpRect && hdc)
    {
	SetLastError(ERROR_INVALID_PARAMETER);
	return FALSE;
    }

    emh = EMF_GetEnhMetaHeader(hmf);
    if(!emh) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    /* The table always has the entry of the metafile itself, whatever the header says */
    info = HeapAlloc( GetProcessHeap(), 0,
		    sizeof (enum_emh_data) + sizeof(HANDLETABLE) * max(emh->nHandles, 1) );
    if(!info)
    {
	SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	return FALSE;
    }
    info->state.mode = MM_TEXT;
    info->state.wndOrgX = 0;
    info->state.wndOrgY = 0;
    info->state.wndExtX = 1;
    info->state.wndExtY = 1;
    info->state.vportOrgX = 0;
    info->state.vportOrgY = 0;
    info->state.vportExtX = 1;
    info->state.vportExtY = 1;
    info->state.world_transform.eM11 = info->state.world_transform.eM22 = 1;
    info->state.world_transform.eM12 = info->state.world_transform.eM21 = 0;
    info->state.world_transform.eDx  = info->state.world_transform.eDy =  0;

    info->state.next = NULL;
    info->save_level = 0;
    info->saved_state = NULL;
    info->dc_level = 0;
    info->init_transform = info->state.world_transform;

    ht = (HANDLETABLE*) &info[1];
    ht->objectHandle[0] = hmf;
    for(i = 1; i < emh->nHandles; i++)
        ht->objectHandle[i] = NULL;

    if(hdc && !is_meta_dc( hdc ))
    {
        /* The records and the callback may save the DC without restoring it. A metafile
           that restores levels it has not saved is played on the caller's levels alone. */
        if (!EMF_RestoresCallerLevels(emh))
            info->dc_level = SaveDC(hdc);

	savedMode = SetGraphicsMode(hdc, GM_ADVANCED);
	GetWorldTransform(hdc, &savedXform);
        GetViewportExtEx(hdc, &vp_size);
        GetWindowExtEx(hdc, &win_size);
        GetViewportOrgEx(hdc, &vp_org);
        GetWindowOrgEx(hdc, &win_org);
        mapMode = GetMapMode(hdc);

	/* save DC */
	hPen = GetCurrentObject(hdc, OBJ_PEN);
	hBrush = GetCurrentObject(hdc, OBJ_BRUSH);
	hFont = GetCurrentObject(hdc, OBJ_FONT);

        hRgn = CreateRectRgn(0, 0, 0, 0);
        if (!GetClipRgn(hdc, hRgn))
        {
            DeleteObject(hRgn);
            hRgn = 0;
        }

        old_text_color = SetTextColor(hdc, RGB(0,0,0));
        old_bk_color = SetBkColor(hdc, RGB(0xff, 0xff, 0xff));
        old_align = SetTextAlign(hdc, 0);
        old_rop2 = SetROP2(hdc, R2_COPYPEN);
        old_arcdir = SetArcDirection(hdc, AD_COUNTERCLOCKWISE);
        old_polyfill = SetPolyFillMode(hdc, ALTERNATE);
        old_stretchblt = SetStretchBltMode(hdc, BLACKONWHITE);

        if (!IS_WIN9X() )
        {
            /* WinNT combines the vp/win ext/org info into a transform */
            double xscale, yscale;
            xscale = (double)vp_size.cx / (double)win_size.cx;
            yscale = (double)vp_size.cy / (double)win_size.cy;
            info->init_transform.eM11 = xscale;
            info->init_transform.eM12 = 0.0;
            info->init_transform.eM21 = 0.0;
            info->init_transform.eM22 = yscale;
            info->init_transform.eDx  = (double)vp_org.x - xscale * (double)win_org.x;
            info->init_transform.eDy  = (double)vp_org.y - yscale * (double)win_org.y;

            CombineTransform(&info->init_transform, &savedXform, &info->init_transform);
        }

        if ( lpRect && WIDTH(emh->rclFrame) && HEIGHT(emh->rclFrame) )
        {
            double xSrcPixSize, ySrcPixSize, xscale, yscale;
            XFORM xform;

            TRACE("rect: %s. rclFrame: (%d,%d)-(%d,%d)\n", wine_dbgstr_rect(lpRect),
               emh->rclFrame.left, emh->rclFrame.top, emh->rclFrame.right,
               emh->rclFrame.bottom);

            xSrcPixSize = (double) emh->szlMillimeters.cx / emh->szlDevice.cx;
            ySrcPixSize = (double) emh->szlMillimeters.cy / emh->szlDevice.cy;
            xscale = (double) WIDTH(*lpRect) * 100.0 /
                     WIDTH(emh->rclFrame) * xSrcPixSize;
            yscale = (double) HEIGHT(*lpRect) * 100.0 /
                     HEIGHT(emh->rclFrame) * ySrcPixSize;
            TRACE("xscale = %f, yscale = %f\n", xscale, yscale);

            xform.eM11 = xscale;
            xform.eM12 = 0;
            xform.eM21 = 0;
            xform.eM22 = yscale;
            xform.eDx = (double) lpRect->left - (double) WIDTH(*lpRect) / WIDTH(emh->rclFrame) * emh->rclFrame.left;
            xform.eDy = (double) lpRect->top - (double) HEIGHT(*lpRect) / HEIGHT(emh->rclFrame) * emh->rclFrame.top;

            CombineTransform(&info->init_transform, &xform, &info->init_transform);
        }

        /* WinNT resets the current vp/win org/ext */
        if ( !IS_WIN9X() )
        {
            SetMapMode(hdc, MM_TEXT);
            SetWindowOrgEx(hdc, 0, 0, NULL);
            SetViewportOrgEx(hdc, 0, 0, NULL);
            EMF_Update_MF_Xform(hdc, info);
        }
    }

    ret = TRUE;
    offset = 0;
    while(ret && offset < emh->nBytes)
    {
	emr = (ENHMETARECORD *)((char *)emh + offset);

        if (emh->nBytes - offset < sizeof(EMR) ||
            emr->nSize < sizeof(EMR) ||
            emr->nSize > emh->nBytes - offset)
        {
            WARN("record truncated\n");
            break;
        }

        /* In Win9x mode we update the xform if the record will produce output */
        if (hdc && IS_WIN9X() && emr_produces_output(emr->iType))
            EMF_Update_MF_Xform(hdc, info);

	TRACE("Calling EnumFunc with record %s, size %d\n", get_emr_name(emr->iType), emr->nSize);
	ret = (*callback)(hdc, ht, emr, emh->nHandles, (LPARAM)data);
	offset += emr->nSize;
    }

    if (info->dc_level)
    {
        if (!ret)
        {
            /* the callback stopped: back to the state before the playback, or one level
               back if it has removed that one itself */
            if (!RestoreDC(hdc, info->dc_level))
                RestoreDC(hdc, -1);
        }
        else
        {
            if ((INT)GetDCDWord(hdc, GdiGetEMFRestorDc, 0) <= info->dc_level)
                ret = FALSE; /* the callback has restored the saved state itself */

            /* one level only: saves left open by the playback stay open */
            RestoreDC(hdc, -1);
        }
        DeleteObject(hRgn);
    }
    else if (hdc && !is_meta_dc( hdc ))
    {
        /* no saved level: put the state back piece by piece */
        SetStretchBltMode(hdc, old_stretchblt);
        SetPolyFillMode(hdc, old_polyfill);
        SetArcDirection(hdc, old_arcdir);
        SetROP2(hdc, old_rop2);
        SetTextAlign(hdc, old_align);
        SetBkColor(hdc, old_bk_color);
        SetTextColor(hdc, old_text_color);

	/* restore DC */
	SelectObject(hdc, hBrush);
	SelectObject(hdc, hPen);
	SelectObject(hdc, hFont);
        ExtSelectClipRgn(hdc, hRgn, RGN_COPY);
        DeleteObject(hRgn);

	SetWorldTransform(hdc, &savedXform);
	if (savedMode)
	    SetGraphicsMode(hdc, savedMode);
        SetMapMode(hdc, mapMode);
        SetWindowOrgEx(hdc, win_org.x, win_org.y, NULL);
        SetWindowExtEx(hdc, win_size.cx, win_size.cy, NULL);
        SetViewportOrgEx(hdc, vp_org.x, vp_org.y, NULL);
        SetViewportExtEx(hdc, vp_size.cx, vp_size.cy, NULL);
    }

    for(i = 1; i < emh->nHandles; i++) /* Don't delete element 0 (hmf) */
        if( (ht->objectHandle)[i] )
	    DeleteObject( (ht->objectHandle)[i] );

    while (info->saved_state)
    {
        EMF_dc_state *state = info->saved_state;
        info->saved_state = info->saved_state->next;
        HeapFree( GetProcessHeap(), 0, state );
    }
    HeapFree( GetProcessHeap(), 0, info );
    return ret;
}

static INT CALLBACK EMF_PlayEnhMetaFileCallback(HDC hdc, HANDLETABLE *ht,
						const ENHMETARECORD *emr,
						INT handles, LPARAM data)
{
    return PlayEnhMetaFileRecord(hdc, ht, emr, handles);
}

/**************************************************************************
 *    PlayEnhMetaFile  (GDI32.@)
 *
 *    Renders an enhanced metafile into a specified rectangle *lpRect
 *    in device context hdc.
 *
 * RETURNS
 *    Success: TRUE
 *    Failure: FALSE
 */
BOOL WINAPI PlayEnhMetaFile(
       HDC hdc,           /* [in] DC to render into */
       HENHMETAFILE hmf,  /* [in] metafile to render */
       const RECT *lpRect /* [in] rectangle to place metafile inside */
      )
{
    return EnumEnhMetaFile(hdc, hmf, EMF_PlayEnhMetaFileCallback, NULL, lpRect);
}

/*****************************************************************************
 *  DeleteEnhMetaFile (GDI32.@)
 *
 *  Deletes an enhanced metafile and frees the associated storage.
 */
BOOL WINAPI DeleteEnhMetaFile(HENHMETAFILE hmf)
{
    return EMF_Delete_HENHMETAFILE( hmf );
}

/*****************************************************************************
 *  CopyEnhMetaFileA (GDI32.@)
 *
 * Duplicate an enhanced metafile.
 *
 *
 */
HENHMETAFILE WINAPI CopyEnhMetaFileA(
    HENHMETAFILE hmfSrc,
    LPCSTR file)
{
    ENHMETAHEADER *emrSrc = EMF_GetEnhMetaHeader( hmfSrc ), *emrDst;
    HENHMETAFILE hmfDst;

    if(!emrSrc) return FALSE;
    if (!file) {
        emrDst = HeapAlloc( GetProcessHeap(), 0, emrSrc->nBytes );
	memcpy( emrDst, emrSrc, emrSrc->nBytes );
	hmfDst = EMF_Create_HENHMETAFILE( emrDst, emrSrc->nBytes, FALSE );
	if (!hmfDst)
		HeapFree( GetProcessHeap(), 0, emrDst );
    } else {
        HANDLE hFile;
        DWORD w;
        hFile = CreateFileA( file, GENERIC_WRITE | GENERIC_READ, 0,
			     NULL, CREATE_ALWAYS, 0, 0);
	WriteFile( hFile, emrSrc, emrSrc->nBytes, &w, NULL);
	CloseHandle( hFile );
	/* Reopen file for reading only, so that apps can share
	   read access to the file while hmf is still valid */
        hFile = CreateFileA( file, GENERIC_READ, FILE_SHARE_READ,
			     NULL, OPEN_EXISTING, 0, 0);
	if(hFile == INVALID_HANDLE_VALUE) {
	    ERR("Can't reopen emf for reading\n");
	    return 0;
	}
	hmfDst = EMF_GetEnhMetaFile( hFile );
        CloseHandle( hFile );
    }
    return hmfDst;
}

/*****************************************************************************
 *  CopyEnhMetaFileW (GDI32.@)
 *
 * See CopyEnhMetaFileA.
 *
 *
 */
HENHMETAFILE WINAPI CopyEnhMetaFileW(
    HENHMETAFILE hmfSrc,
    LPCWSTR file)
{
    ENHMETAHEADER *emrSrc = EMF_GetEnhMetaHeader( hmfSrc ), *emrDst;
    HENHMETAFILE hmfDst;

    if(!emrSrc) return FALSE;
    if (!file) {
        emrDst = HeapAlloc( GetProcessHeap(), 0, emrSrc->nBytes );
	memcpy( emrDst, emrSrc, emrSrc->nBytes );
	hmfDst = EMF_Create_HENHMETAFILE( emrDst, emrSrc->nBytes, FALSE );
	if (!hmfDst)
		HeapFree( GetProcessHeap(), 0, emrDst );
    } else {
        HANDLE hFile;
        DWORD w;
        hFile = CreateFileW( file, GENERIC_WRITE | GENERIC_READ, 0,
			     NULL, CREATE_ALWAYS, 0, 0);
	WriteFile( hFile, emrSrc, emrSrc->nBytes, &w, NULL);
	CloseHandle( hFile );
	/* Reopen file for reading only, so that apps can share
	   read access to the file while hmf is still valid */
        hFile = CreateFileW( file, GENERIC_READ, FILE_SHARE_READ,
			     NULL, OPEN_EXISTING, 0, 0);
	if(hFile == INVALID_HANDLE_VALUE) {
	    ERR("Can't reopen emf for reading\n");
	    return 0;
	}
	hmfDst = EMF_GetEnhMetaFile( hFile );
        CloseHandle( hFile );
    }
    return hmfDst;
}


/* Struct to be used to be passed in the LPVOID parameter for cbEnhPaletteCopy */
typedef struct tagEMF_PaletteCopy
{
   UINT cEntries;
   LPPALETTEENTRY lpPe;
} EMF_PaletteCopy;

/***************************************************************
 * Find the EMR_EOF record and then use it to find the
 * palette entries for this enhanced metafile.
 * The lpData is actually a pointer to an EMF_PaletteCopy struct
 * which contains the max number of elements to copy and where
 * to copy them to.
 *
 * NOTE: To be used by GetEnhMetaFilePaletteEntries only!
 */
static INT CALLBACK cbEnhPaletteCopy( HDC a,
                               HANDLETABLE *b,
                               const ENHMETARECORD *lpEMR,
                               INT c,
                               LPARAM lpData )
{

  if ( lpEMR->iType == EMR_EOF )
  {
    const EMREOF *lpEof = (const EMREOF *)lpEMR;
    EMF_PaletteCopy* info = (EMF_PaletteCopy*)lpData;
    DWORD dwNumPalToCopy;

    if ( lpEMR->nSize < sizeof(*lpEof) ) return FALSE;
    dwNumPalToCopy = min( lpEof->nPalEntries, info->cEntries );
    /* Without the palette the caller sees that nothing was copied */
    if ( dwNumPalToCopy && !emr_array_fits( lpEMR, lpEof->offPalEntries, dwNumPalToCopy, sizeof(PALETTEENTRY) ) )
        return FALSE;

    TRACE( "copying 0x%08x palettes\n", dwNumPalToCopy );

    memcpy( info->lpPe, (LPCSTR)lpEof + lpEof->offPalEntries,
            sizeof( *(info->lpPe) ) * dwNumPalToCopy );

    /* Update the passed data as a return code */
    info->lpPe     = NULL; /* Palettes were copied! */
    info->cEntries = dwNumPalToCopy;

    return FALSE; /* That's all we need */
  }

  return TRUE;
}

/*****************************************************************************
 *  GetEnhMetaFilePaletteEntries (GDI32.@)
 *
 *  Copy the palette and report size
 *
 *  BUGS: Error codes (SetLastError) are not set on failures
 */
UINT WINAPI GetEnhMetaFilePaletteEntries( HENHMETAFILE hEmf,
					  UINT cEntries,
					  LPPALETTEENTRY lpPe )
{
  ENHMETAHEADER* enhHeader = EMF_GetEnhMetaHeader( hEmf );
  EMF_PaletteCopy infoForCallBack;

  TRACE( "(%p,%d,%p)\n", hEmf, cEntries, lpPe );

  if (!enhHeader) return 0;

  /* First check if there are any palettes associated with
     this metafile. */
  if ( enhHeader->nPalEntries == 0 ) return 0;

  /* Is the user requesting the number of palettes? */
  if ( lpPe == NULL ) return enhHeader->nPalEntries;

  /* Copy cEntries worth of PALETTEENTRY structs into the buffer */
  infoForCallBack.cEntries = cEntries;
  infoForCallBack.lpPe     = lpPe;

  if ( !EnumEnhMetaFile( 0, hEmf, cbEnhPaletteCopy,
                         &infoForCallBack, 0 ) )
      return GDI_ERROR;

  /* Verify that the callback executed correctly */
  if ( infoForCallBack.lpPe != NULL )
  {
     /* Callback proc had error! */
     ERR( "cbEnhPaletteCopy didn't execute correctly\n" );
     return GDI_ERROR;
  }

  return infoForCallBack.cEntries;
}

/******************************************************************
 *             extract_emf_from_comment
 *
 * If the WMF was created by GetWinMetaFileBits, then extract the
 * original EMF that is stored in MFCOMMENT chunks.
 */
static HENHMETAFILE extract_emf_from_comment( const BYTE *buf, UINT mf_size )
{
    METAHEADER *mh = (METAHEADER *)buf;
    METARECORD *mr;
    emf_in_wmf_comment *chunk;
    WORD checksum = 0;
    DWORD size = 0, remaining = 0, chunks = 0;
    /* A comment record without the bytes of the chunk */
    const UINT fixed = FIELD_OFFSET(METARECORD, rdParm[2]) + FIELD_OFFSET(emf_in_wmf_comment, emf_data);
    BYTE *emf_bits = NULL, *ptr = NULL;
    UINT offset;
    HENHMETAFILE emf = NULL;

    if (mf_size < sizeof(*mh)) return NULL;

    for (offset = mh->mtHeaderSize * 2; offset < mf_size; offset += (mr->rdSize * 2))
    {
	mr = (METARECORD *)((char *)mh + offset);
        chunk = (emf_in_wmf_comment *)(mr->rdParm + 2);

        /* The record holds its fields and lies inside the metafile */
        if (mf_size - offset < fixed || mr->rdSize < fixed / 2 || mr->rdSize > (mf_size - offset) / 2) goto done;
        if (mr->rdFunction != META_ESCAPE || mr->rdParm[0] != MFCOMMENT) goto done;
        if (chunk->magic != WMFC_MAGIC) goto done;

        if (!emf_bits)
        {
            size = remaining = chunk->emf_size;
            chunks = chunk->num_chunks;
            emf_bits = ptr = HeapAlloc( GetProcessHeap(), 0, size );
            if (!emf_bits) goto done;
        }
        if (chunk->chunk_size > remaining || chunk->chunk_size > mr->rdSize * 2 - fixed) goto done;
        remaining -= chunk->chunk_size;
        if (chunk->remaining_size != remaining) goto done;
        memcpy( ptr, chunk->emf_data, chunk->chunk_size );
        ptr += chunk->chunk_size;
        if (--chunks == 0) break;
    }

    /* All of the original must be there */
    if (!emf_bits || remaining) goto done;

    for (offset = 0; offset < mf_size / 2; offset++)
        checksum += *((WORD *)buf + offset);
    if (checksum) goto done;

    emf = SetEnhMetaFileBits( size, emf_bits );

done:
    HeapFree( GetProcessHeap(), 0, emf_bits );
    return emf;
}

typedef struct wmf_in_emf_comment
{
    DWORD ident;
    DWORD iComment;
    DWORD nVersion;
    DWORD nChecksum;
    DWORD fFlags;
    DWORD cbWinMetaFile;
} wmf_in_emf_comment;

/******************************************************************
 *         SetWinMetaFileBits   (GDI32.@)
 *
 *         Translate from old style to new style.
 *
 */
HENHMETAFILE WINAPI SetWinMetaFileBits(UINT cbBuffer, const BYTE *lpbBuffer, HDC hdcRef,
                                       const METAFILEPICT *lpmfp)
{
    static const WCHAR szDisplayW[] = { 'D','I','S','P','L','A','Y','\0' };
    HMETAFILE hmf = NULL;
    HENHMETAFILE ret = NULL;
    HDC hdc = NULL, hdcdisp = NULL;
    RECT rc, *prcFrame = NULL;
    LONG mm, xExt, yExt;
    INT horzsize, vertsize, horzres, vertres;

    TRACE("(%d, %p, %p, %p)\n", cbBuffer, lpbBuffer, hdcRef, lpmfp);

    hmf = SetMetaFileBitsEx(cbBuffer, lpbBuffer);
    if(!hmf)
    {
        WARN("SetMetaFileBitsEx failed\n");
        return NULL;
    }

    ret = extract_emf_from_comment( lpbBuffer, cbBuffer );
    if (ret) return ret;

    if(!hdcRef)
        hdcRef = hdcdisp = CreateDCW(szDisplayW, NULL, NULL, NULL);

    if (lpmfp)
    {
        TRACE("mm = %d %dx%d\n", lpmfp->mm, lpmfp->xExt, lpmfp->yExt);

        mm = lpmfp->mm;
        xExt = lpmfp->xExt;
        yExt = lpmfp->yExt;
    }
    else
    {
        TRACE("lpmfp == NULL\n");

        /* Use the whole device surface */
        mm = MM_ANISOTROPIC;
        xExt = 0;
        yExt = 0;
    }

    if (mm == MM_ISOTROPIC || mm == MM_ANISOTROPIC)
    {
        if (xExt < 0 || yExt < 0)
        {
          /* Use the whole device surface */
          xExt = 0;
          yExt = 0;
        }

        /* Use the x and y extents as the frame box */
        if (xExt && yExt)
        {
            rc.left = rc.top = 0;
            rc.right = xExt;
            rc.bottom = yExt;
            prcFrame = &rc;
        }
    }

    if(!(hdc = CreateEnhMetaFileW(hdcRef, NULL, prcFrame, NULL)))
    {
        ERR("CreateEnhMetaFile failed\n");
        goto end;
    }

    /*
     * Write the original METAFILE into the enhanced metafile.
     * It is encapsulated in a GDICOMMENT_WINDOWS_METAFILE record.
     */
    if (mm != MM_TEXT)
    {
        wmf_in_emf_comment *mfcomment;
        UINT mfcomment_size;

        mfcomment_size = sizeof (*mfcomment) + cbBuffer;
        mfcomment = HeapAlloc(GetProcessHeap(), 0, mfcomment_size);
        if (mfcomment)
        {
            mfcomment->ident = GDICOMMENT_IDENTIFIER;
            mfcomment->iComment = GDICOMMENT_WINDOWS_METAFILE;
            mfcomment->nVersion = 0x00000300;
            mfcomment->nChecksum = 0; /* FIXME */
            mfcomment->fFlags = 0;
            mfcomment->cbWinMetaFile = cbBuffer;
            memcpy(&mfcomment[1], lpbBuffer, cbBuffer);
            GdiComment(hdc, mfcomment_size, (BYTE*) mfcomment);
            HeapFree(GetProcessHeap(), 0, mfcomment);
        }
        SetMapMode(hdc, mm);
    }


    horzsize = GetDeviceCaps(hdcRef, HORZSIZE);
    vertsize = GetDeviceCaps(hdcRef, VERTSIZE);
    horzres = GetDeviceCaps(hdcRef, HORZRES);
    vertres = GetDeviceCaps(hdcRef, VERTRES);

    if (!xExt || !yExt)
    {
        /* Use the whole device surface */
       xExt = horzres;
       yExt = vertres;
    }
    else
    {
        xExt = MulDiv(xExt, horzres, 100 * horzsize);
        yExt = MulDiv(yExt, vertres, 100 * vertsize);
    }

    /* set the initial viewport:window ratio as 1:1 */
    SetViewportExtEx(hdc, xExt, yExt, NULL);
    SetWindowExtEx(hdc,   xExt, yExt, NULL);

    PlayMetaFile(hdc, hmf);

    ret = CloseEnhMetaFile(hdc);
end:
    if (hdcdisp) DeleteDC(hdcdisp);
    DeleteMetaFile(hmf);
    return ret;
}
