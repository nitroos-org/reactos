/*
 * PROJECT:         ReactOS VGA display driver
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            win32ss/drivers/displays/vga/objects/bitblt.c
 * PURPOSE:
 * PROGRAMMERS:
 */

#include <vgaddi.h>

#include "bitblt.h"

typedef BOOL (*PFN_VGABlt)(SURFOBJ*, SURFOBJ*, XLATEOBJ*, RECTL*, POINTL*);
typedef BOOL  (APIENTRY *PBLTRECTFUNC)(SURFOBJ* OutputObj,
                                       SURFOBJ* InputObj,
                                       SURFOBJ* Mask,
                                       XLATEOBJ* ColorTranslation,
                                       RECTL* OutputRect,
                                       POINTL* InputPoint,
                                       POINTL* MaskOrigin,
                                       BRUSHOBJ* Brush,
                                       POINTL* BrushOrigin,
                                       ROP4 Rop4);

static BOOL FASTCALL VGADDI_IntersectRect(
    OUT RECTL* prcDst,
    IN RECTL* prcSrc1,
    IN RECTL* prcSrc2)
{
    static const RECTL rclEmpty = { 0, 0, 0, 0 };

    prcDst->left  = max(prcSrc1->left, prcSrc2->left);
    prcDst->right = min(prcSrc1->right, prcSrc2->right);

    if (prcDst->left < prcDst->right)
    {
        prcDst->top    = max(prcSrc1->top, prcSrc2->top);
        prcDst->bottom = min(prcSrc1->bottom, prcSrc2->bottom);

        if (prcDst->top < prcDst->bottom) return(TRUE);
    }

    *prcDst = rclEmpty;

    return FALSE;
}

/* A bitmap whose pixels can be read and written one by one */
static BOOL
VGADDI_IsPlainFormat(
    IN ULONG Format)
{
    return Format == BMF_1BPP || Format == BMF_4BPP || Format == BMF_8BPP ||
           Format == BMF_16BPP || Format == BMF_24BPP || Format == BMF_32BPP;
}

static ULONG
VGADDI_GetPixel(
    IN const UCHAR *Line,
    IN ULONG Format,
    IN LONG x)
{
    switch (Format)
    {
        case BMF_1BPP:
            return (Line[x >> 3] >> (7 - (x & 7))) & 1;
        case BMF_4BPP:
            return (x & 1) ? (Line[x >> 1] & 0x0F) : (Line[x >> 1] >> 4);
        case BMF_8BPP:
            return Line[x];
        case BMF_16BPP:
            return ((const USHORT*)Line)[x];
        case BMF_24BPP:
            Line += x * 3;
            return Line[0] | (Line[1] << 8) | (Line[2] << 16);
        default:
            return ((const ULONG*)Line)[x];
    }
}

static VOID
VGADDI_PutPixel(
    IN UCHAR *Line,
    IN ULONG Format,
    IN LONG x,
    IN ULONG Color)
{
    switch (Format)
    {
        case BMF_1BPP:
            Line += x >> 3;
            if (Color & 1)
                *Line |= 0x80 >> (x & 7);
            else
                *Line &= ~(0x80 >> (x & 7));
            break;
        case BMF_4BPP:
            Line += x >> 1;
            *Line = (x & 1) ? ((*Line & 0xF0) | (Color & 0x0F)) : ((*Line & 0x0F) | ((Color & 0x0F) << 4));
            break;
        case BMF_8BPP:
            Line[x] = (UCHAR)Color;
            break;
        case BMF_16BPP:
            ((USHORT*)Line)[x] = (USHORT)Color;
            break;
        case BMF_24BPP:
            Line += x * 3;
            Line[0] = (UCHAR)Color;
            Line[1] = (UCHAR)(Color >> 8);
            Line[2] = (UCHAR)(Color >> 16);
            break;
        default:
            ((ULONG*)Line)[x] = Color;
            break;
    }
}

/* The part of a copy that is on both surfaces */
static BOOL
VGADDI_ClipCopy(
    IN SURFOBJ *Dest,
    IN SURFOBJ *Source,
    IN RECTL *DestRect,
    IN POINTL *SourcePoint,
    OUT RECTL *Rect,
    OUT POINTL *Point)
{
    LONG Left = max(0, max(-DestRect->left, -SourcePoint->x));
    LONG Top = max(0, max(-DestRect->top, -SourcePoint->y));

    Rect->left = DestRect->left + Left;
    Rect->top = DestRect->top + Top;
    Point->x = SourcePoint->x + Left;
    Point->y = SourcePoint->y + Top;
    Rect->right = min(min(DestRect->right, Dest->sizlBitmap.cx), Rect->left + Source->sizlBitmap.cx - Point->x);
    Rect->bottom = min(min(DestRect->bottom, Dest->sizlBitmap.cy), Rect->top + Source->sizlBitmap.cy - Point->y);
    return Rect->left < Rect->right && Rect->top < Rect->bottom;
}

