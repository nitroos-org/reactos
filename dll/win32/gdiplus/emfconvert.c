/*
 * Conversion of the GDI records of a metafile into EMF+ records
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
 */

#include <stdarg.h>
#include <math.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"

#include "objbase.h"

#include "gdiplus.h"
#include "gdiplus_private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(gdiplus);

/*
 * The records are read into the state of a device context and drawn again on the graphics of a new metafile.
 * The records come from a file, so nothing in them is trusted. Text, gradients and raster operations end the
 * conversion with Aborted and a reason, a damaged record and any other that has no counterpart here with
 * NotImplemented: the caller still has the metafile it started with.
 */

enum convert_refusal
{
    ConvertRefusedNothing = 0,
    ConvertRefusedRasterOperation = 1,
    ConvertRefusedText = 2,
    ConvertRefusedGradient = 4
};

enum convert_object_type
{
    ConvertObjectNone,
    ConvertObjectPen,
    ConvertObjectBrush,
    ConvertObjectOther      /* a font */
};

struct convert_object
{
    enum convert_object_type type;
    BOOL supported;         /* FALSE: drawing with this object ends the conversion */
    UINT style;             /* PS_ or BS_ */
    COLORREF color;
    INT width;
    BOOL extended;          /* made by ExtCreatePen */
};

struct convert_state
{
    struct convert_state *next;
    GraphicsState saved;
    INT map_mode, fill_mode;
    POINT window_org, viewport_org, position;
    SIZE window_ext, viewport_ext;
    XFORM world;
    struct convert_object pen, brush;
    BOOL clipped, clip_reset;
};

struct convert_context
{
    GpGraphics *graphics;
    GpStatus status;
    enum convert_refusal refusal;
    struct convert_state state;
    struct convert_object *objects;
    UINT object_count;
    GpPath *path;
    BOOL in_path;
    DWORD size_left;        /* of the records that were not read yet */
    REAL scale_x, scale_y;  /* from the pixels of the source to the pixels of the result */
    GpMatrix transform;     /* the last one that was recorded */
};

/* The palettes are not known here, so a color that is an index into one cannot be converted.
   FIXME: What a PALETTERGB color is converted to is not known */
static BOOL is_color_supported(COLORREF color)
{
    return !HIBYTE(HIWORD(color));
}

static ARGB convert_color(COLORREF color)
{
    return 0xff000000 | GetRValue(color) << 16 | GetGValue(color) << 8 | GetBValue(color);
}

static BOOL convert_stock_object(DWORD index, struct convert_object *object)
{
    memset(object, 0, sizeof(*object));
    object->supported = TRUE;

    switch (index)
    {
    case GRAY_BRUSH:   object->color = RGB(128, 128, 128); break;
    case NULL_BRUSH:   object->style = BS_NULL; break;

    /* FIXME: What these are converted to is not known */
    case WHITE_BRUSH:
    case LTGRAY_BRUSH:
    case DKGRAY_BRUSH:
    case BLACK_BRUSH:
        object->supported = FALSE;
        break;

    case WHITE_PEN:
        /* FIXME: What it is converted to is not known */
        object->type = ConvertObjectPen;
        object->supported = FALSE;
        return TRUE;
    case BLACK_PEN:
        object->type = ConvertObjectPen;
        return TRUE;
    case NULL_PEN:
        object->type = ConvertObjectPen;
        object->style = PS_NULL;
        return TRUE;

    case OEM_FIXED_FONT:
    case ANSI_FIXED_FONT:
    case ANSI_VAR_FONT:
    case SYSTEM_FONT:
    case DEVICE_DEFAULT_FONT:
    case SYSTEM_FIXED_FONT:
    case DEFAULT_GUI_FONT:
        object->type = ConvertObjectOther;
        return TRUE;

    default:
        return FALSE;
    }

    object->type = ConvertObjectBrush;
    return TRUE;
}

static struct convert_object *convert_new_object(struct convert_context *ctx, DWORD handle)
{
    if (!handle || handle >= ctx->object_count)
    {
        ctx->status = GenericError;
        return NULL;
    }

    memset(&ctx->objects[handle], 0, sizeof(ctx->objects[handle]));
    ctx->objects[handle].type = ConvertObjectOther;
    return &ctx->objects[handle];
}

static GpStatus convert_select_object(struct convert_context *ctx, DWORD handle)
{
    struct convert_object object;

    if (handle & ENHMETA_STOCK_OBJECT)
    {
        if (!convert_stock_object(handle & ~ENHMETA_STOCK_OBJECT, &object))
            return GenericError;
    }
    else if (handle && handle < ctx->object_count && ctx->objects[handle].type != ConvertObjectNone)
        object = ctx->objects[handle];
    else
        return GenericError;

    if (object.type == ConvertObjectPen)
        ctx->state.pen = object;
    else if (object.type == ConvertObjectBrush)
        ctx->state.brush = object;
    return Ok;
}

