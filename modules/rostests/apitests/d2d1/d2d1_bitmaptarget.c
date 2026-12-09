/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The bitmap of a compatible render target shows every fill drawn into it when it is read
 *              (drawn, used by a brush, copied) before the render target ends its draw; frames that are
 *              never read keep the memory of the process bounded
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <windows.h>
#include <d2d1_1.h>

#include "wine/test.h"

#define SIZE 128

enum read_mode
{
    READ_AFTER_END_DRAW,
    READ_DRAW_BITMAP,
    READ_BITMAP_BRUSH,
    READ_COPY_FROM_BITMAP,
};

static const char *const read_names[] = {"after EndDraw", "DrawBitmap", "bitmap brush", "CopyFromBitmap"};

struct dc_target
{
    ID2D1DCRenderTarget *rt;
    HDC dc;
    HBITMAP dib;
    DWORD *bits;
};

static BOOL create_dc_target(ID2D1Factory *factory, struct dc_target *t)
{
    D2D1_RENDER_TARGET_PROPERTIES desc;
    BITMAPINFO bi;
    HDC screen;
    RECT rect;
    HRESULT hr;

    memset(t, 0, sizeof(*t));
    memset(&desc, 0, sizeof(desc));
    desc.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    desc.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
    if (FAILED(hr = ID2D1Factory_CreateDCRenderTarget(factory, &desc, &t->rt)))
    {
        skip("Cannot create a DC render target, hr %#lx\n", hr);
        return FALSE;
    }
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = SIZE;
    bi.bmiHeader.biHeight = -SIZE;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    screen = GetDC(NULL);
    t->dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, (void **)&t->bits, NULL, 0);
    t->dc = CreateCompatibleDC(screen);
    ReleaseDC(NULL, screen);
    if (!t->dib || !t->dc)
    {
        skip("Cannot create the DIB\n");
        return FALSE;
    }
    SelectObject(t->dc, t->dib);
    SetRect(&rect, 0, 0, SIZE, SIZE);
    hr = ID2D1DCRenderTarget_BindDC(t->rt, t->dc, &rect);
    ok(hr == S_OK, "BindDC failed, hr %#lx\n", hr);
    return hr == S_OK;
}

static void destroy_dc_target(struct dc_target *t)
{
    if (t->dc)
        DeleteDC(t->dc);
    if (t->dib)
        DeleteObject(t->dib);
    if (t->rt)
        ID2D1DCRenderTarget_Release(t->rt);
}

/* Fills with one brush: the kind a render target may hold back. */
static void child_fills(ID2D1RenderTarget *rt, int part)
{
    D2D1_COLOR_F colour = {0.9f, 0.2f * part, 0.1f, 0.75f};
    ID2D1SolidColorBrush *brush;
    D2D1_ELLIPSE ellipse;
    D2D1_RECT_F rect;
    HRESULT hr;
    int i;

    hr = ID2D1RenderTarget_CreateSolidColorBrush(rt, &colour, NULL, &brush);
    ok(hr == S_OK, "CreateSolidColorBrush failed, hr %#lx\n", hr);
    if (FAILED(hr))
        return;
    for (i = 0; i < 40; ++i)
    {
        rect.left = (float)((i * 13 + part * 29) % 100);
        rect.top = (float)((i * 7 + part * 41) % 100);
        rect.right = rect.left + 6.0f + i % 17;
        rect.bottom = rect.top + 5.0f + i % 13;
        if (i % 3 == 2)
        {
            ellipse.point.x = rect.left;
            ellipse.point.y = rect.top;
            ellipse.radiusX = 8.0f;
            ellipse.radiusY = 5.0f + i % 4;
            ID2D1RenderTarget_FillEllipse(rt, &ellipse, (ID2D1Brush *)brush);
        }
        else
            ID2D1RenderTarget_FillRectangle(rt, &rect, (ID2D1Brush *)brush);
    }
    ID2D1SolidColorBrush_Release(brush);
}

/* Draws the bitmap of a compatible target into the DC target, read in the given way. */
static void parent_draw(ID2D1RenderTarget *parent, ID2D1Bitmap *bitmap, enum read_mode mode, BOOL clear)
{
    D2D1_COLOR_F grey = {0.5f, 0.5f, 0.5f, 1.0f};
    D2D1_RECT_F full = {0.0f, 0.0f, SIZE, SIZE};
    ID2D1Bitmap *copy = NULL;
    HRESULT hr;

    if (mode == READ_COPY_FROM_BITMAP)
    {
        D2D1_BITMAP_PROPERTIES props;
        D2D1_SIZE_U size = {SIZE, SIZE};

        props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        props.dpiX = props.dpiY = 96.0f;
        hr = ID2D1RenderTarget_CreateBitmap(parent, size, NULL, 0, &props, &copy);
        ok(hr == S_OK, "CreateBitmap failed, hr %#lx\n", hr);
        if (FAILED(hr))
            return;
        hr = ID2D1Bitmap_CopyFromBitmap(copy, NULL, bitmap, NULL);
        ok(hr == S_OK, "CopyFromBitmap failed, hr %#lx\n", hr);
        bitmap = copy;
    }

    ID2D1RenderTarget_BeginDraw(parent);
    if (clear)
        ID2D1RenderTarget_Clear(parent, &grey);
    if (mode == READ_BITMAP_BRUSH)
    {
        ID2D1BitmapBrush *brush;

        hr = ID2D1RenderTarget_CreateBitmapBrush(parent, bitmap, NULL, NULL, &brush);
        ok(hr == S_OK, "CreateBitmapBrush failed, hr %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            ID2D1RenderTarget_FillRectangle(parent, &full, (ID2D1Brush *)brush);
            ID2D1BitmapBrush_Release(brush);
        }
    }
    else
        ID2D1RenderTarget_DrawBitmap(parent, bitmap, NULL, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, NULL);
    hr = ID2D1RenderTarget_EndDraw(parent, NULL, NULL);
    ok(hr == S_OK, "EndDraw failed, hr %#lx\n", hr);
    GdiFlush();
    if (copy)
        ID2D1Bitmap_Release(copy);
}

