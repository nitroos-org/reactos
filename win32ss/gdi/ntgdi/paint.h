#pragma once

BOOL APIENTRY FillSolid (SURFOBJ* Surface, RECTL* Dimensions, ULONG iColor);
BOOL FASTCALL IntFillPolygon(PDC dc, SURFACE *psurf, BRUSHOBJ *BrushObj,
    CONST PPOINT Points, int Count, RECTL DestRect, POINTL *BrushOrigin, ROP4 rop4);
BOOL FASTCALL IntFillPolyPolygon(PDC dc, SURFACE *psurf, BRUSHOBJ *BrushObj, const POINT *Points, const ULONG *Counts,
    ULONG Count, const RECTL *Bounds, BOOL bFix, POINTL *BrushOrigin, ROP4 rop4);
BOOL FASTCALL IntPolygon(HDC,POINT *,int);
