/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Ink objects: the ink container, its strokes and collections of strokes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "inkobj_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(inkobj);

static const GUID guid_x =        { 0x598a6a8f, 0x52c0, 0x4ba0, { 0x93, 0xaf, 0xaf, 0x35, 0x74, 0x11, 0xa5, 0x61 } };
static const GUID guid_y =        { 0xb53f9f75, 0x04e0, 0x4498, { 0xa7, 0xee, 0xc3, 0x0d, 0xbb, 0x5a, 0x90, 0x11 } };
static const GUID guid_pressure = { 0x7307502d, 0xf9f4, 0x4e18, { 0xb3, 0xf2, 0x2c, 0xe1, 0xb1, 0xa3, 0x61, 0x0c } };

/* Two coordinates in units of 0.01 mm */
static const PACKETPROP default_packet[2] =
{
    { guid_x, LONG_MIN, LONG_MAX, TPMU_Centimeters, 1000.0f },
    { guid_y, LONG_MIN, LONG_MAX, TPMU_Centimeters, 1000.0f },
};

/* The first bytes of a packet description in binary form; one PACKETPROP for each value of a packet follows */
struct PACKETDESC
{
    float ScaleX, ScaleY;
    ULONG Count;
};
#define MAX_PACKET_VALUES 32

#define NOT_IMPLEMENTED(out) \
    FIXME_ONCE(); \
    if (!(out)) return E_POINTER

static HRESULT NoVariant(VARIANT *v)
{
    if (!v) return E_POINTER;
    VariantInit(v);
    return E_NOTIMPL;
}

/*
 * List of strokes
 */

BOOL CStrokeList::Reserve(LONG more)
{
    if (more <= m_size - m_count) return TRUE;
    if (more > 0x01000000 - m_count) return FALSE;

    LONG size = max(m_count + more, min(m_size * 2, 0x01000000));
    void *items = m_items ? HeapReAlloc(GetProcessHeap(), 0, m_items, size * sizeof(*m_items))
                          : HeapAlloc(GetProcessHeap(), 0, size * sizeof(*m_items));
    if (!items) return FALSE;
    m_items = (CStroke **)items;
    m_size = size;
    return TRUE;
}

LONG CStrokeList::Find(const CStroke *stroke) const
{
    for (LONG i = 0; i < m_count; i++)
    {
        if (m_items[i] == stroke) return i;
    }
    return -1;
}

void CStrokeList::RemoveAt(LONG index)
{
    m_count--;
    memmove(&m_items[index], &m_items[index + 1], (m_count - index) * sizeof(*m_items));
}

/* The right and the lower side are the first ones outside */
static BOOL BoxFromSides(const double *sides, RECT *box)
{
    return RoundToLong(sides[0], &box->left) && RoundToLong(sides[1], &box->top) &&
           RoundToLong(sides[2] + 1, &box->right) && RoundToLong(sides[3] + 1, &box->bottom);
}

/* The strokes that were deleted from the ink stay in a collection, but nothing is done with them */
static HRESULT ListBox(const CStrokeList *list, InkBoundingBoxMode mode, IInkRectangle **rect)
{
    RECT box = { 0, 0, 0, 0 };
    double sides[4];
    BOOL any = FALSE;

    if (!rect) return E_POINTER;
    {
        CLock lock;
        for (LONG i = 0; i < list->m_count; i++)
        {
            if (!list->m_items[i]->m_deleted) list->m_items[i]->AddBounds(mode, &any, sides);
        }
    }
    if (any && !BoxFromSides(sides, &box)) return E_INVALIDARG;
    return NewRectangle(&box, rect);
}

/* One axis of a rectangle without the room for the pen; at least one unit, in the middle, is left */
static void FitAxis(double low, double high, double before, double after, double *from, double *to)
{
    *from = min(low, high) + before;
    *to = max(low, high) - after;
    if (*to - *from < 1.0)
    {
        *from = floor((*from + *to) / 2);
        *to = *from + 1.0;
    }
}

/* Where the points go when they are fitted into the rectangle, with the pen that has the outer box */
static HRESULT ReadFit(const double *points, const double *outer, IInkRectangle *rect, FIT *fit)
{
    RECT to;

    if (!rect) return E_POINTER;
    HRESULT hr = rect->GetRectangle(&to.top, &to.left, &to.bottom, &to.right);
    if (FAILED(hr)) return hr;
    memcpy(fit->from, points, sizeof(fit->from));
    FitAxis(to.left, to.right, points[0] - outer[0], outer[2] - points[2], &fit->to[0], &fit->to[2]);
    FitAxis(to.top, to.bottom, points[1] - outer[1], outer[3] - points[3], &fit->to[1], &fit->to[3]);
    fit->pen_scale = 1.0;
    return S_OK;
}

static HRESULT FitList(const CStrokeList *list, IInkRectangle *rect, FIT *fit)
{
    double points[4] = { 0, 0, 0, 0 }, outer[4] = { 0, 0, 0, 0 };
    BOOL any_points = FALSE, any_outer = FALSE;
    {
        CLock lock;
        for (LONG i = 0; i < list->m_count; i++)
        {
            if (list->m_items[i]->m_deleted) continue;
            list->m_items[i]->AddBounds(IBBM_PointsOnly, &any_points, points);
            list->m_items[i]->AddBounds(IBBM_Default, &any_outer, outer);
        }
    }
    return ReadFit(points, outer, rect, fit);
}

/*
 * Stroke
 */

CStroke::CStroke(CInk *ink, LONG id) : m_ink(ink), m_id(id), m_pressure(-1), m_pen_scale(1.0)
{
    m_refs = 0; /* the ink object owns the stroke */
}

CStroke::~CStroke()
{
    HeapFree(GetProcessHeap(), 0, m_data);
    HeapFree(GetProcessHeap(), 0, m_desc);
    if (m_attrs) m_attrs->Release();
    if (m_props) m_props->Release();
}

STDMETHODIMP_(ULONG) CStroke::AddRef()
{
    CLock lock;
    if (!m_refs) m_ink->AddRef();
    return ++m_refs;
}

STDMETHODIMP_(ULONG) CStroke::Release()
{
    CInk *ink = NULL;
    ULONG refs;
    {
        CLock lock;
        refs = --m_refs;
        if (!refs)
        {
            ink = m_ink;
            if (m_deleted) delete this;
        }
    }
    if (ink) ink->Release();
    return refs;
}