/* first: the DC target after the first read; second: after more fills and a read after EndDraw. */
static BOOL render(ID2D1Factory *factory, enum read_mode mode, DWORD *first, DWORD *second)
{
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f};
    ID2D1BitmapRenderTarget *child;
    ID2D1RenderTarget *parent, *c;
    D2D1_SIZE_U size = {SIZE, SIZE};
    struct dc_target t;
    ID2D1Bitmap *bitmap;
    HRESULT hr;

    if (!create_dc_target(factory, &t))
    {
        destroy_dc_target(&t);
        return FALSE;
    }
    parent = (ID2D1RenderTarget *)t.rt;
    hr = ID2D1RenderTarget_CreateCompatibleRenderTarget(parent, NULL, &size, NULL,
            D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &child);
    ok(hr == S_OK, "CreateCompatibleRenderTarget failed, hr %#lx\n", hr);
    if (FAILED(hr))
    {
        destroy_dc_target(&t);
        return FALSE;
    }
    c = (ID2D1RenderTarget *)child;
    hr = ID2D1BitmapRenderTarget_GetBitmap(child, &bitmap);
    ok(hr == S_OK, "GetBitmap failed, hr %#lx\n", hr);

    ID2D1RenderTarget_BeginDraw(c);
    ID2D1RenderTarget_Clear(c, &white);
    child_fills(c, 0);
    if (mode == READ_AFTER_END_DRAW)
    {
        hr = ID2D1RenderTarget_EndDraw(c, NULL, NULL);
        ok(hr == S_OK, "EndDraw failed, hr %#lx\n", hr);
        ID2D1RenderTarget_BeginDraw(c);
    }
    /* The child has not ended its draw: what it drew must be in the bitmap all the same. */
    parent_draw(parent, bitmap, mode == READ_AFTER_END_DRAW ? READ_DRAW_BITMAP : mode, TRUE);
    memcpy(first, t.bits, SIZE * SIZE * 4);

    /* Fills after the read land on top of the earlier ones. */
    child_fills(c, 1);
    hr = ID2D1RenderTarget_EndDraw(c, NULL, NULL);
    ok(hr == S_OK, "EndDraw failed, hr %#lx\n", hr);
    parent_draw(parent, bitmap, READ_DRAW_BITMAP, TRUE);
    memcpy(second, t.bits, SIZE * SIZE * 4);

    ID2D1Bitmap_Release(bitmap);
    ID2D1BitmapRenderTarget_Release(child);
    destroy_dc_target(&t);
    return TRUE;
}

static unsigned int count_diff(const DWORD *a, const DWORD *b)
{
    unsigned int i, n = 0;

    for (i = 0; i < SIZE * SIZE; ++i)
        if ((a[i] & 0xffffff) != (b[i] & 0xffffff))
            ++n;
    return n;
}

static unsigned int count_painted(const DWORD *a)
{
    unsigned int i, n = 0;

    for (i = 0; i < SIZE * SIZE; ++i)
        if ((a[i] & 0xffffff) != 0xffffff && (a[i] & 0xffffff) != 0x808080)
            ++n;
    return n;
}

static void test_reads(ID2D1Factory *factory, const char *name)
{
    static DWORD ref_first[SIZE * SIZE], ref_second[SIZE * SIZE], first[SIZE * SIZE], second[SIZE * SIZE];
    enum read_mode mode;

    if (!render(factory, READ_AFTER_END_DRAW, ref_first, ref_second))
        return;
    ok(count_painted(ref_first) > 1000, "%s: only %u pixels painted\n", name, count_painted(ref_first));
    ok(count_diff(ref_first, ref_second) > 100, "%s: the second fills changed only %u pixels\n",
            name, count_diff(ref_first, ref_second));

    for (mode = READ_DRAW_BITMAP; mode <= READ_COPY_FROM_BITMAP; ++mode)
    {
        if (!render(factory, mode, first, second))
            continue;
        ok(count_diff(first, ref_first) == 0, "%s, %s: %u pixels differ from the bitmap read after EndDraw\n",
                name, read_names[mode], count_diff(first, ref_first));
        ok(count_diff(second, ref_second) == 0, "%s, %s: after more fills, %u pixels differ\n",
                name, read_names[mode], count_diff(second, ref_second));
    }
}

