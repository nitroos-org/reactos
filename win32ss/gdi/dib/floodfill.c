/*
* COPYRIGHT:         See COPYING in the top level directory
* PROJECT:           ReactOS win32 subsystem
* PURPOSE:           Flood filling support
* FILE:              win32ss/gdi/dib/floodfill.c
* PROGRAMMER:        Gregor Schneider <grschneider AT gmail DOT com>
*/

#include <win32k.h>

#define NDEBUG
#include <debug.h>

/*
*  This floodfill algorithm is an iterative four neighbors version. It works with an internal stack like data structure.
*  The stack is kept in an array with one item for every pixel of the area, so that no memory has to be allocated during the fill.
*  The stack grows from the end of the array towards the start.
*  All pixels are checked before being added, against belonging to the fill rule (FLOODFILLBORDER or FLOODFILLSURFACE)
*  and the position in respect to the clip region. This guarantees all pixels lying on the stack belong to the filled surface.
*  A pixel is marked when it is added, and a marked one is not added again. The colors can't tell that: a filled pixel has the
*  color of the brush, which can belong to the area too. So the stack has room for all pixels and every fill ends.
*  Further optimisations of the algorithm are possible.
*/

/* Floodfil helper structures and functions */
typedef struct _floodItem
{
  ULONG x;
  ULONG y;
} FLOODITEM;

typedef struct _floodInfo
{
  ULONG floodLen;
  FLOODITEM *floodStart;
  FLOODITEM *floodData;
  PULONG floodMarks; /* One bit for every pixel of the area, behind the stack */
} FLOODINFO;

static __inline BOOL initFlood(FLOODINFO *info, RECTL *DstRect)
{
  ULONGLONG count, size;
  SIZE_T marks;

  if (RECTL_bIsEmptyRect(DstRect))
  {
    return FALSE;
  }

  /* An item and a mark for every pixel, as long as the size of both fits a LONG */
  count = (ULONGLONG)((LONGLONG)DstRect->right - DstRect->left) * ((LONGLONG)DstRect->bottom - DstRect->top);
  if (count > MAXLONG / sizeof(FLOODITEM))
  {
    DPRINT1("Too many pixels to fill: %I64u\n", count);
    return FALSE;
  }
  marks = (SIZE_T)(count + 31) / 32 * sizeof(ULONG);
  size = count * sizeof(FLOODITEM) + marks;
  if (size > MAXLONG)
  {
    DPRINT1("Too many pixels to fill: %I64u\n", count);
    return FALSE;
  }

  info->floodData = ExAllocatePoolWithTag(NonPagedPool, (SIZE_T)size, TAG_DIB);
  if (info->floodData == NULL)
  {
    return FALSE;
  }
  info->floodStart = info->floodData + (SIZE_T)count;
  info->floodMarks = (PULONG)info->floodStart;
  RtlZeroMemory(info->floodMarks, marks);
  DPRINT("Allocated flood stack from %p to %p\n", info->floodData, info->floodStart);
  return TRUE;
}
static __inline VOID finalizeFlood(FLOODINFO *info)
{
  ExFreePoolWithTag(info->floodData, TAG_DIB);
}
static __inline VOID addItemFlood(FLOODINFO *info,
                                  ULONG x,
                                  ULONG y,
                                  SURFOBJ *DstSurf,
                                  RECTL *DstRect,
                                  ULONG Color,
                                  BOOL isSurf)
{
  if (RECTL_bPointInRect(DstRect,x,y))
  {
    ULONG index = (y - DstRect->top) * (ULONG)(DstRect->right - DstRect->left) + (x - DstRect->left);
    ULONG mark = 1u << (index % 32);

    if (info->floodMarks[index / 32] & mark)
    {
      return;
    }
    if ((DibFunctionsForBitmapFormat[DstSurf->iBitmapFormat].DIB_GetPixel(DstSurf, x, y) == Color) != (isSurf != FALSE))
    {
      return;
    }
    info->floodMarks[index / 32] |= mark;

    ASSERT(info->floodStart > info->floodData);
    info->floodStart--;
    info->floodStart->x = x;
    info->floodStart->y = y;
    info->floodLen++;
  }
}
static __inline VOID removeItemFlood(FLOODINFO *info)
{
  info->floodStart++;
  info->floodLen--;
}

BOOLEAN DIB_XXBPP_FloodFillSolid(SURFOBJ *DstSurf,
                                 BRUSHOBJ *Brush,
                                 RECTL *DstRect,
                                 POINTL *Origin,
                                 ULONG ConvColor,
                                 UINT FillType)
{
  ULONG x, y;
  ULONG BrushColor;
  BOOL isSurf = (FillType == FLOODFILLSURFACE);
  FLOODINFO flood = {0, NULL, NULL, NULL};

  if (FillType != FLOODFILLBORDER && FillType != FLOODFILLSURFACE)
  {
    DPRINT1("Unsupported FloodFill type!\n");
    return FALSE;
  }

  BrushColor = Brush->iSolidColor;

  /* The fill starts inside the rectangle */
  if (!RECTL_bPointInRect(DstRect, Origin->x, Origin->y))
  {
    return FALSE;
  }

  if (initFlood(&flood, DstRect) == FALSE)
  {
    return FALSE;
  }

  /* The start pixel must not have the border color, or must have the surface color */
  addItemFlood(&flood, Origin->x, Origin->y, DstSurf, DstRect, ConvColor, isSurf);
  if (flood.floodLen == 0)
  {
    finalizeFlood(&flood);
    return FALSE;
  }

  while (flood.floodLen != 0)
  {
    x = flood.floodStart->x;
    y = flood.floodStart->y;
    removeItemFlood(&flood);

    DibFunctionsForBitmapFormat[DstSurf->iBitmapFormat].DIB_PutPixel(DstSurf, x, y, BrushColor);
    addItemFlood(&flood, x, y + 1, DstSurf, DstRect, ConvColor, isSurf);
    addItemFlood(&flood, x, y - 1, DstSurf, DstRect, ConvColor, isSurf);
    addItemFlood(&flood, x + 1, y, DstSurf, DstRect, ConvColor, isSurf);
    addItemFlood(&flood, x - 1, y, DstSurf, DstRect, ConvColor, isSurf);
  }
  finalizeFlood(&flood);
  return TRUE;
}
