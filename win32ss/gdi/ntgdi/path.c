/*
 * PROJECT:         ReactOS win32 kernel mode subsystem
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            win32ss/gdi/ntgdi/path.c
 * PURPOSE:         Graphics paths (BeginPath, EndPath etc.)
 * PROGRAMMER:      Copyright 1997, 1998 Martin Boehme
 *                            1999 Huw D M Davies
 *                            2005 Dmitry Timoshkov
 *                            2018 Katayama Hirofumi MZ
 */

#include <win32k.h>
#include <suppress.h>

DBG_DEFAULT_CHANNEL(GdiPath);

#ifdef _MSC_VER
#pragma warning(disable:4244)
#endif

static BOOL PATH_EllipseRot(DC *dc, INT x1, INT y1, INT x2, INT y2);
static BOOL PATH_RoundRectRot(DC *dc, INT x1, INT y1, INT x2, INT y2, INT ell_width, INT ell_height);
static BOOL PATH_ArcRot(DC *dc, INT x1, INT y1, INT x2, INT y2, INT xStart, INT yStart, INT xEnd, INT yEnd, INT direction, INT lines);

#define NUM_ENTRIES_INITIAL 16  /* Initial size of points / flags arrays  */

#define GROW_FACTOR_NUMER    2  /* Numerator of grow factor for the array */
#define GROW_FACTOR_DENOM    1  /* Denominator of grow factor             */

#if DBG
static int PathCount = 0;
#endif

/***********************************************************************
 * Internal functions
 */

#if DBG
INT
FASTCALL
PATH_iDbgArmAllocFailure(
    _In_reads_bytes_opt_(cjIn) PVOID pvIn,
    _In_ INT cjIn)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    LONG lAllowed;
    INT iRet;

    if (!pti || !pvIn || cjIn != sizeof(LONG))
        return -1;

    _SEH2_TRY
    {
        ProbeForRead(pvIn, sizeof(LONG), 1);
        lAllowed = *(LONG *)pvIn;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return -1);
    }
    _SEH2_END;

    /* Returns 2 when a failure was injected since the previous arming, else 1 */
    iRet = pti->bDbgPathFailFired ? 2 : 1;
    pti->bDbgPathFailFired = FALSE;
    pti->bDbgPathFailArmed = (lAllowed >= 0);
    pti->lDbgPathFailCountdown = lAllowed;
    return iRet;
}

static
BOOL
PATH_bDbgFailAlloc(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    if (!pti || !pti->bDbgPathFailArmed)
        return FALSE;

    if (pti->lDbgPathFailCountdown > 0)
    {
        pti->lDbgPathFailCountdown--;
        return FALSE;
    }

    /* One failure per arming */
    pti->bDbgPathFailArmed = FALSE;
    pti->bDbgPathFailFired = TRUE;
    ERR("Injected path allocation failure\n");
    return TRUE;
}
#define PATH_DBG_FAIL_ALLOC() PATH_bDbgFailAlloc()
#else
#define PATH_DBG_FAIL_ALLOC() FALSE
#endif

/* Makes a path with room for count entries; NULL (and ERROR_NOT_ENOUGH_MEMORY) when an allocation fails */
PPATH FASTCALL
PATH_CreatePath(int count)
{
    PPATH pPath = PATH_DBG_FAIL_ALLOC() ? NULL : PATH_AllocPathWithHandle();

    if (!pPath)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }

    TRACE("CreatePath p 0x%p\n", pPath);
    // Path handles are shared. Also due to recursion with in the same thread.
    GDIOBJ_vUnlockObject((POBJ)pPath);       // Unlock
    pPath = PATH_LockPath(pPath->BaseObject.hHmgr); // Share Lock.

    /* Make sure that path is empty */
    PATH_EmptyPath(pPath);

    count = max( NUM_ENTRIES_INITIAL, count );

    pPath->pPoints = PATH_DBG_FAIL_ALLOC() ? NULL :
                     (POINT *)ExAllocatePoolWithTag(PagedPool, count * sizeof(POINT), TAG_PATH);
    pPath->pFlags = (!pPath->pPoints || PATH_DBG_FAIL_ALLOC()) ? NULL :
                    (BYTE *)ExAllocatePoolWithTag(PagedPool, count * sizeof(BYTE), TAG_PATH);
    if (!pPath->pFlags)
    {
        HPATH hPath = pPath->BaseObject.hHmgr;

        /* PATH_Delete frees the point array */
        PATH_UnlockPath(pPath);
        PATH_Delete(hPath);
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }

    pPath->numEntriesAllocated = count;
    RtlZeroMemory( pPath->pPoints, count * sizeof(POINT));
    RtlZeroMemory( pPath->pFlags, count * sizeof(BYTE));

    /* Initialize variables for new path */
    pPath->numEntriesUsed = 0;
    pPath->newStroke = TRUE;
    pPath->state     = PATH_Open;
    pPath->pos.x = pPath->pos.y = 0;
#if DBG
    PathCount++;
    TRACE("Create Path %d\n",PathCount);
#endif
    return pPath;
}

/* PATH_DestroyGdiPath
 *
 * Destroys a GdiPath structure (frees the memory in the arrays).
 */
VOID
FASTCALL
PATH_DestroyGdiPath(PPATH pPath)
{
    ASSERT(pPath != NULL);

    if (pPath->pPoints) ExFreePoolWithTag(pPath->pPoints, TAG_PATH);
    if (pPath->pFlags) ExFreePoolWithTag(pPath->pFlags, TAG_PATH);
}

BOOL
FASTCALL
PATH_Delete(HPATH hPath)
{
    PPATH pPath;
    if (!hPath) return FALSE;
    pPath = PATH_LockPath(hPath);
    if (!pPath) return FALSE;
    PATH_DestroyGdiPath(pPath);
    GDIOBJ_vDeleteObject(&pPath->BaseObject);
#if DBG
    PathCount--;
    TRACE("Delete Path %d\n",PathCount);
#endif
    return TRUE;
}


VOID
FASTCALL
IntGdiCloseFigure(PPATH pPath)
{
    ASSERT(pPath->state == PATH_Open);

    // FIXME: Shouldn't we draw a line to the beginning of the figure?
    // Set PT_CLOSEFIGURE on the last entry and start a new stroke
    if (pPath->numEntriesUsed)
    {
        pPath->pFlags[pPath->numEntriesUsed - 1] |= PT_CLOSEFIGURE;
        pPath->newStroke = TRUE;
    }
}

/* MSDN: This fails if the device coordinates exceed 27 bits, or if the converted
         logical coordinates exceed 32 bits. */
BOOL
FASTCALL
GdiPathDPtoLP(
    PDC pdc,
    PPOINT ppt,
    INT count)
{
    XFORMOBJ xo;

    /* The matrix is recalculated on demand (a change of the mapping or of the world transform only marks it invalid):
       bring it up to date, or the points come out with the transform that was current when it was last used */
    XFORMOBJ_vInit(&xo, DC_pmxDeviceToWorld(pdc));
    return XFORMOBJ_bApplyXform(&xo, XF_LTOL, count, (PPOINTL)ppt, (PPOINTL)ppt);
}

/* PATH_InitGdiPath
 *
 * Initializes the GdiPath structure.
 */
VOID
FASTCALL
PATH_InitGdiPath(
    PPATH pPath)
{
    ASSERT(pPath != NULL);

    pPath->state = PATH_Null;
    pPath->pPoints = NULL;
    pPath->pFlags = NULL;
    pPath->numEntriesUsed = 0;
    pPath->numEntriesAllocated = 0;
}

/* PATH_AssignGdiPath
 *
 * Copies the GdiPath structure "pPathSrc" to "pPathDest". A deep copy is
 * performed, i.e. the contents of the pPoints and pFlags arrays are copied,
 * not just the pointers. Since this means that the arrays in pPathDest may
 * need to be resized, pPathDest should have been initialized using
 * PATH_InitGdiPath (in C++, this function would be an assignment operator,
 * not a copy constructor).
 * Returns TRUE if successful, else FALSE.
 */
BOOL
FASTCALL
PATH_AssignGdiPath(
    PPATH pPathDest,
    const PPATH pPathSrc)
{
    ASSERT(pPathDest != NULL && pPathSrc != NULL);

    /* Make sure destination arrays are big enough */
    if (!PATH_ReserveEntries(pPathDest, pPathSrc->numEntriesUsed))
        return FALSE;

    /* Perform the copy operation */
    memcpy(pPathDest->pPoints, pPathSrc->pPoints, sizeof(POINT)*pPathSrc->numEntriesUsed);
    memcpy(pPathDest->pFlags,  pPathSrc->pFlags,  sizeof(BYTE)*pPathSrc->numEntriesUsed);

    pPathDest->pos = pPathSrc->pos;
    pPathDest->state = pPathSrc->state;
    pPathDest->numEntriesUsed = pPathSrc->numEntriesUsed;
    pPathDest->newStroke = pPathSrc->newStroke;
    return TRUE;
}

BOOL PATH_SavePath( DC *dst, DC *src )
{
    PPATH pdstPath, psrcPath = PATH_LockPath(src->dclevel.hPath);
    TRACE("PATH_SavePath\n");
    if (psrcPath)
    {
       TRACE("PATH_SavePath 1\n");

       pdstPath = PATH_CreatePath(psrcPath->numEntriesAllocated);
       if (!pdstPath)
       {
          /* No memory: the saved state has no path */
          PATH_UnlockPath(psrcPath);
          return FALSE;
       }

       dst->dclevel.flPath = src->dclevel.flPath;

       dst->dclevel.hPath = pdstPath->BaseObject.hHmgr;

       PATH_AssignGdiPath(pdstPath, psrcPath);

       PATH_UnlockPath(pdstPath);
       PATH_UnlockPath(psrcPath);
    }
    return TRUE;
}

BOOL PATH_RestorePath( DC *dst, DC *src )
{
    TRACE("PATH_RestorePath\n");

    if (dst->dclevel.hPath == NULL)
    {
       PPATH pdstPath, psrcPath = PATH_LockPath(src->dclevel.hPath);
       TRACE("PATH_RestorePath 1\n");
       if (!psrcPath)
          return FALSE;
       pdstPath = PATH_CreatePath(psrcPath->numEntriesAllocated);
       if (!pdstPath)
       {
          /* No memory: the DC stays without a path */
          PATH_UnlockPath(psrcPath);
          return FALSE;
       }
       dst->dclevel.flPath = src->dclevel.flPath;
       dst->dclevel.hPath = pdstPath->BaseObject.hHmgr;

       PATH_AssignGdiPath(pdstPath, psrcPath);

       PATH_UnlockPath(pdstPath);
       PATH_UnlockPath(psrcPath);
    }
    else
    {
       PPATH pdstPath, psrcPath = PATH_LockPath(src->dclevel.hPath);
       pdstPath = PATH_LockPath(dst->dclevel.hPath);
       TRACE("PATH_RestorePath 2\n");
       dst->dclevel.flPath = src->dclevel.flPath & (DCPATH_CLOCKWISE|DCPATH_ACTIVE);
       PATH_AssignGdiPath(pdstPath, psrcPath);

       PATH_UnlockPath(pdstPath);
       PATH_UnlockPath(psrcPath);
    }
    return TRUE;
}

/* PATH_EmptyPath
 *
 * Removes all entries from the path and sets the path state to PATH_Null.
 */
VOID
FASTCALL
PATH_EmptyPath(PPATH pPath)
{
    ASSERT(pPath != NULL);

    pPath->state = PATH_Null;
    pPath->numEntriesUsed = 0;
}

/* PATH_AddEntry
 *
 * Adds an entry to the path. For "flags", pass either PT_MOVETO, PT_LINETO
 * or PT_BEZIERTO, optionally ORed with PT_CLOSEFIGURE. Returns TRUE if
 * successful, FALSE otherwise (e.g. if not enough memory was available).
 */
BOOL
FASTCALL
PATH_AddEntry(
    PPATH pPath,
    const POINT *pPoint,
    BYTE flags)
{
    ASSERT(pPath != NULL);

    /* FIXME: If newStroke is true, perhaps we want to check that we're
     * getting a PT_MOVETO
     */
    TRACE("(%d,%d) - %d\n", pPoint->x, pPoint->y, flags);

    /* Reserve enough memory for an extra path entry */
    if (!PATH_ReserveEntries(pPath, pPath->numEntriesUsed + 1))
        return FALSE;

    /* Store information in path entry */
    pPath->pPoints[pPath->numEntriesUsed] = *pPoint;
    pPath->pFlags[pPath->numEntriesUsed] = flags;

    /* Increment entry count */
    pPath->numEntriesUsed++;

    return TRUE;
}

/* PATH_ReserveEntries
 *
 * Ensures that at least "numEntries" entries (for points and flags) have
 * been allocated; allocates larger arrays and copies the existing entries
 * to those arrays, if necessary. Returns TRUE if successful, else FALSE.
 */
BOOL
FASTCALL
PATH_ReserveEntries(
    PPATH pPath,
    INT numEntries)
{
    INT numEntriesToAllocate;
    POINT *pPointsNew;
    BYTE *pFlagsNew;

    ASSERT(pPath != NULL);
    ASSERT(numEntries >= 0);

    /* Do we have to allocate more memory? */
    if (numEntries > pPath->numEntriesAllocated)
    {
        /* Find number of entries to allocate. We let the size of the array
         * grow exponentially, since that will guarantee linear time
         * complexity. */
        if (pPath->numEntriesAllocated)
        {
            numEntriesToAllocate = pPath->numEntriesAllocated;
            while (numEntriesToAllocate < numEntries)
                numEntriesToAllocate = numEntriesToAllocate * GROW_FACTOR_NUMER / GROW_FACTOR_DENOM;
        }
        else
            numEntriesToAllocate = numEntries;

        /* Allocate new arrays */
        pPointsNew = (POINT *)ExAllocatePoolWithTag(PagedPool, numEntriesToAllocate * sizeof(POINT), TAG_PATH);
        if (!pPointsNew)
            return FALSE;

        pFlagsNew = (BYTE *)ExAllocatePoolWithTag(PagedPool, numEntriesToAllocate * sizeof(BYTE), TAG_PATH);
        if (!pFlagsNew)
        {
            ExFreePoolWithTag(pPointsNew, TAG_PATH);
            return FALSE;
        }

        /* Copy old arrays to new arrays and discard old arrays */
        if (pPath->pPoints)
        {
            ASSERT(pPath->pFlags);

            memcpy(pPointsNew, pPath->pPoints, sizeof(POINT)*pPath->numEntriesUsed);
            memcpy(pFlagsNew, pPath->pFlags, sizeof(BYTE)*pPath->numEntriesUsed);

            ExFreePoolWithTag(pPath->pPoints, TAG_PATH);
            ExFreePoolWithTag(pPath->pFlags, TAG_PATH);
        }

        pPath->pPoints = pPointsNew;
        pPath->pFlags = pFlagsNew;
        pPath->numEntriesAllocated = numEntriesToAllocate;
    }

    return TRUE;
}

/* The conversion of a FLOATOBJ to a LONG that PATH_ScaleNormalizedPoint needs: to the nearest, as the emulation of i386
 * does. FLOATOBJ is a plain float on the other architectures, whose conversion truncates, which put the points of an arc
 * (the ends of Arc, Pie and Chord) a pixel off on amd64. */
#ifdef _M_IX86
#define PATH_bFloatObjToLong(pf, pl) FLOATOBJ_bConvertToLong(pf, pl)
#else
static
BOOL
PATH_bFloatObjToLong(FLOATOBJ *pf, PLONG pl)
{
    FLOAT f = (FLOAT)*pf;

    if (!(f > -1073741824.0f && f < 1073741824.0f))
        return FALSE;
    *pl = (LONG)(f < 0 ? f - 0.5f : f + 0.5f);
    return TRUE;
}
#endif

/* PATH_ScaleNormalizedPoint
 *
 * Scales a normalized point (x, y) with respect to the box whose corners are
 * passed in "corners". The point is stored in "*pPoint". The normalized
 * coordinates (-1.0, -1.0) correspond to corners[0], the coordinates
 * (1.0, 1.0) correspond to corners[1].
 */
static
BOOLEAN
PATH_ScaleNormalizedPoint(
    POINT corners[],
    FLOATL x,
    FLOATL y,
    POINT *pPoint)
{
    FLOATOBJ tmp;

    ASSERT(corners);
    ASSERT(pPoint);

    /* pPoint->x = (double)corners[0].x + (double)(corners[1].x - corners[0].x) * 0.5 * (x + 1.0); */
    FLOATOBJ_SetFloat(&tmp, x);
    FLOATOBJ_Add(&tmp, (FLOATOBJ*)&gef1);
    FLOATOBJ_Div(&tmp, (FLOATOBJ*)&gef2);
    FLOATOBJ_MulLong(&tmp, corners[1].x - corners[0].x);
    FLOATOBJ_AddLong(&tmp, corners[0].x);
    if (!PATH_bFloatObjToLong(&tmp, &pPoint->x))
        return FALSE;

    /* pPoint->y = (double)corners[0].y + (double)(corners[1].y - corners[0].y) * 0.5 * (y + 1.0); */
    FLOATOBJ_SetFloat(&tmp, y);
    FLOATOBJ_Add(&tmp, (FLOATOBJ*)&gef1);
    FLOATOBJ_Div(&tmp, (FLOATOBJ*)&gef2);
    FLOATOBJ_MulLong(&tmp, corners[1].y - corners[0].y);
    FLOATOBJ_AddLong(&tmp, corners[0].y);
    if (!PATH_bFloatObjToLong(&tmp, &pPoint->y))
        return FALSE;
    return TRUE;
}

/* PATH_NormalizePoint
 *
 * Normalizes a point with respect to the box whose corners are passed in
 * corners. The normalized coordinates are stored in *pX and *pY.
 */
static
VOID
PATH_NormalizePoint(
    POINTL corners[],
    const POINTL *pPoint,
    FLOATL *pX,
    FLOATL *pY)
{
    FLOATOBJ tmp;

    ASSERT(corners);
    ASSERT(pPoint);
    ASSERT(pX);
    ASSERT(pY);

    /* *pX = (float)(pPoint->x - corners[0].x) / (float)(corners[1].x - corners[0].x) * 2.0 - 1.0; */
    FLOATOBJ_SetLong(&tmp, (pPoint->x - corners[0].x) * 2);
    FLOATOBJ_DivLong(&tmp, corners[1].x - corners[0].x);
    FLOATOBJ_Sub(&tmp, (PFLOATOBJ)&gef1);
    *pX = FLOATOBJ_GetFloat(&tmp);

    /* *pY = (float)(pPoint->y - corners[0].y) / (float)(corners[1].y - corners[0].y) * 2.0 - 1.0; */
    FLOATOBJ_SetLong(&tmp, (pPoint->y - corners[0].y) * 2);
    FLOATOBJ_DivLong(&tmp, corners[1].y - corners[0].y);
    FLOATOBJ_Sub(&tmp, (PFLOATOBJ)&gef1);
    *pY = FLOATOBJ_GetFloat(&tmp);
}

/* PATH_CheckCorners
 *
 * Helper function for PATH_RoundRect() and PATH_Rectangle()
 */
static
BOOL
PATH_CheckRect(
    DC *dc,
    RECTL* rect,
    INT x1,
    INT y1,
    INT x2,
    INT y2)
{
    PDC_ATTR pdcattr = dc->pdcattr;

    /* Convert points to device coordinates */
    RECTL_vSetRect(rect, x1, y1, x2, y2);
    IntLPtoDPShape(dc, rect);

    /* Make sure first corner is top left and second corner is bottom right */
    RECTL_vMakeWellOrdered(rect);

    /* In GM_COMPATIBLE, don't include bottom and right edges */
    if (pdcattr->iGraphicsMode == GM_COMPATIBLE)
    {
        if (rect->left == rect->right) return FALSE;
        if (rect->top == rect->bottom) return FALSE;
        rect->right--;
        rect->bottom--;
    }
    return TRUE;
}

/* add a number of points, converting them to device coords */
/* return a pointer to the first type byte so it can be fixed up if necessary */
static BYTE *add_log_points( DC *dc, PPATH path, const POINT *points,
                             DWORD count, BYTE type, BOOL bExtraPt)
{
    BYTE *ret;

    if (!PATH_ReserveEntries( path, path->numEntriesUsed + count )) return NULL;

    ret = &path->pFlags[path->numEntriesUsed];

    if (bExtraPt && path->numEntriesUsed == 1)
    {
        memcpy(&path->pPoints[0], points, (count + 1) * sizeof(*points));
        IntLPtoDP(dc, &path->pPoints[0], count + 1);
    }
    else
    {
        memcpy(&path->pPoints[path->numEntriesUsed], points, count * sizeof(*points));
        IntLPtoDP(dc, &path->pPoints[path->numEntriesUsed], count);
    }

    memset( ret, type, count );
    path->numEntriesUsed += count;
    return ret;
}

/* add a number of points that are already in device coords */
/* return a pointer to the first type byte so it can be fixed up if necessary */
static BYTE *add_points( PPATH path, const POINT *points, DWORD count, BYTE type )
{
    BYTE *ret;

    if (!PATH_ReserveEntries( path, path->numEntriesUsed + count )) return NULL;

    ret = &path->pFlags[path->numEntriesUsed];
    memcpy( &path->pPoints[path->numEntriesUsed], points, count * sizeof(*points) );
    memset( ret, type, count );
    path->numEntriesUsed += count;
    return ret;
}

/* reverse the order of an array of points */
static void reverse_points( POINT *points, UINT count )
{
    UINT i;
    for (i = 0; i < count / 2; i++)
    {
        POINT pt = points[i];
        points[i] = points[count - i - 1];
        points[count - i - 1] = pt;
    }
}

/* start a new path stroke if necessary */
static BOOL start_new_stroke( PPATH path )
{
    if (!path->newStroke && path->numEntriesUsed &&
        !(path->pFlags[path->numEntriesUsed - 1] & PT_CLOSEFIGURE) &&
        path->pPoints[path->numEntriesUsed - 1].x == path->pos.x &&
        path->pPoints[path->numEntriesUsed - 1].y == path->pos.y)
        return TRUE;

    path->newStroke = FALSE;
    return add_points( path, &path->pos, 1, PT_MOVETO ) != NULL;
}

/* set current position to the last point that was added to the path */
static void update_current_pos( PPATH path )
{
    ASSERT(path->numEntriesUsed);
    path->pos = path->pPoints[path->numEntriesUsed - 1];
}

/* close the current figure */
static void close_figure( PPATH path )
{
    ASSERT(path->numEntriesUsed);
    path->pFlags[path->numEntriesUsed - 1] |= PT_CLOSEFIGURE;
}

/* add a number of points, starting a new stroke if necessary */
static BOOL add_log_points_new_stroke( DC *dc, PPATH path, const POINT *points,
                                       DWORD count, BYTE type, BOOL bExtraPt)
{
    if (!start_new_stroke( path )) return FALSE;
    if (!add_log_points(dc, path, points, count, type, bExtraPt)) return FALSE;
    update_current_pos( path );

    TRACE("ALPNS : Pos X %d Y %d\n",path->pos.x, path->pos.y);
    IntGdiMoveToEx(dc, path->pos.x, path->pos.y, NULL);

    return TRUE;
}

/* PATH_MoveTo
 *
 * Should be called when a MoveTo is performed on a DC that has an
 * open path. This starts a new stroke. Returns TRUE if successful, else
 * FALSE.
 */