/* Points that must draw the held back fills first (or keep them in order). Each sequence runs on a compatible
 * render target of a single-threaded factory, which holds fills back, and of a multithreaded one, which draws
 * every fill at once; the pictures must be the same. */
enum sequence
{
    SEQ_PUSH_CLIP,
    SEQ_POP_CLIP,
    SEQ_PUSH_LAYER,
    SEQ_POP_LAYER,
    SEQ_CLEAR,
    SEQ_TRANSFORM,
    SEQ_STROKE,
    SEQ_GRADIENT,
    SEQ_SET_TARGET,
    SEQ_RELEASE,
    SEQ_COUNT
};

static const char *const sequence_names[] =
{
    "PushAxisAlignedClip", "PopAxisAlignedClip", "PushLayer", "PopLayer", "Clear", "SetTransform", "DrawLine",
    "FillRectangle with a gradient brush",
    "SetTarget of the bitmap in another context", "Release of the target in its frame",
};

static void fill_rect(ID2D1RenderTarget *rt, float l, float t, float r, float b, float red, float alpha)
{
    D2D1_COLOR_F colour = {red, 0.3f, 1.0f - red, alpha};
    D2D1_RECT_F rect = {l, t, r, b};
    ID2D1SolidColorBrush *brush;

    if (SUCCEEDED(ID2D1RenderTarget_CreateSolidColorBrush(rt, &colour, NULL, &brush)))
    {
        ID2D1RenderTarget_FillRectangle(rt, &rect, (ID2D1Brush *)brush);
        ID2D1SolidColorBrush_Release(brush);
    }
}

static void sequence_draw(ID2D1RenderTarget *c, ID2D1Bitmap *bitmap, enum sequence seq)
{
    D2D1_RECT_F clip = {30.0f, 30.0f, 90.0f, 90.0f};
    D2D1_MATRIX_3X2_F transform;
    D2D1_LAYER_PARAMETERS layer_params;
    ID2D1Layer *layer = NULL;
    HRESULT hr;

    switch (seq)
    {
    case SEQ_PUSH_CLIP:
        child_fills(c, 0);
        ID2D1RenderTarget_PushAxisAlignedClip(c, &clip, D2D1_ANTIALIAS_MODE_ALIASED);
        child_fills(c, 1);
        ID2D1RenderTarget_PopAxisAlignedClip(c);
        break;
    case SEQ_POP_CLIP:
        ID2D1RenderTarget_PushAxisAlignedClip(c, &clip, D2D1_ANTIALIAS_MODE_ALIASED);
        child_fills(c, 0);
        ID2D1RenderTarget_PopAxisAlignedClip(c);
        child_fills(c, 1);
        break;
    case SEQ_PUSH_LAYER:
    case SEQ_POP_LAYER:
        memset(&layer_params, 0, sizeof(layer_params));
        layer_params.contentBounds = clip;
        layer_params.maskAntialiasMode = D2D1_ANTIALIAS_MODE_ALIASED;
        layer_params.maskTransform._11 = layer_params.maskTransform._22 = 1.0f;
        layer_params.opacity = 1.0f;
        hr = ID2D1RenderTarget_CreateLayer(c, NULL, &layer);
        ok(hr == S_OK, "CreateLayer failed, hr %#lx\n", hr);
        if (FAILED(hr))
            break;
        if (seq == SEQ_PUSH_LAYER)
            child_fills(c, 0);
        ID2D1RenderTarget_PushLayer(c, &layer_params, layer);
        child_fills(c, seq == SEQ_PUSH_LAYER ? 1 : 0);
        ID2D1RenderTarget_PopLayer(c);
        if (seq == SEQ_POP_LAYER)
            child_fills(c, 1);
        ID2D1Layer_Release(layer);
        break;
    case SEQ_CLEAR:
    {
        D2D1_COLOR_F grey = {0.25f, 0.25f, 0.25f, 1.0f};

        child_fills(c, 0);
        ID2D1RenderTarget_Clear(c, &grey);
        child_fills(c, 1);
        break;
    }
    case SEQ_TRANSFORM:
        child_fills(c, 0);
        memset(&transform, 0, sizeof(transform));
        transform._11 = 0.5f;
        transform._22 = 1.5f;
        transform._31 = 20.0f;
        transform._32 = -10.0f;
        ID2D1RenderTarget_SetTransform(c, &transform);
        child_fills(c, 1);
        transform._11 = transform._22 = 1.0f;
        transform._31 = transform._32 = 0.0f;
        ID2D1RenderTarget_SetTransform(c, &transform);
        fill_rect(c, 10.0f, 10.0f, 60.0f, 40.0f, 0.2f, 0.5f);
        break;
    case SEQ_STROKE:
    {
        D2D1_COLOR_F green = {0.1f, 0.8f, 0.2f, 1.0f};
        D2D1_POINT_2F p0 = {5.0f, 5.0f}, p1 = {95.0f, 80.0f};
        ID2D1SolidColorBrush *brush;

        /* A draw that is not a fill goes over the fills before it and under those after it. */
        child_fills(c, 0);
        hr = ID2D1RenderTarget_CreateSolidColorBrush(c, &green, NULL, &brush);
        ok(hr == S_OK, "CreateSolidColorBrush failed, hr %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            ID2D1RenderTarget_DrawLine(c, p0, p1, (ID2D1Brush *)brush, 9.0f, NULL);
            ID2D1SolidColorBrush_Release(brush);
        }
        child_fills(c, 1);
        break;
    }
    case SEQ_GRADIENT:
    {
        static const D2D1_GRADIENT_STOP stops[] =
        {
            {0.0f, {0.0f, 0.0f, 1.0f, 1.0f}},
            {1.0f, {0.0f, 1.0f, 0.0f, 1.0f}},
        };
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props = {{10.0f, 0.0f}, {90.0f, 0.0f}};
        D2D1_RECT_F rect = {15.0f, 25.0f, 85.0f, 75.0f};
        ID2D1GradientStopCollection *collection;
        ID2D1LinearGradientBrush *brush;

        /* A fill that is not held back goes over the fills before it and under those after it. */
        child_fills(c, 0);
        hr = ID2D1RenderTarget_CreateGradientStopCollection(c, stops, ARRAY_SIZE(stops), D2D1_GAMMA_2_2,
                D2D1_EXTEND_MODE_CLAMP, &collection);
        ok(hr == S_OK, "CreateGradientStopCollection failed, hr %#lx\n", hr);
        if (FAILED(hr))
            break;
        hr = ID2D1RenderTarget_CreateLinearGradientBrush(c, &props, NULL, collection, &brush);
        ok(hr == S_OK, "CreateLinearGradientBrush failed, hr %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            ID2D1RenderTarget_FillRectangle(c, &rect, (ID2D1Brush *)brush);
            ID2D1LinearGradientBrush_Release(brush);
        }
        ID2D1GradientStopCollection_Release(collection);
        child_fills(c, 1);
        break;
    }
    case SEQ_SET_TARGET:
    {
        ID2D1DeviceContext *dc, *other;
        ID2D1Device *device;
        ID2D1Bitmap1 *bitmap1;

        child_fills(c, 0);
        if (FAILED(ID2D1RenderTarget_QueryInterface(c, &IID_ID2D1DeviceContext, (void **)&dc)))
        {
            skip("No ID2D1DeviceContext\n");
            break;
        }
        ID2D1DeviceContext_GetDevice(dc, &device);
        ID2D1DeviceContext_Release(dc);
        hr = ID2D1Device_CreateDeviceContext(device, D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &other);
        ID2D1Device_Release(device);
        ok(hr == S_OK, "CreateDeviceContext failed, hr %#lx\n", hr);
        if (FAILED(hr))
            break;
        hr = ID2D1Bitmap_QueryInterface(bitmap, &IID_ID2D1Bitmap1, (void **)&bitmap1);
        ok(hr == S_OK, "No ID2D1Bitmap1, hr %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            /* The other context draws over the fills held back so far. */
            ID2D1DeviceContext_SetTarget(other, (ID2D1Image *)bitmap1);
            ID2D1DeviceContext_BeginDraw(other);
            fill_rect((ID2D1RenderTarget *)other, 20.0f, 20.0f, 100.0f, 70.0f, 0.9f, 1.0f);
            hr = ID2D1DeviceContext_EndDraw(other, NULL, NULL);
            ok(hr == S_OK, "EndDraw failed, hr %#lx\n", hr);
            ID2D1DeviceContext_SetTarget(other, NULL);
            ID2D1Bitmap1_Release(bitmap1);
        }
        ID2D1DeviceContext_Release(other);
        child_fills(c, 1);
        break;
    }
    default:
        break;
    }
}