HRESULT CStroke::Init(LONG count, LONG values, const PACKETPROP *desc, const LONG *data)
{
    m_count = count;
    m_values = values;
    m_data = (LONG *)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)count * values * sizeof(LONG));
    m_desc = (PACKETPROP *)HeapAlloc(GetProcessHeap(), 0, values * sizeof(*desc));
    if (!m_attrs) m_attrs = new CAttributes;
    m_props = new CProperties;
    if (!m_data || !m_desc || !m_attrs || !m_attrs->IsValid() || !m_props) return E_OUTOFMEMORY;
    memcpy(m_data, data, (SIZE_T)count * values * sizeof(LONG));
    memcpy(m_desc, desc, values * sizeof(*desc));

    m_x = m_y = -1;
    for (LONG i = 0; i < values; i++)
    {
        if (IsEqualGUID(desc[i].Guid, guid_x)) m_x = i;
        else if (IsEqualGUID(desc[i].Guid, guid_y)) m_y = i;
        else if (IsEqualGUID(desc[i].Guid, guid_pressure)) m_pressure = i;
    }
    return m_x >= 0 && m_y >= 0 ? S_OK : E_INVALIDARG;
}

CStroke *CStroke::Copy(CInk *ink, LONG id) const
{
    CStroke *copy = new CStroke(ink, id);

    if (!copy) return NULL;
    copy->m_attrs = m_attrs->Copy();
    copy->m_pen_scale = m_pen_scale;
    copy->m_attrs_given = m_attrs_given;
    if (copy->m_attrs && SUCCEEDED(copy->Init(m_count, m_values, m_desc, m_data)) && SUCCEEDED(copy->m_props->CopyFrom(m_props)))
        return copy;
    delete copy;
    return NULL;
}

/* Widens the box (left, top, right, bottom) so that it holds the points and, but for IBBM_PointsOnly, the pen */
void CStroke::AddBounds(InkBoundingBoxMode mode, BOOL *any, double *box) const
{
    double half_x = 0, half_y = 0;

    if (mode != IBBM_PointsOnly) PenHalf(&m_attrs->m_pen, m_pen_scale, &half_x, &half_y);
    for (LONG i = 0; i < m_count; i++)
    {
        const LONG *packet = &m_data[(SIZE_T)i * m_values];
        double x = packet[m_x], y = packet[m_y];
        if (!*any || x - half_x < box[0]) box[0] = x - half_x;
        if (!*any || y - half_y < box[1]) box[1] = y - half_y;
        if (!*any || x + half_x > box[2]) box[2] = x + half_x;
        if (!*any || y + half_y > box[3]) box[3] = y + half_y;
        *any = TRUE;
    }
}

/* Rounded; what does not fit into a LONG becomes LONG_MIN. FALSE without a change for what is no finite number. */
static BOOL ToCoordinate(double v, LONG *out)
{
    if (!(fabs(v) <= DBL_MAX)) return FALSE;
#ifdef _WIN64
    /* The 64-bit version rounds a float: this decides what the middle between two numbers is */
    if (fabs(v) < 8388608.0) v = (float)v;
#endif
    if (!RoundToLong(v, out)) *out = LONG_MIN;
    return TRUE;
}

static BOOL TransformPoint(const XFORM *xf, LONG *x, LONG *y)
{
    double px = *x, py = *y;

    return ToCoordinate(px * xf->eM11 + py * xf->eM21 + xf->eDx, x) && ToCoordinate(px * xf->eM12 + py * xf->eM22 + xf->eDy, y);
}

/* A pen stays within a LONG: whatever would make a larger one is refused before it changes a stroke */
BOOL CStroke::CanScalePen(double by) const
{
    double scale = m_pen_scale * by;
    return IsValidElement(scale) && max(m_attrs->m_pen.Width, m_attrs->m_pen.Height) * scale <= LONG_MAX;
}

/* Whether the transform can be applied: a list of strokes is transformed as a whole or not at all */
HRESULT CStroke::CheckTransform(const XFORM *xf, BOOL pen) const
{
    if (m_deleted) return TPC_E_INVALID_STROKE;
    if (pen && !CanScalePen(XfPenScale(xf))) return E_INVALIDARG;
    for (LONG i = 0; i < m_count; i++)
    {
        LONG x = m_data[(SIZE_T)i * m_values + m_x], y = m_data[(SIZE_T)i * m_values + m_y];
        if (!TransformPoint(xf, &x, &y)) return E_INVALIDARG;
    }
    return S_OK;
}

void CStroke::ApplyTransform(const XFORM *xf, BOOL pen)
{
    for (LONG i = 0; i < m_count; i++) TransformPoint(xf, &m_data[(SIZE_T)i * m_values + m_x], &m_data[(SIZE_T)i * m_values + m_y]);
    if (pen) m_pen_scale *= XfPenScale(xf);
    m_ink->m_dirty = TRUE;
}

static double FitCoordinate(const FIT *fit, int axis, LONG v)
{
    double length = fit->from[axis + 2] - fit->from[axis];
    return fit->to[axis] + (length ? (v - fit->from[axis]) * (fit->to[axis + 2] - fit->to[axis]) / length : 0.0);
}

void CStroke::ApplyFit(const FIT *fit)
{
    for (LONG i = 0; i < m_count; i++)
    {
        LONG *packet = &m_data[(SIZE_T)i * m_values];
        ToCoordinate(FitCoordinate(fit, 0, packet[m_x]), &packet[m_x]);
        ToCoordinate(FitCoordinate(fit, 1, packet[m_y]), &packet[m_y]);
    }
    m_pen_scale *= fit->pen_scale;
    m_ink->m_dirty = TRUE;
}

HRESULT CStroke::DoTransform(const XFORM *xf, BOOL pen)
{
    CLock lock;
    HRESULT hr = CheckTransform(xf, pen);
    if (SUCCEEDED(hr)) ApplyTransform(xf, pen);
    return hr;
}

STDMETHODIMP CStroke::get_Id(LONG *id)
{
    if (!id) return E_POINTER;
    *id = m_id;
    return S_OK;
}