BOOL
FASTCALL
PATH_MoveTo(
    PDC dc,
    PPATH pPath)
{
    if (!pPath) return FALSE;

    // GDI32 : Signal from user space of a change in position.
    if (dc->pdcattr->ulDirty_ & DIRTY_STYLESTATE)
    {
       TRACE("MoveTo has changed\n");
       pPath->newStroke = TRUE;
       // Set position and clear the signal flag.
       IntGetCurrentPositionEx(dc, &pPath->pos);
       IntLPtoDP( dc, &pPath->pos, 1 );
       return TRUE;
    }

    return FALSE;
}

/* PATH_LineTo
 *
 * Should be called when a LineTo is performed on a DC that has an
 * open path. This adds a PT_LINETO entry to the path (and possibly
 * a PT_MOVETO entry, if this is the first LineTo in a stroke).
 * Returns TRUE if successful, else FALSE.
 */
BOOL
FASTCALL
PATH_LineTo(
    PDC dc,
    INT x,
    INT y)
{
    BOOL Ret;
    PPATH pPath;
    POINT point, pointCurPos;

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath) return FALSE;

    point.x = x;
    point.y = y;

    // Coalesce a MoveTo point.
    if ( !PATH_MoveTo(dc, pPath) )
    {
       /* Add a PT_MOVETO if necessary */
       if (pPath->newStroke)
       {
           TRACE("Line To : New Stroke\n");
           pPath->newStroke = FALSE;
           IntGetCurrentPositionEx(dc, &pointCurPos);
           CoordLPtoDP(dc, &pointCurPos);
           if (!PATH_AddEntry(pPath, &pointCurPos, PT_MOVETO))
           {
               PATH_UnlockPath(pPath);
               return FALSE;
           }
       }
    }
    Ret = add_log_points_new_stroke(dc, pPath, &point, 1, PT_LINETO , FALSE);
    PATH_UnlockPath(pPath);
    return Ret;
}

/* PATH_Rectangle
 *
 * Should be called when a call to Rectangle is performed on a DC that has
 * an open path. Returns TRUE if successful, else FALSE.
 */
BOOL
FASTCALL
PATH_Rectangle(
    PDC dc,
    INT x1,
    INT y1,
    INT x2,
    INT y2)
{
    PPATH pPath;
    RECTL rect;
    POINTL points[4];
    BYTE *type;

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath) return FALSE;

    if (!PATH_CheckRect(dc, &rect, x1, y1, x2, y2))
    {
        PATH_UnlockPath(pPath);
        return TRUE;
    }

    points[0].x = rect.right; points[0].y = rect.top;
    points[1].x = rect.left; points[1].y = rect.top;
    points[2].x = rect.left; points[2].y = rect.bottom;
    points[3].x = rect.right; points[3].y = rect.bottom;

    if (dc->dclevel.flPath & DCPATH_CLOCKWISE) reverse_points(points, 4 );

    if (!(type = add_points( pPath, points, 4, PT_LINETO )))
    {
       PATH_UnlockPath(pPath);
       return FALSE;
    }
    type[0] = PT_MOVETO;

    /* Close the rectangle figure */
    IntGdiCloseFigure(pPath) ;
    PATH_UnlockPath(pPath);
    return TRUE;
}

/* PATH_RoundRect
 *
 * Should be called when a call to RoundRect is performed on a DC that has
 * an open path. Returns TRUE if successful, else FALSE.
 *
 */
BOOL
PATH_RoundRect(
    DC *dc,
    INT x1,
    INT y1,
    INT x2,
    INT y2,
    INT ell_width,
    INT ell_height)
{
    PPATH pPath;
    RECTL rect, ellipse;
    POINT points[16];
    BYTE *type;
    INT xOffset, yOffset;
    INT ell_width_l, ell_width_r, ell_height_t, ell_height_b;

    if (!ell_width || !ell_height) return PATH_Rectangle( dc, x1, y1, x2, y2 );

    /* Under a rotation the corners do not describe the shape */
    if (PATH_IsWorldRotated(dc))
        return PATH_RoundRectRot(dc, x1, y1, x2, y2, ell_width, ell_height);

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath) return FALSE;

    if (!PATH_CheckRect(dc, &rect, x1, y1, x2, y2))
    {
        PATH_UnlockPath(pPath);
        return TRUE;
    }

    RECTL_vSetRect(&ellipse, 0, 0, ell_width, ell_height);
    IntLPtoDP( dc, (PPOINT)&ellipse, 2 );
    RECTL_vMakeWellOrdered(&ellipse);
    ell_width = min(RECTL_lGetWidth(&ellipse), RECTL_lGetWidth(&rect));
    ell_height = min(RECTL_lGetHeight(&ellipse), RECTL_lGetHeight(&rect));

    /*
     * See here to understand what's happening
     * https://stackoverflow.com/questions/1734745/how-to-create-circle-with-b%C3%A9zier-curves
     */
    xOffset = EngMulDiv(ell_width, 44771525, 200000000); /* w * (1 - 0.5522847) / 2 */
    yOffset = EngMulDiv(ell_height, 44771525, 200000000); /* h * (1 - 0.5522847) / 2 */
    TRACE("xOffset %d, yOffset %d, Rect WxH: %dx%d.\n",
        xOffset, yOffset, RECTL_lGetWidth(&rect), RECTL_lGetHeight(&rect));

    /*
     * Get half width & height.
     * Do not use integer division, we need the rounding made by EngMulDiv.
     */
    /* The left and top halves are the rounded ones and the right and bottom ones the rest: when the corner ellipse is as
       wide as the box (odd sizes) the line between the corners has no length instead of running backwards by a pixel. */
    ell_width_l = EngMulDiv(ell_width, 1, 2);
    ell_width_r = ell_width - ell_width_l;
    ell_height_t = EngMulDiv(ell_height, 1, 2);
    ell_height_b = ell_height - ell_height_t;

    /* starting point */
    points[0].x  = rect.right;
    points[0].y  = rect.top + ell_height_t;
    /* first curve */
    points[1].x = rect.right;
    points[1].y = rect.top + yOffset;
    points[2].x = rect.right - xOffset;
    points[2].y = rect.top;
    points[3].x  = rect.right - ell_width_r;
    points[3].y  = rect.top;
    /* horizontal line */
    points[4].x  = rect.left + ell_width_l;
    points[4].y  = rect.top;
    /* second curve */
    points[5].x  = rect.left + xOffset;
    points[5].y  = rect.top;
    points[6].x  = rect.left;
    points[6].y  = rect.top + yOffset;
    points[7].x  = rect.left;
    points[7].y  = rect.top + ell_height_t;
    /* vertical line */
    points[8].x  = rect.left;
    points[8].y  = rect.bottom - ell_height_b;
    /* third curve */
    points[9].x  = rect.left;
    points[9].y  = rect.bottom - yOffset;
    points[10].x = rect.left + xOffset;
    points[10].y = rect.bottom;
    points[11].x = rect.left + ell_width_l;
    points[11].y = rect.bottom;
    /* horizontal line */
    points[12].x = rect.right - ell_width_r;
    points[12].y = rect.bottom;
    /* fourth curve */
    points[13].x = rect.right - xOffset;
    points[13].y = rect.bottom;
    points[14].x = rect.right;
    points[14].y = rect.bottom - yOffset;
    points[15].x = rect.right;
    points[15].y = rect.bottom - ell_height_b;

    if (dc->dclevel.flPath & DCPATH_CLOCKWISE) reverse_points( points, 16 );
    if (!(type = add_points( pPath, points, 16, PT_BEZIERTO )))
    {
       PATH_UnlockPath(pPath);
       return FALSE;
    }
    type[0] = PT_MOVETO;
    type[4] = type[8] = type[12] = PT_LINETO;

    IntGdiCloseFigure(pPath);
    PATH_UnlockPath(pPath);
    return TRUE;
}

/* PATH_Ellipse
 *
 */
BOOL
PATH_Ellipse(
    PDC dc,
    INT x1,
    INT y1,
    INT x2,
    INT y2)
{
    PPATH pPath;
    POINT points[13];
    RECTL rect;
    BYTE *type;
    LONG xRadius, yRadius, xOffset, yOffset;
    POINT left, top, right, bottom;

    TRACE("PATH_Ellipse: %p -> (%d, %d) - (%d, %d)\n",
            dc, x1, y1, x2, y2);

    /* Under a rotation the corners do not describe the shape */
    if (PATH_IsWorldRotated(dc))
        return PATH_EllipseRot(dc, x1, y1, x2, y2);

    if (!PATH_CheckRect(dc, &rect, x1, y1, x2, y2))
    {
        return TRUE;
    }

    xRadius = RECTL_lGetWidth(&rect) / 2;
    yRadius = RECTL_lGetHeight(&rect) / 2;

    /* Get the four points which box our ellipse */
    left.x = rect.left; left.y = rect.top + yRadius;
    top.x = rect.left + xRadius; top.y = rect.top;
    right.x = rect.right; right.y = rect.bottom - yRadius;
    bottom.x = rect.right - xRadius; bottom.y = rect.bottom;

    /*
     * See here to understand what's happening
     * https://stackoverflow.com/questions/1734745/how-to-create-circle-with-b%C3%A9zier-curves
     */
    xOffset = EngMulDiv(RECTL_lGetWidth(&rect), 55428475, 200000000); /* w * 0.55428475 / 2 */
    yOffset = EngMulDiv(RECTL_lGetHeight(&rect), 55428475, 200000000); /* h * 0.55428475 / 2 */
    TRACE("xOffset %d, yOffset %d, Rect WxH: %dx%d.\n",
        xOffset, yOffset, RECTL_lGetWidth(&rect), RECTL_lGetHeight(&rect));

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath)
        return FALSE;

    /* Starting point: Right */
    points[0] = right;

    /* first curve - going up, left */
    points[1] = right;
    points[1].y -= yOffset;
    points[2] = top;
    points[2].x += xOffset;

    /* top */
    points[3] = top;

    /* second curve - going left, down*/
    points[4] = top;
    points[4].x -= xOffset;
    points[5] = left;
    points[5].y -= yOffset;

    /* Left */
    points[6] = left;

    /* Third curve - going down, right */
    points[7] = left;
    points[7].y += yOffset;
    points[8] = bottom;
    points[8].x -= xOffset;

    /* bottom */
    points[9] = bottom;

    /* Fourth curve - Going right, up */
    points[10] = bottom;
    points[10].x += xOffset;
    points[11] = right;
    points[11].y += yOffset;

    /* Back to starting point */
    points[12] = right;

    if (dc->dclevel.flPath & DCPATH_CLOCKWISE) reverse_points( points, 13 );
    if (!(type = add_points( pPath, points, 13, PT_BEZIERTO )))
    {
        ERR("PATH_Ellipse No add\n");
        PATH_UnlockPath(pPath);
        return FALSE;
    }
    type[0] = PT_MOVETO;

    IntGdiCloseFigure(pPath);
    PATH_UnlockPath(pPath);
    return TRUE;
}

/* PATH_DoArcPart
 *
 * Creates a Bezier spline that corresponds to part of an arc and appends the
 * corresponding points to the path. The start and end angles are passed in
 * "angleStart" and "angleEnd"; these angles should span a quarter circle
 * at most. If "startEntryType" is non-zero, an entry of that type for the first
 * control point is added to the path; otherwise, it is assumed that the current
 * position is equal to the first control point.
 */
static
BOOL
PATH_DoArcPart(
    PPATH pPath,
    POINT corners[],
    double angleStart,
    double angleEnd,
    BYTE startEntryType)
{
    double  halfAngle, a;
    float  xNorm[4], yNorm[4];
    POINT points[4];
    BYTE *type;
    int i, start;

    ASSERT(fabs(angleEnd - angleStart) <= M_PI_2);

    /* FIXME: Is there an easier way of computing this? */

    /* Compute control points */
    halfAngle = (angleEnd - angleStart) / 2.0;
    if (fabs(halfAngle) > 1e-8)
    {
        a = 4.0 / 3.0 * (1 - cos(halfAngle)) / sin(halfAngle);
        xNorm[0] = cos(angleStart);
        yNorm[0] = sin(angleStart);
        xNorm[1] = xNorm[0] - a * yNorm[0];
        yNorm[1] = yNorm[0] + a * xNorm[0];
        xNorm[3] = cos(angleEnd);
        yNorm[3] = sin(angleEnd);
        xNorm[2] = xNorm[3] + a * yNorm[3];
        yNorm[2] = yNorm[3] - a * xNorm[3];
    }
    else
        for (i = 0; i < 4; i++)
        {
            xNorm[i] = cos(angleStart);
            yNorm[i] = sin(angleStart);
        }

    /* Add starting point to path if desired */
    start = !startEntryType;

    /* Add remaining control points */
    for (i = start; i < 4; i++)
    {
        if (!PATH_ScaleNormalizedPoint(corners, *(FLOATL*)&xNorm[i], *(FLOATL*)&yNorm[i], &points[i]))
            return FALSE;
    }
    if (!(type = add_points( pPath, points + start, 4 - start, PT_BEZIERTO ))) return FALSE;
    if (!start) type[0] = startEntryType;

    return TRUE;
}

/* PATH_Arc
 *
 * Should be called when a call to Arc is performed on a DC that has
 * an open path. This adds up to five Bezier splines representing the arc
 * to the path. When 'lines' is 1, we add 1 extra line to get a chord,
 * when 'lines' is 2, we add 2 extra lines to get a pie, and when 'lines' is
 * -1 we add 1 extra line from the current DC position to the starting position
 * of the arc before drawing the arc itself (arcto). Returns TRUE if successful,
 * else FALSE.
 */
BOOL
FASTCALL
PATH_Arc(
    PDC dc,
    INT x1,
    INT y1,
    INT x2,
    INT y2,
    INT xStart,
    INT yStart,
    INT xEnd,
    INT yEnd,
    INT direction,
    INT lines)
{
    double  angleStart, angleEnd, angleStartQuadrant, angleEndQuadrant = 0.0;
    /* Initialize angleEndQuadrant to silence gcc's warning */
    FLOATL  x, y;
    POINT corners[2], pointStart, pointEnd;
    POINT   centre, pointCurPos;
    BOOL    start, end, Ret = TRUE;
    INT     temp;
    BOOL    clockwise;
    PPATH   pPath;
    INT     nParts = 0, numEntriesOld;
    BOOL    bNewStrokeOld;

    /* FIXME: This function should check for all possible error returns */
    /* FIXME: Do we have to respect newStroke? */

    ASSERT(dc);

    /* Under a rotation the corners do not describe the shape */
    if (x1 != x2 && y1 != y2 && PATH_IsWorldRotated(dc))
        return PATH_ArcRot(dc, x1, y1, x2, y2, xStart, yStart, xEnd, yEnd, direction, lines);

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath) return FALSE;
    numEntriesOld = pPath->numEntriesUsed;
    bNewStrokeOld = pPath->newStroke;

    if (direction)
       clockwise = ((direction == AD_CLOCKWISE) !=0 );
    else
    {
       clockwise = ((dc->dclevel.flPath & DCPATH_CLOCKWISE) != 0);
       /* The direction follows the orientation of the transform as it does for the arcs drawn without a path (see IntArc):
          AngleArc in both graphics modes and the other arcs in GM_ADVANCED run the other way on the screen under a transform that
          turns the orientation round, a path of such an arc included */
       if (PATH_IsArcDirectionTurned(dc))
           clockwise = !clockwise;
    }

    /* Check for zero height / width */
    /* FIXME: Only in GM_COMPATIBLE? */
    if (x1 == x2 || y1 == y2)
    {
        Ret = TRUE;
        goto ArcExit;
    }
    /* Convert points to device coordinates */
    corners[0].x = x1; corners[0].y = y1;
    corners[1].x = x2; corners[1].y = y2;
    pointStart.x = xStart; pointStart.y = yStart;
    pointEnd.x = xEnd; pointEnd.y = yEnd;
    INTERNAL_LPTODP(dc, corners, 2);
    INTERNAL_LPTODP(dc, &pointStart, 1);
    INTERNAL_LPTODP(dc, &pointEnd, 1);

    /* Make sure first corner is top left and second corner is bottom right */
    if (corners[0].x > corners[1].x)
    {
        temp = corners[0].x;
        corners[0].x = corners[1].x;
        corners[1].x = temp;
    }
    if (corners[0].y > corners[1].y)
    {
        temp = corners[0].y;
        corners[0].y = corners[1].y;
        corners[1].y = temp;
    }

    /* A mapping that squashes an axis (a zero extent) leaves the arc without area: nothing to draw (the normalized
       points below would divide by the zero radius, the angles become NaN and the quadrant loop never ends) */
    if (corners[0].x == corners[1].x || corners[0].y == corners[1].y)
    {
        Ret = TRUE;
        goto ArcExit;
    }

    /* Compute start and end angle */
    PATH_NormalizePoint(corners, &pointStart, &x, &y);
    angleStart = atan2(*(FLOAT*)&y, *(FLOAT*)&x);
    PATH_NormalizePoint(corners, &pointEnd, &x, &y);
    angleEnd = atan2(*(FLOAT*)&y, *(FLOAT*)&x);
    if (!(fabs(angleStart) <= M_PI + 1e-6) || !(fabs(angleEnd) <= M_PI + 1e-6))
    {
        Ret = FALSE;
        goto ArcExit;
    }

    /* Make sure the end angle is "on the right side" of the start angle */
    if (clockwise)
    {
        if (angleEnd <= angleStart)
        {
            angleEnd += 2 * M_PI;
            ASSERT(angleEnd >= angleStart);
        }
    }
    else
    {
        if (angleEnd >= angleStart)
        {
            angleEnd -= 2 * M_PI;
            ASSERT(angleEnd <= angleStart);
        }
    }

    /* In GM_COMPATIBLE, don't include bottom and right edges (the circle of AngleArc includes them: its box covers the
       pixels from x-r to x+r on the device, whatever the mapping) */
    if (dc->pdcattr->iGraphicsMode == GM_COMPATIBLE && !(dc->dclevel.flPath & DCPATH_ANGLEARC))
    {
        corners[1].x--;
        corners[1].y--;
    }

    /* arcto: Add a PT_MOVETO only if this is the first entry in a stroke */
    if (lines == GdiTypeArcTo && pPath->newStroke) // -1
    {
        pPath->newStroke = FALSE;
        IntGetCurrentPositionEx(dc, &pointCurPos);
        CoordLPtoDP(dc, &pointCurPos);
        if (!PATH_AddEntry(pPath, &pointCurPos, PT_MOVETO))
        {
            Ret = FALSE;
            goto ArcExit;
        }
    }

    /* Add the arc to the path with one Bezier spline per quadrant that the
     * arc spans */
    start = TRUE;
    end = FALSE;
    do
    {
        /* Determine the start and end angles for this quadrant */
        if (start)
        {
            angleStartQuadrant = angleStart;
            if (clockwise)
                angleEndQuadrant = (floor(angleStart / M_PI_2) + 1.0) * M_PI_2;
            else
                angleEndQuadrant = (ceil(angleStart / M_PI_2) - 1.0) * M_PI_2;
        }
        else
        {
            angleStartQuadrant = angleEndQuadrant;
            if (clockwise)
                angleEndQuadrant += M_PI_2;
            else
                angleEndQuadrant -= M_PI_2;
        }

        /* Have we reached the last part of the arc? */
        if ((clockwise && angleEnd < angleEndQuadrant) ||
            (!clockwise && angleEnd > angleEndQuadrant))
        {
            /* Adjust the end angle for this quadrant */
            angleEndQuadrant = angleEnd;
            end = TRUE;
        }

        /* Add the Bezier spline to the path */
        if (!PATH_DoArcPart(pPath,
                            corners,
                            angleStartQuadrant,
                            angleEndQuadrant,
                            start ? (lines == GdiTypeArcTo ? PT_LINETO : PT_MOVETO) : FALSE)) // -1
        {
            Ret = FALSE;
            goto ArcExit;
        }
        start = FALSE;

        /* The angles span less than 2 * pi: at most five parts */
        if (++nParts > 6)
        {
            Ret = FALSE;
            goto ArcExit;
        }
    }
    while (!end);

    if (lines == GdiTypeArcTo)
    {
       update_current_pos( pPath );
    }
    else /* chord: close figure. pie: add line and close figure */
    if (lines == GdiTypeChord) // 1
    {
        IntGdiCloseFigure(pPath);
    }
    else if (lines == GdiTypePie) // 2
    {
        centre.x = (corners[0].x + corners[1].x) / 2;
        centre.y = (corners[0].y + corners[1].y) / 2;
        if (!PATH_AddEntry(pPath, &centre, PT_LINETO | PT_CLOSEFIGURE))
            Ret = FALSE;
    }
ArcExit:
    if (!Ret)
    {
        /* A failure leaves the path as it was (not with a lone PT_MOVETO) */
        pPath->numEntriesUsed = numEntriesOld;
        pPath->newStroke = bNewStrokeOld;
    }
    PATH_UnlockPath(pPath);
    return Ret;
}

BOOL
FASTCALL
PATH_PolyBezierTo(
    PDC dc,
    const POINT *pts,
    DWORD cbPoints)
{
    PPATH pPath;
    BOOL ret;

    ASSERT(dc);
    ASSERT(pts);
    ASSERT(cbPoints);

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath) return FALSE;

    /* The points are the control and end points only: NtGdiPolyPolyDraw drops the current position that gdi32
       puts first. The stroke starts at the current position: take a MoveToEx that gdi32 made in the DC attribute
       (PATH_MoveTo), then start_new_stroke adds the move to it */
    PATH_MoveTo(dc, pPath);
    ret = add_log_points_new_stroke(dc, pPath, pts, cbPoints, PT_BEZIERTO , FALSE);

    PATH_UnlockPath(pPath);
    return ret;
}

BOOL
FASTCALL
PATH_PolyBezier(
    PDC dc,
    const POINT *pts,
    DWORD cbPoints)
{
    PPATH pPath;
    BYTE *type;

    ASSERT(dc);
    ASSERT(pts);
    ASSERT(cbPoints);

    /* A start point and three points for every curve, as for the curves that are drawn (GDI_Bezier):
       every reader of a path takes the points of a curve three at a time */
    if (cbPoints == 1 || (cbPoints - 1) % 3 != 0) return FALSE;

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath) return FALSE;

    type = add_log_points(dc, pPath, pts, cbPoints, PT_BEZIERTO, FALSE);
    if (!type)
    {
        PATH_UnlockPath(pPath);
        return FALSE;
    }

    type[0] = PT_MOVETO;

    PATH_UnlockPath(pPath);
    return TRUE;
}

