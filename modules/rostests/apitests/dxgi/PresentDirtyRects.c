/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Present1 with dirty and scroll rectangles on a flip sequential swap chain
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The application redraws only its dirty rectangles in a buffer that is as many frames old as the chain is long. The
 * present brings what has changed since, outside the current rectangles, from the previous frame, and the scroll
 * rectangle from where it was in that frame. The rest is the buffer as it is. Every buffer is drawn over completely
 * here, so the colour of a pixel says which frame it came from. Present calls with rectangles that cannot be used
 * fail and leave the window alone.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#define COBJMACROS
#include <d3d11.h>
#include <dxgi1_6.h>

#define SIZEPX 240
#define ORIGIN 40

#define RED     0xff0000
#define GREEN   0x00ff00
#define BLUE    0x0000ff
#define YELLOW  0xffff00
#define GRAY    0x808080
#define MAROON  0x800000
#define TEAL    0x008080
#define MAGENTA 0xff00ff

static const POINT g_Points[] = { { 20, 20 }, { 120, 20 }, { 20, 100 }, { 20, 140 }, { 20, 220 } };

static ID3D11DeviceContext *g_Context;
static IDXGISwapChain1 *g_SwapChain;
static DWORD g_Pixels[SIZEPX * SIZEPX];

static void Pump(DWORD Ms)
{
    MSG Msg;
    DWORD Start = GetTickCount();

    while (GetTickCount() - Start < Ms)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(10);
    }
}

/* Fill the current back buffer: one colour for the upper half, one for the lower */
static void Draw(DWORD Top, DWORD Bottom)
{
    ID3D11Texture2D *Buffer = NULL;
    UINT i;
    HRESULT hr;

    for (i = 0; i < SIZEPX * SIZEPX; i++)
        g_Pixels[i] = 0xff000000 | (i < SIZEPX * SIZEPX / 2 ? Top : Bottom);
    hr = IDXGISwapChain1_GetBuffer(g_SwapChain, 0, &IID_ID3D11Texture2D, (void **)&Buffer);
    ok(hr == S_OK, "GetBuffer returned %08lx\n", hr);
    if (FAILED(hr))
        return;
    ID3D11DeviceContext_UpdateSubresource(g_Context, (ID3D11Resource *)Buffer, 0, NULL, g_Pixels, SIZEPX * 4, 0);
    ID3D11Texture2D_Release(Buffer);
}

static DWORD ScreenPixel(int x, int y)
{
    HDC Screen = GetDC(NULL);
    COLORREF Color = GetPixel(Screen, x, y);

    ReleaseDC(NULL, Screen);
    return (GetRValue(Color) << 16) | (GetGValue(Color) << 8) | GetBValue(Color);
}

#define CheckWindow(hr, a, b, c, d, e) CheckWindow_(__LINE__, hr, a, b, c, d, e)
static void CheckWindow_(int Line, HRESULT hr, DWORD a, DWORD b, DWORD c, DWORD d, DWORD e)
{
    const DWORD Want[] = { a, b, c, d, e };
    UINT i;

    DWORD Start = GetTickCount();

    ok_(__FILE__, Line)(hr == S_OK, "present returned %08lx\n", hr);
    /* The frame reaches the screen some time after the present: wait for it, then report what is there */
    do
    {
        Pump(50);
        for (i = 0; i < ARRAYSIZE(g_Points); i++)
        {
            if (ScreenPixel(ORIGIN + g_Points[i].x, ORIGIN + g_Points[i].y) != Want[i])
                break;
        }
    } while (i < ARRAYSIZE(g_Points) && GetTickCount() - Start < 2000);

    for (i = 0; i < ARRAYSIZE(g_Points); i++)
    {
        DWORD Got = ScreenPixel(ORIGIN + g_Points[i].x, ORIGIN + g_Points[i].y);

        ok_(__FILE__, Line)(Got == Want[i], "(%ld,%ld) shows %06lx, expected %06lx\n",
                            g_Points[i].x, g_Points[i].y, Got, Want[i]);
    }
}

static HWND g_Window;
static ID3D11Device *g_Device;
static IDXGIFactory2 *g_Factory;

