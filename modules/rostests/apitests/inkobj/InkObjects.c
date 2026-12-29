/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the ink container, its strokes, extended properties, drawing attributes and transforms
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <math.h>

static const WCHAR name_x[] = L"{598A6A8F-52C0-4BA0-93AF-AF357411A561}";
static const WCHAR name_y[] = L"{B53F9F75-04E0-4498-A7EE-C30DBB5A9011}";
static const WCHAR name_pressure[] = L"{7307502D-F9F4-4E18-B3F2-2CE1B1A3610C}";
static const WCHAR name_a[] = L"{1F1A002A-428B-4570-8475-80BED045D904}";
static const WCHAR name_b[] = L"{D7448154-7192-4482-85EF-4C4F02BB5191}";

/* The binary form of a packet description */
typedef struct
{
    float ScaleX, ScaleY;
    ULONG Count;
    struct
    {
        GUID Guid;
        LONG Min, Max, Units;
        float Resolution;
    } Values[3];
} DESCRIPTION;

/* The object belongs to another ink object */
#define E_MISMATCHED ((HRESULT)0x80280002)

static LONG StrokeCount(IInkDisp *ink)
{
    IInkStrokes *strokes = NULL;
    LONG count = -1;
    HRESULT hr = IInkDisp_get_Strokes(ink, &strokes);

    ok(hr == S_OK, "get_Strokes returned 0x%08lx\n", hr);
    if (FAILED(hr)) return -1;
    IInkStrokes_get_Count(strokes, &count);
    IInkStrokes_Release(strokes);
    return count;
}

#define ok_box(rect, l, t, r, b) ok_box_(__LINE__, rect, l, t, r, b)
static void ok_box_(int line, IInkRectangle *rect, LONG l, LONG t, LONG r, LONG b)
{
    LONG left = 0, top = 0, right = 0, bottom = 0;

    ok_(__FILE__, line)(rect != NULL, "No rectangle\n");
    if (!rect) return;
    IInkRectangle_GetRectangle(rect, &top, &left, &bottom, &right);
    ok_(__FILE__, line)(left == l && top == t && right == r && bottom == b,
                        "Box is %ld,%ld,%ld,%ld, expected %ld,%ld,%ld,%ld\n", left, top, right, bottom, (LONG)l, (LONG)t, (LONG)r, (LONG)b);
    IInkRectangle_Release(rect);
}

#define ok_points(stroke, expected, count) ok_points_(__LINE__, stroke, expected, count)
static void ok_points_(int line, IInkStrokeDisp *stroke, const LONG *expected, LONG count)
{
    VARIANT v;
    LONG *data, upper = -1, i;
    HRESULT hr;

    VariantInit(&v);
    hr = IInkStrokeDisp_GetPoints(stroke, ISC_FirstElement, ISC_AllElements, &v);
    ok_(__FILE__, line)(hr == S_OK && V_VT(&v) == (VT_ARRAY | VT_I4), "GetPoints returned 0x%08lx, type 0x%x\n", hr, V_VT(&v));
    if (FAILED(hr)) return;
    SafeArrayGetUBound(V_ARRAY(&v), 1, &upper);
    ok_(__FILE__, line)(upper + 1 == count, "%ld values, expected %ld\n", upper + 1, count);
    SafeArrayAccessData(V_ARRAY(&v), (void **)&data);
    for (i = 0; i < count && i <= upper; i++)
        ok_(__FILE__, line)(data[i] == expected[i], "Value %ld is %ld, expected %ld\n", i, data[i], expected[i]);
    SafeArrayUnaccessData(V_ARRAY(&v));
    VariantClear(&v);
}

static BOOL Test_Classes(void)
{
    const struct { const GUID *clsid, *iid; const char *name; const WCHAR *progid; } classes[] =
    {
        { &CLSID_InkDisp, &IID_IInkDisp, "InkDisp", L"msinkaut.InkObject.1" },
        { &CLSID_InkDrawingAttributes, &IID_IInkDrawingAttributes, "InkDrawingAttributes", L"msinkaut.DrawingAttributes.1" },
        { &CLSID_InkRectangle, &IID_IInkRectangle, "InkRectangle", L"msinkaut.InkRectangle.1" },
        { &CLSID_InkTransform, &IID_IInkTransform, "InkTransform", L"msinkaut.InkTransform.1" },
        { &CLSID_InkRenderer, &IID_IInkRenderer, "InkRenderer", L"msinkaut.InkRenderer.1" },
    };
    BOOL all = TRUE;
    LPOLESTR progid;
    IUnknown *obj, *other;
    HRESULT hr;
    UINT i;

    for (i = 0; i < _countof(classes); i++)
    {
        hr = Create(classes[i].clsid, classes[i].iid, (void **)&obj);
        ok(hr == S_OK, "%s: 0x%08lx\n", classes[i].name, hr);
        if (FAILED(hr))
        {
            all = FALSE;
            continue;
        }
        hr = IUnknown_QueryInterface(obj, &IID_IDispatch, (void **)&other);
        ok(hr == S_OK, "%s has no IDispatch: 0x%08lx\n", classes[i].name, hr);
        if (SUCCEEDED(hr)) IUnknown_Release(other);
        hr = IUnknown_QueryInterface(obj, &IID_IStream, (void **)&other);
        ok(hr == E_NOINTERFACE && !other, "%s: 0x%08lx %p\n", classes[i].name, hr, other);
        ok(IUnknown_Release(obj) == 0, "%s stays\n", classes[i].name);

        hr = ProgIDFromCLSID(classes[i].clsid, &progid);
        ok(hr == S_OK && !lstrcmpW(progid, classes[i].progid), "%s: 0x%08lx, ProgID %S\n", classes[i].name, hr, hr == S_OK ? progid : L"-");
        if (SUCCEEDED(hr)) CoTaskMemFree(progid);
    }
    return all;
}

static void Test_Attributes(void)
{
    static const struct { float put; HRESULT hr; float get; } widths[] =
    {
        { 0.0f, S_OK, 0.0f }, { -1.0f, E_INVALIDARG, 1.0f }, { 0.5f, S_OK, 0.5f }, { 2.0006f, S_OK, 2.001f }, { 1e6f, S_OK, 1e6f },
    };
    IInkDrawingAttributes *attrs, *copy;
    IInkExtendedProperties *props;
    VARIANT_BOOL flag;
    float width;
    LONG value;
    UINT i;
    HRESULT hr;

    hr = Create(&CLSID_InkDrawingAttributes, &IID_IInkDrawingAttributes, (void **)&attrs);
    if (FAILED(hr)) return;
    width = 0;
    hr = IInkDrawingAttributes_get_Width(attrs, &width);
    ok(hr == S_OK && width == 53.0f, "0x%08lx, width %d\n", hr, (int)width);
    value = 1;
    hr = IInkDrawingAttributes_get_Color(attrs, &value);
    ok(hr == S_OK && value == 0, "0x%08lx, color 0x%lx\n", hr, value);
    hr = IInkDrawingAttributes_get_Width(attrs, NULL);
    ok(hr == E_POINTER, "0x%08lx\n", hr);

    /* The width is kept in thousandths; a refused one is 1 afterwards */
    for (i = 0; i < _countof(widths); i++)
    {
        hr = IInkDrawingAttributes_put_Width(attrs, widths[i].put);
        ok(hr == widths[i].hr, "Width %u: 0x%08lx\n", i, hr);
        IInkDrawingAttributes_get_Width(attrs, &width);
        ok(fabs(width - widths[i].get) < 0.0001, "Width %u is %d thousandths\n", i, (int)(width * 1000));
    }
    hr = IInkDrawingAttributes_put_Color(attrs, 0xff000000);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    hr = IInkDrawingAttributes_put_Color(attrs, 0x01000000);
    ok(hr == S_OK, "0x%08lx\n", hr);
    hr = IInkDrawingAttributes_put_Color(attrs, 0x02000000);
    ok(hr == S_OK, "0x%08lx\n", hr);
    /* The number of a palette entry has 16 bits */
    hr = IInkDrawingAttributes_put_Color(attrs, 0x01123456);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    hr = IInkDrawingAttributes_put_Color(attrs, 0x02123456);
    ok(hr == S_OK, "0x%08lx\n", hr);
    hr = IInkDrawingAttributes_put_Color(attrs, 0x80000000);
    ok(hr == S_OK, "0x%08lx\n", hr);
    hr = IInkDrawingAttributes_put_Color(attrs, 0x80123456);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    hr = IInkDrawingAttributes_put_Transparency(attrs, 256);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    hr = IInkDrawingAttributes_put_PenTip(attrs, 2);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);

    IInkDrawingAttributes_put_Width(attrs, 100.0f);
    IInkDrawingAttributes_put_Color(attrs, RGB(1, 2, 3));
    IInkDrawingAttributes_put_IgnorePressure(attrs, VARIANT_TRUE);
    hr = IInkDrawingAttributes_Clone(attrs, &copy);
    ok(hr == S_OK, "0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        IInkDrawingAttributes_put_Width(attrs, 7.0f);
        IInkDrawingAttributes_get_Width(copy, &width);
        IInkDrawingAttributes_get_Color(copy, &value);
        IInkDrawingAttributes_get_IgnorePressure(copy, &flag);
        ok(width == 100.0f && value == RGB(1, 2, 3) && flag == VARIANT_TRUE, "width %d, color 0x%lx, flag %d\n", (int)width, value, flag);
        IInkDrawingAttributes_Release(copy);
    }

    /* The collection lives on without the attributes */
    hr = IInkDrawingAttributes_get_ExtendedProperties(attrs, &props);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkDrawingAttributes_Release(attrs);
    value = -1;
    IInkExtendedProperties_get_Count(props, &value);
    ok(value == 0, "%ld properties\n", value);
    IInkExtendedProperties_Release(props);
}

