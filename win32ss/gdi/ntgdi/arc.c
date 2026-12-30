#include <win32k.h>

#define NDEBUG
#include <debug.h>

/*
 * A couple of macros to fill a single pixel or a line
 */
#define PUTPIXEL(x,y,BrushInst)        \
  ret = ret && IntEngLineTo(&psurf->SurfObj, \
       (CLIPOBJ *)&dc->co,                       \
       &BrushInst.BrushObject,                   \
       x, y, (x)+1, y,                           \
       &RectBounds,                              \
       ROP2_TO_MIX(pdcattr->jROP2));

#define PUTLINE(x1,y1,x2,y2,BrushInst) \
  ret = ret && IntEngLineTo(&psurf->SurfObj, \
       (CLIPOBJ *)&dc->co,                       \
       &BrushInst.BrushObject,                   \
       x1, y1, x2, y2,                           \
       &RectBounds,                              \
       ROP2_TO_MIX(pdcattr->jROP2));

/* A line of a Pie (the two radial lines) or a Chord (the chord). The line rasteriser (EngLineTo) takes only the steps
 * in the clip bounds, from the exact state of the whole line, so the pixels (and the dash pattern) are those of the
 * uncut line wherever the points are. Only a point outside the range of the coordinates (not reachable after the
 * wrap of the box to 28 bits) is still cut to the surface and the clip bounds first. FPU state: the caller's. */
static
BOOL
FASTCALL
IntArcLine(PDC dc,
           SURFACE *psurf,
           PDC_ATTR pdcattr,
           RECTL *pRectBounds,
           LONGLONG x1, LONGLONG y1, LONGLONG x2, LONGLONG y2)
{
    const LONGLONG lim = 0x7FFFFFFFLL;

    if (x1 > lim || x1 < -lim || y1 > lim || y1 < -lim ||
        x2 > lim || x2 < -lim || y2 > lim || y2 < -lim)
    {
        RECTL rc;
        double xmin, xmax, ymin, ymax, t0 = 0.0, t1 = 1.0, dx, dy, p[4], q[4];
        int i;

        /* what IntEngLineTo lets through: the whole surface for a trivial clip, else the bounds of the clip object */
        if (dc->co.iDComplexity == DC_TRIVIAL)
        {
            rc.left = rc.top = 0;
            rc.right = psurf->SurfObj.sizlBitmap.cx;
            rc.bottom = psurf->SurfObj.sizlBitmap.cy;
        }
        else
        {
            rc = dc->co.rclBounds;
        }
        xmin = (double)(rc.left > 0 ? rc.left : 0) - 1.0;
        ymin = (double)(rc.top > 0 ? rc.top : 0) - 1.0;
        xmax = (double)(rc.right < psurf->SurfObj.sizlBitmap.cx ? rc.right : psurf->SurfObj.sizlBitmap.cx);
        ymax = (double)(rc.bottom < psurf->SurfObj.sizlBitmap.cy ? rc.bottom : psurf->SurfObj.sizlBitmap.cy);
        dx = (double)x2 - (double)x1;
        dy = (double)y2 - (double)y1;
        p[0] = -dx; q[0] = (double)x1 - xmin;
        p[1] = dx;  q[1] = xmax - (double)x1;
        p[2] = -dy; q[2] = (double)y1 - ymin;
        p[3] = dy;  q[3] = ymax - (double)y1;

        for (i = 0; i < 4; i++)
        {
            if (p[i] == 0.0)
            {
                if (q[i] < 0.0)
                    return TRUE; /* parallel to the edge and outside: nothing of it on the surface */
            }
            else
            {
                double r = q[i] / p[i];

                if (p[i] < 0.0)
                {
                    if (r > t1)
                        return TRUE;
                    if (r > t0)
                        t0 = r;
                }
                else
                {
                    if (r < t0)
                        return TRUE;
                    if (r < t1)
                        t1 = r;
                }
            }
        }

        if (t0 > 0.0)
        {
            x1 = (LONGLONG)floor((double)x1 + t0 * dx + 0.5);
            y1 = (LONGLONG)floor((double)y1 + t0 * dy + 0.5);
        }
        if (t1 < 1.0)
        {
            x2 = (LONGLONG)floor((double)x2 - (1.0 - t1) * dx + 0.5);
            y2 = (LONGLONG)floor((double)y2 - (1.0 - t1) * dy + 0.5);
        }
    }

    {
        RECTL rcLine;

        RECTL_vSetRect(&rcLine, (LONG)x1, (LONG)y1, (LONG)x2, (LONG)y2);
        DC_vRedirAddInclusive(dc, &rcLine, 0);
    }

    return IntEngLineTo(&psurf->SurfObj,
                        (CLIPOBJ *)&dc->co,
                        &dc->eboLine.BrushObject,
                        (LONG)x1, (LONG)y1, (LONG)x2, (LONG)y2,
                        pRectBounds,
                        ROP2_TO_MIX(pdcattr->jROP2));
}

