/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Direct2D text drawn again by a render target (same run, same place, other brush, other transform,
 *              after many other runs) gives the pixels a new render target gives for a single draw, and a shape
 *              drawn after text is not changed by the text drawn before it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <stdio.h>
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include "wine/test.h"

#define WIDTH 256
#define HEIGHT 96

/* IID_IDWriteFactory (dwrite.h); the GUID libraries this test links do not carry it */
static const GUID iid_dwrite_factory = {0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};

static ID2D1Factory *factory;
static IDWriteFactory *dwrite;
static IDWriteTextFormat *format;

struct target
{
    ID2D1DCRenderTarget *rt;
    HBITMAP bitmap;
    HDC dc;
    DWORD *bits;
};

static BOOL target_create(struct target *t)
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
        return FALSE;

    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = WIDTH;
    bi.bmiHeader.biHeight = -HEIGHT;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    screen = GetDC(NULL);
    t->bitmap = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, (void **)&t->bits, NULL, 0);
    t->dc = CreateCompatibleDC(screen);
    ReleaseDC(NULL, screen);
    if (!t->bitmap || !t->dc)
        return FALSE;
    SelectObject(t->dc, t->bitmap);
    SetRect(&rect, 0, 0, WIDTH, HEIGHT);
    return SUCCEEDED(ID2D1DCRenderTarget_BindDC(t->rt, t->dc, &rect));
}

static void target_destroy(struct target *t)
{
    if (t->rt) ID2D1DCRenderTarget_Release(t->rt);
    if (t->dc) DeleteDC(t->dc);
    if (t->bitmap) DeleteObject(t->bitmap);
}

/* What a frame draws: the text of run "index" at (x, y) with the given colour and transform scale, optionally
 * preceded by "others" other runs drawn outside the target and followed by an ellipse. */
struct frame
{
    int index;
    float x, y, scale;
    D2D1_COLOR_F colour;
    int others;
    BOOL ellipse_after;
    BOOL ellipse_only;
};