static void Test_Properties(void)
{
    IInkDisp *ink;
    IInkExtendedProperties *props;
    IInkExtendedProperty *prop, *same;
    BSTR a = SysAllocString(name_a), b = SysAllocString(name_b), bad = SysAllocString(L"no guid"), name;
    VARIANT_BOOL exists;
    VARIANT v, id;
    BYTE *bytes;
    LONG count = -1;
    HRESULT hr;

    hr = Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&ink);
    if (FAILED(hr)) return;
    hr = IInkDisp_get_ExtendedProperties(ink, &props);
    ok(hr == S_OK, "0x%08lx\n", hr);

    exists = 77;
    hr = IInkExtendedProperties_DoesPropertyExist(props, a, &exists);
    ok(hr == S_OK && exists == VARIANT_FALSE, "0x%08lx, %d\n", hr, exists);
    hr = IInkExtendedProperties_DoesPropertyExist(props, bad, &exists);
    ok(hr == CO_E_CLASSSTRING, "0x%08lx\n", hr);

    /* An array of bytes */
    V_VT(&v) = VT_ARRAY | VT_UI1;
    V_ARRAY(&v) = SafeArrayCreateVector(VT_UI1, 0, 3);
    SafeArrayAccessData(V_ARRAY(&v), (void **)&bytes);
    memcpy(bytes, "abc", 3);
    SafeArrayUnaccessData(V_ARRAY(&v));
    hr = IInkExtendedProperties_Add(props, a, v, &prop);
    ok(hr == S_OK && prop, "0x%08lx\n", hr);
    VariantClear(&v);
    hr = IInkExtendedProperty_get_Data(prop, &v);
    ok(hr == S_OK && V_VT(&v) == (VT_ARRAY | VT_UI1), "0x%08lx, type 0x%x\n", hr, V_VT(&v));
    if (V_VT(&v) == (VT_ARRAY | VT_UI1))
    {
        SafeArrayAccessData(V_ARRAY(&v), (void **)&bytes);
        ok(!memcmp(bytes, "abc", 3), "Other bytes\n");
        SafeArrayUnaccessData(V_ARRAY(&v));
    }
    VariantClear(&v);
    hr = IInkExtendedProperty_get_Guid(prop, &name);
    ok(hr == S_OK && !lstrcmpiW(name, name_a), "0x%08lx, %S\n", hr, name);
    SysFreeString(name);

    /* The same name again replaces the data */
    V_VT(&v) = VT_I4;
    V_I4(&v) = 5;
    hr = IInkExtendedProperties_Add(props, a, v, &same);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkExtendedProperty_Release(same);
    IInkExtendedProperties_get_Count(props, &count);
    ok(count == 1, "%ld properties\n", count);
    V_I4(&v) = 6;
    hr = IInkExtendedProperties_Add(props, b, v, NULL);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkExtendedProperties_get_Count(props, &count);
    ok(count == 2, "%ld properties\n", count);

    /* No data, and data that cannot be kept */
    V_VT(&v) = VT_EMPTY;
    hr = IInkExtendedProperties_Add(props, b, v, &same);
    ok(hr == E_INVALIDARG && !same, "0x%08lx\n", hr);
    V_VT(&v) = VT_UNKNOWN;
    V_UNKNOWN(&v) = (IUnknown *)ink;
    hr = IInkExtendedProperties_Add(props, b, v, &same);
    ok(FAILED(hr) && !same, "0x%08lx\n", hr);

    /* By index and by name */
    V_VT(&id) = VT_I4;
    V_I4(&id) = 1;
    hr = IInkExtendedProperties_Item(props, id, &same);
    ok(hr == S_OK, "0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        IInkExtendedProperty_get_Data(same, &v);
        ok(V_VT(&v) == VT_I4 && V_I4(&v) == 6, "type 0x%x, %ld\n", V_VT(&v), V_I4(&v));
        IInkExtendedProperty_Release(same);
    }
    V_VT(&id) = VT_BSTR;
    V_BSTR(&id) = a;
    hr = IInkExtendedProperties_Item(props, id, &same);
    ok(hr == S_OK && same == prop, "0x%08lx %p %p\n", hr, same, prop);
    if (SUCCEEDED(hr)) IInkExtendedProperty_Release(same);
    V_VT(&id) = VT_I4;
    V_I4(&id) = 2;
    hr = IInkExtendedProperties_Item(props, id, &same);
    ok(FAILED(hr) && !same, "0x%08lx\n", hr);
    V_I4(&id) = -1;
    hr = IInkExtendedProperties_Item(props, id, &same);
    ok(FAILED(hr) && !same, "0x%08lx\n", hr);

    /* An empty index is none */
    V_VT(&id) = VT_EMPTY;
    hr = IInkExtendedProperties_Item(props, id, &same);
    ok(hr == E_INVALIDARG && !same, "0x%08lx %p\n", hr, same);
    V_VT(&id) = VT_NULL;
    hr = IInkExtendedProperties_Item(props, id, &same);
    ok(hr == E_INVALIDARG && !same, "0x%08lx %p\n", hr, same);
    V_VT(&id) = VT_I4;
    V_I4(&id) = 7;
    hr = IInkExtendedProperties_Remove(props, id);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);

    /* The property outlives its place in the collection */
    V_VT(&id) = VT_DISPATCH;
    V_DISPATCH(&id) = (IDispatch *)prop;
    hr = IInkExtendedProperties_Remove(props, id);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkExtendedProperty_get_Data(prop, &v);
    ok(V_VT(&v) == VT_I4 && V_I4(&v) == 5, "type 0x%x, %ld\n", V_VT(&v), V_I4(&v));
    IInkExtendedProperty_Release(prop);
    V_VT(&id) = VT_BSTR;
    V_BSTR(&id) = a;
    hr = IInkExtendedProperties_Remove(props, id);
    ok(hr == TPC_E_INVALID_PROPERTY, "0x%08lx\n", hr);
    hr = IInkExtendedProperties_Clear(props);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkExtendedProperties_get_Count(props, &count);
    ok(count == 0, "%ld properties\n", count);

    IInkExtendedProperties_Release(props);
    ok(IInkDisp_Release(ink) == 0, "The ink stays\n");
    SysFreeString(a);
    SysFreeString(b);
    SysFreeString(bad);
}