/* Where the ray from the centre of the box through the radial point (px, py) leaves the ellipse of the box. Windows draws the
   radial lines of a Pie and the line of a Chord to these points on the ellipse, not to the radial points the caller gave
   (which can lie far outside the ellipse, or inside it). The coordinates are truncated downwards (measured: a normal Pie
   differs from Windows in 194 pixels with this, 475 with the lines to the radial points, 323 with the points rounded to the
   nearest). The radial point is kept when it is the centre. FPU state: the caller's. */
static
VOID
FASTCALL
IntArcRayEnd(const RECTL *pBox, LONG CenterX, LONG CenterY, LONG px, LONG py, LONGLONG *pX, LONGLONG *pY)
{
    double a = ((double)pBox->right - (double)pBox->left) / 2.0;
    double b = ((double)pBox->bottom - (double)pBox->top) / 2.0;
    double dx = (double)px - (double)CenterX;
    double dy = (double)py - (double)CenterY;
    double q, k;

    *pX = px;
    *pY = py;
    if (!(a > 0.0) || !(b > 0.0) || (dx == 0.0 && dy == 0.0))
        return;

    q = (dx * dx) / (a * a) + (dy * dy) / (b * b);
    k = 1.0 / sqrt(q);
    *pX = (LONGLONG)floor((double)CenterX + dx * k);
    *pY = (LONGLONG)floor((double)CenterY + dy * k);
}

/* Do the start and the end point of the arc lie on one ray from the centre (not at the centre)? Exact, in integers. */
static BOOL
IntArcOnOneRay(const RECTL *pPts, LONG CenterX, LONG CenterY)
{
    LONGLONG sx = (LONGLONG)pPts->left - CenterX, sy = (LONGLONG)pPts->top - CenterY;
    LONGLONG ex = (LONGLONG)pPts->right - CenterX, ey = (LONGLONG)pPts->bottom - CenterY;

    if ((sx == 0 && sy == 0) || (ex == 0 && ey == 0))
        return FALSE;
    return (sx * ey - sy * ex == 0) && (sx * ex + sy * ey > 0);
}

/* The side of the start point on which the end point lies, seen from the centre of the box, from the points as the caller gave them
   (logical, not rounded to pixels): the sign of the cross product of the start and of the end (both relative to the centre of the
   box) in the logical plane. +1: the end is turned from the start in the direction of the positive y axis after the positive x axis,
   -1: the other way, 0: on one ray (or too far for the exact arithmetic here, or the start is the centre). Only the sign is
   returned, so the scale of the mapping does not matter, only whether it turns the plane over (the caller knows). */
static LONG
IntArcEndSide(LONG Left, LONG Top, LONG Right, LONG Bottom,
              LONG XStart, LONG YStart, LONG XEnd, LONG YEnd)
{
    /* twice the start relative to the centre, so that a centre between two units needs no rounding */
    LONGLONG sx = 2 * (LONGLONG)XStart - ((LONGLONG)Left + Right);
    LONGLONG sy = 2 * (LONGLONG)YStart - ((LONGLONG)Top + Bottom);
    LONGLONG dx = (LONGLONG)XEnd - XStart;
    LONGLONG dy = (LONGLONG)YEnd - YStart;
    LONGLONG cross;

    /* |s| < 2^33; with |d| < 2^29 both products and their difference fit in 64 bits */
    if (dx >= (1LL << 29) || dx <= -(1LL << 29) || dy >= (1LL << 29) || dy <= -(1LL << 29))
        return 0;
    if (sx == 0 && sy == 0)
        return 0;

    cross = sx * dy - sy * dx;
    return (cross > 0) ? 1 : ((cross < 0) ? -1 : 0);
}

/* The pixel of the outline of the ellipse where the ray from the centre through the point (px, py) leaves it, as Windows
   gives it (measured: the current position after ArcTo, and the pixel that a clockwise Arc with a start and an end that are
   the same pixel draws): the ellipse through the centres of the pixels of the box, (Left + Right - 1) / 2 and
   (Top + Bottom - 1) / 2 with the half axes (Right - Left - 1) / 2 and (Bottom - Top - 1) / 2, cut by the ray, and the
   pixel that holds that point (rounded down). Measured for the right and the top end of a 100 x 80 box: (109, 49) and (59, 10).
   *pStepX and *pStepY are the step to the neighbouring pixel of the outline in the direction the outline is walked clockwise
   on the screen. FALSE when the box has no such ellipse or the point is the centre. FPU state: the caller's. */