static void draw_frame(struct target *t, const struct frame *f)
{
    ID2D1RenderTarget *r = (ID2D1RenderTarget *)t->rt;
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f}, black = {0.0f, 0.0f, 0.0f, 1.0f};
    ID2D1SolidColorBrush *brush, *other;
    D2D1_MATRIX_3X2_F m = {{{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f}}};
    D2D1_RECT_F rect;
    D2D1_ELLIPSE e;
    WCHAR text[64];
    HRESULT hr;
    int i;

    ID2D1RenderTarget_CreateSolidColorBrush(r, &f->colour, NULL, &brush);
    ID2D1RenderTarget_CreateSolidColorBrush(r, &black, NULL, &other);
    ID2D1RenderTarget_BeginDraw(r);
    ID2D1RenderTarget_Clear(r, &white);
    for (i = 0; i < f->others; ++i)
    {
        wsprintfW(text, L"other run %d of the frame", i);
        rect.left = 10.0f; rect.top = HEIGHT + 20.0f; rect.right = 250.0f; rect.bottom = HEIGHT + 40.0f;
        ID2D1RenderTarget_DrawText(r, text, wcslen(text), format, &rect, (ID2D1Brush *)other,
                D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
    }
    if (!f->ellipse_only)
    {
        m._11 = m._22 = f->scale;
        ID2D1RenderTarget_SetTransform(r, &m);
        wsprintfW(text, L"Run %d: The quick brown fox jumps", f->index);
        rect.left = f->x; rect.top = f->y; rect.right = f->x + 240.0f; rect.bottom = f->y + 24.0f;
        ID2D1RenderTarget_DrawText(r, text, wcslen(text), format, &rect, (ID2D1Brush *)brush,
                D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
        m._11 = m._22 = 1.0f;
        ID2D1RenderTarget_SetTransform(r, &m);
    }
    if (f->ellipse_after || f->ellipse_only)
    {
        e.point.x = 200.0f; e.point.y = 70.0f; e.radiusX = 40.0f; e.radiusY = 18.0f;
        ID2D1RenderTarget_FillEllipse(r, &e, (ID2D1Brush *)other);
    }
    hr = ID2D1RenderTarget_EndDraw(r, NULL, NULL);
    ok(hr == S_OK, "EndDraw failed, hr %#lx\n", hr);
    GdiFlush();
    ID2D1SolidColorBrush_Release(other);
    ID2D1SolidColorBrush_Release(brush);
}

/* Pixels that differ, in the rows [top, bottom) */
static int compare(const DWORD *a, const DWORD *b, int top, int bottom)
{
    int i, n = 0;

    for (i = top * WIDTH; i < bottom * WIDTH; ++i)
        if ((a[i] & 0xffffff) != (b[i] & 0xffffff)) ++n;
    return n;
}

/* The frame drawn by a new render target (no run drawn before by it) */
static BOOL reference(const struct frame *f, DWORD *out)
{
    struct target t;
    BOOL ret = FALSE;

    if (target_create(&t))
    {
        draw_frame(&t, f);
        memcpy(out, t.bits, WIDTH * HEIGHT * 4);
        ret = TRUE;
    }
    target_destroy(&t);
    return ret;
}

static DWORD ref[WIDTH * HEIGHT], ref2[WIDTH * HEIGHT];

static void test_repeated_runs(void)
{
    static const struct frame frames[] =
    {
        {1, 4.0f, 4.0f, 1.0f, {0.1f, 0.3f, 0.8f, 1.0f}},
        {1, 4.0f, 4.0f, 1.0f, {0.1f, 0.3f, 0.8f, 1.0f}},
        {1, 4.0f, 4.0f, 1.0f, {0.9f, 0.1f, 0.1f, 1.0f}}, /* same run, other brush */
        {1, 4.37f, 4.61f, 1.0f, {0.1f, 0.3f, 0.8f, 1.0f}}, /* same run, fractional position */
        {1, 4.37f, 4.61f, 1.0f, {0.1f, 0.3f, 0.8f, 1.0f}},
        {1, 4.0f, 30.0f, 1.0f, {0.1f, 0.3f, 0.8f, 1.0f}}, /* another place */
        {1, 4.0f, 4.0f, 1.5f, {0.1f, 0.3f, 0.8f, 1.0f}}, /* another transform */
        {1, 4.0f, 4.0f, 1.0f, {0.1f, 0.3f, 0.8f, 0.5f}}, /* translucent brush */
        {2, 4.0f, 4.0f, 1.0f, {0.1f, 0.3f, 0.8f, 1.0f}}, /* other glyphs */
        {1, 4.0f, 4.0f, 1.0f, {0.1f, 0.3f, 0.8f, 1.0f}}, /* back to the first */
    };
    struct target t;
    unsigned int i;
    int diff;

    if (!target_create(&t))
    {
        skip("Cannot create a DC render target\n");
        target_destroy(&t);
        return;
    }
    for (i = 0; i < ARRAY_SIZE(frames); ++i)
    {
        draw_frame(&t, &frames[i]);
        if (!reference(&frames[i], ref))
            continue;
        diff = compare(t.bits, ref, 0, HEIGHT);
        ok(diff == 0, "frame %u: %d pixels differ from a single draw\n", i, diff);
        /* The text must be there at all */
        memset(ref2, 0xff, sizeof(ref2));
        diff = compare(t.bits, ref2, 0, HEIGHT);
        ok(diff > 100, "frame %u: only %d pixels drawn\n", i, diff);
    }
    target_destroy(&t);
}

static void test_many_runs(void)
{
    struct frame f = {7, 4.0f, 4.0f, 1.0f, {0.0f, 0.0f, 0.0f, 1.0f}, 0};
    struct target t;
    int diff;

    if (!target_create(&t))
    {
        skip("Cannot create a DC render target\n");
        target_destroy(&t);
        return;
    }
    if (!reference(&f, ref))
    {
        target_destroy(&t);
        return;
    }
    /* The run first, then 400 other runs in one frame (more than a cache of recent runs holds), then the run again */
    draw_frame(&t, &f);
    diff = compare(t.bits, ref, 0, HEIGHT);
    ok(diff == 0, "first: %d pixels differ\n", diff);
    f.others = 400;
    draw_frame(&t, &f);
    diff = compare(t.bits, ref, 0, HEIGHT);
    ok(diff == 0, "after 400 other runs: %d pixels differ\n", diff);
    f.others = 0;
    draw_frame(&t, &f);
    diff = compare(t.bits, ref, 0, HEIGHT);
    ok(diff == 0, "again: %d pixels differ\n", diff);
    target_destroy(&t);
}

static void test_shape_after_text(void)
{
    struct frame text_and_ellipse = {3, 4.0f, 4.0f, 1.0f, {0.1f, 0.3f, 0.8f, 1.0f}, 0, TRUE};
    struct frame ellipse_only = {3, 4.0f, 4.0f, 1.0f, {0.1f, 0.3f, 0.8f, 1.0f}, 0, FALSE, TRUE};
    struct target t;
    int diff, i;

    if (!target_create(&t))
    {
        skip("Cannot create a DC render target\n");
        target_destroy(&t);
        return;
    }
    if (!reference(&ellipse_only, ref2))
    {
        target_destroy(&t);
        return;
    }
    /* The text is in the rows above 40, the ellipse in the rows from 52 on */
    for (i = 0; i < 3; ++i)
    {
        draw_frame(&t, &text_and_ellipse);
        diff = compare(t.bits, ref2, 48, HEIGHT);
        ok(diff == 0, "frame %d: the ellipse after text differs in %d pixels from the ellipse alone\n", i, diff);
    }
    target_destroy(&t);
}

START_TEST(d2d1_textcache)
{
    HRESULT hr;

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory);
    ok(hr == S_OK, "D2D1CreateFactory failed, hr %#lx\n", hr);
    if (FAILED(hr))
        return;
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &iid_dwrite_factory, (IUnknown **)&dwrite);
    ok(hr == S_OK, "DWriteCreateFactory failed, hr %#lx\n", hr);
    if (SUCCEEDED(hr))
        hr = IDWriteFactory_CreateTextFormat(dwrite, L"Arial", NULL, DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"en-us", &format);
    ok(hr == S_OK, "CreateTextFormat failed, hr %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        test_repeated_runs();
        test_many_runs();
        test_shape_after_text();
        IDWriteTextFormat_Release(format);
    }
    if (dwrite)
        IDWriteFactory_Release(dwrite);
    ID2D1Factory_Release(factory);
}