static BOOL sequence_render(ID2D1Factory *factory, enum sequence seq, DWORD *out)
{
    D2D1_PIXEL_FORMAT format = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f};
    ID2D1BitmapRenderTarget *child;
    D2D1_SIZE_U size = {SIZE, SIZE};
    ID2D1RenderTarget *parent, *c;
    struct dc_target t;
    ID2D1Bitmap *bitmap;
    HRESULT hr;

    if (!create_dc_target(factory, &t))
    {
        destroy_dc_target(&t);
        return FALSE;
    }
    parent = (ID2D1RenderTarget *)t.rt;
    hr = ID2D1RenderTarget_CreateCompatibleRenderTarget(parent, NULL, &size, &format,
            D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &child);
    ok(hr == S_OK, "%s: CreateCompatibleRenderTarget failed, hr %#lx\n", sequence_names[seq], hr);
    if (FAILED(hr))
    {
        destroy_dc_target(&t);
        return FALSE;
    }
    c = (ID2D1RenderTarget *)child;
    hr = ID2D1BitmapRenderTarget_GetBitmap(child, &bitmap);
    ok(hr == S_OK, "GetBitmap failed, hr %#lx\n", hr);

    ID2D1RenderTarget_BeginDraw(c);
    ID2D1RenderTarget_Clear(c, &white);
    if (seq == SEQ_RELEASE)
    {
        /* The application keeps the bitmap and releases the render target before EndDraw. */
        child_fills(c, 0);
        child_fills(c, 1);
        ID2D1BitmapRenderTarget_Release(child);
        child = NULL;
    }
    else
    {
        sequence_draw(c, bitmap, seq);
        hr = ID2D1RenderTarget_EndDraw(c, NULL, NULL);
        ok(hr == S_OK, "%s: EndDraw failed, hr %#lx\n", sequence_names[seq], hr);
    }
    parent_draw(parent, bitmap, READ_DRAW_BITMAP, TRUE);
    memcpy(out, t.bits, SIZE * SIZE * 4);

    ID2D1Bitmap_Release(bitmap);
    if (child)
        ID2D1BitmapRenderTarget_Release(child);
    destroy_dc_target(&t);
    return TRUE;
}