static BOOL
IntArcRayPixel(const RECTL *pBox, LONG CenterX, LONG CenterY, LONG px, LONG py,
               LONG *pX, LONG *pY, LONG *pStepX, LONG *pStepY)
{
    double a = ((double)pBox->right - (double)pBox->left - 1.0) / 2.0;
    double b = ((double)pBox->bottom - (double)pBox->top - 1.0) / 2.0;
    double dx = (double)px - (double)CenterX;
    double dy = (double)py - (double)CenterY;
    double t, tx, ty, len;

    if (!(a > 0.0) || !(b > 0.0) || (dx == 0.0 && dy == 0.0))
        return FALSE;

    t = atan2(dy * a, dx * b);
    *pX = (LONG)floor(((double)pBox->left + (double)pBox->right - 1.0) / 2.0 + a * cos(t) + 1e-9);
    *pY = (LONG)floor(((double)pBox->top + (double)pBox->bottom - 1.0) / 2.0 + b * sin(t) + 1e-9);

    tx = -a * sin(t);
    ty = b * cos(t);
    len = sqrt(tx * tx + ty * ty);
    *pStepX = (LONG)(tx / len + (tx >= 0.0 ? 0.5 : -0.5));
    *pStepY = (LONG)(ty / len + (ty >= 0.0 ? 0.5 : -0.5));
    return TRUE;
}

/* The current position after ArcTo: the pixel of the end of the arc (see IntArcRayPixel), in logical coordinates. FALSE
   (the caller keeps the end point it was given) for a box that is not a normal one, a point at the centre or a
   coordinate that is not far from the range of the wrap. FPU state: the caller's. */
static BOOL
IntArcToPosition(DC *dc, int Left, int Top, int Right, int Bottom, int XEnd, int YEnd, LONG *pX, LONG *pY)
{
    POINTL pts[3];
    RECTL box;
    LONG sx, sy;
    POINTL pt;
    INT i;

    pts[0].x = Left;  pts[0].y = Top;
    pts[1].x = Right; pts[1].y = Bottom;
    pts[2].x = XEnd;  pts[2].y = YEnd;
    if (!IntLPtoDP(dc, pts, 3))
        return FALSE;
    for (i = 0; i < 3; i++)
    {
        if (pts[i].x > (1 << 26) || pts[i].x < -(1 << 26) || pts[i].y > (1 << 26) || pts[i].y < -(1 << 26))
            return FALSE;
    }
    box.left = min(pts[0].x, pts[1].x);
    box.right = max(pts[0].x, pts[1].x);
    box.top = min(pts[0].y, pts[1].y);
    box.bottom = max(pts[0].y, pts[1].y);
    if (!IntArcRayPixel(&box, (box.right + box.left) / 2, (box.bottom + box.top) / 2, pts[2].x, pts[2].y,
                        &pt.x, &pt.y, &sx, &sy))
        return FALSE;
    /* With an odd width the middle of the ellipse is a whole column; an end on that column is at the one before it
       (measured, the same for the rows of an odd height). For the compatible graphics mode, a box given by its left
       top and right bottom corners and a mapping that only shifts. */
    if (dc->pdcattr->iGraphicsMode == GM_COMPATIBLE && Left < Right && Top < Bottom &&
        pts[1].x - pts[0].x == Right - Left && pts[1].y - pts[0].y == Bottom - Top &&
        pts[2].x - pts[0].x == XEnd - Left && pts[2].y - pts[0].y == YEnd - Top)
    {
        if (2 * pts[2].x == box.left + box.right - 1)
            pt.x = pts[2].x - 1;
        if (2 * pts[2].y == box.top + box.bottom - 1)
            pt.y = pts[2].y - 1;
    }
    if (!IntDPtoLP(dc, &pt, 1))
        return FALSE;
    *pX = pt.x;
    *pY = pt.y;
    return TRUE;
}

