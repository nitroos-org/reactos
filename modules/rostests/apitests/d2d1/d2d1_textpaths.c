/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Direct2D text drawn from the glyph atlas on the render target kinds and with the settings that
 *              d2d1_textatlas does not use: window render targets (also after Resize and after a new target on
 *              the same window), gradient and bitmap brushes, DPI 120 and 144, a multithreaded factory, DXGI
 *              surface render targets and device contexts on an application bitmap, render targets released in
 *              the middle of a frame. Every picture is compared with the same draws followed by a flush each.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <stdio.h>
#include <windows.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <psapi.h>

#include "wine/test.h"

#define WIDTH 300
#define HEIGHT 200
#define PIXELS (WIDTH * HEIGHT)

/* The GUID libraries this test links do not carry these */
static const GUID iid_dwrite_factory = {0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};
static const GUID iid_d2d1_factory1 = {0xbb12d362, 0xdaee, 0x4b9a, {0xaa, 0x1d, 0x14, 0xba, 0x40, 0x1c, 0xfa, 0x1f}};
static const GUID iid_dxgi_device = {0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};
static const GUID iid_dxgi_surface = {0xcafcb56c, 0x6ac3, 0x4889, {0xbf, 0x47, 0x9e, 0x23, 0xbb, 0xd2, 0x60, 0xec}};

static ID2D1Factory *factory;
static ID2D1Factory *mt_factory;
static IDWriteFactory *dwrite;
static IDWriteTextFormat *small_format, *big_format, *evict_format;

static DWORD held[PIXELS], flushed[PIXELS];

/* ---- pictures ---------------------------------------------------------------------------------------------- */

static int compare(const DWORD *a, const DWORD *b, int count)
{
    int i, n = 0;

    for (i = 0; i < count; ++i)
        if ((a[i] & 0xffffff) != (b[i] & 0xffffff)) ++n;
    return n;
}

static int count_not_white(const DWORD *a, int count)
{
    int i, n = 0;

    for (i = 0; i < count; ++i)
        if ((a[i] & 0xffffff) != 0xffffff) ++n;
    return n;
}

static unsigned int hash(const DWORD *a, int count)
{
    unsigned int h = 2166136261u;
    int i;

    for (i = 0; i < count; ++i)
        h = (h ^ (a[i] & 0xffffff)) * 16777619u;
    return h;
}

/* The held-back picture must equal the flushed one; it must show text (not white everywhere) and the cleared
 * background (white in more than half of the pixels: a frame of another kind or a desktop is not that). */
static void check_pair(const char *what, unsigned int frame, int w, int h, int min_drawn)
{
    int diff = compare(held, flushed, w * h);
    int drawn = count_not_white(held, w * h);

    if (diff)
    {
        int i, x0 = w, y0 = h, x1 = -1, y1 = -1, first = -1;

        for (i = 0; i < w * h; ++i)
        {
            if ((held[i] & 0xffffff) == (flushed[i] & 0xffffff))
                continue;
            if (first < 0)
                first = i;
            x0 = min(x0, i % w); x1 = max(x1, i % w);
            y0 = min(y0, i / w); y1 = max(y1, i / w);
        }
        ok(0, "%s, frame %u: %d pixels differ from the same draws flushed one by one, in x %d-%d, y %d-%d, the first "
                "at %d,%d is %06lx against %06lx\n", what, frame, diff, x0, x1, y0, y1, first % w, first / w,
                held[first] & 0xffffff, flushed[first] & 0xffffff);
    }
    else
        ok(1, "%s, frame %u: the pictures are equal\n", what, frame);
    ok(drawn >= min_drawn && drawn <= w * h * 9 / 10, "%s, frame %u: %d pixels are not white (expected %d to %d)\n",
            what, frame, drawn, min_drawn, w * h * 9 / 10);
    trace("%s frame %u hash %08x drawn %d\n", what, frame, hash(held, w * h), drawn);
}

/* ---- drawing helpers --------------------------------------------------------------------------------------- */

