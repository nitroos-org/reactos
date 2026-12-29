/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Ink objects: shared declarations
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

#include <stdarg.h>
#include <math.h>
#include <float.h>
#include <limits.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <objbase.h>
#include <oleauto.h>
#include <olectl.h>
#include <msinkaut.h>
#include <inkobj_classes.h>
#include <wine/debug.h>

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

/* One message for each method */
#define FIXME_ONCE() \
    do { static BOOL once; if (!once) FIXME("not implemented\n"); once = TRUE; } while (0)

/* The number of COM objects alive */
extern LONG g_objects;

/* One lock for the data of all objects. The classes are registered for both apartments, so any thread may call them. */
extern CRITICAL_SECTION g_lock;

struct CLock
{
    CLock() { EnterCriticalSection(&g_lock); }
    ~CLock() { LeaveCriticalSection(&g_lock); }
};

struct CAlloc
{
    static void *operator new(size_t size) throw() { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
    static void operator delete(void *p) { HeapFree(GetProcessHeap(), 0, p); }
};

/* Common part of the objects. "Self" is an interface ID that only the objects of this module know: it leads from an
 * interface pointer of a caller back to the object. Vtable is the one of the class; it tells the object from one that
 * somebody else implements and that answers every interface ID. */
template <class I, const IID *Iid, const IID *Self>
struct CObj : public I, public CAlloc
{
    LONG m_refs;
    static const void *Vtable;

    CObj() : m_refs(1) { InterlockedIncrement(&g_objects); }
    virtual ~CObj() { InterlockedDecrement(&g_objects); }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDispatch) || IsEqualIID(riid, *Iid) || IsEqualIID(riid, *Self))
        {
            Vtable = *(const void **)static_cast<I *>(this);
            *ppv = static_cast<I *>(this);
            this->AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_refs); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG refs = InterlockedDecrement(&m_refs);
        if (!refs) delete this;
        return refs;
    }

    /* Late binding needs the type library, which is not there */
    STDMETHODIMP GetTypeInfoCount(UINT *count)
    {
        if (!count) return E_POINTER;
        *count = 0;
        return S_OK;
    }
    STDMETHODIMP GetTypeInfo(UINT, LCID, ITypeInfo **info)
    {
        if (info) *info = NULL;
        return E_NOTIMPL;
    }
    STDMETHODIMP GetIDsOfNames(REFIID, LPOLESTR *, UINT count, LCID, DISPID *ids)
    {
        if (!ids) return E_POINTER;
        for (UINT i = 0; i < count; i++) ids[i] = DISPID_UNKNOWN;
        return E_NOTIMPL;
    }
    STDMETHODIMP Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS *, VARIANT *, EXCEPINFO *, UINT *) { return E_NOTIMPL; }
};

template <class I, const IID *Iid, const IID *Self>
const void *CObj<I, Iid, Self>::Vtable;

/* The object behind an interface pointer, with a reference; NULL if it is not one of ours. It may be code of the caller
 * that answers, so this is not for use with the lock held. */
template <class C, class I>
static inline C *GetObj(I *p, REFIID self)
{
    void *obj = NULL;
    if (!p || FAILED(p->QueryInterface(self, &obj)) || !obj) return NULL;
    if (*(const void **)obj != C::Vtable)
    {
        static_cast<IUnknown *>(obj)->Release();
        return NULL;
    }
    return static_cast<C *>(static_cast<I *>(obj));
}

/* The public name of the answer when a stroke or a collection belongs to another ink object */
#ifndef E_INK_MISMATCHED_INK_OBJECT
#define E_INK_MISMATCHED_INK_OBJECT _HRESULT_TYPEDEF_(0x80280002)
#endif

extern const IID IID_CInk, IID_CStroke, IID_CStrokes, IID_CAttributes, IID_CProperties, IID_CProperty, IID_CRectangle, IID_CTransform, IID_CRenderer;