static
BOOL
FASTCALL
IntArc( DC *dc,
        int  Left,
        int  Top,
        int  Right,
        int  Bottom,
        int  XRadialStart,
        int  YRadialStart,
        int  XRadialEnd,
        int  YRadialEnd,
        ARCTYPE arctype)
{
    PDC_ATTR pdcattr;
    RECTL RectBounds, RectSEpts;
    PBRUSH pbrPen;
    SURFACE *psurf;
    BOOL ret = TRUE;
    LONG PenWidth, PenOrigWidth, PenWidthY;
    double AngleStart, AngleEnd;
    LONG CenterX, CenterY;
    BOOL bStroke, bRot, bWrapped, bEmptyWrapped, bFullSweep, bDevFlip, bPtsWrapped, bWorldFlipped, bMapFlipped;
    INT bPixelRule = 0; /* 1: the outline but the pixel before the start, 2: the pixel of the start only */

    if (Right < Left)
    {
       INT tmp = Right; Right = Left; Left = tmp;
    }
    if (Bottom < Top)
    {
       INT tmp = Bottom; Bottom = Top; Top = tmp;
    }

    /* Check if the target rect is empty */
    if ((Left == Right) || (Top == Bottom)) return TRUE;

    // FIXME: this needs to be verified
    if ((arctype == GdiTypeChord ) || (arctype == GdiTypePie))
    {
        if (((LONGLONG)Right - Left == 1) || ((LONGLONG)Bottom - Top == 1))
           return TRUE;
    }

    /* A DC without a surface (the DC of a metafile, for one) draws nothing, but the call succeeds */
    if (NULL == dc->dclevel.pSurface)
        return TRUE;

    pdcattr = dc->pdcattr;

    pbrPen = PEN_ShareLockPen(pdcattr->hpen);
    if (!pbrPen)
    {
        DPRINT1("Arc Fail 1\n");
        EngSetLastError(ERROR_INTERNAL_ERROR);
        return FALSE;
    }

    PenOrigWidth = PenWidth = pbrPen->lWidth;
    if (pbrPen->ulPenStyle == PS_NULL) PenWidth = 0;
    PenWidthY = PenWidth;
    /* The width of the pen is in logical units: the mapping mode and the world transform scale it */
    if (PenWidth)
        PATH_GetPenDeviceWidths(dc, pbrPen, &PenWidth, &PenWidthY);

    RectBounds.left   = Left;
    RectBounds.right  = Right;
    RectBounds.top    = Top;
    RectBounds.bottom = Bottom;

    RectSEpts.left   = XRadialStart;
    RectSEpts.top    = YRadialStart;
    RectSEpts.right  = XRadialEnd;
    RectSEpts.bottom = YRadialEnd;

    /* The circle of AngleArc contains its right side, see below */
    if (dc->dclevel.flPath & DCPATH_ANGLEARC)
        IntLPtoDP(dc, (LPPOINT)&RectBounds, 2);
    else
        IntLPtoDPShape(dc, &RectBounds);
    IntLPtoDP(dc, (LPPOINT)&RectSEpts, 2);

    /* Device coordinates beyond +-2^27 wrap around to 28 bits, as on Windows (see IntWrapShapeCoord). The result also
       keeps the ring rasterisers and the rectangles derived from the box inside the int range */
    bWrapped = FALSE;
    bPtsWrapped = FALSE;
    {
        LONG *pc = (LONG *)&RectBounds;
        LONG *ps = (LONG *)&RectSEpts;
        INT i;
        for (i = 0; i < 4; i++)
        {
            LONG w = IntWrapShapeCoord(pc[i]);
            if (w != pc[i]) bWrapped = TRUE;
            pc[i] = w;
            {
                LONG wp = IntWrapShapeCoord(ps[i]);
                if (wp != ps[i]) bPtsWrapped = TRUE;
                ps[i] = wp;
            }
        }
    }

    /* A mapping mode or a world transform that flips an axis turns the box around: the arc is computed on the device
       box (the radial points are device points as well, so the arc runs the same way on the screen) */
    bDevFlip = (RectBounds.left > RectBounds.right) != (RectBounds.top > RectBounds.bottom);
    if (RectBounds.left > RectBounds.right)
    {
        INT tmp = RectBounds.right; RectBounds.right = RectBounds.left; RectBounds.left = tmp;
    }
    if (RectBounds.top > RectBounds.bottom)
    {
        INT tmp = RectBounds.bottom; RectBounds.bottom = RectBounds.top; RectBounds.top = tmp;
    }

    /* The circle of AngleArc covers the pixels from x-r to x+r and from y-r to y+r (measured on Windows: 81 pixels for a radius
       of 40, in both graphics modes and in every mapping): the box is one pixel wider and higher on the device, after the mapping,
       whatever it scales or flips */
    if (dc->dclevel.flPath & DCPATH_ANGLEARC)
    {
        RectBounds.right++;
        RectBounds.bottom++;
    }

    /* A box the wrap left no wider or higher than one pixel draws nothing (oracle: 1 pixel wide boxes of the wrap,
       VERIFY ON ORACLE for such boxes that were not wrapped) */
    bEmptyWrapped = bWrapped && (((LONGLONG)RectBounds.right - RectBounds.left <= 1) ||
                                 ((LONGLONG)RectBounds.bottom - RectBounds.top <= 1));

    /* The pen of a PS_INSIDEFRAME pen lies inside the box, in device pixels */
    if (pbrPen->ulPenStyle == PS_INSIDEFRAME)
    {
       if (2*(LONGLONG)PenWidth > (LONGLONG)RectBounds.right - RectBounds.left) PenWidth = (RectBounds.right - RectBounds.left + 1)/2;
       if (2*(LONGLONG)PenWidthY > (LONGLONG)RectBounds.bottom - RectBounds.top) PenWidthY = (RectBounds.bottom - RectBounds.top + 1)/2;
       RectBounds.left   += PenWidth / 2;
       RectBounds.right  -= (PenWidth - 1) / 2;
       RectBounds.top    += PenWidthY / 2;
       RectBounds.bottom -= (PenWidthY - 1) / 2;
    }

    if (!PenWidth) PenWidth = 1;
    if (!PenWidthY) PenWidthY = 1;

    /* A wide pen is centred on the outline: the outline is a stroked path. So is the outline under a rotation of the world
       transform, which turns the shape (and its fill) as well. The ring rasteriser draws the other pens, with the pen as wide
       as it is on the device */
    bRot = PATH_IsWorldRotated(dc);
    bStroke = bRot || PATH_IsShapeStroked(dc, pbrPen);
    if (bEmptyWrapped && !bStroke)
    {
        PEN_ShareUnlockPen(pbrPen);
        return TRUE;
    }
    if (!bStroke)
        pbrPen->lWidth = PenWidth;

    /* From here the shape is computed in the coordinates of the DC without its origin, so that a window DC and a memory
       DC get the same pixels: the centre and the radial points are rounded (and the engine rasteriser steps) the same
       way for any DC origin. The origin is added where the boxes and lines are written. */

    DPRINT("1: StartX: %d, StartY: %d, EndX: %d, EndY: %d\n",
               RectSEpts.left,RectSEpts.top,RectSEpts.right,RectSEpts.bottom);

    DPRINT("1: Left: %d, Top: %d, Right: %d, Bottom: %d\n",
               RectBounds.left,RectBounds.top,RectBounds.right,RectBounds.bottom);

    CenterX = (RectBounds.right + RectBounds.left) / 2;
    CenterY = (RectBounds.bottom + RectBounds.top) / 2;
    AngleEnd   = atan2((double)RectSEpts.bottom - CenterY, (double)RectSEpts.right - CenterX)*(360.0/(M_PI*2));
    AngleStart = atan2((double)RectSEpts.top - CenterY, (double)RectSEpts.left - CenterX)*(360.0/(M_PI*2));

    /* the world transform is read once: the user mode attributes can change meanwhile */
    bWorldFlipped = PATH_IsWorldFlipped(dc);
    /* The direction of the arc under a transform that turns the orientation round (measured on Windows 10 with a scale of 3, a box of
       60 x 60 and, for the named page mappings and the layouts, the same device points asked for in every mapping):
       - AngleArc, both graphics modes: the arc of the sweep on the logical plane, so the angles are exchanged (a sweep of -90 is a
         quarter, a sweep of -270 is three quarters);
       - Arc, ArcTo, Chord and Pie in GM_ADVANCED: counter-clockwise on the logical plane, the same exchange; two flips (a mapping and a
         world transform) cancel; a right-to-left layout is exchanged here too (in GM_COMPATIBLE the direction of the DC is turned round by
         the layout already);
       - Arc, ArcTo, Chord and Pie in GM_COMPATIBLE: counter-clockwise on the device, nothing is exchanged.
       It is the transform that decides, not the order in which the caller gave the corners of the box. */
    bMapFlipped = PATH_IsArcDirectionTurned(dc);
    if (bMapFlipped)
    {
        double tmp = AngleStart; AngleStart = AngleEnd; AngleEnd = tmp;
    }

    /* Arc() and ArcTo() whose start and end are on one ray from the centre (the same point, or points that lie in one direction)
       draw the outline of the full ellipse, and Windows draws the very pixels that Ellipse() draws for the box (measured for
       a one pixel pen: 252 pixels for a 100 x 80 box, for equal points and for points on a ray, inside and outside of the
       ellipse; ArcTo adds the line from the current position). Chord() with such points and a hollow brush draws the same
       outline (measured: 252 pixels for equal points and for two points on a ray). The fill of such a chord is not measured: it
       keeps the code below, as do Pie() (the position of its radial line is measured for one ray only) and the other pen styles.
       Start and end that are not the same point, but are rounded to one pixel, are decided by the angle of the points as the
       caller gave them, counter-clockwise from the start to the end (measured with a mapping mode of 10 units to the pixel): an
       end turned counter-clockwise from the start is an arc of less than a pixel and draws nothing, an end turned clockwise is
       almost the full sweep (here the full outline, which is one pixel more than Windows draws: the pixel of the start). */
    bFullSweep = FALSE;
    if (!bStroke && (pbrPen->ulPenStyle & PS_STYLE_MASK) == PS_SOLID && PenWidth == 1 && PenWidthY == 1)
    {
        BOOL bSamePoint = RectSEpts.left == RectSEpts.right && RectSEpts.top == RectSEpts.bottom;
        BOOL bOnRay = bSamePoint || IntArcOnOneRay(&RectSEpts, CenterX, CenterY);

        if (arctype == GdiTypeArc || arctype == GdiTypeArcTo)
        {
            bFullSweep = bOnRay;

            if (arctype == GdiTypeArc && bSamePoint && !bWrapped && !bPtsWrapped && !bWorldFlipped &&
                (XRadialStart != XRadialEnd || YRadialStart != YRadialEnd) &&
                (RectBounds.right - RectBounds.left > 1) && (RectBounds.bottom - RectBounds.top > 1))
            {
                /* the points are the same device pixel, the caller's points are not the same */
                LONG side = IntArcEndSide(Left, Top, Right, Bottom, XRadialStart, YRadialStart, XRadialEnd, YRadialEnd);
                BOOL bCw = (dc->dclevel.flPath & DCPATH_CLOCKWISE) != 0;

                if (bDevFlip)
                    side = -side;
                /* in GM_ADVANCED the direction is that of the logical plane (measured with a mapping of 10 units to the pixel that
                   flips y: the arcs that draw nothing in GM_COMPATIBLE are the ones that draw in GM_ADVANCED, and the other way round) */
                if (bMapFlipped && !(dc->dclevel.flPath & DCPATH_ANGLEARC))
                    side = -side;
                /* Counter-clockwise (measured): an end turned counter-clockwise from the start is an arc of less than a pixel
                   and draws nothing, an end turned clockwise is the whole outline but the last pixel of it, the one before
                   the start pixel. Clockwise it is the other way round: the end turned counter-clockwise is the one pixel of
                   the start, the end turned clockwise the whole outline. */
                if (!bCw && side < 0)
                {
                    pbrPen->lWidth = PenOrigWidth;
                    PEN_ShareUnlockPen(pbrPen);
                    return TRUE;
                }
                if (side != 0)
                    bPixelRule = bCw ? (side > 0 ? 2 : 0) : 1;
            }
        }
        else if (arctype == GdiTypeChord && bOnRay)
        {
            /* The fill brush that the caller has synced from the DC attributes (the one that fills), not the handle
               in the user mode attributes, which can change meanwhile */
            PBRUSH pbrFill = dc->dclevel.pbrFill;

            bFullSweep = pbrFill && (pbrFill->flAttrs & BR_IS_NULL) != 0;
        }
    }
    if (bFullSweep &&
        IntCanDrawThinEllipse(RectBounds.right - RectBounds.left, RectBounds.bottom - RectBounds.top))
    {
        RECTL rcDev = RectBounds;

        rcDev.left   += dc->ptlDCOrig.x;
        rcDev.right  += dc->ptlDCOrig.x;
        rcDev.top    += dc->ptlDCOrig.y;
        rcDev.bottom += dc->ptlDCOrig.y;

        LONG ex = 0, ey = 0, stx = 0, sty = 0;
        BOOL bHavePixel = bPixelRule &&
                          IntArcRayPixel(&RectBounds, CenterX, CenterY, RectSEpts.left, RectSEpts.top, &ex, &ey, &stx, &sty);

        /* The caller has prepared the DC for the drawing (and finishes it): the outline is drawn on it as it is */
        if (bHavePixel && bPixelRule == 2)
        {
            /* the one pixel of the start */
            ret = IntDrawThinPixel(dc, ex + dc->ptlDCOrig.x, ey + dc->ptlDCOrig.y, pbrPen);
        }
        else if (bHavePixel)
        {
            /* the outline but the pixel before the start pixel */
            ret = IntDrawThinEllipseSkip(dc, rcDev.left, rcDev.top,
                                         rcDev.right - rcDev.left, rcDev.bottom - rcDev.top, pbrPen,
                                         ex + stx - RectBounds.left, ey + sty - RectBounds.top);
        }
        else
        {
            ret = IntDrawThinEllipse(dc, rcDev.left, rcDev.top,
                                     rcDev.right - rcDev.left, rcDev.bottom - rcDev.top, pbrPen);
        }
        if (ret)
        {
            pbrPen->lWidth = PenOrigWidth;
            PEN_ShareUnlockPen(pbrPen);
            return TRUE;
        }
        /* The pixels could not be collected (nothing was drawn): the arc code below draws it */
        ret = TRUE;
    }

    /* Edge Case: Check if the start segments overlaps(is equal) the end segment */
    if (AngleEnd == AngleStart)
    {
        AngleStart = AngleEnd + 360.0; // Arc(), ArcTo(), Pie() and Chord() are counterclockwise APIs.
    }

    dc->ptlDrawShift = dc->ptlDCOrig;

    if (((arctype == GdiTypePie) || (arctype == GdiTypeChord)) && !bStroke)
    {
        ret = IntFillArc( dc,
              RectBounds.left,
              RectBounds.top,
              abs(RectBounds.right-RectBounds.left), // Width
              abs(RectBounds.bottom-RectBounds.top), // Height
              AngleStart,
              AngleEnd,
              arctype);
    }

    if (ret && !bStroke)
    {
        ret = IntDrawArc( dc,
                  RectBounds.left,
                  RectBounds.top,
                  abs(RectBounds.right-RectBounds.left), // Width
                  abs(RectBounds.bottom-RectBounds.top), // Height
                  AngleStart,
                  AngleEnd,
                  arctype,
                  pbrPen,
                  PenWidthY);
    }

    dc->ptlDrawShift.x = dc->ptlDrawShift.y = 0;

    psurf = dc->dclevel.pSurface;
    if (NULL == psurf)
    {
        DPRINT1("Arc Fail 2\n");
        PEN_ShareUnlockPen(pbrPen);
        EngSetLastError(ERROR_INTERNAL_ERROR);
        return FALSE;
    }

    if (bStroke)
    {
        if (ret)
            ret = PATH_DrawShape(dc, PATH_SHAPE_ARC, Left, Top, Right, Bottom,
                                 XRadialStart, YRadialStart, XRadialEnd, YRadialEnd, arctype, bRot);
    }
    else if (arctype == GdiTypePie)
    {
        LONGLONG sx, sy, ex, ey;

        /* The radial lines end on the ellipse, where the rays through the radial points leave it */
        IntArcRayEnd(&RectBounds, CenterX, CenterY, RectSEpts.left, RectSEpts.top, &sx, &sy);
        IntArcRayEnd(&RectBounds, CenterX, CenterY, RectSEpts.right, RectSEpts.bottom, &ex, &ey);
        ret = ret && IntArcLine(dc, psurf, pdcattr, &RectBounds,
                                (LONGLONG)CenterX + dc->ptlDCOrig.x, (LONGLONG)CenterY + dc->ptlDCOrig.y,
                                sx + dc->ptlDCOrig.x, sy + dc->ptlDCOrig.y);
        ret = ret && IntArcLine(dc, psurf, pdcattr, &RectBounds,
                                ex + dc->ptlDCOrig.x, ey + dc->ptlDCOrig.y,
                                (LONGLONG)CenterX + dc->ptlDCOrig.x, (LONGLONG)CenterY + dc->ptlDCOrig.y);
    }
    if (!bStroke && arctype == GdiTypeChord)
    {
        LONGLONG sx, sy, ex, ey;

        /* The chord joins the points where the rays through the radial points leave the ellipse */
        IntArcRayEnd(&RectBounds, CenterX, CenterY, RectSEpts.left, RectSEpts.top, &sx, &sy);
        IntArcRayEnd(&RectBounds, CenterX, CenterY, RectSEpts.right, RectSEpts.bottom, &ex, &ey);
        ret = ret && IntArcLine(dc, psurf, pdcattr, &RectBounds,
                                ex + dc->ptlDCOrig.x, ey + dc->ptlDCOrig.y,
                                sx + dc->ptlDCOrig.x, sy + dc->ptlDCOrig.y);
    }

    pbrPen->lWidth = PenOrigWidth;
    PEN_ShareUnlockPen(pbrPen);
    DPRINT("IntArc Exit.\n");
    return ret;
}