/* A bitmap of any plain format to the screen */
BOOL
DIBtoVGA(
    IN SURFOBJ *Dest,
    IN SURFOBJ *Source,
    IN XLATEOBJ *ColorTranslation,
    IN RECTL *DestRect,
    IN POINTL *SourcePoint)
{
    BOOL Translate = ColorTranslation && !(ColorTranslation->flXlate & XO_TRIVIAL);
    UCHAR Scan[SCREEN_X];
    ULONG Color, LastColor = 0;
    UCHAR LastIndex = 0;
    BOOL HaveLast = FALSE;
    const UCHAR *Line;
    RECTL Rect;
    POINTL Point;
    LONG x, y, Width;

    if (!VGADDI_IsPlainFormat(Source->iBitmapFormat))
        return FALSE;
    if (!VGADDI_ClipCopy(Dest, Source, DestRect, SourcePoint, &Rect, &Point))
        return TRUE;

    Width = Rect.right - Rect.left;
    for (y = Rect.top; y < Rect.bottom; y++)
    {
        Line = (const UCHAR*)Source->pvScan0 + (LONG_PTR)(Point.y + y - Rect.top) * Source->lDelta;
        for (x = 0; x < Width; x++)
        {
            Color = VGADDI_GetPixel(Line, Source->iBitmapFormat, Point.x + x);
            /* Most pixels have the color of the one before: the nearest of the 16 colors is not looked for again */
            if (!HaveLast || Color != LastColor)
            {
                LastColor = Color;
                LastIndex = (UCHAR)(Translate ? XLATEOBJ_iXlate(ColorTranslation, Color) : Color);
                HaveLast = TRUE;
            }
            Scan[x] = LastIndex;
        }
        vgaWriteScan(Rect.left, y, Width, Scan);
    }
    return TRUE;
}

/* The screen to a bitmap of any plain format */
BOOL
VGAtoDIB(
    IN SURFOBJ *Dest,
    IN SURFOBJ *Source,
    IN XLATEOBJ *ColorTranslation,
    IN RECTL *DestRect,
    IN POINTL *SourcePoint)
{
    BOOL Translate = ColorTranslation && !(ColorTranslation->flXlate & XO_TRIVIAL);
    UCHAR Scan[SCREEN_X];
    ULONG Colors[16];
    UCHAR *Line;
    RECTL Rect;
    POINTL Point;
    LONG x, y, Width;

    if (!VGADDI_IsPlainFormat(Dest->iBitmapFormat))
        return FALSE;
    if (!VGADDI_ClipCopy(Dest, Source, DestRect, SourcePoint, &Rect, &Point))
        return TRUE;

    for (x = 0; x < 16; x++)
        Colors[x] = Translate ? XLATEOBJ_iXlate(ColorTranslation, x) : x;

    Width = Rect.right - Rect.left;
    for (y = Rect.top; y < Rect.bottom; y++)
    {
        Line = (UCHAR*)Dest->pvScan0 + (LONG_PTR)y * Dest->lDelta;
        vgaReadScan(Point.x, Point.y + y - Rect.top, Width, Scan);
        for (x = 0; x < Width; x++)
            VGADDI_PutPixel(Line, Dest->iBitmapFormat, Rect.left + x, Colors[Scan[x] & 0x0F]);
    }
    return TRUE;
}

BOOL
DFBtoVGA(
    IN SURFOBJ *Dest,
    IN SURFOBJ *Source,
    IN XLATEOBJ *ColorTranslation,
    IN RECTL *DestRect,
    IN POINTL *SourcePoint)
{
    /* Do DFBs need color translation?? */
    return FALSE;
}

BOOL
VGAtoDFB(
    IN SURFOBJ *Dest,
    IN SURFOBJ *Source,
    IN XLATEOBJ *ColorTranslation,
    IN RECTL *DestRect,
    IN POINTL *SourcePoint)
{
    /* Do DFBs need color translation?? */
    return FALSE;
}