/* All packets of a stroke together have at most this many numbers: the sizes and indexes made from them stay small */
#define MAX_STROKE_VALUES 0x02000000

/* Matrices: a point is a row vector, as in GDI. The objects keep whatever a caller gives them. Before a matrix is used,
 * its elements have to be finite and at most XFORM_LIMIT, so that calculations in double precision stay finite. */
#define XFORM_LIMIT 1e12f
static inline BOOL IsValidElement(double v) { return v >= -XFORM_LIMIT && v <= XFORM_LIMIT; }
BOOL XfIsValid(const XFORM *m);
void XfIdentity(XFORM *m);
void XfMultiply(XFORM *m, const XFORM *a, const XFORM *b); /* m = first a, then b */
void XfRotation(XFORM *m, float degrees, float x, float y);
BOOL XfInvert(XFORM *m, const XFORM *a);
double XfPenScale(const XFORM *m); /* the square root of the determinant */
double RoundHalfEven(double v);
BOOL RoundToLong(double v, LONG *out);

struct CProperty : public CObj<IInkExtendedProperty, &IID_IInkExtendedProperty, &IID_CProperty>
{
    GUID m_guid;
    VARIANT m_data;

    CProperty() { VariantInit(&m_data); }
    ~CProperty() { VariantClear(&m_data); }
    void Replace(VARIANT *data);

    STDMETHODIMP get_Guid(BSTR *guid);
    STDMETHODIMP get_Data(VARIANT *data);
    STDMETHODIMP put_Data(VARIANT data);
};

struct CProperties : public CObj<IInkExtendedProperties, &IID_IInkExtendedProperties, &IID_CProperties>
{
    CProperty **m_items;
    LONG m_count, m_size;

    ~CProperties() { Clear(); HeapFree(GetProcessHeap(), 0, m_items); }
    LONG Find(REFGUID guid) const;
    HRESULT Set(REFGUID guid, const VARIANT *data, CProperty **item);
    HRESULT Place(REFGUID guid, VARIANT *data, CProperty **item);
    HRESULT CopyFrom(const CProperties *from);
    void RemoveAt(LONG index);

    STDMETHODIMP get_Count(LONG *count);
    STDMETHODIMP get__NewEnum(IUnknown **e);
    STDMETHODIMP Item(VARIANT id, IInkExtendedProperty **item);
    STDMETHODIMP Add(BSTR guid, VARIANT data, IInkExtendedProperty **item);
    STDMETHODIMP Remove(VARIANT id);
    STDMETHODIMP Clear();
    STDMETHODIMP DoesPropertyExist(BSTR guid, VARIANT_BOOL *exists);
};

struct INKPEN
{
    LONG Color, Transparency;
    float Width, Height;
    VARIANT_BOOL FitToCurve, IgnorePressure, AntiAliased;
    InkRasterOperation RasterOperation;
    InkPenTip PenTip;
};

void PenHalf(const INKPEN *pen, double scale, double *x, double *y); /* half of the size of the tip, in whole units */

struct CAttributes : public CObj<IInkDrawingAttributes, &IID_IInkDrawingAttributes, &IID_CAttributes>
{
    INKPEN m_pen;
    CProperties *m_props;

    CAttributes();
    ~CAttributes() { if (m_props) m_props->Release(); }
    BOOL IsValid() const { return m_props != NULL; }
    CAttributes *Copy() const;

#define INK_PROPERTY(type, name) STDMETHODIMP get_##name(type *value); STDMETHODIMP put_##name(type value);
    INK_PROPERTY(LONG, Color)
    INK_PROPERTY(float, Width)
    INK_PROPERTY(float, Height)
    INK_PROPERTY(VARIANT_BOOL, FitToCurve)
    INK_PROPERTY(VARIANT_BOOL, IgnorePressure)
    INK_PROPERTY(VARIANT_BOOL, AntiAliased)
    INK_PROPERTY(LONG, Transparency)
    INK_PROPERTY(InkRasterOperation, RasterOperation)
    INK_PROPERTY(InkPenTip, PenTip)
    STDMETHODIMP get_ExtendedProperties(IInkExtendedProperties **props);
    STDMETHODIMP Clone(IInkDrawingAttributes **attributes);
};