BOOL
FASTCALL
PATH_PolyDraw(
    PDC dc,
    const POINT *pts,
    const BYTE *types,
    DWORD cbPoints)
{
    PPATH pPath;
    POINT orig_pos, cur_pos;
    ULONG i, lastmove = 0;

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath) return FALSE;

    if (pPath->state != PATH_Open)
    {
        PATH_UnlockPath(pPath);
        return FALSE;
    }

    for (i = 0; i < pPath->numEntriesUsed; i++) if (pPath->pFlags[i] == PT_MOVETO) lastmove = i;
    orig_pos = pPath->pos;

    IntGetCurrentPositionEx(dc, &cur_pos);

    TRACE("PPD : Current pos X %d Y %d\n",pPath->pos.x, pPath->pos.y);
    TRACE("PPD : last %d pos X %d Y %d\n",lastmove, pPath->pPoints[lastmove].x, pPath->pPoints[lastmove].y);


    for(i = 0; i < cbPoints; i++)
    {
        switch (types[i])
        {
        case PT_MOVETO:
            pPath->newStroke = TRUE;
            pPath->pos = pts[i];
            IntLPtoDP( dc, &pPath->pos, 1);
            lastmove = pPath->numEntriesUsed;
            break;
        case PT_LINETO:
        case PT_LINETO | PT_CLOSEFIGURE:
            if (!add_log_points_new_stroke(dc, pPath, &pts[i], 1, PT_LINETO , FALSE))
            {
               PATH_UnlockPath(pPath);
               return FALSE;
            }
            break;
        case PT_BEZIERTO:
            if ((i + 2 < cbPoints) && (types[i + 1] == PT_BEZIERTO) &&
                (types[i + 2] & ~PT_CLOSEFIGURE) == PT_BEZIERTO)
            {
                if (!add_log_points_new_stroke(dc, pPath, &pts[i], 3, PT_BEZIERTO , FALSE))
                {
                   PATH_UnlockPath(pPath);
                   return FALSE;
                }
                i += 2;
                break;
            }
            /* fall through */
        default:
            /* restore original position */
            pPath->pos = orig_pos;

            TRACE("PPD Bad   : pos X %d Y %d\n",pPath->pos.x, pPath->pos.y);

            IntGdiMoveToEx(dc, cur_pos.x, cur_pos.y, NULL);

            PATH_UnlockPath(pPath);
            return FALSE;
        }

        if (types[i] & PT_CLOSEFIGURE)
        {
            close_figure( pPath );
            pPath->pos = pPath->pPoints[lastmove];
            TRACE("PPD close : pos X %d Y %d\n",pPath->pos.x, pPath->pos.y);
        }
    }
    PATH_UnlockPath(pPath);
    return TRUE;
}

BOOL
FASTCALL
PATH_PolylineTo(
    PDC dc,
    const POINT *pts,
    DWORD cbPoints)
{
    PPATH pPath;
    BOOL ret, bExtraPt;

    ASSERT(dc);
    ASSERT(pts);
    ASSERT(cbPoints);

    if (cbPoints < 1) return FALSE;

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath) return FALSE;

    /* The extra point is the one the count is lowered by: without that there is none to copy */
    bExtraPt = pPath->newStroke;
    if (bExtraPt)
        cbPoints--;

    ret = add_log_points_new_stroke(dc, pPath, pts, cbPoints, PT_LINETO, bExtraPt);
    PATH_UnlockPath(pPath);
    return ret;
}

BOOL
FASTCALL
PATH_PolyPolygon(
    PDC dc,
    const POINT* pts,
    const INT* counts,
    UINT polygons)
{
    UINT poly, count;
    BYTE *type;
    PPATH pPath;

    ASSERT(dc);
    ASSERT(pts);
    ASSERT(counts);
    ASSERT(polygons);

    if (!polygons) return FALSE;

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath) return FALSE;


    for (poly = count = 0; poly < polygons; poly++)
    {
        if (counts[poly] < 2)
        {
           PATH_UnlockPath(pPath);
           return FALSE;
        }
        count += counts[poly];
    }

    type = add_log_points(dc, pPath, pts, count, PT_LINETO, FALSE);
    if (!type)
    {
       PATH_UnlockPath(pPath);
       return FALSE;
    }

    /* make the first point of each polyline a PT_MOVETO, and close the last one */
    for (poly = 0; poly < polygons; type += counts[poly++])
    {
        type[0] = PT_MOVETO;
        type[counts[poly] - 1] = PT_LINETO | PT_CLOSEFIGURE;
    }
    PATH_UnlockPath(pPath);
    return TRUE;
}

BOOL
FASTCALL
PATH_PolyPolyline(
    PDC dc,
    const POINT* pts,
    const DWORD* counts,
    DWORD polylines)
{
    POINT pt;
    ULONG poly, point, i;
    PPATH pPath;

    ASSERT(dc);
    ASSERT(pts);
    ASSERT(counts);
    ASSERT(polylines);

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath)
    {
       return FALSE;
    }

    for (i = 0, poly = 0; poly < polylines; poly++)
    {
        for (point = 0; point < counts[poly]; point++, i++)
        {
            pt = pts[i];
            CoordLPtoDP(dc, &pt);
            PATH_AddEntry(pPath, &pt, (point == 0) ? PT_MOVETO : PT_LINETO);
        }
    }
    TRACE("PATH_PolyPolyline end count %d\n",pPath->numEntriesUsed);
    PATH_UnlockPath(pPath);
    return TRUE;
}

/* PATH_AddFlatBezier
 *
 */
BOOL
FASTCALL
PATH_AddFlatBezier(
    PPATH pPath,
    POINT *pt,
    BOOL closed)
{
    POINT *pts;
    BOOL ret = FALSE;
    INT no, i;

    pts = GDI_Bezier(pt, 4, &no);
    if (!pts) return FALSE;

    for (i = 1; i < no; i++)
    {
        if (!(ret = PATH_AddEntry(pPath, &pts[i],  (i == no - 1 && closed) ? PT_LINETO | PT_CLOSEFIGURE : PT_LINETO)))
           break;
    }

    ExFreePoolWithTag(pts, TAG_BEZIER);
    return ret;
}

/* PATH_FlattenPath
 *
 * Replaces Beziers with line segments
 *
 */
PPATH
FASTCALL
PATH_FlattenPath(PPATH pPath)
{
    PPATH newPath;
    INT srcpt;
    TRACE("PATH_FlattenPath\n");
    if (!(newPath = PATH_CreatePath(pPath->numEntriesUsed))) return NULL;

    for (srcpt = 0; srcpt < pPath->numEntriesUsed; srcpt++)
    {
        switch(pPath->pFlags[srcpt] & ~PT_CLOSEFIGURE)
        {
            case PT_MOVETO:
            case PT_LINETO:
                if (!PATH_AddEntry(newPath, &pPath->pPoints[srcpt], pPath->pFlags[srcpt]))
                {
                   PATH_UnlockPath(newPath);
                   PATH_Delete(newPath->BaseObject.hHmgr);
                   return NULL;
                }
                break;
            case PT_BEZIERTO:
                /* A curve is the point before it and three points of its own */
                if (srcpt < 1 || srcpt + 2 >= pPath->numEntriesUsed ||
                    !PATH_AddFlatBezier(newPath, &pPath->pPoints[srcpt - 1], pPath->pFlags[srcpt + 2] & PT_CLOSEFIGURE))
                {
                   PATH_UnlockPath(newPath);
                   PATH_Delete(newPath->BaseObject.hHmgr);
                   return NULL;
                }
                srcpt += 2;
                break;
        }
    }
    TRACE("PATH_FlattenPath good\n");
    newPath->state = pPath->state;
    return newPath;
}

/* How far past the clip box a polygon may reach before it is cut to the box (plus this margin) */
#define PATH_CLIP_MARGIN 16384

enum { PATH_CLIP_UNKNOWN, PATH_CLIP_OUTSIDE, PATH_CLIP_INSIDE, PATH_CLIP_REACHES_FAR };

/* Where the bounds of the path (device points of the DC) lie to the clip box of the DC: entirely outside (painting it
 * changes nothing), reaching far past the box (the region of such an outline has a scanline for every row it spans: a
 * pen of 2^28 pixels or a box of 2^30 stalls the call for seconds), or neither. *prcClip is the clip box widened by
 * PATH_CLIP_MARGIN, in the coordinates of the path. */
static
INT
PATH_GetClipState(PDC dc, PPATH pPath, RECTL *prcClip)
{
    LONG l, t, r, b;
    LONGLONG cl, ct, cr, cb;
    PREGION prgn;
    INT i;

    if (pPath->numEntriesUsed < 1)
        return PATH_CLIP_UNKNOWN;

    if (dc->fs & DC_DIRTY_RAO)
        CLIPPING_UpdateGCRegion(dc);

    prgn = dc->prgnRao;
    if (!prgn)
        return PATH_CLIP_UNKNOWN;

    l = r = pPath->pPoints[0].x;
    t = b = pPath->pPoints[0].y;
    for (i = 1; i < pPath->numEntriesUsed; i++)
    {
        if (pPath->pPoints[i].x < l) l = pPath->pPoints[i].x;
        if (pPath->pPoints[i].x > r) r = pPath->pPoints[i].x;
        if (pPath->pPoints[i].y < t) t = pPath->pPoints[i].y;
        if (pPath->pPoints[i].y > b) b = pPath->pPoints[i].y;
    }

    /* The region of the clip box (prgnRao) is kept in the coordinates of the DC, like the path: CLIPPING_UpdateGCRegion
       adds the DC origin only for the clip object and takes it off again. One pixel of margin keeps the rounding of
       the region scan conversion out of the decision. */
    cl = (LONGLONG)prgn->rdh.rcBound.left - 1;
    ct = (LONGLONG)prgn->rdh.rcBound.top - 1;
    cr = (LONGLONG)prgn->rdh.rcBound.right + 1;
    cb = (LONGLONG)prgn->rdh.rcBound.bottom + 1;

    if ((r < cl) || (l > cr) || (b < ct) || (t > cb))
        return PATH_CLIP_OUTSIDE;

    /* The box of the clip region is a surface rectangle (28 bit coordinates): the widened rectangle fits a LONG */
    prcClip->left = (LONG)(cl + 1 - PATH_CLIP_MARGIN);
    prcClip->top = (LONG)(ct + 1 - PATH_CLIP_MARGIN);
    prcClip->right = (LONG)(cr - 1 + PATH_CLIP_MARGIN);
    prcClip->bottom = (LONG)(cb - 1 + PATH_CLIP_MARGIN);

    if (l < prcClip->left || r > prcClip->right || t < prcClip->top || b > prcClip->bottom)
        return PATH_CLIP_REACHES_FAR;
    return PATH_CLIP_INSIDE;
}

/* a * b / c without overflow, for |a|, |b|, |c| < 2^32, c != 0 and |b| <= |c| (the cut of an edge: b is the part of the
 * edge that lies on this side of the limit). The quotient and remainder of a / c keep both products inside 64 bits. */
static
LONGLONG
PATH_MulDivCut(LONGLONG a, LONGLONG b, LONGLONG c)
{
    LONGLONG q = a / c, r = a % c;
    ULONGLONG mag = (ULONGLONG)(r < 0 ? -r : r) * (ULONGLONG)(b < 0 ? -b : b) / (ULONGLONG)(c < 0 ? -c : c);
    BOOL bNeg = (r < 0) ^ (b < 0) ^ (c < 0);

    return q * b + (bNeg ? -(LONGLONG)mag : (LONGLONG)mag);
}

/* One pass of the Sutherland-Hodgman clip of a polygon: the points on the inner side of one edge of the rectangle
 * (iSide 0: x >= lim, 1: x <= lim, 2: y >= lim, 3: y <= lim) are kept, an edge that crosses it is cut at it. pOut holds
 * 2 * n points. Integer arithmetic only (the products are formed by PATH_MulDivCut, which cannot overflow). */
static
ULONG
PATH_ClipPolygonPass(const POINT *pIn, ULONG n, POINT *pOut, INT iSide, LONG lim)
{
    ULONG i, m = 0;
    POINT prev = pIn[n - 1];
    BOOL bPrevIn;

#define PATH_CLIP_IN(p) ((iSide == 0) ? ((p).x >= lim) : (iSide == 1) ? ((p).x <= lim) : \
                         (iSide == 2) ? ((p).y >= lim) : ((p).y <= lim))
    bPrevIn = PATH_CLIP_IN(prev);
    for (i = 0; i < n; i++)
    {
        POINT cur = pIn[i], cut;
        BOOL bIn = PATH_CLIP_IN(cur);

        if (bIn != bPrevIn)
        {
            if (iSide < 2)
            {
                cut.x = lim;
                cut.y = prev.y + (LONG)PATH_MulDivCut((LONGLONG)cur.y - prev.y, (LONGLONG)lim - prev.x, (LONGLONG)cur.x - prev.x);
            }
            else
            {
                cut.y = lim;
                cut.x = prev.x + (LONG)PATH_MulDivCut((LONGLONG)cur.x - prev.x, (LONGLONG)lim - prev.y, (LONGLONG)cur.y - prev.y);
            }
            pOut[m++] = cut;
        }
        if (bIn)
            pOut[m++] = cur;
        prev = cur;
        bPrevIn = bIn;
    }
#undef PATH_CLIP_IN
    return m;
}

/* NULL as well when the size does not fit into a LONG: so n always fits into an ULONG */
static
POINT *
PATH_AllocPoints(ULONGLONG n)
{
    if (n > MAXLONG / sizeof(POINT))
        return NULL;
    return ExAllocatePoolWithTag(PagedPool, (SIZE_T)n * sizeof(POINT), TAG_PATH);
}

/* Fills Rgn like REGION_SetPolyPolygonRgn, from the polygons cut to the rectangle prc (what lies outside the
 * rectangle is not painted: the region would only be cut to the clip box later). The cut edges run outside the box,
 * the rounding of their end points (half a pixel at the rectangle) is far from it. Returns FALSE when it fails,
 * *pbEmpty is set when nothing is left. The region has the scanlines from iTop up to, not including,
 * iBottom. */
static
BOOL
PATH_PolygonsToRegionClipped(const POINT *pPoints, const ULONG *pcPoints, ULONG cPolygons, INT Mode, PREGION Rgn,
                             const RECTL *prc, BOOL bFix, INT iTop, INT iBottom, PBOOL pbEmpty)
{
    POINT *pAll = NULL, *pA = NULL, *pB = NULL, *pTmp;
    PULONG pCounts = NULL;
    ULONG nAll = 0, nPoly = 0, nAllocAll = 0, nAllocBuf = 0, nBuf;
    ULONG start = 0, i;
    BOOL ret = FALSE;
    *pbEmpty = FALSE;

    if (cPolygons <= MAXLONG / sizeof(*pCounts))
        pCounts = ExAllocatePoolWithTag(PagedPool, cPolygons * sizeof(*pCounts), TAG_PATH);
    if (!pCounts)
        goto NoMem;

    for (i = 0; i < cPolygons; i++)
    {
        ULONG n = pcPoints[i], k;

        if (n >= 3)
        {
            /* a polygon is cut in four passes, each at most doubles it */
            ULONGLONG need = (ULONGLONG)n * 2 + 8;

            if (need > nAllocBuf)
            {
                nAllocBuf = (ULONG)need;
                if (pA) ExFreePoolWithTag(pA, TAG_PATH);
                if (pB) ExFreePoolWithTag(pB, TAG_PATH);
                pA = PATH_AllocPoints(need);
                pB = PATH_AllocPoints(need);
                if (!pA || !pB)
                {
                    nAllocBuf = 0;
                    goto NoMem;
                }
            }
            nBuf = n;
            RtlCopyMemory(pA, &pPoints[start], n * sizeof(POINT));
            for (k = 0; k < 4 && nBuf >= 3; k++)
            {
                LONG lim = (k == 0) ? prc->left : (k == 1) ? prc->right : (k == 2) ? prc->top : prc->bottom;
                ULONG m;

                /* each pass can double the points; the buffers hold 2 * n + 8, so the polygon is cut into the second
                   buffer and, if it grew, the cut stops at what fits (a simple polygon grows by a few points) */
                if ((ULONGLONG)nBuf * 2 > nAllocBuf)
                {
                    ULONGLONG newAlloc = (ULONGLONG)nBuf * 2 + 8;
                    POINT *pNewA = PATH_AllocPoints(newAlloc);
                    POINT *pNewB = PATH_AllocPoints(newAlloc);

                    if (!pNewA || !pNewB)
                    {
                        if (pNewA) ExFreePoolWithTag(pNewA, TAG_PATH);
                        if (pNewB) ExFreePoolWithTag(pNewB, TAG_PATH);
                        goto NoMem;
                    }
                    RtlCopyMemory(pNewA, pA, nBuf * sizeof(POINT));
                    ExFreePoolWithTag(pA, TAG_PATH);
                    ExFreePoolWithTag(pB, TAG_PATH);
                    pA = pNewA;
                    pB = pNewB;
                    nAllocBuf = (ULONG)newAlloc;
                }
                m = PATH_ClipPolygonPass(pA, nBuf, pB, (INT)k, lim);
                pTmp = pA; pA = pB; pB = pTmp;
                nBuf = m;
            }

            if (nBuf >= 3)
            {
                if ((ULONGLONG)nAll + nBuf > nAllocAll)
                {
                    ULONGLONG newAlloc = ((ULONGLONG)nAll + nBuf) * 2;
                    POINT *pNew = PATH_AllocPoints(newAlloc);

                    if (!pNew)
                        goto NoMem;
                    if (pAll)
                    {
                        RtlCopyMemory(pNew, pAll, nAll * sizeof(POINT));
                        ExFreePoolWithTag(pAll, TAG_PATH);
                    }
                    pAll = pNew;
                    nAllocAll = (ULONG)newAlloc;
                }
                RtlCopyMemory(&pAll[nAll], pA, nBuf * sizeof(POINT));
                nAll += nBuf;
                pCounts[nPoly++] = nBuf;
            }
        }
        start += n;
    }

    if (!nPoly)
    {
        *pbEmpty = TRUE;
        ret = TRUE;
        goto Fail;
    }
    ret = REGION_SetPolyPolygonRgnEx(Rgn, pAll, pCounts, nPoly, Mode, bFix, iTop, iBottom);
    goto Fail;

NoMem:
    EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);

Fail:
    if (pA) ExFreePoolWithTag(pA, TAG_PATH);
    if (pB) ExFreePoolWithTag(pB, TAG_PATH);
    if (pAll) ExFreePoolWithTag(pAll, TAG_PATH);
    if (pCounts) ExFreePoolWithTag(pCounts, TAG_PATH);
    return ret;
}

/* The region of polygons in device coordinates, for painting inside the clip box: polygons that reach far past the box
 * are cut near it, and the region has no scanlines outside the box. With bFix the points and their bounds are in 1/16
 * pixel, the clip box is in pixels. *pbEmpty is set when there is nothing to paint. */
BOOL
FASTCALL
PATH_PolygonsToRegion(
    const POINT *pPoints,
    const ULONG *pcPoints,
    ULONG cPolygons,
    INT Mode,
    PREGION Rgn,
    const RECTL *prcBounds,
    const RECTL *prcClip,
    BOOL bFix,
    PBOOL pbEmpty)
{
    RECTL rc, rcClip = *prcClip;
    LONG margin = 1;

    /* One pixel of margin keeps the rounding of the scan conversion out of the decision */
    if (bFix)
    {
        RECTL_vSetRect(&rcClip, LONG2FIX(rcClip.left), LONG2FIX(rcClip.top), LONG2FIX(rcClip.right), LONG2FIX(rcClip.bottom));
        margin = LONG2FIX(1);
    }
    *pbEmpty = (prcBounds->right < rcClip.left - margin || prcBounds->left > rcClip.right + margin ||
                prcBounds->bottom < rcClip.top - margin || prcBounds->top > rcClip.bottom + margin);
    if (*pbEmpty)
        return TRUE;

    margin *= PATH_CLIP_MARGIN;
    rc.left = rcClip.left - margin;
    rc.top = rcClip.top - margin;
    rc.right = rcClip.right + margin;
    rc.bottom = rcClip.bottom + margin;
    if (prcBounds->left < rc.left || prcBounds->right > rc.right || prcBounds->top < rc.top || prcBounds->bottom > rc.bottom)
        return PATH_PolygonsToRegionClipped(pPoints, pcPoints, cPolygons, Mode, Rgn, &rc, bFix, prcClip->top, prcClip->bottom,
                                            pbEmpty);
    return REGION_SetPolyPolygonRgnEx(Rgn, pPoints, pcPoints, cPolygons, Mode, bFix, prcClip->top, prcClip->bottom);
}

/* PATH_PathToRegion
 *
 * Fills Rgn from the specified path using the specified polygon
 * filling mode. The path is left unchanged.
 */
