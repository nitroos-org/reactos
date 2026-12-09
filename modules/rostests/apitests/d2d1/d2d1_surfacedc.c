/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The DC of a GDI compatible surface: what GDI draws into it reaches the texture, a DC that was
 *              only read leaves the texture as it was, and a DC render target keeps its picture from frame to frame
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <d2d1.h>

#include "wine/test.h"

#define SIZE 64

/* Colours as 0xRRGGBB: GDI leaves the alpha of what it draws at 0. */
#define RED 0xff0000
#define BLUE 0x0000ff
#define GREEN 0x00ff00

struct surface
{
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    ID3D11Texture2D *texture, *staging;
    ID3D11RenderTargetView *view;
    IDXGISurface1 *dxgi;
};

static BOOL create_surface(struct surface *s)
{
    D3D11_TEXTURE2D_DESC desc;
    HRESULT hr;

    memset(s, 0, sizeof(*s));
    if (FAILED(hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            NULL, 0, D3D11_SDK_VERSION, &s->device, NULL, &s->context)))
    {
        skip("Cannot create a Direct3D 11 device, hr %#lx\n", hr);
        return FALSE;
    }
    memset(&desc, 0, sizeof(desc));
    desc.Width = desc.Height = SIZE;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
    hr = ID3D11Device_CreateTexture2D(s->device, &desc, NULL, &s->texture);
    ok(hr == S_OK, "CreateTexture2D failed, hr %#lx\n", hr);
    if (FAILED(hr))
        return FALSE;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    hr = ID3D11Device_CreateTexture2D(s->device, &desc, NULL, &s->staging);
    ok(hr == S_OK, "CreateTexture2D failed, hr %#lx\n", hr);
    if (FAILED(hr))
        return FALSE;
    hr = ID3D11Device_CreateRenderTargetView(s->device, (ID3D11Resource *)s->texture, NULL, &s->view);
    ok(hr == S_OK, "CreateRenderTargetView failed, hr %#lx\n", hr);
    if (FAILED(hr))
        return FALSE;
    hr = ID3D11Texture2D_QueryInterface(s->texture, &IID_IDXGISurface1, (void **)&s->dxgi);
    ok(hr == S_OK, "QueryInterface failed, hr %#lx\n", hr);
    return SUCCEEDED(hr);
}

static void destroy_surface(struct surface *s)
{
    if (s->dxgi)
        IDXGISurface1_Release(s->dxgi);
    if (s->view)
        ID3D11RenderTargetView_Release(s->view);
    if (s->staging)
        ID3D11Texture2D_Release(s->staging);
    if (s->texture)
        ID3D11Texture2D_Release(s->texture);
    if (s->context)
        ID3D11DeviceContext_Release(s->context);
    if (s->device)
        ID3D11Device_Release(s->device);
}

static void clear(struct surface *s, float r, float g, float b)
{
    const float colour[4] = {r, g, b, 1.0f};

    ID3D11DeviceContext_ClearRenderTargetView(s->context, s->view, colour);
}

/* The colour at x, y as Direct3D reads the texture (a copy into a staging texture). */
static DWORD texture_pixel(struct surface *s, unsigned int x, unsigned int y)
{
    D3D11_MAPPED_SUBRESOURCE map;
    DWORD pixel;

    ID3D11DeviceContext_CopyResource(s->context, (ID3D11Resource *)s->staging, (ID3D11Resource *)s->texture);
    if (FAILED(ID3D11DeviceContext_Map(s->context, (ID3D11Resource *)s->staging, 0, D3D11_MAP_READ, 0, &map)))
        return 0;
    pixel = ((const DWORD *)((const BYTE *)map.pData + y * map.RowPitch))[x];
    ID3D11DeviceContext_Unmap(s->context, (ID3D11Resource *)s->staging, 0);
    return pixel & 0xffffff;
}

/* GDI fills the left half blue. */
static BOOL gdi_fill(struct surface *s, const RECT *dirty)
{
    RECT left = {0, 0, SIZE / 2, SIZE};
    HBRUSH brush;
    HRESULT hr;
    HDC dc;

    if (FAILED(hr = IDXGISurface1_GetDC(s->dxgi, FALSE, &dc)))
    {
        ok(0, "GetDC failed, hr %#lx\n", hr);
        return FALSE;
    }
    brush = CreateSolidBrush(RGB(0, 0, 255));
    FillRect(dc, &left, brush);
    DeleteObject(brush);
    hr = IDXGISurface1_ReleaseDC(s->dxgi, (RECT *)dirty);
    ok(hr == S_OK, "ReleaseDC failed, hr %#lx\n", hr);
    return TRUE;
}