struct CRectangle : public CObj<IInkRectangle, &IID_IInkRectangle, &IID_CRectangle>
{
    RECT m_rect;

    BOOL IsValid() const { return TRUE; }
    INK_PROPERTY(LONG, Top)
    INK_PROPERTY(LONG, Left)
    INK_PROPERTY(LONG, Bottom)
    INK_PROPERTY(LONG, Right)
    INK_PROPERTY(RECT, Data)
    STDMETHODIMP GetRectangle(LONG *top, LONG *left, LONG *bottom, LONG *right);
    STDMETHODIMP SetRectangle(LONG top, LONG left, LONG bottom, LONG right);
};
HRESULT NewRectangle(const RECT *rect, IInkRectangle **out);

struct CTransform : public CObj<IInkTransform, &IID_IInkTransform, &IID_CTransform>
{
    XFORM m_xf;

    CTransform() { XfIdentity(&m_xf); }
    BOOL IsValid() const { return TRUE; }
    HRESULT Append(const XFORM *xf);
    STDMETHODIMP Reset();
    STDMETHODIMP Translate(float x, float y);
    STDMETHODIMP Rotate(float degrees, float x, float y);
    STDMETHODIMP Reflect(VARIANT_BOOL horizontally, VARIANT_BOOL vertically);
    STDMETHODIMP Shear(float x, float y);
    STDMETHODIMP ScaleTransform(float x, float y);
    STDMETHODIMP GetTransform(float *m11, float *m12, float *m21, float *m22, float *dx, float *dy);
    STDMETHODIMP SetTransform(float m11, float m12, float m21, float m22, float dx, float dy);
    INK_PROPERTY(float, eM11)
    INK_PROPERTY(float, eM12)
    INK_PROPERTY(float, eM21)
    INK_PROPERTY(float, eM22)
    INK_PROPERTY(float, eDx)
    INK_PROPERTY(float, eDy)
    INK_PROPERTY(XFORM, Data)
};
HRESULT ReadTransform(IInkTransform *transform, XFORM *xf);

/* One value of a packet, as the callers of CreateStroke describe it in binary form */
struct PACKETPROP
{
    GUID Guid;
    LONG Min, Max;
    LONG Units;
    float Resolution;
};
C_ASSERT(sizeof(PACKETPROP) == 32);

struct CInk;

/* Boxes, left, top, right and bottom: the points in one get their places in the other */
struct FIT
{
    double from[4], to[4];
    double pen_scale; /* what the pen is multiplied with */
};

/* A stroke belongs to its ink object, which frees it. As long as a caller holds a reference to the stroke, the stroke
 * holds one to the ink object; a stroke that was deleted from the ink goes away with the last reference to it. */
struct CStroke : public CObj<IInkStrokeDisp, &IID_IInkStrokeDisp, &IID_CStroke>
{
    CInk *m_ink;
    BOOL m_deleted;
    LONG m_id;
    LONG m_count; /* packets */
    LONG m_values; /* values of a packet */
    LONG m_x, m_y, m_pressure; /* their places in a packet; m_pressure is -1 if there is none */
    LONG *m_data;
    PACKETPROP *m_desc;
    CAttributes *m_attrs;
    /* What the transforms that were applied with the pen make of it. The first caller that asks for the attributes gets
     * them with this scale in the pen; from then on the object is also that of the callers and keeps its width. */
    double m_pen_scale;
    BOOL m_attrs_given;
    CProperties *m_props;