/* The matrix from logical units to pixels of the result */
static GpStatus convert_update_transform(struct convert_context *ctx)
{
    const struct convert_state *state = &ctx->state;
    REAL x_scale = 1.0, y_scale = 1.0, x_offset, y_offset;
    GpMatrix matrix;

    switch (state->map_mode)
    {
    case MM_TEXT:
        break;

    /* The extents are taken as they are in both modes, the axes are not made equal */
    case MM_ISOTROPIC:
    case MM_ANISOTROPIC:
        x_scale = (REAL)state->viewport_ext.cx / state->window_ext.cx;
        y_scale = (REAL)state->viewport_ext.cy / state->window_ext.cy;
        break;

    default:
        return NotImplemented;
    }

    x_offset = state->viewport_org.x - x_scale * state->window_org.x;
    y_offset = state->viewport_org.y - y_scale * state->window_org.y;

    matrix.matrix[0] = ctx->scale_x * x_scale * state->world.eM11;
    matrix.matrix[1] = ctx->scale_y * y_scale * state->world.eM12;
    matrix.matrix[2] = ctx->scale_x * x_scale * state->world.eM21;
    matrix.matrix[3] = ctx->scale_y * y_scale * state->world.eM22;
    matrix.matrix[4] = ctx->scale_x * (x_scale * state->world.eDx + x_offset);
    matrix.matrix[5] = ctx->scale_y * (y_scale * state->world.eDy + y_offset);

    if (!memcmp(&matrix, &ctx->transform, sizeof(matrix)))
        return Ok;

    ctx->transform = matrix;
    return GdipSetWorldTransform(ctx->graphics, &matrix);
}

static GpStatus convert_create_brush(const struct convert_context *ctx, GpBrush **brush)
{
    const struct convert_object *object = &ctx->state.brush;

    *brush = NULL;

    if (object->style == BS_NULL)
        return Ok;
    if (!object->supported)
        return NotImplemented;

    return GdipCreateSolidFill(convert_color(object->color), (GpSolidFill **)brush);
}

static GpStatus convert_create_pen(const struct convert_context *ctx, GpPen **pen)
{
    const struct convert_object *object = &ctx->state.pen;
    UINT style = object->style & PS_STYLE_MASK, caps = object->style & PS_ENDCAP_MASK, join = object->style & PS_JOIN_MASK;
    GpLineCap cap;
    GpStatus stat;

    *pen = NULL;

    if (style == PS_NULL)
        return Ok;
    if (!object->supported)
        return NotImplemented;

    /* A width of zero is one pixel whatever the transform is */
    stat = GdipCreatePen1(convert_color(object->color), object->width ? object->width : 1.0, object->width ? UnitWorld : UnitPixel, pen);
    if (stat != Ok)
        return stat;

    cap = caps == PS_ENDCAP_ROUND ? LineCapRound : caps == PS_ENDCAP_SQUARE ? LineCapSquare : LineCapFlat;
    stat = GdipSetPenLineCap197819(*pen, cap, cap, caps == PS_ENDCAP_ROUND ? DashCapRound : DashCapFlat);
    /* The joins of CreatePen are round for GDI, but its pens get the default join here. The miter limit of the
       device context is not taken over either */
    if (stat == Ok && object->extended)
        stat = GdipSetPenLineJoin(*pen, join == PS_JOIN_ROUND ? LineJoinRound : join == PS_JOIN_BEVEL ? LineJoinBevel : LineJoinMiter);
    if (stat == Ok && object->extended && join == PS_JOIN_MITER)
        stat = GdipSetPenMiterLimit(*pen, 1.0);
    if (stat == Ok && style != PS_SOLID && style != PS_INSIDEFRAME)
        stat = GdipSetPenDashStyle(*pen, style == PS_DASH ? DashStyleDash : DashStyleDot);
    if (stat != Ok)
    {
        GdipDeletePen(*pen);
        *pen = NULL;
    }
    return stat;
}

/* Draws a path with the brush and the pen of the device context, or adds it to the open path. Takes the path. */
static GpStatus convert_draw_path(struct convert_context *ctx, GpPath *path, BOOL fill, BOOL stroke)
{
    GpBrush *brush = NULL;
    GpPen *pen = NULL;
    GpStatus stat;

    if (ctx->in_path)
    {
        stat = GdipAddPathPath(ctx->path, path, FALSE);
        GdipDeletePath(path);
        return stat;
    }

    /* FIXME: What is drawn after a clip region was taken away is not known */
    stat = ctx->state.clip_reset ? NotImplemented : convert_update_transform(ctx);
    if (stat == Ok && fill)
        stat = convert_create_brush(ctx, &brush);
    if (stat == Ok && stroke)
        stat = convert_create_pen(ctx, &pen);
    if (stat == Ok && brush)
        stat = GdipFillPath(ctx->graphics, brush, path);
    if (stat == Ok && pen)
        stat = GdipDrawPath(ctx->graphics, pen, path);

    if (brush)
        GdipDeleteBrush(brush);
    if (pen)
        GdipDeletePen(pen);
    GdipDeletePath(path);
    return stat;
}

static GpStatus convert_create_path(const struct convert_context *ctx, GpPath **path)
{
    return GdipCreatePath(ctx->state.fill_mode == WINDING ? FillModeWinding : FillModeAlternate, path);
}

/* The points of a record: 32 bit each, or 16 bit in the records with 16 in their name. Returns NULL when the record is too short for them. */
static GpPointF *convert_read_points(struct convert_context *ctx, const ENHMETARECORD *record, SIZE_T offset, DWORD count, BOOL points16)
{
    const BYTE *data = (const BYTE *)record + offset;
    GpPointF *points;
    DWORD i;

    if (offset > record->nSize || count > (record->nSize - offset) / (points16 ? sizeof(POINTS) : sizeof(POINTL)))
    {
        ctx->status = GenericError;
        return NULL;
    }
    /* The size of the points must fit, also with one more point in front (convert_poly) */
    if (count > SIZE_MAX / sizeof(*points) - 1)
    {
        ctx->status = GenericError;
        return NULL;
    }

    points = malloc(max(count, 1) * sizeof(*points));
    if (!points)
    {
        ctx->status = OutOfMemory;
        return NULL;
    }

    for (i = 0; i < count; i++)
    {
        if (points16)
        {
            points[i].X = ((const POINTS *)data)[i].x;
            points[i].Y = ((const POINTS *)data)[i].y;
        }
        else
        {
            points[i].X = ((const POINTL *)data)[i].x;
            points[i].Y = ((const POINTL *)data)[i].y;
        }
    }

    return points;
}

