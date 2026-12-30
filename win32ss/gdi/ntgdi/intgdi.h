#pragma once

/* Convert WIN32 ROP into an ENG ROP */
#define WIN32_ROP3_TO_ENG_ROP4(dwRop4) ((((dwRop4) & 0x00FF0000) >> 16) | (((dwRop4) & 0x00FF0000) >> 8))
#define WIN32_ROP4_TO_ENG_ROP4(dwRop4) ((dwRop4) >> 16)

#define WIN32_ROP4_USES_SOURCE(Rop)  ((((Rop) & 0xCCCC0000) >> 2) != ((Rop) & 0x33330000))

/* The range of valid ROP2 values is 1 .. 16 */
#define FIXUP_ROP2(rop2) ((((rop2) - 1) & 0xF) + 1)

/* Brush functions */

extern HDC hSystemBM;
extern HSEMAPHORE hsemDriverMgmt;

/* Line functions */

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
    _Inout_ ULONGLONG *pStylePos);

BOOL FASTCALL
IntGdiLineTo(DC  *dc,
             int XEnd,
             int YEnd);

BOOL FASTCALL
IntGdiMoveToEx(DC      *dc,
               int     X,
               int     Y,
               LPPOINT Point);

BOOL FASTCALL
IntGdiPolyBezier(DC      *dc,
                 LPPOINT pt,
                 DWORD   Count);

BOOL FASTCALL
IntGdiPolyline(DC      *dc,
               LPPOINT pt,
               int     Count);

BOOL FASTCALL
IntGdiPolyBezierTo(DC      *dc,
                   LPPOINT pt,
                   DWORD   Count);

BOOL FASTCALL
IntGdiPolyPolyline(DC      *dc,
                   LPPOINT pt,
                   PULONG PolyPoints,
                   DWORD   Count);

BOOL FASTCALL
IntGdiPolylineTo(DC      *dc,
                 LPPOINT pt,
                 DWORD   Count);

BOOL FASTCALL
GreMoveTo( HDC hdc,
           INT x,
           INT y,
           LPPOINT pptOut);

/* Shape functions */

ROP4 FASTCALL IntGetShapeFillRop(PDC dc, MIX mix);

BOOL
NTAPI
GreGradientFill(
    HDC hdc,
    PTRIVERTEX pVertex,
    ULONG nVertex,
    PVOID pMesh,
    ULONG nMesh,
    ULONG ulMode);

/* DC functions */

HDC FASTCALL
IntGdiCreateDC(PUNICODE_STRING Driver,
               PUNICODE_STRING Device,
               PVOID pUMdhpdev,
               CONST PDEVMODEW InitData,
               BOOL CreateAsIC);

/* Stock objects */

VOID FASTCALL
IntSetSysColors(UINT nColors, CONST INT *Elements, CONST COLORREF *Colors);

HGDIOBJ FASTCALL
IntGetSysColorBrush(INT Object);

DWORD FASTCALL
IntGetSysColor(INT nIndex);

/* Other Stuff */

NTSTATUS
APIENTRY
NtGdiFlushUserBatch(
    VOID);

DWORD
APIENTRY
NtDxEngGetRedirectionBitmap(
    DWORD Unknown0);

HBITMAP
FASTCALL
IntCreateCompatibleBitmap(
    _In_ PDC Dc,
    _In_ INT Width,
    _In_ INT Height,
    _In_ UINT Bpp,
    _In_ UINT Planes);

WORD APIENTRY IntGdiSetHookFlags(HDC hDC, WORD Flags);

UINT APIENTRY IntSetDIBColorTable(HDC hDC, UINT StartIndex, UINT Entries, CONST RGBQUAD *Colors);

UINT APIENTRY IntGetDIBColorTable(HDC hDC, UINT StartIndex, UINT Entries, RGBQUAD *Colors);

UINT APIENTRY
IntGetPaletteEntries(HPALETTE  hpal,
                     UINT  StartIndex,
                     UINT  Entries,
                     LPPALETTEENTRY  pe);

UINT APIENTRY
IntGetSystemPaletteEntries(HDC  hDC,
                           UINT  StartIndex,
                           UINT  Entries,
                           LPPALETTEENTRY  pe);