    CStroke(CInk *ink, LONG id);
    ~CStroke();
    HRESULT Init(LONG count, LONG values, const PACKETPROP *desc, const LONG *data);
    CStroke *Copy(CInk *ink, LONG id) const;
    void AddBounds(InkBoundingBoxMode mode, BOOL *any, double *box) const;
    BOOL CanScalePen(double by) const;
    HRESULT CheckTransform(const XFORM *xf, BOOL pen) const;
    HRESULT SetAttributes(CAttributes *attrs, BOOL given);
    void ApplyTransform(const XFORM *xf, BOOL pen);
    void ApplyFit(const FIT *fit);
    HRESULT DoTransform(const XFORM *xf, BOOL pen);
    HRESULT FindValue(BSTR name, LONG *place) const;
    HRESULT CheckRange(LONG index, LONG *count) const;
    HRESULT GetValues(LONG index, LONG count, const LONG *places, LONG places_count, VARIANT *out) const;

    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();

    STDMETHODIMP get_Id(LONG *id);
    STDMETHODIMP get_BezierPoints(VARIANT *points);
    STDMETHODIMP get_DrawingAttributes(IInkDrawingAttributes **attrs);
    STDMETHODIMP putref_DrawingAttributes(IInkDrawingAttributes *attrs);
    STDMETHODIMP get_Ink(IInkDisp **ink);
    STDMETHODIMP get_ExtendedProperties(IInkExtendedProperties **props);
    STDMETHODIMP get_PolylineCusps(VARIANT *cusps);
    STDMETHODIMP get_BezierCusps(VARIANT *cusps);
    STDMETHODIMP get_SelfIntersections(VARIANT *intersections);
    STDMETHODIMP get_PacketCount(LONG *count);
    STDMETHODIMP get_PacketSize(LONG *size);
    STDMETHODIMP get_PacketDescription(VARIANT *description);
    STDMETHODIMP get_Deleted(VARIANT_BOOL *deleted);
    STDMETHODIMP GetBoundingBox(InkBoundingBoxMode mode, IInkRectangle **rect);
    STDMETHODIMP FindIntersections(IInkStrokes *strokes, VARIANT *intersections);
    STDMETHODIMP GetRectangleIntersections(IInkRectangle *rect, VARIANT *intersections);
    STDMETHODIMP Clip(IInkRectangle *rect);
    STDMETHODIMP HitTestCircle(LONG x, LONG y, float radius, VARIANT_BOOL *hit);
    STDMETHODIMP NearestPoint(LONG x, LONG y, float *distance, float *point);
    STDMETHODIMP Split(float at, IInkStrokeDisp **stroke);
    STDMETHODIMP GetPacketDescriptionPropertyMetrics(BSTR name, LONG *min, LONG *max, TabletPropertyMetricUnit *units, float *resolution);
    STDMETHODIMP GetPoints(LONG index, LONG count, VARIANT *points);
    STDMETHODIMP SetPoints(VARIANT points, LONG index, LONG count, LONG *set);
    STDMETHODIMP GetPacketData(LONG index, LONG count, VARIANT *data);
    STDMETHODIMP GetPacketValuesByProperty(BSTR name, LONG index, LONG count, VARIANT *values);
    STDMETHODIMP SetPacketValuesByProperty(BSTR name, VARIANT values, LONG index, LONG count, LONG *set);
    STDMETHODIMP GetFlattenedBezierPoints(LONG error, VARIANT *points);
    STDMETHODIMP Transform(IInkTransform *transform, VARIANT_BOOL pen);
    STDMETHODIMP ScaleToRectangle(IInkRectangle *rect);
    STDMETHODIMP Move(float x, float y);
    STDMETHODIMP Rotate(float degrees, float x, float y);
    STDMETHODIMP Shear(float x, float y);
    STDMETHODIMP ScaleTransform(float x, float y);
};

/* A growing list of strokes */
struct CStrokeList
{
    CStroke **m_items;
    LONG m_count, m_size;

    CStrokeList() : m_items(NULL), m_count(0), m_size(0) {}
    ~CStrokeList() { HeapFree(GetProcessHeap(), 0, m_items); }
    BOOL Reserve(LONG more);
    void Append(CStroke *stroke) { m_items[m_count++] = stroke; }
    LONG Find(const CStroke *stroke) const;
    void RemoveAt(LONG index);
};

