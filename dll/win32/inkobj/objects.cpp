/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Ink objects: extended properties, drawing attributes, rectangle and transform
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "inkobj_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(inkobj);

HRESULT GuidFromBstr(BSTR string, GUID *guid)
{
    /* CLSIDFromString also takes a ProgID, which is no GUID */
    if (!string || string[0] != '{' || FAILED(CLSIDFromString(string, guid))) return CO_E_CLASSSTRING;
    return S_OK;
}

SAFEARRAY *VariantArray(const VARIANT *v, VARTYPE type)
{
    SAFEARRAY *array = NULL;
    UINT size = type == VT_UI1 ? sizeof(BYTE) : sizeof(LONG);

    if (V_VT(v) == (VT_VARIANT | VT_BYREF) && V_VARIANTREF(v)) v = V_VARIANTREF(v);
    if (V_VT(v) == (VT_ARRAY | type)) array = V_ARRAY(v);
    else if (V_VT(v) == (VT_ARRAY | VT_BYREF | type) && V_ARRAYREF(v)) array = *V_ARRAYREF(v);
    return array && SafeArrayGetDim(array) == 1 && SafeArrayGetElemsize(array) == size ? array : NULL;
}

/*
 * Matrices
 */

void XfIdentity(XFORM *m)
{
    m->eM11 = m->eM22 = 1.0f;
    m->eM12 = m->eM21 = m->eDx = m->eDy = 0.0f;
}

BOOL XfIsValid(const XFORM *m)
{
    return IsValidElement(m->eM11) && IsValidElement(m->eM12) && IsValidElement(m->eM21) && IsValidElement(m->eM22) &&
           IsValidElement(m->eDx) && IsValidElement(m->eDy);
}

void XfMultiply(XFORM *m, const XFORM *a, const XFORM *b)
{
    XFORM r;

    r.eM11 = a->eM11 * b->eM11 + a->eM12 * b->eM21;
    r.eM12 = a->eM11 * b->eM12 + a->eM12 * b->eM22;
    r.eM21 = a->eM21 * b->eM11 + a->eM22 * b->eM21;
    r.eM22 = a->eM21 * b->eM12 + a->eM22 * b->eM22;
    r.eDx = a->eDx * b->eM11 + a->eDy * b->eM21 + b->eDx;
    r.eDy = a->eDx * b->eM12 + a->eDy * b->eM22 + b->eDy;
    *m = r;
}

/* Clockwise on a surface whose y axis points down */
void XfRotation(XFORM *m, float degrees, float x, float y)
{
    double a = fmod((double)degrees, 360.0) * 3.14159265358979323846 / 180.0;
    double c = cos(a), s = sin(a);

    m->eM11 = (float)c;
    m->eM12 = (float)s;
    m->eM21 = (float)-s;
    m->eM22 = (float)c;
    m->eDx = (float)(x - x * c + y * s);
    m->eDy = (float)(y - x * s - y * c);
}

static double XfDeterminant(const XFORM *m)
{
    return (double)m->eM11 * m->eM22 - (double)m->eM12 * m->eM21;
}

BOOL XfInvert(XFORM *m, const XFORM *a)
{
    double det = XfDeterminant(a);
    XFORM r;

    if (!(fabs(det) > 0.0)) return FALSE;
    r.eM11 = (float)(a->eM22 / det);
    r.eM12 = (float)(-a->eM12 / det);
    r.eM21 = (float)(-a->eM21 / det);
    r.eM22 = (float)(a->eM11 / det);
    r.eDx = (float)(((double)a->eM21 * a->eDy - (double)a->eM22 * a->eDx) / det);
    r.eDy = (float)(((double)a->eM12 * a->eDx - (double)a->eM11 * a->eDy) / det);
    *m = r;
    return TRUE;
}

double XfPenScale(const XFORM *m)
{
    return sqrt(fabs(XfDeterminant(m)));
}