static void DestroyChain(void)
{
    if (g_SwapChain)
        IDXGISwapChain1_Release(g_SwapChain);
    g_SwapChain = NULL;
    ID3D11DeviceContext_ClearState(g_Context);
    ID3D11DeviceContext_Flush(g_Context);
    if (g_Window)
        DestroyWindow(g_Window);
    g_Window = NULL;
    Pump(100);
}

static BOOL NewChain(UINT Buffers)
{
    DXGI_SWAP_CHAIN_DESC1 Desc = { 0 };
    HRESULT hr;

    DestroyChain();
    g_Window = CreateWindowExW(WS_EX_TOPMOST, L"PresentDirtyRectsTest", L"", WS_POPUP | WS_VISIBLE, ORIGIN, ORIGIN,
                               SIZEPX, SIZEPX, NULL, NULL, GetModuleHandleW(NULL), NULL);
    Desc.Width = SIZEPX;
    Desc.Height = SIZEPX;
    Desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    Desc.SampleDesc.Count = 1;
    Desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    Desc.BufferCount = Buffers;
    Desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    hr = IDXGIFactory2_CreateSwapChainForHwnd(g_Factory, (IUnknown *)g_Device, g_Window, &Desc, NULL, NULL,
                                              &g_SwapChain);
    ok(hr == S_OK, "CreateSwapChainForHwnd returned %08lx\n", hr);
    Pump(200);
    return SUCCEEDED(hr);
}

static void Full(DWORD Top, DWORD Bottom)
{
    HRESULT hr;

    Draw(Top, Bottom);
    hr = IDXGISwapChain1_Present(g_SwapChain, 0, 0);
    ok(hr == S_OK, "Present returned %08lx\n", hr);
}

/* Draw the buffer in one colour and present it with at most one dirty rectangle */
static HRESULT Partial(DWORD Color, const RECT *Dirty, const RECT *Scroll, const POINT *Offset, UINT Flags)
{
    DXGI_PRESENT_PARAMETERS Params = { 0 };
    RECT DirtyCopy, ScrollCopy;
    POINT OffsetCopy;

    Draw(Color, Color);
    if (Dirty)
    {
        DirtyCopy = *Dirty;
        Params.DirtyRectsCount = 1;
        Params.pDirtyRects = &DirtyCopy;
    }
    if (Scroll)
    {
        ScrollCopy = *Scroll;
        Params.pScrollRect = &ScrollCopy;
    }
    if (Offset)
    {
        OffsetCopy = *Offset;
        Params.pScrollOffset = &OffsetCopy;
    }
    return IDXGISwapChain1_Present1(g_SwapChain, 0, Flags, &Params);
}

/* the buffer behind the one to draw to has not been drawn to in a new or resized chain */
#define CheckOtherBufferIsZero() CheckOtherBufferIsZero_(__LINE__)
static void CheckOtherBufferIsZero_(int Line)
{
    ID3D11Texture2D *Buffer = NULL, *Staging = NULL;
    D3D11_MAPPED_SUBRESOURCE Map;
    D3D11_TEXTURE2D_DESC Desc;
    HRESULT hr;

    hr = IDXGISwapChain1_GetBuffer(g_SwapChain, 1, &IID_ID3D11Texture2D, (void **)&Buffer);
    ok_(__FILE__, Line)(hr == S_OK, "GetBuffer returned %08lx\n", hr);
    if (FAILED(hr))
        return;
    ID3D11Texture2D_GetDesc(Buffer, &Desc);
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.MiscFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = ID3D11Device_CreateTexture2D(g_Device, &Desc, NULL, &Staging);
    ok_(__FILE__, Line)(hr == S_OK, "CreateTexture2D returned %08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        ID3D11DeviceContext_CopyResource(g_Context, (ID3D11Resource *)Staging, (ID3D11Resource *)Buffer);
        hr = ID3D11DeviceContext_Map(g_Context, (ID3D11Resource *)Staging, 0, D3D11_MAP_READ, 0, &Map);
        ok_(__FILE__, Line)(hr == S_OK, "Map returned %08lx\n", hr);
        if (SUCCEEDED(hr))
        {
            DWORD Got = *(DWORD *)((BYTE *)Map.pData + 20 * Map.RowPitch + 20 * 4);

            ok_(__FILE__, Line)(Got == 0, "the buffer holds %08lx\n", Got);
            ID3D11DeviceContext_Unmap(g_Context, (ID3D11Resource *)Staging, 0);
        }
        ID3D11Texture2D_Release(Staging);
    }
    ID3D11Texture2D_Release(Buffer);
}