static
BOOL
PATH_PathToRegionEx(
    PPATH pPath,
    INT Mode,
    PREGION Rgn,
    const RECTL *prcClip,
    PBOOL pbEmpty)
{
    int i, pos, polygons;
    PULONG counts;
    int Ret;

    /* A lone PT_MOVETO draws nothing (and the allocation below would have no size) */
    if (pPath->numEntriesUsed < 2) return FALSE;

    /* One count for each PT_MOVETO at most: a stroke of a single point (a PT_MOVETO followed by another one) is a
       stroke of its own, so there can be as many strokes as entries */
    counts = ExAllocatePoolWithTag(PagedPool, pPath->numEntriesUsed * sizeof(*counts), TAG_PATH);
    if (!counts)
    {
        ERR("Failed to allocate %lu strokes\n", pPath->numEntriesUsed * sizeof(*counts));
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    pos = polygons = 0;
    ASSERT( pPath->pFlags[0] == PT_MOVETO );
    for (i = 1; i < pPath->numEntriesUsed; i++)
    {
        if (pPath->pFlags[i] != PT_MOVETO) continue;
        counts[polygons++] = i - pos;
        pos = i;
    }
    if (i > pos + 1) counts[polygons++] = i - pos;

    ASSERT( polygons <= pPath->numEntriesUsed );

    /* Fill the region with the strokes */
    if (prcClip)
    {
        Ret = PATH_PolygonsToRegionClipped(pPath->pPoints, counts, polygons, Mode, Rgn, prcClip, FALSE, MINLONG, MAXLONG, pbEmpty);
    }
    else
    {
        Ret = REGION_SetPolyPolygonRgn(Rgn,
                                       pPath->pPoints,
                                       counts,
                                       polygons,
                                       Mode);
    }
    if (!Ret)
    {
        ERR("REGION_SetPolyPolygonRgn failed\n");
    }

    ExFreePoolWithTag(counts, TAG_PATH);

    /* Success! */
    return Ret;
}

BOOL
FASTCALL
PATH_PathToRegion(
    PPATH pPath,
    INT Mode,
    PREGION Rgn)
{
    return PATH_PathToRegionEx(pPath, Mode, Rgn, NULL, NULL);
}

/* Puts back the world transform a path function took off for its drawing (the DC is in GM_ADVANCED). The transform of
 * the DC went through the matrix -> XFORM conversion, which GreModifyWorldTransform may refuse to take back (a matrix it
 * calls singular): the matrix is then set directly, like the code before the wide pens did. */
static
VOID
PATH_RestoreWorldTransform(PDC dc, const XFORML *pxform)
{
    if (!GreModifyWorldTransform(dc, pxform, MWT_SET))
    {
        XForm2MatrixS(&dc->pdcattr->mxWorldToPage, pxform);
        dc->pdcattr->flXform |= WORLD_XFORM_CHANGED | DEVICE_TO_WORLD_INVALID;
    }
}

static VOID PATH_PaintDeviceRgn(PDC dc, PREGION Rgn, PBRUSH pbrFill);

/* PATH_FillPath
 *
 * You can play with this as long as you like, but if you break Area.exe the purge will Begain on Path!!!
 *
 */
BOOL
FASTCALL
PATH_FillPath(
    PDC dc,
    PPATH pPath)
{
    return PATH_FillPathEx(dc, pPath, NULL, IntGetFillMode(dc));
}

BOOL
FASTCALL
PATH_FillPathEx(
    PDC dc,
    PPATH pPath,
    PBRUSH pbrFill,
    INT Mode)
{
    PREGION  Rgn;
    RECTL rcClip;
    INT iClip;
    BOOL bEmpty = FALSE, bOk;

    /* Nothing of the path is inside the clip box: there is nothing to paint (the region of a huge outline has a
       scanline for every row it spans) */
    iClip = PATH_GetClipState(dc, pPath, &rcClip);
    if (iClip == PATH_CLIP_OUTSIDE)
        return TRUE;

    /* Allocate a temporary region */
    Rgn = IntSysCreateRectpRgn(0, 0, 0, 0);
    if (!Rgn)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    /* An outline that reaches far past the clip box is cut to the box (and a margin) first */
    if (iClip == PATH_CLIP_REACHES_FAR)
        bOk = PATH_PathToRegionEx(pPath, Mode, Rgn, &rcClip, &bEmpty);
    else
        bOk = PATH_PathToRegion(pPath, Mode, Rgn);
    if (!bOk)
    {
        TRACE("PFP : Fail P2R\n");
        /* EngSetLastError ? */
        REGION_Delete(Rgn);
        return FALSE;
    }
    if (bEmpty)
    {
        REGION_Delete(Rgn);
        return TRUE;
    }

    PATH_PaintDeviceRgn(dc, Rgn, pbrFill);
    REGION_Delete(Rgn);
    return TRUE;
}

/* Paints a region of device points (without the origin of the DC) with pbrFill, NULL for the brush of the DC */
static
VOID
PATH_PaintDeviceRgn(
    PDC dc,
    PREGION Rgn,
    PBRUSH pbrFill)
{
    INT   mapMode, graphicsMode;
    DWORD dwLayout;
    SIZE  ptViewportExt, ptWindowExt;
    POINTL ptViewportOrg, ptWindowOrg;
    XFORML xform;
    PDC_ATTR pdcattr = dc->pdcattr;

    /* Since PaintRgn interprets the region as being in logical coordinates
     * but the points we store for the path are already in device
     * coordinates, we have to set the mapping mode to MM_TEXT temporarily.
     * Using SaveDC to save information about the mapping mode / world
     * transform would be easier but would require more overhead, especially
     * now that SaveDC saves the current path.
     */

    /* Save the information about the old mapping mode */
    mapMode = pdcattr->iMapMode;
    dwLayout = dc->dwLayout;
    ptViewportExt = pdcattr->szlViewportExt;
    ptViewportOrg = pdcattr->ptlViewportOrg;
    ptWindowExt   = pdcattr->szlWindowExt;
    ptWindowOrg   = pdcattr->ptlWindowOrg;

    /* Save world transform
     * NB: The Windows documentation on world transforms would lead one to
     * believe that this has to be done only in GM_ADVANCED; however, my
     * tests show that resetting the graphics mode to GM_COMPATIBLE does
     * not reset the world transform.
     */
    MatrixS2XForm(&xform, &dc->pdcattr->mxWorldToPage);

    /* Set MM_TEXT, without the right-to-left layout */
    DC_vUseLayout(dc, dwLayout & ~LAYOUT_RTL);
    IntGdiSetMapMode(dc, MM_TEXT);
    pdcattr->ptlViewportOrg.x = 0;
    pdcattr->ptlViewportOrg.y = 0;
    pdcattr->ptlWindowOrg.x = 0;
    pdcattr->ptlWindowOrg.y = 0;

    graphicsMode = pdcattr->iGraphicsMode;
    pdcattr->iGraphicsMode = GM_ADVANCED;
    GreModifyWorldTransform(dc, &xform, MWT_IDENTITY);
    pdcattr->iGraphicsMode =  graphicsMode;

    /* Paint the region */
    IntGdiFillRgn(dc, Rgn, pbrFill);
    /* Restore the old mapping mode and layout */
    DC_vUseLayout(dc, dwLayout);
    IntGdiSetMapMode(dc, mapMode);
    pdcattr->szlViewportExt = ptViewportExt;
    pdcattr->ptlViewportOrg = ptViewportOrg;
    pdcattr->szlWindowExt   = ptWindowExt;
    pdcattr->ptlWindowOrg   = ptWindowOrg;

    /* Go to GM_ADVANCED temporarily to restore the world transform */
    graphicsMode = pdcattr->iGraphicsMode;
    pdcattr->iGraphicsMode = GM_ADVANCED;
    PATH_RestoreWorldTransform(dc, &xform);
    pdcattr->iGraphicsMode = graphicsMode;
}

/* The lines of a geometric pen that is one pixel wide. Their points are kept in sixteenths of a pixel. */
#define THIN_UNIT       16
#define THIN_MAX_RUNS   (1 << 18)

typedef struct _THIN_POINT
{
    LONGLONG x, y;
} THIN_POINT;

typedef struct _THIN_LINES
{
    RECTL rcClip;       /* Only pixels in here are kept */
    RECTL *prclRuns;    /* The runs of pixels, one pixel high */
    ULONG cRuns, cMax;
    BOOL bRound;        /* The ends are round, else flat */
    ULONG cStyle;       /* The lengths of the dashes and the gaps in turn, none for a solid pen */
    double adStyle[6];
    double dPeriod;
    ULONG iStyle;       /* Where the pattern is, and what is left of this dash or gap */
    double dLeft;
    PDC dc;             /* What is drawn on, and with */
    PBRUSH pbrLine;
} THIN_LINES;

static
int
__cdecl
PATH_CompareRuns(const void *pv1, const void *pv2)
{
    const RECTL *prcl1 = pv1, *prcl2 = pv2;

    if (prcl1->top != prcl2->top)
        return prcl1->top < prcl2->top ? -1 : 1;
    if (prcl1->left != prcl2->left)
        return prcl1->left < prcl2->left ? -1 : 1;
    return 0;
}

/* Paints the runs and forgets them */
static
BOOL
PATH_ThinPaintRuns(THIN_LINES *pLines)
{
    BOOL bOk, bSorted = TRUE;
    PREGION Rgn;
    ULONG i;

    if (pLines->cRuns == 0)
        return TRUE;

    for (i = 1; i < pLines->cRuns && bSorted; i++)
        bSorted = PATH_CompareRuns(&pLines->prclRuns[i - 1], &pLines->prclRuns[i]) <= 0;
    if (!bSorted)
        EngSort((PBYTE)pLines->prclRuns, sizeof(RECTL), pLines->cRuns, PATH_CompareRuns);

    Rgn = IntSysCreateRectpRgn(0, 0, 0, 0);
    bOk = Rgn != NULL && REGION_bSetRuns(Rgn, pLines->prclRuns, pLines->cRuns);
    if (bOk)
        PATH_PaintDeviceRgn(pLines->dc, Rgn, pLines->pbrLine);
    if (Rgn)
        REGION_Delete(Rgn);
    pLines->cRuns = 0;
    return bOk;
}

/* Adds a run of pixels. When there is no room for more runs, those before it are painted at once: a pixel that a path of so
 * many runs passes through again is drawn twice then. */
static
BOOL
PATH_ThinAddRun(THIN_LINES *pLines, LONGLONG left, LONGLONG right, LONGLONG y)
{
    RECTL *prcl;

    left = max(left, pLines->rcClip.left);
    right = min(right, pLines->rcClip.right);
    if (left >= right || y < pLines->rcClip.top || y >= pLines->rcClip.bottom)
        return TRUE;

    if (pLines->cRuns == pLines->cMax)
    {
        ULONG cNew = pLines->cMax ? 2 * pLines->cMax : 256;

        prcl = cNew <= THIN_MAX_RUNS ? ExAllocatePoolWithTag(PagedPool, cNew * sizeof(RECTL), TAG_PATH) : NULL;
        if (prcl)
        {
            if (pLines->prclRuns)
            {
                RtlCopyMemory(prcl, pLines->prclRuns, pLines->cRuns * sizeof(RECTL));
                ExFreePoolWithTag(pLines->prclRuns, TAG_PATH);
            }
            pLines->prclRuns = prcl;
            pLines->cMax = cNew;
        }
        else if (pLines->cRuns == 0 || !PATH_ThinPaintRuns(pLines))
        {
            return FALSE;
        }
    }

    prcl = &pLines->prclRuns[pLines->cRuns++];
    prcl->left = (LONG)left;
    prcl->top = (LONG)y;
    prcl->right = (LONG)right;
    prcl->bottom = (LONG)y + 1;
    return TRUE;
}

/* Division that rounds down, and up */
static LONGLONG PATH_ThinFloor(LONGLONG v) { return v >= 0 ? v / THIN_UNIT : -((-v + THIN_UNIT - 1) / THIN_UNIT); }
static LONGLONG PATH_ThinCeil(LONGLONG v) { return PATH_ThinFloor(v + THIN_UNIT - 1); }

/* The pixels of a line: one for each column (each row for a steep line) whose centre lies between the ends, the right or
 * the lower end not included. The nearest pixel of the column is taken, half goes to the lower one, and to the left one in a
 * steep line. */
static
BOOL
PATH_ThinAddLine(THIN_LINES *pLines, THIN_POINT a, THIN_POINT b)
{
    BOOL bSteep = (b.x > a.x ? b.x - a.x : a.x - b.x) < (b.y > a.y ? b.y - a.y : a.y - b.y);
    LONGLONG a0 = bSteep ? a.y : a.x, a1 = bSteep ? a.x : a.y;
    LONGLONG b0 = bSteep ? b.y : b.x, b1 = bSteep ? b.x : b.y;
    LONGLONG i, end, n, start = 0, last = 0, t;
    ULONGLONG d, e, prod, q;
    BOOL bRun = FALSE;

    if (a0 > b0)
    {
        t = a0; a0 = b0; b0 = t;
        t = a1; a1 = b1; b1 = t;
    }
    /* At most 2^32. The first factor of the product below is less than d: it fits */
    d = b0 - a0;
    e = b1 > a1 ? b1 - a1 : a1 - b1;

    i = max(PATH_ThinCeil(a0), bSteep ? pLines->rcClip.top : pLines->rcClip.left);
    end = min(PATH_ThinCeil(b0), bSteep ? pLines->rcClip.bottom : pLines->rcClip.right);
    for (; i < end; i++)
    {
        prod = (ULONGLONG)(i * THIN_UNIT - a0) * e;
        q = prod / d;
        /* Down for a column, up for a row of a steep line */
        if ((b1 < a1) != bSteep && q * d != prod)
            q++;
        n = a1 + (b1 < a1 ? -(LONGLONG)q : (LONGLONG)q);
        n = bSteep ? PATH_ThinCeil(n - THIN_UNIT / 2) : PATH_ThinFloor(n + THIN_UNIT / 2);

        if (bSteep)
        {
            if (!PATH_ThinAddRun(pLines, n, n + 1, i))
                return FALSE;
            continue;
        }
        if (bRun && n != last)
        {
            if (!PATH_ThinAddRun(pLines, start, i, last))
                return FALSE;
            bRun = FALSE;
        }
        if (!bRun)
        {
            bRun = TRUE;
            start = i;
            last = n;
        }
    }
    return !bRun || PATH_ThinAddRun(pLines, start, end, last);
}

/* The pixel whose diamond a point lies in, at a round end and at a corner. The two edges on the right and the bottom corner
 * belong to the diamond; a point between the diamonds has no pixel. */
static
BOOL
PATH_ThinAddPoint(THIN_LINES *pLines, THIN_POINT a)
{
    LONGLONG x0 = PATH_ThinFloor(a.x), y0 = PATH_ThinFloor(a.y), x, y, dx, dy, dist;

    for (y = y0; y <= y0 + 1; y++)
    {
        for (x = x0; x <= x0 + 1; x++)
        {
            dx = a.x - x * THIN_UNIT;
            dy = a.y - y * THIN_UNIT;
            dist = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
            if (dist < THIN_UNIT / 2 || (dist == THIN_UNIT / 2 && (dx > 0 || (dx == 0 && dy > 0))))
            {
                if (!PATH_ThinAddRun(pLines, x, x + 1, y))
                    return FALSE;
            }
        }
    }
    return TRUE;
}

/* The part of the line from *pptFrom to *pptTo, dLength long, that can reach the clip box: from *pd0 to *pd1 along the
 * line. FALSE when there is none. */
static
BOOL
PATH_ThinVisiblePart(const THIN_LINES *pLines, const POINT *pptFrom, const POINT *pptTo, double dLength, double *pd0, double *pd1)
{
    double p[2], v[2], lo[2], hi[2], t0, t1;
    INT i;

    p[0] = pptFrom->x;
    p[1] = pptFrom->y;
    v[0] = ((double)pptTo->x - pptFrom->x) / dLength;
    v[1] = ((double)pptTo->y - pptFrom->y) / dLength;
    lo[0] = (double)pLines->rcClip.left - 2;
    lo[1] = (double)pLines->rcClip.top - 2;
    hi[0] = (double)pLines->rcClip.right + 2;
    hi[1] = (double)pLines->rcClip.bottom + 2;

    *pd0 = 0;
    *pd1 = dLength;
    for (i = 0; i < 2; i++)
    {
        if (v[i] == 0)
        {
            if (p[i] < lo[i] || p[i] > hi[i])
                return FALSE;
            continue;
        }
        t0 = (lo[i] - p[i]) / v[i];
        t1 = (hi[i] - p[i]) / v[i];
        *pd0 = max(*pd0, min(t0, t1));
        *pd1 = min(*pd1, max(t0, t1));
    }
    return *pd0 <= *pd1;
}

/* The dashes of the line from *pptFrom to *pptTo. *pptDash is the start of the dash the pattern is in, if it is in one, and
 * at the end that of the dash that goes on in the next line. The ends of a dash are measured along the line. Does floating
 * point: the caller saves the floating point state. */
static
BOOL
PATH_ThinAddDashes(THIN_LINES *pLines, const POINT *pptFrom, const POINT *pptTo, THIN_POINT *pptDash)
{
    double dx = (double)pptTo->x - pptFrom->x, dy = (double)pptTo->y - pptFrom->y;
    double dLength = sqrt(dx * dx + dy * dy), dPos = 0, d0, d1, dSkip;
    THIN_POINT pt;

    if (dLength == 0)
        return TRUE;
    if (!PATH_ThinVisiblePart(pLines, pptFrom, pptTo, dLength, &d0, &d1))
        d0 = d1 = dLength;

    for (;;)
    {
        /* Whole periods of the pattern that nobody sees */
        dSkip = (dPos < d0 ? d0 : dPos > d1 ? dLength : dPos) - dPos;
        dSkip = (floor(dSkip / pLines->dPeriod) - 1) * pLines->dPeriod;
        if (dSkip > 0)
            dPos += dSkip;

        /* The pattern does not change on the last bit of a line */
        if (dLength - dPos <= pLines->dLeft + 1e-9)
            break;

        dPos += pLines->dLeft;
        pt.x = (LONGLONG)floor(THIN_UNIT * (pptFrom->x + dx * dPos / dLength) + 0.5 + 1e-9);
        pt.y = (LONGLONG)floor(THIN_UNIT * (pptFrom->y + dy * dPos / dLength) + 0.5 + 1e-9);
        if ((pLines->iStyle & 1) == 0)
        {
            if (!PATH_ThinAddLine(pLines, *pptDash, pt) || (pLines->bRound && !PATH_ThinAddPoint(pLines, pt)))
                return FALSE;
        }
        else
        {
            *pptDash = pt;
            if (pLines->bRound && !PATH_ThinAddPoint(pLines, pt))
                return FALSE;
        }
        pLines->iStyle = (pLines->iStyle + 1) % pLines->cStyle;
        pLines->dLeft = pLines->adStyle[pLines->iStyle];
    }
    pLines->dLeft -= dLength - dPos;

    if ((pLines->iStyle & 1) == 0)
    {
        pt.x = (LONGLONG)pptTo->x * THIN_UNIT;
        pt.y = (LONGLONG)pptTo->y * THIN_UNIT;
        if (!PATH_ThinAddLine(pLines, *pptDash, pt))
            return FALSE;
        *pptDash = pt;
    }
    return TRUE;
}

/* The pixels of one figure of c points, bClosed when a line goes back from the last to the first. The pattern of a dashed
 * pen starts at the first point and goes on around the corners. */
static
BOOL
PATH_ThinAddFigure(THIN_LINES *pLines, const POINT *ppt, ULONG c, BOOL bClosed)
{
    THIN_POINT ptDash, pt;
    ULONG i, cLines = bClosed ? c : c - 1;
    BOOL bLast, bPoint;

    pLines->iStyle = 0;
    pLines->dLeft = pLines->adStyle[0];
    ptDash.x = (LONGLONG)ppt[0].x * THIN_UNIT;
    ptDash.y = (LONGLONG)ppt[0].y * THIN_UNIT;
    if (pLines->bRound && !PATH_ThinAddPoint(pLines, ptDash))
        return FALSE;

    for (i = 0; i < cLines; i++)
    {
        const POINT *pptTo = &ppt[i + 1 < c ? i + 1 : 0];

        pt.x = (LONGLONG)pptTo->x * THIN_UNIT;
        pt.y = (LONGLONG)pptTo->y * THIN_UNIT;
        if (pLines->cStyle == 0)
        {
            if (!PATH_ThinAddLine(pLines, ptDash, pt))
                return FALSE;
            ptDash = pt;
        }
        else if (!PATH_ThinAddDashes(pLines, &ppt[i], pptTo, &ptDash))
        {
            return FALSE;
        }

        /* A corner has its pixel, and so has a round end. The last point is a corner in a closed figure of a solid pen. A
           dash with flat ends that stops at a corner does not go around it */
        bLast = (i + 1 == cLines);
        if (pLines->bRound)
            bPoint = (pLines->iStyle & 1) == 0;
        else if (pLines->cStyle == 0)
            bPoint = !bLast || bClosed;
        else
            bPoint = (pLines->iStyle & 1) == 0 && !bLast && pLines->dLeft > 1e-9;
        if (bPoint && !PATH_ThinAddPoint(pLines, pt))
            return FALSE;
    }
    return TRUE;
}

/* TRUE for a geometric pen with a hatch or a pattern whose lines run in pixels, with round or flat ends and one of the styles
 * from PS_SOLID to PS_DASHDOTDOT */
static
BOOL
PATH_IsBrushedPen(DC *dc, PBRUSH pbrLine)
{
    ULONG ulStyle = pbrLine->ulPenStyle & PS_STYLE_MASK, ulEnd = pbrLine->ulPenStyle & PS_ENDCAP_MASK;

    return PEN_bHasBrush(pbrLine) && !(pbrLine->flAttrs & BR_IS_NULL) && ulStyle <= PS_DASHDOTDOT &&
           (ulEnd == PS_ENDCAP_ROUND || ulEnd == PS_ENDCAP_FLAT) &&
           dc->pdcattr->iMapMode == MM_TEXT && dc->pdcattr->iGraphicsMode == GM_COMPATIBLE;
}

/* TRUE for a pen of PATH_IsBrushedPen that PATH_StrokePath draws as lines of one pixel */
BOOL
FASTCALL
PATH_IsThinBrushedPen(DC *dc, PBRUSH pbrLine)
{
    return pbrLine->lWidth == 1 && PATH_IsBrushedPen(dc, pbrLine);
}

/* The lengths of the dashes and the gaps of a pen of PATH_IsBrushedPen in turn. Returns their number, 0 for a solid pen. Does
 * floating point: the caller saves the floating point state. */
static
ULONG
PATH_GetDashes(PBRUSH pbrLine, double adStyle[6], double *pdPeriod)
{
    /* In widths of the pen */
    static const struct { UCHAR c, a[6]; } aStyles[] =
        { { 0, { 0 } }, { 2, { 3, 1 } }, { 2, { 1, 1 } }, { 4, { 3, 1, 1, 1 } }, { 6, { 3, 1, 1, 1, 1, 1 } } };
    ULONG i, iStyle = pbrLine->ulPenStyle & PS_STYLE_MASK;
    BOOL bRound = (pbrLine->ulPenStyle & PS_ENDCAP_MASK) == PS_ENDCAP_ROUND;

    *pdPeriod = 0;
    for (i = 0; i < aStyles[iStyle].c; i++)
    {
        adStyle[i] = aStyles[iStyle].a[i];
        *pdPeriod += adStyle[i];

        /* Two round ends reach half a width past the dash: it is a width shorter, and the gap a width longer */
        if (bRound)
            adStyle[i] += (i & 1) ? 1 : -1;
        adStyle[i] *= pbrLine->lWidth;
    }
    *pdPeriod *= pbrLine->lWidth;
    return aStyles[iStyle].c;
}

/* Strokes pPath (device points) with a pen of PATH_IsThinBrushedPen */
static
BOOL
PATH_StrokeThinPath(PDC dc, PPATH pPath, PBRUSH pbrLine)
{
    KFLOATING_SAVE fpsave;
    THIN_LINES Lines;
    PPATH pFlat;
    HPATH hPath;
    POINT *ppt;
    ULONG i, c, cEnd;
    BOOL bOk = TRUE;

    if (dc->fs & DC_DIRTY_RAO)
        CLIPPING_UpdateGCRegion(dc);
    if (!dc->prgnRao && !dc->prgnVis)
        return TRUE;

    pFlat = PATH_FlattenPath(pPath);
    if (!pFlat)
        return FALSE;

    RtlZeroMemory(&Lines, sizeof(Lines));
    Lines.rcClip = dc->prgnRao ? dc->prgnRao->rdh.rcBound : dc->prgnVis->rdh.rcBound;
    Lines.bRound = (pbrLine->ulPenStyle & PS_ENDCAP_MASK) == PS_ENDCAP_ROUND;
    Lines.dc = dc;
    Lines.pbrLine = pbrLine;

    if (!NT_SUCCESS(KeSaveFloatingPointState(&fpsave)))
    {
        bOk = FALSE;
        goto Cleanup;
    }

    Lines.cStyle = PATH_GetDashes(pbrLine, Lines.adStyle, &Lines.dPeriod);

    ppt = pFlat->pPoints;
    cEnd = pFlat->numEntriesUsed;
    for (i = 0; i < cEnd; i++)
    {
        ppt[i].x = IntWrapShapeCoord(ppt[i].x);
        ppt[i].y = IntWrapShapeCoord(ppt[i].y);
    }
    for (i = 0; i < cEnd && bOk; i += c)
    {
        BOOL bClosed = FALSE;

        for (c = 1; i + c < cEnd && !bClosed && (pFlat->pFlags[i + c] & ~PT_CLOSEFIGURE) != PT_MOVETO; c++)
            bClosed = (pFlat->pFlags[i + c] & PT_CLOSEFIGURE) != 0;
        if (c > 1)
            bOk = PATH_ThinAddFigure(&Lines, &ppt[i], c, bClosed);
    }
    KeRestoreFloatingPointState(&fpsave);

    if (bOk)
        bOk = PATH_ThinPaintRuns(&Lines);

Cleanup:
    if (!bOk)
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
    if (Lines.prclRuns)
        ExFreePoolWithTag(Lines.prclRuns, TAG_PATH);
    hPath = pFlat->BaseObject.hHmgr;
    PATH_UnlockPath(pFlat);
    PATH_Delete(hPath);
    return bOk;
}

/* A path of more dashes than this is stroked without gaps */
#define PATH_MAX_DASHES 10000

/* Adds the dashes of the line from *pptFrom to *pptTo to pNew. *piStyle is the dash or gap the pattern is in, *pdLeft what is
 * left of it. Does floating point: the caller saves the floating point state. */
static
BOOL
PATH_AddDashedLine(
    PPATH pNew,
    const POINT *pptFrom,
    const POINT *pptTo,
    const double *adStyle,
    ULONG cStyle,
    ULONG *piStyle,
    double *pdLeft,
    ULONG *pcDashes)
{
    double dx = (double)pptTo->x - pptFrom->x, dy = (double)pptTo->y - pptFrom->y;
    double len = sqrt(dx * dx + dy * dy), pos = 0;
    POINT pt;

    while (len - pos > *pdLeft)
    {
        if (++*pcDashes > PATH_MAX_DASHES)
            return FALSE;

        pos += *pdLeft;
        pt.x = (LONG)(pptFrom->x + (LONGLONG)floor(dx * pos / len + 0.5));
        pt.y = (LONG)(pptFrom->y + (LONGLONG)floor(dy * pos / len + 0.5));
        if (!PATH_AddEntry(pNew, &pt, (*piStyle & 1) ? PT_MOVETO : PT_LINETO))
            return FALSE;

        *piStyle = (*piStyle + 1) % cStyle;
        *pdLeft = adStyle[*piStyle];
    }
    *pdLeft -= len - pos;

    return (*piStyle & 1) || PATH_AddEntry(pNew, pptTo, PT_LINETO);
}

/* The dashes of pPath (device points) for a wide pen of PATH_IsBrushedPen. Each figure starts with a dash. Returns NULL for a
 * solid pen, without memory, and when there are too many dashes. */
static
PPATH
PATH_DashPath(PPATH pPath, PBRUSH pbrLine)
{
    KFLOATING_SAVE fpsave;
    PPATH pFlat, pNew;
    HPATH hPath;
    POINT ptStart = {0, 0}, ptLast = {0, 0};
    double adStyle[6], dPeriod, dLeft = 0;
    ULONG cDashes = 0, cStyle, iStyle = 0;
    BOOL bOk = TRUE;
    INT i;

    if ((pbrLine->ulPenStyle & PS_STYLE_MASK) == PS_SOLID)
        return NULL;

    pFlat = PATH_FlattenPath(pPath);
    if (!pFlat)
        return NULL;
    pNew = PATH_CreatePath(pFlat->numEntriesUsed);

    if (pNew && NT_SUCCESS(KeSaveFloatingPointState(&fpsave)))
    {
        cStyle = PATH_GetDashes(pbrLine, adStyle, &dPeriod);
        for (i = 0; i < pFlat->numEntriesUsed && bOk; i++)
        {
            const POINT *ppt = &pFlat->pPoints[i];

            if ((pFlat->pFlags[i] & ~PT_CLOSEFIGURE) == PT_MOVETO)
            {
                ptStart = *ppt;
                iStyle = 0;
                dLeft = adStyle[0];
                bOk = PATH_AddEntry(pNew, ppt, PT_MOVETO);
            }
            else
            {
                bOk = PATH_AddDashedLine(pNew, &ptLast, ppt, adStyle, cStyle, &iStyle, &dLeft, &cDashes);
                if (bOk && (pFlat->pFlags[i] & PT_CLOSEFIGURE))
                    bOk = PATH_AddDashedLine(pNew, ppt, &ptStart, adStyle, cStyle, &iStyle, &dLeft, &cDashes);
            }
            ptLast = *ppt;
        }
        KeRestoreFloatingPointState(&fpsave);
        pNew->state = pPath->state;
    }
    else
    {
        bOk = FALSE;
    }

    if (!bOk && pNew)
    {
        hPath = pNew->BaseObject.hHmgr;
        PATH_UnlockPath(pNew);
        PATH_Delete(hPath);
        pNew = NULL;
    }

    hPath = pFlat->BaseObject.hHmgr;
    PATH_UnlockPath(pFlat);
    PATH_Delete(hPath);
    return pNew;
}

BOOL
FASTCALL
PATH_StrokePath(
    DC *dc,
    PPATH pPath)
{
    BOOL ret = FALSE;
    INT nLinePts, nAlloc, i = 0;
    POINT *pLinePts = NULL;
    POINT ptViewportOrg, ptWindowOrg;
    SIZE szViewportExt, szWindowExt;
    DWORD mapMode, graphicsMode, dwLayout;
    XFORM xform;
    PDC_ATTR pdcattr = dc->pdcattr;
    PBRUSH pbrLine;
    PPATH pNewPath;

    TRACE("Enter %s\n", __FUNCTION__);

    pbrLine = dc->dclevel.pbrLine;
    if (PATH_IsThinBrushedPen(dc, pbrLine))
        return PATH_StrokeThinPath(dc, pPath, pbrLine);

    if (PATH_IsWidePen(dc, pbrLine))
    {
        PPATH pDashed = PATH_IsBrushedPen(dc, pbrLine) ? PATH_DashPath(pPath, pbrLine) : NULL;

        pNewPath = PATH_WidenPathEx(dc, pDashed ? pDashed : pPath);
        if (pDashed)
        {
            HPATH hDashed = pDashed->BaseObject.hHmgr;

            PATH_UnlockPath(pDashed);
            PATH_Delete(hDashed);
        }
        if (pNewPath)
        {
            /* Fill the path with the WINDING fill mode, whatever the mode of the DC is */
            PATH_FillPathEx(dc, pNewPath, pbrLine, WINDING);

            PATH_Delete(pNewPath->BaseObject.hHmgr);
            return TRUE;
        }

        /* The lines below would be drawn with the same pen, wide at any transform: IntGdiPolyline strokes them
           through a path and comes back here. Without the widened path (no memory) that recursion only ends when
           the kernel stack does: draw nothing */
        if (IntIsEffectiveWidePen(pbrLine))
            return FALSE;
    }

    /* The points of the path are device points: draw them with the identity transform, changing the mapping mode as
       PATH_FillPathEx does (IntGdiSetMapMode marks the transforms as changed, a plain write of iMapMode does not: the
       page to device scale of the old mode (a flipped isotropic mapping) would stay in the matrix) */
    mapMode = pdcattr->iMapMode;
    dwLayout = dc->dwLayout;
    szViewportExt = *DC_pszlViewportExt(dc);
    ptViewportOrg = dc->pdcattr->ptlViewportOrg;
    szWindowExt = dc->pdcattr->szlWindowExt;
    ptWindowOrg = dc->pdcattr->ptlWindowOrg;

    MatrixS2XForm(&xform, &dc->pdcattr->mxWorldToPage);

    /* Set MM_TEXT, without the right-to-left layout */
    DC_vUseLayout(dc, dwLayout & ~LAYOUT_RTL);
    IntGdiSetMapMode(dc, MM_TEXT);
    pdcattr->ptlViewportOrg.x = 0;
    pdcattr->ptlViewportOrg.y = 0;
    pdcattr->ptlWindowOrg.x = 0;
    pdcattr->ptlWindowOrg.y = 0;
    graphicsMode = pdcattr->iGraphicsMode;
    pdcattr->iGraphicsMode = GM_ADVANCED;
    GreModifyWorldTransform(dc, (XFORML*)&xform, MWT_IDENTITY);
    pdcattr->iGraphicsMode = graphicsMode;

    /* Allocate enough memory for the worst case without beziers (one PT_MOVETO
     * and the rest PT_LINETO with PT_CLOSEFIGURE at the end) plus some buffer
     * space in case we get one to keep the number of reallocations small. */
    nAlloc = pPath->numEntriesUsed + 1 + 300;
    pLinePts = ExAllocatePoolWithTag(PagedPool, nAlloc * sizeof(POINT), TAG_PATH);
    if (!pLinePts)
    {
        ERR("Can't allocate pool!\n");
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto end;
    }
    nLinePts = 0;

    for (i = 0; i < pPath->numEntriesUsed; i++)
    {
        if ((i == 0 || (pPath->pFlags[i - 1] & PT_CLOSEFIGURE))
                && (pPath->pFlags[i] != PT_MOVETO))
        {
            ERR("Expected PT_MOVETO %s, got path flag %d\n",
                    i == 0 ? "as first point" : "after PT_CLOSEFIGURE",
                    (INT)pPath->pFlags[i]);
            goto end;
        }

        switch(pPath->pFlags[i])
        {
            case PT_MOVETO:
                TRACE("Got PT_MOVETO (%ld, %ld)\n",
                       pPath->pPoints[i].x, pPath->pPoints[i].y);
                if (nLinePts >= 2) IntGdiPolyline(dc, pLinePts, nLinePts);
                nLinePts = 0;
                pLinePts[nLinePts++] = pPath->pPoints[i];
                break;
            case PT_LINETO:
            case (PT_LINETO | PT_CLOSEFIGURE):
                TRACE("Got PT_LINETO (%ld, %ld)\n",
                       pPath->pPoints[i].x, pPath->pPoints[i].y);
                pLinePts[nLinePts++] = pPath->pPoints[i];
                break;
            case PT_BEZIERTO:
                TRACE("Got PT_BEZIERTO\n");
                if (i < 1 || i + 2 >= pPath->numEntriesUsed ||
                        pPath->pFlags[i + 1] != PT_BEZIERTO ||
                        (pPath->pFlags[i + 2] & ~PT_CLOSEFIGURE) != PT_BEZIERTO)
                {
                    ERR("Path didn't contain 3 successive PT_BEZIERTOs\n");
                    ret = FALSE;
                    goto end;
                }
                else
                {
                    INT nBzrPts, nMinAlloc;
                    POINT *pBzrPts = GDI_Bezier(&pPath->pPoints[i - 1], 4, &nBzrPts);
                    if (!pBzrPts)
                    {
                        /* No memory for the flattened curve */
                        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
                        ret = FALSE;
                        goto end;
                    }
                    /* Make sure we have allocated enough memory for the lines of
                     * this bezier and the rest of the path, assuming we won't get
                     * another one (since we won't reallocate again then). */
                    nMinAlloc = nLinePts + (pPath->numEntriesUsed - i) + nBzrPts;
                    if (nAlloc < nMinAlloc)
                    {
                        // Reallocate memory

                        POINT *Realloc = NULL;
                        nAlloc = nMinAlloc * 2;

                        Realloc = ExAllocatePoolWithTag(PagedPool,
                                                        nAlloc * sizeof(POINT),
                                                        TAG_PATH);

                        if (!Realloc)
                        {
                            ERR("Can't allocate pool!\n");
                            ExFreePoolWithTag(pBzrPts, TAG_BEZIER);
                            goto end;
                        }

                        memcpy(Realloc, pLinePts, nLinePts * sizeof(POINT));
                        ExFreePoolWithTag(pLinePts, TAG_PATH);
                        pLinePts = Realloc;
                    }
                    memcpy(&pLinePts[nLinePts], &pBzrPts[1], (nBzrPts - 1) * sizeof(POINT));
                    nLinePts += nBzrPts - 1;
                    ExFreePoolWithTag(pBzrPts, TAG_BEZIER);
                    i += 2;
                }
                break;
            default:
                ERR("Got path flag %d (not supported)\n", (INT)pPath->pFlags[i]);
                goto end;
        }

        if (pPath->pFlags[i] & PT_CLOSEFIGURE)
        {
            pLinePts[nLinePts++] = pLinePts[0];
        }
    }
    if (nLinePts >= 2)
        IntGdiPolyline(dc, pLinePts, nLinePts);

    ret = TRUE;

end:
    if (pLinePts) ExFreePoolWithTag(pLinePts, TAG_PATH);

    /* Restore the old mapping mode and layout */
    DC_vUseLayout(dc, dwLayout);
    IntGdiSetMapMode(dc, mapMode);
    pdcattr->szlWindowExt = szWindowExt;
    pdcattr->ptlWindowOrg = ptWindowOrg;
    pdcattr->szlViewportExt = szViewportExt;
    pdcattr->ptlViewportOrg = ptViewportOrg;

    /* Restore the world transform (in GM_ADVANCED: it marks the transforms as changed) */
    graphicsMode = pdcattr->iGraphicsMode;
    pdcattr->iGraphicsMode = GM_ADVANCED;
    PATH_RestoreWorldTransform(dc, (XFORML*)&xform);
    pdcattr->iGraphicsMode = graphicsMode;

    /* If we've moved the current point then get its new position
       which will be in device (MM_TEXT) co-ords, convert it to
       logical co-ords and re-set it.  This basically updates
       dc->CurPosX|Y so that their values are in the correct mapping
       mode.
    */
    if (i > 0 && !DC_bMirrored(dc))
    {
        POINT pt;
        IntGetCurrentPositionEx(dc, &pt);
        IntDPtoLP(dc, &pt, 1);
        IntGdiMoveToEx(dc, pt.x, pt.y, NULL);
    }
    TRACE("Leave %s, ret=%d\n", __FUNCTION__, ret);
    return ret;
}

#define round(x) ((int)((x)>0?(x)+0.5:(x)-0.5))

/* ulMiterLimit: the bits of a FLOAT, see DC_ulGetMiterLimit */
PPATH FASTCALL
IntGdiWidenPath(PPATH pPath, UINT penWidth, UINT penStyle, ULONG ulMiterLimit)
{
    gxf_long gxfMiterLimit;
    INT i, j, numStrokes, numOldStrokes, penWidthIn, penWidthOut;
    PPATH flat_path, pNewPath = NULL, *pStrokes = NULL, *pOldStrokes, pUpPath, pDownPath;
    BYTE *type;
    DWORD joint, endcap;
    KFLOATING_SAVE fpsave;
    BOOL bFail = FALSE;

    gxfMiterLimit.l = ulMiterLimit;
    endcap = (PS_ENDCAP_MASK & penStyle);
    joint = (PS_JOIN_MASK & penStyle);

    if (!(flat_path = PATH_FlattenPath(pPath)))
    {
        ERR("PATH_FlattenPath\n");
        return NULL;
    }

    penWidthIn = penWidth / 2;
    penWidthOut = penWidth / 2;
    if (penWidthIn + penWidthOut < penWidth)
        penWidthOut++;

    numStrokes = 0;

    for (i = 0, j = 0; i < flat_path->numEntriesUsed; i++, j++)
    {
        POINT point;
        if ((i == 0 || (flat_path->pFlags[i - 1] & PT_CLOSEFIGURE)) &&
                (flat_path->pFlags[i] != PT_MOVETO))
        {
            ERR("Expected PT_MOVETO %s, got path flag %c\n",
                    i == 0 ? "as first point" : "after PT_CLOSEFIGURE",
                    flat_path->pFlags[i]);
            goto Exit;
        }
        switch(flat_path->pFlags[i])
        {
            case PT_MOVETO:
                if (numStrokes > 0)
                {
                    pStrokes[numStrokes - 1]->state = PATH_Closed;
                }
                numOldStrokes = numStrokes;
                numStrokes++;
                j = 0;
                if (numStrokes == 1)
                    pStrokes = ExAllocatePoolWithTag(PagedPool, sizeof(*pStrokes), TAG_PATH);
                else
                {
                    pOldStrokes = pStrokes; // Save old pointer.
                    pStrokes = ExAllocatePoolWithTag(PagedPool, numStrokes * sizeof(*pStrokes), TAG_PATH);
                    if (!pStrokes)
                    {
                       ExFreePoolWithTag(pOldStrokes, TAG_PATH);
                       goto Exit;
                    }
                    RtlCopyMemory(pStrokes, pOldStrokes, numOldStrokes * sizeof(PPATH));
                    ExFreePoolWithTag(pOldStrokes, TAG_PATH); // Free old pointer.
                }
                if (!pStrokes)
                {
                   goto Exit;
                }
                pStrokes[numStrokes - 1] = ExAllocatePoolWithTag(PagedPool, sizeof(PATH), TAG_PATH);
                if (!pStrokes[numStrokes - 1])
                {
                    numStrokes--;
                    bFail = TRUE;
                    goto Exit;
                }
                PATH_InitGdiPath(pStrokes[numStrokes - 1]);
                pStrokes[numStrokes - 1]->state = PATH_Open;
                {
                    /* The stroke has at most the points up to the next PT_MOVETO: one allocation instead of one for
                       every doubling (a failure only leaves the growth to PATH_AddEntry) */
                    INT k, cnt = 1;

                    for (k = i + 1; k < flat_path->numEntriesUsed && flat_path->pFlags[k] != PT_MOVETO; k++)
                        cnt++;
                    PATH_ReserveEntries(pStrokes[numStrokes - 1], cnt);
                }
            case PT_LINETO:
            case (PT_LINETO | PT_CLOSEFIGURE):
                point.x = flat_path->pPoints[i].x;
                point.y = flat_path->pPoints[i].y;
                /* A point on the previous one (the corner ellipse of a round rectangle as wide as the box leaves a
                   zero-length line) has no segment: its join would be taken from a direction that does not exist
                   and notch the stroke */
                {
                    PPATH pCur = pStrokes[numStrokes - 1];
                    INT nCur = pCur->numEntriesUsed;

                    if (nCur >= 2 && pCur->pPoints[nCur - 1].x == point.x && pCur->pPoints[nCur - 1].y == point.y)
                    {
                        pCur->pFlags[nCur - 1] |= (flat_path->pFlags[i] & PT_CLOSEFIGURE);
                        break;
                    }
                }
                PATH_AddEntry(pStrokes[numStrokes - 1], &point, flat_path->pFlags[i]);
                break;
            case PT_BEZIERTO:
                /* Should never happen because of the FlattenPath call */
                ERR("Should never happen\n");
                break;
            default:
                ERR("Got path flag %c\n", flat_path->pFlags[i]);
                goto Exit;
        }
    }

    pNewPath = PATH_CreatePath( flat_path->numEntriesUsed );
    if (pNewPath == NULL)
    {
        ERR("PATH_CreatePath\n");
        goto Exit;
    }

    if (!NT_SUCCESS(KeSaveFloatingPointState(&fpsave)))
    {
        bFail = TRUE;
        goto Exit;
    }

    for (i = 0; i < numStrokes; i++)
    {
        INT nStroke = pStrokes[i]->numEntriesUsed;
        BOOL bClosedStroke = (pStrokes[i]->pFlags[nStroke - 1] & PT_CLOSEFIGURE) != 0;
        double thetaCarry = 0.0;
        BOOL bHaveCarry = FALSE;

        /* A closed figure that ends on its first point (an ellipse, a rectangle or a polygon built that way): the
           repeated point has no segment of its own. Counted, it makes the join at the start a zero-length one and the
           stroke of a geometric pen has a seam there. */
        if (bClosedStroke && nStroke > 2 &&
            pStrokes[i]->pPoints[nStroke - 1].x == pStrokes[i]->pPoints[0].x &&
            pStrokes[i]->pPoints[nStroke - 1].y == pStrokes[i]->pPoints[0].y)
            nStroke--;

        pUpPath = ExAllocatePoolWithTag(PagedPool, sizeof(PATH), TAG_PATH);
        pDownPath = ExAllocatePoolWithTag(PagedPool, sizeof(PATH), TAG_PATH);
        if (!pUpPath || !pDownPath)
        {
            if (pUpPath) ExFreePoolWithTag(pUpPath, TAG_PATH);
            if (pDownPath) ExFreePoolWithTag(pDownPath, TAG_PATH);
            KeRestoreFloatingPointState(&fpsave);
            bFail = TRUE;
            goto Exit;
        }
        PATH_InitGdiPath(pUpPath);
        pUpPath->state = PATH_Open;
        PATH_InitGdiPath(pDownPath);
        pDownPath->state = PATH_Open;
        /* A vertex adds up to three points to a side (the Bezier of a round join) */
        if (nStroke < (INT)(MAXLONG / 8))
        {
            PATH_ReserveEntries(pUpPath, 3 * nStroke + 4);
            PATH_ReserveEntries(pDownPath, 3 * nStroke + 4);
        }

        for (j = 0; j < nStroke; j++)
        {
            BOOL bCarry = bHaveCarry;

            bHaveCarry = FALSE;
            /* Beginning or end of the path if not closed */
            if (!bClosedStroke && (j == 0 || j == nStroke - 1))
            {
                /* Compute segment angle */
                INT xo, yo, xa, ya;
                double theta;
                POINT pt;
                POINT corners[2];
                if (j == 0)
                {
                    xo = pStrokes[i]->pPoints[j].x;
                    yo = pStrokes[i]->pPoints[j].y;
                    xa = pStrokes[i]->pPoints[1].x;
                    ya = pStrokes[i]->pPoints[1].y;
                }
                else
                {
                    xa = pStrokes[i]->pPoints[j - 1].x;
                    ya = pStrokes[i]->pPoints[j - 1].y;
                    xo = pStrokes[i]->pPoints[j].x;
                    yo = pStrokes[i]->pPoints[j].y;
                }
                theta = atan2(ya - yo, xa - xo);
                switch(endcap)
                {
                    case PS_ENDCAP_SQUARE :
                        pt.x = xo + round(sqrt(2) * penWidthOut * cos(M_PI_4 + theta));
                        pt.y = yo + round(sqrt(2) * penWidthOut * sin(M_PI_4 + theta));
                        PATH_AddEntry(pUpPath, &pt, (j == 0 ? PT_MOVETO : PT_LINETO));
                        pt.x = xo + round(sqrt(2) * penWidthIn * cos(- M_PI_4 + theta));
                        pt.y = yo + round(sqrt(2) * penWidthIn * sin(- M_PI_4 + theta));
                        PATH_AddEntry(pUpPath, &pt, PT_LINETO);
                        break;
                    case PS_ENDCAP_FLAT :
                        pt.x = xo + round(penWidthOut * cos(theta + M_PI_2));
                        pt.y = yo + round(penWidthOut * sin(theta + M_PI_2));
                        PATH_AddEntry(pUpPath, &pt, (j == 0 ? PT_MOVETO : PT_LINETO));
                        pt.x = xo - round(penWidthIn * cos(theta + M_PI_2));
                        pt.y = yo - round(penWidthIn * sin(theta + M_PI_2));
                        PATH_AddEntry(pUpPath, &pt, PT_LINETO);
                        break;
                    case PS_ENDCAP_ROUND :
                    default :
                        corners[0].x = xo - penWidthIn;
                        corners[0].y = yo - penWidthIn;
                        corners[1].x = xo + penWidthOut;
                        corners[1].y = yo + penWidthOut;
                        PATH_DoArcPart(pUpPath , corners, theta + M_PI_2 , theta + 3 * M_PI_4, (j == 0 ? PT_MOVETO : FALSE));
                        PATH_DoArcPart(pUpPath , corners, theta + 3 * M_PI_4 , theta + M_PI, FALSE);
                        PATH_DoArcPart(pUpPath , corners, theta + M_PI, theta +  5 * M_PI_4, FALSE);
                        PATH_DoArcPart(pUpPath , corners, theta + 5 * M_PI_4 , theta + 3 * M_PI_2, FALSE);
                        break;
                }
            }
            /* Corpse of the path */
            else
            {
                /* Compute angle */
                INT previous, next;
                double xa, ya, xb, yb, xo, yo;
                double alpha, theta, miterWidth;
                double cosA, sinA, cosB, sinB;
                DWORD _joint = joint;
                POINT pt;
                PPATH pInsidePath, pOutsidePath;
                if (j > 0 && j < nStroke - 1)
                {
                    previous = j - 1;
                    next = j + 1;
                }
                else if (j == 0)
                {
                    previous = nStroke - 1;
                    next = j + 1;
                }
                else
                {
                    previous = j - 1;
                    next = 0;
                }
                xo = pStrokes[i]->pPoints[j].x;
                yo = pStrokes[i]->pPoints[j].y;
                xa = pStrokes[i]->pPoints[previous].x;
                ya = pStrokes[i]->pPoints[previous].y;
                xb = pStrokes[i]->pPoints[next].x;
                yb = pStrokes[i]->pPoints[next].y;
                /* The direction into this vertex is the direction out of the one before it, from the same points
                   (the same value, so it is taken from there) */
                if (bCarry && j > 0)
                    theta = thetaCarry;
                else
                    theta = atan2(yo - ya, xo - xa);
                thetaCarry = atan2(yb - yo, xb - xo);
                bHaveCarry = TRUE;
                alpha = thetaCarry - theta;
                if (alpha > 0) alpha -= M_PI;
                else alpha += M_PI;
                if (_joint == PS_JOIN_MITER && gxfMiterLimit.f < fabs(1 / sin(alpha / 2)))
                {
                    _joint = PS_JOIN_BEVEL;
                }
                if (alpha > 0)
                {
                    pInsidePath = pUpPath;
                    pOutsidePath = pDownPath;
                }
                else if (alpha < 0)
                {
                    pInsidePath = pDownPath;
                    pOutsidePath = pUpPath;
                }
                else
                {
                    continue;
                }
                /* The two directions of the pen that the points of the join are made of, computed once */
                cosA = cos(theta + M_PI_2);
                sinA = sin(theta + M_PI_2);
                cosB = cos(M_PI_2 + alpha + theta);
                sinB = sin(M_PI_2 + alpha + theta);
                /* Inside angle points */
                if (alpha > 0)
                {
                    pt.x = xo - round(penWidthIn * cosA);
                    pt.y = yo - round(penWidthIn * sinA);
                }
                else
                {
                    pt.x = xo + round(penWidthIn * cosA);
                    pt.y = yo + round(penWidthIn * sinA);
                }
                PATH_AddEntry(pInsidePath, &pt, PT_LINETO);
                if (alpha > 0)
                {
                    pt.x = xo + round(penWidthIn * cosB);
                    pt.y = yo + round(penWidthIn * sinB);
                }
                else
                {
                    pt.x = xo - round(penWidthIn * cosB);
                    pt.y = yo - round(penWidthIn * sinB);
                }
                PATH_AddEntry(pInsidePath, &pt, PT_LINETO);
                /* Outside angle point */
                switch(_joint)
                {
                    case PS_JOIN_MITER :
                        miterWidth = fabs(penWidthOut / cos(M_PI_2 - fabs(alpha) / 2));
                        pt.x = xo + round(miterWidth * cos(theta + alpha / 2));
                        pt.y = yo + round(miterWidth * sin(theta + alpha / 2));
                        PATH_AddEntry(pOutsidePath, &pt, PT_LINETO);
                        break;
                    case PS_JOIN_BEVEL :
                        if (alpha > 0)
                        {
                            pt.x = xo + round(penWidthOut * cosA);
                            pt.y = yo + round(penWidthOut * sinA);
                        }
                        else
                        {
                            pt.x = xo - round(penWidthOut * cosA);
                            pt.y = yo - round(penWidthOut * sinA);
                        }
                        PATH_AddEntry(pOutsidePath, &pt, PT_LINETO);
                        if (alpha > 0)
                        {
                            pt.x = xo - round(penWidthOut * cosB);
                            pt.y = yo - round(penWidthOut * sinB);
                        }
                        else
                        {
                            pt.x = xo + round(penWidthOut * cosB);
                            pt.y = yo + round(penWidthOut * sinB);
                        }
                        PATH_AddEntry(pOutsidePath, &pt, PT_LINETO);
                        break;
                    case PS_JOIN_ROUND :
                    default :
                        if (alpha > 0)
                        {
                            pt.x = xo + round(penWidthOut * cosA);
                            pt.y = yo + round(penWidthOut * sinA);
                        }
                        else
                        {
                            pt.x = xo - round(penWidthOut * cosA);
                            pt.y = yo - round(penWidthOut * sinA);
                        }
                        PATH_AddEntry(pOutsidePath, &pt, PT_BEZIERTO);
                        pt.x = xo + round(penWidthOut * cos(theta + alpha / 2));
                        pt.y = yo + round(penWidthOut * sin(theta + alpha / 2));
                        PATH_AddEntry(pOutsidePath, &pt, PT_BEZIERTO);
                        if (alpha > 0)
                        {
                            pt.x = xo - round(penWidthOut * cosB);
                            pt.y = yo - round(penWidthOut * sinB);
                        }
                        else
                        {
                            pt.x = xo + round(penWidthOut * cosB);
                            pt.y = yo + round(penWidthOut * sinB);
                        }
                        PATH_AddEntry(pOutsidePath, &pt, PT_BEZIERTO);
                        break;
                }
            }
        }
        PATH_ReserveEntries(pNewPath, pNewPath->numEntriesUsed + pUpPath->numEntriesUsed + pDownPath->numEntriesUsed);
        type = add_points( pNewPath, pUpPath->pPoints, pUpPath->numEntriesUsed, PT_LINETO );
        if (type)
        {
            type[0] = PT_MOVETO;
            reverse_points( pDownPath->pPoints, pDownPath->numEntriesUsed );
            type = add_points( pNewPath, pDownPath->pPoints, pDownPath->numEntriesUsed, PT_LINETO );
        }
        if (!type)
        {
            PATH_DestroyGdiPath(pUpPath);
            ExFreePoolWithTag(pUpPath, TAG_PATH);
            PATH_DestroyGdiPath(pDownPath);
            ExFreePoolWithTag(pDownPath, TAG_PATH);
            KeRestoreFloatingPointState(&fpsave);
            bFail = TRUE;
            goto Exit;
        }
        if (bClosedStroke) type[0] = PT_MOVETO;

        PATH_DestroyGdiPath(pStrokes[i]);
        ExFreePoolWithTag(pStrokes[i], TAG_PATH);
        pStrokes[i] = NULL;
        PATH_DestroyGdiPath(pUpPath);
        ExFreePoolWithTag(pUpPath, TAG_PATH);
        PATH_DestroyGdiPath(pDownPath);
        ExFreePoolWithTag(pDownPath, TAG_PATH);
    }

    pNewPath->state = PATH_Closed;
    PATH_UnlockPath(pNewPath);

    KeRestoreFloatingPointState(&fpsave);

Exit:
    if (bFail)
    {
        /* Out of memory: the strokes that are left and the half-made outline are dropped */
        for (i = 0; pStrokes && i < numStrokes; i++)
        {
            if (pStrokes[i])
            {
                PATH_DestroyGdiPath(pStrokes[i]);
                ExFreePoolWithTag(pStrokes[i], TAG_PATH);
            }
        }
        if (pNewPath)
        {
            HPATH hNew = pNewPath->BaseObject.hHmgr;
            PATH_UnlockPath(pNewPath);
            PATH_Delete(hNew);
            pNewPath = NULL;
        }
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
    }
    if (pStrokes) ExFreePoolWithTag(pStrokes, TAG_PATH);
    HPATH hpathToDelete = flat_path->BaseObject.hHmgr;
    PATH_UnlockPath(flat_path);
    PATH_Delete(hpathToDelete);

    return pNewPath;
}

static
PPATH
FASTCALL
PATH_WidenPath(DC *dc)
{
    PPATH pPath, pNewPath;

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath)
    {
        EngSetLastError( ERROR_CAN_NOT_COMPLETE );
        return NULL;
    }

    pNewPath = PATH_WidenPathEx(dc, pPath);
    PATH_UnlockPath(pPath);
    return pNewPath;
}