/* GDI reads a pixel; ReleaseDC with an empty rectangle: nothing was drawn. */
static DWORD gdi_read(struct surface *s, unsigned int x, unsigned int y)
{
    RECT empty = {0, 0, 0, 0};
    COLORREF c;
    HRESULT hr;
    HDC dc;

    if (FAILED(hr = IDXGISurface1_GetDC(s->dxgi, FALSE, &dc)))
    {
        ok(0, "GetDC failed, hr %#lx\n", hr);
        return 0;
    }
    c = GetPixel(dc, x, y);
    hr = IDXGISurface1_ReleaseDC(s->dxgi, &empty);
    ok(hr == S_OK, "ReleaseDC failed, hr %#lx\n", hr);
    return (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c);
}

static void test_written_dc(void)
{
    RECT dirty = {0, 0, SIZE / 2, SIZE};
    struct surface s;
    DWORD p;

    if (!create_surface(&s))
    {
        destroy_surface(&s);
        return;
    }

    /* ReleaseDC(NULL): the whole surface may have been drawn into. */
    clear(&s, 1.0f, 0.0f, 0.0f);
    if (gdi_fill(&s, NULL))
    {
        p = texture_pixel(&s, 4, 4);
        ok(p == BLUE, "written DC, NULL rectangle: left pixel %#lx, expected %#x\n", p, BLUE);
        p = texture_pixel(&s, SIZE - 4, 4);
        ok(p == RED, "written DC, NULL rectangle: right pixel %#lx, expected %#x\n", p, RED);
    }

    /* ReleaseDC with the rectangle drawn into. */
    clear(&s, 1.0f, 0.0f, 0.0f);
    if (gdi_fill(&s, &dirty))
    {
        p = texture_pixel(&s, 4, 4);
        ok(p == BLUE, "written DC, dirty rectangle: left pixel %#lx, expected %#x\n", p, BLUE);
    }

    /* A DC only read, then a DC drawn into: the second one is uploaded. */
    clear(&s, 1.0f, 0.0f, 0.0f);
    p = gdi_read(&s, 4, 4);
    ok(p == RED, "read DC: pixel %#lx, expected %#x\n", p, RED);
    p = texture_pixel(&s, 4, 4);
    ok(p == RED, "after a read DC: texture pixel %#lx, expected %#x\n", p, RED);
    if (gdi_fill(&s, NULL))
    {
        p = texture_pixel(&s, 4, 4);
        ok(p == BLUE, "written DC after a read DC: left pixel %#lx, expected %#x\n", p, BLUE);
        p = texture_pixel(&s, SIZE - 4, 4);
        ok(p == RED, "written DC after a read DC: right pixel %#lx, expected %#x\n", p, RED);
    }

    /* Drawn by Direct3D after a DC only read: the DC sees the new picture. */
    clear(&s, 0.0f, 1.0f, 0.0f);
    p = gdi_read(&s, 4, 4);
    ok(p == GREEN, "read DC: pixel %#lx, expected %#x\n", p, GREEN);
    clear(&s, 1.0f, 0.0f, 0.0f);
    p = gdi_read(&s, 4, 4);
    ok(p == RED, "read DC after a clear: pixel %#lx, expected %#x\n", p, RED);
    p = texture_pixel(&s, 4, 4);
    ok(p == RED, "after a read DC: texture pixel %#lx, expected %#x\n", p, RED);

    destroy_surface(&s);
}

/* A DC render target shows each frame through a DC of its surface. Frames after the first one draw without
 * a clear, on top of what the frames before left in the surface. */