static void after_draw(ID2D1RenderTarget *r, BOOL flush)
{
    /* Flush draws what was held back; its result is not what this test is about (a stub that returns E_NOTIMPL
     * in Wine's d2d1). */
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

static void rectf(D2D1_RECT_F *rect, float l, float t, float r, float b)
{
    rect->left = l; rect->top = t; rect->right = r; rect->bottom = b;
}

/* ---- scenes: drawn between BeginDraw and EndDraw; with "flush" every draw is followed by Flush ---------------- */

struct scene
{
    const char *name;
    void (*draw)(ID2D1RenderTarget *r, BOOL flush);
    int min_drawn; /* pixels that must not be white, at 96 DPI */
};

/* Text alone: runs that overlap, two brushes */
static void scene_text(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b[2];
    WCHAR s[64];
    int i;

    b[0] = solid(r, 0.1f, 0.1f, 0.1f, 1.0f);
    b[1] = solid(r, 0.7f, 0.1f, 0.1f, 1.0f);
    for (i = 0; i < 30; ++i)
    {
        wsprintfW(s, L"Text run %d: Agjy quick fox", i);
        text(r, small_format, s, (float)(i % 5) * 8.0f, (float)i * 6.2f, (ID2D1Brush *)b[(i / 3) % 2]);
        after_draw(r, flush);
    }
    ID2D1SolidColorBrush_Release(b[1]);
    ID2D1SolidColorBrush_Release(b[0]);
}

/* Text between fills, an outline and an ellipse, overlapping the text */
static void scene_fills(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b = solid(r, 0.1f, 0.1f, 0.1f, 1.0f), *f = solid(r, 0.9f, 0.8f, 0.2f, 1.0f);
    ID2D1SolidColorBrush *t = solid(r, 0.2f, 0.5f, 0.9f, 0.5f);
    D2D1_RECT_F rect;
    D2D1_ELLIPSE e;
    WCHAR s[64];
    int i;

    for (i = 0; i < 16; ++i)
    {
        wsprintfW(s, L"Fill %d: The quick brown fox", i);
        text(r, small_format, s, 4.0f + (float)(i % 4) * 6.0f, 2.0f + (float)i * 12.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
        rectf(&rect, 20.0f + (float)(i % 5) * 40.0f, (float)i * 12.0f + 4.0f, 80.0f + (float)(i % 5) * 40.0f,
                (float)i * 12.0f + 14.0f);
        switch (i % 4)
        {
            case 0: ID2D1RenderTarget_FillRectangle(r, &rect, (ID2D1Brush *)f); break;
            case 1: ID2D1RenderTarget_FillRectangle(r, &rect, (ID2D1Brush *)t); break;
            case 2: ID2D1RenderTarget_DrawRectangle(r, &rect, (ID2D1Brush *)f, 2.0f, NULL); break;
            default:
                e.point.x = rect.left + 30.0f; e.point.y = rect.top + 5.0f; e.radiusX = 30.0f; e.radiusY = 7.0f;
                ID2D1RenderTarget_FillEllipse(r, &e, (ID2D1Brush *)f);
                break;
        }
        after_draw(r, flush);
        wsprintfW(s, L"Again %d", i);
        text(r, small_format, s, 30.0f + (float)(i % 3) * 20.0f, 6.0f + (float)i * 12.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
    }
    ID2D1SolidColorBrush_Release(t);
    ID2D1SolidColorBrush_Release(f);
    ID2D1SolidColorBrush_Release(b);
}

/* Brushes, two sizes, a transform, a clip and fills changing between runs */
static void scene_mixed(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b[4];
    D2D1_MATRIX_3X2_F m;
    D2D1_RECT_F rect;
    WCHAR s[64];
    BOOL clipped = FALSE;
    int i;

    b[0] = solid(r, 0.8f, 0.1f, 0.1f, 1.0f);
    b[1] = solid(r, 0.1f, 0.2f, 0.9f, 1.0f);
    b[2] = solid(r, 0.1f, 0.6f, 0.2f, 0.5f);
    b[3] = solid(r, 0.0f, 0.0f, 0.0f, 0.8f);
    for (i = 0; i < 48; ++i)
    {
        if (i % 9 == 0 || i % 9 == 4)
        {
            float scale = i % 9 ? 1.25f : 1.0f;

            m._11 = scale; m._12 = 0.0f; m._21 = 0.0f; m._22 = scale;
            m._31 = i % 9 ? 7.5f : 0.0f; m._32 = i % 9 ? 3.25f : 0.0f;
            ID2D1RenderTarget_SetTransform(r, &m);
        }
        if (i % 7 == 3)
        {
            rectf(&rect, 20.0f + (float)i, 0.0f, 150.0f + (float)i, (float)HEIGHT);
            ID2D1RenderTarget_PushAxisAlignedClip(r, &rect, D2D1_ANTIALIAS_MODE_ALIASED);
            clipped = TRUE;
        }
        wsprintfW(s, L"Mix %d: overlapping Agjy %d", i, i * 7);
        text(r, i % 6 == 5 ? big_format : small_format, s, (float)(i % 7) * 9.0f, (float)(i % 14) * 12.0f,
                (ID2D1Brush *)b[(i * 3 + i / 4) % 4]);
        after_draw(r, flush);
        if (i % 5 == 2)
        {
            rectf(&rect, (float)(i % 6) * 30.0f, (float)(i % 11) * 14.0f, (float)(i % 6) * 30.0f + 40.0f,
                    (float)(i % 11) * 14.0f + 8.0f);
            ID2D1RenderTarget_FillRectangle(r, &rect, (ID2D1Brush *)b[(i + 1) % 4]);
            after_draw(r, flush);
        }
        if (clipped && i % 7 == 5)
        {
            ID2D1RenderTarget_PopAxisAlignedClip(r);
            clipped = FALSE;
        }
    }
    if (clipped)
        ID2D1RenderTarget_PopAxisAlignedClip(r);
    m._11 = 1.0f; m._12 = 0.0f; m._21 = 0.0f; m._22 = 1.0f; m._31 = 0.0f; m._32 = 0.0f;
    ID2D1RenderTarget_SetTransform(r, &m);
    for (i = 0; i < 4; ++i)
        ID2D1SolidColorBrush_Release(b[i]);
}

/* The DPI of the target changes between runs (and is restored at the end) */
static void scene_dpi_change(ID2D1RenderTarget *r, BOOL flush)
{
    static const float dpis[] = {96.0f, 120.0f, 144.0f, 192.0f};
    ID2D1SolidColorBrush *b = solid(r, 0.1f, 0.1f, 0.4f, 1.0f);
    float dx, dy;
    WCHAR s[64];
    int i;

    ID2D1RenderTarget_GetDpi(r, &dx, &dy);
    for (i = 0; i < 24; ++i)
    {
        ID2D1RenderTarget_SetDpi(r, dpis[i % 4], dpis[i % 4]);
        wsprintfW(s, L"Dpi %d: %d dots Agjy", i, (int)dpis[i % 4]);
        text(r, small_format, s, 2.0f + (float)(i % 3) * 5.0f, 2.0f + (float)i * 7.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
    }
    ID2D1RenderTarget_SetDpi(r, dx, dy);
    ID2D1SolidColorBrush_Release(b);
}

enum special_brush {BRUSH_LINEAR, BRUSH_RADIAL, BRUSH_BITMAP};

static ID2D1Brush *create_special_brush(ID2D1RenderTarget *r, enum special_brush kind)
{
    D2D1_GRADIENT_STOP stops[3];
    ID2D1GradientStopCollection *collection;
    ID2D1Brush *brush = NULL;
    HRESULT hr;

    if (kind == BRUSH_BITMAP)
    {
        D2D1_BITMAP_BRUSH_PROPERTIES bbp;
        D2D1_BITMAP_PROPERTIES bp;
        ID2D1BitmapBrush *bb = NULL;
        ID2D1Bitmap *bitmap = NULL;
        DWORD pixels[16 * 16];
        D2D1_SIZE_U size;
        int i;

        for (i = 0; i < 16 * 16; ++i)
            pixels[i] = ((i % 16) / 4 + (i / 16) / 4) % 2 ? 0xff2060d0 : 0xffe0a020;
        size.width = 16; size.height = 16;
        bp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        bp.dpiX = 96.0f; bp.dpiY = 96.0f;
        hr = ID2D1RenderTarget_CreateBitmap(r, size, pixels, 16 * 4, &bp, &bitmap);
        ok(hr == S_OK, "CreateBitmap failed, hr %#lx\n", hr);
        if (FAILED(hr))
            return NULL;
        bbp.extendModeX = D2D1_EXTEND_MODE_WRAP;
        bbp.extendModeY = D2D1_EXTEND_MODE_WRAP;
        bbp.interpolationMode = D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR;
        hr = ID2D1RenderTarget_CreateBitmapBrush(r, bitmap, &bbp, NULL, &bb);
        ok(hr == S_OK, "CreateBitmapBrush failed, hr %#lx\n", hr);
        ID2D1Bitmap_Release(bitmap);
        return (ID2D1Brush *)bb;
    }

    stops[0].position = 0.0f; stops[0].color.r = 0.9f; stops[0].color.g = 0.1f; stops[0].color.b = 0.1f;
    stops[0].color.a = 1.0f;
    stops[1].position = 0.5f; stops[1].color.r = 0.1f; stops[1].color.g = 0.7f; stops[1].color.b = 0.2f;
    stops[1].color.a = 0.6f;
    stops[2].position = 1.0f; stops[2].color.r = 0.1f; stops[2].color.g = 0.1f; stops[2].color.b = 0.9f;
    stops[2].color.a = 1.0f;
    hr = ID2D1RenderTarget_CreateGradientStopCollection(r, stops, 3, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
            &collection);
    ok(hr == S_OK, "CreateGradientStopCollection failed, hr %#lx\n", hr);
    if (FAILED(hr))
        return NULL;
    if (kind == BRUSH_LINEAR)
    {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lp;
        ID2D1LinearGradientBrush *lb = NULL;

        lp.startPoint.x = 0.0f; lp.startPoint.y = 0.0f; lp.endPoint.x = (float)WIDTH; lp.endPoint.y = (float)HEIGHT;
        hr = ID2D1RenderTarget_CreateLinearGradientBrush(r, &lp, NULL, collection, &lb);
        ok(hr == S_OK, "CreateLinearGradientBrush failed, hr %#lx\n", hr);
        brush = (ID2D1Brush *)lb;
    }
    else
    {
        D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES rp;
        ID2D1RadialGradientBrush *rb = NULL;

        rp.center.x = (float)WIDTH / 2.0f; rp.center.y = (float)HEIGHT / 2.0f;
        rp.gradientOriginOffset.x = 20.0f; rp.gradientOriginOffset.y = -10.0f;
        rp.radiusX = (float)WIDTH / 2.0f; rp.radiusY = (float)HEIGHT / 2.0f;
        hr = ID2D1RenderTarget_CreateRadialGradientBrush(r, &rp, NULL, collection, &rb);
        ok(hr == S_OK, "CreateRadialGradientBrush failed, hr %#lx\n", hr);
        brush = (ID2D1Brush *)rb;
    }
    ID2D1GradientStopCollection_Release(collection);
    return brush;
}

/* Runs with a gradient or bitmap brush (drawn at once) interleaved with runs of solid brushes (held back), small
 * and large, opaque and translucent, overlapping */
static void scene_special(ID2D1RenderTarget *r, BOOL flush, enum special_brush kind)
{
    ID2D1SolidColorBrush *b0 = solid(r, 0.0f, 0.0f, 0.0f, 1.0f), *b1 = solid(r, 0.0f, 0.4f, 0.4f, 0.7f);
    ID2D1Brush *special = create_special_brush(r, kind);
    D2D1_RECT_F rect;
    WCHAR s[64];
    int i;

    if (!special)
    {
        ID2D1SolidColorBrush_Release(b1);
        ID2D1SolidColorBrush_Release(b0);
        return;
    }
    for (i = 0; i < 24; ++i)
    {
        wsprintfW(s, L"Solid %d: quick brown fox", i);
        text(r, small_format, s, (float)(i % 4) * 7.0f, (float)i * 8.0f, (ID2D1Brush *)(i % 3 ? b0 : b1));
        after_draw(r, flush);
        ID2D1Brush_SetOpacity(special, i % 4 == 3 ? 0.6f : 1.0f);
        wsprintfW(s, L"Special %d Agjy", i);
        text(r, i % 6 == 2 ? big_format : small_format, s, 12.0f + (float)(i % 5) * 9.0f, 3.0f + (float)i * 8.0f,
                special);
        after_draw(r, flush);
        wsprintfW(s, L"Solid again %d", i);
        text(r, small_format, s, 30.0f + (float)(i % 3) * 11.0f, 5.0f + (float)i * 8.0f, (ID2D1Brush *)b0);
        after_draw(r, flush);
        if (i % 6 == 5)
        {
            rectf(&rect, 100.0f, (float)i * 8.0f, 200.0f, (float)i * 8.0f + 6.0f);
            ID2D1RenderTarget_FillRectangle(r, &rect, special);
            after_draw(r, flush);
        }
    }
    ID2D1Brush_Release(special);
    ID2D1SolidColorBrush_Release(b1);
    ID2D1SolidColorBrush_Release(b0);
}

static void scene_linear(ID2D1RenderTarget *r, BOOL flush) { scene_special(r, flush, BRUSH_LINEAR); }
static void scene_radial(ID2D1RenderTarget *r, BOOL flush) { scene_special(r, flush, BRUSH_RADIAL); }
static void scene_bitmap(ID2D1RenderTarget *r, BOOL flush) { scene_special(r, flush, BRUSH_BITMAP); }

/* More large runs in one frame, with one brush, than one atlas holds: runs held back while the space they were read
 * from is given to other runs; then the first ones again in another colour */
static void scene_evict(ID2D1RenderTarget *r, BOOL flush)
{
    ID2D1SolidColorBrush *b = solid(r, 0.0f, 0.0f, 0.0f, 1.0f), *c = solid(r, 0.7f, 0.0f, 0.0f, 1.0f);
    WCHAR s[64];
    int i;

    for (i = 0; i < 64; ++i)
    {
        wsprintfW(s, L"Run %02d Agjy", i);
        text(r, evict_format, s, (float)((i * 37) % 200) - 20.0f, (float)((i * 53) % 190) - 10.0f, (ID2D1Brush *)b);
        after_draw(r, flush);
    }
    for (i = 0; i < 8; ++i)
    {
        wsprintfW(s, L"Run %02d Agjy", i);
        text(r, evict_format, s, (float)((i * 37) % 200) - 20.0f, (float)((i * 53) % 190) - 10.0f, (ID2D1Brush *)c);
        after_draw(r, flush);
    }
    ID2D1SolidColorBrush_Release(c);
    ID2D1SolidColorBrush_Release(b);
}

static const struct scene scene_evict_s = {"evict", scene_evict, 10000};
static const struct scene scene_text_s = {"text", scene_text, 1500};
static const struct scene scene_fills_s = {"fills", scene_fills, 2500};
static const struct scene scene_mixed_s = {"mixed", scene_mixed, 2500};
static const struct scene scene_dpi_change_s = {"dpi_change", scene_dpi_change, 500};
static const struct scene scene_linear_s = {"linear", scene_linear, 1500};
static const struct scene scene_radial_s = {"radial", scene_radial, 1500};
static const struct scene scene_bitmap_s = {"bitmap", scene_bitmap, 1500};

static void draw_frame(ID2D1RenderTarget *r, const struct scene *scene, BOOL flush)
{
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f};
    HRESULT hr;

    ID2D1RenderTarget_BeginDraw(r);
    ID2D1RenderTarget_Clear(r, &white);
    scene->draw(r, flush);
    hr = ID2D1RenderTarget_EndDraw(r, NULL, NULL);
    ok(hr == S_OK, "%s: EndDraw failed, hr %#lx\n", scene->name, hr);
}

/* ---- DC render targets ------------------------------------------------------------------------------------- */

struct target
{
    ID2D1DCRenderTarget *rt;
    HBITMAP bitmap;
    HDC dc;
    DWORD *bits;
};

static BOOL target_create(ID2D1Factory *f, struct target *t, float dpi)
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
    desc.dpiX = dpi;
    desc.dpiY = dpi;
    if (FAILED(ID2D1Factory_CreateDCRenderTarget(f, &desc, &t->rt)))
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
    memset(t, 0, sizeof(*t));
}

/* Two DC targets (one holds runs back, one is flushed after every draw), each scene drawn twice */
static void test_dc_scenes(const char *label, float dpi, const struct scene *const *scenes, unsigned int count)
{
    struct target a = {0}, b = {0};
    unsigned int i, frame;
    char name[64];

    for (i = 0; i < count; ++i)
    {
        if (!target_create(factory, &a, dpi) || !target_create(factory, &b, dpi))
        {
            skip("Cannot create a DC render target\n");
            target_destroy(&a);
            target_destroy(&b);
            return;
        }
        sprintf(name, "%s %s", label, scenes[i]->name);
        /* Frame 1 rasterises every run, frame 2 finds them cached */
        for (frame = 1; frame <= 2; ++frame)
        {
            draw_frame((ID2D1RenderTarget *)a.rt, scenes[i], FALSE);
            GdiFlush();
            memcpy(held, a.bits, sizeof(held));
            draw_frame((ID2D1RenderTarget *)b.rt, scenes[i], TRUE);
            GdiFlush();
            memcpy(flushed, b.bits, sizeof(flushed));
            /* Text at 96 DPI fills less than at 144 DPI, never less than the 96 DPI minimum */
            check_pair(name, frame, WIDTH, HEIGHT, scenes[i]->min_drawn);
        }
        target_destroy(&a);
        target_destroy(&b);
    }
}

/* (b) */
static void test_brushes(void)
{
    static const struct scene *const scenes[] = {&scene_linear_s, &scene_radial_s, &scene_bitmap_s};

    test_dc_scenes("brushes", 96.0f, scenes, ARRAY_SIZE(scenes));
}

/* (c) */
static void test_dpi(void)
{
    static const struct scene *const scenes[] = {&scene_text_s, &scene_mixed_s, &scene_radial_s, &scene_dpi_change_s,
            &scene_evict_s};

    test_dc_scenes("dpi 96", 96.0f, scenes, ARRAY_SIZE(scenes));
    test_dc_scenes("dpi 120", 120.0f, scenes, ARRAY_SIZE(scenes));
    test_dc_scenes("dpi 144", 144.0f, scenes, ARRAY_SIZE(scenes));
}

/* ---- (a) window render targets ----------------------------------------------------------------------------- */

#define WIN_Y 10

struct window
{
    HWND hwnd;
    ID2D1HwndRenderTarget *rt;
    int x, w, h;
};

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    do
    {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        Sleep(10);
    } while ((LONG)(GetTickCount() - end) < 0);
}

static BOOL screen_readable(void)
{
    HDC screen = GetDC(NULL);
    BOOL ret = screen && GetPixel(screen, 0, 0) != CLR_INVALID;

    if (screen)
        ReleaseDC(NULL, screen);
    return ret;
}

static BOOL window_rt_create(struct window *w)
{
    D2D1_RENDER_TARGET_PROPERTIES desc;
    D2D1_HWND_RENDER_TARGET_PROPERTIES hwnd_desc;
    HRESULT hr;

    memset(&desc, 0, sizeof(desc));
    desc.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    desc.pixelFormat.format = DXGI_FORMAT_UNKNOWN;
    desc.pixelFormat.alphaMode = D2D1_ALPHA_MODE_UNKNOWN;
    memset(&hwnd_desc, 0, sizeof(hwnd_desc));
    hwnd_desc.hwnd = w->hwnd;
    hwnd_desc.pixelSize.width = w->w;
    hwnd_desc.pixelSize.height = w->h;
    hwnd_desc.presentOptions = D2D1_PRESENT_OPTIONS_NONE;
    hr = ID2D1Factory_CreateHwndRenderTarget(factory, &desc, &hwnd_desc, &w->rt);
    if (FAILED(hr))
        trace("CreateHwndRenderTarget failed, hr %#lx\n", hr);
    return SUCCEEDED(hr);
}

/* The windows paint nothing themselves: a repaint while the test pumps messages would overwrite the frame the
 * render target presented */
static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            ValidateRect(hwnd, NULL);
            return 0;
    }
    return DefWindowProcA(hwnd, msg, wparam, lparam);
}

