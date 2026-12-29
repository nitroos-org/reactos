/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Ink objects: the renderer
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "inkobj_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(inkobj);

/* An ink unit is 0.01 mm */
#define UNITS_PER_INCH 2540.0
/* The smoothed edges come from a picture that is this much larger in each direction */
#define SMOOTH 4
#define MAX_TIP 32
/* The tip at both ends of a line, and what a hull of these points writes at most */
#define MAX_CLOUD (2 * MAX_TIP)
#define MAX_HULL (2 * MAX_CLOUD)
/* Each side of the box that cuts a convex polygon adds one corner */
#define MAX_CORNERS (MAX_HULL + 4)
/* Rectangles in one step of the region of a plain drawing */
#define GROUP 1024
/* A plain drawing goes in bands of rows with masks of at most this many bytes, and not at all if it takes too many */
#define MAX_BAND_BYTES 0x04000000
#define MAX_BANDS 64
/* The largest picture for smooth edges, in pixels */
#define MAX_PICTURE_SIDE 0x10000
#define MAX_PICTURE_PIXELS 0x10000000

struct DPOINT { double x, y; };

/* The outline of the pen tip around its middle */
static LONG MakeTip(const INKPEN *pen, double scale_x, double scale_y, DPOINT *tip)
{
    double w = max(pen->Width * scale_x, 1.0) / 2;

    if (pen->PenTip == IPT_Rectangle)
    {
        double h = max(pen->Height * scale_y, 1.0) / 2;
        const DPOINT corners[4] = { { -w, -h }, { w, -h }, { w, h }, { -w, h } };
        memcpy(tip, corners, sizeof(corners));
        return 4;
    }

    double h = max(pen->Width * scale_y, 1.0) / 2;
    LONG count = max(w, h) < 4.0 ? 16 : MAX_TIP;
    for (LONG i = 0; i < count; i++)
    {
        double a = 2 * 3.14159265358979323846 * i / count;
        tip[i].x = w * cos(a);
        tip[i].y = h * sin(a);
    }
    return count;
}

static int __cdecl ComparePoints(const void *a, const void *b)
{
    const DPOINT *p = (const DPOINT *)a, *q = (const DPOINT *)b;

    if (p->x != q->x) return p->x < q->x ? -1 : 1;
    if (p->y != q->y) return p->y < q->y ? -1 : 1;
    return 0;
}

static double Turn(const DPOINT *o, const DPOINT *a, const DPOINT *b)
{
    return (a->x - o->x) * (b->y - o->y) - (a->y - o->y) * (b->x - o->x);
}

/* The convex hull, always in the same direction. The array of points is sorted. Every point is written at most twice,
 * whatever the comparisons say, so hull has room for 2 * count points. */
static LONG Hull(DPOINT *points, LONG count, DPOINT *hull)
{
    LONG k = 0;

    qsort(points, count, sizeof(*points), ComparePoints);
    for (LONG i = 0; i < count; i++)
    {
        while (k >= 2 && Turn(&hull[k - 2], &hull[k - 1], &points[i]) <= 0) k--;
        hull[k++] = points[i];
    }
    for (LONG i = count - 2, lower = k + 1; i >= 0; i--)
    {
        while (k >= lower && Turn(&hull[k - 2], &hull[k - 1], &points[i]) <= 0) k--;
        hull[k++] = points[i];
    }
    return k - 1;
}

/* The part of a convex polygon on one side of a line: "axis" 0 is x and 1 is y, "side" 1 keeps what is above the limit
 * and -1 what is below. No more than room points are written. */
static LONG Cut(const DPOINT *in, LONG count, int axis, double side, double limit, DPOINT *out, LONG room)
{
    LONG n = 0;

    for (LONG i = 0; i < count; i++)
    {
        const DPOINT *a = &in[i], *b = &in[i + 1 < count ? i + 1 : 0];
        double da = ((axis ? a->y : a->x) - limit) * side, db = ((axis ? b->y : b->x) - limit) * side;

        if (da >= 0 && n < room) out[n++] = *a;
        if ((da >= 0) != (db >= 0) && n < room)
        {
            double t = da / (da - db);
            out[n].x = a->x + (b->x - a->x) * t;
            out[n].y = a->y + (b->y - a->y) * t;
            n++;
        }
    }
    return n;
}