static void Test_CreateStroke(void)
{
    static const LONG points[] = { 10, -20, 30, 40, -50, 60 };
    static const LONG packets[] = { 1, 2, 100, 3, 4, 200 };
    static const LONG packet_points[] = { 1, 2, 3, 4 };
    static const LONG wide[] = { LONG_MIN, 0, LONG_MAX, 0 };
    static const LONG large[] = { 999, 1 };
    static const LONG edge[] = { 100, LONG_MAX, 5, LONG_MAX - 5 };
    DESCRIPTION desc = { 1.0f, 1.0f, 3 };
    IInkDisp *ink;
    IInkStrokeDisp *stroke;
    VARIANT data, data2, none, v, ref;
    SAFEARRAY *array;
    BSTR name;
    BYTE *bytes;
    LONG i, value, min, max;
    TabletPropertyMetricUnit units;
    float resolution;
    VARIANT_BOOL dirty;
    HRESULT hr;

    hr = Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&ink);
    if (FAILED(hr)) return;
    VariantInit(&none);

    dirty = 77;
    hr = IInkDisp_get_Dirty(ink, &dirty);
    ok(hr == S_OK && dirty == VARIANT_FALSE, "0x%08lx, %d\n", hr, dirty);
    stroke = NewStroke(ink, points, 6);
    if (!stroke) return;
    IInkDisp_get_Dirty(ink, &dirty);
    ok(dirty == VARIANT_TRUE, "%d\n", dirty);
    ok_points(stroke, points, 6);
    IInkStrokeDisp_get_PacketCount(stroke, &value);
    ok(value == 3, "%ld packets\n", value);
    IInkStrokeDisp_GetBoundingBox(stroke, IBBM_PointsOnly, (IInkRectangle **)&v);
    ok_box(*(IInkRectangle **)&v, -50, -20, 31, 61);
    IInkStrokeDisp_GetBoundingBox(stroke, IBBM_Default, (IInkRectangle **)&v);
    ok_box(*(IInkRectangle **)&v, -76, -46, 57, 87);
    IInkStrokeDisp_GetBoundingBox(stroke, IBBM_NoCurveFit, (IInkRectangle **)&v);
    ok_box(*(IInkRectangle **)&v, -76, -46, 57, 87);
    hr = IInkStrokeDisp_get_PacketDescription(stroke, &v);
    ok(hr == S_OK && V_VT(&v) == (VT_ARRAY | VT_BSTR), "0x%08lx, type 0x%x\n", hr, V_VT(&v));
    for (i = 0; i < 2 && V_VT(&v) == (VT_ARRAY | VT_BSTR); i++)
    {
        SafeArrayGetElement(V_ARRAY(&v), &i, &name);
        ok(!lstrcmpiW(name, i ? name_y : name_x), "Value %ld is %S\n", i, name);
        SysFreeString(name);
    }
    VariantClear(&v);

    /* A part of the points; a count that is too large is cut */
    hr = IInkStrokeDisp_GetPoints(stroke, 2, 10, &v);
    ok(hr == S_OK, "0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        SafeArrayGetUBound(V_ARRAY(&v), 1, &value);
        ok(value == 1, "last index %ld\n", value);
        VariantClear(&v);
    }
    hr = IInkStrokeDisp_GetPoints(stroke, 3, ISC_AllElements, &v);
    ok(hr == E_INVALIDARG && V_VT(&v) == VT_EMPTY, "0x%08lx\n", hr);
    hr = IInkStrokeDisp_GetPoints(stroke, 0, 0, &v);
    ok(hr == E_INVALIDARG && V_VT(&v) == VT_EMPTY, "0x%08lx\n", hr);
    hr = IInkStrokeDisp_GetPoints(stroke, -1, 1, &v);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);

    /* New points: never more than the stroke has */
    {
        static const LONG more[] = { 1, 2, 3, 4, 5, 6 };
        static const LONG after[] = { 10, -20, 30, 40, 1, 2 };
        data = LongArray(more, 6);
        value = -1;
        hr = IInkStrokeDisp_SetPoints(stroke, data, 2, ISC_AllElements, &value);
        ok(hr == S_OK && value == 1, "0x%08lx, %ld points\n", hr, value);
        ok_points(stroke, after, 6);
        VariantClear(&data);
        data = LongArray(more, 3);
        value = -1;
        hr = IInkStrokeDisp_SetPoints(stroke, data, 0, ISC_AllElements, &value);
        ok(hr == E_INVALIDARG && value == -1, "0x%08lx, %ld points\n", hr, value);
        VariantClear(&data);
    }
    IInkStrokeDisp_Release(stroke);

    /* By reference, with a binary description that has a third value */
    CLSIDFromString(name_x, &desc.Values[0].Guid);
    CLSIDFromString(name_y, &desc.Values[1].Guid);
    CLSIDFromString(name_pressure, &desc.Values[2].Guid);
    desc.Values[2].Max = 255;
    desc.Values[2].Units = TPMU_Grams;
    desc.Values[2].Resolution = 2.0f;
    V_VT(&v) = VT_ARRAY | VT_UI1;
    V_ARRAY(&v) = SafeArrayCreateVector(VT_UI1, 0, sizeof(desc));
    SafeArrayAccessData(V_ARRAY(&v), (void **)&bytes);
    memcpy(bytes, &desc, sizeof(desc));
    SafeArrayUnaccessData(V_ARRAY(&v));
    data = LongArray(packets, 6);
    array = V_ARRAY(&data);
    V_VT(&ref) = VT_ARRAY | VT_BYREF | VT_I4;
    V_ARRAYREF(&ref) = &array;
    hr = IInkDisp_CreateStroke(ink, ref, v, &stroke);
    ok(hr == S_OK, "0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        ok_points(stroke, packet_points, 4);
        name = SysAllocString(name_pressure);
        hr = IInkStrokeDisp_GetPacketDescriptionPropertyMetrics(stroke, name, &min, &max, &units, &resolution);
        ok(hr == S_OK && min == 0 && max == 255 && units == TPMU_Grams && resolution == 2.0f,
           "0x%08lx, %ld..%ld, units %d\n", hr, min, max, units);
        hr = IInkStrokeDisp_GetPacketValuesByProperty(stroke, name, 1, 1, &none);
        ok(hr == S_OK, "0x%08lx\n", hr);
        if (SUCCEEDED(hr))
        {
            i = 0;
            SafeArrayGetElement(V_ARRAY(&none), &i, &value);
            ok(value == 200, "Pressure %ld\n", value);
            VariantClear(&none);
        }
        /* The range of the tablet does not bind the numbers */
        data2 = LongArray(large, 2);
        hr = IInkStrokeDisp_SetPacketValuesByProperty(stroke, name, data2, 0, ISC_AllElements, &value);
        ok(hr == S_OK && value == 2, "0x%08lx, %ld values\n", hr, value);
        VariantClear(&data2);
        SysFreeString(name);
        name = SysAllocString(name_a);
        hr = IInkStrokeDisp_GetPacketValuesByProperty(stroke, name, 0, 1, &none);
        ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
        VariantInit(&none);
        SysFreeString(name);
        IInkStrokeDisp_Release(stroke);
    }
    VariantClear(&data);

    /* A number of values that does not make whole packets */
    data = LongArray(packets, 5);
    hr = IInkDisp_CreateStroke(ink, data, v, &stroke);
    ok(FAILED(hr) && !stroke, "0x%08lx\n", hr);
    VariantClear(&data);
    /* A count in the description that its size does not match */
    SafeArrayAccessData(V_ARRAY(&v), (void **)&bytes);
    ((DESCRIPTION *)bytes)->Count = 0x08000003;
    SafeArrayUnaccessData(V_ARRAY(&v));
    data = LongArray(packets, 6);
    hr = IInkDisp_CreateStroke(ink, data, v, &stroke);
    ok(FAILED(hr) && !stroke, "0x%08lx\n", hr);
    VariantClear(&data);
    VariantClear(&v);

    data = LongArray(points, 3);
    hr = IInkDisp_CreateStroke(ink, data, none, &stroke);
    ok(FAILED(hr) && !stroke, "0x%08lx\n", hr);
    VariantClear(&data);
    data = LongArray(points, 0);
    hr = IInkDisp_CreateStroke(ink, data, none, &stroke);
    ok(FAILED(hr) && !stroke, "0x%08lx\n", hr);
    VariantClear(&data);
    hr = IInkDisp_CreateStroke(ink, none, none, &stroke);
    ok(hr == E_INVALIDARG && !stroke, "0x%08lx\n", hr);

    /* A description that is none */
    data = LongArray(points, 4);
    V_VT(&v) = VT_BSTR;
    V_BSTR(&v) = SysAllocString(L"x");
    hr = IInkDisp_CreateStroke(ink, data, v, &stroke);
    ok(hr == E_INVALIDARG && !stroke, "0x%08lx\n", hr);
    VariantClear(&v);
    VariantClear(&data);

    /* Any coordinates; one that leaves the range when the stroke is moved becomes LONG_MIN */
    stroke = NewStroke(ink, wide, 4);
    if (stroke)
    {
        ok_points(stroke, wide, 4);
        IInkStrokeDisp_Release(stroke);
    }
    stroke = NewStroke(ink, edge, 4);
    if (stroke)
    {
        ok_points(stroke, edge, 4);
        hr = IInkStrokeDisp_Move(stroke, 3e9f, 0.0f);
        ok(hr == S_OK, "0x%08lx\n", hr);
        IInkStrokeDisp_GetPoints(stroke, 0, 1, &v);
        i = 0;
        SafeArrayGetElement(V_ARRAY(&v), &i, &value);
        ok(value == LONG_MIN, "%ld\n", value);
        VariantClear(&v);
        IInkStrokeDisp_Release(stroke);
    }
    ok(StrokeCount(ink) == 4, "%ld strokes\n", StrokeCount(ink));
    ok(IInkDisp_Release(ink) == 0, "The ink stays\n");
}

/* The points and the pen of 53 fill the rectangle */
static void Test_ScaleToRectangle(void)
{
    static const LONG points[] = { 100, -200, 300, 400, -500, 600 };
    static const struct { LONG top, left, bottom, right, points[6], box[4]; } cases[] =
    {
        { 0, 0, 50, 70, { 40, 25, 44, 26, 26, 26 }, { 0, -1, 71, 53 } },
        { 0, 0, 5000, 7000, { 5237, 26, 6974, 3737, 26, 4974 }, { 0, 0, 7001, 5001 } },
        { 1000, 1000, 1853, 9530, { 7384, 1026, 9504, 1627, 1026, 1827 }, { 1000, 1000, 9531, 1854 } },
        { 1000, 1000, 9530, 1853, { 1627, 1026, 1827, 7384, 1026, 9504 }, { 1000, 1000, 1854, 9531 } },
        { 5, 5, 5, 5, { 6, 5, 6, 6, 5, 6 }, { -21, -21, 33, 33 } },
        { 5000, 7000, 0, 0, { 5237, 26, 6974, 3737, 26, 4974 }, { 0, 0, 7001, 5001 } },
    };
    IInkDrawingAttributes *attrs;
    IInkRectangle *rect, *box;
    IInkStrokeDisp *stroke;
    IInkStrokes *strokes;
    IInkDisp *ink;
    float width;
    HRESULT hr;
    UINT i;

    hr = Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&ink);
    if (FAILED(hr)) return;
    Create(&CLSID_InkRectangle, &IID_IInkRectangle, (void **)&rect);
    for (i = 0; i < 2 * _countof(cases); i++)
    {
        UINT c = i / 2;

        trace("case %u, %s\n", c, i & 1 ? "collection" : "stroke");
        stroke = NewStroke(ink, points, 6);
        IInkRectangle_SetRectangle(rect, cases[c].top, cases[c].left, cases[c].bottom, cases[c].right);
        IInkDisp_get_Strokes(ink, &strokes);
        hr = i & 1 ? IInkStrokes_ScaleToRectangle(strokes, rect) : IInkStrokeDisp_ScaleToRectangle(stroke, rect);
        ok(hr == S_OK, "0x%08lx\n", hr);
        ok_points(stroke, cases[c].points, 6);
        IInkStrokes_GetBoundingBox(strokes, IBBM_Default, &box);
        ok_box(box, cases[c].box[0], cases[c].box[1], cases[c].box[2], cases[c].box[3]);
        IInkStrokeDisp_get_DrawingAttributes(stroke, &attrs);
        IInkDrawingAttributes_get_Width(attrs, &width);
        ok(width == 53.0f, "width %d\n", (int)width);
        IInkDrawingAttributes_Release(attrs);
        IInkStrokes_Release(strokes);
        IInkDisp_DeleteStroke(ink, stroke);
        IInkStrokeDisp_Release(stroke);
    }
    IInkRectangle_Release(rect);
    ok(IInkDisp_Release(ink) == 0, "The ink stays\n");
}