STDMETHODIMP CStroke::get_DrawingAttributes(IInkDrawingAttributes **attrs)
{
    if (!attrs) return E_POINTER;
    *attrs = NULL;
    CLock lock;
    if (m_deleted) return TPC_E_INVALID_STROKE;
    if (!m_attrs_given && m_pen_scale != 1.0)
    {
        BOOL ball = m_attrs->m_pen.PenTip == IPT_Ball;
        m_attrs->m_pen.Width = (float)(m_attrs->m_pen.Width * m_pen_scale);
        m_attrs->m_pen.Height = ball ? m_attrs->m_pen.Width : (float)(m_attrs->m_pen.Height * m_pen_scale);
        m_pen_scale = 1.0;
        m_attrs_given = TRUE;
    }
    *attrs = m_attrs;
    m_attrs->AddRef();
    return S_OK;
}

/* The stroke uses the object itself: a change of it changes the stroke */
STDMETHODIMP CStroke::putref_DrawingAttributes(IInkDrawingAttributes *attrs)
{
    if (!attrs) return E_POINTER;
    CAttributes *obj = GetObj<CAttributes>(attrs, IID_CAttributes);
    if (!obj) return E_INVALIDARG;
    HRESULT hr = SetAttributes(obj, TRUE);
    obj->Release();
    return hr;
}

HRESULT CStroke::SetAttributes(CAttributes *attrs, BOOL given)
{
    CLock lock;
    if (m_deleted) return TPC_E_INVALID_STROKE;
    attrs->AddRef();
    m_attrs->Release();
    m_attrs = attrs;
    m_attrs_given = given;
    m_pen_scale = 1.0;
    m_ink->m_dirty = TRUE;
    return S_OK;
}

STDMETHODIMP CStroke::get_Ink(IInkDisp **ink)
{
    if (!ink) return E_POINTER;
    *ink = m_ink;
    m_ink->AddRef();
    return S_OK;
}

STDMETHODIMP CStroke::get_ExtendedProperties(IInkExtendedProperties **props)
{
    if (!props) return E_POINTER;
    *props = m_props;
    m_props->AddRef();
    return S_OK;
}

STDMETHODIMP CStroke::get_PacketCount(LONG *count)
{
    if (!count) return E_POINTER;
    CLock lock;
    *count = m_deleted ? 0 : m_count;
    return m_deleted ? TPC_E_INVALID_STROKE : S_OK;
}

STDMETHODIMP CStroke::get_PacketSize(LONG *size)
{
    if (!size) return E_POINTER;
    CLock lock;
    *size = m_deleted ? 0 : m_values * sizeof(LONG);
    return m_deleted ? TPC_E_INVALID_STROKE : S_OK;
}

STDMETHODIMP CStroke::get_PacketDescription(VARIANT *description)
{
    BSTR *names;

    if (!description) return E_POINTER;
    VariantInit(description);
    SAFEARRAY *array = SafeArrayCreateVector(VT_BSTR, 0, m_values);
    if (!array) return E_OUTOFMEMORY;
    SafeArrayAccessData(array, (void **)&names);
    for (LONG i = 0; i < m_values; i++)
    {
        WCHAR string[39];
        StringFromGUID2(m_desc[i].Guid, string, ARRAY_SIZE(string));
        names[i] = SysAllocString(string);
        if (!names[i])
        {
            SafeArrayUnaccessData(array);
            SafeArrayDestroy(array);
            return E_OUTOFMEMORY;
        }
    }
    SafeArrayUnaccessData(array);
    V_VT(description) = VT_ARRAY | VT_BSTR;
    V_ARRAY(description) = array;
    return S_OK;
}

STDMETHODIMP CStroke::get_Deleted(VARIANT_BOOL *deleted)
{
    if (!deleted) return E_POINTER;
    *deleted = m_deleted ? VARIANT_TRUE : VARIANT_FALSE;
    return S_OK;
}

/* The modes with a fitted curve use the straight lines: there is no curve */
STDMETHODIMP CStroke::GetBoundingBox(InkBoundingBoxMode mode, IInkRectangle **rect)
{
    double sides[4];
    BOOL any = FALSE;
    RECT box;

    if (!rect) return E_POINTER;
    *rect = NULL;
    {
        CLock lock;
        if (m_deleted) return TPC_E_INVALID_STROKE;
        AddBounds(mode, &any, sides);
    }
    return BoxFromSides(sides, &box) ? NewRectangle(&box, rect) : E_INVALIDARG;
}

HRESULT CStroke::FindValue(BSTR name, LONG *place) const
{
    GUID guid;
    HRESULT hr = GuidFromBstr(name, &guid);
    if (FAILED(hr)) return hr;
    for (LONG i = 0; i < m_values; i++)
    {
        if (IsEqualGUID(m_desc[i].Guid, guid))
        {
            *place = i;
            return S_OK;
        }
    }
    return E_INVALIDARG;
}

/* A count of -1 stands for all packets that follow */
HRESULT CStroke::CheckRange(LONG index, LONG *count) const
{
    if (index < 0 || index >= m_count || *count < ISC_AllElements || !*count) return E_INVALIDARG;
    if (*count == ISC_AllElements || *count > m_count - index) *count = m_count - index;
    return S_OK;
}

HRESULT CStroke::GetValues(LONG index, LONG count, const LONG *places, LONG places_count, VARIANT *out) const
{
    LONG *values;

    if (!out) return E_POINTER;
    VariantInit(out);
    if (m_deleted) return TPC_E_INVALID_STROKE;
    HRESULT hr = CheckRange(index, &count);
    if (FAILED(hr)) return hr;
    SAFEARRAY *array = SafeArrayCreateVector(VT_I4, 0, count * places_count);
    if (!array) return E_OUTOFMEMORY;
    SafeArrayAccessData(array, (void **)&values);
    {
        CLock lock;
        for (LONG i = 0; i < count; i++)
        {
            const LONG *packet = &m_data[(SIZE_T)(index + i) * m_values];
            for (LONG j = 0; j < places_count; j++) *values++ = packet[places ? places[j] : j];
        }
    }
    SafeArrayUnaccessData(array);
    V_VT(out) = VT_ARRAY | VT_I4;
    V_ARRAY(out) = array;
    return S_OK;
}

STDMETHODIMP CStroke::GetPacketDescriptionPropertyMetrics(BSTR name, LONG *min, LONG *max, TabletPropertyMetricUnit *units, float *resolution)
{
    LONG place;

    if (!min || !max || !units || !resolution) return E_POINTER;
    HRESULT hr = FindValue(name, &place);
    if (FAILED(hr)) return hr;
    *min = m_desc[place].Min;
    *max = m_desc[place].Max;
    *units = (TabletPropertyMetricUnit)m_desc[place].Units;
    *resolution = m_desc[place].Resolution;
    return S_OK;
}