/* What the tip covers on its way through the stroke: one convex polygon for each pair of points. Those that do not touch
 * the box are left out. */
struct SWEEP
{
    const DPOINT *points;
    const double *widths; /* the factor of the pen width at each point, or NULL */
    LONG count;
    DPOINT tip[MAX_TIP];
    LONG tip_count;
};

/* A picture of samples, one bit each: those inside of the shape are set. A pixel has "factor" samples in each direction.
 * GDI+ and this renderer put the middle of a pixel at its whole coordinates, so the samples of a pixel are around them. */
struct MASK
{
    BYTE *bits;
    SIZE_T stride;
    LONG width, height, factor;
};

static void SetSamples(BYTE *row, LONG from, LONG to)
{
    BYTE first = (BYTE)(0xff >> (from & 7)), last = (BYTE)(0xff << (7 - (to & 7)));

    row += from >> 3;
    LONG bytes = (to >> 3) - (from >> 3);
    if (!bytes)
    {
        *row |= first & last;
        return;
    }
    *row |= first;
    memset(row + 1, 0xff, bytes - 1);
    row[bytes] |= last;
}

/* Where the edge from a to b crosses the row */
static double CrossRow(const DPOINT *a, const DPOINT *b, double y)
{
    if (!(b->y > a->y)) return b->x;
    double x = a->x + (b->x - a->x) * (y - a->y) / (b->y - a->y);
    return min(max(x, min(a->x, b->x)), max(a->x, b->x));
}

/* Sets the samples in a convex polygon, whose points are in samples. Both sides are followed from the top; a sample on
 * the left or upper edge is inside, one on the right or lower edge is not. */
static void FillConvex(const MASK *mask, const DPOINT *points, LONG count)
{
    LONG top = 0, side[2], steps[2] = { 0, 0 };
    double bottom = points[0].y;

    for (LONG i = 1; i < count; i++)
    {
        if (points[i].y < points[top].y) top = i;
        bottom = max(bottom, points[i].y);
    }
    side[0] = side[1] = top;
    LONG first = (LONG)min(max(ceil(points[top].y), 0.0), (double)mask->height);
    LONG end = (LONG)min(max(ceil(bottom), 0.0), (double)mask->height);
    for (LONG y = first; y < end; y++)
    {
        double x[2];
        for (LONG s = 0; s < 2; s++)
        {
            LONG step = s ? count - 1 : 1, next = (side[s] + step) % count;
            while (steps[s] < count && points[next].y <= y)
            {
                side[s] = next;
                next = (next + step) % count;
                steps[s]++;
            }
            x[s] = CrossRow(&points[side[s]], &points[next], y);
        }
        LONG from = (LONG)min(max(ceil(min(x[0], x[1])), 0.0), (double)mask->width);
        LONG to = (LONG)min(max(ceil(max(x[0], x[1])), 0.0), (double)mask->width) - 1;
        if (from <= to) SetSamples(mask->bits + y * mask->stride, from, to);
    }
}