/* The value of a FLOATOBJ: on x86 FLOATOBJ_GetFloat returns the bits of a float */
static
double
FASTCALL
PATH_FloatObjValue(PFLOATOBJ pef)
{
#ifdef _M_IX86
    union { FLOATL bits; float value; } u;

    u.bits = FLOATOBJ_GetFloat(pef);
    return u.value;
#else
    return FLOATOBJ_GetFloat(pef);
#endif
}

/* How the DC transform changes the shape of the pen.
 *
 * A pen's width is in logical units: the world transform and then the mapping mode scale it (an anisotropic mapping
 * or world transform makes the pen an ellipse). The extent of the pen on each device axis is rounded once, to whole
 * pixels (at least one), after both transforms, as measured on Windows 10 with odd page scales (width 7 under a page
 * scale of 7/3 plus a world scale of 1.5 is 25 pixels, not 24; width 25 is 88, not 87; under 7/3 plus a world scale of
 * 2: 33 and 117). One measurement does not fit: width 7 under MM_LOENGLISH (0.96) plus a world scale of 2 is 14 pixels
 * on Windows where the product is 13.44.
 *
 * Returns PEN_XFORM_NONE (draw with the width as it is), PEN_XFORM_SCALE (a circle of *pDevWidth pixels) or
 * PEN_XFORM_FULL (an ellipse: pT is the logical-to-device matrix, x' = pT[0] x + pT[2] y, y' = pT[1] x + pT[3] y).
 * Does floating point: the caller saves the floating point state.
 */