struct CStrokes : public CObj<IInkStrokes, &IID_IInkStrokes, &IID_CStrokes>
{
    CInk *m_ink;
    CStrokeList m_list; /* with a reference to each */

    CStrokes(CInk *ink);
    ~CStrokes();
    HRESULT AddList(const CStrokeList *list);
    HRESULT DoTransform(const XFORM *xf, BOOL pen);

    STDMETHODIMP get_Count(LONG *count);
    STDMETHODIMP get__NewEnum(IUnknown **e);
    STDMETHODIMP get_Ink(IInkDisp **ink);
    STDMETHODIMP get_RecognitionResult(IInkRecognitionResult **result);
    STDMETHODIMP ToString(BSTR *string);
    STDMETHODIMP Item(LONG index, IInkStrokeDisp **stroke);
    STDMETHODIMP Add(IInkStrokeDisp *stroke);
    STDMETHODIMP AddStrokes(IInkStrokes *strokes);
    STDMETHODIMP Remove(IInkStrokeDisp *stroke);
    STDMETHODIMP RemoveStrokes(IInkStrokes *strokes);
    STDMETHODIMP ModifyDrawingAttributes(IInkDrawingAttributes *attrs);
    STDMETHODIMP GetBoundingBox(InkBoundingBoxMode mode, IInkRectangle **rect);
    STDMETHODIMP Transform(IInkTransform *transform, VARIANT_BOOL pen);
    STDMETHODIMP ScaleToRectangle(IInkRectangle *rect);
    STDMETHODIMP Move(float x, float y);
    STDMETHODIMP Rotate(float degrees, float x, float y);
    STDMETHODIMP Shear(float x, float y);
    STDMETHODIMP ScaleTransform(float x, float y);
    STDMETHODIMP Clip(IInkRectangle *rect);
    STDMETHODIMP RemoveRecognitionResult();
};

struct CInk : public CObj<IInkDisp, &IID_IInkDisp, &IID_CInk>
{
    CStrokeList m_list;
    CProperties *m_props;
    LONG m_next_id;
    BOOL m_dirty;

    CInk();
    ~CInk();
    BOOL IsValid() const { return m_props != NULL; }
    HRESULT CopyStrokes(const CStrokeList *list, BOOL keep_ids);
    void Delete(CStroke *stroke);
    void DeleteList(const CStrokeList *list);

    STDMETHODIMP get_Strokes(IInkStrokes **strokes);
    STDMETHODIMP get_ExtendedProperties(IInkExtendedProperties **props);
    STDMETHODIMP get_Dirty(VARIANT_BOOL *dirty);
    STDMETHODIMP put_Dirty(VARIANT_BOOL dirty);
    STDMETHODIMP get_CustomStrokes(IInkCustomStrokes **strokes);
    STDMETHODIMP GetBoundingBox(InkBoundingBoxMode mode, IInkRectangle **rect);
    STDMETHODIMP DeleteStrokes(IInkStrokes *strokes);
    STDMETHODIMP DeleteStroke(IInkStrokeDisp *stroke);
    STDMETHODIMP ExtractStrokes(IInkStrokes *strokes, InkExtractFlags flags, IInkDisp **ink);
    STDMETHODIMP ExtractWithRectangle(IInkRectangle *rect, InkExtractFlags flags, IInkDisp **ink);
    STDMETHODIMP Clip(IInkRectangle *rect);
    STDMETHODIMP Clone(IInkDisp **ink);
    STDMETHODIMP HitTestCircle(LONG x, LONG y, float radius, IInkStrokes **strokes);
    STDMETHODIMP HitTestWithRectangle(IInkRectangle *rect, float percent, IInkStrokes **strokes);
    STDMETHODIMP HitTestWithLasso(VARIANT points, float percent, VARIANT *lasso, IInkStrokes **strokes);
    STDMETHODIMP NearestPoint(LONG x, LONG y, float *point, float *distance, IInkStrokeDisp **stroke);
    STDMETHODIMP CreateStrokes(VARIANT ids, IInkStrokes **strokes);
    STDMETHODIMP AddStrokesAtRectangle(IInkStrokes *strokes, IInkRectangle *rect);
    STDMETHODIMP Save(InkPersistenceFormat format, InkPersistenceCompressionMode compression, VARIANT *data);
    STDMETHODIMP Load(VARIANT data);
    STDMETHODIMP CreateStroke(VARIANT data, VARIANT description, IInkStrokeDisp **stroke);
    STDMETHODIMP ClipboardCopyWithRectangle(IInkRectangle *rect, InkClipboardFormats formats, InkClipboardModes modes, IDataObject **object);
    STDMETHODIMP ClipboardCopy(IInkStrokes *strokes, InkClipboardFormats formats, InkClipboardModes modes, IDataObject **object);
    STDMETHODIMP CanPaste(IDataObject *object, VARIANT_BOOL *can);
    STDMETHODIMP ClipboardPaste(LONG x, LONG y, IDataObject *object, IInkStrokes **strokes);
};