BOOL
VGAtoVGA(
    IN SURFOBJ *Dest,
    IN SURFOBJ *Source,
    IN XLATEOBJ *ColorTranslation,
    IN RECTL *DestRect,
    IN POINTL *SourcePoint)
{
    UCHAR Scan[SCREEN_X];
    RECTL Rect;
    POINTL Point;
    LONG y, Width, Height;

    if (!VGADDI_ClipCopy(Dest, Source, DestRect, SourcePoint, &Rect, &Point))
        return TRUE;

    Width = Rect.right - Rect.left;
    Height = Rect.bottom - Rect.top;

    /* The two parts may overlap: no line is written before it is read */
    if (Point.y >= Rect.top)
    {
        for (y = 0; y < Height; y++)
        {
            vgaReadScan(Point.x, Point.y + y, Width, Scan);
            vgaWriteScan(Rect.left, Rect.top + y, Width, Scan);
        }
    }
    else
    {
        for (y = Height - 1; y >= 0; y--)
        {
            vgaReadScan(Point.x, Point.y + y, Width, Scan);
            vgaWriteScan(Rect.left, Rect.top + y, Width, Scan);
        }
    }

    return TRUE;
}

BOOL APIENTRY
VGADDI_BltBrush(
    IN SURFOBJ* Dest,
    IN SURFOBJ* Source,
    IN SURFOBJ* MaskSurf,
    IN XLATEOBJ* ColorTranslation,
    IN RECTL* DestRect,
    IN POINTL* SourcePoint,
    IN POINTL* MaskPoint,
    IN BRUSHOBJ* Brush,
    IN POINTL* BrushPoint,
    IN ROP4 Rop4)
{
    UCHAR SolidColor = 0;
    LONG Left;
    LONG Length;
    PUCHAR Video;
    UCHAR Mask;
    INT i, j;
    ULONG RasterOp = VGA_NORMAL;

    /* Punt brush blts to non-device surfaces. */
    if (Dest->iType != STYPE_DEVICE)
        return FALSE;

    /* Punt pattern fills. */
    if ((GET_OPINDEX_FROM_ROP4(Rop4) == GET_OPINDEX_FROM_ROP3(PATCOPY)
         || GET_OPINDEX_FROM_ROP4(Rop4) == GET_OPINDEX_FROM_ROP3(PATINVERT)) &&
        Brush->iSolidColor == 0xFFFFFFFF)
    {
      return FALSE;
    }

    /* Get the brush colour. */
    switch (GET_OPINDEX_FROM_ROP4(Rop4))
    {
        case GET_OPINDEX_FROM_ROP3(PATCOPY): SolidColor = Brush->iSolidColor; break;
        case GET_OPINDEX_FROM_ROP3(PATINVERT): SolidColor = Brush->iSolidColor; RasterOp = VGA_XOR; break;
        case GET_OPINDEX_FROM_ROP3(WHITENESS): SolidColor = 0xF; break;
        case GET_OPINDEX_FROM_ROP3(BLACKNESS): SolidColor = 0x0; break;
        case GET_OPINDEX_FROM_ROP3(DSTINVERT): SolidColor = 0xF; RasterOp = VGA_XOR; break;
    }

    /* Select write mode 3. */
    WRITE_PORT_UCHAR((PUCHAR)GRA_I, 0x05);
    WRITE_PORT_UCHAR((PUCHAR)GRA_D, 0x03);

    /* Setup set/reset register. */
    WRITE_PORT_UCHAR((PUCHAR)GRA_I, 0x00);
    WRITE_PORT_UCHAR((PUCHAR)GRA_D, (UCHAR)SolidColor);

    /* Enable writes to all pixels. */
    WRITE_PORT_UCHAR((PUCHAR)GRA_I, 0x08);
    WRITE_PORT_UCHAR((PUCHAR)GRA_D, 0xFF);

    /* Set up data rotate. */
    WRITE_PORT_UCHAR((PUCHAR)GRA_I, 0x03);
    WRITE_PORT_UCHAR((PUCHAR)GRA_D, RasterOp);

    /* Fill any pixels on the left which don't fall into a full row of eight. */
    if ((DestRect->left % 8) != 0)
    {
        /* Disable writes to pixels outside of the destination rectangle. */
        Mask = (1 << (8 - (DestRect->left % 8))) - 1;
        if ((DestRect->right - DestRect->left) < (8 - (DestRect->left % 8)))
            Mask &= ~((1 << (8 - (DestRect->right % 8))) - 1);

        /* Write the same color to each pixel. */
        Video = (PUCHAR)vidmem + DestRect->top * 80 + (DestRect->left >> 3);
        for (i = DestRect->top; i < DestRect->bottom; i++, Video += 80)
        {
            (VOID)READ_REGISTER_UCHAR(Video);
            WRITE_REGISTER_UCHAR(Video, Mask);
        }

        /* Have we finished. */
        if ((DestRect->right - DestRect->left) < (8 - (DestRect->left % 8)))
        {
            /* Restore write mode 2. */
            WRITE_PORT_UCHAR((PUCHAR)GRA_I, 0x05);
            WRITE_PORT_UCHAR((PUCHAR)GRA_D, 0x02);

            /* Set up data rotate. */
            WRITE_PORT_UCHAR((PUCHAR)GRA_I, 0x03);
            WRITE_PORT_UCHAR((PUCHAR)GRA_D, 0x00);

            return TRUE;
        }
    }

    /* Fill any whole rows of eight pixels. */
    Left = (DestRect->left + 7) & ~0x7;
    Length = (DestRect->right >> 3) - (Left >> 3);
    for (i = DestRect->top; i < DestRect->bottom; i++)
    {
        Video = (PUCHAR)vidmem + i * 80 + (Left >> 3);
        for (j = 0; j < Length; j++, Video++)
        {
#if 0
            (VOID)READ_REGISTER_UCHAR(Video);
            WRITE_REGISTER_UCHAR(Video, 0xFF);
#else
            char volatile Temp = *Video;
            Temp |= 0;
            *Video = 0xFF;
#endif
        }
    }

    /* Fill any pixels on the right which don't fall into a complete row. */
    if ((DestRect->right % 8) != 0)
    {
        /* Disable writes to pixels outside the destination rectangle. */
        Mask = ~((1 << (8 - (DestRect->right % 8))) - 1);

        Video = (PUCHAR)vidmem + DestRect->top * 80 + (DestRect->right >> 3);
        for (i = DestRect->top; i < DestRect->bottom; i++, Video += 80)
        {
            (VOID)READ_REGISTER_UCHAR(Video);
            WRITE_REGISTER_UCHAR(Video, Mask);
        }
    }

    /* Restore write mode 2. */
    WRITE_PORT_UCHAR((PUCHAR)GRA_I, 0x05);
    WRITE_PORT_UCHAR((PUCHAR)GRA_D, 0x02);

    /* Set up data rotate. */
    WRITE_PORT_UCHAR((PUCHAR)GRA_I, 0x03);
    WRITE_PORT_UCHAR((PUCHAR)GRA_D, 0x00);

    return TRUE;
}