#define PEN_XFORM_NONE  0
#define PEN_XFORM_SCALE 1
#define PEN_XFORM_FULL  2

static
INT
FASTCALL
PATH_GetPenTransform(
    DC *dc,
    UINT penWidth,
    double *pT,
    UINT *pDevWidth)
{
    MATRIX mxPage;
    PMATRIX pmxWorld = &dc->pdcattr->mxWorldToPage;
    double sx, sy, wx, wy, fx, fy, a, b, c, d, n1, n2, dot, dev, rx, ry;

    if (penWidth == 0)
        return PEN_XFORM_NONE;

    DC_vGetPageToDevice(dc, &mxPage);
    sx = PATH_FloatObjValue(&mxPage.efM11);
    sy = PATH_FloatObjValue(&mxPage.efM22);
    if (sx < 0) sx = -sx;
    if (sy < 0) sy = -sy;
    a = PATH_FloatObjValue(&pmxWorld->efM11);
    b = PATH_FloatObjValue(&pmxWorld->efM12);
    c = PATH_FloatObjValue(&pmxWorld->efM21);
    d = PATH_FloatObjValue(&pmxWorld->efM22);

    /* The extent of the pen on the device x axis is penWidth * sx * |(a, c)|, on the y axis penWidth * sy * |(b, d)| */
    rx = sqrt(a * a + c * c);
    ry = sqrt(b * b + d * d);
    /* The world transform lives in memory the application can write: NaN, infinity, zero and values that overflow
       draw the pen as it is (the comparisons are written so that a NaN fails them) */
    if (!(rx > 0) || !(ry > 0) || !(sx > 0) || !(sy > 0))
        return PEN_XFORM_NONE;
    /* the matrix holds single-precision values: 7 * 7/3 * 1.5 is 24.4999986 there, and Windows rounds it up */
    wx = floor(penWidth * sx * rx + 0.5 + 1e-3);
    wy = floor(penWidth * sy * ry + 0.5 + 1e-3);
    if (!(wx <= 1e7) || !(wy <= 1e7))
        return PEN_XFORM_NONE;
    if (wx < 1) wx = 1;
    if (wy < 1) wy = 1;
    /* The rows of the matrix are scaled so that the extents are the rounded ones */
    fx = wx / (penWidth * rx);
    fy = wy / (penWidth * ry);
    if (!(fx < 1e12) || !(fy < 1e12))
        return PEN_XFORM_NONE;

    pT[0] = fx * a;
    pT[1] = fy * b;
    pT[2] = fx * c;
    pT[3] = fy * d;

    n1 = sqrt(pT[0] * pT[0] + pT[1] * pT[1]);
    n2 = sqrt(pT[2] * pT[2] + pT[3] * pT[3]);
    dot = pT[0] * pT[2] + pT[1] * pT[3];
    if (n1 <= 0 || n2 <= 0)
        return PEN_XFORM_NONE;

    if (fabs(n1 - n2) <= 1e-4 * n1 && fabs(dot) <= 1e-4 * n1 * n2)
    {
        dev = n1 * penWidth;
        if (fabs(dev - penWidth) < 1e-3)
            return PEN_XFORM_NONE;
        dev = floor(dev + 0.5);
        if (dev < 1) dev = 1;
        if (dev > 100000) return PEN_XFORM_NONE;
        *pDevWidth = (UINT)dev;
        return PEN_XFORM_SCALE;
    }

    if (fabs(pT[0] * pT[3] - pT[1] * pT[2]) < 1e-9)
        return PEN_XFORM_NONE;
    return PEN_XFORM_FULL;
}

/* A one-pixel pen (CreatePen width 1) is scaled like any other pen: wide when the transform makes it more than a pixel */
BOOL
FASTCALL
PATH_IsWidePen(DC *dc, PBRUSH pbrLine)
{
    KFLOATING_SAVE fpsave;
    double T[4];
    UINT devWidth = 0;
    INT iKind;
    BOOL bWide = FALSE;

    if (IntIsEffectiveWidePen(pbrLine))
        return TRUE;

    if (pbrLine->lWidth != 1 ||
        !(pbrLine->flAttrs & BR_IS_OLDSTYLEPEN) ||
        (pbrLine->ulPenStyle & PS_STYLE_MASK) != PS_SOLID)
        return FALSE;

    if (dc->pdcattr->iMapMode == MM_TEXT && dc->pdcattr->iGraphicsMode == GM_COMPATIBLE)
        return FALSE;

    if (!NT_SUCCESS(KeSaveFloatingPointState(&fpsave)))
        return FALSE;
    iKind = PATH_GetPenTransform(dc, 1, T, &devWidth);
    if (iKind == PEN_XFORM_SCALE)
        bWide = (devWidth > 1);
    else if (iKind == PEN_XFORM_FULL)
        bWide = (T[0] * T[0] + T[1] * T[1] > 2.25 || T[2] * T[2] + T[3] * T[3] > 2.25); /* an axis of 1.5 pixels or more */
    KeRestoreFloatingPointState(&fpsave);

    return bWide;
}

/* TRUE when the world transform (advanced graphics mode) reverses orientation, as a flip of one axis does. An arc keeps
 * its direction in logical space, so on the screen it runs the other way (Windows: Arc under a world transform with
 * eM22 = -1 draws the mirror image; a mapping mode that flips an axis, MM_LOENGLISH, does not reverse it). */
BOOL
FASTCALL
PATH_IsWorldFlipped(DC *dc)
{
    KFLOATING_SAVE fpsave;
    PMATRIX pmxWorld = &dc->pdcattr->mxWorldToPage;
    double det;

    if (dc->pdcattr->iGraphicsMode != GM_ADVANCED)
        return FALSE;

    if (!NT_SUCCESS(KeSaveFloatingPointState(&fpsave)))
        return FALSE;
    det = PATH_FloatObjValue(&pmxWorld->efM11) * PATH_FloatObjValue(&pmxWorld->efM22) -
          PATH_FloatObjValue(&pmxWorld->efM12) * PATH_FloatObjValue(&pmxWorld->efM21);
    KeRestoreFloatingPointState(&fpsave);

    return det < 0;
}

/* TRUE when the transform from the logical space to the device turns the orientation round: the page mapping flips ONE axis (a negative
 * extent, or a page mapping that runs y upwards), taken together with the world transform in GM_ADVANCED (the world transform is
 * not applied in GM_COMPATIBLE). Two flips cancel. This is a property of the transform, not of the order of the corners of a box */
BOOL
FASTCALL
PATH_IsDeviceFlipped(DC *dc)
{
    KFLOATING_SAVE fpsave;
    MATRIX mxPage;
    MATRIX mxWorld;
    double det;

    if (!NT_SUCCESS(KeSaveFloatingPointState(&fpsave)))
        return FALSE;
    /* the world transform lives in memory the application can write: it is copied once, and read from the copy. A matrix that is
       singular (a determinant of 0), or holds NaN or infinity, gives a determinant that is not below 0: no exchange */
    mxWorld = dc->pdcattr->mxWorldToPage;
    DC_vGetPageToDevice(dc, &mxPage);
    det = PATH_FloatObjValue(&mxPage.efM11) * PATH_FloatObjValue(&mxPage.efM22) -
          PATH_FloatObjValue(&mxPage.efM12) * PATH_FloatObjValue(&mxPage.efM21);
    if (dc->pdcattr->iGraphicsMode == GM_ADVANCED)
        det *= PATH_FloatObjValue(&mxWorld.efM11) * PATH_FloatObjValue(&mxWorld.efM22) -
               PATH_FloatObjValue(&mxWorld.efM12) * PATH_FloatObjValue(&mxWorld.efM21);
    KeRestoreFloatingPointState(&fpsave);

    return det < 0;
}

/* TRUE when the arcs of the DC run the other way on the device than the direction of the DC says: AngleArc (both graphics modes) and the
 * other arcs in GM_ADVANCED under a transform that turns the orientation round (measured on Windows 10: the layout turns the
 * direction of the arcs round in GM_COMPATIBLE, which the direction of the DC already holds, and does not in GM_ADVANCED, where the
 * direction is that of the logical plane: the arcs of a window DC of a mirrored window and of a memory DC under SetLayout follow the
 * transform only) */
BOOL
FASTCALL
PATH_IsArcDirectionTurned(DC *dc)
{
    BOOL bFlipped = PATH_IsDeviceFlipped(dc);

    if (dc->dclevel.flPath & DCPATH_ANGLEARC)
        return bFlipped;
    if (dc->pdcattr->iGraphicsMode == GM_ADVANCED)
        return bFlipped;
    return FALSE;
}

/* The size in device pixels of the pen of pbrLine across a horizontal line (*pcy, the pen's extent in y) and across a
 * vertical line (*pcx, its extent in x), for the shapes the engine draws as rings (Arc, Pie, Chord, Ellipse, RoundRect)
 * and for the bounds of a wide line. The transform changes the pen as PATH_WidenPathScaled applies it. A pen that the
 * transform does not scale (width 0, cosmetic, a one-pixel pen of a dashed style) keeps its width. */
VOID
FASTCALL
PATH_GetPenDeviceWidths(
    DC *dc,
    PBRUSH pbrLine,
    LONG *pcx,
    LONG *pcy)
{
    KFLOATING_SAVE fpsave;
    double T[4], ex, ey;
    UINT devWidth = 0;
    LONG lWidth = pbrLine->lWidth;
    INT iKind;

    *pcx = *pcy = lWidth;

    if (lWidth < 1 || (pbrLine->flAttrs & BR_IS_NULL))
        return;

    if (pbrLine->flAttrs & BR_IS_OLDSTYLEPEN)
    {
        if (lWidth == 1 && (pbrLine->ulPenStyle & PS_STYLE_MASK) != PS_SOLID)
            return;
    }
    else if ((pbrLine->ulPenStyle & PS_TYPE_MASK) != PS_GEOMETRIC)
    {
        return;
    }

    if (dc->pdcattr->iMapMode == MM_TEXT && dc->pdcattr->iGraphicsMode == GM_COMPATIBLE)
        return;

    if (!NT_SUCCESS(KeSaveFloatingPointState(&fpsave)))
        return;
    iKind = PATH_GetPenTransform(dc, lWidth, T, &devWidth);
    if (iKind == PEN_XFORM_SCALE)
    {
        *pcx = *pcy = (LONG)devWidth;
    }
    else if (iKind == PEN_XFORM_FULL)
    {
        ex = floor(lWidth * sqrt(T[0] * T[0] + T[2] * T[2]) + 0.5);
        ey = floor(lWidth * sqrt(T[1] * T[1] + T[3] * T[3]) + 0.5);
        if (ex < 1) ex = 1;
        if (ey < 1) ey = 1;
        if (ex > 100000 || ey > 100000)
            ex = ey = lWidth;
        *pcx = (LONG)ex;
        *pcy = (LONG)ey;
    }
    KeRestoreFloatingPointState(&fpsave);
}

/* ---- Ellipse, RoundRect, Arc, Pie and Chord with a wide pen, and under a rotation ----
 *
 * A wide pen is centred on the outline of the shape (Windows 10: width 7 around Ellipse(48, 48, 208, 208) covers the
 * pixels 45 to 210), so the shape is built as a path and stroked like Rectangle and Polygon are; the rasterisers of the
 * rings stay for cosmetic pens. Under a rotation of the world transform the shape is rotated too (the Bezier points of
 * the path are transformed one by one instead of the corners of the box).
 */

typedef struct _PATH_LPMAP
{
    double m11, m12, m21, m22, dx, dy;
} PATH_LPMAP;

/* The logical to device transform in double precision. The caller saves the floating point state. */
static
VOID
PATH_GetLPMap(DC *dc, PATH_LPMAP *pmap)
{
    PMATRIX pmx = DC_pmxWorldToDevice(dc);

    pmap->m11 = PATH_FloatObjValue(&pmx->efM11);
    pmap->m12 = PATH_FloatObjValue(&pmx->efM12);
    pmap->m21 = PATH_FloatObjValue(&pmx->efM21);
    pmap->m22 = PATH_FloatObjValue(&pmx->efM22);
    pmap->dx = PATH_FloatObjValue(&pmx->efDx);
    pmap->dy = PATH_FloatObjValue(&pmx->efDy);
}

/* A logical point to the nearest device point; FALSE when it does not fit 27 bits (or is not a number) */
static
BOOL
PATH_MapLP(const PATH_LPMAP *pmap, double x, double y, POINT *ppt)
{
    double dx = pmap->m11 * x + pmap->m21 * y + pmap->dx;
    double dy = pmap->m12 * x + pmap->m22 * y + pmap->dy;

    if (!(fabs(dx) < 134217728.0) || !(fabs(dy) < 134217728.0))
        return FALSE;
    ppt->x = (LONG)floor(dx + 0.5);
    ppt->y = (LONG)floor(dy + 0.5);
    return TRUE;
}

/* TRUE when the logical to device transform turns the axes (a rotation or a shear of the world transform) */
BOOL
FASTCALL
PATH_IsWorldRotated(DC *dc)
{
    /* The flags of the matrix (IntRectangle reads them the same way): no floating point. The matrix is recalculated on
       demand, bring it up to date before reading the flag (it can still describe the previous transform). */
    DC_vUpdateWorldToDevice(dc);
    return !(dc->pdcattr->mxWorldToDevice.flAccel & XFORM_SCALE);
}

/* Adds the 4 Bezier points of one segment as entries, the first of them with the entry type startType (0: the current
   point is the first point and is not added again). */
static
BOOL
PATH_AddBezierSegment(PPATH pPath, const POINT *pts, BYTE startType)
{
    INT start = startType ? 0 : 1;
    BYTE *type;

    type = add_points(pPath, pts + start, 4 - start, PT_BEZIERTO);
    if (!type)
        return FALSE;
    if (startType)
        type[0] = startType;
    return TRUE;
}

/* The 13 device points of the Bezier outline of the ellipse. All floating point work is between the save and the
   restore of the state. *pbEmpty is set for a box without area (GM_COMPATIBLE excludes the bottom and right edges). */
static
BOOL
PATH_EllipseRotPoints(DC *dc, INT x1, INT y1, INT x2, INT y2, POINT *pts, PBOOL pbEmpty)
{
    KFLOATING_SAVE fpsave;
    PATH_LPMAP map;
    double lp[13][2];
    double l, t, r, b, cx, cy, rx, ry, k = 0.5522847498307935;
    BOOL bOk = TRUE;
    INT i;

    *pbEmpty = FALSE;
    if (!NT_SUCCESS(KeSaveFloatingPointState(&fpsave)))
        return FALSE;

    l = min(x1, x2); r = max(x1, x2);
    t = min(y1, y2); b = max(y1, y2);
    if (dc->pdcattr->iGraphicsMode == GM_COMPATIBLE)
    {
        if (l == r || t == b)
        {
            *pbEmpty = TRUE;
            KeRestoreFloatingPointState(&fpsave);
            return TRUE;
        }
        r -= 1.0;
        b -= 1.0;
    }
    cx = (l + r) / 2.0; cy = (t + b) / 2.0;
    rx = (r - l) / 2.0; ry = (b - t) / 2.0;

    lp[0][0] = cx + rx;     lp[0][1] = cy;
    lp[1][0] = cx + rx;     lp[1][1] = cy - k * ry;
    lp[2][0] = cx + k * rx; lp[2][1] = cy - ry;
    lp[3][0] = cx;          lp[3][1] = cy - ry;
    lp[4][0] = cx - k * rx; lp[4][1] = cy - ry;
    lp[5][0] = cx - rx;     lp[5][1] = cy - k * ry;
    lp[6][0] = cx - rx;     lp[6][1] = cy;
    lp[7][0] = cx - rx;     lp[7][1] = cy + k * ry;
    lp[8][0] = cx - k * rx; lp[8][1] = cy + ry;
    lp[9][0] = cx;          lp[9][1] = cy + ry;
    lp[10][0] = cx + k * rx; lp[10][1] = cy + ry;
    lp[11][0] = cx + rx;    lp[11][1] = cy + k * ry;
    lp[12][0] = cx + rx;    lp[12][1] = cy;

    PATH_GetLPMap(dc, &map);
    for (i = 0; i < 13 && bOk; i++)
        bOk = PATH_MapLP(&map, lp[i][0], lp[i][1], &pts[i]);
    KeRestoreFloatingPointState(&fpsave);
    return bOk;
}