/* The same three points after each method */
static void Test_StrokeTransforms(void)
{
    static const LONG points[] = { 100, -200, 300, 400, -500, 600 };
    static const LONG rotated[] = { 250, -160, 123, 460, -670, 233 };
    static const LONG sheared[] = { 50, -150, 400, 550, -350, 350 };
    static const LONG scaled[] = { 200, -100, 600, 200, -1000, 300 };
    IInkDrawingAttributes *attrs, *own;
    IInkTransform *transform;
    IInkStrokeDisp *stroke;
    IInkRectangle *rect;
    IInkDisp *ink;
    float width;
    HRESULT hr;

    hr = Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&ink);
    if (FAILED(hr)) return;
    stroke = NewStroke(ink, points, 6);
    IInkStrokeDisp_GetBoundingBox(stroke, IBBM_Default, &rect);
    ok_box(rect, -526, -226, 327, 627);
    IInkStrokeDisp_GetBoundingBox(stroke, IBBM_PointsOnly, &rect);
    ok_box(rect, -500, -200, 301, 601);
    hr = IInkStrokeDisp_Rotate(stroke, 30.0f, 100.0f, 100.0f);
    ok(hr == S_OK, "0x%08lx\n", hr);
    ok_points(stroke, rotated, 6);
    IInkStrokeDisp_Release(stroke);

    stroke = NewStroke(ink, points, 6);
    hr = IInkStrokeDisp_Shear(stroke, 0.5f, 0.25f);
    ok(hr == S_OK, "0x%08lx\n", hr);
    ok_points(stroke, sheared, 6);
    hr = IInkStrokeDisp_Shear(stroke, 2.0f, 0.5f);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    ok_points(stroke, sheared, 6);
    IInkStrokeDisp_Release(stroke);

    /* A transform with the pen leaves the attributes alone */
    stroke = NewStroke(ink, points, 6);
    Create(&CLSID_InkDrawingAttributes, &IID_IInkDrawingAttributes, (void **)&attrs);
    Create(&CLSID_InkTransform, &IID_IInkTransform, (void **)&transform);
    IInkStrokeDisp_putref_DrawingAttributes(stroke, attrs);
    IInkTransform_ScaleTransform(transform, 2.0f, 0.5f);
    hr = IInkStrokeDisp_Transform(stroke, transform, VARIANT_FALSE);
    ok(hr == S_OK, "0x%08lx\n", hr);
    ok_points(stroke, scaled, 6);
    IInkTransform_Reset(transform);
    IInkTransform_ScaleTransform(transform, 2.0f, 2.0f);
    hr = IInkStrokeDisp_Transform(stroke, transform, VARIANT_TRUE);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkStrokeDisp_get_DrawingAttributes(stroke, &own);
    ok(own == attrs, "%p %p\n", own, attrs);
    IInkDrawingAttributes_get_Width(own, &width);
    ok(width == 53.0f, "width %d\n", (int)width);
    IInkDrawingAttributes_Release(own);
    IInkDrawingAttributes_get_Width(attrs, &width);
    ok(width == 53.0f, "width %d\n", (int)width);
    IInkDrawingAttributes_Release(attrs);
    IInkTransform_Release(transform);
    IInkStrokeDisp_Release(stroke);
    ok(IInkDisp_Release(ink) == 0, "The ink stays\n");
}

static void Test_Collections(void)
{
    static const LONG points[] = { 0, 0, 100, 200 };
    IInkDisp *ink, *other, *parent;
    IInkStrokes *strokes, *again;
    IInkStrokeDisp *s1, *s2, *foreign, *item;
    IInkRectangle *rect;
    IInkDrawingAttributes *attrs, *same;
    RECT r;
    VARIANT ids, none;
    VARIANT_BOOL deleted;
    LONG id1, id2, count, id[2];
    float width;
    HRESULT hr;

    hr = Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&ink);
    if (FAILED(hr)) return;
    Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&other);
    VariantInit(&none);
    s1 = NewStroke(ink, points, 4);
    s2 = NewStroke(ink, points, 4);
    foreign = NewStroke(other, points, 4);
    IInkStrokeDisp_get_Id(s1, &id1);
    IInkStrokeDisp_get_Id(s2, &id2);
    ok(id1 != id2, "Both strokes are %ld\n", id1);

    /* The collection is a copy: a change of it leaves the ink alone */
    hr = IInkDisp_get_Strokes(ink, &strokes);
    ok(hr == S_OK, "0x%08lx\n", hr);
    hr = IInkStrokes_Remove(strokes, s1);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkStrokes_get_Count(strokes, &count);
    ok(count == 1, "%ld strokes\n", count);
    ok(StrokeCount(ink) == 2, "%ld strokes in the ink\n", StrokeCount(ink));
    hr = IInkStrokes_Item(strokes, 0, &item);
    ok(hr == S_OK && item == s2, "0x%08lx %p %p\n", hr, item, s2);
    if (SUCCEEDED(hr)) IInkStrokeDisp_Release(item);
    hr = IInkStrokes_Item(strokes, 1, &item);
    ok(FAILED(hr) && !item, "0x%08lx\n", hr);
    hr = IInkStrokes_Add(strokes, s1);
    ok(hr == S_OK, "0x%08lx\n", hr);
    hr = IInkStrokes_Remove(strokes, s1);
    ok(hr == S_OK, "0x%08lx\n", hr);
    hr = IInkStrokes_Remove(strokes, s1);
    ok(hr == S_OK, "0x%08lx\n", hr);
    hr = IInkStrokes_Add(strokes, s1);
    ok(hr == S_OK, "0x%08lx\n", hr);
    hr = IInkStrokes_Add(strokes, foreign);
    ok(hr == E_MISMATCHED, "0x%08lx\n", hr);
    hr = IInkStrokes_Remove(strokes, foreign);
    ok(hr == E_MISMATCHED, "0x%08lx\n", hr);
    IInkDisp_get_Strokes(other, &again);
    hr = IInkStrokes_AddStrokes(strokes, again);
    ok(hr == E_MISMATCHED, "0x%08lx\n", hr);
    hr = IInkStrokes_RemoveStrokes(strokes, again);
    ok(hr == E_MISMATCHED, "0x%08lx\n", hr);
    hr = IInkDisp_DeleteStrokes(ink, again);
    ok(hr == E_MISMATCHED, "0x%08lx\n", hr);
    IInkStrokes_Release(again);
    IInkStrokes_get_Count(strokes, &count);
    ok(count == 2, "%ld strokes\n", count);
    hr = IInkDisp_DeleteStroke(ink, foreign);
    ok(hr == E_MISMATCHED, "0x%08lx\n", hr);

    /* By number */
    id[0] = id2;
    ids = LongArray(id, 1);
    hr = IInkDisp_CreateStrokes(ink, ids, &again);
    ok(hr == S_OK, "0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        IInkStrokes_get_Count(again, &count);
        ok(count == 1, "%ld strokes\n", count);
        IInkStrokes_Release(again);
    }
    VariantClear(&ids);
    id[1] = 123456;
    ids = LongArray(id, 2);
    hr = IInkDisp_CreateStrokes(ink, ids, &again);
    ok(hr == TPC_E_INVALID_STROKE && !again, "0x%08lx\n", hr);
    VariantClear(&ids);
    hr = IInkDisp_CreateStrokes(ink, none, &again);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkStrokes_get_Count(again, &count);
    ok(count == 0, "%ld strokes\n", count);
    IInkStrokes_Release(again);

    /* All strokes together */
    hr = IInkStrokes_Move(strokes, 10.0f, 20.0f);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkStrokes_ScaleTransform(strokes, 2.0f, 3.0f);
    IInkStrokes_GetBoundingBox(strokes, IBBM_PointsOnly, &rect);
    ok_box(rect, 20, 60, 221, 661);
    IInkStrokes_Rotate(strokes, 90.0f, 20.0f, 60.0f);
    IInkStrokes_GetBoundingBox(strokes, IBBM_PointsOnly, &rect);
    ok_box(rect, -580, 60, 21, 261);
    IInkStrokes_GetBoundingBox(strokes, IBBM_Default, &rect);
    ok_box(rect, -606, 34, 47, 287);
    Create(&CLSID_InkRectangle, &IID_IInkRectangle, (void **)&rect);
    IInkRectangle_SetRectangle(rect, 0, 0, 50, 70);
    hr = IInkStrokes_ScaleToRectangle(strokes, rect);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkRectangle_Release(rect);
    /* The box with the pen has about the size of the rectangle */
    IInkDisp_GetBoundingBox(ink, IBBM_Default, &rect);
    IInkRectangle_get_Data(rect, &r);
    IInkRectangle_Release(rect);
    ok(abs(r.left) <= 3 && abs(r.top) <= 3 && abs(r.right - 70) <= 3 && abs(r.bottom - 50) <= 3, "%ld,%ld,%ld,%ld\n",
       r.left, r.top, r.right, r.bottom);

    /* A stroke uses the attributes object that it is given */
    Create(&CLSID_InkDrawingAttributes, &IID_IInkDrawingAttributes, (void **)&attrs);
    hr = IInkStrokeDisp_putref_DrawingAttributes(s1, attrs);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkDrawingAttributes_put_Width(attrs, 200.0f);
    IInkStrokeDisp_get_DrawingAttributes(s1, &same);
    ok(same == attrs, "%p %p\n", same, attrs);
    IInkDrawingAttributes_get_Width(same, &width);
    ok(width == 200.0f, "width %d\n", (int)width);
    IInkDrawingAttributes_Release(same);
    IInkDrawingAttributes_Release(attrs);

    /* A deleted stroke has no packets any more */
    hr = IInkDisp_DeleteStroke(ink, s1);
    ok(hr == S_OK, "0x%08lx\n", hr);
    deleted = 77;
    IInkStrokeDisp_get_Deleted(s1, &deleted);
    ok(deleted == VARIANT_TRUE, "%d\n", deleted);
    IInkStrokeDisp_get_Deleted(s2, &deleted);
    ok(deleted == VARIANT_FALSE, "%d\n", deleted);
    ok(StrokeCount(ink) == 1, "%ld strokes\n", StrokeCount(ink));
    hr = IInkStrokeDisp_get_PacketCount(s1, &count);
    ok(hr == TPC_E_INVALID_STROKE && count == 0, "0x%08lx, %ld packets\n", hr, count);
    hr = IInkStrokeDisp_get_PacketSize(s1, &count);
    ok(hr == TPC_E_INVALID_STROKE && count == 0, "0x%08lx, size %ld\n", hr, count);
    hr = IInkStrokeDisp_GetPoints(s1, 0, ISC_AllElements, &none);
    ok(hr == TPC_E_INVALID_STROKE && V_VT(&none) == VT_EMPTY, "0x%08lx, type 0x%x\n", hr, V_VT(&none));
    hr = IInkStrokeDisp_Move(s1, 1.0f, 1.0f);
    ok(hr == TPC_E_INVALID_STROKE, "0x%08lx\n", hr);
    hr = IInkDisp_DeleteStroke(ink, s1);
    ok(hr == S_OK, "0x%08lx\n", hr);
    hr = IInkStrokes_Add(strokes, s1); /* it is there */
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkStrokes_Release(strokes);
    IInkStrokeDisp_Release(s1);

    /* A stroke keeps the ink alive */
    IInkStrokeDisp_AddRef(s2);
    IInkStrokeDisp_Release(s2);
    IInkDisp_Release(ink);
    hr = IInkStrokeDisp_get_Ink(s2, &parent);
    ok(hr == S_OK && parent == ink, "0x%08lx %p %p\n", hr, parent, ink);
    ok(StrokeCount(parent) == 1, "%ld strokes\n", StrokeCount(parent));

    /* Copies */
    IInkDisp_Release(other);
    hr = IInkDisp_Clone(parent, &other);
    ok(hr == S_OK, "0x%08lx\n", hr);
    ok(StrokeCount(other) == 1, "%ld strokes\n", StrokeCount(other));
    IInkDisp_get_Dirty(other, &deleted);
    ok(deleted == VARIANT_FALSE, "%d\n", deleted);
    IInkDisp_Release(other);
    hr = IInkDisp_ExtractStrokes(parent, NULL, IEF_CopyFromOriginal, &other);
    ok(hr == S_OK, "0x%08lx\n", hr);
    ok(StrokeCount(other) == 1 && StrokeCount(parent) == 1, "%ld and %ld strokes\n", StrokeCount(other), StrokeCount(parent));
    IInkDisp_get_Dirty(other, &deleted);
    ok(deleted == VARIANT_TRUE, "%d\n", deleted);
    IInkDisp_Release(other);
    hr = IInkDisp_ExtractStrokes(parent, NULL, IEF_RemoveFromOriginal, &other);
    ok(hr == S_OK, "0x%08lx\n", hr);
    ok(StrokeCount(other) == 1 && StrokeCount(parent) == 0, "%ld and %ld strokes\n", StrokeCount(other), StrokeCount(parent));
    IInkDisp_get_Strokes(other, &strokes);
    Create(&CLSID_InkRectangle, &IID_IInkRectangle, (void **)&rect);
    IInkRectangle_SetRectangle(rect, 100, 200, 300, 400);
    hr = IInkDisp_AddStrokesAtRectangle(parent, strokes, rect);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkRectangle_SetRectangle(rect, 0, 0, 0, 0);
    hr = IInkDisp_AddStrokesAtRectangle(parent, strokes, rect);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    IInkRectangle_Release(rect);
    ok(StrokeCount(parent) == 1, "%ld strokes\n", StrokeCount(parent));
    IInkStrokes_Release(strokes);
    ok(IInkDisp_Release(other) == 0, "The copy stays\n");

    IInkStrokeDisp_Release(s2);
    ok(IInkDisp_Release(parent) == 0, "The ink stays\n");
    IInkStrokeDisp_Release(foreign);
}