static const char *window_class(void)
{
    static const char name[] = "d2d1_textpaths_window";
    WNDCLASSA wc;

    if (!GetClassInfoA(GetModuleHandleA(NULL), name, &wc))
    {
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = window_proc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.lpszClassName = name;
        RegisterClassA(&wc);
    }
    return name;
}

static BOOL window_create(struct window *w, int x)
{
    memset(w, 0, sizeof(*w));
    w->x = x;
    w->w = WIDTH;
    w->h = HEIGHT;
    w->hwnd = CreateWindowExA(WS_EX_TOPMOST, window_class(), "d2d1_textpaths", WS_POPUP | WS_VISIBLE, x, WIN_Y, WIDTH,
            HEIGHT, NULL, NULL, GetModuleHandleA(NULL), NULL);
    ok(w->hwnd != NULL, "CreateWindowEx failed, error %lu\n", GetLastError());
    if (!w->hwnd)
        return FALSE;
    pump(100);
    return window_rt_create(w);
}

static void window_destroy(struct window *w)
{
    if (w->rt) ID2D1HwndRenderTarget_Release(w->rt);
    if (w->hwnd) DestroyWindow(w->hwnd);
    memset(w, 0, sizeof(*w));
}

/* The pixels of the window as the screen shows them: BitBlt from the screen DC (the windows are topmost and the
 * screen DC shows what the swap chain presented), after a short wait, repeated until two reads are equal. */