static void test_flush_points(ID2D1Factory *held, ID2D1Factory *direct)
{
    static DWORD a[SIZE * SIZE], b[SIZE * SIZE];
    enum sequence seq;

    for (seq = 0; seq < SEQ_COUNT; ++seq)
    {
        if (!sequence_render(held, seq, a) || !sequence_render(direct, seq, b))
            continue;
        ok(count_painted(b) > 500, "%s: only %u pixels painted\n", sequence_names[seq], count_painted(b));
        ok(count_diff(a, b) == 0, "%s: %u pixels differ from the render target that draws every fill at once\n",
                sequence_names[seq], count_diff(a, b));
    }
}

/* GetDC of a DC render target (its target bitmap is GDI compatible) in its frame: the DC shows the fills drawn
 * before, as the DIB shows them after EndDraw. */
static void test_get_dc(ID2D1Factory *factory)
{
    static DWORD expect[SIZE * SIZE];
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f};
    ID2D1GdiInteropRenderTarget *interop;
    unsigned int i, n = 0, painted = 0;
    struct dc_target t;
    COLORREF pixel;
    DWORD rgb;
    HRESULT hr;
    HDC dc;

    if (!create_dc_target(factory, &t))
    {
        destroy_dc_target(&t);
        return;
    }
    ID2D1DCRenderTarget_BeginDraw(t.rt);
    ID2D1DCRenderTarget_Clear(t.rt, &white);
    child_fills((ID2D1RenderTarget *)t.rt, 0);
    hr = ID2D1DCRenderTarget_EndDraw(t.rt, NULL, NULL);
    ok(hr == S_OK, "EndDraw failed, hr %#lx\n", hr);
    memcpy(expect, t.bits, sizeof(expect));
    destroy_dc_target(&t);

    if (!create_dc_target(factory, &t))
    {
        destroy_dc_target(&t);
        return;
    }
    hr = ID2D1DCRenderTarget_QueryInterface(t.rt, &IID_ID2D1GdiInteropRenderTarget, (void **)&interop);
    ok(hr == S_OK, "No ID2D1GdiInteropRenderTarget, hr %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        ID2D1DCRenderTarget_BeginDraw(t.rt);
        ID2D1DCRenderTarget_Clear(t.rt, &white);
        child_fills((ID2D1RenderTarget *)t.rt, 0);
        hr = ID2D1GdiInteropRenderTarget_GetDC(interop, D2D1_DC_INITIALIZE_MODE_COPY, &dc);
        ok(hr == S_OK, "GetDC failed, hr %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            for (i = 0; i < SIZE * SIZE; ++i)
            {
                pixel = GetPixel(dc, i % SIZE, i / SIZE);
                rgb = (GetRValue(pixel) << 16) | (GetGValue(pixel) << 8) | GetBValue(pixel);
                n += rgb != (expect[i] & 0xffffff);
                painted += rgb != 0xffffff;
            }
            ID2D1GdiInteropRenderTarget_ReleaseDC(interop, NULL);
            ok(painted > 500, "GetDC: only %u pixels painted in the DC\n", painted);
            ok(n == 0, "GetDC: %u pixels of the DC differ from the target after EndDraw\n", n);
        }
        hr = ID2D1DCRenderTarget_EndDraw(t.rt, NULL, NULL);
        ok(hr == S_OK, "EndDraw failed, hr %#lx\n", hr);
        ID2D1GdiInteropRenderTarget_Release(interop);
    }
    destroy_dc_target(&t);
}

/* BindDC to another DC in the frame: the fills drawn before go to the bitmap of the DC bound before, not to
 * the new one. */
static void test_bind_dc(ID2D1Factory *factory)
{
    static DWORD expect[SIZE * SIZE];
    struct dc_target t, other;
    RECT rect;
    HRESULT hr;

    if (!create_dc_target(factory, &t))
    {
        destroy_dc_target(&t);
        return;
    }
    ID2D1DCRenderTarget_BeginDraw(t.rt);
    child_fills((ID2D1RenderTarget *)t.rt, 1);
    hr = ID2D1DCRenderTarget_EndDraw(t.rt, NULL, NULL);
    ok(hr == S_OK, "EndDraw failed, hr %#lx\n", hr);
    memcpy(expect, t.bits, sizeof(expect));
    destroy_dc_target(&t);

    if (!create_dc_target(factory, &t))
    {
        destroy_dc_target(&t);
        return;
    }
    if (create_dc_target(factory, &other))
    {
        ID2D1DCRenderTarget_BeginDraw(t.rt);
        child_fills((ID2D1RenderTarget *)t.rt, 0);
        SetRect(&rect, 0, 0, SIZE, SIZE);
        hr = ID2D1DCRenderTarget_BindDC(t.rt, other.dc, &rect);
        ok(hr == S_OK, "BindDC failed, hr %#lx\n", hr);
        child_fills((ID2D1RenderTarget *)t.rt, 1);
        hr = ID2D1DCRenderTarget_EndDraw(t.rt, NULL, NULL);
        ok(hr == S_OK, "EndDraw failed, hr %#lx\n", hr);
        ok(count_painted(expect) > 500, "BindDC: only %u pixels painted\n", count_painted(expect));
        ok(count_diff(other.bits, expect) == 0, "BindDC: %u pixels of the DC bound in the frame differ\n",
                count_diff(other.bits, expect));
    }
    destroy_dc_target(&other);
    destroy_dc_target(&t);
}