BOOL FASTCALL
IntGdiArcInternal(
          ARCTYPE arctype,
          DC  *dc,
          int LeftRect,
          int TopRect,
          int RightRect,
          int BottomRect,
          int XStartArc,
          int YStartArc,
          int XEndArc,
          int YEndArc)
{
  BOOL Ret;
  //PDC_ATTR pdcattr;

  DPRINT("StartX: %d, StartY: %d, EndX: %d, EndY: %d\n",
           XStartArc,YStartArc,XEndArc,YEndArc);
  DPRINT("Left: %d, Top: %d, Right: %d, Bottom: %d\n",
           LeftRect,TopRect,RightRect,BottomRect);

  if ((LeftRect == RightRect) || (TopRect == BottomRect)) return TRUE;

  if (PATH_IsPathOpen(dc->dclevel))
  {
     return PATH_Arc( dc,
                LeftRect,
                 TopRect,
               RightRect,
              BottomRect,
               XStartArc,
               YStartArc,
                 XEndArc,
                 YEndArc,
                       0,
                 arctype);
  }

  //pdcattr = dc->pdcattr;

  if (arctype == GdiTypeArcTo)
  {
    /* The line goes to the start point of the arc in both directions (measured, 64 and 32 bit: the clockwise ArcTo of one
       point, of two points on a ray and of an ordinary pair has the line of the counter-clockwise one) */
    IntGdiLineTo(dc, XStartArc, YStartArc);
  }

  Ret = IntArc( dc,
          LeftRect,
           TopRect,
         RightRect,
        BottomRect,
         XStartArc,
         YStartArc,
           XEndArc,
           YEndArc,
           arctype);

  if (arctype == GdiTypeArcTo)
  {
     /* The current position is the pixel of the end of the arc, in both directions (measured for ends on the axes of the
        box; see IntArcRayPixel). The end point as given is kept where there is no such pixel */
     LONG XPos = XEndArc, YPos = YEndArc;

     if (!IntArcToPosition(dc, LeftRect, TopRect, RightRect, BottomRect, XEndArc, YEndArc, &XPos, &YPos))
     {
        XPos = XEndArc;
        YPos = YEndArc;
     }
     IntGdiMoveToEx(dc, XPos, YPos, NULL);
  }
  return Ret;
}