/* An object of somebody else that answers every interface ID with itself */
static LONG yes_refs;
static HRESULT STDMETHODCALLTYPE Yes_QueryInterface(IUnknown *This, REFIID riid, void **out)
{
    yes_refs++;
    *out = This;
    return S_OK;
}
static ULONG STDMETHODCALLTYPE Yes_AddRef(IUnknown *This)
{
    return ++yes_refs;
}
static ULONG STDMETHODCALLTYPE Yes_Release(IUnknown *This)
{
    return --yes_refs;
}
static IUnknownVtbl yes_vtable = { Yes_QueryInterface, Yes_AddRef, Yes_Release };
static IUnknown yes = { &yes_vtable };

/* What does not belong to the ink objects is refused and not kept */
static void Test_Foreign(void)
{
    static const LONG points[] = { 0, 0, 100, 200 };
    IInkDisp *ink, *copy;
    IInkStrokes *strokes;
    IInkRectangle *rect;
    IInkStrokeDisp *s1, *s2;
    IInkExtendedProperties *props;
    IInkExtendedProperty *prop;
    BSTR name = SysAllocString(name_a);
    VARIANT v, item;
    LONG i = 0, count;
    HRESULT hr;

    hr = Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&ink);
    if (FAILED(hr)) return;
    s1 = NewStroke(ink, points, 4);
    s2 = NewStroke(ink, points, 4);
    IInkDisp_get_Strokes(ink, &strokes);
    yes_refs = 1;
    hr = IInkStrokes_Add(strokes, (IInkStrokeDisp *)&yes);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    hr = IInkStrokes_Remove(strokes, (IInkStrokeDisp *)&yes);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    hr = IInkStrokes_AddStrokes(strokes, (IInkStrokes *)&yes);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    hr = IInkStrokes_ModifyDrawingAttributes(strokes, (IInkDrawingAttributes *)&yes);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    hr = IInkStrokeDisp_putref_DrawingAttributes(s1, (IInkDrawingAttributes *)&yes);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    hr = IInkDisp_DeleteStroke(ink, (IInkStrokeDisp *)&yes);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    hr = IInkDisp_DeleteStrokes(ink, (IInkStrokes *)&yes);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    ok(yes_refs == 1, "%ld references\n", yes_refs);

    /* An object in an array is no data of a property */
    IInkDisp_get_ExtendedProperties(ink, &props);
    VariantInit(&item);
    V_VT(&v) = VT_ARRAY | VT_VARIANT;
    V_ARRAY(&v) = SafeArrayCreateVector(VT_VARIANT, 0, 1);
    V_VT(&item) = VT_I4;
    V_I4(&item) = 5;
    SafeArrayPutElement(V_ARRAY(&v), &i, &item);
    hr = IInkExtendedProperties_Add(props, name, v, &prop);
    ok(hr == S_OK, "0x%08lx\n", hr);
    if (SUCCEEDED(hr)) IInkExtendedProperty_Release(prop);
    V_VT(&item) = VT_UNKNOWN;
    V_UNKNOWN(&item) = &yes;
    SafeArrayPutElement(V_ARRAY(&v), &i, &item);
    hr = IInkExtendedProperties_Add(props, name, v, &prop);
    ok(hr == E_INVALIDARG && !prop, "0x%08lx\n", hr);
    VariantClear(&v);
    ok(yes_refs == 1, "%ld references\n", yes_refs);
    /* The refused data did not replace the data that was there */
    V_VT(&item) = VT_BSTR;
    V_BSTR(&item) = name;
    hr = IInkExtendedProperties_Item(props, item, &prop);
    ok(hr == S_OK, "0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IInkExtendedProperty_get_Data(prop, &v);
        ok(hr == S_OK && V_VT(&v) == (VT_ARRAY | VT_I4), "0x%08lx type 0x%x\n", hr, V_VT(&v));
        VariantClear(&v);
        IInkExtendedProperty_Release(prop);
    }
    IInkExtendedProperties_Release(props);
    SysFreeString(name);

    /* A deleted stroke does not come back in a copy; the others do */
    IInkDisp_DeleteStroke(ink, s1);
    hr = IInkDisp_ExtractStrokes(ink, strokes, IEF_CopyFromOriginal, &copy);
    ok(hr == S_OK, "0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        ok(StrokeCount(copy) == 1 && StrokeCount(ink) == 1, "%ld and %ld strokes\n", StrokeCount(copy), StrokeCount(ink));
        IInkDisp_Release(copy);
    }
    hr = IInkDisp_ExtractStrokes(ink, strokes, IEF_RemoveFromOriginal, &copy);
    ok(hr == S_OK, "0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        ok(StrokeCount(copy) == 1 && StrokeCount(ink) == 0, "%ld and %ld strokes\n", StrokeCount(copy), StrokeCount(ink));
        /* Now both are deleted: nothing to add */
        Create(&CLSID_InkRectangle, &IID_IInkRectangle, (void **)&rect);
        IInkRectangle_SetRectangle(rect, 0, 0, 50, 70);
        hr = IInkDisp_AddStrokesAtRectangle(copy, strokes, rect);
        ok(hr == S_OK, "0x%08lx\n", hr);
        ok(StrokeCount(copy) == 1, "%ld strokes\n", StrokeCount(copy));
        IInkRectangle_Release(rect);
        IInkDisp_Release(copy);
    }
    /* A collection takes a deleted stroke */
    IInkStrokes_Remove(strokes, s1);
    hr = IInkStrokes_Add(strokes, s1);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkStrokes_Remove(strokes, s1);
    IInkStrokes_get_Count(strokes, &count);
    ok(count == 1, "%ld strokes\n", count);

    IInkStrokes_Release(strokes);
    IInkStrokeDisp_Release(s1);
    IInkStrokeDisp_Release(s2);
    ok(IInkDisp_Release(ink) == 0, "The ink stays\n");
}