#define UNREAD_WARM_FRAMES 300
#define UNREAD_FRAMES 2000
/* The bound on the heap growth over UNREAD_FRAMES frames; frames that were never flushed grew it by about
 * 36 KB each (72 MB). */
#define UNREAD_MAX_GROWTH (16 * 1024 * 1024)

/* The bytes of the busy heap blocks below 1 MB of every heap of the process. Larger blocks are left out: the
 * device allocates its buffer memory in chunks of tens of MB, a few of them, then reuses them. */
static SIZE_T heap_bytes(void)
{
    HANDLE heaps[256];
    PROCESS_HEAP_ENTRY entry;
    SIZE_T total = 0;
    DWORD count, i;

    count = GetProcessHeaps(ARRAY_SIZE(heaps), heaps);
    for (i = 0; i < count && i < ARRAY_SIZE(heaps); ++i)
    {
        if (!HeapLock(heaps[i]))
            continue;
        entry.lpData = NULL;
        while (HeapWalk(heaps[i], &entry))
        {
            if ((entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) && entry.cbData < 1024 * 1024)
                total += entry.cbData;
        }
        HeapUnlock(heaps[i]);
    }
    return total;
}

/* A frame of 60 fills, each with a brush of its own colour; the bitmap is not read. */
static void unread_frame(ID2D1RenderTarget *rt, int frame)
{
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f}, colour = {0.0f, 0.5f, 0.25f, 1.0f};
    ID2D1SolidColorBrush *brush;
    D2D1_RECT_F rect;
    HRESULT hr;
    int i;

    ID2D1RenderTarget_BeginDraw(rt);
    ID2D1RenderTarget_Clear(rt, &white);
    for (i = 0; i < 60; ++i)
    {
        colour.r = ((i + frame) & 7) / 7.0f;
        rect.left = (float)(i % 50);
        rect.top = (float)((i * 7) % 60);
        rect.right = rect.left + 20.0f;
        rect.bottom = rect.top + 15.0f;
        if (FAILED(ID2D1RenderTarget_CreateSolidColorBrush(rt, &colour, NULL, &brush)))
            continue;
        ID2D1RenderTarget_FillRectangle(rt, &rect, (ID2D1Brush *)brush);
        ID2D1SolidColorBrush_Release(brush);
    }
    hr = ID2D1RenderTarget_EndDraw(rt, NULL, NULL);
    if (hr != S_OK)
        ok(0, "unread frame %d: EndDraw failed, hr %#lx\n", frame, hr);
}

/* Frames drawn into a compatible render target that is never read back or presented keep the memory of the
 * process bounded: ending a draw hands the work to the device. */
static void test_unread_frames(ID2D1Factory *factory)
{
    D2D1_SIZE_F size = {SIZE, SIZE};
    ID2D1BitmapRenderTarget *target;
    SIZE_T before, after;
    struct dc_target t;
    HRESULT hr;
    int f;

    if (!create_dc_target(factory, &t))
    {
        destroy_dc_target(&t);
        return;
    }
    hr = ID2D1DCRenderTarget_CreateCompatibleRenderTarget(t.rt, &size, NULL, NULL,
            D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &target);
    ok(hr == S_OK, "CreateCompatibleRenderTarget failed, hr %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        for (f = 0; f < UNREAD_WARM_FRAMES; ++f)
            unread_frame((ID2D1RenderTarget *)target, f);
        before = heap_bytes();
        for (; f < UNREAD_WARM_FRAMES + UNREAD_FRAMES; ++f)
            unread_frame((ID2D1RenderTarget *)target, f);
        after = heap_bytes();
        ok(after < before || after - before < UNREAD_MAX_GROWTH,
                "%u unread frames: the heap grew by %Iu KB (%Iu -> %Iu KB), more than %u KB\n",
                UNREAD_FRAMES, (after - before) / 1024, before / 1024, after / 1024, UNREAD_MAX_GROWTH / 1024);
        trace("%u unread frames: heap %Iu -> %Iu KB\n", UNREAD_FRAMES, before / 1024, after / 1024);
        ID2D1BitmapRenderTarget_Release(target);
    }
    destroy_dc_target(&t);
}

/* Two threads, each drawing into its own compatible render target of one factory and reading the bitmap of the
 * other: with barriers between the draws and the reads the pictures are those of one thread drawing it all. */
#define PAIR_FRAMES 30