enum convert_poly { ConvertPolygon, ConvertPolyline, ConvertPolylineTo, ConvertBezier, ConvertBezierTo };

static GpStatus convert_poly(struct convert_context *ctx, const ENHMETARECORD *record, enum convert_poly kind, BOOL points16)
{
    const EMRPOLYLINE *poly = (const EMRPOLYLINE *)record;
    GpPointF *points, *all;
    GpPath *path;
    GpStatus stat;
    BOOL to = kind == ConvertPolylineTo || kind == ConvertBezierTo;
    DWORD count;

    if (record->nSize < FIELD_OFFSET(EMRPOLYLINE, aptl))
        return GenericError;

    count = poly->cptl;
    points = convert_read_points(ctx, record, FIELD_OFFSET(EMRPOLYLINE, aptl), count, points16);
    if (!points)
        return ctx->status;
    /* FIXME: What figures with too few points are converted to is not known */
    if (count < (kind == ConvertPolygon ? 3 : to ? 1 : 2))
    {
        free(points);
        return NotImplemented;
    }

    if (to)
    {
        all = malloc((count + 1) * sizeof(*all));
        if (!all)
        {
            free(points);
            return OutOfMemory;
        }
        all[0].X = ctx->state.position.x;
        all[0].Y = ctx->state.position.y;
        memcpy(all + 1, points, count * sizeof(*all));
        ctx->state.position.x = points[count - 1].X;
        ctx->state.position.y = points[count - 1].Y;
        free(points);
        points = all;
        count++;
    }

    stat = convert_create_path(ctx, &path);
    if (stat == Ok)
    {
        /* The lines and curves that go on from the position go on in the figure of an open path */
        if (!to || !ctx->in_path)
            stat = GdipStartPathFigure(ctx->in_path ? ctx->path : path);

        if (stat == Ok)
        {
            GpPath *target = ctx->in_path && to ? ctx->path : path;

            switch (kind)
            {
            case ConvertPolygon:
                stat = GdipAddPathPolygon(target, points, count);
                break;
            case ConvertPolyline:
            case ConvertPolylineTo:
                stat = GdipAddPathLine2(target, points, count);
                break;
            default:
                stat = count % 3 == 1 ? GdipAddPathBeziers(target, points, count) : GenericError;
                break;
            }
        }

        if (stat == Ok && !(ctx->in_path && to))
            stat = convert_draw_path(ctx, path, kind == ConvertPolygon, TRUE);
        else
            GdipDeletePath(path);
    }

    free(points);
    return stat;
}

static GpStatus convert_poly_poly(struct convert_context *ctx, const ENHMETARECORD *record, BOOL polygon, BOOL points16)
{
    const EMRPOLYPOLYLINE *poly = (const EMRPOLYPOLYLINE *)record;
    SIZE_T offset = FIELD_OFFSET(EMRPOLYPOLYLINE, aPolyCounts);
    GpPointF *points;
    GpPath *path;
    GpStatus stat;
    DWORD i, start = 0;

    if (record->nSize < offset || poly->nPolys > (record->nSize - offset) / sizeof(DWORD))
        return GenericError;

    points = convert_read_points(ctx, record, offset + poly->nPolys * sizeof(DWORD), poly->cptl, points16);
    if (!points)
        return ctx->status;

    stat = convert_create_path(ctx, &path);
    if (stat == Ok)
    {
        for (i = 0; i < poly->nPolys && stat == Ok; i++)
        {
            DWORD count = poly->aPolyCounts[i];

            if (count > poly->cptl - start || count < (polygon ? 3 : 2))
            {
                stat = GenericError;
                break;
            }

            stat = GdipStartPathFigure(path);
            if (stat == Ok && polygon)
                stat = GdipAddPathPolygon(path, points + start, count);
            else if (stat == Ok)
                stat = GdipAddPathLine2(path, points + start, count);
            start += count;
        }

        if (stat == Ok)
            stat = convert_draw_path(ctx, path, polygon, TRUE);
        else
            GdipDeletePath(path);
    }

    free(points);
    return stat;
}

static GpStatus convert_line_to(struct convert_context *ctx, const POINTL *point)
{
    GpPath *path;
    GpStatus stat;

    if (ctx->in_path)
        stat = GdipAddPathLine(ctx->path, ctx->state.position.x, ctx->state.position.y, point->x, point->y);
    else
    {
        stat = convert_create_path(ctx, &path);
        if (stat == Ok)
        {
            stat = GdipAddPathLine(path, ctx->state.position.x, ctx->state.position.y, point->x, point->y);
            if (stat == Ok)
                stat = convert_draw_path(ctx, path, FALSE, TRUE);
            else
                GdipDeletePath(path);
        }
    }

    ctx->state.position.x = point->x;
    ctx->state.position.y = point->y;
    return stat;
}

/* The angle from the middle of the box to a point, clockwise from the x axis */
static REAL convert_angle(const GpRectF *box, const POINTL *point)
{
    return atan2(point->y - (box->Y + box->Height / 2), point->x - (box->X + box->Width / 2)) * 180.0 / M_PI;
}