/* Which data a property takes, and the type that comes back */
static void Test_PropertyTypes(void)
{
    static const struct { VARTYPE type, element; ULONG count; HRESULT hr; VARTYPE back; } types[] =
    {
        { VT_CY, 0, 0, E_INVALIDARG },
        { VT_BOOL, 0, 0, S_OK, VT_BOOL },
        { VT_DATE, 0, 0, S_OK, VT_DATE },
        { VT_ERROR, 0, 0, E_INVALIDARG },
        { VT_ARRAY | VT_CY, 0, 2, E_INVALIDARG },
        { VT_ARRAY | VT_BOOL, 0, 2, S_OK, VT_ARRAY | VT_BOOL },
        { VT_ARRAY | VT_DECIMAL, 0, 2, S_OK, VT_ARRAY | VT_DECIMAL },
        { VT_ARRAY | VT_BSTR, 0, 2, E_INVALIDARG },
        { VT_ARRAY | VT_UI1, 0, 0, E_INVALIDARG },
        { VT_ARRAY | VT_I2, 0, 0, E_INVALIDARG },
        { VT_ARRAY | VT_I4, 0, 0, E_INVALIDARG },
        { VT_ARRAY | VT_R4, 0, 0, E_INVALIDARG },
        { VT_ARRAY | VT_R8, 0, 0, E_INVALIDARG },
        { VT_ARRAY | VT_BOOL, 0, 0, E_INVALIDARG },
        { VT_ARRAY | VT_DATE, 0, 0, E_INVALIDARG },
        { VT_ARRAY | VT_VARIANT, 0, 0, E_INVALIDARG },
        /* Variants of one type come back as an array of this type */
        { VT_ARRAY | VT_VARIANT, VT_EMPTY, 2, E_INVALIDARG },
        { VT_ARRAY | VT_VARIANT, VT_NULL, 2, E_INVALIDARG },
        { VT_ARRAY | VT_VARIANT, VT_R4, 2, E_INVALIDARG },
        { VT_ARRAY | VT_VARIANT, VT_CY, 2, E_INVALIDARG },
        { VT_ARRAY | VT_VARIANT, VT_ERROR, 2, E_INVALIDARG },
        { VT_ARRAY | VT_VARIANT, VT_BSTR, 2, E_INVALIDARG },
        { VT_ARRAY | VT_VARIANT, VT_UI1, 2, S_OK, VT_ARRAY | VT_UI1 },
        { VT_ARRAY | VT_VARIANT, VT_I2, 2, S_OK, VT_ARRAY | VT_I2 },
        { VT_ARRAY | VT_VARIANT, VT_I4, 2, S_OK, VT_ARRAY | VT_I4 },
        { VT_ARRAY | VT_VARIANT, VT_UI4, 2, S_OK, VT_ARRAY | VT_UI4 },
        { VT_ARRAY | VT_VARIANT, VT_I8, 2, S_OK, VT_ARRAY | VT_I8 },
        { VT_ARRAY | VT_VARIANT, VT_R8, 2, S_OK, VT_ARRAY | VT_R8 },
        { VT_ARRAY | VT_VARIANT, VT_DATE, 2, S_OK, VT_ARRAY | VT_DATE },
        { VT_ARRAY | VT_VARIANT, VT_BOOL, 2, S_OK, VT_ARRAY | VT_BOOL },
        { VT_ARRAY | VT_VARIANT, VT_DECIMAL, 2, S_OK, VT_ARRAY | VT_DECIMAL },
    };
    BSTR name = SysAllocString(name_a);
    IInkExtendedProperties *props;
    IInkExtendedProperty *prop;
    IInkDisp *ink;
    VARIANT v, *items;
    BYTE *values, *second;
    HRESULT hr;
    UINT i;

    hr = Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&ink);
    if (FAILED(hr)) return;
    IInkDisp_get_ExtendedProperties(ink, &props);
    for (i = 0; i < _countof(types); i++)
    {
        memset(&v, 0, sizeof(v));
        V_VT(&v) = types[i].type;
        if (types[i].type & VT_ARRAY) V_ARRAY(&v) = SafeArrayCreateVector(types[i].type & VT_TYPEMASK, 0, types[i].count);
        if (types[i].element)
        {
            /* A number of any type here has a 7 in its lowest byte; a string has no text */
            SafeArrayAccessData(V_ARRAY(&v), (void **)&items);
            V_VT(&items[0]) = V_VT(&items[1]) = types[i].element;
            if (types[i].element != VT_BSTR) V_I4(&items[1]) = 7;
            SafeArrayUnaccessData(V_ARRAY(&v));
        }
        prop = NULL;
        hr = IInkExtendedProperties_Add(props, name, v, &prop);
        ok(hr == types[i].hr, "Type 0x%x of 0x%x: 0x%08lx\n", types[i].type, types[i].element, hr);
        VariantClear(&v);
        if (!prop) continue;
        IInkExtendedProperty_get_Data(prop, &v);
        ok(V_VT(&v) == types[i].back, "Type 0x%x of 0x%x comes back as 0x%x\n", types[i].type, types[i].element, V_VT(&v));
        if (types[i].element && V_VT(&v) == types[i].back && is_reactos()) /* Windows was asked for the type only */
        {
            SafeArrayAccessData(V_ARRAY(&v), (void **)&values);
            second = values + SafeArrayGetElemsize(V_ARRAY(&v));
            if (types[i].element == VT_DECIMAL) second = (BYTE *)&((DECIMAL *)second)->Lo32;
            ok(values[0] == 0 && *second == 7, "Type 0x%x: %d %d\n", types[i].element, values[0], *second);
            SafeArrayUnaccessData(V_ARRAY(&v));
        }
        VariantClear(&v);
        IInkExtendedProperty_Release(prop);
    }
    IInkExtendedProperties_Release(props);
    ok(IInkDisp_Release(ink) == 0, "The ink stays\n");
    SysFreeString(name);
}

#define ok_pen(stroke, thousandths, l, t, r, b) ok_pen_(__LINE__, stroke, thousandths, l, t, r, b)
static void ok_pen_(int line, IInkStrokeDisp *stroke, LONG thousandths, LONG l, LONG t, LONG r, LONG b)
{
    IInkDrawingAttributes *attrs = NULL;
    IInkRectangle *rect = NULL;
    float width = -1;

    IInkStrokeDisp_get_DrawingAttributes(stroke, &attrs);
    if (attrs)
    {
        IInkDrawingAttributes_get_Width(attrs, &width);
        IInkDrawingAttributes_Release(attrs);
    }
    ok_(__FILE__, line)(fabs(width * 1000 - thousandths) < 1, "The pen has %ld thousandths, expected %ld\n", (LONG)(width * 1000), thousandths);
    IInkStrokeDisp_GetBoundingBox(stroke, IBBM_Default, &rect);
    ok_box_(line, rect, l, t, r, b);
}

static const LONG three_points[3][4] = { { 200, 200, 600, 200 }, { 200, 500, 1900, 900 }, { 200, 400, 600, 400 } };

static IInkDisp *NewThree(IInkStrokeDisp **s, IInkStrokes **strokes)
{
    IInkDisp *ink;
    LONG i;

    if (FAILED(Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&ink))) return NULL;
    for (i = 0; i < 3; i++) s[i] = NewStroke(ink, three_points[i], 4);
    IInkDisp_get_Strokes(ink, strokes);
    return ink;
}

static void FreeThree(IInkDisp *ink, IInkStrokeDisp **s, IInkStrokes *strokes)
{
    LONG i;

    IInkStrokes_Release(strokes);
    for (i = 0; i < 3; i++) IInkStrokeDisp_Release(s[i]);
    ok(IInkDisp_Release(ink) == 0, "The ink stays\n");
}

/* A stroke whose attributes nobody has asked for: the first answer has the pen of the transforms before it, later ones
 * change the box only */
static void Test_PenOfStroke(void)
{
    static const LONG points[] = { 100, -200, 300, 400, -500, 600 };
    static const struct { XFORM xf; LONG box[4]; } steps[] =
    {
        { { 2.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f }, { -1053, -453, 654, 1254 } },
        { { 3.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f }, { -3092, -492, 1893, 1293 } },
        { { 0.6f, 0.8f, -0.8f, 0.6f, 0.0f, 0.0f }, { -2852, -1772, 773, 2013 } },
        { { 0.5f, 0.0f, 0.0f, 0.5f, 100.0f, 100.0f }, { -1326, -786, 487, 1107 } },
    };
    IInkTransform *transform;
    IInkStrokeDisp *stroke;
    IInkDisp *ink;
    HRESULT hr;
    UINT i;

    if (FAILED(Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&ink))) return;
    Create(&CLSID_InkTransform, &IID_IInkTransform, (void **)&transform);
    stroke = NewStroke(ink, points, 6);
    for (i = 0; i < _countof(steps); i++)
    {
        const XFORM *xf = &steps[i].xf;
        const LONG *box = steps[i].box;

        IInkTransform_SetTransform(transform, xf->eM11, xf->eM12, xf->eM21, xf->eM22, xf->eDx, xf->eDy);
        hr = IInkStrokeDisp_Transform(stroke, transform, VARIANT_TRUE);
        ok(hr == S_OK, "0x%08lx\n", hr);
        ok_pen(stroke, 106000, box[0], box[1], box[2], box[3]);
    }
    IInkStrokeDisp_Release(stroke);
    IInkTransform_Release(transform);
    ok(IInkDisp_Release(ink) == 0, "The ink stays\n");
}

/* The box of the strokes with their pens gets the size of the rectangle, and the pens are scaled */
static void Test_AddAtRectangle(void)
{
    static const struct { LONG rect[4]; LONG points[3][4]; LONG pen; LONG boxes[3][4]; } cases[] =
    {
        { { 0, 0, 2000, 1000 }, { { 30, 35, 486, 35 }, { 30, 433, 1969, 964 }, { 30, 300, 486, 300 } }, 65238,
          { { -3, 2, 520, 69 }, { -3, 400, 2003, 998 }, { -3, 267, 520, 334 } } },
        { { 300, 500, 400, 600 }, { { 301, 503, 324, 503 }, { 301, 543, 398, 596 }, { 301, 530, 324, 530 } }, 4613,
          { { 299, 501, 327, 506 }, { 299, 541, 401, 599 }, { 299, 528, 327, 533 } } },
        { { -200, -300, 100, 5000 }, { { -196, -117, -127, -117 }, { -196, 1995, 95, 4810 }, { -196, 1291, -127, 1291 } }, 58168,
          { { -225, -146, -97, -87 }, { -225, 1966, 125, 4840 }, { -225, 1262, -97, 1321 } } },
    };
    IInkStrokeDisp *s[3], *copy;
    IInkStrokes *strokes, *copies;
    IInkDisp *ink, *to;
    IInkRectangle *rect;
    HRESULT hr;
    UINT i;
    LONG k;

    ink = NewThree(s, &strokes);
    if (!ink) return;
    Create(&CLSID_InkRectangle, &IID_IInkRectangle, (void **)&rect);
    for (i = 0; i < _countof(cases); i++)
    {
        const LONG *r = cases[i].rect;

        Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&to);
        IInkRectangle_SetRectangle(rect, r[1], r[0], r[3], r[2]);
        hr = IInkDisp_AddStrokesAtRectangle(to, strokes, rect);
        ok(hr == S_OK, "0x%08lx\n", hr);
        IInkDisp_get_Strokes(to, &copies);
        for (k = 0; k < 3; k++)
        {
            const LONG *box = cases[i].boxes[k];

            hr = IInkStrokes_Item(copies, k, &copy);
            ok(hr == S_OK, "0x%08lx\n", hr);
            if (FAILED(hr)) continue;
            ok_points(copy, cases[i].points[k], 4);
            ok_pen(copy, cases[i].pen, box[0], box[1], box[2], box[3]);
            IInkStrokeDisp_Release(copy);
        }
        IInkStrokes_Release(copies);
        ok(IInkDisp_Release(to) == 0, "The ink stays\n");
    }
    IInkRectangle_Release(rect);
    FreeThree(ink, s, strokes);
}