STDMETHODIMP CStroke::GetPoints(LONG index, LONG count, VARIANT *points)
{
    LONG places[2] = { m_x, m_y };
    return GetValues(index, count, places, 2, points);
}

STDMETHODIMP CStroke::SetPoints(VARIANT points, LONG index, LONG count, LONG *set)
{
    LONG lower, upper, *values;

    if (!set) return E_POINTER;
    SAFEARRAY *array = VariantArray(&points, VT_I4);
    if (!array) return E_INVALIDARG;
    HRESULT hr = CheckRange(index, &count);
    if (FAILED(hr)) return hr;
    SafeArrayGetLBound(array, 1, &lower);
    SafeArrayGetUBound(array, 1, &upper);
    LONGLONG given = (LONGLONG)upper - lower + 1;
    if (given < 2 || given & 1) return E_INVALIDARG;
    count = (LONG)min((LONGLONG)count, given / 2);

    hr = SafeArrayAccessData(array, (void **)&values);
    if (FAILED(hr)) return hr;
    {
        CLock lock;
        if (m_deleted)
        {
            hr = TPC_E_INVALID_STROKE;
        }
        else
        {
            for (LONG i = 0; i < count; i++)
            {
                LONG *packet = &m_data[(SIZE_T)(index + i) * m_values];
                packet[m_x] = values[2 * i];
                packet[m_y] = values[2 * i + 1];
            }
            m_ink->m_dirty = TRUE;
            *set = count;
        }
    }
    SafeArrayUnaccessData(array);
    return hr;
}

STDMETHODIMP CStroke::GetPacketData(LONG index, LONG count, VARIANT *data)
{
    return GetValues(index, count, NULL, m_values, data);
}

STDMETHODIMP CStroke::GetPacketValuesByProperty(BSTR name, LONG index, LONG count, VARIANT *values)
{
    LONG place;

    if (!values) return E_POINTER;
    VariantInit(values);
    HRESULT hr = FindValue(name, &place);
    return SUCCEEDED(hr) ? GetValues(index, count, &place, 1, values) : hr;
}

STDMETHODIMP CStroke::SetPacketValuesByProperty(BSTR name, VARIANT values, LONG index, LONG count, LONG *set)
{
    LONG place, lower, upper, *data;

    if (!set) return E_POINTER;
    *set = 0;
    HRESULT hr = FindValue(name, &place);
    if (FAILED(hr)) return hr;
    SAFEARRAY *array = VariantArray(&values, VT_I4);
    if (!array) return E_INVALIDARG;
    hr = CheckRange(index, &count);
    if (FAILED(hr)) return hr;
    SafeArrayGetLBound(array, 1, &lower);
    SafeArrayGetUBound(array, 1, &upper);
    count = (LONG)min((LONGLONG)count, (LONGLONG)upper - lower + 1);
    if (count < 1) return E_INVALIDARG;

    hr = SafeArrayAccessData(array, (void **)&data);
    if (FAILED(hr)) return hr;
    /* The range in the description is that of the tablet: other numbers are taken as well */
    {
        CLock lock;
        if (m_deleted)
        {
            hr = TPC_E_INVALID_STROKE;
        }
        else
        {
            for (LONG i = 0; i < count; i++) m_data[(SIZE_T)(index + i) * m_values + place] = data[i];
            m_ink->m_dirty = TRUE;
            *set = count;
        }
    }
    SafeArrayUnaccessData(array);
    return hr;
}

STDMETHODIMP CStroke::Transform(IInkTransform *transform, VARIANT_BOOL pen)
{
    XFORM xf;

    if (!transform) return E_POINTER;
    HRESULT hr = ReadTransform(transform, &xf);
    if (FAILED(hr)) return hr;
    return XfIsValid(&xf) ? DoTransform(&xf, pen) : E_INVALIDARG;
}

/* The points and the pen around them get the size of the rectangle; the pen keeps its width */
STDMETHODIMP CStroke::ScaleToRectangle(IInkRectangle *rect)
{
    double points[4], outer[4];
    BOOL any_points = FALSE, any_outer = FALSE;
    FIT fit;
    {
        CLock lock;
        if (m_deleted) return TPC_E_INVALID_STROKE;
        AddBounds(IBBM_PointsOnly, &any_points, points);
        AddBounds(IBBM_Default, &any_outer, outer);
    }
    HRESULT hr = ReadFit(points, outer, rect, &fit);
    if (FAILED(hr)) return hr;
    CLock lock;
    ApplyFit(&fit);
    return S_OK;
}

STDMETHODIMP CStroke::Move(float x, float y)
{
    XFORM xf = { 1.0f, 0.0f, 0.0f, 1.0f, x, y };
    return DoTransform(&xf, FALSE);
}

STDMETHODIMP CStroke::Rotate(float degrees, float x, float y)
{
    XFORM xf;
    XfRotation(&xf, degrees, x, y);
    return DoTransform(&xf, FALSE);
}

STDMETHODIMP CStroke::Shear(float x, float y)
{
    XFORM xf = { 1.0f, x, y, 1.0f, 0.0f, 0.0f };
    if (x * y == 1.0f) return E_INVALIDARG;
    return DoTransform(&xf, FALSE);
}

STDMETHODIMP CStroke::ScaleTransform(float x, float y)
{
    XFORM xf = { x, 0.0f, 0.0f, y, 0.0f, 0.0f };
    return DoTransform(&xf, FALSE);
}

STDMETHODIMP CStroke::get_BezierPoints(VARIANT *points) { FIXME_ONCE(); return NoVariant(points); }
STDMETHODIMP CStroke::get_PolylineCusps(VARIANT *cusps) { FIXME_ONCE(); return NoVariant(cusps); }
STDMETHODIMP CStroke::get_BezierCusps(VARIANT *cusps) { FIXME_ONCE(); return NoVariant(cusps); }
STDMETHODIMP CStroke::get_SelfIntersections(VARIANT *intersections) { FIXME_ONCE(); return NoVariant(intersections); }
STDMETHODIMP CStroke::FindIntersections(IInkStrokes *, VARIANT *intersections) { FIXME_ONCE(); return NoVariant(intersections); }
STDMETHODIMP CStroke::GetRectangleIntersections(IInkRectangle *, VARIANT *intersections) { FIXME_ONCE(); return NoVariant(intersections); }
STDMETHODIMP CStroke::GetFlattenedBezierPoints(LONG, VARIANT *points) { FIXME_ONCE(); return NoVariant(points); }
STDMETHODIMP CStroke::Clip(IInkRectangle *) { FIXME_ONCE(); return E_NOTIMPL; }