/* To the nearest whole number, from the middle to the even one */
double RoundHalfEven(double v)
{
    double r = floor(v + 0.5);
    return r - v == 0.5 && fmod(r, 2.0) != 0.0 ? r - 1.0 : r;
}

BOOL RoundToLong(double v, LONG *out)
{
    v = RoundHalfEven(v);
    if (!(v >= LONG_MIN && v <= LONG_MAX)) return FALSE; /* a NaN too */
    *out = (LONG)v;
    return TRUE;
}

HRESULT ReadTransform(IInkTransform *transform, XFORM *xf)
{
    return transform->GetTransform(&xf->eM11, &xf->eM12, &xf->eM21, &xf->eM22, &xf->eDx, &xf->eDy);
}

/*
 * One extended property
 */

/* Numbers, dates, booleans and strings, and arrays of numbers, dates and booleans with at least one element; never an
 * object of the caller. Variants in an array are not all empty, all strings or all of the type VT_R4 */
static BOOL IsPropertyData(const VARIANT *v)
{
    VARTYPE type = V_VT(v) & VT_TYPEMASK;

    if (V_VT(v) & ~(VT_TYPEMASK | VT_ARRAY)) return FALSE;
    if (V_VT(v) & VT_ARRAY)
    {
        if (!V_ARRAY(v)) return FALSE;
        if (type == VT_VARIANT)
        {
            VARIANT *items;
            ULONGLONG count = 1;
            BOOL valid = TRUE;

            if (FAILED(SafeArrayAccessData(V_ARRAY(v), (void **)&items))) return FALSE;
            for (USHORT i = 0; i < V_ARRAY(v)->cDims && valid; i++)
            {
                count *= V_ARRAY(v)->rgsabound[i].cElements;
                valid = count <= MAX_STROKE_VALUES;
            }
            valid = valid && count;
            BOOL same = TRUE;
            for (ULONG i = 0; i < count && valid; i++)
            {
                valid = V_VT(&items[i]) == VT_EMPTY || (!(V_VT(&items[i]) & VT_ARRAY) && IsPropertyData(&items[i]));
                if (V_VT(&items[i]) != V_VT(&items[0])) same = FALSE;
            }
            if (valid && same) valid = V_VT(&items[0]) != VT_EMPTY && V_VT(&items[0]) != VT_BSTR && V_VT(&items[0]) != VT_R4;
            SafeArrayUnaccessData(V_ARRAY(v));
            return valid;
        }
        if (SafeArrayGetDim(V_ARRAY(v)) == 1 && !V_ARRAY(v)->rgsabound[0].cElements) return FALSE;
    }
    else if (type == VT_BSTR)
    {
        return TRUE;
    }
    switch (type)
    {
        case VT_I1: case VT_UI1: case VT_I2: case VT_UI2: case VT_I4: case VT_UI4: case VT_I8: case VT_UI8:
        case VT_INT: case VT_UINT: case VT_R4: case VT_R8: case VT_BOOL: case VT_DATE: case VT_DECIMAL:
            return TRUE;
    }
    return FALSE;
}

/* The types that Windows 10 was seen to take out of the variants */
static BOOL IsPlainType(VARTYPE type)
{
    switch (type)
    {
        case VT_UI1: case VT_I2: case VT_I4: case VT_UI4: case VT_I8: case VT_R8: case VT_BOOL: case VT_DATE: case VT_DECIMAL:
            return TRUE;
    }
    return FALSE;
}