/* One rule for a pen that would not fit into a LONG: the call is refused and no stroke is changed or added */
static void Test_PenTooLarge(void)
{
    static const LONG points[] = { 0, 0, 10, 0 };
    IInkTransform *transform;
    IInkStrokeDisp *stroke;
    IInkStrokes *strokes;
    IInkRectangle *rect;
    IInkDisp *ink, *to;
    LONG count = -1;
    HRESULT hr;

    if (!is_reactos())
    {
        skip("The rule is ours\n");
        return;
    }
    if (FAILED(Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&ink))) return;
    Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&to);
    Create(&CLSID_InkTransform, &IID_IInkTransform, (void **)&transform);
    Create(&CLSID_InkRectangle, &IID_IInkRectangle, (void **)&rect);
    stroke = NewStroke(ink, points, 4);
    IInkDisp_get_Strokes(ink, &strokes);

    IInkTransform_ScaleTransform(transform, 1e8f, 1e8f);
    hr = IInkStrokeDisp_Transform(stroke, transform, VARIANT_TRUE);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    hr = IInkStrokes_Transform(strokes, transform, VARIANT_TRUE);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);

    IInkRectangle_SetRectangle(rect, LONG_MIN, LONG_MIN, LONG_MAX, LONG_MAX);
    hr = IInkDisp_AddStrokesAtRectangle(to, strokes, rect);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    IInkStrokes_Release(strokes);
    IInkDisp_get_Strokes(to, &strokes);
    IInkStrokes_get_Count(strokes, &count);
    ok(count == 0, "%ld strokes\n", count);

    ok_points(stroke, points, 4);
    ok_pen(stroke, 53000, -26, -26, 37, 27);
    IInkStrokes_Release(strokes);
    IInkStrokeDisp_Release(stroke);
    IInkRectangle_Release(rect);
    IInkTransform_Release(transform);
    IInkDisp_Release(to);
    IInkDisp_Release(ink);
}

/* A collection keeps a stroke that was deleted from the ink; its methods change the others */
static void Test_DeletedInCollection(void)
{
    enum { MODIFY, TRANSFORM, TRANSFORM_PEN, FIT, MOVE, SCALE, ROTATE, SHEAR, STEPS };
    static const LONG expected[STEPS][2][4] =
    {
        { { 200, 200, 600, 200 }, { 200, 400, 600, 400 } },
        { { 400, 400, 1200, 400 }, { 400, 800, 1200, 800 } },
        { { 400, 400, 1200, 400 }, { 400, 800, 1200, 800 } },
        { { 26, 26, 1974, 26 }, { 26, 974, 1974, 974 } },
        { { 210, 220, 610, 220 }, { 210, 420, 610, 420 } },
        { { 400, 400, 1200, 400 }, { 400, 800, 1200, 800 } },
        { { -200, 200, -200, 600 }, { -400, 200, -400, 600 } },
        { { 200, 300, 600, 500 }, { 200, 500, 600, 700 } },
    };
    static const LONG pens[STEPS] = { 200000, 53000, 106000, 53000, 53000, 53000, 53000, 53000 };
    IInkDrawingAttributes *attrs;
    IInkTransform *transform;
    IInkRenderer *renderer;
    IInkStrokeDisp *s[3];
    IInkStrokes *strokes;
    IInkRectangle *rect;
    IInkDisp *ink;
    LONG count;
    float width;
    HRESULT hr;
    int step, k;

    for (step = 0; step < STEPS; step++)
    {
        ink = NewThree(s, &strokes);
        if (!ink) return;
        IInkDisp_DeleteStroke(ink, s[1]);
        IInkStrokes_get_Count(strokes, &count);
        ok(count == 3, "%ld strokes\n", count);
        Create(&CLSID_InkTransform, &IID_IInkTransform, (void **)&transform);
        IInkTransform_ScaleTransform(transform, 2.0f, 2.0f);
        Create(&CLSID_InkDrawingAttributes, &IID_IInkDrawingAttributes, (void **)&attrs);
        IInkDrawingAttributes_put_Width(attrs, 200.0f);
        Create(&CLSID_InkRectangle, &IID_IInkRectangle, (void **)&rect);
        IInkRectangle_SetRectangle(rect, 0, 0, 1000, 2000);
        switch (step)
        {
            case MODIFY: hr = IInkStrokes_ModifyDrawingAttributes(strokes, attrs); break;
            case TRANSFORM: hr = IInkStrokes_Transform(strokes, transform, VARIANT_FALSE); break;
            case TRANSFORM_PEN: hr = IInkStrokes_Transform(strokes, transform, VARIANT_TRUE); break;
            case FIT: hr = IInkStrokes_ScaleToRectangle(strokes, rect); break;
            case MOVE: hr = IInkStrokes_Move(strokes, 10.0f, 20.0f); break;
            case SCALE: hr = IInkStrokes_ScaleTransform(strokes, 2.0f, 2.0f); break;
            case ROTATE: hr = IInkStrokes_Rotate(strokes, 90.0f, 0.0f, 0.0f); break;
            default: hr = IInkStrokes_Shear(strokes, 0.5f, 0.0f); break;
        }
        ok(hr == S_OK, "Step %d: 0x%08lx\n", step, hr);
        IInkRectangle_Release(rect);
        IInkDrawingAttributes_Release(attrs);
        IInkTransform_Release(transform);
        for (k = 0; k < 2; k++)
        {
            ok_points(s[2 * k], expected[step][k], 4);
            width = -1;
            hr = IInkStrokeDisp_get_DrawingAttributes(s[2 * k], &attrs);
            ok(hr == S_OK, "0x%08lx\n", hr);
            if (FAILED(hr)) continue;
            IInkDrawingAttributes_get_Width(attrs, &width);
            ok(width * 1000 == pens[step], "Step %d: width %d thousandths\n", step, (int)(width * 1000));
            IInkDrawingAttributes_Release(attrs);
        }
        attrs = NULL;
        hr = IInkStrokeDisp_get_DrawingAttributes(s[1], &attrs);
        ok(hr == TPC_E_INVALID_STROKE, "0x%08lx\n", hr);
        rect = NULL;
        hr = IInkStrokeDisp_GetBoundingBox(s[1], IBBM_Default, &rect);
        ok(hr == TPC_E_INVALID_STROKE, "0x%08lx\n", hr);
        FreeThree(ink, s, strokes);
    }

    ink = NewThree(s, &strokes);
    if (!ink) return;
    IInkDisp_DeleteStroke(ink, s[1]);
    rect = NULL;
    hr = IInkStrokes_GetBoundingBox(strokes, IBBM_Default, &rect);
    ok(hr == S_OK, "0x%08lx\n", hr);
    ok_box(rect, 174, 174, 627, 427);
    Create(&CLSID_InkRenderer, &IID_IInkRenderer, (void **)&renderer);
    rect = NULL;
    hr = IInkRenderer_Measure(renderer, strokes, &rect);
    ok(hr == S_OK, "0x%08lx\n", hr);
    ok_box(rect, 174, 174, 627, 427);
    rect = NULL;
    hr = IInkRenderer_MeasureStroke(renderer, s[1], NULL, &rect);
    ok(hr == TPC_E_INVALID_STROKE, "0x%08lx\n", hr);

    /* Nothing is left: the renderer still tells a box of one pixel */
    IInkDisp_DeleteStroke(ink, s[0]);
    IInkDisp_DeleteStroke(ink, s[2]);
    rect = NULL;
    hr = IInkStrokes_GetBoundingBox(strokes, IBBM_Default, &rect);
    ok(hr == S_OK, "0x%08lx\n", hr);
    ok_box(rect, 0, 0, 0, 0);
    rect = NULL;
    hr = IInkRenderer_Measure(renderer, strokes, &rect);
    ok(hr == S_OK, "0x%08lx\n", hr);
    ok_box(rect, 0, 0, 1, 1);
    hr = IInkStrokes_Move(strokes, 10.0f, 20.0f);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkRenderer_Release(renderer);
    FreeThree(ink, s, strokes);
}

static void ok_first_pen_(int line, IInkDisp *ink, LONG width, LONG height)
{
    IInkDrawingAttributes *attrs;
    IInkStrokeDisp *stroke;
    IInkStrokes *strokes;
    float w = -1, h = -1;

    IInkDisp_get_Strokes(ink, &strokes);
    IInkStrokes_Item(strokes, 0, &stroke);
    IInkStrokeDisp_get_DrawingAttributes(stroke, &attrs);
    IInkDrawingAttributes_get_Width(attrs, &w);
    IInkDrawingAttributes_get_Height(attrs, &h);
    ok_(__FILE__, line)(w == width && h == height, "The pen has %d by %d, expected %ld by %ld\n", (int)w, (int)h, width, height);
    IInkDrawingAttributes_Release(attrs);
    IInkStrokeDisp_Release(stroke);
    IInkStrokes_Release(strokes);
}
#define ok_first_pen(ink, width, height) ok_first_pen_(__LINE__, ink, width, height)