STDMETHODIMP CStroke::HitTestCircle(LONG, LONG, float, VARIANT_BOOL *hit)
{
    NOT_IMPLEMENTED(hit);
    *hit = VARIANT_FALSE;
    return E_NOTIMPL;
}

STDMETHODIMP CStroke::NearestPoint(LONG, LONG, float *distance, float *point)
{
    NOT_IMPLEMENTED(point);
    if (distance) *distance = 0.0f;
    *point = 0.0f;
    return E_NOTIMPL;
}

STDMETHODIMP CStroke::Split(float, IInkStrokeDisp **stroke)
{
    NOT_IMPLEMENTED(stroke);
    *stroke = NULL;
    return E_NOTIMPL;
}

/*
 * Collection of strokes
 */

CStrokes::CStrokes(CInk *ink) : m_ink(ink)
{
    m_ink->AddRef();
}

CStrokes::~CStrokes()
{
    for (LONG i = 0; i < m_list.m_count; i++) m_list.m_items[i]->Release();
    m_ink->Release();
}

/* Adds the strokes that are not in the collection yet */
HRESULT CStrokes::AddList(const CStrokeList *list)
{
    CLock lock;
    LONG old = m_list.m_count;

    if (!m_list.Reserve(list->m_count)) return E_OUTOFMEMORY;
    for (LONG i = 0; i < list->m_count; i++)
    {
        if (old && m_list.Find(list->m_items[i]) >= 0) continue;
        list->m_items[i]->AddRef();
        m_list.Append(list->m_items[i]);
    }
    return S_OK;
}

STDMETHODIMP CStrokes::get_Count(LONG *count)
{
    if (!count) return E_POINTER;
    *count = m_list.m_count;
    return S_OK;
}

STDMETHODIMP CStrokes::get__NewEnum(IUnknown **e)
{
    NOT_IMPLEMENTED(e);
    *e = NULL;
    return E_NOTIMPL;
}

STDMETHODIMP CStrokes::get_Ink(IInkDisp **ink)
{
    if (!ink) return E_POINTER;
    *ink = m_ink;
    m_ink->AddRef();
    return S_OK;
}

/* There is no recognizer, so no collection ever has a result */
STDMETHODIMP CStrokes::get_RecognitionResult(IInkRecognitionResult **result)
{
    if (!result) return E_POINTER;
    *result = NULL;
    return S_OK;
}

STDMETHODIMP CStrokes::RemoveRecognitionResult()
{
    return S_OK;
}

STDMETHODIMP CStrokes::ToString(BSTR *string)
{
    NOT_IMPLEMENTED(string);
    *string = NULL;
    return E_NOTIMPL;
}

STDMETHODIMP CStrokes::Item(LONG index, IInkStrokeDisp **stroke)
{
    if (!stroke) return E_POINTER;
    *stroke = NULL;
    CLock lock;
    if (index < 0 || index >= m_list.m_count) return E_INVALIDARG;
    *stroke = m_list.m_items[index];
    (*stroke)->AddRef();
    return S_OK;
}

STDMETHODIMP CStrokes::Add(IInkStrokeDisp *stroke)
{
    if (!stroke) return E_POINTER;
    CStroke *obj = GetObj<CStroke>(stroke, IID_CStroke);
    if (!obj) return E_INVALIDARG;

    CLock lock;
    HRESULT hr = S_OK;
    if (obj->m_ink != m_ink) hr = E_INK_MISMATCHED_INK_OBJECT;
    else if (m_list.Find(obj) >= 0) hr = S_OK;
    else if (!m_list.Reserve(1)) hr = E_OUTOFMEMORY;
    else
    {
        m_list.Append(obj); /* with the reference */
        return S_OK;
    }
    obj->Release();
    return hr;
}

STDMETHODIMP CStrokes::AddStrokes(IInkStrokes *strokes)
{
    if (!strokes) return E_POINTER;
    CStrokes *obj = GetObj<CStrokes>(strokes, IID_CStrokes);
    if (!obj) return E_INVALIDARG;
    HRESULT hr = obj->m_ink != m_ink ? E_INK_MISMATCHED_INK_OBJECT : obj == this ? S_OK : AddList(&obj->m_list);
    obj->Release();
    return hr;
}

STDMETHODIMP CStrokes::Remove(IInkStrokeDisp *stroke)
{
    if (!stroke) return E_POINTER;
    CStroke *obj = GetObj<CStroke>(stroke, IID_CStroke);
    if (!obj) return E_INVALIDARG;

    HRESULT hr = obj->m_ink == m_ink ? S_OK : E_INK_MISMATCHED_INK_OBJECT;
    LONG index;
    {
        CLock lock;
        index = m_list.Find(obj);
        if (index >= 0) m_list.RemoveAt(index);
    }
    if (index >= 0) obj->Release(); /* the one of the collection */
    obj->Release();
    return hr;
}

STDMETHODIMP CStrokes::RemoveStrokes(IInkStrokes *strokes)
{
    if (!strokes) return E_POINTER;
    CStrokes *obj = GetObj<CStrokes>(strokes, IID_CStrokes);
    if (!obj) return E_INVALIDARG;

    HRESULT hr = obj->m_ink == m_ink ? S_OK : E_INK_MISMATCHED_INK_OBJECT;
    if (SUCCEEDED(hr))
    {
        CLock lock;
        for (LONG i = m_list.m_count - 1; i >= 0; i--)
        {
            CStroke *stroke = m_list.m_items[i];
            if (obj != this && obj->m_list.Find(stroke) < 0) continue;
            m_list.RemoveAt(i);
            stroke->Release(); /* the collection holds the ink object, which does not go away here */
        }
    }
    obj->Release();
    return hr;
}