static
BOOL
PATH_EllipseRot(DC *dc, INT x1, INT y1, INT x2, INT y2)
{
    PPATH pPath;
    POINT pts[13];
    BYTE *type;
    BOOL bEmpty;

    if (!PATH_EllipseRotPoints(dc, x1, y1, x2, y2, pts, &bEmpty))
        return FALSE;
    if (bEmpty)
        return TRUE;

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath)
        return FALSE;

    if (dc->dclevel.flPath & DCPATH_CLOCKWISE) reverse_points(pts, 13);
    if (!(type = add_points(pPath, pts, 13, PT_BEZIERTO)))
    {
        PATH_UnlockPath(pPath);
        return FALSE;
    }
    type[0] = PT_MOVETO;

    IntGdiCloseFigure(pPath);
    PATH_UnlockPath(pPath);
    return TRUE;
}

/* The 16 device points of the Bezier outline of the round rectangle (as PATH_EllipseRotPoints) */
static
BOOL
PATH_RoundRectRotPoints(DC *dc, INT x1, INT y1, INT x2, INT y2, INT ell_width, INT ell_height, POINT *pts, PBOOL pbEmpty)
{
    KFLOATING_SAVE fpsave;
    PATH_LPMAP map;
    double lp[16][2];
    double l, t, r, b, ew, eh, xo, yo;
    BOOL bOk = TRUE;
    INT i;

    *pbEmpty = FALSE;
    if (!NT_SUCCESS(KeSaveFloatingPointState(&fpsave)))
        return FALSE;

    l = min(x1, x2); r = max(x1, x2);
    t = min(y1, y2); b = max(y1, y2);
    if (dc->pdcattr->iGraphicsMode == GM_COMPATIBLE)
    {
        if (l == r || t == b)
        {
            *pbEmpty = TRUE;
            KeRestoreFloatingPointState(&fpsave);
            return TRUE;
        }
        r -= 1.0;
        b -= 1.0;
    }
    ew = fabs((double)ell_width);
    eh = fabs((double)ell_height);
    if (ew > r - l) ew = r - l;
    if (eh > b - t) eh = b - t;
    xo = ew * 0.22385762508460333;   /* w * (1 - 0.5522847) / 2 */
    yo = eh * 0.22385762508460333;
    ew /= 2.0;
    eh /= 2.0;

#define RRPT(n, px, py) do { lp[n][0] = (px); lp[n][1] = (py); } while (0)
    RRPT(0, r, t + eh);
    RRPT(1, r, t + yo);
    RRPT(2, r - xo, t);
    RRPT(3, r - ew, t);
    RRPT(4, l + ew, t);
    RRPT(5, l + xo, t);
    RRPT(6, l, t + yo);
    RRPT(7, l, t + eh);
    RRPT(8, l, b - eh);
    RRPT(9, l, b - yo);
    RRPT(10, l + xo, b);
    RRPT(11, l + ew, b);
    RRPT(12, r - ew, b);
    RRPT(13, r - xo, b);
    RRPT(14, r, b - yo);
    RRPT(15, r, b - eh);
#undef RRPT

    PATH_GetLPMap(dc, &map);
    for (i = 0; i < 16 && bOk; i++)
        bOk = PATH_MapLP(&map, lp[i][0], lp[i][1], &pts[i]);
    KeRestoreFloatingPointState(&fpsave);
    return bOk;
}

static
BOOL
PATH_RoundRectRot(DC *dc, INT x1, INT y1, INT x2, INT y2, INT ell_width, INT ell_height)
{
    PPATH pPath;
    POINT pts[16];
    BYTE *type;
    BOOL bEmpty;

    if (!PATH_RoundRectRotPoints(dc, x1, y1, x2, y2, ell_width, ell_height, pts, &bEmpty))
        return FALSE;
    if (bEmpty)
        return TRUE;

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath)
        return FALSE;

    if (dc->dclevel.flPath & DCPATH_CLOCKWISE) reverse_points(pts, 16);
    if (!(type = add_points(pPath, pts, 16, PT_BEZIERTO)))
    {
        PATH_UnlockPath(pPath);
        return FALSE;
    }
    type[0] = PT_MOVETO;
    type[4] = type[8] = type[12] = PT_LINETO;

    IntGdiCloseFigure(pPath);
    PATH_UnlockPath(pPath);
    return TRUE;
}

/* Arc, Chord, Pie and ArcTo under a rotation: the arc is computed on the ellipse in logical space (the angle of a radial
 * point is the one of its normalized position) and its Bezier points are transformed one by one. As on the screen
 * without a rotation, the arc runs counterclockwise unless the world transform flips an axis (then it is the mirror
 * image); a mapping mode that flips an axis does not reverse it. */
static
BOOL
PATH_ArcRot(
    DC *dc,
    INT x1, INT y1, INT x2, INT y2,
    INT xStart, INT yStart, INT xEnd, INT yEnd,
    INT direction,
    INT lines)
{
    KFLOATING_SAVE fpsave;
    PATH_LPMAP map;
    PPATH pPath;
    double l, t, r, b, cx, cy, rx, ry, angleStart, angleEnd, angleStartQuadrant, angleEndQuadrant = 0.0;
    double det;
    BOOL bInc, bStart, bEnd, bRet = TRUE, bFlagClockwise, bCcwDev;
    POINT pointCurPos, centre;
    INT numEntriesOld, nParts = 0;
    BOOL bNewStrokeOld;

    /* Everything that touches floating point happens between the save and the restore of its state */
    if (!NT_SUCCESS(KeSaveFloatingPointState(&fpsave)))
        return FALSE;

    l = min(x1, x2); r = max(x1, x2);
    t = min(y1, y2); b = max(y1, y2);

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath)
    {
        KeRestoreFloatingPointState(&fpsave);
        return FALSE;
    }
    /* What the path holds now: a failure leaves it as it was (not with a lone PT_MOVETO) */
    numEntriesOld = pPath->numEntriesUsed;
    bNewStrokeOld = pPath->newStroke;

    if (direction)
        bFlagClockwise = (direction == AD_CLOCKWISE);
    else
        bFlagClockwise = ((dc->dclevel.flPath & DCPATH_CLOCKWISE) != 0);

    PATH_GetLPMap(dc, &map);

    cx = (l + r) / 2.0; cy = (t + b) / 2.0;
    rx = (r - l) / 2.0; ry = (b - t) / 2.0;
    angleStart = atan2(((double)yStart - cy) / ry, ((double)xStart - cx) / rx);
    angleEnd = atan2(((double)yEnd - cy) / ry, ((double)xEnd - cx) / rx);

    /* The direction on the screen: counterclockwise, reversed by a world transform that flips an axis. Increasing angle
       runs clockwise on the screen when the logical to device transform keeps the orientation. */
    det = map.m11 * map.m22 - map.m12 * map.m21;
    bCcwDev = (!bFlagClockwise) != (PATH_IsWorldFlipped(dc) != FALSE);
    bInc = !(bCcwDev == (det > 0));

    /* Make sure the end angle is "on the right side" of the start angle */
    if (bInc)
    {
        if (angleEnd <= angleStart)
            angleEnd += 2 * M_PI;
    }
    else
    {
        if (angleEnd >= angleStart)
            angleEnd -= 2 * M_PI;
    }

    /* In GM_COMPATIBLE, don't include bottom and right edges (but for the circle of AngleArc, see PATH_Arc) */
    if (dc->pdcattr->iGraphicsMode == GM_COMPATIBLE && !(dc->dclevel.flPath & DCPATH_ANGLEARC))
    {
        r -= 1.0;
        b -= 1.0;
        cx = (l + r) / 2.0; cy = (t + b) / 2.0;
        rx = (r - l) / 2.0; ry = (b - t) / 2.0;
    }

    /* arcto: Add a PT_MOVETO only if this is the first entry in a stroke */
    if (lines == GdiTypeArcTo && pPath->newStroke)
    {
        pPath->newStroke = FALSE;
        IntGetCurrentPositionEx(dc, &pointCurPos);
        CoordLPtoDP(dc, &pointCurPos);
        if (!PATH_AddEntry(pPath, &pointCurPos, PT_MOVETO))
        {
            bRet = FALSE;
            goto Exit;
        }
    }

    bStart = TRUE;
    bEnd = FALSE;
    do
    {
        double halfAngle, a, xn[4], yn[4];
        POINT pts[4];
        INT i;

        if (bStart)
        {
            angleStartQuadrant = angleStart;
            if (bInc)
                angleEndQuadrant = (floor(angleStart / M_PI_2) + 1.0) * M_PI_2;
            else
                angleEndQuadrant = (ceil(angleStart / M_PI_2) - 1.0) * M_PI_2;
        }
        else
        {
            angleStartQuadrant = angleEndQuadrant;
            if (bInc)
                angleEndQuadrant += M_PI_2;
            else
                angleEndQuadrant -= M_PI_2;
        }

        /* Have we reached the last part of the arc? */
        if ((bInc && angleEnd < angleEndQuadrant) || (!bInc && angleEnd > angleEndQuadrant))
        {
            angleEndQuadrant = angleEnd;
            bEnd = TRUE;
        }

        /* Control points of the Bezier spline of this part, on the unit circle */
        halfAngle = (angleEndQuadrant - angleStartQuadrant) / 2.0;
        if (fabs(halfAngle) > 1e-8)
        {
            a = 4.0 / 3.0 * (1 - cos(halfAngle)) / sin(halfAngle);
            xn[0] = cos(angleStartQuadrant);
            yn[0] = sin(angleStartQuadrant);
            xn[1] = xn[0] - a * yn[0];
            yn[1] = yn[0] + a * xn[0];
            xn[3] = cos(angleEndQuadrant);
            yn[3] = sin(angleEndQuadrant);
            xn[2] = xn[3] + a * yn[3];
            yn[2] = yn[3] - a * xn[3];
        }
        else
        {
            for (i = 0; i < 4; i++)
            {
                xn[i] = cos(angleStartQuadrant);
                yn[i] = sin(angleStartQuadrant);
            }
        }

        for (i = 0; i < 4; i++)
        {
            if (!PATH_MapLP(&map, cx + rx * xn[i], cy + ry * yn[i], &pts[i]))
            {
                bRet = FALSE;
                goto Exit;
            }
        }
        if (!PATH_AddBezierSegment(pPath, pts, bStart ? (lines == GdiTypeArcTo ? PT_LINETO : PT_MOVETO) : 0))
        {
            bRet = FALSE;
            goto Exit;
        }
        bStart = FALSE;

        /* The angles span less than 2 * pi: at most five parts (they are finite, but the loop must end regardless) */
        if (++nParts > 6)
        {
            bRet = FALSE;
            goto Exit;
        }
    }
    while (!bEnd);

    if (lines == GdiTypeArcTo)
    {
        update_current_pos(pPath);
    }
    else if (lines == GdiTypeChord)
    {
        IntGdiCloseFigure(pPath);
    }
    else if (lines == GdiTypePie)
    {
        if (!PATH_MapLP(&map, cx, cy, &centre) ||
            !PATH_AddEntry(pPath, &centre, PT_LINETO | PT_CLOSEFIGURE))
            bRet = FALSE;
    }

Exit:
    if (!bRet)
    {
        pPath->numEntriesUsed = numEntriesOld;
        pPath->newStroke = bNewStrokeOld;
    }
    KeRestoreFloatingPointState(&fpsave);
    PATH_UnlockPath(pPath);
    return bRet;
}

/* TRUE when Ellipse, RoundRect, Arc, Pie and Chord draw their outline as a stroked path: a wide pen (not the inside
   frame one, which lies inside the box like the rings do) */
BOOL
FASTCALL
PATH_IsShapeStroked(DC *dc, PBRUSH pbrLine)
{
    if (!pbrLine || pbrLine != dc->dclevel.pbrLine)
        return FALSE;
    if ((pbrLine->flAttrs & BR_IS_NULL) || (pbrLine->ulPenStyle & PS_STYLE_MASK) == PS_NULL)
        return FALSE;
    if ((pbrLine->ulPenStyle & PS_STYLE_MASK) == PS_INSIDEFRAME)
        return FALSE;
    return PATH_IsWidePen(dc, pbrLine);
}

/* Draws a shape as a path: fills it (the callers do not fill the box of a shape that is stroked: the fill of the path lies
   under the stroke, which is centred on the path, so no pixel between the two is left out) and
   strokes it with the pen of the DC (nothing for a null pen). The coordinates are the logical ones of the call. For PATH_SHAPE_ROUNDRECT p1
   and p2 are the width and height of the corner ellipse; for PATH_SHAPE_ARC p1,p2 is the start and p3,p4 the end point.
   bRot is PATH_IsWorldRotated of the caller. The DC does not hold an open path. */
BOOL
FASTCALL
PATH_DrawShape(
    PDC dc,
    INT iShape,
    INT x1, INT y1, INT x2, INT y2,
    INT p1, INT p2, INT p3, INT p4,
    ARCTYPE arctype,
    BOOL bRot)
{
    PPATH pPath;
    HPATH hOldPath = dc->dclevel.hPath;
    FLONG flOldPath = dc->dclevel.flPath;
    PBRUSH pbrFill = dc->dclevel.pbrFill;
    BOOL bPathOk, ret = FALSE;
    INT direction = 0;

    pPath = PATH_CreatePath(32);
    if (!pPath)
        return FALSE;
    dc->dclevel.hPath = pPath->BaseObject.hHmgr;
    dc->dclevel.flPath &= ~DCPATH_ACTIVE;

    switch (iShape)
    {
        case PATH_SHAPE_ELLIPSE:
            bPathOk = PATH_Ellipse(dc, x1, y1, x2, y2);
            break;
        case PATH_SHAPE_ROUNDRECT:
            bPathOk = PATH_RoundRect(dc, x1, y1, x2, y2, p1, p2);
            break;
        default:
            /* the direction of the DC is turned round by PATH_Arc under a transform that turns the orientation round; the rotated
               one does that itself */
            if (bRot)
                direction = ((dc->dclevel.flPath & DCPATH_CLOCKWISE) != 0) ? AD_CLOCKWISE : AD_COUNTERCLOCKWISE;
            bPathOk = PATH_Arc(dc, x1, y1, x2, y2, p1, p2, p3, p4, direction,
                               (arctype == GdiTypeArcTo) ? GdiTypeArc : arctype);
            break;
    }

    pPath->state = PATH_Closed;

    if (!bPathOk)
    {
        ret = FALSE;
    }
    else if (pPath->numEntriesUsed == 0)
    {
        ret = TRUE;
    }
    else
    {
        PBRUSH pbrLine = dc->dclevel.pbrLine;

        ret = TRUE;
        /* The fill of a stroked shape is the path: a box fill and a stroke of a pen of 2 or 3 pixels left pixels between them */
        if (pbrFill && !(pbrFill->flAttrs & BR_IS_NULL) &&
            (iShape != PATH_SHAPE_ARC || arctype == GdiTypeChord || arctype == GdiTypePie))
        {
            /* The region is made of lines */
            PPATH pFlat = PATH_FlattenPath(pPath);

            if (pFlat)
            {
                HPATH hFlat = pFlat->BaseObject.hHmgr;

                ret = PATH_FillPathEx(dc, pFlat, pbrFill, IntGetFillMode(dc));
                PATH_UnlockPath(pFlat);
                PATH_Delete(hFlat);
            }
            else
                ret = FALSE;
        }
        if (ret && pbrLine && !(pbrLine->flAttrs & BR_IS_NULL) && (pbrLine->ulPenStyle & PS_STYLE_MASK) != PS_NULL)
            ret = PATH_StrokePath(dc, pPath);
    }

    PATH_UnlockPath(pPath);
    PATH_Delete(dc->dclevel.hPath);
    dc->dclevel.hPath = hOldPath;
    dc->dclevel.flPath = flOldPath;
    return ret;
}