BOOL
FASTCALL
IntGdiAngleArc( PDC pDC,
                  INT x,
                  INT y,
         DWORD dwRadius,
      FLOAT eStartAngle,
      FLOAT eSweepAngle)
{
  INT  x1, y1, x2, y2, arcdir;
  BOOL result;

  /* Calculate the end point */
  x2 = x + (INT)(cos(((eStartAngle+eSweepAngle)/360)*(M_PI*2)) * dwRadius);
  y2 = y - (INT)(sin(((eStartAngle+eSweepAngle)/360)*(M_PI*2)) * dwRadius);

  x1 = x + (INT)(cos((eStartAngle/360)*(M_PI*2)) * dwRadius);
  y1 = y - (INT)(sin((eStartAngle/360)*(M_PI*2)) * dwRadius);

  /* A sweep of 0 is only the line to the start point (measured: the line from the current position, 80 pixels for a line of
     80 columns; the arc of equal start and end that ArcTo would draw as a whole ellipse is not drawn). So is a radius of 0
     (measured, any sweep, both graphics modes: the line from the current position to the centre, 40 pixels for 40 columns, and the
     position is the centre afterwards; in a path the move to the current position and the line, and Windows adds the points
     of degenerate Beziers that this does not) */
  if ((eSweepAngle == 0 && !PATH_IsPathOpen(pDC->dclevel)) || dwRadius == 0)
  {
     result = IntGdiLineTo(pDC, x1, y1);
     if (result)
        IntGdiMoveToEx(pDC, x2, y2, NULL);
     return result;
  }

  arcdir = pDC->dclevel.flPath & DCPATH_CLOCKWISE;
  if (eSweepAngle >= 0)
     pDC->dclevel.flPath &= ~DCPATH_CLOCKWISE;
  else
     pDC->dclevel.flPath |= DCPATH_CLOCKWISE;

  /* The circle covers the pixels from x-r to x+r and from y-r to y+r, 2r+1 across (measured on Windows: 81 pixels for a
     radius of 40). The box is that of the logical points; the drawing adds the last pixel on the device, after the mapping
     (DCPATH_ANGLEARC) */
  pDC->dclevel.flPath |= DCPATH_ANGLEARC;
  result = IntGdiArcInternal( GdiTypeArcTo,
                                       pDC,
                                x-dwRadius,
                                y-dwRadius,
                                x+dwRadius,
                                y+dwRadius,
                                        x1,
                                        y1,
                                        x2,
                                        y2 );

  pDC->dclevel.flPath &= ~DCPATH_ANGLEARC;
  pDC->dclevel.flPath = (pDC->dclevel.flPath & ~DCPATH_CLOCKWISE) | (arcdir & DCPATH_CLOCKWISE);

  if (result)
  {
     IntGdiMoveToEx(pDC, x2, y2, NULL);
  }
  return result;
}