STDMETHODIMP CStrokes::ModifyDrawingAttributes(IInkDrawingAttributes *attrs)
{
    if (!attrs) return E_POINTER;
    CAttributes *obj = GetObj<CAttributes>(attrs, IID_CAttributes);
    if (!obj) return E_INVALIDARG;
    HRESULT hr = S_OK;
    {
        CLock lock;
        for (LONG i = 0; i < m_list.m_count && SUCCEEDED(hr); i++)
        {
            if (m_list.m_items[i]->m_deleted) continue;
            CAttributes *copy = obj->Copy(); /* one for each stroke */
            hr = copy ? m_list.m_items[i]->SetAttributes(copy, FALSE) : E_OUTOFMEMORY;
            if (copy) copy->Release();
        }
    }
    obj->Release();
    return hr;
}

STDMETHODIMP CStrokes::GetBoundingBox(InkBoundingBoxMode mode, IInkRectangle **rect)
{
    return ListBox(&m_list, mode, rect);
}

/* All strokes or none; those that were deleted do not count */
HRESULT CStrokes::DoTransform(const XFORM *xf, BOOL pen)
{
    CLock lock;
    HRESULT hr = S_OK;

    for (LONG i = 0; i < m_list.m_count && SUCCEEDED(hr); i++)
    {
        if (!m_list.m_items[i]->m_deleted) hr = m_list.m_items[i]->CheckTransform(xf, pen);
    }
    for (LONG i = 0; i < m_list.m_count && SUCCEEDED(hr); i++)
    {
        if (!m_list.m_items[i]->m_deleted) m_list.m_items[i]->ApplyTransform(xf, pen);
    }
    return hr;
}

STDMETHODIMP CStrokes::Transform(IInkTransform *transform, VARIANT_BOOL pen)
{
    XFORM xf;

    if (!transform) return E_POINTER;
    HRESULT hr = ReadTransform(transform, &xf);
    if (FAILED(hr)) return hr;
    return XfIsValid(&xf) ? DoTransform(&xf, pen) : E_INVALIDARG;
}

STDMETHODIMP CStrokes::ScaleToRectangle(IInkRectangle *rect)
{
    FIT fit;
    HRESULT hr = FitList(&m_list, rect, &fit);
    if (FAILED(hr)) return hr;

    CLock lock;
    for (LONG i = 0; i < m_list.m_count; i++)
    {
        if (!m_list.m_items[i]->m_deleted) m_list.m_items[i]->ApplyFit(&fit);
    }
    return S_OK;
}

STDMETHODIMP CStrokes::Move(float x, float y)
{
    XFORM xf = { 1.0f, 0.0f, 0.0f, 1.0f, x, y };
    return DoTransform(&xf, FALSE);
}

STDMETHODIMP CStrokes::Rotate(float degrees, float x, float y)
{
    XFORM xf;
    XfRotation(&xf, degrees, x, y);
    return DoTransform(&xf, FALSE);
}

STDMETHODIMP CStrokes::Shear(float x, float y)
{
    XFORM xf = { 1.0f, x, y, 1.0f, 0.0f, 0.0f };
    if (x * y == 1.0f) return E_INVALIDARG;
    return DoTransform(&xf, FALSE);
}

STDMETHODIMP CStrokes::ScaleTransform(float x, float y)
{
    XFORM xf = { x, 0.0f, 0.0f, y, 0.0f, 0.0f };
    return DoTransform(&xf, FALSE);
}

STDMETHODIMP CStrokes::Clip(IInkRectangle *)
{
    FIXME_ONCE();
    return E_NOTIMPL;
}

/*
 * Ink container
 */

CInk::CInk() : m_next_id(1)
{
    m_props = new CProperties;
}

/* No caller holds a stroke any more, or the stroke would hold this object */
CInk::~CInk()
{
    for (LONG i = 0; i < m_list.m_count; i++) delete m_list.m_items[i];
    if (m_props) m_props->Release();
}

/* Appends copies of the strokes: all of them or none. Strokes that were deleted are left out. */
HRESULT CInk::CopyStrokes(const CStrokeList *list, BOOL keep_ids)
{
    CLock lock;
    LONG old = m_list.m_count, count = list->m_count, old_id = m_next_id;

    if (!m_list.Reserve(count)) return E_OUTOFMEMORY;
    for (LONG i = 0; i < count; i++)
    {
        const CStroke *from = list->m_items[i];
        if (from->m_deleted) continue;
        CStroke *stroke = from->Copy(this, keep_ids ? from->m_id : m_next_id++);
        if (!stroke)
        {
            while (m_list.m_count > old) delete m_list.m_items[--m_list.m_count];
            m_next_id = old_id;
            return E_OUTOFMEMORY;
        }
        m_list.Append(stroke);
    }
    return S_OK;
}

/* Takes a stroke out of the ink; with the lock held */
void CInk::Delete(CStroke *stroke)
{
    LONG index = m_list.Find(stroke);
    if (index >= 0) m_list.RemoveAt(index);
    stroke->m_deleted = TRUE;
    m_dirty = TRUE;
    if (!stroke->m_refs) delete stroke;
}

STDMETHODIMP CInk::get_Strokes(IInkStrokes **strokes)
{
    if (!strokes) return E_POINTER;
    *strokes = NULL;
    CStrokes *obj = new CStrokes(this);
    if (!obj) return E_OUTOFMEMORY;
    HRESULT hr = obj->AddList(&m_list);
    if (SUCCEEDED(hr)) *strokes = obj;
    else obj->Release();
    return hr;
}

STDMETHODIMP CInk::get_ExtendedProperties(IInkExtendedProperties **props)
{
    if (!props) return E_POINTER;
    *props = m_props;
    m_props->AddRef();
    return S_OK;
}

STDMETHODIMP CInk::get_Dirty(VARIANT_BOOL *dirty)
{
    if (!dirty) return E_POINTER;
    *dirty = m_dirty ? VARIANT_TRUE : VARIANT_FALSE;
    return S_OK;
}

STDMETHODIMP CInk::put_Dirty(VARIANT_BOOL dirty)
{
    m_dirty = dirty != VARIANT_FALSE;
    return S_OK;
}

STDMETHODIMP CInk::GetBoundingBox(InkBoundingBoxMode mode, IInkRectangle **rect)
{
    return ListBox(&m_list, mode, rect);
}