BOOL APIENTRY
VGADDI_BltSrc(
    IN SURFOBJ* Dest,
    IN SURFOBJ* Source,
    IN SURFOBJ* Mask,
    IN XLATEOBJ* ColorTranslation,
    IN RECTL* DestRect,
    IN POINTL* SourcePoint,
    IN POINTL* MaskOrigin,
    IN BRUSHOBJ* Brush,
    IN POINTL* BrushOrigin,
    IN ROP4 Rop4)
{
    PFN_VGABlt BltOperation;
    ULONG SourceType;

    SourceType = Source->iType;

    if (SourceType == STYPE_BITMAP && Dest->iType == STYPE_DEVICE)
        BltOperation = DIBtoVGA;
    else if (SourceType == STYPE_DEVICE && Dest->iType == STYPE_BITMAP)
        BltOperation = VGAtoDIB;
    else if (SourceType == STYPE_DEVICE && Dest->iType == STYPE_DEVICE)
        BltOperation = VGAtoVGA;
    else if (SourceType == STYPE_DEVBITMAP && Dest->iType == STYPE_DEVICE)
        BltOperation = DFBtoVGA;
    else if (SourceType == STYPE_DEVICE && Dest->iType == STYPE_DEVBITMAP)
        BltOperation = VGAtoDFB;
    else
    {
        /* Punt blts not involving a device or a device-bitmap. */
        return FALSE;
    }

    return BltOperation(Dest, Source, ColorTranslation, DestRect, SourcePoint);
}

BOOL APIENTRY
VGADDI_BltMask(
    IN SURFOBJ* Dest,
    IN SURFOBJ* Source,
    IN SURFOBJ* Mask,
    IN XLATEOBJ* ColorTranslation,
    IN RECTL* DestRect,
    IN POINTL* SourcePoint,
    IN POINTL* MaskPoint,
    IN BRUSHOBJ* Brush,
    IN POINTL* BrushPoint,
    IN ROP4 Rop4)
{
    LONG i, j, dx, dy, c8;
    BYTE *tMask, *lMask;

    dx = DestRect->right  - DestRect->left;
    dy = DestRect->bottom - DestRect->top;

    if (ColorTranslation == NULL)
    {
        if (Mask != NULL)
        {
            tMask = Mask->pvScan0;
            for (j = 0; j < dy; j++)
            {
                lMask = tMask;
                c8 = 0;
                for (i = 0; i < dx; i++)
                {
                    if((*lMask & maskbit[c8]) != 0)
                        vgaPutPixel(DestRect->left + i, DestRect->top + j, Brush->iSolidColor);
                    c8++;
                     if(c8 == 8)
                    {
                        lMask++;
                        c8=0;
                    }
                }
                tMask += Mask->lDelta;
            }
        }
    }
    return TRUE;
}

