/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     ID2D1RenderTarget::Flush succeeds and draws what was batched
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <d2d1.h>

START_TEST(d2d1_flush)
{
    static const D2D1_RENDER_TARGET_PROPERTIES properties =
    {
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        { DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE },
        0.0f, 0.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT
    };
    static const D2D1_COLOR_F red = { 1.0f, 0.0f, 0.0f, 1.0f };
    BITMAPINFO info = { { sizeof(BITMAPINFOHEADER), 16, -16, 1, 32, BI_RGB } };
    RECT rect = { 0, 0, 16, 16 };
    ID2D1DCRenderTarget *target;
    ID2D1Factory *factory;
    D2D1_TAG tag1, tag2;
    HBITMAP bitmap;
    DWORD *bits;
    HDC dc;
    HRESULT hr;

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory);
    ok(hr == S_OK, "got %#lx\n", hr);
    if (FAILED(hr))
        return;

    hr = ID2D1Factory_CreateDCRenderTarget(factory, &properties, &target);
    if (FAILED(hr))
    {
        skip("no DC render target, %#lx\n", hr);
        ID2D1Factory_Release(factory);
        return;
    }

    dc = CreateCompatibleDC(NULL);
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    SelectObject(dc, bitmap);

    hr = ID2D1DCRenderTarget_BindDC(target, dc, &rect);
    ok(hr == S_OK, "got %#lx\n", hr);

    ID2D1DCRenderTarget_BeginDraw(target);
    ID2D1DCRenderTarget_Clear(target, &red);
    tag1 = tag2 = 0xdead;
    hr = ID2D1DCRenderTarget_Flush(target, &tag1, &tag2);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(!tag1 && !tag2, "got tags %I64u, %I64u\n", tag1, tag2);
    GdiFlush();
    ok((bits[0] & 0xffffff) == 0xff0000, "got %#lx\n", bits[0]);

    hr = ID2D1DCRenderTarget_Flush(target, NULL, NULL);
    ok(hr == S_OK, "got %#lx\n", hr);
    hr = ID2D1DCRenderTarget_EndDraw(target, NULL, NULL);
    ok(hr == S_OK, "got %#lx\n", hr);

    ID2D1DCRenderTarget_Release(target);
    ID2D1Factory_Release(factory);
    DeleteDC(dc);
    DeleteObject(bitmap);
}