static BOOL is_marker(DWORD px)
{
    return abs((int)((px >> 16) & 0xff) - 10) <= 2 && abs((int)((px >> 8) & 0xff) - 199) <= 2
            && abs((int)(px & 0xff) - 31) <= 2;
}

static void window_read(const struct window *w, DWORD *out, BOOL marker)
{
    static DWORD prev[PIXELS];
    BITMAPINFO bi;
    HBITMAP bitmap;
    HDC screen, dc;
    DWORD *bits;
    DWORD start;
    int tries;

    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w->w;
    bi.bmiHeader.biHeight = -w->h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    screen = GetDC(NULL);
    bitmap = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    dc = CreateCompatibleDC(screen);
    SelectObject(dc, bitmap);
    start = GetTickCount();
    pump(100);
    for (tries = 0; tries < 100; ++tries)
    {
        BitBlt(dc, 0, 0, w->w, w->h, screen, w->x, WIN_Y, SRCCOPY);
        GdiFlush();
        /* The frame is on the screen when the centre has the marker colour (or has not: a scene frame follows a
         * marker frame), and two reads in a row give the same picture */
        if (is_marker(bits[(w->h / 2) * w->w + w->w / 2]) == marker && tries
                && !memcmp(prev, bits, w->w * w->h * sizeof(DWORD)))
            break;
        memcpy(prev, bits, w->w * w->h * sizeof(DWORD));
        pump(30);
    }
    ok(tries < 100, "the window did not show the %s frame in 3 s\n", marker ? "marker" : "scene");
    trace("the window shows its frame after %lu ms\n", GetTickCount() - start);
    memcpy(out, bits, w->w * w->h * sizeof(DWORD));
    DeleteDC(dc);
    DeleteObject(bitmap);
    ReleaseDC(NULL, screen);
}