struct pair_worker
{
    int k;
    ID2D1BitmapRenderTarget *draw, *read;
    ID2D1Bitmap *draw_bitmap, *read_bitmap;
    ID2D1DeviceContext *read_context;
    ID2D1Bitmap1 *cpu;
    unsigned int hashes[PAIR_FRAMES];
};

static struct pair_worker pair[2];
static HANDLE pair_events[2];
static volatile LONG pair_passed[2];

/* Each thread counts the barriers it reached and waits until the other reached as many. A wake-up event only
 * makes the waiter look at the count again, so none can be lost: setting an event that is still set from the
 * previous barrier (the other thread did not wait on it yet) is harmless. */
static void pair_barrier(int k)
{
    LONG n = InterlockedIncrement(&pair_passed[k]);

    SetEvent(pair_events[!k]);
    while (pair_passed[!k] < n)
        WaitForSingleObject(pair_events[k], INFINITE);
}

static void pair_draw_own(struct pair_worker *w, int f)
{
    ID2D1RenderTarget *rt = (ID2D1RenderTarget *)w->draw;
    D2D1_COLOR_F c = {0.1f + 0.5f * w->k, (f % 7) / 7.0f, 0.5f, 1.0f};
    int i, s;

    ID2D1RenderTarget_BeginDraw(rt);
    ID2D1RenderTarget_Clear(rt, &c);
    for (i = 0; i < 60; ++i)
    {
        s = (i * 37 + f * 11 + w->k * 53) & 1023;
        fill_rect(rt, (float)(s % 100), (float)((s / 10) % 100), (float)(s % 100 + 4 + i % 23),
                (float)((s / 10) % 100 + 3 + i % 19), (s & 15) / 15.0f, (i & 1) ? 0.6f : 1.0f);
    }
    ok(ID2D1RenderTarget_EndDraw(rt, NULL, NULL) == S_OK, "EndDraw failed\n");
}

static void pair_draw_other(struct pair_worker *w, int f)
{
    ID2D1RenderTarget *rt = (ID2D1RenderTarget *)w->read;
    ID2D1Bitmap *other = pair[!w->k].draw_bitmap;
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f};
    D2D1_RECT_F dst = {8.0f, 8.0f, 120.0f, 100.0f}, r = {60.0f, 40.0f, 124.0f, 124.0f};
    ID2D1BitmapBrush *brush;

    ID2D1RenderTarget_BeginDraw(rt);
    ID2D1RenderTarget_Clear(rt, &white);
    ID2D1RenderTarget_DrawBitmap(rt, other, &dst, 0.9f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, NULL);
    if (SUCCEEDED(ID2D1RenderTarget_CreateBitmapBrush(rt, other, NULL, NULL, &brush)))
    {
        ID2D1RenderTarget_FillRectangle(rt, &r, (ID2D1Brush *)brush);
        ID2D1BitmapBrush_Release(brush);
    }
    fill_rect(rt, (float)(f % 50), 4.0f, (float)(f % 50 + 30), 60.0f, 0.2f, 0.5f);
    ok(ID2D1RenderTarget_EndDraw(rt, NULL, NULL) == S_OK, "EndDraw failed\n");
}

static unsigned int pair_hash(struct pair_worker *w)
{
    unsigned int h = 2166136261u, x, y;
    D2D1_MAPPED_RECT map;
    const BYTE *p;

    if (FAILED(ID2D1Bitmap1_CopyFromBitmap(w->cpu, NULL, w->read_bitmap, NULL))
            || FAILED(ID2D1Bitmap1_Map(w->cpu, D2D1_MAP_OPTIONS_READ, &map)))
        return 0;
    for (y = 0; y < SIZE; ++y)
    {
        p = map.bits + y * map.pitch;
        for (x = 0; x < SIZE * 4; ++x)
            h = (h ^ p[x]) * 16777619u;
    }
    ID2D1Bitmap1_Unmap(w->cpu);
    return h;
}

static DWORD WINAPI pair_thread(void *arg)
{
    struct pair_worker *w = arg;
    int f;

    for (f = 0; f < PAIR_FRAMES; ++f)
    {
        pair_draw_own(w, f);
        pair_barrier(w->k);
        pair_draw_other(w, f);
        w->hashes[f] = pair_hash(w);
        pair_barrier(w->k);
        /* No barrier: the other thread draws its next frame into the bitmap read here. */
        pair_draw_other(w, f);
    }
    return 0;
}