/* Sets the samples of the box that the tip covers. What is far outside the box is cut off, so that the numbers stay small. */
static void FillSweep(const MASK *mask, const SWEEP *sweep, const RECT *box)
{
    const double near_left = box->left - 2.0, near_top = box->top - 2.0, near_right = box->right + 2.0, near_bottom = box->bottom + 2.0;
    DPOINT cloud[MAX_CLOUD], hull[MAX_CORNERS], part[MAX_CORNERS];

    for (LONG i = 0; i < max(sweep->count - 1, 1); i++)
    {
        LONG n = 0, ends = sweep->count > 1 ? 2 : 1;
        double left = 0, top = 0, right = 0, bottom = 0;

        for (LONG e = 0; e < ends; e++)
        {
            const DPOINT *p = &sweep->points[i + e];
            double width = sweep->widths ? sweep->widths[i + e] : 1.0;
            for (LONG t = 0; t < sweep->tip_count; t++, n++)
            {
                cloud[n].x = p->x + sweep->tip[t].x * width;
                cloud[n].y = p->y + sweep->tip[t].y * width;
                if (!n || cloud[n].x < left) left = cloud[n].x;
                if (!n || cloud[n].x > right) right = cloud[n].x;
                if (!n || cloud[n].y < top) top = cloud[n].y;
                if (!n || cloud[n].y > bottom) bottom = cloud[n].y;
            }
        }
        if (!(right >= near_left && left <= near_right && bottom >= near_top && top <= near_bottom)) continue;

        n = Hull(cloud, n, hull);
        if (left < near_left || top < near_top || right > near_right || bottom > near_bottom)
        {
            n = Cut(hull, n, 0, 1.0, near_left, part, MAX_CORNERS);
            n = Cut(part, n, 0, -1.0, near_right, hull, MAX_CORNERS);
            n = Cut(hull, n, 1, 1.0, near_top, part, MAX_CORNERS);
            n = Cut(part, n, 1, -1.0, near_bottom, hull, MAX_CORNERS);
        }
        if (n < 3) continue;
        for (LONG j = 0; j < n; j++)
        {
            hull[j].x = (hull[j].x - box->left + 0.5) * mask->factor - 0.5;
            hull[j].y = (hull[j].y - box->top + 0.5) * mask->factor - 0.5;
        }
        FillConvex(mask, hull, n);
    }
}

/* Fills the shape through a coverage picture. FALSE if the device context cannot blend or the picture would be too large. */
static BOOL DrawSmooth(HDC hdc, const SWEEP *sweep, const RECT *box, COLORREF color, BYTE alpha)
{
    LONGLONG width = (LONGLONG)box->right - box->left, height = (LONGLONG)box->bottom - box->top;
    BITMAPINFO bmi;
    DWORD *pixels;
    BOOL ret = FALSE;

    if (width > MAX_PICTURE_SIDE || height > MAX_PICTURE_SIDE || width * height > MAX_PICTURE_PIXELS) return FALSE;
    LONG w = (LONG)width, h = (LONG)height;

    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    HBITMAP color_bitmap = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)&pixels, NULL, 0);

    MASK mask;
    mask.factor = SMOOTH;
    mask.width = w * SMOOTH;
    mask.height = h * SMOOTH;
    mask.stride = (w * SMOOTH + 7) / 8;
    mask.bits = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, mask.stride * mask.height);

    HDC mem = CreateCompatibleDC(NULL);
    if (color_bitmap && mask.bits && mem)
    {
        FillSweep(&mask, sweep, box);
        for (LONG y = 0; y < h; y++)
        {
            const BYTE *row = mask.bits + (SIZE_T)y * SMOOTH * mask.stride;
            for (LONG x = 0; x < w; x++)
            {
                static const BYTE bits[16] = { 0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4 };
                UINT cover = 0;
                C_ASSERT(SMOOTH == 4); /* half a byte for each pixel */
                for (LONG s = 0; s < SMOOTH; s++) cover += bits[(row[s * mask.stride + x / 2] >> (x & 1 ? 0 : 4)) & 15];
                UINT a = cover * alpha / (SMOOTH * SMOOTH);
                *pixels++ = a << 24 | GetRValue(color) * a / 255 << 16 | GetGValue(color) * a / 255 << 8 | GetBValue(color) * a / 255;
            }
        }

        BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        HGDIOBJ old_bitmap = SelectObject(mem, color_bitmap);
        ret = AlphaBlend(hdc, box->left, box->top, w, h, mem, 0, 0, w, h, blend);
        SelectObject(mem, old_bitmap);
    }
    if (mem) DeleteDC(mem);
    HeapFree(GetProcessHeap(), 0, mask.bits);
    if (color_bitmap) DeleteObject(color_bitmap);
    return ret;
}

/* Rectangles that become a region */
struct RUNS
{
    RGNDATAHEADER header;
    RECT rects[GROUP];
};