/* A frame of one colour: the read must see exactly it, so it sees the presented frame, not an older one */
static void window_marker(struct window *w, DWORD *out, const char *what)
{
    D2D1_COLOR_F c = {0.04f, 0.78f, 0.12f, 1.0f};
    HRESULT hr;
    DWORD px;

    ID2D1HwndRenderTarget_BeginDraw(w->rt);
    ID2D1HwndRenderTarget_Clear(w->rt, &c);
    hr = ID2D1HwndRenderTarget_EndDraw(w->rt, NULL, NULL);
    ok(hr == S_OK, "%s: marker EndDraw failed, hr %#lx\n", what, hr);
    window_read(w, out, TRUE);
    px = out[(w->h / 2) * w->w + w->w / 2] & 0xffffff;
    ok(is_marker(px), "%s: the marker frame reads %06lx from the window, expected 0ac71f\n", what, px);
}

static void window_frame(struct window *w, const struct scene *scene, BOOL flush, DWORD *out)
{
    draw_frame((ID2D1RenderTarget *)w->rt, scene, flush);
    window_read(w, out, FALSE);
}

/* check_pair for the pictures of two windows. The screen shows a presented frame some time after Present returns,
 * and two reads in a row that are equal do not prove that the frame is final: a read that happened to fall in
 * between showed a frame without its last text line, or the frame before, and the screen had the right picture
 * a moment later (about 1 run in 200 of the whole test on a busy box). So a difference is read again, up to 3 s,
 * and only a difference that stays is a failure: two renderings that differ stay different. */
static void window_pair(struct window *a, struct window *b, const char *what, unsigned int frame, int w, int h,
        int min_drawn)
{
    DWORD start = GetTickCount();
    int first = compare(held, flushed, w * h), diff = first;

    while (diff && (LONG)(GetTickCount() - start) < 3000)
    {
        Sleep(100);
        window_read(a, held, FALSE);
        window_read(b, flushed, FALSE);
        diff = compare(held, flushed, w * h);
    }
    if (first)
        trace("%s, frame %u: the first read differed in %d pixels; %d after %lu ms\n", what, frame, first, diff,
                GetTickCount() - start);
    check_pair(what, frame, w, h, min_drawn);
}

static void test_window_scene(struct window *a, struct window *b, const struct scene *scene)
{
    unsigned int frame;
    char name[64];

    sprintf(name, "window %s", scene->name);
    for (frame = 1; frame <= 2; ++frame)
    {
        window_frame(a, scene, FALSE, held);
        window_frame(b, scene, TRUE, flushed);
        window_pair(a, b, name, frame, WIDTH, HEIGHT, scene->min_drawn);
        /* Another frame in between: the next read cannot see this one */
        window_marker(a, held, name);
        window_marker(b, flushed, name);
    }
}

static void window_resize(struct window *w, int cx, int cy)
{
    D2D1_SIZE_U size;
    HRESULT hr;

    w->w = cx;
    w->h = cy;
    SetWindowPos(w->hwnd, NULL, 0, 0, cx, cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump(100);
    size.width = cx; size.height = cy;
    hr = ID2D1HwndRenderTarget_Resize(w->rt, &size);
    ok(hr == S_OK, "Resize(%d, %d) failed, hr %#lx\n", cx, cy, hr);
}

/* Text, Resize, text (cached runs of the first size are used at the other size), Resize back, text */
static void test_window_resize(struct window *a, struct window *b)
{
    static const int sizes[][2] = {{WIDTH, HEIGHT}, {240, 160}, {WIDTH, HEIGHT}, {200, 150}};
    unsigned int i;
    char name[64];

    for (i = 0; i < ARRAY_SIZE(sizes); ++i)
    {
        if (i)
        {
            window_resize(a, sizes[i][0], sizes[i][1]);
            window_resize(b, sizes[i][0], sizes[i][1]);
        }
        window_frame(a, &scene_mixed_s, FALSE, held);
        window_frame(b, &scene_mixed_s, TRUE, flushed);
        sprintf(name, "window resize %dx%d", sizes[i][0], sizes[i][1]);
        window_pair(a, b, name, i + 1, sizes[i][0], sizes[i][1], 1500);
        /* The same size again, the runs are cached now */
        window_frame(a, &scene_mixed_s, FALSE, held);
        window_frame(b, &scene_mixed_s, TRUE, flushed);
        window_pair(a, b, name, i + 11, sizes[i][0], sizes[i][1], 1500);
    }
}

/* A new render target on the window after the first one was released with runs cached */
static void test_window_recreate(struct window *a, struct window *b)
{
    unsigned int frame;

    for (frame = 1; frame <= 2; ++frame)
    {
        window_frame(a, &scene_text_s, FALSE, held);
        window_frame(b, &scene_text_s, TRUE, flushed);
        window_pair(a, b, "window recreate", frame, WIDTH, HEIGHT, scene_text_s.min_drawn);
        ID2D1HwndRenderTarget_Release(a->rt);
        ID2D1HwndRenderTarget_Release(b->rt);
        a->rt = b->rt = NULL;
        ok(window_rt_create(a), "A second render target on the window failed\n");
        ok(window_rt_create(b), "A second render target on the window failed\n");
        if (!a->rt || !b->rt)
            return;
    }
}

static void test_windows(void)
{
    struct window a, b;

    if (!screen_readable())
    {
        skip("The screen is not accessible\n");
        return;
    }
    if (!window_create(&a, 10))
    {
        skip("Cannot create a window render target\n");
        window_destroy(&a);
        return;
    }
    if (!window_create(&b, 320))
    {
        skip("Cannot create a window render target\n");
        window_destroy(&a);
        window_destroy(&b);
        return;
    }

    /* The first frame: the read sees the presented frame (a cleared green window) */
    window_marker(&a, held, "window first frame");
    window_marker(&b, flushed, "window first frame");

    test_window_scene(&a, &b, &scene_text_s);
    test_window_scene(&a, &b, &scene_fills_s);
    test_window_scene(&a, &b, &scene_mixed_s);
    test_window_scene(&a, &b, &scene_evict_s);
    test_window_resize(&a, &b);
    window_resize(&a, WIDTH, HEIGHT);
    window_resize(&b, WIDTH, HEIGHT);
    test_window_recreate(&a, &b);

    window_destroy(&a);
    window_destroy(&b);
}

/* ---- (d) a multithreaded factory --------------------------------------------------------------------------- */

#define MT_FRAMES 200
#define MT_WIDTH 320
#define MT_HEIGHT 200

struct mt_data
{
    ID2D1Factory *factory;
    int id;
    BOOL flush;
    unsigned int hashes[MT_FRAMES];
    int frames_done, errors;
    HANDLE thread;
};

static void mt_scene(ID2D1RenderTarget *r, int id, int frame, BOOL flush, IDWriteTextFormat *fmt_small, IDWriteTextFormat *fmt_big)
{
    ID2D1SolidColorBrush *b[3];
    WCHAR s[64];
    int k;

    b[0] = solid(r, 0.1f, 0.1f, 0.1f, 1.0f);
    b[1] = solid(r, 0.8f, 0.2f, 0.1f, 1.0f);
    b[2] = solid(r, 0.1f, 0.3f, 0.8f, 0.6f);
    for (k = 0; k < 16; ++k)
    {
        wsprintfW(s, L"T%d F%03d run %d Agjy", id, frame, k);
        text(r, k % 5 == 4 ? fmt_big : fmt_small, s, (float)((frame * 7 + k * 13) % 40), (float)((k * 12 + frame) % 180),
                (ID2D1Brush *)b[(k + frame) % 3]);
        after_draw(r, flush);
    }
    ID2D1SolidColorBrush_Release(b[2]);
    ID2D1SolidColorBrush_Release(b[1]);
    ID2D1SolidColorBrush_Release(b[0]);
}

static unsigned int mt_hash(const DWORD *a)
{
    return hash(a, MT_WIDTH * MT_HEIGHT);
}

/* Draws MT_FRAMES frames of changing text on a DC render target of its own; no ok() here (not the test's thread) */
static DWORD WINAPI mt_thread(void *param)
{
    struct mt_data *d = param;
    D2D1_RENDER_TARGET_PROPERTIES desc;
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f};
    ID2D1DCRenderTarget *rt = NULL;
    IDWriteTextFormat *fmt_small = NULL, *fmt_big = NULL;
    BITMAPINFO bi;
    HBITMAP bitmap;
    HDC screen, dc;
    DWORD *bits = NULL;
    RECT rect;
    int frame;

    memset(&desc, 0, sizeof(desc));
    desc.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    desc.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
    if (FAILED(ID2D1Factory_CreateDCRenderTarget(d->factory, &desc, &rt)))
    {
        d->errors = -1;
        return 0;
    }
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = MT_WIDTH;
    bi.bmiHeader.biHeight = -MT_HEIGHT;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    screen = GetDC(NULL);
    bitmap = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    dc = CreateCompatibleDC(screen);
    ReleaseDC(NULL, screen);
    SelectObject(dc, bitmap);
    SetRect(&rect, 0, 0, MT_WIDTH, MT_HEIGHT);
    IDWriteFactory_CreateTextFormat(dwrite, L"Arial", NULL, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"en-us", &fmt_small);
    IDWriteFactory_CreateTextFormat(dwrite, L"Arial", NULL, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, 40.0f, L"en-us", &fmt_big);
    if (!dc || !bitmap || !fmt_small || !fmt_big || FAILED(ID2D1DCRenderTarget_BindDC(rt, dc, &rect)))
    {
        d->errors = -1;
        goto done;
    }
    IDWriteTextFormat_SetWordWrapping(fmt_small, DWRITE_WORD_WRAPPING_NO_WRAP);
    IDWriteTextFormat_SetWordWrapping(fmt_big, DWRITE_WORD_WRAPPING_NO_WRAP);

    for (frame = 0; frame < MT_FRAMES; ++frame)
    {
        ID2D1RenderTarget *r = (ID2D1RenderTarget *)rt;

        ID2D1RenderTarget_BeginDraw(r);
        ID2D1RenderTarget_Clear(r, &white);
        mt_scene(r, d->id, frame, d->flush, fmt_small, fmt_big);
        if (FAILED(ID2D1RenderTarget_EndDraw(r, NULL, NULL)))
            ++d->errors;
        GdiFlush();
        d->hashes[frame] = mt_hash(bits);
        d->frames_done = frame + 1;
    }
done:
    if (fmt_big) IDWriteTextFormat_Release(fmt_big);
    if (fmt_small) IDWriteTextFormat_Release(fmt_small);
    if (rt) ID2D1DCRenderTarget_Release(rt);
    if (dc) DeleteDC(dc);
    if (bitmap) DeleteObject(bitmap);
    return 0;
}