/* The strokes of a collection, or all of them */
void CInk::DeleteList(const CStrokeList *list)
{
    CLock lock;

    if (!list)
    {
        while (m_list.m_count) Delete(m_list.m_items[m_list.m_count - 1]);
        return;
    }
    for (LONG i = 0; i < list->m_count; i++)
    {
        if (!list->m_items[i]->m_deleted) Delete(list->m_items[i]);
    }
}

STDMETHODIMP CInk::DeleteStrokes(IInkStrokes *strokes)
{
    CStrokes *obj = NULL;
    HRESULT hr = S_OK;

    if (strokes)
    {
        obj = GetObj<CStrokes>(strokes, IID_CStrokes);
        if (!obj) return E_INVALIDARG;
        if (obj->m_ink != this) hr = E_INK_MISMATCHED_INK_OBJECT;
    }
    if (SUCCEEDED(hr)) DeleteList(obj ? &obj->m_list : NULL);
    if (obj) obj->Release();
    return hr;
}

STDMETHODIMP CInk::DeleteStroke(IInkStrokeDisp *stroke)
{
    if (!stroke) return E_POINTER;
    CStroke *obj = GetObj<CStroke>(stroke, IID_CStroke);
    if (!obj) return E_INVALIDARG;

    HRESULT hr = S_OK;
    {
        CLock lock;
        if (obj->m_ink != this) hr = E_INK_MISMATCHED_INK_OBJECT;
        else if (!obj->m_deleted) Delete(obj);
    }
    obj->Release();
    return hr;
}

STDMETHODIMP CInk::ExtractStrokes(IInkStrokes *strokes, InkExtractFlags flags, IInkDisp **ink)
{
    CStrokes *obj = NULL;

    if (!ink) return E_POINTER;
    *ink = NULL;
    if (flags != IEF_CopyFromOriginal && flags != IEF_RemoveFromOriginal) return E_INVALIDARG;
    if (strokes)
    {
        obj = GetObj<CStrokes>(strokes, IID_CStrokes);
        if (!obj) return E_INVALIDARG;
        if (obj->m_ink != this)
        {
            obj->Release();
            return E_INK_MISMATCHED_INK_OBJECT;
        }
    }

    CInk *copy = new CInk;
    HRESULT hr = E_OUTOFMEMORY;
    if (copy && copy->IsValid())
    {
        CLock lock;
        hr = copy->CopyStrokes(obj ? &obj->m_list : &m_list, FALSE);
        copy->m_dirty = TRUE;
        if (SUCCEEDED(hr) && flags == IEF_RemoveFromOriginal) DeleteList(obj ? &obj->m_list : NULL);
    }
    if (SUCCEEDED(hr)) *ink = copy;
    else if (copy) copy->Release();
    if (obj) obj->Release();
    return hr;
}

STDMETHODIMP CInk::Clone(IInkDisp **ink)
{
    if (!ink) return E_POINTER;
    *ink = NULL;
    CInk *copy = new CInk;
    HRESULT hr = copy && copy->IsValid() ? copy->m_props->CopyFrom(m_props) : E_OUTOFMEMORY;
    if (SUCCEEDED(hr))
    {
        CLock lock;
        hr = copy->CopyStrokes(&m_list, TRUE);
        copy->m_next_id = m_next_id;
    }
    if (SUCCEEDED(hr)) *ink = copy;
    else if (copy) copy->Release();
    return hr;
}

STDMETHODIMP CInk::CreateStrokes(VARIANT ids, IInkStrokes **strokes)
{
    LONG lower = 0, upper = -1, *values = NULL;
    SAFEARRAY *array = NULL;

    if (!strokes) return E_POINTER;
    *strokes = NULL;
    if (V_VT(&ids) != VT_EMPTY && V_VT(&ids) != VT_NULL && !(V_VT(&ids) == VT_ERROR && V_ERROR(&ids) == DISP_E_PARAMNOTFOUND))
    {
        array = VariantArray(&ids, VT_I4);
        if (!array) return E_INVALIDARG;
        SafeArrayGetLBound(array, 1, &lower);
        SafeArrayGetUBound(array, 1, &upper);
    }

    CStrokes *obj = new CStrokes(this);
    if (!obj) return E_OUTOFMEMORY;
    HRESULT hr = array ? SafeArrayAccessData(array, (void **)&values) : S_OK;
    if (SUCCEEDED(hr))
    {
        CLock lock;
        for (LONGLONG i = 0; i <= (LONGLONG)upper - lower && SUCCEEDED(hr); i++)
        {
            CStroke *found = NULL;
            for (LONG j = 0; j < m_list.m_count && !found; j++)
            {
                if (m_list.m_items[j]->m_id == values[i]) found = m_list.m_items[j];
            }
            hr = found ? obj->Add(found) : TPC_E_INVALID_STROKE;
        }
    }
    if (values) SafeArrayUnaccessData(array);
    if (SUCCEEDED(hr)) *strokes = obj;
    else obj->Release();
    return hr;
}

/* The box of the strokes with their pens gets the size of the rectangle; the pens of the copies are scaled like the area */
STDMETHODIMP CInk::AddStrokesAtRectangle(IInkStrokes *strokes, IInkRectangle *rect)
{
    double sides[4] = { 0, 0, 0, 0 };
    BOOL any = FALSE;
    RECT to;

    if (!strokes || !rect) return E_POINTER;
    HRESULT hr = rect->GetRectangle(&to.top, &to.left, &to.bottom, &to.right);
    if (FAILED(hr)) return hr;
    if (to.top >= to.bottom || to.left >= to.right) return E_INVALIDARG;
    CStrokes *obj = GetObj<CStrokes>(strokes, IID_CStrokes);
    if (!obj) return E_INVALIDARG;
    {
        CLock lock;
        LONG old = m_list.m_count;
        for (LONG i = 0; i < obj->m_list.m_count; i++)
        {
            if (!obj->m_list.m_items[i]->m_deleted) obj->m_list.m_items[i]->AddBounds(IBBM_Default, &any, sides);
        }
        /* The right and the lower side of a box are the first ones outside */
        FIT fit = { { sides[0], sides[1], sides[2] + 1, sides[3] + 1 },
                    { (double)to.left, (double)to.top, (double)to.right, (double)to.bottom } };
        fit.pen_scale = sqrt((fit.to[2] - fit.to[0]) * (fit.to[3] - fit.to[1]) /
                             ((fit.from[2] - fit.from[0]) * (fit.from[3] - fit.from[1])));
        for (LONG i = 0; i < obj->m_list.m_count && SUCCEEDED(hr); i++)
        {
            const CStroke *stroke = obj->m_list.m_items[i];
            if (!stroke->m_deleted && !stroke->CanScalePen(fit.pen_scale)) hr = E_INVALIDARG;
        }
        if (SUCCEEDED(hr)) hr = CopyStrokes(&obj->m_list, FALSE);
        for (LONG i = old; i < m_list.m_count && SUCCEEDED(hr); i++)
        {
            m_list.m_items[i]->m_attrs_given = FALSE; /* nobody has those of a copy */
            m_list.m_items[i]->ApplyFit(&fit);
        }
    }
    obj->Release();
    return hr;
}