static BOOL pair_render(ID2D1Factory *factory, BOOL threads, unsigned int hashes[2][PAIR_FRAMES])
{
    D2D1_BITMAP_PROPERTIES1 desc = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96.0f, 96.0f,
            D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, NULL};
    D2D1_PIXEL_FORMAT format = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
    D2D1_SIZE_U size = {SIZE, SIZE};
    BOOL ret = TRUE;
    struct dc_target t;
    HANDLE thread[2];
    HRESULT hr;
    int k, f;

    memset(pair, 0, sizeof(pair));
    if (!create_dc_target(factory, &t))
    {
        destroy_dc_target(&t);
        return FALSE;
    }
    for (k = 0; k < 2 && ret; ++k)
    {
        pair[k].k = k;
        hr = ID2D1DCRenderTarget_CreateCompatibleRenderTarget(t.rt, NULL, &size, &format,
                D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &pair[k].draw);
        if (SUCCEEDED(hr))
            hr = ID2D1DCRenderTarget_CreateCompatibleRenderTarget(t.rt, NULL, &size, &format,
                    D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &pair[k].read);
        ok(hr == S_OK, "CreateCompatibleRenderTarget failed, hr %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            ID2D1BitmapRenderTarget_GetBitmap(pair[k].draw, &pair[k].draw_bitmap);
            ID2D1BitmapRenderTarget_GetBitmap(pair[k].read, &pair[k].read_bitmap);
            hr = ID2D1BitmapRenderTarget_QueryInterface(pair[k].read, &IID_ID2D1DeviceContext,
                    (void **)&pair[k].read_context);
        }
        if (SUCCEEDED(hr))
            hr = ID2D1DeviceContext_CreateBitmap(pair[k].read_context, size, NULL, 0, &desc, &pair[k].cpu);
        if (FAILED(hr))
        {
            skip("Cannot read a compatible render target back, hr %#lx\n", hr);
            ret = FALSE;
        }
    }

    if (ret && threads)
    {
        LONG passed;
        DWORD wait;

        for (k = 0; k < 2; ++k)
        {
            pair_passed[k] = 0;
            pair_events[k] = CreateEventW(NULL, FALSE, FALSE, NULL);
        }
        for (k = 0; k < 2; ++k)
            thread[k] = CreateThread(NULL, 0, pair_thread, &pair[k], 0, NULL);
        /* A slow host only slows the threads down; a hang is when neither passes a barrier for 30 s. */
        do
        {
            passed = pair_passed[0] + pair_passed[1];
            wait = WaitForMultipleObjects(2, thread, TRUE, 30000);
        } while (wait == WAIT_TIMEOUT && pair_passed[0] + pair_passed[1] != passed);
        ok(wait == WAIT_OBJECT_0, "two threads: no progress for 30 s at barriers %ld and %ld\n",
                pair_passed[0], pair_passed[1]);
        if (wait != WAIT_OBJECT_0)
        {
            /* The threads may still use the render targets: leave everything as it is. */
            return FALSE;
        }
        for (k = 0; k < 2; ++k)
        {
            CloseHandle(thread[k]);
            CloseHandle(pair_events[k]);
        }
    }
    else if (ret)
    {
        for (f = 0; f < PAIR_FRAMES; ++f)
        {
            for (k = 0; k < 2; ++k)
                pair_draw_own(&pair[k], f);
            for (k = 0; k < 2; ++k)
            {
                pair_draw_other(&pair[k], f);
                pair[k].hashes[f] = pair_hash(&pair[k]);
            }
        }
    }

    for (k = 0; k < 2; ++k)
    {
        memcpy(hashes[k], pair[k].hashes, sizeof(pair[k].hashes));
        if (pair[k].cpu)
            ID2D1Bitmap1_Release(pair[k].cpu);
        if (pair[k].read_context)
            ID2D1DeviceContext_Release(pair[k].read_context);
        if (pair[k].read_bitmap)
            ID2D1Bitmap_Release(pair[k].read_bitmap);
        if (pair[k].draw_bitmap)
            ID2D1Bitmap_Release(pair[k].draw_bitmap);
        if (pair[k].read)
            ID2D1BitmapRenderTarget_Release(pair[k].read);
        if (pair[k].draw)
            ID2D1BitmapRenderTarget_Release(pair[k].draw);
    }
    destroy_dc_target(&t);
    return ret;
}

static void test_two_threads(ID2D1Factory *single, ID2D1Factory *multi)
{
    static unsigned int ref[2][PAIR_FRAMES], got[2][PAIR_FRAMES];
    unsigned int k, f, n = 0, zero = 0;

    if (!pair_render(single, FALSE, ref) || !pair_render(multi, TRUE, got))
        return;
    for (k = 0; k < 2; ++k)
        for (f = 0; f < PAIR_FRAMES; ++f)
        {
            n += ref[k][f] != got[k][f];
            zero += !got[k][f];
        }
    ok(!zero, "two threads: %u frames were not read back\n", zero);
    ok(!n, "two threads: %u of %u frames differ from one thread drawing them\n", n, 2 * PAIR_FRAMES);
}

START_TEST(d2d1_bitmaptarget)
{
    ID2D1Factory *factory, *direct;
    HRESULT hr;

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory);
    ok(hr == S_OK, "D2D1CreateFactory failed, hr %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, &IID_ID2D1Factory, NULL, (void **)&direct);
        ok(hr == S_OK, "D2D1CreateFactory failed, hr %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            test_flush_points(factory, direct);
            test_two_threads(factory, direct);
            ID2D1Factory_Release(direct);
        }
        test_get_dc(factory);
        test_bind_dc(factory);
        test_unread_frames(factory);
        ID2D1Factory_Release(factory);
    }

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory);
    ok(hr == S_OK, "D2D1CreateFactory failed, hr %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        test_reads(factory, "single threaded");
        ID2D1Factory_Release(factory);
    }

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory);
    ok(hr == S_OK, "D2D1CreateFactory failed, hr %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        test_reads(factory, "multithreaded");
        ID2D1Factory_Release(factory);
    }
}