static struct mt_data mt_ref[2], mt_run[2];

static void test_multithreaded(void)
{
    HANDLE threads[2];
    DWORD wait;
    int t, f, bad;
    HRESULT hr;

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, &IID_ID2D1Factory, NULL, (void **)&mt_factory);
    ok(hr == S_OK, "D2D1CreateFactory(multi threaded) failed, hr %#lx\n", hr);
    if (FAILED(hr))
        return;

    /* The pictures to reach: the same frames drawn by one thread on the single threaded factory, a flush after
     * every draw */
    for (t = 0; t < 2; ++t)
    {
        mt_ref[t].factory = factory;
        mt_ref[t].id = t;
        mt_ref[t].flush = TRUE;
        mt_thread(&mt_ref[t]);
        if (mt_ref[t].errors)
        {
            skip("Cannot create a DC render target\n");
            ID2D1Factory_Release(mt_factory);
            mt_factory = NULL;
            return;
        }
    }

    for (t = 0; t < 2; ++t)
    {
        mt_run[t].factory = mt_factory;
        mt_run[t].id = t;
        mt_run[t].flush = FALSE;
        threads[t] = CreateThread(NULL, 0, mt_thread, &mt_run[t], 0, NULL);
        ok(threads[t] != NULL, "CreateThread failed, error %lu\n", GetLastError());
    }
    /* Watchdog: a deadlock in the factory lock would hang here */
    wait = WaitForMultipleObjects(2, threads, TRUE, 120000);
    if (wait != WAIT_OBJECT_0)
    {
        ok(0, "the drawing threads did not finish in 120 s (frames done %d and %d)\n", mt_run[0].frames_done,
                mt_run[1].frames_done);
        ExitProcess(1);
    }
    for (t = 0; t < 2; ++t)
    {
        CloseHandle(threads[t]);
        ok(mt_run[t].errors == 0, "thread %d: %d errors\n", t, mt_run[t].errors);
        ok(mt_run[t].frames_done == MT_FRAMES, "thread %d: %d frames drawn\n", t, mt_run[t].frames_done);
        for (f = 0, bad = 0; f < MT_FRAMES; ++f)
            if (mt_run[t].hashes[f] != mt_ref[t].hashes[f])
            {
                if (!bad)
                    ok(0, "thread %d, frame %d: hash %08x, the single threaded picture has %08x\n", t, f,
                            mt_run[t].hashes[f], mt_ref[t].hashes[f]);
                ++bad;
            }
        ok(bad == 0, "thread %d: %d of %d frames differ from the single threaded pictures\n", t, bad, MT_FRAMES);
        trace("multithreaded thread %d: frame 0 hash %08x, frame %d hash %08x\n", t, mt_run[t].hashes[0],
                MT_FRAMES - 1, mt_run[t].hashes[MT_FRAMES - 1]);
    }
    ID2D1Factory_Release(mt_factory);
    mt_factory = NULL;
}

/* ---- (e) DXGI surface render targets and device contexts on an application bitmap ------------------------- */

struct surface
{
    ID3D11Texture2D *texture, *staging;
    IDXGISurface *dxgi;
};