/* The shapes that are given by a box. The right and the bottom of the box are the last pixels of the shape */
static GpStatus convert_box(struct convert_context *ctx, const ENHMETARECORD *record)
{
    const EMRARC *arc = (const EMRARC *)record;     /* the box comes first in all of these records */
    const SIZEL *corner = &((const EMRROUNDRECT *)record)->szlCorner;
    REAL start = 0.0, sweep = 0.0, corner_x, corner_y;
    BOOL fill = record->iType != EMR_ARC;
    GpRectF box;
    GpPath *path;
    GpStatus stat;

    box.X = min(arc->rclBox.left, arc->rclBox.right);
    box.Y = min(arc->rclBox.top, arc->rclBox.bottom);
    box.Width = fabs((REAL)arc->rclBox.right - arc->rclBox.left);
    box.Height = fabs((REAL)arc->rclBox.bottom - arc->rclBox.top);
    /* FIXME: What an empty box is converted to is not known */
    if (box.Width <= 0 || box.Height <= 0)
        return NotImplemented;

    if (record->iType == EMR_ARC || record->iType == EMR_CHORD || record->iType == EMR_PIE)
    {
        /* Counterclockwise from the start to the end, the whole ellipse when they are the same */
        start = convert_angle(&box, &arc->ptlStart);
        sweep = convert_angle(&box, &arc->ptlEnd) - start;
        if (sweep >= 0.0)
            sweep -= 360.0;
    }

    stat = convert_create_path(ctx, &path);
    if (stat != Ok)
        return stat;

    switch (record->iType)
    {
    case EMR_RECTANGLE:
        stat = GdipAddPathRectangle(path, box.X, box.Y, box.Width, box.Height);
        break;
    case EMR_ELLIPSE:
        stat = GdipAddPathEllipse(path, box.X, box.Y, box.Width, box.Height);
        break;
    case EMR_ROUNDRECT:
        corner_x = min(fabs((REAL)corner->cx), box.Width);
        corner_y = min(fabs((REAL)corner->cy), box.Height);
        if (corner_x <= 0 || corner_y <= 0)
        {
            stat = NotImplemented;
            break;
        }
        stat = GdipAddPathArc(path, box.X + box.Width - corner_x, box.Y, corner_x, corner_y, 270.0, 90.0);
        if (stat == Ok)
            stat = GdipAddPathArc(path, box.X + box.Width - corner_x, box.Y + box.Height - corner_y, corner_x, corner_y, 0.0, 90.0);
        if (stat == Ok)
            stat = GdipAddPathArc(path, box.X, box.Y + box.Height - corner_y, corner_x, corner_y, 90.0, 90.0);
        if (stat == Ok)
            stat = GdipAddPathArc(path, box.X, box.Y, corner_x, corner_y, 180.0, 90.0);
        if (stat == Ok)
            stat = GdipClosePathFigure(path);
        break;
    case EMR_PIE:
        stat = GdipAddPathPie(path, box.X, box.Y, box.Width, box.Height, start, sweep);
        break;
    default:
        stat = GdipAddPathArc(path, box.X, box.Y, box.Width, box.Height, start, sweep);
        if (stat == Ok && record->iType == EMR_CHORD)
            stat = GdipClosePathFigure(path);
        break;
    }
    if (stat != Ok)
    {
        GdipDeletePath(path);
        return stat;
    }

    return convert_draw_path(ctx, path, fill, TRUE);
}

/* A line from the position to the start of an arc, and the arc */
static GpStatus convert_angle_arc(struct convert_context *ctx, const EMRANGLEARC *arc)
{
    REAL radius = arc->nRadius, x = arc->ptlCenter.x, y = arc->ptlCenter.y;
    double start = arc->eStartAngle * M_PI / 180.0, end = ((double)arc->eStartAngle + arc->eSweepAngle) * M_PI / 180.0;
    GpPath *path;
    GpStatus stat;

    /* How it goes on from the figure of an open path is not known */
    if (ctx->in_path || radius <= 0.0 || !isfinite(start) || !isfinite(end))
        return NotImplemented;

    stat = convert_create_path(ctx, &path);
    if (stat != Ok)
        return stat;

    stat = GdipAddPathLine(path, ctx->state.position.x, ctx->state.position.y, x + radius * cos(start), y - radius * sin(start));
    if (stat == Ok)
        stat = GdipAddPathArc(path, x - radius, y - radius, 2 * radius, 2 * radius, -arc->eStartAngle, -arc->eSweepAngle);
    if (stat != Ok)
    {
        GdipDeletePath(path);
        return stat;
    }

    ctx->state.position.x = gdip_round(x + radius * cos(end));
    ctx->state.position.y = gdip_round(y - radius * sin(end));
    return convert_draw_path(ctx, path, FALSE, TRUE);
}

