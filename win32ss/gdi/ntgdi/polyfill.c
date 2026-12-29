/*
 * COPYRIGHT:         See COPYING in the top level directory
 * PROJECT:           ReactOS Win32k subsystem
 * PURPOSE:           Various Polygon Filling routines for Polygon()
 * FILE:              win32ss/gdi/ntgdi/polyfill.c
 * PROGRAMER:         Mark Tempel
 */

#include <win32k.h>

#define NDEBUG
#include <debug.h>

#define FILL_EDGE_ALLOC_TAG 0x45465044

/*
** This struct is used for book keeping during polygon filling routines.
*/
typedef struct _tagFILL_EDGE
{
    /* Basic line information */
    int FromX;
    int FromY;
    int ToX;
    int ToY;
    int dx;
    int dy;
    int absdx, absdy;
    int x, y;
    int xmajor;

    /* Active Edge List information */
    int XIntercept[2];
    int Error;
    int ErrorMax;
    int XDirection, YDirection;

    /* The next edge in the active Edge List */
    struct _tagFILL_EDGE * pNext;
} FILL_EDGE;

typedef struct _FILL_EDGE_LIST
{
    int Count;
    FILL_EDGE** Edges;
} FILL_EDGE_LIST;

#if 0
static
void
DEBUG_PRINT_ACTIVE_EDGELIST ( FILL_EDGE* list )
{
    FILL_EDGE* pThis = list;
    if (0 == list)
    {
        DPRINT1("List is NULL\n");
        return;
    }

    while(0 != pThis)
    {
        //DPRINT1("EDGE: (%d, %d) to (%d, %d)\n", pThis->FromX, pThis->FromY, pThis->ToX, pThis->ToY);
        DPRINT1("EDGE: [%d,%d]\n", pThis->XIntercept[0], pThis->XIntercept[1] );
        pThis = pThis->pNext;
    }
}
#else
#define DEBUG_PRINT_ACTIVE_EDGELIST(x)
#endif

/*
**  Hide memory clean up.
*/
static
void
FASTCALL
POLYGONFILL_DestroyEdgeList(FILL_EDGE_LIST* list)
{
    int i;

    if (list)
    {
        if (list->Edges)
        {
            for (i = 0; i < list->Count; i++)
            {
                _PRAGMA_WARNING_SUPPRESS(__WARNING_USING_UNINIT_VAR)
                if (list->Edges[i])
                    EngFreeMem(list->Edges[i]);
            }

            EngFreeMem(list->Edges);
        }

        EngFreeMem(list);
    }
}

/*
** This makes and initializes an Edge struct for a line between two points.
*/
static
FILL_EDGE*
FASTCALL
POLYGONFILL_MakeEdge(POINT From, POINT To)
{
    FILL_EDGE* rc = (FILL_EDGE*)EngAllocMem(FL_ZERO_MEMORY, sizeof(FILL_EDGE), FILL_EDGE_ALLOC_TAG);

    if (0 == rc)
        return NULL;

    /* Coordinates beyond +-2^27 wrap around to 28 bits, as on Windows (see IntWrapShapeCoord): the differences
     * below, and the error terms of the stepping, then fit in 32 bits */
    From.x = IntWrapShapeCoord(From.x);
    From.y = IntWrapShapeCoord(From.y);
    To.x = IntWrapShapeCoord(To.x);
    To.y = IntWrapShapeCoord(To.y);

    //DPRINT1("Making Edge: (%d, %d) to (%d, %d)\n", From.x, From.y, To.x, To.y);
    // Now fill the struct.
    if ( To.y < From.y )
    {
        rc->FromX = To.x;
        rc->FromY = To.y;
        rc->ToX = From.x;
        rc->ToY = From.y;
        rc->YDirection = -1;

        // Lines that go up get walked backwards, so need to be offset
        // by -1 in order to make the walk identically on a pixel-level
        rc->Error = -1;
    }
    else
    {
        rc->FromX = From.x;
        rc->FromY = From.y;
        rc->ToX = To.x;
        rc->ToY = To.y;
        rc->YDirection = 1;

        rc->Error = 0;
    }

    rc->x = rc->FromX;
    rc->y = rc->FromY;
    rc->dx   = rc->ToX - rc->FromX;
    rc->dy   = rc->ToY - rc->FromY;
    rc->absdx = abs(rc->dx);
    rc->absdy = abs(rc->dy);

    rc->xmajor = rc->absdx > rc->absdy;

    rc->ErrorMax = max(rc->absdx,rc->absdy);

    rc->Error += rc->ErrorMax / 2;

    rc->XDirection = (rc->dx < 0)?(-1):(1);

    rc->pNext = 0;

    //DPRINT("MakeEdge (%i,%i)->(%i,%i) d=(%i,%i) dir=(%i,%i) err=%i max=%i\n",
    //  From.x, From.y, To.x, To.y, rc->dx, rc->dy, rc->XDirection, rc->YDirection, rc->Error, rc->ErrorMax );

    return rc;
}
/*
** My Edge comparison routine.
** This is for scan converting polygon fill.
** First sort by MinY, then Minx, then slope.
**
** This comparison will help us determine which
** lines will become active first when scanning from
** top (min y) to bottom (max y).
**
** Return Value Meaning
** Negative integer element1 < element2
** Zero element1 = element2
** Positive integer element1 > element2
*/
static
INT
FASTCALL
FILL_EDGE_Compare(FILL_EDGE* Edge1, FILL_EDGE* Edge2)
{
    int e1 = Edge1->XIntercept[0] + Edge1->XIntercept[1];
    int e2 = Edge2->XIntercept[0] + Edge2->XIntercept[1];

    return e1 - e2;
}


