/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Direct2D fills with an opaque and a translucent solid colour, on one brush whose colour and opacity
 *              change between the fills, give the pixels of single draws (opaque fills drawn without blending
 *              must not change a translucent fill that is held back with them)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <windows.h>
#include <d2d1.h>

#include "wine/test.h"

#define SIZE 128

static ID2D1Factory *factory;

/* single: a clip push and pop after each fill, which ends any held back draw */
static BOOL render(int scene, BOOL single, D2D1_ALPHA_MODE alpha_mode, DWORD *out)
{
    static const D2D1_COLOR_F colours[] =
    {
        {0.9f, 0.1f, 0.1f, 1.0f}, {0.1f, 0.8f, 0.2f, 0.5f}, {0.1f, 0.2f, 0.9f, 1.0f}, {0.8f, 0.8f, 0.1f, 0.25f},
    };
    static const float opacities[] = {1.0f, 1.0f, 0.5f, 1.0f};
    D2D1_RENDER_TARGET_PROPERTIES desc;
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f};
    D2D1_RECT_F full = {0.0f, 0.0f, SIZE, SIZE}, r;
    ID2D1SolidColorBrush *brush;
    ID2D1DCRenderTarget *rt;
    ID2D1RenderTarget *t;
    BITMAPINFO bi;
    HBITMAP bitmap;
    DWORD *bits;
    HDC screen, dc;
    RECT rect;
    HRESULT hr;
    int i, k;

    memset(&desc, 0, sizeof(desc));
    desc.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    desc.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.pixelFormat.alphaMode = alpha_mode;
    if (FAILED(hr = ID2D1Factory_CreateDCRenderTarget(factory, &desc, &rt)))
    {
        skip("Cannot create a DC render target, hr %#lx\n", hr);
        return FALSE;
    }
    t = (ID2D1RenderTarget *)rt;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = SIZE;
    bi.bmiHeader.biHeight = -SIZE;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    screen = GetDC(NULL);
    bitmap = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    dc = CreateCompatibleDC(screen);
    ReleaseDC(NULL, screen);
    SelectObject(dc, bitmap);
    SetRect(&rect, 0, 0, SIZE, SIZE);
    ID2D1DCRenderTarget_BindDC(rt, dc, &rect);

    ID2D1RenderTarget_CreateSolidColorBrush(t, &colours[0], NULL, &brush);
    ID2D1RenderTarget_BeginDraw(t);
    ID2D1RenderTarget_Clear(t, &white);
    for (i = 0; i < 64; ++i)
    {
        /* scene 0: colour and opacity change on every fill; scene 1: runs of 8 fills of one colour */
        k = scene ? (i / 8) % 4 : i % 4;
        ID2D1SolidColorBrush_SetColor(brush, &colours[k]);
        ID2D1SolidColorBrush_SetOpacity(brush, opacities[k]);
        r.left = (float)((i * 13) % 96);
        r.top = (float)((i * 29) % 96);
        r.right = r.left + 32.0f;
        r.bottom = r.top + 24.0f;
        ID2D1RenderTarget_FillRectangle(t, &r, (ID2D1Brush *)brush);
        if (single)
        {
            ID2D1RenderTarget_PushAxisAlignedClip(t, &full, D2D1_ANTIALIAS_MODE_ALIASED);
            ID2D1RenderTarget_PopAxisAlignedClip(t);
        }
    }
    hr = ID2D1RenderTarget_EndDraw(t, NULL, NULL);
    ok(hr == S_OK, "EndDraw failed, hr %#lx\n", hr);
    GdiFlush();
    memcpy(out, bits, SIZE * SIZE * 4);

    ID2D1SolidColorBrush_Release(brush);
    ID2D1DCRenderTarget_Release(rt);
    DeleteDC(dc);
    DeleteObject(bitmap);
    return TRUE;
}

static DWORD held[SIZE * SIZE], single[SIZE * SIZE];

START_TEST(d2d1_opaquefill)
{
    static const D2D1_ALPHA_MODE modes[] = {D2D1_ALPHA_MODE_IGNORE, D2D1_ALPHA_MODE_PREMULTIPLIED};
    int scene, m, i, diff, translucent;
    HRESULT hr;

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory);
    ok(hr == S_OK, "D2D1CreateFactory failed, hr %#lx\n", hr);
    if (FAILED(hr))
        return;

    for (m = 0; m < ARRAY_SIZE(modes); ++m)
    {
        for (scene = 0; scene < 2; ++scene)
        {
            if (!render(scene, FALSE, modes[m], held) || !render(scene, TRUE, modes[m], single))
                continue;
            for (i = diff = 0; i < SIZE * SIZE; ++i)
                if ((held[i] & 0xffffff) != (single[i] & 0xffffff)) ++diff;
            ok(diff == 0, "mode %d, scene %d: %d pixels differ between held back and single fills\n", m, scene, diff);
            /* The translucent fills must have blended: some pixels are neither white nor one of the opaque colours */
            for (i = translucent = 0; i < SIZE * SIZE; ++i)
            {
                DWORD c = held[i] & 0xffffff;
                if (c != 0xffffff && c != 0xe61a1a && c != 0x1a33e6) ++translucent;
            }
            ok(translucent > 100, "mode %d, scene %d: only %d blended pixels\n", m, scene, translucent);
        }
    }
    ID2D1Factory_Release(factory);
}