/* a present that fails leaves the previous frame, all green, in the window */
#define CheckRefused(hr) CheckRefused_(__LINE__, hr)
static void CheckRefused_(int Line, HRESULT hr)
{
    ok_(__FILE__, Line)(hr == DXGI_ERROR_INVALID_CALL, "present returned %08lx\n", hr);
    Pump(50);
    ok_(__FILE__, Line)(ScreenPixel(ORIGIN + 20, ORIGIN + 20) == GREEN, "the window has changed\n");
}

static void TestThreeBuffers(void)
{
    static const RECT R1 = { 10, 10, 40, 40 }, R2 = { 100, 10, 140, 40 }, R3 = { 10, 90, 40, 120 };

    if (!NewChain(3))
        return;
    Full(RED, RED);
    Full(GREEN, GREEN);
    Full(BLUE, BLUE);
    CheckWindow(Partial(YELLOW, &R1, NULL, NULL, 0), YELLOW, BLUE, BLUE, BLUE, BLUE);
    CheckWindow(Partial(TEAL, &R2, NULL, NULL, 0), YELLOW, TEAL, BLUE, BLUE, BLUE);
    /* the buffer is older than the two rectangles only */
    CheckWindow(Partial(MAGENTA, &R3, NULL, NULL, 0), YELLOW, TEAL, MAGENTA, MAGENTA, MAGENTA);
}

static BOOL NewGreenChain(void)
{
    if (!NewChain(2))
        return FALSE;
    Full(RED, RED);
    /* the green frame has to be in the window before a refused present can be said to leave it there */
    Draw(GREEN, GREEN);
    CheckWindow(IDXGISwapChain1_Present(g_SwapChain, 0, 0), GREEN, GREEN, GREEN, GREEN, GREEN);
    return TRUE;
}

static void TestRefused(void)
{
    static const RECT R1 = { 10, 10, 40, 40 }, R2 = { 100, 10, 140, 40 }, Empty = { 30, 30, 30, 30 },
                      Inverted = { 60, 60, 10, 10 }, Outside = { 180, 200, 300, 300 },
                      Upper = { 0, 0, SIZEPX, SIZEPX / 2 };
    static const POINT TooFar = { 0, -200 };
    HRESULT hr;

    /* no previous frame yet */
    if (!NewChain(2))
        return;
    hr = Partial(RED, &R1, NULL, NULL, 0);
    ok(hr == DXGI_ERROR_INVALID_CALL, "present returned %08lx\n", hr);
    hr = Partial(GREEN, &R2, NULL, NULL, 0);
    ok(hr == DXGI_ERROR_INVALID_CALL, "present returned %08lx\n", hr);
    CheckOtherBufferIsZero();

    /* every case on a chain of its own that holds a red and a green frame */
    if (!NewGreenChain())
        return;
    CheckRefused(Partial(BLUE, &Empty, NULL, NULL, 0));
    if (!NewGreenChain())
        return;
    CheckRefused(Partial(BLUE, &Inverted, NULL, NULL, 0));
    if (!NewGreenChain())
        return;
    CheckRefused(Partial(BLUE, &Outside, NULL, NULL, 0));
    if (!NewGreenChain())
        return;
    CheckRefused(Partial(BLUE, &R1, &Upper, &TooFar, 0));

    if (!NewGreenChain())
        return;
    CheckRefused(Partial(BLUE, &R1, NULL, NULL, DXGI_PRESENT_DO_NOT_SEQUENCE));
    CheckWindow(Partial(YELLOW, &R2, NULL, NULL, 0), GREEN, YELLOW, GREEN, GREEN, GREEN);

    if (!NewGreenChain())
        return;
    CheckWindow(Partial(BLUE, &R1, NULL, NULL, DXGI_PRESENT_RESTART), BLUE, GREEN, GREEN, GREEN, GREEN);
    CheckWindow(Partial(TEAL, &R2, NULL, NULL, 0), BLUE, TEAL, TEAL, TEAL, TEAL);

    if (!NewGreenChain())
        return;
    hr = IDXGISwapChain1_ResizeBuffers(g_SwapChain, 0, SIZEPX, SIZEPX, DXGI_FORMAT_UNKNOWN, 0);
    ok(hr == S_OK, "ResizeBuffers returned %08lx\n", hr);
    hr = Partial(RED, &R1, NULL, NULL, 0);
    ok(hr == DXGI_ERROR_INVALID_CALL, "present returned %08lx\n", hr);
    hr = Partial(RED, &R2, NULL, NULL, 0);
    ok(hr == DXGI_ERROR_INVALID_CALL, "present returned %08lx\n", hr);
    CheckOtherBufferIsZero();
}