/* Lines and curves with one type for each point, the types come after the points */
static GpStatus convert_poly_draw(struct convert_context *ctx, const ENHMETARECORD *record, BOOL points16)
{
    const EMRPOLYLINE *poly = (const EMRPOLYLINE *)record;
    SIZE_T offset = FIELD_OFFSET(EMRPOLYLINE, aptl), point_size = points16 ? sizeof(POINTS) : sizeof(POINTL);
    GpPointF *points, last;
    const BYTE *types;
    GpPath *path;
    GpStatus stat;
    DWORD i;

    if (ctx->in_path)
        return NotImplemented;
    if (record->nSize < offset)
        return GenericError;

    points = convert_read_points(ctx, record, offset, poly->cptl, points16);
    if (!points)
        return ctx->status;
    types = (const BYTE *)record + offset + poly->cptl * point_size;
    if (poly->cptl > record->nSize - offset - poly->cptl * point_size)
    {
        free(points);
        return GenericError;
    }

    last.X = ctx->state.position.x;
    last.Y = ctx->state.position.y;
    stat = convert_create_path(ctx, &path);
    for (i = 0; i < poly->cptl && stat == Ok; i++)
    {
        switch (types[i] & ~PT_CLOSEFIGURE)
        {
        case PT_MOVETO:
            stat = GdipStartPathFigure(path);
            break;
        case PT_LINETO:
            stat = GdipAddPathLine(path, last.X, last.Y, points[i].X, points[i].Y);
            break;
        case PT_BEZIERTO:
            if (poly->cptl - i < 3 || types[i] != PT_BEZIERTO || types[i + 1] != PT_BEZIERTO ||
                (types[i + 2] & ~PT_CLOSEFIGURE) != PT_BEZIERTO)
            {
                stat = GenericError;
                break;
            }
            stat = GdipAddPathBezier(path, last.X, last.Y, points[i].X, points[i].Y, points[i + 1].X, points[i + 1].Y,
                                     points[i + 2].X, points[i + 2].Y);
            i += 2;
            break;
        default:
            stat = GenericError;
            break;
        }
        last = points[i];
        if (stat == Ok && (types[i] & PT_CLOSEFIGURE))
            stat = GdipClosePathFigure(path);
    }

    free(points);
    if (stat != Ok)
    {
        GdipDeletePath(path);
        return stat;
    }

    ctx->state.position.x = last.X;
    ctx->state.position.y = last.Y;
    return convert_draw_path(ctx, path, FALSE, TRUE);
}

static GpStatus convert_draw_open_path(struct convert_context *ctx, BOOL fill, BOOL stroke)
{
    GpPath *path = ctx->path;

    if (ctx->in_path || !path)
        return GenericError;

    ctx->path = NULL;
    GdipSetPathFillMode(path, ctx->state.fill_mode == WINDING ? FillModeWinding : FillModeAlternate);
    return convert_draw_path(ctx, path, fill, stroke);
}

static GpStatus convert_save(struct convert_context *ctx)
{
    struct convert_state *saved;
    GpStatus stat;

    /* FIXME: What a second level is converted to is not known */
    if (ctx->state.next)
        return NotImplemented;

    saved = malloc(sizeof(*saved));
    if (!saved)
        return OutOfMemory;

    *saved = ctx->state;
    stat = GdipSaveGraphics(ctx->graphics, &saved->saved);
    if (stat != Ok)
    {
        free(saved);
        return stat;
    }

    ctx->state.next = saved;
    return Ok;
}

static GpStatus convert_restore(struct convert_context *ctx, LONG level)
{
    struct convert_state *saved = ctx->state.next;
    GpStatus stat;

    /* There is one level at most */
    if (level != -1 || !saved)
        return NotImplemented;

    stat = GdipRestoreGraphics(ctx->graphics, saved->saved);
    ctx->state = *saved;
    free(saved);

    /* The transform is a part of what was restored: record the next one again */
    memset(&ctx->transform, 0, sizeof(ctx->transform));
    return stat;
}

/* FIXME: What the styles with dashes and dots are converted to is not known */
static BOOL is_pen_style_supported(DWORD style)
{
    style &= PS_STYLE_MASK;
    return style == PS_SOLID || style == PS_DASH || style == PS_DOT || style == PS_INSIDEFRAME;
}

/* EMR_EXTCREATEPEN as it is stored in a metafile. The hatch takes 32 bits on every architecture, in the
 * EXTLOGPEN of a 64-bit program it takes 64. */
struct emf_ext_create_pen
{
    EMR emr;
    DWORD index;
    DWORD bitmap_info_offset;
    DWORD bitmap_info_size;
    DWORD bits_offset;
    DWORD bits_size;
    DWORD style;
    DWORD width;
    DWORD brush_style;
    COLORREF color;
    DWORD hatch;
    DWORD style_entries;    /* that many lengths follow */
};
C_ASSERT(sizeof(struct emf_ext_create_pen) == 52);

static BOOL is_ext_pen_supported(const struct emf_ext_create_pen *pen)
{
    return pen->brush_style == BS_SOLID && is_pen_style_supported(pen->style) && is_color_supported(pen->color);
}

static GpStatus convert_refuse(struct convert_context *ctx, enum convert_refusal refusal)
{
    ctx->refusal = refusal;
    return Aborted;
}

#define CHECK_SIZE(type) if (record->nSize < sizeof(type)) { ctx->status = GenericError; return 0; }