/* Adds the rectangles to the region */
static BOOL AddRuns(HRGN region, RUNS *runs)
{
    if (!runs->header.nCount) return TRUE;
    runs->header.dwSize = sizeof(runs->header);
    runs->header.iType = RDH_RECTANGLES;
    runs->header.nRgnSize = runs->header.nCount * sizeof(RECT);
    runs->header.rcBound = runs->rects[0];
    for (DWORD i = 1; i < runs->header.nCount; i++) UnionRect(&runs->header.rcBound, &runs->header.rcBound, &runs->rects[i]);

    HRGN more = ExtCreateRegion(NULL, sizeof(runs->header) + runs->header.nRgnSize, (const RGNDATA *)runs);
    BOOL ret = more && CombineRgn(region, region, more, RGN_OR) != ERROR;
    if (more) DeleteObject(more);
    runs->header.nCount = 0;
    return ret;
}

/* Adds the samples of a mask with one sample for each pixel to the region */
static BOOL AddMask(HRGN region, const MASK *mask, LONG top, RUNS *runs)
{
    for (LONG y = 0; y < mask->height; y++)
    {
        const BYTE *row = mask->bits + y * mask->stride;
        for (LONG x = 0; x < mask->width; )
        {
            if (!(x & 7) && !row[x >> 3])
            {
                x += min(8, mask->width - x);
                continue;
            }
            if (!(row[x >> 3] & (0x80 >> (x & 7))))
            {
                x++;
                continue;
            }
            LONG from = x;
            while (x < mask->width && row[x >> 3] & (0x80 >> (x & 7))) x++;
            if (runs->header.nCount == GROUP && !AddRuns(region, runs)) return FALSE;
            SetRect(&runs->rects[runs->header.nCount++], from, top + y, x, top + y + 1);
        }
    }
    return TRUE;
}

/* Fills the shape once, however often the stroke crosses itself, with the raster operation of the pen */
static BOOL DrawPlain(HDC hdc, const SWEEP *sweep, const RECT *box, COLORREF color, InkRasterOperation rop)
{
    LONGLONG width = (LONGLONG)box->right - box->left, height = (LONGLONG)box->bottom - box->top;
    if (width <= 0 || height <= 0) return TRUE; /* nothing to paint */
    if (width > LONG_MAX - 7) return FALSE;

    MASK mask;
    mask.factor = 1;
    mask.width = (LONG)width;
    mask.stride = (mask.width + 7) / 8;
    LONG rows = (LONG)min(height, max(MAX_BAND_BYTES / (LONGLONG)mask.stride, 1));
    if (height > (LONGLONG)rows * MAX_BANDS) return FALSE;
    mask.bits = (BYTE *)HeapAlloc(GetProcessHeap(), 0, mask.stride * rows);
    RUNS *runs = (RUNS *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*runs));
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    BOOL ret = mask.bits && runs && region;
    for (LONGLONG top = 0; ret && top < height; top += rows)
    {
        RECT band = *box;
        band.top = (LONG)(box->top + top);
        mask.height = (LONG)min((LONGLONG)rows, height - top);
        band.bottom = band.top + mask.height;
        memset(mask.bits, 0, mask.stride * mask.height);
        FillSweep(&mask, sweep, &band);
        ret = AddMask(region, &mask, (LONG)top, runs);
    }
    ret = ret && AddRuns(region, runs);
    HeapFree(GetProcessHeap(), 0, runs);
    HeapFree(GetProcessHeap(), 0, mask.bits);

    HBRUSH brush = ret ? CreateSolidBrush(color) : NULL;
    if (brush)
    {
        HGDIOBJ old_brush = SelectObject(hdc, brush);
        RECT empty;
        OffsetRgn(region, box->left, box->top);
        SetROP2(hdc, rop); /* the values are those of GDI */
        ret = GetRgnBox(region, &empty) == NULLREGION || PaintRgn(hdc, region);
        SelectObject(hdc, old_brush);
        DeleteObject(brush);
    }
    else
    {
        ret = FALSE;
    }
    if (region) DeleteObject(region);
    return ret;
}