static void TestScroll(void)
{
    static const RECT R1 = { 10, 10, 40, 40 }, R2 = { 100, 10, 140, 40 }, Strip = { 10, 130, 40, 150 },
                      Upper = { 0, 0, SIZEPX, SIZEPX / 2 };
    static const POINT Up = { 0, -SIZEPX / 2 };

    /* a scroll rectangle counts only with its offset */
    if (!NewChain(2))
        return;
    Full(RED, RED);
    Full(GREEN, GRAY);
    CheckWindow(Partial(BLUE, &R1, &Upper, NULL, 0), BLUE, GREEN, GREEN, GRAY, GRAY);

    if (!NewChain(2))
        return;
    Full(RED, RED);
    Full(GREEN, GRAY);
    CheckWindow(Partial(BLUE, &R1, NULL, &Up, 0), BLUE, GREEN, GREEN, GRAY, GRAY);

    if (!NewChain(2))
        return;
    Full(RED, RED);
    Full(GREEN, GRAY);
    CheckWindow(Partial(BLUE, NULL, &Upper, &Up, 0), GRAY, GRAY, GRAY, GRAY, GRAY);

    /* dirty wins over scrolled */
    if (!NewChain(2))
        return;
    Full(RED, RED);
    Full(GREEN, GRAY);
    CheckWindow(Partial(BLUE, &R1, &Upper, &Up, 0), BLUE, GRAY, GRAY, GRAY, GRAY);

    /* after scrolling, the scroll and the dirty rectangles have changed */
    if (!NewChain(2))
        return;
    Full(RED, RED);
    Full(GREEN, GRAY);
    CheckWindow(Partial(BLUE, &Strip, &Upper, &Up, 0), GRAY, GRAY, GRAY, BLUE, GRAY);
    CheckWindow(Partial(YELLOW, &R2, NULL, NULL, 0), GRAY, YELLOW, GRAY, BLUE, YELLOW);
    CheckWindow(Partial(TEAL, &R1, NULL, NULL, 0), TEAL, YELLOW, TEAL, TEAL, TEAL);
}