static void test_dc_target_frames(void)
{
    D2D1_RENDER_TARGET_PROPERTIES desc;
    D2D1_COLOR_F white = {1.0f, 1.0f, 1.0f, 1.0f}, red = {1.0f, 0.0f, 0.0f, 1.0f}, blue = {0.0f, 0.0f, 1.0f, 1.0f};
    D2D1_COLOR_F green = {0.0f, 1.0f, 0.0f, 1.0f};
    D2D1_RECT_F r1 = {4.0f, 4.0f, 20.0f, 20.0f}, r2 = {30.0f, 4.0f, 46.0f, 20.0f}, r3 = {4.0f, 30.0f, 20.0f, 46.0f};
    ID2D1SolidColorBrush *brush;
    ID2D1DCRenderTarget *rt;
    ID2D1Factory *factory;
    ID2D1RenderTarget *r;
    BITMAPINFO bi;
    HBITMAP dib;
    DWORD *bits;
    RECT rect;
    HRESULT hr;
    HDC dc;

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory);
    ok(hr == S_OK, "D2D1CreateFactory failed, hr %#lx\n", hr);
    if (FAILED(hr))
        return;
    memset(&desc, 0, sizeof(desc));
    desc.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    desc.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
    if (FAILED(hr = ID2D1Factory_CreateDCRenderTarget(factory, &desc, &rt)))
    {
        skip("Cannot create a DC render target, hr %#lx\n", hr);
        ID2D1Factory_Release(factory);
        return;
    }
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = SIZE;
    bi.bmiHeader.biHeight = -SIZE;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    dc = CreateCompatibleDC(NULL);
    dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    SelectObject(dc, dib);
    SetRect(&rect, 0, 0, SIZE, SIZE);
    hr = ID2D1DCRenderTarget_BindDC(rt, dc, &rect);
    ok(hr == S_OK, "BindDC failed, hr %#lx\n", hr);
    r = (ID2D1RenderTarget *)rt;

    hr = ID2D1RenderTarget_CreateSolidColorBrush(r, &red, NULL, &brush);
    ok(hr == S_OK, "CreateSolidColorBrush failed, hr %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        ID2D1RenderTarget_BeginDraw(r);
        ID2D1RenderTarget_Clear(r, &white);
        ID2D1RenderTarget_FillRectangle(r, &r1, (ID2D1Brush *)brush);
        hr = ID2D1RenderTarget_EndDraw(r, NULL, NULL);
        ok(hr == S_OK, "frame 1: EndDraw failed, hr %#lx\n", hr);
        ok((bits[12 * SIZE + 12] & 0xffffff) == 0xff0000, "frame 1: pixel %#lx\n", bits[12 * SIZE + 12]);

        ID2D1SolidColorBrush_SetColor(brush, &blue);
        ID2D1RenderTarget_BeginDraw(r);
        ID2D1RenderTarget_FillRectangle(r, &r2, (ID2D1Brush *)brush);
        hr = ID2D1RenderTarget_EndDraw(r, NULL, NULL);
        ok(hr == S_OK, "frame 2: EndDraw failed, hr %#lx\n", hr);

        ID2D1SolidColorBrush_SetColor(brush, &green);
        ID2D1RenderTarget_BeginDraw(r);
        ID2D1RenderTarget_FillRectangle(r, &r3, (ID2D1Brush *)brush);
        hr = ID2D1RenderTarget_EndDraw(r, NULL, NULL);
        ok(hr == S_OK, "frame 3: EndDraw failed, hr %#lx\n", hr);

        ok((bits[12 * SIZE + 12] & 0xffffff) == 0xff0000, "frame 3: frame 1's fill %#lx\n", bits[12 * SIZE + 12]);
        ok((bits[12 * SIZE + 38] & 0xffffff) == 0x0000ff, "frame 3: frame 2's fill %#lx\n", bits[12 * SIZE + 38]);
        ok((bits[38 * SIZE + 12] & 0xffffff) == 0x00ff00, "frame 3: frame 3's fill %#lx\n", bits[38 * SIZE + 12]);
        ok((bits[50 * SIZE + 50] & 0xffffff) == 0xffffff, "frame 3: background %#lx\n", bits[50 * SIZE + 50]);
        ID2D1SolidColorBrush_Release(brush);
    }

    ID2D1DCRenderTarget_Release(rt);
    DeleteDC(dc);
    DeleteObject(dib);
    ID2D1Factory_Release(factory);
}

START_TEST(d2d1_surfacedc)
{
    test_written_dc();
    test_dc_target_frames();
}