struct CRenderer : public CObj<IInkRenderer, &IID_IInkRenderer, &IID_CRenderer>
{
    XFORM m_view, m_object;
    double m_pen_scale; /* takes back the view scales that must not change the pen */

    CRenderer() : m_pen_scale(1.0) { XfIdentity(&m_view); XfIdentity(&m_object); }
    BOOL IsValid() const { return TRUE; }
    HRESULT AppendView(const XFORM *xf);
    BOOL GetTransforms(XFORM *all, double *pen_scale);
    HRESULT GetMatrix(const XFORM *from, IInkTransform *transform);
    HRESULT DrawList(HDC hdc, const CStrokeList *list, const INKPEN *pen);
    HRESULT MeasureList(const CStrokeList *list, const INKPEN *pen, BOOL single, IInkRectangle **rect);
    HRESULT ConvertPoint(HDC hdc, BOOL to_ink, LONG *x, LONG *y);
    HRESULT ConvertPoints(HDC hdc, BOOL to_ink, VARIANT *points);

    STDMETHODIMP GetViewTransform(IInkTransform *transform);
    STDMETHODIMP SetViewTransform(IInkTransform *transform);
    STDMETHODIMP GetObjectTransform(IInkTransform *transform);
    STDMETHODIMP SetObjectTransform(IInkTransform *transform);
    STDMETHODIMP Draw(LONG_PTR hdc, IInkStrokes *strokes);
    STDMETHODIMP DrawStroke(LONG_PTR hdc, IInkStrokeDisp *stroke, IInkDrawingAttributes *attrs);
    STDMETHODIMP PixelToInkSpace(LONG_PTR hdc, LONG *x, LONG *y);
    STDMETHODIMP InkSpaceToPixel(LONG_PTR hdc, LONG *x, LONG *y);
    STDMETHODIMP PixelToInkSpaceFromPoints(LONG_PTR hdc, VARIANT *points);
    STDMETHODIMP InkSpaceToPixelFromPoints(LONG_PTR hdc, VARIANT *points);
    STDMETHODIMP Measure(IInkStrokes *strokes, IInkRectangle **rect);
    STDMETHODIMP MeasureStroke(IInkStrokeDisp *stroke, IInkDrawingAttributes *attrs, IInkRectangle **rect);
    STDMETHODIMP Move(float x, float y);
    STDMETHODIMP Rotate(float degrees, float x, float y);
    STDMETHODIMP ScaleTransform(float x, float y, VARIANT_BOOL pen);
};

/* A one-dimensional array of 32-bit integers of a caller, by value or by reference */
SAFEARRAY *VariantArray(const VARIANT *v, VARTYPE type);
HRESULT GuidFromBstr(BSTR string, GUID *guid);