static BOOL surface_create(ID3D11Device *device, struct surface *s)
{
    D3D11_TEXTURE2D_DESC desc;
    HRESULT hr;

    memset(s, 0, sizeof(*s));
    memset(&desc, 0, sizeof(desc));
    desc.Width = WIDTH;
    desc.Height = HEIGHT;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(hr = ID3D11Device_CreateTexture2D(device, &desc, NULL, &s->texture)))
    {
        trace("CreateTexture2D failed, hr %#lx\n", hr);
        return FALSE;
    }
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(hr = ID3D11Device_CreateTexture2D(device, &desc, NULL, &s->staging)))
    {
        trace("CreateTexture2D (staging) failed, hr %#lx\n", hr);
        return FALSE;
    }
    return SUCCEEDED(ID3D11Texture2D_QueryInterface(s->texture, &iid_dxgi_surface, (void **)&s->dxgi));
}

static void surface_destroy(struct surface *s)
{
    if (s->dxgi) IDXGISurface_Release(s->dxgi);
    if (s->staging) ID3D11Texture2D_Release(s->staging);
    if (s->texture) ID3D11Texture2D_Release(s->texture);
    memset(s, 0, sizeof(*s));
}

static void surface_read(ID3D11DeviceContext *context, struct surface *s, DWORD *out)
{
    D3D11_MAPPED_SUBRESOURCE mapped;
    HRESULT hr;
    int y;

    ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)s->staging, (ID3D11Resource *)s->texture);
    hr = ID3D11DeviceContext_Map(context, (ID3D11Resource *)s->staging, 0, D3D11_MAP_READ, 0, &mapped);
    ok(hr == S_OK, "Map failed, hr %#lx\n", hr);
    if (FAILED(hr))
    {
        memset(out, 0, PIXELS * sizeof(DWORD));
        return;
    }
    for (y = 0; y < HEIGHT; ++y)
        memcpy(out + y * WIDTH, (BYTE *)mapped.pData + y * mapped.RowPitch, WIDTH * sizeof(DWORD));
    ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)s->staging, 0);
}

static ID2D1RenderTarget *dxgi_target_create(ID3D11Device *device, struct surface *s)
{
    D2D1_RENDER_TARGET_PROPERTIES desc;
    ID2D1RenderTarget *rt = NULL;
    HRESULT hr;

    memset(&desc, 0, sizeof(desc));
    desc.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    desc.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    desc.dpiX = 96.0f;
    desc.dpiY = 96.0f;
    hr = ID2D1Factory_CreateDxgiSurfaceRenderTarget(factory, s->dxgi, &desc, &rt);
    if (FAILED(hr))
        trace("CreateDxgiSurfaceRenderTarget failed, hr %#lx\n", hr);
    return rt;
}

static ID2D1DeviceContext *context_create(ID3D11Device *device, struct surface *s, ID2D1Device **d2d_device)
{
    D2D1_BITMAP_PROPERTIES1 props;
    ID2D1DeviceContext *context = NULL;
    ID2D1Factory1 *factory1 = NULL;
    IDXGIDevice *dxgi_device = NULL;
    ID2D1Bitmap1 *bitmap = NULL;
    HRESULT hr;

    *d2d_device = NULL;
    if (FAILED(ID2D1Factory_QueryInterface(factory, &iid_d2d1_factory1, (void **)&factory1)))
        return NULL;
    if (FAILED(ID3D11Device_QueryInterface(device, &iid_dxgi_device, (void **)&dxgi_device)))
        goto done;
    if (FAILED(hr = ID2D1Factory1_CreateDevice(factory1, dxgi_device, d2d_device)))
    {
        trace("CreateDevice failed, hr %#lx\n", hr);
        goto done;
    }
    if (FAILED(hr = ID2D1Device_CreateDeviceContext(*d2d_device, D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context)))
    {
        trace("CreateDeviceContext failed, hr %#lx\n", hr);
        goto done;
    }
    memset(&props, 0, sizeof(props));
    props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    props.dpiX = 96.0f;
    props.dpiY = 96.0f;
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
    hr = ID2D1DeviceContext_CreateBitmapFromDxgiSurface(context, s->dxgi, &props, &bitmap);
    ok(hr == S_OK, "CreateBitmapFromDxgiSurface failed, hr %#lx\n", hr);
    if (FAILED(hr))
    {
        ID2D1DeviceContext_Release(context);
        context = NULL;
        goto done;
    }
    ID2D1DeviceContext_SetTarget(context, (ID2D1Image *)bitmap);
    ID2D1Bitmap1_Release(bitmap);
done:
    if (dxgi_device) IDXGIDevice_Release(dxgi_device);
    ID2D1Factory1_Release(factory1);
    return context;
}

static void test_surface_scene(ID3D11DeviceContext *d3d_context, const char *label, ID2D1RenderTarget *ra,
        struct surface *sa, ID2D1RenderTarget *rb, struct surface *sb, const struct scene *scene)
{
    unsigned int frame;
    char name[64];

    sprintf(name, "%s %s", label, scene->name);
    for (frame = 1; frame <= 2; ++frame)
    {
        draw_frame(ra, scene, FALSE);
        surface_read(d3d_context, sa, held);
        draw_frame(rb, scene, TRUE);
        surface_read(d3d_context, sb, flushed);
        check_pair(name, frame, WIDTH, HEIGHT, scene->min_drawn);
    }
}

static void test_dxgi(void)
{
    static const struct scene *const scenes[] = {&scene_text_s, &scene_fills_s, &scene_mixed_s, &scene_linear_s,
            &scene_bitmap_s, &scene_evict_s};
    ID3D11DeviceContext *d3d_context = NULL;
    ID3D11Device *device = NULL;
    struct surface sa = {0}, sb = {0};
    ID2D1RenderTarget *ra, *rb;
    ID2D1DeviceContext *ca, *cb;
    ID2D1Device *da, *db;
    unsigned int i;
    HRESULT hr;

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
            D3D11_SDK_VERSION, &device, NULL, &d3d_context);
    if (FAILED(hr))
    {
        skip("Cannot create a Direct3D 11 device, hr %#lx\n", hr);
        return;
    }

    for (i = 0; i < ARRAY_SIZE(scenes); ++i)
    {
        if (!surface_create(device, &sa) || !surface_create(device, &sb))
        {
            skip("Cannot create a surface\n");
            surface_destroy(&sa);
            surface_destroy(&sb);
            break;
        }
        ra = dxgi_target_create(device, &sa);
        rb = dxgi_target_create(device, &sb);
        if (!ra || !rb)
        {
            skip("Cannot create a DXGI surface render target\n");
            if (ra) ID2D1RenderTarget_Release(ra);
            if (rb) ID2D1RenderTarget_Release(rb);
            surface_destroy(&sa);
            surface_destroy(&sb);
            break;
        }
        test_surface_scene(d3d_context, "dxgi surface target", ra, &sa, rb, &sb, scenes[i]);
        ID2D1RenderTarget_Release(ra);
        ID2D1RenderTarget_Release(rb);
        surface_destroy(&sa);
        surface_destroy(&sb);
    }

    for (i = 0; i < ARRAY_SIZE(scenes); ++i)
    {
        if (!surface_create(device, &sa) || !surface_create(device, &sb))
        {
            skip("Cannot create a surface\n");
            surface_destroy(&sa);
            surface_destroy(&sb);
            break;
        }
        ca = context_create(device, &sa, &da);
        cb = context_create(device, &sb, &db);
        if (!ca || !cb)
        {
            skip("Cannot create a device context\n");
            if (ca) ID2D1DeviceContext_Release(ca);
            if (cb) ID2D1DeviceContext_Release(cb);
            if (da) ID2D1Device_Release(da);
            if (db) ID2D1Device_Release(db);
            surface_destroy(&sa);
            surface_destroy(&sb);
            break;
        }
        test_surface_scene(d3d_context, "device context bitmap", (ID2D1RenderTarget *)ca, &sa,
                (ID2D1RenderTarget *)cb, &sb, scenes[i]);
        ID2D1DeviceContext_SetTarget(ca, NULL);
        ID2D1DeviceContext_SetTarget(cb, NULL);
        ID2D1DeviceContext_Release(ca);
        ID2D1DeviceContext_Release(cb);
        ID2D1Device_Release(da);
        ID2D1Device_Release(db);
        surface_destroy(&sa);
        surface_destroy(&sb);
    }

    ID3D11DeviceContext_Release(d3d_context);
    ID3D11Device_Release(device);
}

