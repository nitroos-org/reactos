#pragma once

#define COBJMACROS
#include <apitest.h>
#include <wingdi.h>
#include <winuser.h>
#include <objbase.h>
#include <oleauto.h>
#include <msinkaut.h>

extern const GUID CLSID_InkDisp, CLSID_InkDrawingAttributes, CLSID_InkRectangle, CLSID_InkTransform, CLSID_InkRenderer;

static inline HRESULT Create(REFCLSID clsid, REFIID iid, void **out)
{
    *out = NULL;
    return CoCreateInstance(clsid, NULL, CLSCTX_INPROC_SERVER, iid, out);
}

/* A number that C has no literal for: infinite or not a number */
static inline float FloatFromBits(DWORD bits)
{
    float value;

    memcpy(&value, &bits, sizeof(value));
    return value;
}
#define FLOAT_INFINITE FloatFromBits(0x7f800000)
#define FLOAT_NAN      FloatFromBits(0x7fc00000)

/* The array belongs to the caller */
static inline VARIANT LongArray(const LONG *values, LONG count)
{
    VARIANT v;
    LONG i;

    V_VT(&v) = VT_ARRAY | VT_I4;
    V_ARRAY(&v) = SafeArrayCreateVector(VT_I4, 0, count);
    for (i = 0; i < count; i++) SafeArrayPutElement(V_ARRAY(&v), &i, (void *)&values[i]);
    return v;
}

static inline IInkStrokeDisp *NewStroke(IInkDisp *ink, const LONG *values, LONG count)
{
    IInkStrokeDisp *stroke = NULL;
    VARIANT data = LongArray(values, count), none;
    HRESULT hr;

    VariantInit(&none);
    hr = IInkDisp_CreateStroke(ink, data, none, &stroke);
    ok(hr == S_OK, "CreateStroke returned 0x%08lx\n", hr);
    VariantClear(&data);
    return stroke;
}