/* The pen after a transform of a list with the pen: a round one is told as high as it is wide. Copies have the same */
static void Test_PenAfterTransform(void)
{
    enum { NEW, ASKED, MODIFIED, STEPS };
    IInkDrawingAttributes *attrs;
    IInkTransform *transform;
    IInkStrokes *strokes;
    IInkStrokeDisp *s[3];
    IInkDisp *ink, *copy;
    LONG size;
    HRESULT hr;
    int step;

    for (step = 0; step < STEPS; step++)
    {
        winetest_push_context("Step %d", step);
        ink = NewThree(s, &strokes);
        if (!ink) return;
        if (step == ASKED) ok_first_pen(ink, 53, 1);
        if (step == MODIFIED)
        {
            Create(&CLSID_InkDrawingAttributes, &IID_IInkDrawingAttributes, (void **)&attrs);
            IInkDrawingAttributes_put_Width(attrs, 200.0f);
            hr = IInkStrokes_ModifyDrawingAttributes(strokes, attrs);
            ok(hr == S_OK, "0x%08lx\n", hr);
            IInkDrawingAttributes_Release(attrs);
        }
        Create(&CLSID_InkTransform, &IID_IInkTransform, (void **)&transform);
        IInkTransform_ScaleTransform(transform, 2.0f, 2.0f);
        hr = IInkStrokes_Transform(strokes, transform, VARIANT_TRUE);
        ok(hr == S_OK, "0x%08lx\n", hr);
        IInkTransform_Release(transform);
        size = step == MODIFIED ? 400 : 106;

        hr = IInkDisp_Clone(ink, &copy);
        ok(hr == S_OK, "0x%08lx\n", hr);
        if (SUCCEEDED(hr))
        {
            ok_first_pen(copy, size, size);
            IInkDisp_Release(copy);
        }
        hr = IInkDisp_ExtractStrokes(ink, strokes, IEF_CopyFromOriginal, &copy);
        ok(hr == S_OK, "0x%08lx\n", hr);
        if (SUCCEEDED(hr))
        {
            ok_first_pen(copy, size, size);
            IInkDisp_Release(copy);
        }
        ok_first_pen(ink, size, size);
        FreeThree(ink, s, strokes);
        winetest_pop_context();
    }
}

/* A rectangle that is turned round takes no strokes */
static void Test_TurnedRectangle(void)
{
    static const LONG rects[][4] = { { 0, 2000, 1000, 0 }, { 1000, 0, 0, 2000 }, { 1000, 2000, 0, 0 } };
    IInkStrokes *strokes, *added;
    IInkStrokeDisp *s[3];
    IInkRectangle *rect;
    IInkDisp *ink, *to;
    LONG count;
    HRESULT hr;
    UINT i;

    ink = NewThree(s, &strokes);
    if (!ink) return;
    Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&to);
    Create(&CLSID_InkRectangle, &IID_IInkRectangle, (void **)&rect);
    for (i = 0; i < _countof(rects); i++)
    {
        hr = IInkRectangle_SetRectangle(rect, rects[i][0], rects[i][1], rects[i][2], rects[i][3]);
        ok(hr == S_OK, "%u: 0x%08lx\n", i, hr);
        hr = IInkDisp_AddStrokesAtRectangle(to, strokes, rect);
        ok(hr == E_INVALIDARG, "%u: 0x%08lx\n", i, hr);
        count = -1;
        IInkDisp_get_Strokes(to, &added);
        IInkStrokes_get_Count(added, &count);
        ok(count == 0, "%u: %ld strokes\n", i, count);
        IInkStrokes_Release(added);
    }
    IInkRectangle_Release(rect);
    ok(IInkDisp_Release(to) == 0, "The ink stays\n");
    FreeThree(ink, s, strokes);
}

/* 16777218 numbers in one stroke */
static void Test_LongStroke(void)
{
    const ULONG numbers = 0x1000002;
    IInkStrokeDisp *stroke = NULL;
    VARIANT v, none;
    IInkDisp *ink;
    LONG count = -1;
    HRESULT hr;

    VariantInit(&none);
    V_VT(&v) = VT_ARRAY | VT_I4;
    V_ARRAY(&v) = SafeArrayCreateVector(VT_I4, 0, numbers);
    if (!V_ARRAY(&v))
    {
        skip("No memory\n");
        return;
    }
    if (SUCCEEDED(Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&ink)))
    {
        hr = IInkDisp_CreateStroke(ink, v, none, &stroke);
        ok(hr == S_OK, "0x%08lx\n", hr);
        if (stroke)
        {
            IInkStrokeDisp_get_PacketCount(stroke, &count);
            ok(count == (LONG)numbers / 2, "%ld points\n", count);
            IInkStrokeDisp_Release(stroke);
        }
        ok(IInkDisp_Release(ink) == 0, "The ink stays\n");
    }
    VariantClear(&v);
}

static void Test_Transform(void)
{
    IInkTransform *transform;
    float m[6];
    HRESULT hr;

    hr = Create(&CLSID_InkTransform, &IID_IInkTransform, (void **)&transform);
    if (FAILED(hr)) return;
#define GET() IInkTransform_GetTransform(transform, &m[0], &m[1], &m[2], &m[3], &m[4], &m[5])
#define ok_matrix(a, b, c, d, e, f) \
    ok(fabs(m[0] - (a)) < 0.001 && fabs(m[1] - (b)) < 0.001 && fabs(m[2] - (c)) < 0.001 && fabs(m[3] - (d)) < 0.001 && \
       fabs(m[4] - (e)) < 0.001 && fabs(m[5] - (f)) < 0.001, "%d %d %d %d %d %d (thousandths)\n", (int)(m[0] * 1000), \
       (int)(m[1] * 1000), (int)(m[2] * 1000), (int)(m[3] * 1000), (int)(m[4] * 1000), (int)(m[5] * 1000))
    hr = GET();
    ok(hr == S_OK, "0x%08lx\n", hr);
    ok_matrix(1, 0, 0, 1, 0, 0);
    IInkTransform_Translate(transform, 5.0f, -7.0f);
    GET();
    ok_matrix(1, 0, 0, 1, 5, -7);
    IInkTransform_SetTransform(transform, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f);
    IInkTransform_get_eM21(transform, &m[0]);
    ok(m[0] == 3.0f, "eM21 is %d\n", (int)m[0]);
    IInkTransform_Reset(transform);
    IInkTransform_Rotate(transform, 90.0f, 0.0f, 0.0f);
    GET();
    ok_matrix(0, 1, -1, 0, 0, 0);
    IInkTransform_Translate(transform, 10.0f, 20.0f);
    GET();
    ok_matrix(0, 1, -1, 0, 10, 20);
    IInkTransform_Reset(transform);
    IInkTransform_Shear(transform, 2.0f, 3.0f);
    GET();
    ok_matrix(1, 2, 3, 1, 0, 0);
    IInkTransform_Reset(transform);
    IInkTransform_Translate(transform, 10.0f, 20.0f);
    IInkTransform_ScaleTransform(transform, 2.0f, 3.0f);
    GET();
    ok_matrix(2, 0, 0, 3, 20, 60);
    hr = IInkTransform_GetTransform(transform, NULL, &m[1], &m[2], &m[3], &m[4], &m[5]);
    ok(hr == E_POINTER, "0x%08lx\n", hr);
    ok(IInkTransform_Release(transform) == 0, "The transform stays\n");
}

static IInkDisp *shared_ink;

static DWORD WINAPI Worker(void *arg)
{
    static const LONG points[] = { 0, 0, 10, 10 };
    LONG i, count;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    for (i = 0; i < 400; i++)
    {
        IInkStrokeDisp *stroke = NewStroke(shared_ink, points, 4);
        IInkStrokes *strokes = NULL;
        if (!stroke) break;
        IInkDisp_get_Strokes(shared_ink, &strokes);
        if (strokes)
        {
            IInkStrokes_get_Count(strokes, &count);
            IInkStrokes_Move(strokes, 1.0f, 0.0f);
            IInkStrokes_Release(strokes);
        }
        if (i & 1) IInkDisp_DeleteStroke(shared_ink, stroke);
        IInkStrokeDisp_Release(stroke);
    }
    CoUninitialize();
    return i;
}

static void Test_Threads(void)
{
    HANDLE threads[4];
    DWORD code, wait;
    HRESULT hr;
    UINT i;

    hr = Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&shared_ink);
    if (FAILED(hr)) return;
    for (i = 0; i < _countof(threads); i++) threads[i] = CreateThread(NULL, 0, Worker, NULL, 0, NULL);
    wait = WaitForMultipleObjects(_countof(threads), threads, TRUE, 40000);
    ok(wait == WAIT_OBJECT_0, "The threads do not end: %lu\n", wait);
    for (i = 0; i < _countof(threads); i++)
    {
        GetExitCodeThread(threads[i], &code);
        ok(code == 400, "Thread %u: %lu\n", i, code);
        CloseHandle(threads[i]);
    }
    if (wait != WAIT_OBJECT_0) return;
    ok(StrokeCount(shared_ink) == 800, "%ld strokes\n", StrokeCount(shared_ink));
    ok(IInkDisp_Release(shared_ink) == 0, "The ink stays\n");
}

START_TEST(InkObjects)
{
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (Test_Classes())
    {
        Test_Attributes();
        Test_Properties();
        Test_CreateStroke();
        Test_StrokeTransforms();
        Test_ScaleToRectangle();
        Test_Collections();
        Test_Foreign();
        Test_Transform();
        Test_PropertyTypes();
        Test_PenOfStroke();
        Test_AddAtRectangle();
        Test_PenTooLarge();
        Test_DeletedInCollection();
        Test_PenAfterTransform();
        Test_TurnedRectangle();
        Test_LongStroke();
        Test_Threads();
    }
    CoUninitialize();
}