/* The points of the stroke after a transform and, for a pen that follows the pressure, the factors of its width */
static BOOL TransformStroke(const CStroke *stroke, const XFORM *xf, const INKPEN *pen, DPOINT **points, double **widths)
{
    const PACKETPROP *pressure = stroke->m_pressure >= 0 && !pen->IgnorePressure ? &stroke->m_desc[stroke->m_pressure] : NULL;
    double range = pressure ? (double)pressure->Max - pressure->Min : 0;

    *widths = NULL;
    *points = (DPOINT *)HeapAlloc(GetProcessHeap(), 0, stroke->m_count * sizeof(DPOINT));
    if (!*points) return FALSE;
    if (range > 0)
    {
        *widths = (double *)HeapAlloc(GetProcessHeap(), 0, stroke->m_count * sizeof(double));
        if (!*widths)
        {
            HeapFree(GetProcessHeap(), 0, *points);
            return FALSE;
        }
    }
    for (LONG i = 0; i < stroke->m_count; i++)
    {
        const LONG *packet = &stroke->m_data[(SIZE_T)i * stroke->m_values];
        double x = packet[stroke->m_x], y = packet[stroke->m_y];
        (*points)[i].x = x * xf->eM11 + y * xf->eM21 + xf->eDx;
        (*points)[i].y = x * xf->eM12 + y * xf->eM22 + xf->eDy;
        if (*widths)
        {
            double part = ((double)packet[stroke->m_pressure] - pressure->Min) / range;
            (*widths)[i] = 0.5 + min(max(part, 0.0), 1.0);
        }
    }
    return TRUE;
}