/* Widens pPath (device points) with a pen of penWidth logical units under the DC transform */
static
PPATH
FASTCALL
PATH_WidenPathScaled(DC *dc, PPATH pPath, UINT penWidth, UINT penStyle)
{
    KFLOATING_SAVE fpsave;
    double T[4], det;
    UINT devWidth = 0;
    INT iKind, i;
    PPATH pTmp, pNew;
    const INT K = 16;
    BOOL bOk;

    if (!NT_SUCCESS(KeSaveFloatingPointState(&fpsave)))
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    iKind = PATH_GetPenTransform(dc, penWidth, T, &devWidth);
    KeRestoreFloatingPointState(&fpsave);

    if (iKind == PEN_XFORM_NONE)
        return IntGdiWidenPath(pPath, penWidth, penStyle, DC_ulGetMiterLimit(dc));
    if (iKind == PEN_XFORM_SCALE)
        return IntGdiWidenPath(pPath, devWidth, penStyle, DC_ulGetMiterLimit(dc));

    /* The pen space is K times finer: a width that would overflow keeps its device width */
    if (penWidth > (1u << 24))
        return IntGdiWidenPath(pPath, penWidth, penStyle, DC_ulGetMiterLimit(dc));

    /* An ellipse: widen with a round pen in pen space (the logical space, K times finer) and map the outline to the
       device. Entries are integer points, so K keeps the precision. */
    det = T[0] * T[3] - T[1] * T[2];
    pTmp = PATH_CreatePath(pPath->numEntriesUsed);
    if (!pTmp)
        return IntGdiWidenPath(pPath, penWidth, penStyle, DC_ulGetMiterLimit(dc));

    bOk = NT_SUCCESS(KeSaveFloatingPointState(&fpsave));
    if (!bOk)
    {
        HPATH hTmp = pTmp->BaseObject.hHmgr;
        PATH_UnlockPath(pTmp);
        PATH_Delete(hTmp);
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    for (i = 0; i < pPath->numEntriesUsed && bOk; i++)
    {
        double qx, qy;
        POINT pt;

        qx = K * (T[3] * pPath->pPoints[i].x - T[2] * pPath->pPoints[i].y) / det;
        qy = K * (-T[1] * pPath->pPoints[i].x + T[0] * pPath->pPoints[i].y) / det;
        if (qx > 5e8 || qx < -5e8 || qy > 5e8 || qy < -5e8)
        {
            bOk = FALSE;
            break;
        }
        pt.x = (LONG)floor(qx + 0.5);
        pt.y = (LONG)floor(qy + 0.5);
        bOk = PATH_AddEntry(pTmp, &pt, pPath->pFlags[i]);
    }
    KeRestoreFloatingPointState(&fpsave);

    pTmp->state = pPath->state;
    if (!bOk)
    {
        HPATH hTmp = pTmp->BaseObject.hHmgr;
        PATH_UnlockPath(pTmp);
        PATH_Delete(hTmp);
        return IntGdiWidenPath(pPath, penWidth, penStyle, DC_ulGetMiterLimit(dc));
    }

    pNew = IntGdiWidenPath(pTmp, penWidth * K, penStyle, DC_ulGetMiterLimit(dc));
    {
        HPATH hTmp = pTmp->BaseObject.hHmgr;
        PATH_UnlockPath(pTmp);
        PATH_Delete(hTmp);
    }
    if (!pNew)
        return NULL;

    if (!NT_SUCCESS(KeSaveFloatingPointState(&fpsave)))
    {
        HPATH hNew = pNew->BaseObject.hHmgr;
        PATH_Delete(hNew);
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    for (i = 0; i < pNew->numEntriesUsed; i++)
    {
        double qx = pNew->pPoints[i].x, qy = pNew->pPoints[i].y;
        double dx = (T[0] * qx + T[2] * qy) / K, dy = (T[1] * qx + T[3] * qy) / K;

        /* The outline can lie anywhere (a huge pen, a nearly singular transform): the device space is 28 bits, and a
           double that does not fit a LONG must not be converted (NaN fails the comparisons and becomes 0) */
        if (!(dx > -134217728.0)) dx = (dx != dx) ? 0.0 : -134217728.0;
        if (!(dx < 134217728.0)) dx = 134217728.0;
        if (!(dy > -134217728.0)) dy = (dy != dy) ? 0.0 : -134217728.0;
        if (!(dy < 134217728.0)) dy = 134217728.0;
        pNew->pPoints[i].x = (LONG)floor(dx + 0.5);
        pNew->pPoints[i].y = (LONG)floor(dy + 0.5);
    }
    KeRestoreFloatingPointState(&fpsave);

    return pNew;
}

PPATH
FASTCALL
PATH_WidenPathEx(DC *dc, PPATH pPath)
{
    INT size;
    UINT penWidth, penStyle;
    DWORD obj_type;
    LPEXTLOGPEN elp;
    PDC_ATTR pdcattr = dc->pdcattr;

    if (pPath->state != PATH_Closed)
    {
        TRACE("PWP 1\n");
        EngSetLastError(ERROR_CAN_NOT_COMPLETE);
        return NULL;
    }

    size = GreGetObject(pdcattr->hpen, 0, NULL);
    if (!size)
    {
        TRACE("PWP 2\n");
        EngSetLastError(ERROR_CAN_NOT_COMPLETE);
        return NULL;
    }

    elp = ExAllocatePoolWithTag(PagedPool, size, TAG_PATH);
    if (elp == NULL)
    {
        TRACE("PWP 3\n");
        EngSetLastError(ERROR_OUTOFMEMORY);
        return NULL;
    }

    GreGetObject(pdcattr->hpen, size, elp);

    obj_type = GDI_HANDLE_GET_TYPE(pdcattr->hpen);
    if (obj_type == GDI_OBJECT_TYPE_PEN)
    {
        penStyle = ((LOGPEN*)elp)->lopnStyle;
    }
    else if (obj_type == GDI_OBJECT_TYPE_EXTPEN)
    {
        penStyle = elp->elpPenStyle;
    }
    else
    {
        TRACE("PWP 4\n");
        EngSetLastError(ERROR_CAN_NOT_COMPLETE);
        ExFreePoolWithTag(elp, TAG_PATH);
        return NULL;
    }

    penWidth = elp->elpWidth;
    ExFreePoolWithTag(elp, TAG_PATH);

    /* The function cannot apply to cosmetic pens */
    if (obj_type == GDI_OBJECT_TYPE_EXTPEN &&
        (PS_TYPE_MASK & penStyle) == PS_COSMETIC)
    {
        TRACE("PWP 5\n");
        EngSetLastError(ERROR_CAN_NOT_COMPLETE);
        return FALSE;
    }

    return PATH_WidenPathScaled(dc, pPath, penWidth, penStyle);
}

static inline INT int_from_fixed(FIXED f)
{
    return (f.fract >= 0x8000) ? (f.value + 1) : f.value;
}

/**********************************************************************
 *      PATH_BezierTo
 *
 * Internally used by PATH_add_outline
 */
static
VOID
FASTCALL
PATH_BezierTo(
    PPATH pPath,
    POINT *lppt,
    INT n)
{
    if (n < 2) return;

    if (n == 2)
    {
        PATH_AddEntry(pPath, &lppt[1], PT_LINETO);
    }
    else if (n == 3)
    {
        add_points( pPath, lppt, 3, PT_BEZIERTO );
    }
    else
    {
        POINT pt[3];
        INT i = 0;

        pt[2] = lppt[0];
        n--;

        while (n > 2)
        {
            pt[0] = pt[2];
            pt[1] = lppt[i + 1];
            pt[2].x = (lppt[i + 2].x + lppt[i + 1].x) / 2;
            pt[2].y = (lppt[i + 2].y + lppt[i + 1].y) / 2;
            add_points( pPath, pt, 3, PT_BEZIERTO );
            n--;
            i++;
        }

        pt[0] = pt[2];
        pt[1] = lppt[i + 1];
        pt[2] = lppt[i + 2];
        add_points( pPath, pt, 3, PT_BEZIERTO );
    }
}

static
BOOL
FASTCALL
PATH_add_outline(
    PDC dc,
    PPATH pPath,
    INT x,
    INT y,
    TTPOLYGONHEADER *header,
    DWORD size)
{
    TTPOLYGONHEADER *start;
    POINT pt;
    BOOL bResult = FALSE;

    start = header;

    while ((char *)header < (char *)start + size)
    {
        TTPOLYCURVE *curve;

        if (header->dwType != TT_POLYGON_TYPE)
        {
            ERR("Unknown header type %lu\n", header->dwType);
            goto cleanup;
        }

        pt.x = x + int_from_fixed(header->pfxStart.x);
        pt.y = y - int_from_fixed(header->pfxStart.y);
        PATH_AddEntry(pPath, &pt, PT_MOVETO);

        curve = (TTPOLYCURVE *)(header + 1);

        while ((char *)curve < (char *)header + header->cb)
        {
            TRACE("curve->wType %d\n", curve->wType);

            switch(curve->wType)
            {
                case TT_PRIM_LINE:
                {
                    WORD i;

                    for (i = 0; i < curve->cpfx; i++)
                    {
                        pt.x = x + int_from_fixed(curve->apfx[i].x);
                        pt.y = y - int_from_fixed(curve->apfx[i].y);
                        PATH_AddEntry(pPath, &pt, PT_LINETO);
                    }
                    break;
                }

                case TT_PRIM_QSPLINE:
                case TT_PRIM_CSPLINE:
                {
                    WORD i;
                    POINTFX ptfx;
                    POINT *pts = ExAllocatePoolWithTag(PagedPool, (curve->cpfx + 1) * sizeof(POINT), TAG_PATH);

                    if (!pts) goto cleanup;

                    ptfx = *(POINTFX *)((char *)curve - sizeof(POINTFX));

                    pts[0].x = x + int_from_fixed(ptfx.x);
                    pts[0].y = y - int_from_fixed(ptfx.y);

                    for (i = 0; i < curve->cpfx; i++)
                    {
                        pts[i + 1].x = x + int_from_fixed(curve->apfx[i].x);
                        pts[i + 1].y = y - int_from_fixed(curve->apfx[i].y);
                    }

                    PATH_BezierTo(pPath, pts, curve->cpfx + 1);

                    ExFreePoolWithTag(pts, TAG_PATH);
                    break;
                }

                default:
                    ERR("Unknown curve type %04x\n", curve->wType);
                    goto cleanup;
            }

            curve = (TTPOLYCURVE *)&curve->apfx[curve->cpfx];
        }
        header = (TTPOLYGONHEADER *)((char *)header + header->cb);
    }

    bResult = TRUE;

cleanup:
    IntGdiCloseFigure(pPath);
    return bResult;
}

/**********************************************************************
 *      PATH_ExtTextOut
 */
BOOL
FASTCALL
PATH_ExtTextOut(
    PDC dc,
    INT x,
    INT y,
    UINT flags,
    const RECTL *lprc,
    LPCWSTR str,
    UINT count,
    const INT *dx)
{
    PPATH pPath;
    unsigned int idx, ggo_flags = GGO_NATIVE;
    POINT offset = {0, 0};

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath)
    {
        return FALSE;
    }

    if (pPath->state != PATH_Open)
    {
        ERR("PATH_ExtTextOut not open\n");
        return FALSE;
    }

    if (!count) return TRUE;
    if (flags & ETO_GLYPH_INDEX) ggo_flags |= GGO_GLYPH_INDEX;

    for (idx = 0; idx < count; idx++)
    {
        MAT2 identity = { {0, 1}, {0, 0}, {0, 0}, {0, 1} };
        GLYPHMETRICS gm;
        DWORD dwSize;
        void *outline;

        dwSize = ftGdiGetGlyphOutline(dc,
                                      str[idx],
                                      ggo_flags,
                                      &gm,
                                      0,
                                      NULL,
                                      &identity,
                                      TRUE);
        if (dwSize == GDI_ERROR)
        {
           // With default DC font,,, bitmap font?
           // ExtTextOut on a path with bitmap font selected shouldn't fail.
           // This just leads to empty path generated.
           // Ref : test_emf_ExtTextOut_on_path
           continue;
        }

        /* Add outline only if char is printable */
        if (dwSize)
        {
            outline = ExAllocatePoolWithTag(PagedPool, dwSize, TAG_PATH);
            if (!outline)
            {
               PATH_UnlockPath(pPath);
               return FALSE;
            }

            ftGdiGetGlyphOutline(dc,
                                 str[idx],
                                 ggo_flags,
                                 &gm,
                                 dwSize,
                                 outline,
                                 &identity,
                                 TRUE);

            PATH_add_outline(dc, pPath, x + offset.x, y + offset.y, outline, dwSize);

            ExFreePoolWithTag(outline, TAG_PATH);
        }

        if (dx)
        {
            if (flags & ETO_PDY)
            {
                offset.x += dx[idx * 2];
                offset.y += dx[idx * 2 + 1];
            }
            else
                offset.x += dx[idx];
        }
        else
        {
            offset.x += gm.gmCellIncX;
            offset.y += gm.gmCellIncY;
        }
    }
    PATH_UnlockPath(pPath);
    return TRUE;
}


/***********************************************************************
 * Exported functions
 */

BOOL
APIENTRY
NtGdiAbortPath(HDC hDC)
{
    PDC dc = DC_LockDc(hDC);
    if (!dc)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (!dc->dclevel.hPath)
    {
       DC_UnlockDc(dc);
       return TRUE;
    }

    if (!PATH_Delete(dc->dclevel.hPath))
    {
       DC_UnlockDc(dc);
       return FALSE;
    }

    dc->dclevel.hPath = 0;
    dc->dclevel.flPath &= ~DCPATH_ACTIVE;

    DC_UnlockDc(dc);
    return TRUE;
}

BOOL
APIENTRY
NtGdiBeginPath(HDC  hDC)
{
    PPATH pPath;
    PDC dc;

    dc = DC_LockDc(hDC);
    if (!dc)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    /* If path is already open, do nothing. Check if not Save DC state */
    if ((dc->dclevel.flPath & DCPATH_ACTIVE) && !(dc->dclevel.flPath & DCPATH_SAVE))
    {
        DC_UnlockDc(dc);
        return TRUE;
    }

    if (dc->dclevel.hPath)
    {
        TRACE("BeginPath 1 0x%p\n", dc->dclevel.hPath);
        if (!(dc->dclevel.flPath & DCPATH_SAVE))
        {
            // Remove previous handle.
            if (!PATH_Delete(dc->dclevel.hPath))
            {
                DC_UnlockDc(dc);
                return FALSE;
            }
        }
        else
        {
            // Clear flags and Handle.
            dc->dclevel.flPath &= ~(DCPATH_SAVE | DCPATH_ACTIVE);
            dc->dclevel.hPath = NULL;
        }
    }
    pPath = PATH_CreatePath(NUM_ENTRIES_INITIAL);
    if (!pPath)
    {
        /* No memory: no path (the previous one, if any, is gone) */
        dc->dclevel.hPath = NULL;
        dc->dclevel.flPath &= ~DCPATH_ACTIVE;
        DC_UnlockDc(dc);
        return FALSE;
    }
    dc->dclevel.flPath |= DCPATH_ACTIVE; // Set active ASAP!
    dc->dclevel.hPath = pPath->BaseObject.hHmgr;
    IntGetCurrentPositionEx(dc, &pPath->pos);
    IntLPtoDP( dc, &pPath->pos, 1 );
    TRACE("BP : Current pos X %d Y %d\n",pPath->pos.x, pPath->pos.y);
    PATH_UnlockPath(pPath);
    DC_UnlockDc(dc);

    if (!pPath)
    {
        return FALSE;
    }
    return TRUE;
}

BOOL
APIENTRY
NtGdiCloseFigure(HDC hDC)
{
    BOOL Ret = FALSE; // Default to failure
    PDC pDc;
    PPATH pPath;

    TRACE("Enter %s\n", __FUNCTION__);

    pDc = DC_LockDc(hDC);
    if (!pDc)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    pPath = PATH_LockPath(pDc->dclevel.hPath);
    if (!pPath)
    {
        DC_UnlockDc(pDc);
        return FALSE;
    }

    if (pPath->state == PATH_Open)
    {
        IntGdiCloseFigure(pPath);
        Ret = TRUE;
    }
    else
    {
        EngSetLastError(ERROR_CAN_NOT_COMPLETE);
    }

    PATH_UnlockPath(pPath);
    DC_UnlockDc(pDc);
    return Ret;
}

BOOL
APIENTRY
NtGdiEndPath(HDC  hDC)
{
    BOOL ret = TRUE;
    PPATH pPath;
    PDC dc;

    dc = DC_LockDc(hDC);
    if (!dc)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath)
    {
        DC_UnlockDc(dc);
        return FALSE;
    }

    /* Check that path is currently being constructed */
    if ((pPath->state != PATH_Open) || !(dc->dclevel.flPath & DCPATH_ACTIVE))
    {
        TRACE("EndPath ERROR! 0x%p\n", dc->dclevel.hPath);
        EngSetLastError(ERROR_CAN_NOT_COMPLETE);
        ret = FALSE;
    }
    /* Set flag to indicate that path is finished */
    else
    {
        TRACE("EndPath 0x%p\n", dc->dclevel.hPath);
        pPath->state = PATH_Closed;
        dc->dclevel.flPath &= ~DCPATH_ACTIVE;
    }

    PATH_UnlockPath(pPath);
    DC_UnlockDc(dc);
    return ret;
}

BOOL
APIENTRY
NtGdiFillPath(HDC  hDC)
{
    BOOL ret = FALSE;
    PPATH pPath, pNewPath;
    PDC_ATTR pdcattr;
    PDC dc;

    dc = DC_LockDc(hDC);
    if (!dc)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath)
    {
        DC_UnlockDc(dc);
        return FALSE;
    }

    /* The region of the path is what is drawn: its fill counts it */
    DC_vPrepareDCsForBlitEx(dc, NULL, NULL, NULL, DCPREP_ACCUM_DEST);

    pdcattr = dc->pdcattr;

    if (pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
        DC_vUpdateLineBrush(dc);

    if (pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
        DC_vUpdateFillBrush(dc);

    pNewPath = PATH_FlattenPath(pPath);
    if (!pNewPath)
    {
        /* No memory: nothing drawn, the path stays */
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        PATH_UnlockPath(pPath);
        DC_vFinishBlit(dc, NULL);
        DC_UnlockDc(dc);
        return FALSE;
    }

    if (pNewPath->state != PATH_Closed)
    {
        EngSetLastError(ERROR_CAN_NOT_COMPLETE);
    }
    else if (pNewPath->numEntriesUsed)
    {
       ret = PATH_FillPath(dc, pNewPath);
    }
    else ret = TRUE;

    PATH_UnlockPath(pNewPath);
    PATH_Delete(pNewPath->BaseObject.hHmgr);

    PATH_UnlockPath(pPath);
    PATH_Delete(pPath->BaseObject.hHmgr);
    dc->dclevel.hPath = 0;
    dc->dclevel.flPath &= ~DCPATH_ACTIVE;

    DC_vFinishBlit(dc, NULL);
    DC_UnlockDc(dc);
    return ret;
}

BOOL
APIENTRY
NtGdiFlattenPath(HDC hDC)
{
    BOOL Ret = FALSE;
    DC *pDc;
    PPATH pPath, pNewPath = NULL;

    TRACE("Enter %s\n", __FUNCTION__);

    pDc = DC_LockDc(hDC);
    if (!pDc)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    pPath = PATH_LockPath(pDc->dclevel.hPath);
    if (!pPath)
    {
        EngSetLastError( ERROR_CAN_NOT_COMPLETE );
        DC_UnlockDc(pDc);
        return FALSE;
    }

    if (pPath->state == PATH_Closed)
    {
        pNewPath = PATH_FlattenPath(pPath);
    }

    PATH_UnlockPath(pPath);

    if (pNewPath)
    {
       PATH_Delete(pDc->dclevel.hPath);
       pDc->dclevel.hPath = pNewPath->BaseObject.hHmgr;
       PATH_UnlockPath(pNewPath);
       Ret = TRUE;
    }

    DC_UnlockDc(pDc);
    return Ret;
}

_Success_(return != FALSE)
BOOL
APIENTRY
NtGdiGetMiterLimit(
    _In_ HDC hdc,
    _Out_ PDWORD pdwOut)
{
    DC *pDc;
    BOOL bResult = TRUE;

    if (!(pDc = DC_LockDc(hdc)))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    _SEH2_TRY
    {
        ProbeForWrite(pdwOut, sizeof(DWORD), 1);
        *pdwOut = DC_ulGetMiterLimit(pDc);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        bResult = FALSE;
    }
    _SEH2_END;

    DC_UnlockDc(pDc);
    return bResult;

}

INT
APIENTRY
NtGdiGetPath(
    HDC hDC,
    LPPOINT Points,
    LPBYTE Types,
    INT nSize)
{
    INT ret = -1;
    PPATH pPath;
    DC *dc;
    ULONG cjPoints;

    /* A negative count, or one whose byte size does not fit in a ULONG, would make the probe below
       check fewer bytes than are written */
    if (nSize < 0 ||
        !NT_SUCCESS(RtlULongMult((ULONG)nSize, sizeof(*Points), &cjPoints)))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return -1;
    }

    _SEH2_TRY
    {
        ProbeForWrite(Points, cjPoints, sizeof(ULONG));
        ProbeForWrite(Types, nSize, 1);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(return -1);
    }
    _SEH2_END

    dc = DC_LockDc(hDC);
    TRACE("NtGdiGetPath start\n");
    if (!dc)
    {
        ERR("Can't lock dc!\n");
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return -1;
    }

    pPath = PATH_LockPath(dc->dclevel.hPath);
    if (!pPath)
    {
        DC_UnlockDc(dc);
        return -1;
    }

    if (pPath->state != PATH_Closed)
    {
        EngSetLastError(ERROR_CAN_NOT_COMPLETE);
        goto done;
    }

    if (nSize == 0)
    {
        ret = pPath->numEntriesUsed;
    }
    else if (nSize < pPath->numEntriesUsed)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto done;
    }
    else
    {
        _SEH2_TRY
        {
            memcpy(Points, pPath->pPoints, sizeof(POINT)*pPath->numEntriesUsed);
            memcpy(Types, pPath->pFlags, sizeof(BYTE)*pPath->numEntriesUsed);

            /* Convert the points to logical coordinates */
            if (!GdiPathDPtoLP(dc, Points, pPath->numEntriesUsed))
            {
                EngSetLastError(ERROR_ARITHMETIC_OVERFLOW);
                _SEH2_LEAVE;
            }

            ret = pPath->numEntriesUsed;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastNtError(_SEH2_GetExceptionCode());
        }
        _SEH2_END
    }

done:
    TRACE("NtGdiGetPath exit %d\n",ret);
    PATH_UnlockPath(pPath);
    DC_UnlockDc(dc);
    return ret;
}

HRGN
APIENTRY
NtGdiPathToRegion(HDC  hDC)
{
    PPATH pPath, pNewPath;
    HRGN  hrgnRval = 0;
    int Ret;
    PREGION Rgn;
    DC *pDc;

    TRACE("Enter %s\n", __FUNCTION__);

    pDc = DC_LockDc(hDC);
    if (!pDc)
    {
        ERR("Failed to lock DC %p\n", hDC);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    pPath = PATH_LockPath(pDc->dclevel.hPath);
    if (!pPath)
    {
        ERR("Failed to lock DC path %p\n", pDc->dclevel.hPath);
        DC_UnlockDc(pDc);
        return NULL;
    }

    if (pPath->state != PATH_Closed)
    {
        // FIXME: Check that setlasterror is being called correctly
        ERR("Path is not closed!\n");
        EngSetLastError(ERROR_CAN_NOT_COMPLETE);
    }
    else
    {
        /* Create the region and fill it with the path strokes */
        Rgn = REGION_AllocUserRgnWithHandle(1);
        if (!Rgn)
        {
            ERR("Failed to allocate a region\n");
            PATH_UnlockPath(pPath);
            DC_UnlockDc(pDc);
            return NULL;
        }
        hrgnRval = Rgn->BaseObject.hHmgr;

        pNewPath = PATH_FlattenPath(pPath);
        if (pNewPath == NULL)
        {
            ERR("Failed to flatten path %p\n", pDc->dclevel.hPath);
            REGION_Delete(Rgn);
            PATH_UnlockPath(pPath);
            DC_UnlockDc(pDc);
            return NULL;
        }

        Ret = PATH_PathToRegion(pNewPath, IntGetFillMode(pDc), Rgn);

        PATH_UnlockPath(pNewPath);
        PATH_Delete(pNewPath->BaseObject.hHmgr);

        if (!Ret)
        {
            ERR("PATH_PathToRegion failed\n");
            REGION_Delete(Rgn);
            hrgnRval = NULL;
        }
        else
            REGION_UnlockRgn(Rgn);
    }

    PATH_UnlockPath(pPath);
    PATH_Delete(pDc->dclevel.hPath);
    pDc->dclevel.hPath = NULL;
    pDc->dclevel.flPath &= ~DCPATH_ACTIVE;

    DC_UnlockDc(pDc);
    return hrgnRval;
}

BOOL
APIENTRY
NtGdiSetMiterLimit(
    IN HDC hdc,
    IN DWORD dwNew,
    IN OUT OPTIONAL PDWORD pdwOut)
{
    DC *pDc;
    ULONG dwOld;
    BOOL bResult = TRUE;

    if (!(pDc = DC_LockDc(hdc)))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* A limit below 1.0 is refused and nothing changes; not-a-number is accepted. dwNew holds the bits of a FLOAT:
       as signed integers, the bits of all negative numbers and of all positive ones below 1.0 are below those of 1.0 */
    if ((LONG)dwNew < 0x3F800000 && (dwNew & 0x7FFFFFFF) <= 0x7F800000)
    {
        DC_UnlockDc(pDc);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    dwOld = DC_ulGetMiterLimit(pDc);
    DC_vSetMiterLimit(pDc, dwNew);

    if (pdwOut)
    {
        _SEH2_TRY
        {
            ProbeForWrite(pdwOut, sizeof(DWORD), 1);
            *pdwOut = dwOld;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastNtError(_SEH2_GetExceptionCode());
            bResult = FALSE;
        }
        _SEH2_END;
    }

    DC_UnlockDc(pDc);
    return bResult;
}

BOOL
APIENTRY
NtGdiStrokeAndFillPath(HDC hDC)
{
    DC *pDc;
    PDC_ATTR pdcattr;
    PPATH pPath, pNewPath;
    BOOL bRet = FALSE;

    TRACE("Enter %s\n", __FUNCTION__);

    if (!(pDc = DC_LockDc(hDC)))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    pPath = PATH_LockPath(pDc->dclevel.hPath);
    if (!pPath)
    {
        DC_UnlockDc(pDc);
        return FALSE;
    }

    /* The fill and the lines of the path count what they draw */
    DC_vPrepareDCsForBlitEx(pDc, NULL, NULL, NULL, DCPREP_ACCUM_DEST);

    pdcattr = pDc->pdcattr;

    if (pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
        DC_vUpdateFillBrush(pDc);

    if (pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
        DC_vUpdateLineBrush(pDc);

    pNewPath = PATH_FlattenPath(pPath);
    if (!pNewPath)
    {
        /* No memory: nothing drawn, the path stays */
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        PATH_UnlockPath(pPath);
        DC_vFinishBlit(pDc, NULL);
        DC_UnlockDc(pDc);
        return FALSE;
    }

    if (pNewPath->state != PATH_Closed)
    {
        EngSetLastError(ERROR_CAN_NOT_COMPLETE);
    }
    else if (pNewPath->numEntriesUsed)
    {
       bRet = PATH_FillPath(pDc, pNewPath);
       if (bRet) bRet = PATH_StrokePath(pDc, pNewPath);
    }
    else bRet = TRUE;

    PATH_UnlockPath(pNewPath);
    PATH_Delete(pNewPath->BaseObject.hHmgr);

    PATH_UnlockPath(pPath);
    PATH_Delete(pPath->BaseObject.hHmgr);
    pDc->dclevel.hPath = 0;
    pDc->dclevel.flPath &= ~DCPATH_ACTIVE;

    DC_vFinishBlit(pDc, NULL);
    DC_UnlockDc(pDc);
    return bRet;
}

BOOL
APIENTRY
NtGdiStrokePath(HDC hDC)
{
    DC *pDc;
    PDC_ATTR pdcattr;
    PPATH pPath, pNewPath;
    BOOL bRet = FALSE;

    TRACE("Enter %s\n", __FUNCTION__);

    if (!(pDc = DC_LockDc(hDC)))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    pPath = PATH_LockPath(pDc->dclevel.hPath);
    if (!pPath)
    {
        DC_UnlockDc(pDc);
        return FALSE;
    }

    /* The fill and the lines of the path count what they draw */
    DC_vPrepareDCsForBlitEx(pDc, NULL, NULL, NULL, DCPREP_ACCUM_DEST);

    pdcattr = pDc->pdcattr;

    if (pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
        DC_vUpdateLineBrush(pDc);

    pNewPath = PATH_FlattenPath(pPath);
    if (!pNewPath)
    {
        /* No memory: nothing drawn, the path stays */
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        DC_vFinishBlit(pDc, NULL);
        PATH_UnlockPath(pPath);
        DC_UnlockDc(pDc);
        return FALSE;
    }

    if (pNewPath->state != PATH_Closed)
    {
        EngSetLastError(ERROR_CAN_NOT_COMPLETE);
    }
    else bRet = PATH_StrokePath(pDc, pNewPath);

    PATH_UnlockPath(pNewPath);
    PATH_Delete(pNewPath->BaseObject.hHmgr);

    DC_vFinishBlit(pDc, NULL);

    PATH_UnlockPath(pPath);
    PATH_Delete(pPath->BaseObject.hHmgr);
    pDc->dclevel.hPath = 0;
    pDc->dclevel.flPath &= ~DCPATH_ACTIVE;

    DC_UnlockDc(pDc);
    return bRet;
}

BOOL
APIENTRY
NtGdiWidenPath(HDC  hDC)
{
    PPATH pPath;
    BOOL Ret = FALSE;
    PDC pdc = DC_LockDc(hDC);
    TRACE("NtGdiWidenPat Enter\n");
    if (!pdc)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    pPath = PATH_WidenPath(pdc);
    if (pPath)
    {
       TRACE("WindenPath New Path\n");
       PATH_Delete(pdc->dclevel.hPath);
       pdc->dclevel.hPath = pPath->BaseObject.hHmgr;
       Ret = TRUE;
    }
    DC_UnlockDc(pdc);
    TRACE("NtGdiWidenPat Ret %d\n",Ret);
    return Ret;
}

/* EOF */