/* An array of variants that all have the same one of these types becomes an array of this type */
static HRESULT ToPlainArray(VARIANT *v)
{
    VARIANT *items;
    BYTE *values;

    if (V_VT(v) != (VT_ARRAY | VT_VARIANT) || SafeArrayGetDim(V_ARRAY(v)) != 1) return S_OK;
    ULONG count = V_ARRAY(v)->rgsabound[0].cElements;
    HRESULT hr = SafeArrayAccessData(V_ARRAY(v), (void **)&items);
    if (FAILED(hr)) return hr;
    VARTYPE type = count ? V_VT(&items[0]) : (VARTYPE)VT_EMPTY;
    BOOL all = IsPlainType(type);
    for (ULONG i = 1; i < count && all; i++) all = V_VT(&items[i]) == type;
    SAFEARRAY *array = all ? SafeArrayCreateVector(type, V_ARRAY(v)->rgsabound[0].lLbound, count) : NULL;
    if (array && SUCCEEDED(hr = SafeArrayAccessData(array, (void **)&values)))
    {
        UINT size = SafeArrayGetElemsize(array);
        for (ULONG i = 0; i < count; i++)
        {
            /* A decimal lies over the whole variant, all other values at one place in it */
            if (type == VT_DECIMAL) V_VT(&items[i]) = VT_EMPTY;
            memcpy(values + (SIZE_T)i * size, type == VT_DECIMAL ? (void *)&V_DECIMAL(&items[i]) : (void *)&V_I8(&items[i]), size);
            V_VT(&items[i]) = type;
        }
        SafeArrayUnaccessData(array);
    }
    SafeArrayUnaccessData(V_ARRAY(v));
    if (!all) return S_OK;
    if (!array) return E_OUTOFMEMORY;
    if (FAILED(hr))
    {
        SafeArrayDestroy(array);
        return hr;
    }
    VariantClear(v);
    V_VT(v) = VT_ARRAY | type;
    V_ARRAY(v) = array;
    return S_OK;
}

/* Data of a caller may hold objects, whose code runs in a copy: not for use with the lock held */
static HRESULT CopyPropertyData(VARIANT *copy, const VARIANT *data)
{
    VariantInit(copy);
    HRESULT hr = VariantCopyInd(copy, data);
    if (SUCCEEDED(hr) && !IsPropertyData(copy))
    {
        VariantClear(copy);
        hr = E_INVALIDARG;
    }
    if (SUCCEEDED(hr)) hr = ToPlainArray(copy);
    if (FAILED(hr)) VariantClear(copy);
    return hr;
}

/* Takes the data over */
void CProperty::Replace(VARIANT *data)
{
    CLock lock;
    VariantClear(&m_data);
    m_data = *data;
    VariantInit(data);
}

