/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The bitmap of a compatible render target shows every fill drawn into it when it is read
 *              (drawn, used by a brush, copied) before the render target ends its draw
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <windows.h>
#include <d2d1.h>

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

START_TEST(d2d1_bitmaptarget)
{
    ID2D1Factory *factory;
    HRESULT hr;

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