static BOOL HighContrast(void)
{
    HIGHCONTRASTW hc = { sizeof(hc) };
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

/* First the object transform, then the view, and what the view makes of a pen. FALSE if there is no calculating with them. */
BOOL CRenderer::GetTransforms(XFORM *all, double *pen_scale)
{
    CLock lock;
    XfMultiply(all, &m_object, &m_view);
    *pen_scale = m_pen_scale * XfPenScale(&m_view);
    return XfIsValid(&m_object) && XfIsValid(&m_view) && IsValidElement(m_pen_scale) && XfIsValid(all);
}

HRESULT CRenderer::DrawList(HDC hdc, const CStrokeList *list, const INKPEN *pen)
{
    XFORM all;
    double pen_scale;
    RECT clip;

    double dpi_x = GetDeviceCaps(hdc, LOGPIXELSX), dpi_y = GetDeviceCaps(hdc, LOGPIXELSY);
    if (!GetObjectType(hdc) || dpi_x <= 0 || dpi_y <= 0) return E_INVALIDARG;
    dpi_x /= UNITS_PER_INCH;
    dpi_y /= UNITS_PER_INCH;
    if (!GetTransforms(&all, &pen_scale)) return E_INVALIDARG;
    BOOL contrast = HighContrast();

    int saved = SaveDC(hdc);
    if (!saved) return E_INVALIDARG;
    SetMapMode(hdc, MM_TEXT);
    SetViewportOrgEx(hdc, 0, 0, NULL);
    SetWindowOrgEx(hdc, 0, 0, NULL);
    SelectObject(hdc, GetStockObject(NULL_PEN));

    HRESULT hr = S_OK;
    int region = GetClipBox(hdc, &clip);
    LONG count = region == NULLREGION || region == ERROR ? 0 : list->m_count;
    for (LONG i = 0; i < count && SUCCEEDED(hr); i++)
    {
        SWEEP sweep;
        INKPEN use;
        double own_scale;
        DPOINT *points;
        double *widths;
        {
            CLock lock;
            if (i >= list->m_count) break;
            const CStroke *stroke = list->m_items[i];
            if (stroke->m_deleted) continue;
            use = pen ? *pen : stroke->m_attrs->m_pen;
            own_scale = pen ? 1.0 : stroke->m_pen_scale;
            sweep.count = stroke->m_count;
            if (!TransformStroke(stroke, &all, &use, &points, &widths))
            {
                hr = E_OUTOFMEMORY;
                break;
            }
        }
        sweep.points = points;
        sweep.widths = widths;
        sweep.tip_count = MakeTip(&use, own_scale * pen_scale * dpi_x, own_scale * pen_scale * dpi_y, sweep.tip);

        double left = 0, top = 0, right = 0, bottom = 0;
        for (LONG j = 0; j < sweep.count; j++)
        {
            points[j].x *= dpi_x;
            points[j].y *= dpi_y;
            if (!j || points[j].x < left) left = points[j].x;
            if (!j || points[j].x > right) right = points[j].x;
            if (!j || points[j].y < top) top = points[j].y;
            if (!j || points[j].y > bottom) bottom = points[j].y;
        }
        double tip_x = 0, tip_y = 0;
        for (LONG j = 0; j < sweep.tip_count; j++)
        {
            tip_x = max(tip_x, sweep.tip[j].x * 1.5);
            tip_y = max(tip_y, sweep.tip[j].y * 1.5);
        }
        left = max(floor(left - tip_x) - 1, (double)clip.left);
        top = max(floor(top - tip_y) - 1, (double)clip.top);
        right = min(ceil(right + tip_x) + 1, (double)clip.right);
        bottom = min(ceil(bottom + tip_y) + 1, (double)clip.bottom);
        if (left < right && top < bottom)
        {
            RECT box = { (LONG)left, (LONG)top, (LONG)right, (LONG)bottom };
            COLORREF color = contrast ? GetSysColor(COLOR_WINDOWTEXT) : use.Color & 0xffffff;
            BYTE alpha = (BYTE)(255 - use.Transparency);
            BOOL plain = use.RasterOperation != IRO_CopyPen || (!use.AntiAliased && alpha == 255);
            if ((plain || !DrawSmooth(hdc, &sweep, &box, color, alpha)) && !DrawPlain(hdc, &sweep, &box, color, use.RasterOperation))
                hr = E_FAIL;
        }
        HeapFree(GetProcessHeap(), 0, points);
        HeapFree(GetProcessHeap(), 0, widths);
    }
    RestoreDC(hdc, saved);
    return hr;
}

/* The box of the points after both transforms, with half of the pen on each side; one pixel at 0,0 if there are no
 * points. A stroke that was deleted does not count in a list and has no box of its own (single) */
HRESULT CRenderer::MeasureList(const CStrokeList *list, const INKPEN *pen, BOOL single, IInkRectangle **rect)
{
    double left = 0, top = 0, right = 0, bottom = 0, pen_scale;
    BOOL any = FALSE;
    XFORM all;
    RECT box;

    if (!GetTransforms(&all, &pen_scale)) return E_INVALIDARG;
    {
        CLock lock;
        for (LONG i = 0; i < list->m_count; i++)
        {
            const CStroke *stroke = list->m_items[i];
            double half_x, half_y;
            if (stroke->m_deleted && single) return TPC_E_INVALID_STROKE;
            if (stroke->m_deleted) continue;
            PenHalf(pen ? pen : &stroke->m_attrs->m_pen, pen ? pen_scale : stroke->m_pen_scale * pen_scale, &half_x, &half_y);

            for (LONG j = 0; j < stroke->m_count; j++)
            {
                const LONG *packet = &stroke->m_data[(SIZE_T)j * stroke->m_values];
                double px = packet[stroke->m_x], py = packet[stroke->m_y];
                double x = px * all.eM11 + py * all.eM21 + all.eDx, y = px * all.eM12 + py * all.eM22 + all.eDy;
                x = RoundHalfEven(x);
                y = RoundHalfEven(y);
                if (!any || x - half_x < left) left = x - half_x;
                if (!any || x + half_x > right) right = x + half_x;
                if (!any || y - half_y < top) top = y - half_y;
                if (!any || y + half_y > bottom) bottom = y + half_y;
                any = TRUE;
            }
        }
    }
    if (!RoundToLong(left, &box.left) || !RoundToLong(top, &box.top) ||
        !RoundToLong(right + 1, &box.right) || !RoundToLong(bottom + 1, &box.bottom)) return E_INVALIDARG;
    return NewRectangle(&box, rect);
}

HRESULT CRenderer::ConvertPoint(HDC hdc, BOOL to_ink, LONG *x, LONG *y)
{
    XFORM xf;

    double dpi_x = GetDeviceCaps(hdc, LOGPIXELSX), dpi_y = GetDeviceCaps(hdc, LOGPIXELSY);
    if (!GetObjectType(hdc) || dpi_x <= 0 || dpi_y <= 0) return E_INVALIDARG;
    double pen_scale;
    if (!GetTransforms(&xf, &pen_scale)) return E_INVALIDARG;
    double px = *x, py = *y;
    if (to_ink)
    {
        if (!XfInvert(&xf, &xf)) return E_INVALIDARG;
        px = px * UNITS_PER_INCH / dpi_x;
        py = py * UNITS_PER_INCH / dpi_y;
    }
    double rx = px * xf.eM11 + py * xf.eM21 + xf.eDx, ry = px * xf.eM12 + py * xf.eM22 + xf.eDy;
    if (!to_ink)
    {
        rx = rx * dpi_x / UNITS_PER_INCH;
        ry = ry * dpi_y / UNITS_PER_INCH;
    }
    LONG new_x, new_y;
    if (!RoundToLong(rx, &new_x) || !RoundToLong(ry, &new_y)) return E_INVALIDARG;
    *x = new_x;
    *y = new_y;
    return S_OK;
}

HRESULT CRenderer::ConvertPoints(HDC hdc, BOOL to_ink, VARIANT *points)
{
    LONG lower, upper, *values;

    if (!points) return E_POINTER;
    SAFEARRAY *array = VariantArray(points, VT_I4);
    if (!array) return E_INVALIDARG;
    SafeArrayGetLBound(array, 1, &lower);
    SafeArrayGetUBound(array, 1, &upper);
    LONGLONG count = (LONGLONG)upper - lower + 1;
    if (count < 2 || count & 1) return E_INVALIDARG;
    HRESULT hr = SafeArrayAccessData(array, (void **)&values);
    if (FAILED(hr)) return hr;
    for (LONGLONG i = 0; i < count && SUCCEEDED(hr); i += 2) hr = ConvertPoint(hdc, to_ink, &values[i], &values[i + 1]);
    SafeArrayUnaccessData(array);
    return hr;
}

HRESULT CRenderer::AppendView(const XFORM *xf)
{
    CLock lock;
    XfMultiply(&m_view, &m_view, xf);
    return S_OK;
}

/* The transform may be an object of the caller: it is called without the lock */
HRESULT CRenderer::GetMatrix(const XFORM *from, IInkTransform *transform)
{
    XFORM xf;

    if (!transform) return E_POINTER;
    {
        CLock lock;
        xf = *from;
    }
    return transform->SetTransform(xf.eM11, xf.eM12, xf.eM21, xf.eM22, xf.eDx, xf.eDy);
}

STDMETHODIMP CRenderer::GetViewTransform(IInkTransform *transform)
{
    return GetMatrix(&m_view, transform);
}

STDMETHODIMP CRenderer::SetViewTransform(IInkTransform *transform)
{
    XFORM xf;

    XfIdentity(&xf);
    HRESULT hr = transform ? ReadTransform(transform, &xf) : S_OK;
    if (FAILED(hr)) return hr;
    CLock lock;
    m_view = xf;
    m_pen_scale = 1.0;
    return S_OK;
}

STDMETHODIMP CRenderer::GetObjectTransform(IInkTransform *transform)
{
    return GetMatrix(&m_object, transform);
}

STDMETHODIMP CRenderer::SetObjectTransform(IInkTransform *transform)
{
    XFORM xf;

    XfIdentity(&xf);
    HRESULT hr = transform ? ReadTransform(transform, &xf) : S_OK;
    if (FAILED(hr)) return hr;
    CLock lock;
    m_object = xf;
    return S_OK;
}

STDMETHODIMP CRenderer::Draw(LONG_PTR hdc, IInkStrokes *strokes)
{
    if (!strokes) return E_POINTER;
    CStrokes *obj = GetObj<CStrokes>(strokes, IID_CStrokes);
    if (!obj) return E_INVALIDARG;
    HRESULT hr = DrawList((HDC)hdc, &obj->m_list, NULL);
    obj->Release();
    return hr;
}

/* One stroke as a list, and the pen of the caller */
struct CSingle
{
    CStrokeList list;
    CStroke *stroke;
    CAttributes *attrs;
    HRESULT hr;

    CSingle(IInkStrokeDisp *s, IInkDrawingAttributes *a) : stroke(NULL), attrs(NULL), hr(E_INVALIDARG)
    {
        stroke = GetObj<CStroke>(s, IID_CStroke);
        if (a) attrs = GetObj<CAttributes>(a, IID_CAttributes);
        if (!stroke || (a && !attrs)) return;
        if (!list.Reserve(1))
        {
            hr = E_OUTOFMEMORY;
            return;
        }
        list.Append(stroke);
        hr = S_OK;
    }
    ~CSingle()
    {
        if (stroke) stroke->Release();
        if (attrs) attrs->Release();
    }
    const INKPEN *Pen() const { return attrs ? &attrs->m_pen : NULL; }
};

STDMETHODIMP CRenderer::DrawStroke(LONG_PTR hdc, IInkStrokeDisp *stroke, IInkDrawingAttributes *attrs)
{
    if (!stroke) return E_POINTER;
    CSingle single(stroke, attrs);
    return SUCCEEDED(single.hr) ? DrawList((HDC)hdc, &single.list, single.Pen()) : single.hr;
}

STDMETHODIMP CRenderer::Measure(IInkStrokes *strokes, IInkRectangle **rect)
{
    if (!rect) return E_POINTER;
    *rect = NULL;
    if (!strokes) return E_POINTER;
    CStrokes *obj = GetObj<CStrokes>(strokes, IID_CStrokes);
    if (!obj) return E_INVALIDARG;
    HRESULT hr = MeasureList(&obj->m_list, NULL, FALSE, rect);
    obj->Release();
    return hr;
}

STDMETHODIMP CRenderer::MeasureStroke(IInkStrokeDisp *stroke, IInkDrawingAttributes *attrs, IInkRectangle **rect)
{
    if (!rect) return E_POINTER;
    *rect = NULL;
    if (!stroke) return E_POINTER;
    CSingle single(stroke, attrs);
    return SUCCEEDED(single.hr) ? MeasureList(&single.list, single.Pen(), TRUE, rect) : single.hr;
}

STDMETHODIMP CRenderer::PixelToInkSpace(LONG_PTR hdc, LONG *x, LONG *y)
{
    if (!x || !y) return E_POINTER;
    return ConvertPoint((HDC)hdc, TRUE, x, y);
}

STDMETHODIMP CRenderer::InkSpaceToPixel(LONG_PTR hdc, LONG *x, LONG *y)
{
    if (!x || !y) return E_POINTER;
    return ConvertPoint((HDC)hdc, FALSE, x, y);
}

STDMETHODIMP CRenderer::PixelToInkSpaceFromPoints(LONG_PTR hdc, VARIANT *points)
{
    return ConvertPoints((HDC)hdc, TRUE, points);
}

STDMETHODIMP CRenderer::InkSpaceToPixelFromPoints(LONG_PTR hdc, VARIANT *points)
{
    return ConvertPoints((HDC)hdc, FALSE, points);
}

STDMETHODIMP CRenderer::Move(float x, float y)
{
    XFORM xf = { 1.0f, 0.0f, 0.0f, 1.0f, x, y };
    return AppendView(&xf);
}

STDMETHODIMP CRenderer::Rotate(float degrees, float x, float y)
{
    XFORM xf;
    XfRotation(&xf, degrees, x, y);
    return AppendView(&xf);
}

STDMETHODIMP CRenderer::ScaleTransform(float x, float y, VARIANT_BOOL pen)
{
    XFORM xf = { x, 0.0f, 0.0f, y, 0.0f, 0.0f };

    if (x == 0.0f || y == 0.0f) return E_INVALIDARG;
    CLock lock;
    if (!pen) m_pen_scale /= XfPenScale(&xf);
    XfMultiply(&m_view, &m_view, &xf);
    return S_OK;
}