/* The binary description, or two coordinates if the caller describes nothing */
static HRESULT ReadDescription(const VARIANT *description, PACKETPROP *desc, LONG *count)
{
    LONG lower, upper;
    BYTE *bytes;

    memcpy(desc, default_packet, sizeof(default_packet));
    *count = ARRAY_SIZE(default_packet);

    SAFEARRAY *array = VariantArray(description, VT_UI1);
    if (!array)
    {
        if (V_VT(description) == (VT_VARIANT | VT_BYREF) && V_VARIANTREF(description)) description = V_VARIANTREF(description);
        VARTYPE type = V_VT(description);
        return type == VT_EMPTY || type == VT_NULL || type == VT_ERROR ? S_OK : E_INVALIDARG;
    }
    SafeArrayGetLBound(array, 1, &lower);
    SafeArrayGetUBound(array, 1, &upper);
    LONGLONG size = (LONGLONG)upper - lower + 1;
    if (!size) return S_OK;

    HRESULT hr = SafeArrayAccessData(array, (void **)&bytes);
    if (FAILED(hr)) return hr;
    PACKETDESC head;
    hr = E_INVALIDARG;
    if (size >= (LONGLONG)sizeof(head))
    {
        memcpy(&head, bytes, sizeof(head));
        if (head.Count >= 2 && head.Count <= MAX_PACKET_VALUES && size == (LONGLONG)(sizeof(head) + head.Count * sizeof(*desc)))
        {
            memcpy(desc, bytes + sizeof(head), head.Count * sizeof(*desc));
            *count = head.Count;
            hr = S_OK;
        }
    }
    SafeArrayUnaccessData(array);
    return hr;
}

STDMETHODIMP CInk::CreateStroke(VARIANT data, VARIANT description, IInkStrokeDisp **stroke)
{
    PACKETPROP desc[MAX_PACKET_VALUES];
    LONG lower, upper, values, *packets;

    if (!stroke) return E_POINTER;
    *stroke = NULL;
    SAFEARRAY *array = VariantArray(&data, VT_I4);
    if (!array) return E_INVALIDARG;
    HRESULT hr = ReadDescription(&description, desc, &values);
    if (FAILED(hr)) return hr;
    SafeArrayGetLBound(array, 1, &lower);
    SafeArrayGetUBound(array, 1, &upper);
    LONGLONG count = (LONGLONG)upper - lower + 1;
    if (count < values || count % values) return E_INVALIDARG;
    if (count > MAX_STROKE_VALUES) return E_OUTOFMEMORY;

    hr = SafeArrayAccessData(array, (void **)&packets);
    if (FAILED(hr)) return hr;
    {
        CLock lock;
        CStroke *obj = new CStroke(this, m_next_id);
        hr = obj ? obj->Init((LONG)(count / values), values, desc, packets) : E_OUTOFMEMORY;
        if (SUCCEEDED(hr) && !m_list.Reserve(1)) hr = E_OUTOFMEMORY;
        if (SUCCEEDED(hr))
        {
            m_next_id++;
            m_list.Append(obj);
            m_dirty = TRUE;
            obj->AddRef();
            *stroke = obj;
        }
        else if (obj)
        {
            delete obj;
        }
    }
    SafeArrayUnaccessData(array);
    return hr;
}

#define NO_OBJECT(method, args, out) \
    STDMETHODIMP CInk::method args \
    { \
        NOT_IMPLEMENTED(out); \
        *out = NULL; \
        return E_NOTIMPL; \
    }

NO_OBJECT(get_CustomStrokes, (IInkCustomStrokes **strokes), strokes)
NO_OBJECT(ExtractWithRectangle, (IInkRectangle *, InkExtractFlags, IInkDisp **ink), ink)
NO_OBJECT(HitTestCircle, (LONG, LONG, float, IInkStrokes **strokes), strokes)
NO_OBJECT(HitTestWithRectangle, (IInkRectangle *, float, IInkStrokes **strokes), strokes)
NO_OBJECT(ClipboardCopyWithRectangle, (IInkRectangle *, InkClipboardFormats, InkClipboardModes, IDataObject **object), object)
NO_OBJECT(ClipboardCopy, (IInkStrokes *, InkClipboardFormats, InkClipboardModes, IDataObject **object), object)
NO_OBJECT(ClipboardPaste, (LONG, LONG, IDataObject *, IInkStrokes **strokes), strokes)

STDMETHODIMP CInk::Clip(IInkRectangle *) { FIXME_ONCE(); return E_NOTIMPL; }
STDMETHODIMP CInk::Load(VARIANT) { FIXME_ONCE(); return E_NOTIMPL; }
STDMETHODIMP CInk::Save(InkPersistenceFormat, InkPersistenceCompressionMode, VARIANT *data) { FIXME_ONCE(); return NoVariant(data); }

STDMETHODIMP CInk::HitTestWithLasso(VARIANT, float, VARIANT *lasso, IInkStrokes **strokes)
{
    NOT_IMPLEMENTED(strokes);
    if (lasso) VariantInit(lasso);
    *strokes = NULL;
    return E_NOTIMPL;
}

STDMETHODIMP CInk::NearestPoint(LONG, LONG, float *point, float *distance, IInkStrokeDisp **stroke)
{
    NOT_IMPLEMENTED(stroke);
    if (point) *point = 0.0f;
    if (distance) *distance = 0.0f;
    *stroke = NULL;
    return E_NOTIMPL;
}

STDMETHODIMP CInk::CanPaste(IDataObject *, VARIANT_BOOL *can)
{
    NOT_IMPLEMENTED(can);
    *can = VARIANT_FALSE;
    return E_NOTIMPL;
}