/*
** Insert an edge into a list keeping the list in order.
*/
static
void
FASTCALL
POLYGONFILL_ActiveListInsert(FILL_EDGE** activehead, FILL_EDGE* NewEdge )
{
    FILL_EDGE *pPrev, *pThis;
    //DPRINT1("In POLYGONFILL_ActiveListInsert()\n");
    ASSERT(activehead && NewEdge);

    if (!*activehead)
    {
        NewEdge->pNext = NULL;
        *activehead = NewEdge;
        return;
    }
    /*
    ** First lets check to see if we have a new smallest value.
    */
    if (FILL_EDGE_Compare(NewEdge, *activehead) <= 0)
    {
        NewEdge->pNext = *activehead;
        *activehead = NewEdge;
        return;
    }

    /*
    ** Ok, now scan to the next spot to put this item.
    */
    pThis = *activehead;
    pPrev = NULL;
    while ( pThis && FILL_EDGE_Compare(pThis, NewEdge) < 0 )
    {
        pPrev = pThis;
        pThis = pThis->pNext;
    }

    ASSERT(pPrev);
    NewEdge->pNext = pPrev->pNext;
    pPrev->pNext = NewEdge;
    //DEBUG_PRINT_ACTIVE_EDGELIST(*activehead);
}

/*
** Create a list of edges for a list of points.
*/
static
FILL_EDGE_LIST*
FASTCALL
POLYGONFILL_MakeEdgeList(PPOINT Points, int Count)
{
    int CurPt = 0;
    FILL_EDGE_LIST* list = 0;
    FILL_EDGE* e = 0;

    if (0 == Points || 2 > Count)
        return 0;

    list = (FILL_EDGE_LIST*)EngAllocMem(FL_ZERO_MEMORY, sizeof(FILL_EDGE_LIST), FILL_EDGE_ALLOC_TAG);
    if ( 0 == list )
        goto fail;
    list->Count = 0;
    list->Edges = (FILL_EDGE**)EngAllocMem(FL_ZERO_MEMORY, Count*sizeof(FILL_EDGE*), FILL_EDGE_ALLOC_TAG);
    if ( !list->Edges )
        goto fail;

    memset(list->Edges, 0, Count * sizeof(FILL_EDGE*));

    for (CurPt = 1; CurPt < Count; ++CurPt)
    {
        e = POLYGONFILL_MakeEdge ( Points[CurPt-1], Points[CurPt] );
        if (!e)
            goto fail;

        // If a straight horizontal line - who cares?
        if (!e->absdy)
            EngFreeMem(e);
        else
            list->Edges[list->Count++] = e;
    }
    e = POLYGONFILL_MakeEdge ( Points[CurPt-1], Points[0] );
    if ( !e )
        goto fail;

    if (!e->absdy)
        EngFreeMem(e);
    else
        list->Edges[list->Count++] = e;
    return list;

fail:

    DPRINT1("Out Of MEMORY!!\n");
    POLYGONFILL_DestroyEdgeList ( list );
    return 0;
}