/* ---- (f) render targets released in the middle of a frame; many render targets ----------------------------- */

static ULONG_PTR private_commit(void)
{
    typedef BOOL (WINAPI *get_info)(HANDLE, PROCESS_MEMORY_COUNTERS *, DWORD);
    PROCESS_MEMORY_COUNTERS_EX counters;
    get_info func;

    func = (get_info)GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetProcessMemoryInfo");
    if (!func)
        return 0;
    memset(&counters, 0, sizeof(counters));
    counters.cb = sizeof(counters);
    if (!func(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&counters, sizeof(counters)))
        return 0;
    return counters.PrivateUsage;
}

struct usage
{
    ULONG_PTR commit;
    DWORD handles, gdi, user;
};

static void usage_get(struct usage *u)
{
    u->commit = private_commit();
    u->handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &u->handles);
    u->gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    u->user = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
}

/* A frame is started and the render target released: text is held back and nothing ends the frame */
static void test_released_without_enddraw(void)
{
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f};
    struct target a = {0}, b = {0};
    unsigned int i;

    for (i = 0; i < 3; ++i)
    {
        if (!target_create(factory, &a, 96.0f))
        {
            skip("Cannot create a DC render target\n");
            target_destroy(&a);
            return;
        }
        ID2D1DCRenderTarget_BeginDraw(a.rt);
        ID2D1DCRenderTarget_Clear(a.rt, &white);
        if (i == 1)
            scene_mixed((ID2D1RenderTarget *)a.rt, FALSE);
        else
            scene_text((ID2D1RenderTarget *)a.rt, FALSE);
        target_destroy(&a);

        /* A render target made after it draws the same as one made before any was released */
        if (!target_create(factory, &a, 96.0f) || !target_create(factory, &b, 96.0f))
        {
            ok(0, "Cannot create a DC render target after one was released in a frame\n");
            target_destroy(&a);
            target_destroy(&b);
            return;
        }
        draw_frame((ID2D1RenderTarget *)a.rt, &scene_mixed_s, FALSE);
        GdiFlush();
        memcpy(held, a.bits, sizeof(held));
        draw_frame((ID2D1RenderTarget *)b.rt, &scene_mixed_s, TRUE);
        GdiFlush();
        memcpy(flushed, b.bits, sizeof(flushed));
        check_pair("after a released frame", i + 1, WIDTH, HEIGHT, scene_mixed_s.min_drawn);
        target_destroy(&a);
        target_destroy(&b);
    }
}

#define MANY_TARGETS 50

static void test_many_targets(void)
{
    struct usage start, mid, end;
    struct target t;
    int i;

    for (i = 0; i < MANY_TARGETS; ++i)
    {
        if (i == 10)
            usage_get(&mid);
        if (!target_create(factory, &t, 96.0f))
        {
            if (!i)
                skip("Cannot create a DC render target\n");
            else
                ok(0, "render target %d: cannot create\n", i);
            target_destroy(&t);
            return;
        }
        if (i == 0)
            usage_get(&start);
        if (i % 2)
        {
            /* Released in the middle of the frame: runs are held back */
            ID2D1DCRenderTarget_BeginDraw(t.rt);
            scene_text((ID2D1RenderTarget *)t.rt, FALSE);
        }
        else
        {
            draw_frame((ID2D1RenderTarget *)t.rt, &scene_text_s, FALSE);
            GdiFlush();
            ok(count_not_white(t.bits, PIXELS) >= scene_text_s.min_drawn, "render target %d: nothing drawn\n", i);
        }
        target_destroy(&t);
    }
    usage_get(&end);
    trace("private commit KB: start %lu, after 10 %lu, after %d %lu; handles %lu %lu %lu; GDI %lu %lu %lu; USER %lu %lu %lu\n",
            (unsigned long)(start.commit / 1024), (unsigned long)(mid.commit / 1024), MANY_TARGETS,
            (unsigned long)(end.commit / 1024), start.handles, mid.handles, end.handles, start.gdi, mid.gdi,
            end.gdi, start.user, mid.user, end.user);
    /* 40 render targets after the first ten: a leaked glyph atlas alone is 2 MB each */
    ok(end.handles <= mid.handles + 2, "handles grew from %lu to %lu over %d render targets\n", mid.handles,
            end.handles, MANY_TARGETS - 10);
    ok(end.gdi <= mid.gdi, "GDI objects grew from %lu to %lu\n", mid.gdi, end.gdi);
    ok(end.user <= mid.user, "USER objects grew from %lu to %lu\n", mid.user, end.user);
    if (mid.commit)
        ok(end.commit < mid.commit + 40 * 1024 * 1024, "private commit grew from %lu KB to %lu KB over %d render targets\n",
                (unsigned long)(mid.commit / 1024), (unsigned long)(end.commit / 1024), MANY_TARGETS - 10);
}

/* ---- ---------------------------------------------------------------------------------------------------- */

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

START_TEST(d2d1_textpaths)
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
        big_format = create_format(40.0f);
        evict_format = create_format(56.0f);
        if (small_format && big_format && evict_format)
        {
            test_windows();
            test_brushes();
            test_dpi();
            test_multithreaded();
            test_dxgi();
            test_released_without_enddraw();
            test_many_targets();
        }
        if (small_format) IDWriteTextFormat_Release(small_format);
        if (big_format) IDWriteTextFormat_Release(big_format);
        if (evict_format) IDWriteTextFormat_Release(evict_format);
        IDWriteFactory_Release(dwrite);
    }
    ID2D1Factory_Release(factory);
}
