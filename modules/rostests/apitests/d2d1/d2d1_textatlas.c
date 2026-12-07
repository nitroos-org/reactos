/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Direct2D text drawn in one frame without a flush gives the pixels of the same draws each followed by
 *              a flush: runs with other brushes, antialias modes, transforms and clips between them, other draws
 *              between them, more runs than a glyph atlas holds, runs too large for one, a brush changed or
 *              released before the frame ends
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <stdio.h>
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include "wine/test.h"

#define WIDTH 640
#define HEIGHT 400

/* IID_IDWriteFactory (dwrite.h); the GUID libraries this test links do not carry it */
static const GUID iid_dwrite_factory = {0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};

static ID2D1Factory *factory;
static IDWriteFactory *dwrite;
static IDWriteTextFormat *small_format, *big_format, *huge_format;
static IDWriteRenderingParams *huge_params;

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

    memset(t, 0, sizeof(*t));
    memset(&desc, 0, sizeof(desc));
    desc.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    desc.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
    if (FAILED(ID2D1Factory_CreateDCRenderTarget(factory, &desc, &t->rt)))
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

/* A row draws between BeginDraw and EndDraw; with "flush" every draw is followed by Flush, so that nothing is held
 * back from one draw to the next. */
struct row
{
    const char *name;
    void (*draw)(ID2D1RenderTarget *r, BOOL flush);
    int min_drawn; /* pixels that must not be white */
};

static void after_draw(ID2D1RenderTarget *r, BOOL flush)
{
    /* Flush draws what was held back; its result is not what this test is about (it is a stub that returns
     * E_NOTIMPL in Wine's d2d1). */
    if (flush)
        ID2D1RenderTarget_Flush(r, NULL, NULL);
}

static void text(ID2D1RenderTarget *r, IDWriteTextFormat *f, const WCHAR *s, float x, float y, ID2D1Brush *brush)
{
    D2D1_RECT_F rect;

    rect.left = x; rect.top = y; rect.right = x + 2000.0f; rect.bottom = y + 400.0f;
    ID2D1RenderTarget_DrawText(r, s, wcslen(s), f, &rect, brush, D2D1_DRAW_TEXT_OPTIONS_NONE,
            DWRITE_MEASURING_MODE_NATURAL);
}

static ID2D1SolidColorBrush *solid(ID2D1RenderTarget *r, float red, float green, float blue, float alpha)
{
    D2D1_COLOR_F c;
    ID2D1SolidColorBrush *b = NULL;

    c.r = red; c.g = green; c.b = blue; c.a = alpha;
    ID2D1RenderTarget_CreateSolidColorBrush(r, &c, NULL, &b);
    return b;
}

/* Runs that overlap, the brush changing from run to run, opaque and translucent */
static void row_brushes(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b[4];
    WCHAR s[64];
    int i;

    b[0] = solid(r, 0.8f, 0.1f, 0.1f, 1.0f);
    b[1] = solid(r, 0.1f, 0.2f, 0.9f, 1.0f);
    b[2] = solid(r, 0.1f, 0.6f, 0.2f, 0.5f);
    b[3] = solid(r, 0.0f, 0.0f, 0.0f, 0.8f);
    for (i = 0; i < 40; ++i)
    {
        wsprintfW(s, L"Brush %d: overlapping text, Agjy %d", i, i * 7);
        text(r, small_format, s, (float)(i % 7) * 9.0f, (float)(i % 20) * 9.0f, (ID2D1Brush *)b[(i * 3 + i / 4) % 4]);
        after_draw(r, flush);
    }
    for (i = 0; i < 4; ++i)
        ID2D1SolidColorBrush_Release(b[i]);
}