/*
** This slow routine uses the data stored in the edge list to
** calculate the x intercepts for each line in the edge list
** for scanline Scanline.
**TODO: Get rid of this floating point arithmetic
*/
static
void
FASTCALL
POLYGONFILL_UpdateScanline(FILL_EDGE* pEdge, int Scanline)
{
    if (0 == pEdge->dy)
        return;

    ASSERT(pEdge->FromY <= Scanline && pEdge->ToY > Scanline);

    if (pEdge->xmajor)
    {
        int steps;

        ASSERT(pEdge->y == Scanline);

        // Now shoot to end of scanline collision
        steps = (pEdge->ErrorMax-pEdge->Error-1)/pEdge->absdy;
        if (steps)
        {
            // Record first collision with scanline
            int x1 = pEdge->x;
            pEdge->x += steps * pEdge->XDirection;
            pEdge->Error += steps * pEdge->absdy;
            ASSERT ( pEdge->Error < pEdge->ErrorMax );
            pEdge->XIntercept[0] = min(x1,pEdge->x);
            pEdge->XIntercept[1] = max(x1,pEdge->x);
        }
        else
        {
            pEdge->XIntercept[0] = pEdge->x;
            pEdge->XIntercept[1] = pEdge->x;
        }

        // We should require exactly 1 step to step onto next scanline...
        ASSERT((pEdge->ErrorMax-pEdge->Error-1) / pEdge->absdy == 0);
        pEdge->x += pEdge->XDirection;
        pEdge->Error += pEdge->absdy;
        ASSERT(pEdge->Error >= pEdge->ErrorMax);

        // Now step onto next scanline...
        pEdge->Error -= pEdge->absdx;
        pEdge->y++;
    }
    else // Then this is a y-major line
    {
        pEdge->XIntercept[0] = pEdge->x;
        pEdge->XIntercept[1] = pEdge->x;

        pEdge->Error += pEdge->absdx;
        pEdge->y++;

        if (pEdge->Error >= pEdge->ErrorMax)
        {
            pEdge->Error -= pEdge->ErrorMax;
            pEdge->x += pEdge->XDirection;
            ASSERT ( pEdge->Error < pEdge->ErrorMax );
        }
    }

    //DPRINT("Line (%d, %d) to (%d, %d) intersects scanline %d at (%d,%d)\n",
    //        pEdge->FromX, pEdge->FromY, pEdge->ToX, pEdge->ToY, Scanline, pEdge->XIntercept[0], pEdge->XIntercept[1] );
}

/*
 * Bring an edge that is stepped one scanline at a time (POLYGONFILL_UpdateScanline) to the state it has before the
 * call for scanline Scanline, without the steps in between: the same position and error term, in 64 bit arithmetic.
 * Only for an edge with FromY < Scanline < ToY.
 */
static
void
FASTCALL
POLYGONFILL_SkipToScanline(FILL_EDGE* pEdge, int Scanline)
{
    LONGLONG n = (LONGLONG)Scanline - pEdge->y;
    LONGLONG error;

    if (n <= 0)
        return;

    if (pEdge->xmajor)
    {
        /* every scanline takes the x steps up to the one that makes the error reach ErrorMax, then the error drops by
         * ErrorMax: after n scanlines the smallest K with Error + K * absdy >= n * ErrorMax steps were taken */
        LONGLONG k = (n * pEdge->ErrorMax - pEdge->Error + pEdge->absdy - 1) / pEdge->absdy;

        pEdge->x += (int)(k * pEdge->XDirection);
        pEdge->Error = (int)(pEdge->Error + k * pEdge->absdy - n * pEdge->ErrorMax);
    }
    else
    {
        error = pEdge->Error + n * pEdge->absdx;
        pEdge->x += (int)((error / pEdge->ErrorMax) * pEdge->XDirection);
        pEdge->Error = (int)(error % pEdge->ErrorMax);
    }
    pEdge->y = Scanline;
}

/*
 * This method updates the Active edge collection for the scanline Scanline.
 */
static
void
APIENTRY
POLYGONFILL_BuildActiveList(
    int Scanline,
    FILL_EDGE_LIST* list,
    FILL_EDGE** ActiveHead)
{
    int i;

    ASSERT(list && ActiveHead);
    *ActiveHead = 0;
    for (i = 0; i < list->Count; i++)
    {
        FILL_EDGE* pEdge = list->Edges[i];
        ASSERT(pEdge);
        if (pEdge->FromY <= Scanline && pEdge->ToY > Scanline)
        {
            POLYGONFILL_UpdateScanline(pEdge, Scanline);
            POLYGONFILL_ActiveListInsert(ActiveHead, pEdge);
        }
    }
}