static int CALLBACK convert_record_proc(HDC hdc, HANDLETABLE *table, const ENHMETARECORD *record, int count, LPARAM param)
{
    struct convert_context *ctx = (struct convert_context *)param;
    struct convert_state *state = &ctx->state;
    struct convert_object *object;
    GpStatus stat = Ok;

    if (record->nSize < sizeof(EMR) || record->nSize > ctx->size_left)
    {
        ctx->status = GenericError;
        return 0;
    }
    ctx->size_left -= record->nSize;

    switch (record->iType)
    {
    case EMR_HEADER:
    case EMR_EOF:
    case EMR_GDICOMMENT:
    /* These change only what is drawn by records that are not converted */
    case EMR_SETBKMODE:
    case EMR_SETBKCOLOR:
    case EMR_SETTEXTCOLOR:
    case EMR_SETTEXTALIGN:
    case EMR_SETSTRETCHBLTMODE:
        break;

    case EMR_SETMAPMODE:
        CHECK_SIZE(EMRSETMAPMODE)
        state->map_mode = ((const EMRSETMAPMODE *)record)->iMode;
        break;

    case EMR_SETWINDOWEXTEX:
    case EMR_SETVIEWPORTEXTEX:
    {
        const SIZEL *extent = &((const EMRSETWINDOWEXTEX *)record)->szlExtent;

        CHECK_SIZE(EMRSETWINDOWEXTEX)
        if (!extent->cx || !extent->cy)
            stat = GenericError;
        else if (record->iType == EMR_SETWINDOWEXTEX)
            state->window_ext = *extent;
        else
            state->viewport_ext = *extent;
        break;
    }

    case EMR_SETWINDOWORGEX:
        CHECK_SIZE(EMRSETWINDOWORGEX)
        state->window_org.x = ((const EMRSETWINDOWORGEX *)record)->ptlOrigin.x;
        state->window_org.y = ((const EMRSETWINDOWORGEX *)record)->ptlOrigin.y;
        break;

    case EMR_SETVIEWPORTORGEX:
        CHECK_SIZE(EMRSETVIEWPORTORGEX)
        state->viewport_org.x = ((const EMRSETVIEWPORTORGEX *)record)->ptlOrigin.x;
        state->viewport_org.y = ((const EMRSETVIEWPORTORGEX *)record)->ptlOrigin.y;
        break;

    case EMR_SETWORLDTRANSFORM:
        CHECK_SIZE(EMRSETWORLDTRANSFORM)
        state->world = ((const EMRSETWORLDTRANSFORM *)record)->xform;
        break;

    case EMR_MODIFYWORLDTRANSFORM:
    {
        const EMRMODIFYWORLDTRANSFORM *modify = (const EMRMODIFYWORLDTRANSFORM *)record;

        CHECK_SIZE(EMRMODIFYWORLDTRANSFORM)
        /* FIXME: What the other modes are converted to is not known */
        if (modify->iMode == MWT_LEFTMULTIPLY)
            CombineTransform(&state->world, &modify->xform, &state->world);
        else
            stat = NotImplemented;
        break;
    }

    case EMR_SAVEDC:
        stat = convert_save(ctx);
        break;

    case EMR_RESTOREDC:
        CHECK_SIZE(EMRRESTOREDC)
        stat = convert_restore(ctx, ((const EMRRESTOREDC *)record)->iRelative);
        break;

    case EMR_SETPOLYFILLMODE:
        CHECK_SIZE(EMRSETPOLYFILLMODE)
        state->fill_mode = ((const EMRSETPOLYFILLMODE *)record)->iMode;
        if (state->fill_mode != ALTERNATE && state->fill_mode != WINDING)
            stat = GenericError;
        break;

    case EMR_SETROP2:
        CHECK_SIZE(EMRSETROP2)
        switch (((const EMRSETROP2 *)record)->iMode)
        {
        case R2_COPYPEN:
            break;
        case R2_XORPEN:
        case R2_NOP:
        case R2_WHITE:
            stat = convert_refuse(ctx, ConvertRefusedRasterOperation);
            break;
        default:
            /* FIXME: Whether the reason is the same one for the others is not known */
            stat = NotImplemented;
            break;
        }
        break;

    case EMR_EXTTEXTOUTW:
        stat = convert_refuse(ctx, ConvertRefusedText);
        break;

    case EMR_GRADIENTFILL:
        stat = convert_refuse(ctx, ConvertRefusedGradient);
        break;

    case EMR_CREATEPEN:
    {
        const EMRCREATEPEN *create = (const EMRCREATEPEN *)record;

        CHECK_SIZE(EMRCREATEPEN)
        object = convert_new_object(ctx, create->ihPen);
        if (!object)
            return 0;
        object->type = ConvertObjectPen;
        object->style = (create->lopn.lopnStyle & PS_STYLE_MASK) | PS_ENDCAP_ROUND;
        object->width = abs(create->lopn.lopnWidth.x);
        object->color = create->lopn.lopnColor;
        /* FIXME: What a pen with PS_DOT of CreatePen is converted to is not known, unlike one of ExtCreatePen */
        object->supported = is_pen_style_supported(create->lopn.lopnStyle) && (create->lopn.lopnStyle & PS_STYLE_MASK) != PS_DOT &&
                            is_color_supported(create->lopn.lopnColor);
        break;
    }

    case EMR_EXTCREATEPEN:
    {
        const struct emf_ext_create_pen *create = (const struct emf_ext_create_pen *)record;

        CHECK_SIZE(struct emf_ext_create_pen)
        object = convert_new_object(ctx, create->index);
        if (!object)
            return 0;
        object->type = ConvertObjectPen;
        object->style = create->style;
        object->width = (create->style & PS_TYPE_MASK) == PS_GEOMETRIC ? min(create->width, MAXLONG) : 0;
        object->color = create->color;
        object->supported = is_ext_pen_supported(create);
        object->extended = TRUE;
        break;
    }

    case EMR_CREATEBRUSHINDIRECT:
    {
        const EMRCREATEBRUSHINDIRECT *create = (const EMRCREATEBRUSHINDIRECT *)record;

        CHECK_SIZE(EMRCREATEBRUSHINDIRECT)
        object = convert_new_object(ctx, create->ihBrush);
        if (!object)
            return 0;
        object->type = ConvertObjectBrush;
        object->style = create->lb.lbStyle;
        object->color = create->lb.lbColor;
        object->supported = create->lb.lbStyle == BS_SOLID && is_color_supported(create->lb.lbColor);
        break;
    }

    case EMR_CREATEMONOBRUSH:
    case EMR_CREATEDIBPATTERNBRUSHPT:
        CHECK_SIZE(EMRSELECTOBJECT)
        object = convert_new_object(ctx, ((const EMRSELECTOBJECT *)record)->ihObject);
        if (!object)
            return 0;
        object->type = ConvertObjectBrush;
        object->style = BS_DIBPATTERNPT;
        break;

    case EMR_EXTCREATEFONTINDIRECTW:
        CHECK_SIZE(EMRSELECTOBJECT)
        if (!convert_new_object(ctx, ((const EMRSELECTOBJECT *)record)->ihObject))
            return 0;
        break;

    case EMR_SELECTOBJECT:
        CHECK_SIZE(EMRSELECTOBJECT)
        stat = convert_select_object(ctx, ((const EMRSELECTOBJECT *)record)->ihObject);
        break;

    case EMR_DELETEOBJECT:
    {
        DWORD handle;

        CHECK_SIZE(EMRDELETEOBJECT)
        handle = ((const EMRDELETEOBJECT *)record)->ihObject;
        if (handle && handle < ctx->object_count)
            ctx->objects[handle].type = ConvertObjectNone;
        else
            stat = GenericError;
        break;
    }

    case EMR_MOVETOEX:
        CHECK_SIZE(EMRMOVETOEX)
        state->position.x = ((const EMRMOVETOEX *)record)->ptl.x;
        state->position.y = ((const EMRMOVETOEX *)record)->ptl.y;
        if (ctx->in_path)
            stat = GdipStartPathFigure(ctx->path);
        break;

    case EMR_LINETO:
        CHECK_SIZE(EMRLINETO)
        stat = convert_line_to(ctx, &((const EMRLINETO *)record)->ptl);
        break;

    case EMR_POLYGON:       stat = convert_poly(ctx, record, ConvertPolygon, FALSE); break;
    case EMR_POLYGON16:     stat = convert_poly(ctx, record, ConvertPolygon, TRUE); break;
    case EMR_POLYLINE:      stat = convert_poly(ctx, record, ConvertPolyline, FALSE); break;
    case EMR_POLYLINE16:    stat = convert_poly(ctx, record, ConvertPolyline, TRUE); break;
    case EMR_POLYLINETO:    stat = convert_poly(ctx, record, ConvertPolylineTo, FALSE); break;
    case EMR_POLYLINETO16:  stat = convert_poly(ctx, record, ConvertPolylineTo, TRUE); break;
    case EMR_POLYBEZIER:    stat = convert_poly(ctx, record, ConvertBezier, FALSE); break;
    case EMR_POLYBEZIER16:  stat = convert_poly(ctx, record, ConvertBezier, TRUE); break;
    case EMR_POLYBEZIERTO:  stat = convert_poly(ctx, record, ConvertBezierTo, FALSE); break;
    case EMR_POLYBEZIERTO16: stat = convert_poly(ctx, record, ConvertBezierTo, TRUE); break;
    case EMR_POLYPOLYGON:   stat = convert_poly_poly(ctx, record, TRUE, FALSE); break;
    case EMR_POLYPOLYGON16: stat = convert_poly_poly(ctx, record, TRUE, TRUE); break;
    case EMR_POLYPOLYLINE:  stat = convert_poly_poly(ctx, record, FALSE, FALSE); break;
    case EMR_POLYPOLYLINE16: stat = convert_poly_poly(ctx, record, FALSE, TRUE); break;

    case EMR_POLYDRAW:      stat = convert_poly_draw(ctx, record, FALSE); break;
    case EMR_POLYDRAW16:    stat = convert_poly_draw(ctx, record, TRUE); break;

    case EMR_RECTANGLE:
    case EMR_ELLIPSE:
        CHECK_SIZE(EMRELLIPSE)
        stat = convert_box(ctx, record);
        break;

    case EMR_ROUNDRECT:
        CHECK_SIZE(EMRROUNDRECT)
        stat = convert_box(ctx, record);
        break;

    case EMR_ARC:
    case EMR_CHORD:
    case EMR_PIE:
        CHECK_SIZE(EMRARC)
        stat = convert_box(ctx, record);
        break;

    case EMR_ANGLEARC:
        CHECK_SIZE(EMRANGLEARC)
        stat = convert_angle_arc(ctx, (const EMRANGLEARC *)record);
        break;

    case EMR_BEGINPATH:
        if (ctx->in_path)
        {
            stat = GenericError;
            break;
        }
        if (ctx->path)
            GdipDeletePath(ctx->path);
        ctx->path = NULL;
        stat = convert_create_path(ctx, &ctx->path);
        ctx->in_path = stat == Ok;
        break;

    case EMR_CLOSEFIGURE:
        stat = ctx->in_path ? GdipClosePathFigure(ctx->path) : GenericError;
        break;

    case EMR_ENDPATH:
        if (!ctx->in_path)
            stat = GenericError;
        ctx->in_path = FALSE;
        break;

    case EMR_FILLPATH:          stat = convert_draw_open_path(ctx, TRUE, FALSE); break;
    case EMR_STROKEPATH:        stat = convert_draw_open_path(ctx, FALSE, TRUE); break;
    case EMR_STROKEANDFILLPATH: stat = convert_draw_open_path(ctx, TRUE, TRUE); break;

    case EMR_INTERSECTCLIPRECT:
    {
        const RECTL *clip = &((const EMRINTERSECTCLIPRECT *)record)->rclClip;

        CHECK_SIZE(EMRINTERSECTCLIPRECT)
        stat = state->clip_reset ? NotImplemented : convert_update_transform(ctx);
        state->clipped = TRUE;
        if (stat == Ok)
            stat = GdipSetClipRect(ctx->graphics, min(clip->left, clip->right), min(clip->top, clip->bottom),
                                   fabs((REAL)clip->right - clip->left), fabs((REAL)clip->bottom - clip->top), CombineModeIntersect);
        break;
    }

    /* A converted Windows metafile ends with the default palette and without a clip region */
    case EMR_SELECTPALETTE:
        CHECK_SIZE(EMRSELECTPALETTE)
        if (((const EMRSELECTPALETTE *)record)->ihPal != (ENHMETA_STOCK_OBJECT | DEFAULT_PALETTE))
            stat = NotImplemented;
        break;

    case EMR_EXTSELECTCLIPRGN:
    {
        const EMREXTSELECTCLIPRGN *clip = (const EMREXTSELECTCLIPRGN *)record;

        if (record->nSize < FIELD_OFFSET(EMREXTSELECTCLIPRGN, RgnData))
            stat = GenericError;
        else if (clip->iMode != RGN_COPY || clip->cbRgnData)
            stat = NotImplemented;
        else
            state->clip_reset = state->clipped;
        break;
    }

    default:
        stat = NotImplemented;
        break;
    }

    if (stat != Ok)
    {
        TRACE("record type %lu, size %lu: status %d\n", record->iType, record->nSize, stat);
        ctx->status = stat;
        return 0;
    }

    return 1;
}