BOOL APIENTRY
DrvBitBlt(
    IN SURFOBJ *Dest,
    IN SURFOBJ *Source,
    IN SURFOBJ *Mask,
    IN CLIPOBJ *Clip,
    IN XLATEOBJ *ColorTranslation,
    IN RECTL *DestRect,
    IN POINTL *SourcePoint,
    IN POINTL *MaskPoint,
    IN BRUSHOBJ *Brush,
    IN POINTL *BrushPoint,
    IN ROP4 rop4)
{
    PBLTRECTFUNC BltRectFunc;
    RECTL CombinedRect;
    BOOL Ret = FALSE;
    RECT_ENUM RectEnum;
    BOOL EnumMore;
    UINT i;
    POINTL Pt;
    ULONG Direction;
    POINTL FinalSourcePoint;

    if (Source && SourcePoint)
    {
        FinalSourcePoint.x = SourcePoint->x;
        FinalSourcePoint.y = SourcePoint->y;
    }
    else
    {
        FinalSourcePoint.x = 0;
        FinalSourcePoint.y = 0;
    }

    switch (rop4)
    {
        case ROP3_TO_ROP4(BLACKNESS):
        case ROP3_TO_ROP4(PATCOPY):
        case ROP3_TO_ROP4(WHITENESS):
        case ROP3_TO_ROP4(PATINVERT):
        case ROP3_TO_ROP4(DSTINVERT):
            BltRectFunc = VGADDI_BltBrush;
            break;

        case ROP3_TO_ROP4(SRCCOPY):
            /* Mirrored copies are not supported */
            if (DestRect->left > DestRect->right || DestRect->top > DestRect->bottom)
                return FALSE;
            BltRectFunc = VGADDI_BltSrc;
            break;

        case R4_MASK:
            BltRectFunc = VGADDI_BltMask;
            break;

        default:
            return FALSE;
    }

    switch (NULL == Clip ? DC_TRIVIAL : Clip->iDComplexity)
    {
        case DC_TRIVIAL:
            Ret = (*BltRectFunc)(Dest, Source, Mask, ColorTranslation, DestRect,
                                 &FinalSourcePoint, MaskPoint, Brush, BrushPoint,
                                 rop4);
            break;
        case DC_RECT:
            /* Clip the blt to the clip rectangle */
            VGADDI_IntersectRect(&CombinedRect, DestRect, &(Clip->rclBounds));
            Pt.x = FinalSourcePoint.x + CombinedRect.left - DestRect->left;
            Pt.y = FinalSourcePoint.y + CombinedRect.top - DestRect->top;
            Ret = (*BltRectFunc)(Dest, Source, Mask, ColorTranslation, &CombinedRect,
                                 &Pt, MaskPoint, Brush, BrushPoint,
                                 rop4);
            break;
        case DC_COMPLEX:
            Ret = TRUE;
            if (Dest == Source)
            {
                if (DestRect->top <= FinalSourcePoint.y)
                    Direction = DestRect->left < FinalSourcePoint.x ? CD_RIGHTDOWN : CD_LEFTDOWN;
                else
                    Direction = DestRect->left < FinalSourcePoint.x ? CD_RIGHTUP : CD_LEFTUP;
            }
            else
            {
                Direction = CD_ANY;
            }
            CLIPOBJ_cEnumStart(Clip, FALSE, CT_RECTANGLES, Direction, 0);
            do
            {
                EnumMore = CLIPOBJ_bEnum(Clip, (ULONG) sizeof(RectEnum), (PVOID) &RectEnum);

                for (i = 0; i < RectEnum.c; i++)
                {
                    VGADDI_IntersectRect(&CombinedRect, DestRect, RectEnum.arcl + i);
                    Pt.x = FinalSourcePoint.x + CombinedRect.left - DestRect->left;
                    Pt.y = FinalSourcePoint.y + CombinedRect.top - DestRect->top;
                    Ret = (*BltRectFunc)(Dest, Source, Mask, ColorTranslation, &CombinedRect,
                                         &Pt, MaskPoint, Brush, BrushPoint, rop4) &&
                                         Ret;
                }
            } while (EnumMore);
            break;
    }

    return Ret;
}