BOOL FASTCALL
IntFillPolygon(
    PDC dc,
    SURFACE *psurf,
    BRUSHOBJ *BrushObj,
    CONST PPOINT Points,
    int Count,
    RECTL DestRect,
    POINTL *BrushOrigin,
    ROP4 rop4)
{
    FILL_EDGE_LIST *list = 0;
    FILL_EDGE *ActiveHead = 0;
    FILL_EDGE *pLeft, *pRight;
    int ScanLine, i, Top, Bottom, ClipTop, ClipBottom;

    //DPRINT("IntFillPolygon\n");

    /* Create Edge List. */
    list = POLYGONFILL_MakeEdgeList(Points, Count);
    /* DEBUG_PRINT_EDGELIST(list); */
    if (NULL == list)
        return FALSE;

    /* The scanlines of the polygon, from its edges (the points were wrapped to 28 bits: DestRect is the one of the
     * points before) */
    if (list->Count == 0)
    {
        /* only horizontal edges: no row to fill */
        POLYGONFILL_DestroyEdgeList(list);
        return TRUE;
    }
    Top = list->Edges[0]->FromY;
    Bottom = list->Edges[0]->ToY;
    for (i = 1; i < list->Count; i++)
    {
        Top = min(Top, list->Edges[i]->FromY);
        Bottom = max(Bottom, list->Edges[i]->ToY);
    }

    /* Rows outside the clip bounds (the surface when there is no clip) get no pixels: a polygon that reaches far past
     * them is stepped to the first row inside, not through all the rows before it */
    if (dc->co.iDComplexity == DC_TRIVIAL)
    {
        ClipTop = 0;
        ClipBottom = psurf->SurfObj.sizlBitmap.cy;
    }
    else
    {
        ClipTop = dc->co.rclBounds.top;
        ClipBottom = dc->co.rclBounds.bottom;
    }
    if (Top < ClipTop)
    {
        for (i = 0; i < list->Count; i++)
        {
            FILL_EDGE *pEdge = list->Edges[i];

            if (pEdge->FromY < ClipTop && pEdge->ToY > ClipTop)
                POLYGONFILL_SkipToScanline(pEdge, ClipTop);
        }
        Top = ClipTop;
    }
    Bottom = min(Bottom, ClipBottom);

    /* For each Scanline from Top to Bottom, determine line segments to draw */
    for (ScanLine = Top; ScanLine < Bottom; ++ScanLine)
    {
        POLYGONFILL_BuildActiveList(ScanLine, list, &ActiveHead);
        //DEBUG_PRINT_ACTIVE_EDGELIST(ActiveHead);

        if (!ActiveHead)
        {
            POLYGONFILL_DestroyEdgeList(list);
            return FALSE;
        }

        pLeft = ActiveHead;
        pRight = pLeft->pNext;
        ASSERT(pRight);

        while (NULL != pRight)
        {
            int x1 = pLeft->XIntercept[0];
            int x2 = pRight->XIntercept[1];

            if (x2 > x1)
            {
                RECTL LineRect;
                LineRect.top = ScanLine;
                LineRect.bottom = ScanLine + 1;
                LineRect.left = x1;
                LineRect.right = x2;

                IntEngBitBlt(&psurf->SurfObj,
                             NULL,
                             NULL,
                             (CLIPOBJ *)&dc->co,
                             NULL,
                             &LineRect,
                             NULL,
                             NULL,
                             BrushObj,
                             BrushOrigin,
                             rop4);
            }

            pLeft = pRight->pNext;
            pRight = pLeft ? pLeft->pNext : NULL;
        }
    }

    /* Free Edge List. If any are left. */
    POLYGONFILL_DestroyEdgeList(list);

    return TRUE;
}

/* Fills the polygons, in device coordinates, as one shape: where they cross, the fill mode decides. With bFix the points
 * and their bounds are in 1/16 pixel. */
BOOL FASTCALL
IntFillPolyPolygon(
    PDC dc,
    SURFACE *psurf,
    BRUSHOBJ *BrushObj,
    const POINT *Points,
    const ULONG *Counts,
    ULONG Count,
    const RECTL *Bounds,
    BOOL bFix,
    POINTL *BrushOrigin,
    ROP4 rop4)
{
    PREGION prgn;
    RECTL rcClip, *prc;
    BOOL bEmpty, bResult;
    ULONG i;

    if (dc->co.iDComplexity == DC_TRIVIAL)
        RECTL_vSetRect(&rcClip, 0, 0, psurf->SurfObj.sizlBitmap.cx, psurf->SurfObj.sizlBitmap.cy);
    else
        rcClip = dc->co.rclBounds;

    prgn = IntSysCreateRectpRgn(0, 0, 0, 0);
    if (!prgn)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    bResult = PATH_PolygonsToRegion(Points, Counts, Count, IntGetFillMode(dc), prgn, Bounds, &rcClip, bFix, &bEmpty);
    if (bResult && !bEmpty)
    {
        prc = prgn->Buffer;
        for (i = 0; i < prgn->rdh.nCount; i++, prc++)
        {
            /* The rectangles are sorted from top to bottom */
            if (prc->bottom <= rcClip.top) continue;
            if (prc->top >= rcClip.bottom) break;
            IntEngBitBlt(&psurf->SurfObj, NULL, NULL, (CLIPOBJ *)&dc->co, NULL, prc, NULL, NULL, BrushObj, BrushOrigin, rop4);
        }
    }
    REGION_Delete(prgn);
    return bResult;
}

/* EOF */