/* ClearType, grayscale and aliased runs interleaved, with one brush */
static void row_antialias(ID2D1RenderTarget *r, BOOL flush)
{
    static const D2D1_TEXT_ANTIALIAS_MODE modes[] =
    {
        D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE, D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE,
        D2D1_TEXT_ANTIALIAS_MODE_ALIASED, D2D1_TEXT_ANTIALIAS_MODE_DEFAULT,
    };
    ID2D1SolidColorBrush *b = solid(r, 0.2f, 0.4f, 0.8f, 1.0f);
    WCHAR s[64];
    int i;

    for (i = 0; i < 24; ++i)
    {
        ID2D1RenderTarget_SetTextAntialiasMode(r, modes[i % 4]);
        wsprintfW(s, L"Mode %d, run %d: The quick brown fox", i % 4, i);
        text(r, small_format, s, 4.0f + (float)(i % 3) * 5.0f, 4.0f + (float)i * 11.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
    }
    ID2D1RenderTarget_SetTextAntialiasMode(r, D2D1_TEXT_ANTIALIAS_MODE_DEFAULT);
    ID2D1SolidColorBrush_Release(b);
}

/* The transform changes between runs: scale, rotation, fractional translation */
static void row_transform(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b = solid(r, 0.0f, 0.0f, 0.0f, 1.0f);
    D2D1_MATRIX_3X2_F m;
    WCHAR s[64];
    float c, sn;
    int i;

    for (i = 0; i < 16; ++i)
    {
        c = (i % 4 == 3) ? 0.9659258f : 1.0f; /* 15 degrees every fourth run */
        sn = (i % 4 == 3) ? 0.2588190f : 0.0f;
        m._11 = c * (1.0f + (float)(i % 3) * 0.25f); m._12 = sn;
        m._21 = -sn; m._22 = c * (1.0f + (float)(i % 3) * 0.25f);
        m._31 = 10.0f + (float)i * 3.3f; m._32 = 10.0f + (float)i * 21.7f;
        ID2D1RenderTarget_SetTransform(r, &m);
        wsprintfW(s, L"Transform %d: The quick brown fox", i);
        text(r, small_format, s, 0.0f, 0.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
    }
    m._11 = 1.0f; m._12 = 0.0f; m._21 = 0.0f; m._22 = 1.0f; m._31 = 0.0f; m._32 = 0.0f;
    ID2D1RenderTarget_SetTransform(r, &m);
    ID2D1SolidColorBrush_Release(b);
}

/* A clip pushed and popped between runs that overlap */
static void row_clip(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b = solid(r, 0.6f, 0.1f, 0.5f, 1.0f);
    D2D1_RECT_F clip;
    WCHAR s[64];
    int i;

    for (i = 0; i < 18; ++i)
    {
        if (i % 3 == 1)
        {
            clip.left = 20.0f + (float)i * 7.0f; clip.top = 0.0f;
            clip.right = clip.left + 150.0f; clip.bottom = (float)HEIGHT;
            ID2D1RenderTarget_PushAxisAlignedClip(r, &clip, D2D1_ANTIALIAS_MODE_ALIASED);
        }
        wsprintfW(s, L"Clip %d: The quick brown fox jumps over", i);
        text(r, small_format, s, 4.0f, 4.0f + (float)(i / 2) * 14.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
        if (i % 3 == 1)
            ID2D1RenderTarget_PopAxisAlignedClip(r);
    }
    ID2D1SolidColorBrush_Release(b);
}

/* Fills, an outline and an ellipse between runs, overlapping them, with the same brush and others */
static void row_other_draws(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b = solid(r, 0.1f, 0.1f, 0.1f, 1.0f), *f = solid(r, 0.9f, 0.8f, 0.2f, 1.0f);
    D2D1_RECT_F rect;
    D2D1_ELLIPSE e;
    WCHAR s[64];
    int i;

    for (i = 0; i < 20; ++i)
    {
        wsprintfW(s, L"Other %d: The quick brown fox jumps", i);
        text(r, small_format, s, 4.0f + (float)(i % 5) * 6.0f, 4.0f + (float)i * 17.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
        rect.left = 30.0f + (float)(i % 4) * 40.0f; rect.top = (float)i * 17.0f + 6.0f;
        rect.right = rect.left + 60.0f; rect.bottom = rect.top + 12.0f;
        switch (i % 4)
        {
            case 0: ID2D1RenderTarget_FillRectangle(r, &rect, (ID2D1Brush *)f); break;
            case 1: ID2D1RenderTarget_FillRectangle(r, &rect, (ID2D1Brush *)b); break;
            case 2: ID2D1RenderTarget_DrawRectangle(r, &rect, (ID2D1Brush *)f, 3.0f, NULL); break;
            default:
                e.point.x = rect.left + 30.0f; e.point.y = rect.top + 6.0f; e.radiusX = 30.0f; e.radiusY = 9.0f;
                ID2D1RenderTarget_FillEllipse(r, &e, (ID2D1Brush *)f);
                break;
        }
        after_draw(r, flush);
    }
    ID2D1SolidColorBrush_Release(f);
    ID2D1SolidColorBrush_Release(b);
}

/* More large runs in one frame, with one brush, than one atlas holds: runs held back while the space they were read
 * from is given to other runs */
static void row_eviction(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b = solid(r, 0.0f, 0.0f, 0.0f, 1.0f), *c = solid(r, 0.7f, 0.0f, 0.0f, 1.0f);
    WCHAR s[64];
    int i;

    for (i = 0; i < 64; ++i)
    {
        wsprintfW(s, L"Run %02d Agjy", i);
        text(r, big_format, s, (float)((i * 37) % 200) - 20.0f, (float)((i * 53) % 330) - 10.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
    }
    /* The first runs again: they left the atlas */
    for (i = 0; i < 8; ++i)
    {
        wsprintfW(s, L"Run %02d Agjy", i);
        text(r, big_format, s, (float)((i * 37) % 200) - 20.0f, (float)((i * 53) % 330) - 10.0f, (ID2D1Brush *)c);
        after_draw(r, flush);
    }
    ID2D1SolidColorBrush_Release(c);
    ID2D1SolidColorBrush_Release(b);
}

/* More distinct small runs in one frame, with one brush, than the cache of glyph runs keeps (256) */
static void row_many_runs(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b = solid(r, 0.3f, 0.0f, 0.4f, 1.0f);
    WCHAR s[64];
    int i;

    for (i = 0; i < 300; ++i)
    {
        wsprintfW(s, L"%03d many runs", i);
        text(r, small_format, s, (float)((i * 41) % 560), (float)((i * 13) % 385), (ID2D1Brush *)b);
        after_draw(r, flush);
    }
    ID2D1SolidColorBrush_Release(b);
}

/* 20 runs, each always at its own place, drawn 1,200 times with one brush: more draws than one draw call of held
 * back runs takes (1024) */
static void row_repeats(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b = solid(r, 0.1f, 0.1f, 0.5f, 1.0f);
    WCHAR s[64];
    int i, k;

    for (i = 0; i < 1200; ++i)
    {
        k = (i * 7) % 20;
        wsprintfW(s, L"Repeated run %d of twenty", k);
        text(r, small_format, s, 5.0f + (float)(k % 4) * 150.0f, 5.0f + (float)(k / 4) * 70.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
    }
    ID2D1SolidColorBrush_Release(b);
}

/* Wide small runs that give every row of the atlas to low shelves, then a large run that fits no shelf, then small
 * runs again, all with one brush: every run in the atlas leaves it while runs are held back */
static void row_mixed_heights(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b = solid(r, 0.0f, 0.3f, 0.2f, 1.0f);
    WCHAR s[128];
    int i, j;

    for (j = 0; j < 2; ++j)
    {
        for (i = 0; i < 60; ++i)
        {
            wsprintfW(s, L"%02d wide run: the quick brown fox jumps over the lazy dog, %d %d", i, j, i * 7);
            text(r, small_format, s, (float)((i * 3) % 40) - 10.0f, (float)((i * 6) % 380), (ID2D1Brush *)b);
            after_draw(r, flush);
        }
        wsprintfW(s, L"Tall %d", j);
        text(r, big_format, s, 100.0f + (float)j * 150.0f, 150.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
    }
    ID2D1SolidColorBrush_Release(b);
}

/* Runs too tall or too wide for the atlas between runs that are in it */
static void row_oversized(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b = solid(r, 0.1f, 0.3f, 0.6f, 1.0f), *c = solid(r, 0.8f, 0.5f, 0.0f, 0.7f);
    WCHAR s[400];
    int i, j;

    for (i = 0; i < 6; ++i)
    {
        wsprintfW(s, L"Small %d: The quick brown fox", i);
        text(r, small_format, s, 10.0f, 10.0f + (float)i * 50.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
        if (i % 2)
        {
            /* Without a rendering mode of its own, text this large is drawn from outlines */
            if (huge_params)
                ID2D1RenderTarget_SetTextRenderingParams(r, huge_params);
            wsprintfW(s, L"Ag%d", i);
            text(r, huge_format, s, (float)i * 40.0f - 60.0f, -60.0f, (ID2D1Brush *)c);
            ID2D1RenderTarget_SetTextRenderingParams(r, NULL);
        }
        else
        {
            for (j = 0; j < 300; ++j)
                s[j] = L'a' + (j * 7 + i) % 26;
            s[300] = 0;
            text(r, small_format, s, -200.0f * (float)i, 20.0f + (float)i * 50.0f, (ID2D1Brush *)c);
        }
        after_draw(r, flush);
    }
    ID2D1SolidColorBrush_Release(c);
    ID2D1SolidColorBrush_Release(b);
}

/* One brush object: its colour and opacity change between runs, and it is released before EndDraw */
static void row_brush_changes(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b = solid(r, 0.0f, 0.0f, 0.0f, 1.0f);
    D2D1_COLOR_F c;
    WCHAR s[64];
    int i;

    for (i = 0; i < 12; ++i)
    {
        c.r = (float)(i % 3) * 0.4f; c.g = (float)(i % 4) * 0.3f; c.b = 0.5f; c.a = 1.0f;
        if (i % 2)
            ID2D1SolidColorBrush_SetColor(b, &c);
        if (i % 5 == 4)
            ID2D1SolidColorBrush_SetOpacity(b, 0.6f);
        wsprintfW(s, L"Colour %d: The quick brown fox jumps", i);
        text(r, small_format, s, 4.0f + (float)(i % 2) * 3.0f, 4.0f + (float)i * 9.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
    }
    ID2D1SolidColorBrush_Release(b);
}

/* The brush and eviction rows drawn by a compatible render target, then drawn as a bitmap */
static void row_compatible(ID2D1RenderTarget *r, BOOL flush)
{
    D2D1_COLOR_F clear = {1.0f, 1.0f, 0.9f, 1.0f};
    ID2D1BitmapRenderTarget *c;
    ID2D1Bitmap *bitmap;
    D2D1_SIZE_F size;
    HRESULT hr;

    size.width = WIDTH; size.height = HEIGHT;
    hr = ID2D1RenderTarget_CreateCompatibleRenderTarget(r, &size, NULL, NULL,
            D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &c);
    ok(hr == S_OK, "CreateCompatibleRenderTarget failed, hr %#lx\n", hr);
    if (FAILED(hr))
        return;
    ID2D1BitmapRenderTarget_BeginDraw(c);
    ID2D1BitmapRenderTarget_Clear(c, &clear);
    row_brushes((ID2D1RenderTarget *)c, flush);
    row_eviction((ID2D1RenderTarget *)c, flush);
    hr = ID2D1BitmapRenderTarget_EndDraw(c, NULL, NULL);
    ok(hr == S_OK, "EndDraw failed, hr %#lx\n", hr);
    hr = ID2D1BitmapRenderTarget_GetBitmap(c, &bitmap);
    ok(hr == S_OK, "GetBitmap failed, hr %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        ID2D1RenderTarget_DrawBitmap(r, bitmap, NULL, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, NULL);
        ID2D1Bitmap_Release(bitmap);
    }
    ID2D1BitmapRenderTarget_Release(c);
}

static const struct row rows[] =
{
    {"brushes", row_brushes, 2000},
    {"antialias", row_antialias, 2000},
    {"transform", row_transform, 2000},
    {"clip", row_clip, 1000},
    {"other_draws", row_other_draws, 4000},
    {"eviction", row_eviction, 20000},
    {"many_runs", row_many_runs, 10000},
    {"mixed_heights", row_mixed_heights, 10000},
    {"repeats", row_repeats, 2000},
    {"oversized", row_oversized, 5000},
    {"brush_changes", row_brush_changes, 1000},
    {"compatible", row_compatible, 20000},
};

static void draw_row(struct target *t, const struct row *row, BOOL flush)
{
    ID2D1RenderTarget *r = (ID2D1RenderTarget *)t->rt;
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f};
    HRESULT hr;

    ID2D1RenderTarget_BeginDraw(r);
    ID2D1RenderTarget_Clear(r, &white);
    row->draw(r, flush);
    hr = ID2D1RenderTarget_EndDraw(r, NULL, NULL);
    ok(hr == S_OK, "%s: EndDraw failed, hr %#lx\n", row->name, hr);
    GdiFlush();
}

static int compare(const DWORD *a, const DWORD *b)
{
    int i, n = 0;

    for (i = 0; i < WIDTH * HEIGHT; ++i)
        if ((a[i] & 0xffffff) != (b[i] & 0xffffff)) ++n;
    return n;
}

static int drawn(const DWORD *a)
{
    int i, n = 0;

    for (i = 0; i < WIDTH * HEIGHT; ++i)
        if ((a[i] & 0xffffff) != 0xffffff) ++n;
    return n;
}

static unsigned int hash(const DWORD *a)
{
    unsigned int h = 2166136261u;
    int i;

    for (i = 0; i < WIDTH * HEIGHT; ++i)
        h = (h ^ (a[i] & 0xffffff)) * 16777619u;
    return h;
}

static DWORD held[WIDTH * HEIGHT], flushed[WIDTH * HEIGHT];

static void test_rows(void)
{
    struct target a, b;
    unsigned int i, frame;
    int diff;

    for (i = 0; i < ARRAY_SIZE(rows); ++i)
    {
        if (!target_create(&a) || !target_create(&b))
        {
            skip("Cannot create a DC render target\n");
            target_destroy(&a);
            target_destroy(&b);
            return;
        }
        /* Frame 1 rasterises every run, frame 2 finds them drawn before */
        for (frame = 1; frame <= 2; ++frame)
        {
            draw_row(&a, &rows[i], FALSE);
            memcpy(held, a.bits, sizeof(held));
            draw_row(&b, &rows[i], TRUE);
            memcpy(flushed, b.bits, sizeof(flushed));
            diff = compare(held, flushed);
            ok(diff == 0, "%s, frame %u: %d pixels differ from the same draws flushed one by one\n",
                    rows[i].name, frame, diff);
            diff = drawn(held);
            ok(diff >= rows[i].min_drawn, "%s, frame %u: only %d pixels drawn\n", rows[i].name, frame, diff);
            trace("%s frame %u hash %08x drawn %d\n", rows[i].name, frame, hash(held), diff);
        }
        target_destroy(&a);
        target_destroy(&b);
    }
}

static IDWriteTextFormat *create_format(float size)
{
    IDWriteTextFormat *f = NULL;
    HRESULT hr;

    hr = IDWriteFactory_CreateTextFormat(dwrite, L"Arial", NULL, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &f);
    ok(hr == S_OK, "CreateTextFormat(%.0f) failed, hr %#lx\n", size, hr);
    if (f)
        IDWriteTextFormat_SetWordWrapping(f, DWRITE_WORD_WRAPPING_NO_WRAP);
    return f;
}

START_TEST(d2d1_textatlas)
{
    HRESULT hr;

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory);
    ok(hr == S_OK, "D2D1CreateFactory failed, hr %#lx\n", hr);
    if (FAILED(hr))
        return;
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &iid_dwrite_factory, (IUnknown **)&dwrite);
    ok(hr == S_OK, "DWriteCreateFactory failed, hr %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        small_format = create_format(14.0f);
        big_format = create_format(56.0f);
        huge_format = create_format(320.0f);
        hr = IDWriteFactory_CreateCustomRenderingParams(dwrite, 1.8f, 0.5f, 1.0f, DWRITE_PIXEL_GEOMETRY_RGB,
                DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, &huge_params);
        ok(hr == S_OK, "CreateCustomRenderingParams failed, hr %#lx\n", hr);
        if (small_format && big_format && huge_format)
            test_rows();
        if (huge_params) IDWriteRenderingParams_Release(huge_params);
        if (small_format) IDWriteTextFormat_Release(small_format);
        if (big_format) IDWriteTextFormat_Release(big_format);
        if (huge_format) IDWriteTextFormat_Release(huge_format);
        IDWriteFactory_Release(dwrite);
    }
    ID2D1Factory_Release(factory);
}
