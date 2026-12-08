/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Direct2D fills with a solid brush whose colour and opacity change at every draw: overlapping
 *              translucent fills held back together give the pixels of single draws, in the order drawn,
 *              with text and bitmaps drawn in between
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include "wine/test.h"

#define SIZE 160
#define NUM_SHAPES 600

/* IID_IDWriteFactory (dwrite.h); the GUID libraries this test links do not carry it */
static const GUID iid_dwrite_factory = {0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};

static ID2D1Factory *factory;
static IDWriteTextFormat *text_format;

/* mode 0: the fills follow each other; mode 1: a clip push and pop around each, which ends any held back draw.
 * scene 0: fills only, 1: text and a bitmap drawn now and then, 2: the scene of 1 with an aliased target. */
static BOOL render(int mode, int scene, DWORD *out)
{
    static const WCHAR text[] = L"Order 42";
    D2D1_RENDER_TARGET_PROPERTIES desc;
    D2D1_RECT_F full = {0.0f, 0.0f, SIZE, SIZE};
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f}, colour;
    D2D1_SIZE_U bitmap_size = {8, 8};
    D2D1_BITMAP_PROPERTIES bitmap_desc;
    ID2D1SolidColorBrush *brush;
    ID2D1PathGeometry *path;
    ID2D1GeometrySink *sink;
    ID2D1Bitmap *bitmap = NULL;
    ID2D1DCRenderTarget *rt;
    ID2D1RenderTarget *r;
    D2D1_BEZIER_SEGMENT bz;
    D2D1_ELLIPSE ellipse;
    D2D1_ROUNDED_RECT rr;
    D2D1_MATRIX_3X2_F m;
    DWORD pixels[64];
    HBITMAP dib;
    BITMAPINFO bi;
    HDC screen, dc;
    D2D1_POINT_2F p;
    DWORD *bits;
    RECT rect;
    HRESULT hr;
    int i;

    memset(&desc, 0, sizeof(desc));
    desc.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    desc.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
    hr = ID2D1Factory_CreateDCRenderTarget(factory, &desc, &rt);
    if (FAILED(hr))
    {
        skip("Cannot create a DC render target, hr %#lx\n", hr);
        return FALSE;
    }
    r = (ID2D1RenderTarget *)rt;

    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = SIZE;
    bi.bmiHeader.biHeight = -SIZE;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    screen = GetDC(NULL);
    dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    dc = CreateCompatibleDC(screen);
    ReleaseDC(NULL, screen);
    if (!dib || !dc)
    {
        skip("Cannot create the DIB\n");
        if (dc) DeleteDC(dc);
        if (dib) DeleteObject(dib);
        ID2D1DCRenderTarget_Release(rt);
        return FALSE;
    }
    SelectObject(dc, dib);
    SetRect(&rect, 0, 0, SIZE, SIZE);
    hr = ID2D1DCRenderTarget_BindDC(rt, dc, &rect);
    ok(hr == S_OK, "BindDC failed, hr %#lx\n", hr);
    if (scene == 2)
        ID2D1RenderTarget_SetAntialiasMode(r, D2D1_ANTIALIAS_MODE_ALIASED);

    hr = ID2D1Factory_CreatePathGeometry(factory, &path);
    ok(hr == S_OK, "CreatePathGeometry failed, hr %#lx\n", hr);
    hr = ID2D1PathGeometry_Open(path, &sink);
    ok(hr == S_OK, "Open failed, hr %#lx\n", hr);
    p.x = 0.0f; p.y = 20.0f;
    ID2D1GeometrySink_BeginFigure(sink, p, D2D1_FIGURE_BEGIN_FILLED);
    bz.point1.x = 10.0f; bz.point1.y = -10.0f; bz.point2.x = 30.0f; bz.point2.y = 30.0f;
    bz.point3.x = 40.0f; bz.point3.y = 0.0f;
    ID2D1GeometrySink_AddBezier(sink, &bz);
    p.x = 40.0f; p.y = 30.0f;
    ID2D1GeometrySink_AddLine(sink, p);
    ID2D1GeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);
    hr = ID2D1GeometrySink_Close(sink);
    ok(hr == S_OK, "Close failed, hr %#lx\n", hr);
    ID2D1GeometrySink_Release(sink);

    for (i = 0; i < 64; ++i)
        pixels[i] = (i % 3) ? 0x80602000 : 0xff10c0f0;
    bitmap_desc.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    bitmap_desc.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    bitmap_desc.dpiX = bitmap_desc.dpiY = 96.0f;
    hr = ID2D1RenderTarget_CreateBitmap(r, bitmap_size, pixels, 32, &bitmap_desc, &bitmap);
    ok(hr == S_OK, "CreateBitmap failed, hr %#lx\n", hr);

    ID2D1RenderTarget_BeginDraw(r);
    ID2D1RenderTarget_Clear(r, &white);
    colour.r = 0.1f; colour.g = 0.5f; colour.b = 0.9f; colour.a = 0.5f;
    hr = ID2D1RenderTarget_CreateSolidColorBrush(r, &colour, NULL, &brush);
    ok(hr == S_OK, "CreateSolidColorBrush failed, hr %#lx\n", hr);

    for (i = 0; i < NUM_SHAPES; ++i)
    {
        /* The eight fills of a group share a centre, so that each covers much of the ones before it. */
        float x = (float)(((i / 8) * 37) % 120) + 15.0f + (i % 8), y = (float)(((i / 8) * 23) % 110) + 20.0f - (i % 8);

        /* A colour and an opacity of their own for every fill, mostly translucent, sometimes opaque. */
        colour.r = (i % 11) / 10.0f; colour.g = (i % 7) / 6.0f; colour.b = 1.0f - (i % 13) / 12.0f;
        colour.a = (i % 5 == 0) ? 1.0f : 0.2f + (i % 4) * 0.2f;
        ID2D1SolidColorBrush_SetColor(brush, &colour);
        ID2D1SolidColorBrush_SetOpacity(brush, (i % 3 == 0) ? 0.7f : 1.0f);

        if (mode)
            ID2D1RenderTarget_PushAxisAlignedClip(r, &full, D2D1_ANTIALIAS_MODE_ALIASED);

        ellipse.point.x = x; ellipse.point.y = y;
        ellipse.radiusX = 6.0f + (i * 3) % 17; ellipse.radiusY = 5.0f + (i * 5) % 13;
        rr.rect.left = x - 12.0f; rr.rect.top = y - 9.0f; rr.rect.right = x + 10.0f + (i % 5); rr.rect.bottom = y + 11.0f;
        rr.radiusX = 3.0f + (i % 4); rr.radiusY = 2.0f + (i % 3);

        /* Seven fills without a change of transform, then a path with a transform of its own. */
        switch (i % 8)
        {
            case 0:
            case 4:
                ID2D1RenderTarget_FillRectangle(r, &rr.rect, (ID2D1Brush *)brush);
                break;
            case 1:
            case 5:
                ID2D1RenderTarget_FillEllipse(r, &ellipse, (ID2D1Brush *)brush);
                break;
            case 2:
            case 3:
            case 6:
                ID2D1RenderTarget_FillRoundedRectangle(r, &rr, (ID2D1Brush *)brush);
                break;
            default:
                ID2D1RenderTarget_GetTransform(r, &m);
                {
                    D2D1_MATRIX_3X2_F t = m;

                    t._31 += x - 20.0f; t._32 += y - 15.0f;
                    ID2D1RenderTarget_SetTransform(r, &t);
                    ID2D1RenderTarget_FillGeometry(r, (ID2D1Geometry *)path, (ID2D1Brush *)brush, NULL);
                    ID2D1RenderTarget_SetTransform(r, &m);
                }
                break;
        }

        if (mode)
            ID2D1RenderTarget_PopAxisAlignedClip(r);

        if (scene && i % 60 == 59)
        {
            D2D1_RECT_F text_rect = {x - 15.0f, y - 10.0f, x + 120.0f, y + 30.0f};
            D2D1_RECT_F bitmap_rect = {x, y, x + 24.0f, y + 24.0f};

            if (text_format)
                ID2D1RenderTarget_DrawText(r, text, ARRAY_SIZE(text) - 1, text_format, &text_rect,
                        (ID2D1Brush *)brush, D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
            if (bitmap)
                ID2D1RenderTarget_DrawBitmap(r, bitmap, &bitmap_rect, 0.8f,
                        D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, NULL);
        }
    }
    ID2D1SolidColorBrush_Release(brush);
    hr = ID2D1RenderTarget_EndDraw(r, NULL, NULL);
    ok(hr == S_OK, "EndDraw failed, hr %#lx\n", hr);
    GdiFlush();
    memcpy(out, bits, SIZE * SIZE * 4);

    if (bitmap)
        ID2D1Bitmap_Release(bitmap);
    ID2D1PathGeometry_Release(path);
    DeleteDC(dc);
    DeleteObject(dib);
    ID2D1DCRenderTarget_Release(rt);
    return TRUE;
}