START_TEST(PresentDirtyRects)
{
    DXGI_SWAP_CHAIN_DESC1 Desc = { 0 };
    DXGI_PRESENT_PARAMETERS Params = { 0 };
    ID3D11Device *Device = NULL;
    IDXGIDevice *DxgiDevice = NULL;
    IDXGIAdapter *Adapter = NULL;
    IDXGIFactory2 *Factory = NULL;
    RECT Dirty, Two[2], Scroll;
    POINT Offset;
    WNDCLASSW wc = { 0 };
    HWND Window;
    HRESULT hr;
    HDC Screen;
    int Bpp;

    Screen = GetDC(NULL);
    Bpp = GetDeviceCaps(Screen, BITSPIXEL);
    ReleaseDC(NULL, Screen);
    if (Bpp < 32)
    {
        skip("The screen has %d bits per pixel, the colours need 32\n", Bpp);
        return;
    }

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &Device, NULL,
                           &g_Context);
    if (FAILED(hr))
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &Device, NULL,
                               &g_Context);
    if (FAILED(hr))
    {
        skip("No D3D11 device (%08lx)\n", hr);
        return;
    }
    ID3D11Device_QueryInterface(Device, &IID_IDXGIDevice, (void **)&DxgiDevice);
    IDXGIDevice_GetAdapter(DxgiDevice, &Adapter);
    IDXGIAdapter_GetParent(Adapter, &IID_IDXGIFactory2, (void **)&Factory);

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"PresentDirtyRectsTest";
    RegisterClassW(&wc);
    Window = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"", WS_POPUP | WS_VISIBLE, ORIGIN, ORIGIN,
                             SIZEPX, SIZEPX, NULL, NULL, wc.hInstance, NULL);

    Desc.Width = SIZEPX;
    Desc.Height = SIZEPX;
    Desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    Desc.SampleDesc.Count = 1;
    Desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    Desc.BufferCount = 2;
    Desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    hr = Factory ? IDXGIFactory2_CreateSwapChainForHwnd(Factory, (IUnknown *)Device, Window, &Desc, NULL, NULL,
                                                        &g_SwapChain) : E_NOINTERFACE;
    ok(hr == S_OK, "CreateSwapChainForHwnd returned %08lx\n", hr);
    if (FAILED(hr))
        goto Cleanup;
    Pump(200);

    Draw(RED, RED);
    CheckWindow(IDXGISwapChain1_Present(g_SwapChain, 0, 0), RED, RED, RED, RED, RED);
    Draw(GREEN, GREEN);
    CheckWindow(IDXGISwapChain1_Present(g_SwapChain, 0, 0), GREEN, GREEN, GREEN, GREEN, GREEN);

    Draw(BLUE, BLUE);
    SetRect(&Dirty, 10, 10, 40, 40);
    Params.DirtyRectsCount = 1;
    Params.pDirtyRects = &Dirty;
    CheckWindow(IDXGISwapChain1_Present1(g_SwapChain, 0, 0, &Params), BLUE, GREEN, GREEN, GREEN, GREEN);

    Draw(YELLOW, YELLOW);
    SetRect(&Two[0], 100, 10, 140, 40);
    SetRect(&Two[1], 10, 200, 40, 230);
    Params.DirtyRectsCount = 2;
    Params.pDirtyRects = Two;
    /* only the rectangle of the previous present is brought along; elsewhere the buffer is what it is */
    CheckWindow(IDXGISwapChain1_Present1(g_SwapChain, 0, 0, &Params), BLUE, YELLOW, YELLOW, YELLOW, YELLOW);

    /* the lower half of the previous frame scrolled up, with a dirty strip at the bottom */
    Draw(GRAY, MAROON);
    CheckWindow(IDXGISwapChain1_Present(g_SwapChain, 0, 0), GRAY, GRAY, GRAY, MAROON, MAROON);
    Draw(TEAL, TEAL);
    SetRect(&Scroll, 0, 0, SIZEPX, SIZEPX / 2);
    Offset.x = 0;
    Offset.y = -SIZEPX / 2;
    SetRect(&Dirty, 0, 200, SIZEPX, SIZEPX);
    Params.DirtyRectsCount = 1;
    Params.pDirtyRects = &Dirty;
    Params.pScrollRect = &Scroll;
    Params.pScrollOffset = &Offset;
    CheckWindow(IDXGISwapChain1_Present1(g_SwapChain, 0, 0, &Params), MAROON, MAROON, MAROON, MAROON, TEAL);

    /* no rectangles: the whole buffer */
    Draw(MAGENTA, MAGENTA);
    ZeroMemory(&Params, sizeof(Params));
    CheckWindow(IDXGISwapChain1_Present1(g_SwapChain, 0, 0, &Params),
                MAGENTA, MAGENTA, MAGENTA, MAGENTA, MAGENTA);

    IDXGISwapChain1_Release(g_SwapChain);
    g_SwapChain = NULL;
    DestroyWindow(Window);
    Window = NULL;

    g_Device = Device;
    g_Factory = Factory;
    TestThreeBuffers();
    TestRefused();
    TestScroll();
    DestroyChain();

Cleanup:
    if (Window) DestroyWindow(Window);
    if (Factory) IDXGIFactory2_Release(Factory);
    if (Adapter) IDXGIAdapter_Release(Adapter);
    if (DxgiDevice) IDXGIDevice_Release(DxgiDevice);
    ID3D11DeviceContext_Release(g_Context);
    ID3D11Device_Release(Device);
}