VOID  FASTCALL CreateStockObjects (VOID);
VOID  FASTCALL CreateSysColorObjects (VOID);

PPOINT GDI_Bezier (const POINT *Points, INT count, PINT nPtsOut);

/* Device coordinates of the box of an ellipse, arc or rounded rectangle are limited to this (2^27, as the range of the
   coordinates of a surface): the rasterisers compute with sums and differences of them in 32 bits */
#define SHAPE_COORD_LIMIT 0x08000000L
/* Windows keeps these coordinates as 28.4 fixed point numbers: a value beyond +-2^27 wraps around to 28 bits (sign
   extended from the low 28 bits), +-2^27 itself is kept. The result is always within +-2^27. */
FORCEINLINE
LONG
IntWrapShapeCoord(LONG v)
{
    if (v >= -SHAPE_COORD_LIMIT && v <= SHAPE_COORD_LIMIT)
        return v;
    return (LONG)(((ULONG)v ^ 0x08000000UL) & 0x0FFFFFFFUL) - SHAPE_COORD_LIMIT;
}

/* The polygon fill mode of the DC. An application can store any number: all but WINDING fill like ALTERNATE. */
FORCEINLINE
INT
IntGetFillMode(PDC dc)
{
    return (dc->pdcattr->lFillMode == WINDING) ? WINDING : ALTERNATE;
}

BOOL FASTCALL IntFillArc( PDC dc, INT XLeft, INT YLeft, INT Width, INT Height, double StartArc, double EndArc, ARCTYPE arctype);
BOOL FASTCALL IntDrawArc( PDC dc, INT XLeft, INT YLeft, INT Width, INT Height, double StartArc, double EndArc, ARCTYPE arctype, PBRUSH pbrush, INT wy);

/* A copy of a part of a surface with its columns in the other order (bitblt.c) */
struct _SURFACE * FASTCALL IntMirrorSource(_In_ struct _SURFACE *psurfSrc, _In_ const RECTL *prclNeeded, _Inout_ RECTL *prclSrc);
VOID FASTCALL IntGetReachOfCopy(_In_ struct _DC *pdcDest, _In_ enum _CLIPLIMIT kind, _Out_ RECTL *prclReach);
VOID FASTCALL IntGetNeededSource(_In_ const RECTL *prclDest, _In_ const RECTL *prclReach, _In_ const RECTL *prclSrc,
                                 _In_ BOOL bUpsideDown, _Out_ RECTL *prclNeeded);
/* The destination rectangle IntEngStretchBlt writes, well ordered (bitblt.c) */
VOID FASTCALL IntStretchHazard(const RECTL *prclDest, const RECTL *prclSrc, RECTL *prclHazard);

BOOL FASTCALL IntFillEllipse( PDC dc, INT XLeft, INT YLeft, INT Width, INT Height, PBRUSH pbrush);
BOOL FASTCALL IntFillThinEllipse( PDC dc, INT XLeft, INT YLeft, INT Width, INT Height, BOOL bPen, PBRUSH pbrush);
BOOL FASTCALL IntDrawEllipse( PDC dc, INT XLeft, INT YLeft, INT Width, INT Height, PBRUSH pbrush, INT wy);
BOOL FASTCALL IntCanDrawThinEllipse( INT Width, INT Height);
BOOL FASTCALL IntDrawThinEllipse( PDC dc, INT XLeft, INT YLeft, INT Width, INT Height, PBRUSH pbrush);
BOOL FASTCALL IntDrawThinPixel( PDC dc, INT x, INT y, PBRUSH pbrush);
BOOL FASTCALL IntDrawThinEllipseSkip( PDC dc, INT XLeft, INT YLeft, INT Width, INT Height, PBRUSH pbrush, LONG SkipX, LONG SkipY);
BOOL FASTCALL IntFillRoundRect( PDC dc, INT Left, INT Top, INT Right, INT Bottom, INT Wellipse, INT Hellipse, PBRUSH pbrush);
BOOL FASTCALL IntDrawRoundRect( PDC dc, INT Left, INT Top, INT Right, INT Bottom, INT Wellipse, INT Hellipse, PBRUSH pbrush, INT wy);