/* Makes a metafile of the wanted kind that draws what the GDI records of hemf draw. *refusal is the reason when they were refused, else 0 */
GpStatus METAFILE_ConvertEmf(const GpGraphics *ref, HENHMETAFILE hemf, EmfType type, const WCHAR *description, INT *refusal, GpMetafile **result)
{
    static const XFORM identity = { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
    struct convert_context ctx = { 0 };
    ENHMETAHEADER header;
    GpMetafile *metafile = NULL;
    HENHMETAFILE converted = NULL;
    GpRectF frame;
    GpStatus stat;
    HDC hdc;

    *refusal = ConvertRefusedNothing;

    if (GetEnhMetaFileHeader(hemf, sizeof(header), &header) < FIELD_OFFSET(ENHMETAHEADER, cbPixelFormat))
        return NotImplemented;
    if (header.szlDevice.cx <= 0 || header.szlDevice.cy <= 0 || header.szlMillimeters.cx <= 0 || header.szlMillimeters.cy <= 0)
        return NotImplemented;

    hdc = CreateCompatibleDC(NULL);
    if (!hdc)
        return OutOfMemory;

    frame.X = header.rclFrame.left;
    frame.Y = header.rclFrame.top;
    frame.Width = (REAL)header.rclFrame.right - header.rclFrame.left;
    frame.Height = (REAL)header.rclFrame.bottom - header.rclFrame.top;

    stat = GdipRecordMetafile(hdc, type, &frame, MetafileFrameUnitGdi, description, &metafile);
    if (stat == Ok)
        stat = GdipGetImageGraphicsContext((GpImage *)metafile, &ctx.graphics);

    if (stat == Ok)
    {
        ctx.scale_x = (REAL)GetDeviceCaps(hdc, HORZRES) * header.szlMillimeters.cx / GetDeviceCaps(hdc, HORZSIZE) / header.szlDevice.cx;
        ctx.scale_y = (REAL)GetDeviceCaps(hdc, VERTRES) * header.szlMillimeters.cy / GetDeviceCaps(hdc, VERTSIZE) / header.szlDevice.cy;

        ctx.state.map_mode = MM_TEXT;
        ctx.state.fill_mode = ALTERNATE;
        ctx.state.window_ext.cx = ctx.state.window_ext.cy = 1;
        ctx.state.viewport_ext.cx = ctx.state.viewport_ext.cy = 1;
        ctx.state.world = identity;
        convert_stock_object(BLACK_PEN, &ctx.state.pen);
        convert_stock_object(WHITE_BRUSH, &ctx.state.brush);

        ctx.object_count = header.nHandles;
        ctx.objects = calloc(max(ctx.object_count, 1), sizeof(*ctx.objects));
        if (!ctx.objects)
            stat = OutOfMemory;
    }

    /* The result is drawn with the modes of the reference graphics */
    if (stat == Ok)
        stat = GdipSetPageUnit(ctx.graphics, UnitPixel);
    if (stat == Ok)
        stat = GdipSetSmoothingMode(ctx.graphics, ref->smoothing);
    if (stat == Ok)
        stat = GdipSetPixelOffsetMode(ctx.graphics, ref->pixeloffset);

    if (stat == Ok)
    {
        ctx.size_left = header.nBytes;
        EnumEnhMetaFile(NULL, hemf, convert_record_proc, &ctx, NULL);
        stat = ctx.status;
        /* The enumeration ends without an error at a record that is longer than the rest of the metafile */
        if (stat == Ok && ctx.size_left)
            stat = GenericError;
        *refusal = ctx.refusal;
    }

    if (ctx.path)
        GdipDeletePath(ctx.path);
    while (ctx.state.next)
    {
        struct convert_state *saved = ctx.state.next;
        ctx.state.next = saved->next;
        free(saved);
    }
    free(ctx.objects);

    if (ctx.graphics)
        GdipDeleteGraphics(ctx.graphics);

    if (stat == Ok)
        stat = GdipGetHemfFromMetafile(metafile, &converted);
    if (stat == Ok)
    {
        stat = GdipCreateMetafileFromEmf(converted, TRUE, result);
        if (stat != Ok)
            DeleteEnhMetaFile(converted);
    }

    if (metafile)
        GdipDisposeImage((GpImage *)metafile);
    DeleteDC(hdc);

    /* FIXME: How a damaged metafile is refused is not known */
    if (stat != Ok && stat != Aborted && stat != OutOfMemory)
        stat = NotImplemented;
    return stat;
}