STDMETHODIMP CProperty::get_Guid(BSTR *guid)
{
    WCHAR string[39];

    if (!guid) return E_POINTER;
    StringFromGUID2(m_guid, string, ARRAY_SIZE(string));
    *guid = SysAllocString(string);
    return *guid ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CProperty::get_Data(VARIANT *data)
{
    if (!data) return E_POINTER;
    CLock lock;
    VariantInit(data);
    return VariantCopy(data, &m_data);
}

STDMETHODIMP CProperty::put_Data(VARIANT data)
{
    VARIANT copy;

    HRESULT hr = CopyPropertyData(&copy, &data);
    if (SUCCEEDED(hr)) Replace(&copy);
    return hr;
}

/*
 * The collection of extended properties
 */

LONG CProperties::Find(REFGUID guid) const
{
    for (LONG i = 0; i < m_count; i++)
    {
        if (IsEqualGUID(m_items[i]->m_guid, guid)) return i;
    }
    return -1;
}

HRESULT CProperties::Set(REFGUID guid, const VARIANT *data, CProperty **item)
{
    VARIANT copy;

    HRESULT hr = CopyPropertyData(&copy, data);
    if (FAILED(hr)) return hr;
    hr = Place(guid, &copy, item);
    VariantClear(&copy);
    return hr;
}

/* Takes the data over if it succeeds */
HRESULT CProperties::Place(REFGUID guid, VARIANT *data, CProperty **item)
{
    CLock lock;
    LONG index = Find(guid);

    if (index >= 0)
    {
        m_items[index]->Replace(data);
    }
    else
    {
        if (m_count == m_size)
        {
            LONG size = m_size ? m_size * 2 : 8;
            void *items = m_items ? HeapReAlloc(GetProcessHeap(), 0, m_items, size * sizeof(*m_items))
                                  : HeapAlloc(GetProcessHeap(), 0, size * sizeof(*m_items));
            if (!items) return E_OUTOFMEMORY;
            m_items = (CProperty **)items;
            m_size = size;
        }

        CProperty *property = new CProperty;
        if (!property) return E_OUTOFMEMORY;
        property->m_guid = guid;
        property->Replace(data);
        index = m_count++;
        m_items[index] = property;
    }
    if (item)
    {
        *item = m_items[index];
        (*item)->AddRef();
    }
    return S_OK;
}

HRESULT CProperties::CopyFrom(const CProperties *from)
{
    CLock lock;
    HRESULT hr = S_OK;

    for (LONG i = 0; i < from->m_count && SUCCEEDED(hr); i++)
        hr = Set(from->m_items[i]->m_guid, &from->m_items[i]->m_data, NULL);
    return hr;
}

void CProperties::RemoveAt(LONG index)
{
    CProperty *property = m_items[index];

    m_count--;
    memmove(&m_items[index], &m_items[index + 1], (m_count - index) * sizeof(*m_items));
    property->Release();
}

STDMETHODIMP CProperties::get_Count(LONG *count)
{
    if (!count) return E_POINTER;
    *count = m_count;
    return S_OK;
}

STDMETHODIMP CProperties::get__NewEnum(IUnknown **e)
{
    FIXME_ONCE();
    if (!e) return E_POINTER;
    *e = NULL;
    return E_NOTIMPL;
}

/* A number or a name of a caller; to be read before the lock, a conversion may run code of the caller */
struct CIndex
{
    BOOL named;
    GUID guid;
    LONG number;

    HRESULT Read(VARIANT *v)
    {
        named = V_VT(v) == VT_BSTR;
        if (named) return GuidFromBstr(V_BSTR(v), &guid);
        HRESULT hr = VariantChangeType(v, v, 0, VT_I4);
        if (SUCCEEDED(hr)) number = V_I4(v);
        return hr;
    }
    /* With the lock held; -1 if there is no such item */
    LONG Find(const CProperties *list) const
    {
        LONG index = named ? list->Find(guid) : number;
        return index >= 0 && index < list->m_count ? index : -1;
    }
};

STDMETHODIMP CProperties::Item(VARIANT id, IInkExtendedProperty **item)
{
    CIndex index;
    VARIANT v;

    if (!item) return E_POINTER;
    *item = NULL;

    VariantInit(&v);
    HRESULT hr = VariantCopyInd(&v, &id);
    if (FAILED(hr)) return hr;
    if (V_VT(&v) == VT_EMPTY || V_VT(&v) == VT_NULL) hr = E_INVALIDARG;
    else hr = index.Read(&v);
    VariantClear(&v);
    if (FAILED(hr)) return hr;

    CLock lock;
    LONG place = index.Find(this);
    if (place < 0) return E_INVALIDARG;
    *item = m_items[place];
    (*item)->AddRef();
    return S_OK;
}

STDMETHODIMP CProperties::Add(BSTR guid, VARIANT data, IInkExtendedProperty **item)
{
    CProperty *property;
    GUID id;

    if (item) *item = NULL;
    HRESULT hr = GuidFromBstr(guid, &id);
    if (SUCCEEDED(hr)) hr = Set(id, &data, &property);
    if (FAILED(hr)) return hr;
    if (item) *item = property;
    else property->Release();
    return S_OK;
}

STDMETHODIMP CProperties::Remove(VARIANT id)
{
    CProperty *property = NULL;
    CIndex index;
    VARIANT v;

    VariantInit(&v);
    HRESULT hr = VariantCopyInd(&v, &id);
    if (FAILED(hr)) return hr;
    BOOL object = V_VT(&v) == VT_DISPATCH || V_VT(&v) == VT_UNKNOWN;
    if (object) property = GetObj<CProperty, IInkExtendedProperty>((IInkExtendedProperty *)V_UNKNOWN(&v), IID_CProperty);
    else if (V_VT(&v) == VT_EMPTY || V_VT(&v) == VT_NULL) hr = E_INVALIDARG;
    else hr = index.Read(&v);
    VariantClear(&v);
    if (FAILED(hr)) return hr;

    {
        CLock lock;
        LONG place = -1;
        if (!object) place = index.Find(this);
        for (LONG i = 0; property && i < m_count; i++)
        {
            if (m_items[i] == property) place = i;
        }
        if (place >= 0) RemoveAt(place);
        else hr = object || index.named ? TPC_E_INVALID_PROPERTY : E_INVALIDARG;
    }
    if (property) property->Release();
    return hr;
}

STDMETHODIMP CProperties::Clear()
{
    CLock lock;
    while (m_count) RemoveAt(m_count - 1);
    return S_OK;
}

STDMETHODIMP CProperties::DoesPropertyExist(BSTR guid, VARIANT_BOOL *exists)
{
    GUID id;

    if (!exists) return E_POINTER;
    *exists = VARIANT_FALSE;
    HRESULT hr = GuidFromBstr(guid, &id);
    if (FAILED(hr)) return hr;
    CLock lock;
    if (Find(id) >= 0) *exists = VARIANT_TRUE;
    return S_OK;
}

/*
 * Drawing attributes
 */

CAttributes::CAttributes()
{
    m_pen.Color = RGB(0, 0, 0);
    m_pen.Transparency = 0;
    m_pen.Width = 53.0f;
    m_pen.Height = 1.0f;
    m_pen.FitToCurve = VARIANT_FALSE;
    m_pen.IgnorePressure = VARIANT_FALSE;
    m_pen.AntiAliased = VARIANT_TRUE;
    m_pen.RasterOperation = IRO_CopyPen;
    m_pen.PenTip = IPT_Ball;
    m_props = new CProperties;
}

void PenHalf(const INKPEN *pen, double scale, double *x, double *y)
{
    *x = RoundHalfEven(pen->Width * scale / 2);
    *y = RoundHalfEven((pen->PenTip == IPT_Rectangle ? pen->Height : pen->Width) * scale / 2);
}

CAttributes *CAttributes::Copy() const
{
    CLock lock;
    CAttributes *copy = new CAttributes;

    if (!copy) return NULL;
    copy->m_pen = m_pen;
    if (copy->IsValid() && SUCCEEDED(copy->m_props->CopyFrom(m_props))) return copy;
    copy->Release();
    return NULL;
}

#define GET_VALUE(cls, type, name, member) \
    STDMETHODIMP cls::get_##name(type *value) \
    { \
        if (!value) return E_POINTER; \
        CLock lock; \
        *value = member; \
        return S_OK; \
    }
#define PUT_VALUE(cls, type, name, member, valid) \
    STDMETHODIMP cls::put_##name(type value) \
    { \
        if (!(valid)) return E_INVALIDARG; \
        CLock lock; \
        member = value; \
        return S_OK; \
    }

GET_VALUE(CAttributes, LONG, Color, m_pen.Color)
/* The upper byte is the kind of a COLORREF: a color, a palette index, which has 16 bits, or a color of the palette. The
 * highest bit alone is taken too. */
static BOOL IsColor(ULONG value)
{
    return value >> 24 == 0 || value >> 16 == 0x100 || value >> 24 == 2 || value == 0x80000000;
}
PUT_VALUE(CAttributes, LONG, Color, m_pen.Color, IsColor(value))
GET_VALUE(CAttributes, float, Width, m_pen.Width)
GET_VALUE(CAttributes, float, Height, m_pen.Height)
GET_VALUE(CAttributes, VARIANT_BOOL, FitToCurve, m_pen.FitToCurve)
PUT_VALUE(CAttributes, VARIANT_BOOL, FitToCurve, m_pen.FitToCurve, TRUE)
GET_VALUE(CAttributes, VARIANT_BOOL, IgnorePressure, m_pen.IgnorePressure)
PUT_VALUE(CAttributes, VARIANT_BOOL, IgnorePressure, m_pen.IgnorePressure, TRUE)
GET_VALUE(CAttributes, VARIANT_BOOL, AntiAliased, m_pen.AntiAliased)
PUT_VALUE(CAttributes, VARIANT_BOOL, AntiAliased, m_pen.AntiAliased, TRUE)
GET_VALUE(CAttributes, LONG, Transparency, m_pen.Transparency)
PUT_VALUE(CAttributes, LONG, Transparency, m_pen.Transparency, value >= 0 && value <= 255)
GET_VALUE(CAttributes, InkRasterOperation, RasterOperation, m_pen.RasterOperation)
PUT_VALUE(CAttributes, InkRasterOperation, RasterOperation, m_pen.RasterOperation, value >= IRO_Black && value <= IRO_White)
GET_VALUE(CAttributes, InkPenTip, PenTip, m_pen.PenTip)
PUT_VALUE(CAttributes, InkPenTip, PenTip, m_pen.PenTip, value == IPT_Ball || value == IPT_Rectangle)

/* The size of a pen is kept in thousandths of a unit, in 32 bits: a larger one loses its upper bits */
static HRESULT PutPenSize(float *size, float value)
{
    if (!(value <= 1e15f)) return E_INVALIDARG;
    CLock lock;
    if (value < 0.0f)
    {
        *size = 1.0f;
        return E_INVALIDARG;
    }
    *size = (float)((ULONG)(ULONGLONG)(value * 1000.0f + 0.5f) / 1000.0);
    return S_OK;
}

STDMETHODIMP CAttributes::put_Width(float value)
{
    return PutPenSize(&m_pen.Width, value);
}

STDMETHODIMP CAttributes::put_Height(float value)
{
    return PutPenSize(&m_pen.Height, value);
}

STDMETHODIMP CAttributes::get_ExtendedProperties(IInkExtendedProperties **props)
{
    if (!props) return E_POINTER;
    *props = m_props;
    m_props->AddRef();
    return S_OK;
}

STDMETHODIMP CAttributes::Clone(IInkDrawingAttributes **attributes)
{
    if (!attributes) return E_POINTER;
    *attributes = Copy();
    return *attributes ? S_OK : E_OUTOFMEMORY;
}

/*
 * Rectangle
 */

HRESULT NewRectangle(const RECT *rect, IInkRectangle **out)
{
    CRectangle *obj = new CRectangle;

    *out = obj;
    if (!obj) return E_OUTOFMEMORY;
    obj->m_rect = *rect;
    return S_OK;
}

GET_VALUE(CRectangle, LONG, Top, m_rect.top)
PUT_VALUE(CRectangle, LONG, Top, m_rect.top, TRUE)
GET_VALUE(CRectangle, LONG, Left, m_rect.left)
PUT_VALUE(CRectangle, LONG, Left, m_rect.left, TRUE)
GET_VALUE(CRectangle, LONG, Bottom, m_rect.bottom)
PUT_VALUE(CRectangle, LONG, Bottom, m_rect.bottom, TRUE)
GET_VALUE(CRectangle, LONG, Right, m_rect.right)
PUT_VALUE(CRectangle, LONG, Right, m_rect.right, TRUE)
GET_VALUE(CRectangle, RECT, Data, m_rect)
PUT_VALUE(CRectangle, RECT, Data, m_rect, TRUE)

STDMETHODIMP CRectangle::GetRectangle(LONG *top, LONG *left, LONG *bottom, LONG *right)
{
    if (!top || !left || !bottom || !right) return E_POINTER;
    CLock lock;
    *top = m_rect.top;
    *left = m_rect.left;
    *bottom = m_rect.bottom;
    *right = m_rect.right;
    return S_OK;
}

STDMETHODIMP CRectangle::SetRectangle(LONG top, LONG left, LONG bottom, LONG right)
{
    CLock lock;
    m_rect.top = top;
    m_rect.left = left;
    m_rect.bottom = bottom;
    m_rect.right = right;
    return S_OK;
}

/*
 * Transform
 */

HRESULT CTransform::Append(const XFORM *xf)
{
    CLock lock;
    XfMultiply(&m_xf, &m_xf, xf);
    return S_OK;
}

STDMETHODIMP CTransform::Reset()
{
    CLock lock;
    XfIdentity(&m_xf);
    return S_OK;
}

STDMETHODIMP CTransform::Translate(float x, float y)
{
    XFORM xf = { 1.0f, 0.0f, 0.0f, 1.0f, x, y };
    return Append(&xf);
}

STDMETHODIMP CTransform::Rotate(float degrees, float x, float y)
{
    XFORM xf;
    XfRotation(&xf, degrees, x, y);
    return Append(&xf);
}

STDMETHODIMP CTransform::Reflect(VARIANT_BOOL horizontally, VARIANT_BOOL vertically)
{
    XFORM xf = { horizontally ? -1.0f : 1.0f, 0.0f, 0.0f, vertically ? -1.0f : 1.0f, 0.0f, 0.0f };
    return Append(&xf);
}

STDMETHODIMP CTransform::Shear(float x, float y)
{
    XFORM xf = { 1.0f, x, y, 1.0f, 0.0f, 0.0f };
    return Append(&xf);
}

STDMETHODIMP CTransform::ScaleTransform(float x, float y)
{
    XFORM xf = { x, 0.0f, 0.0f, y, 0.0f, 0.0f };
    return Append(&xf);
}

STDMETHODIMP CTransform::GetTransform(float *m11, float *m12, float *m21, float *m22, float *dx, float *dy)
{
    if (!m11 || !m12 || !m21 || !m22 || !dx || !dy) return E_POINTER;
    CLock lock;
    *m11 = m_xf.eM11;
    *m12 = m_xf.eM12;
    *m21 = m_xf.eM21;
    *m22 = m_xf.eM22;
    *dx = m_xf.eDx;
    *dy = m_xf.eDy;
    return S_OK;
}

STDMETHODIMP CTransform::SetTransform(float m11, float m12, float m21, float m22, float dx, float dy)
{
    XFORM xf = { m11, m12, m21, m22, dx, dy };
    return put_Data(xf);
}

GET_VALUE(CTransform, float, eM11, m_xf.eM11)
PUT_VALUE(CTransform, float, eM11, m_xf.eM11, TRUE)
GET_VALUE(CTransform, float, eM12, m_xf.eM12)
PUT_VALUE(CTransform, float, eM12, m_xf.eM12, TRUE)
GET_VALUE(CTransform, float, eM21, m_xf.eM21)
PUT_VALUE(CTransform, float, eM21, m_xf.eM21, TRUE)
GET_VALUE(CTransform, float, eM22, m_xf.eM22)
PUT_VALUE(CTransform, float, eM22, m_xf.eM22, TRUE)
GET_VALUE(CTransform, float, eDx, m_xf.eDx)
PUT_VALUE(CTransform, float, eDx, m_xf.eDx, TRUE)
GET_VALUE(CTransform, float, eDy, m_xf.eDy)
PUT_VALUE(CTransform, float, eDy, m_xf.eDy, TRUE)
GET_VALUE(CTransform, XFORM, Data, m_xf)
PUT_VALUE(CTransform, XFORM, Data, m_xf, TRUE)