static void test_colour_fill(int scene)
{
    static DWORD held[SIZE * SIZE], single[SIZE * SIZE];
    unsigned int i, diff = 0, painted = 0, maxdelta = 0, hash = 2166136261u;

    if (!render(0, scene, held) || !render(1, scene, single))
        return;

    for (i = 0; i < SIZE * SIZE; ++i)
    {
        unsigned int c;

        if ((held[i] & 0xffffff) != (single[i] & 0xffffff))
            diff++;
        for (c = 0; c < 24; c += 8)
        {
            int d = (int)((held[i] >> c) & 0xff) - (int)((single[i] >> c) & 0xff);
            if ((unsigned int)abs(d) > maxdelta)
                maxdelta = abs(d);
        }
        if ((held[i] & 0xffffff) != 0xffffff)
            painted++;
        hash = (hash ^ (held[i] & 0xffffff)) * 16777619u;
    }
    /* the hash lets two builds be compared */
    trace("scene %d: %u painted, %u differ from single draws (max channel delta %u), hash %08x\n",
            scene, painted, diff, maxdelta, hash);
    ok(painted > 5000, "scene %d: only %u pixels were painted\n", scene, painted);
    ok(diff == 0, "scene %d: %u of %u pixels differ between held back and single fills (max channel delta %u)\n",
            scene, diff, SIZE * SIZE, maxdelta);
}

START_TEST(d2d1_colourfill)
{
    IDWriteFactory *dwrite_factory;
    HRESULT hr;

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory);
    ok(hr == S_OK, "D2D1CreateFactory failed, hr %#lx\n", hr);
    if (FAILED(hr))
        return;
    if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &iid_dwrite_factory, (IUnknown **)&dwrite_factory)))
    {
        if (FAILED(hr = IDWriteFactory_CreateTextFormat(dwrite_factory, L"Tahoma", NULL, DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 16.0f, L"", &text_format)))
            text_format = NULL;
        IDWriteFactory_Release(dwrite_factory);
    }

    test_colour_fill(0);
    test_colour_fill(1);
    test_colour_fill(2);

    if (text_format)
        IDWriteTextFormat_Release(text_format);
    ID2D1Factory_Release(factory);
}
