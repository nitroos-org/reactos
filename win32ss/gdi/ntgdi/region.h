#pragma once

/* Type definitions ***********************************************************/

/* Internal region data.
   Can't use RGNDATA structure because buffer is allocated statically */
typedef struct _REGION
{
  /* Header for all gdi objects in the handle table.
     Do not (re)move this. */
  BASEOBJECT BaseObject;
  _Notnull_ PRGN_ATTR prgnattr;
  RGN_ATTR rgnattr;

  RGNDATAHEADER rdh;
  RECTL *Buffer;
} REGION, *PREGION;

/* Globals ********************************************************************/

extern PREGION prgnDefault;

#if DBG
/* Debug builds only: ExtEscape code that makes one region allocation of the calling
   thread fail. Input: a LONG, the number of allocations to let through first; -1 disarms.
   Returns 2 if a failure was injected since the previous call, 1 if not, -1 on bad input. */
#define GDI_DBG_ESCAPE_FAIL_REGION_ALLOC 0x7FFE5247
INT FASTCALL REGION_iDbgArmAllocFailure(_In_reads_bytes_opt_(cjIn) PVOID pvIn, _In_ INT cjIn);
/* The same for the rectangle buffers of the region operations (combining, growing) */
#define GDI_DBG_ESCAPE_FAIL_REGION_BUFFER 0x7FFE5242
INT FASTCALL REGION_iDbgArmBufferFailure(_In_reads_bytes_opt_(cjIn) PVOID pvIn, _In_ INT cjIn);
/* Returns the number of region objects that exist now (with or without a handle), for leak tests */
#define GDI_DBG_ESCAPE_REGION_COUNT 0x7FFE5243
extern LONG glDbgRegionCount;
#endif
extern HRGN hrgnDefault;

/* Functions ******************************************************************/

PREGION FASTCALL REGION_AllocRgnWithHandle(INT n);
PREGION FASTCALL REGION_AllocUserRgnWithHandle(INT n);

/* A region that could not be made: out of memory, except at the handle quota of the process (Windows leaves the last error alone there) */
FORCEINLINE VOID REGION_vSetAllocError(VOID)
{
    if (!GDIOBJ_bProcessAtHandleQuota())
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
}
BOOL FASTCALL REGION_UnionRectWithRgn(PREGION rgn, const RECTL *rect);
INT FASTCALL REGION_SubtractRectFromRgn(PREGION prgnDest, PREGION prgnSrc, const RECTL *prcl);
INT FASTCALL REGION_GetRgnBox(PREGION Rgn, RECTL *pRect);
BOOL FASTCALL REGION_RectInRegion(PREGION Rgn, const RECTL *rc);
BOOL FASTCALL REGION_PtInRegion(PREGION, INT, INT);
INT FASTCALL REGION_CropRegion(PREGION rgnDst, PREGION rgnSrc, const RECTL *rect);
VOID FASTCALL REGION_SetRectRgn(PREGION pRgn, INT LeftRect, INT TopRect, INT RightRect, INT BottomRect);
VOID NTAPI REGION_vCleanup(PVOID ObjectBody);
VOID NTAPI REGION_vFreeRgnAttr(PREGION prgn);
VOID FASTCALL REGION_Delete(PREGION);
INT APIENTRY IntGdiGetRgnBox(HRGN, RECTL*);

PREGION
FASTCALL
REGION_LockRgn(
    _In_ HRGN hrgn);

VOID
FASTCALL
REGION_UnlockRgn(
    _In_ PREGION prgn);

BOOL
FASTCALL
REGION_bMirrorRgn(
    _Inout_ PREGION prgn,
    _In_ LONG cx);

BOOL
FASTCALL
REGION_bXformRgn(
    _Inout_ PREGION prgn,
    _In_ PMATRIX pmx);

VOID
NTAPI
REGION_FreeEdgeCache(VOID);

BOOL
FASTCALL
REGION_SetPolyPolygonRgn(
    _Inout_ PREGION prgn,
    _In_ const POINT *ppt,
    _In_ const ULONG *pcPoints,
    _In_ ULONG cPolygons,
    _In_ INT iMode);

BOOL
FASTCALL
REGION_SetPolyPolygonRgnEx(
    _Inout_ PREGION prgn,
    _In_ const POINT *ppt,
    _In_ const ULONG *pcPoints,
    _In_ ULONG cPolygons,
    _In_ INT iMode,
    _In_ BOOL bFix,
    _In_ INT iTop,
    _In_ INT iBottom);

HRGN
NTAPI
GreCreatePolyPolygonRgn(
    _In_ const POINT *ppt,
    _In_ const ULONG *pcPoints,
    _In_ ULONG cPolygons,
    _In_ INT iMode);

BOOL
FASTCALL
REGION_bOffsetRgn(
    _Inout_ PREGION prgn,
    _In_ INT cx,
    _In_ INT cy);

BOOL FASTCALL IntRectInRegion(HRGN,LPRECTL);

INT FASTCALL IntGdiCombineRgn(PREGION, PREGION, PREGION, INT);
BOOL FASTCALL REGION_bSetRuns(_Inout_ PREGION prgn, _In_reads_(cRuns) const RECTL *prclRuns, _In_ ULONG cRuns);
INT FASTCALL REGION_Complexity(PREGION);
PREGION FASTCALL IntSysCreateRectpRgn(INT,INT,INT,INT);
BOOL FASTCALL IntGdiSetRegionOwner(HRGN,DWORD);

HRGN
FASTCALL
GreCreateFrameRgn(
    HRGN hrgn,
    INT x,
    INT y);

#define IntSysCreateRectpRgnIndirect(prc) \
  IntSysCreateRectpRgn((prc)->left, (prc)->top, (prc)->right, (prc)->bottom)

#define GreCreateRectRgnIndirect(prc) \
  NtGdiCreateRectRgn((prc)->left, (prc)->top, (prc)->right, (prc)->bottom)

#define GreSetRectRgnIndirect(hRgn, prc) \
  NtGdiSetRectRgn(hRgn, (prc)->left, (prc)->top, (prc)->right, (prc)->bottom);

PREGION
FASTCALL
IntSysCreateRectpRgn(INT LeftRect, INT TopRect, INT RightRect, INT BottomRect);