/* FUNCTIONS *****************************************************************/

BOOL
APIENTRY
NtGdiAngleArc(
    IN HDC hDC,
    IN INT x,
    IN INT y,
    IN DWORD dwRadius,
    IN DWORD dwStartAngle,
    IN DWORD dwSweepAngle)
{
  DC *pDC;
  BOOL Ret = FALSE;
  gxf_long worker, worker1;
  KFLOATING_SAVE FloatSave;
  NTSTATUS status;

  pDC = DC_LockDc (hDC);
  if(!pDC)
  {
    EngSetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  status = KeSaveFloatingPointState(&FloatSave);
  if (!NT_SUCCESS(status))
  {
      DC_UnlockDc( pDC );
      return FALSE;
  }

  worker.l  = dwStartAngle;
  worker1.l = dwSweepAngle;
  /* The line and the arc add what they write */
  DC_vPrepareDCsForBlitEx(pDC, NULL, NULL, NULL, DCPREP_ACCUM_DEST);
  if (pDC->pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
    DC_vUpdateFillBrush(pDC);
  if (pDC->pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
    DC_vUpdateLineBrush(pDC);
  Ret = IntGdiAngleArc( pDC, x, y, dwRadius, worker.f, worker1.f);
  DC_vFinishBlit(pDC, NULL);
  DC_UnlockDc( pDC );

  KeRestoreFloatingPointState(&FloatSave);

  return Ret;
}

BOOL
APIENTRY
NtGdiArcInternal(
        ARCTYPE arctype,
        HDC  hDC,
        int  LeftRect,
        int  TopRect,
        int  RightRect,
        int  BottomRect,
        int  XStartArc,
        int  YStartArc,
        int  XEndArc,
        int  YEndArc)
{
  DC *dc;
  BOOL Ret;
  KFLOATING_SAVE FloatSave;
  NTSTATUS status;

  dc = DC_LockDc (hDC);
  if(!dc)
  {
    EngSetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }
  if (arctype > GdiTypePie)
  {
    DC_UnlockDc(dc);
    EngSetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  /* Before the prepare: a failure here leaves nothing to finish */
  status = KeSaveFloatingPointState(&FloatSave);
  if (!NT_SUCCESS(status))
  {
      DC_UnlockDc( dc );
      return FALSE;
  }

  /* The spans and lines of the shape add what they write */
  DC_vPrepareDCsForBlitEx(dc, NULL, NULL, NULL, DCPREP_ACCUM_DEST);

  if (dc->pdcattr->ulDirty_ & (DIRTY_FILL | DC_BRUSH_DIRTY))
    DC_vUpdateFillBrush(dc);

  if (dc->pdcattr->ulDirty_ & (DIRTY_LINE | DC_PEN_DIRTY))
    DC_vUpdateLineBrush(dc);

  Ret = IntGdiArcInternal(
                  arctype,
                  dc,
                  LeftRect,
                  TopRect,
                  RightRect,
                  BottomRect,
                  XStartArc,
                  YStartArc,
                  XEndArc,
                  YEndArc);

  KeRestoreFloatingPointState(&FloatSave);
  DC_vFinishBlit(dc, NULL);
  DC_UnlockDc( dc );
  return Ret;
}

