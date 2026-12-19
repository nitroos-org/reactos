/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A swap chain presented to a layered child window: which models are shown
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (build 19045, software adapter, process with a Windows 8+ compatibility
 * manifest; without the manifest the layered child windows are not created at all): a flip-model swap chain
 * presented to a layered child window is shown without SetLayeredWindowAttributes (ex style 0x80004 and
 * 0x80024). A discard-model swap chain presented to a layered child window is not shown. With
 * SetLayeredWindowAttributes the flip-model chain is shown, and so is one on a plain child window.
 * Each cell is read back from the screen at the centre of its child window. Not measured on Windows for a
 * window handle target (the composition target was): GetLayeredWindowAttributes still fails after the frames
 * on the cells without SetLayeredWindowAttributes. That the application's own UpdateLayeredWindow and
 * SetLayeredWindowAttributes still succeed afterwards is ours, also not measured.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <wingdi.h>
#define COBJMACROS
#include <d3d11.h>
#include <dxgi1_6.h>

#define CELLPX 80
#define GAP 10

typedef struct _CELLDEF
{
    const char *Name;
    DWORD ExStyle;
    BOOL Flip;
    BOOL Slwa;
    BOOL Shown;     /* measured on Windows 10 */
    COLORREF Color;
} CELLDEF;

static const CELLDEF g_Cells[] =
{
    { "flip, layered 0x80004, no SetLayeredWindowAttributes", WS_EX_LAYERED, TRUE, FALSE, TRUE, RGB(255, 0, 0) },
    { "flip, layered|transparent 0x80024, no SetLayeredWindowAttributes", WS_EX_LAYERED | WS_EX_TRANSPARENT, TRUE, FALSE, TRUE, RGB(0, 0, 255) },
    { "discard, layered 0x80004, no SetLayeredWindowAttributes", WS_EX_LAYERED, FALSE, FALSE, FALSE, RGB(0, 200, 0) },
    { "discard, layered|transparent 0x80024, no SetLayeredWindowAttributes", WS_EX_LAYERED | WS_EX_TRANSPARENT, FALSE, FALSE, FALSE, RGB(0, 200, 200) },
    { "flip, layered with SetLayeredWindowAttributes(255)", WS_EX_LAYERED, TRUE, TRUE, TRUE, RGB(255, 128, 0) },
    { "flip, plain child", 0, TRUE, FALSE, TRUE, RGB(255, 255, 0) },
};
#define NUM_CELLS (sizeof(g_Cells) / sizeof(g_Cells[0]))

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

static COLORREF ScreenPixel(int x, int y)
{
    HDC hdcScreen = GetDC(NULL), hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, 1, 1), hbmOld = SelectObject(hdcMem, hbm);
    COLORREF Color;

    BitBlt(hdcMem, 0, 0, 1, 1, hdcScreen, x, y, SRCCOPY | CAPTUREBLT);
    Color = GetPixel(hdcMem, 0, 0);
    SelectObject(hdcMem, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    return Color;
}

typedef struct _CHAIN
{
    HWND Window;
    ID3D11DeviceContext *Context;
    IDXGISwapChain1 *SwapChain;
    ID3D11RenderTargetView *View;
} CHAIN;

static BOOL MakeChain(ID3D11Device *Device, IDXGIFactory2 *Factory, HWND Window, BOOL Flip, CHAIN *Chain)
{
    DXGI_SWAP_CHAIN_DESC1 Desc = { 0 };
    ID3D11Texture2D *Buffer = NULL;
    HRESULT hr;

    Chain->Window = Window;
    ID3D11Device_GetImmediateContext(Device, &Chain->Context);
    Desc.Width = CELLPX;
    Desc.Height = CELLPX;
    Desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    Desc.SampleDesc.Count = 1;
    Desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    Desc.BufferCount = Flip ? 2 : 1;
    Desc.SwapEffect = Flip ? DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL : DXGI_SWAP_EFFECT_DISCARD;
    Desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    hr = IDXGIFactory2_CreateSwapChainForHwnd(Factory, (IUnknown *)Device, Window, &Desc, NULL, NULL, &Chain->SwapChain);
    ok(hr == S_OK, "CreateSwapChainForHwnd returned %08lx\n", hr);
    if (FAILED(hr))
        return FALSE;
    hr = IDXGISwapChain1_GetBuffer(Chain->SwapChain, 0, &IID_ID3D11Texture2D, (void **)&Buffer);
    ok(hr == S_OK, "GetBuffer returned %08lx\n", hr);
    if (FAILED(hr))
        return FALSE;
    hr = ID3D11Device_CreateRenderTargetView(Device, (ID3D11Resource *)Buffer, NULL, &Chain->View);
    ID3D11Texture2D_Release(Buffer);
    ok(hr == S_OK, "CreateRenderTargetView returned %08lx\n", hr);
    return SUCCEEDED(hr);
}

static void PresentChain(CHAIN *Chain, COLORREF Color)
{
    FLOAT Rgba[4] = { GetRValue(Color) / 255.f, GetGValue(Color) / 255.f, GetBValue(Color) / 255.f, 1.f };
    HRESULT hr;

    ID3D11DeviceContext_OMSetRenderTargets(Chain->Context, 1, &Chain->View, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(Chain->Context, Chain->View, Rgba);
    hr = IDXGISwapChain1_Present(Chain->SwapChain, 0, 0);
    ok(hr == S_OK, "Present returned %08lx\n", hr);
}

START_TEST(LayeredChildFlip)
{
    static const COLORREF ParentColor = RGB(240, 240, 240);
    ID3D11Device *Device = NULL;
    ID3D11DeviceContext *Context = NULL;
    D3D_FEATURE_LEVEL Level;
    IDXGIDevice *DxgiDevice = NULL;
    IDXGIAdapter *Adapter = NULL;
    IDXGIFactory2 *Factory = NULL;
    WNDCLASSW wc = { 0 };
    HWND Top = NULL, Leaf[NUM_CELLS] = { 0 };
    CHAIN Chain[NUM_CELLS] = { { 0 } };
    HRESULT hr;
    UINT i, Round;

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &Device, &Level, &Context);
    if (FAILED(hr))
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &Device, &Level, &Context);
    if (FAILED(hr))
    {
        skip("No D3D11 device (%08lx)\n", hr);
        return;
    }
    ID3D11Device_QueryInterface(Device, &IID_IDXGIDevice, (void **)&DxgiDevice);
    IDXGIDevice_GetAdapter(DxgiDevice, &Adapter);
    IDXGIAdapter_GetParent(Adapter, &IID_IDXGIFactory2, (void **)&Factory);
    ok(Factory != NULL, "no IDXGIFactory2\n");
    if (!Factory)
        goto Cleanup;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = CreateSolidBrush(ParentColor);
    wc.lpszClassName = L"LayeredChildFlipTest";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed\n");

    Top = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 20, 20, GAP + NUM_CELLS * (CELLPX + GAP), CELLPX + 2 * GAP,
                          NULL, NULL, wc.hInstance, NULL);
    ok(Top != NULL, "top-level window not created\n");
    if (!Top)
        goto Cleanup;
    for (i = 0; i < NUM_CELLS; i++)
    {
        Leaf[i] = CreateWindowExW(g_Cells[i].ExStyle, wc.lpszClassName, L"", WS_CHILD | WS_VISIBLE,
                                  GAP + i * (CELLPX + GAP), GAP, CELLPX, CELLPX, Top, NULL, wc.hInstance, NULL);
        ok(Leaf[i] != NULL, "child window %u not created (error %lu)\n", i, GetLastError());
        if (!Leaf[i])
            continue;
        if (g_Cells[i].Slwa)
            ok(SetLayeredWindowAttributes(Leaf[i], 0, 255, LWA_ALPHA), "SetLayeredWindowAttributes failed\n");
        MakeChain(Device, Factory, Leaf[i], g_Cells[i].Flip, &Chain[i]);
    }
    Pump(200);
    for (Round = 0; Round < 5; Round++)
    {
        for (i = 0; i < NUM_CELLS; i++)
            if (Chain[i].View)
                PresentChain(&Chain[i], g_Cells[i].Color);
        Pump(100);
    }

    {
        COLORREF Parent = ScreenPixel(20 + 2, 20 + 2);

        ok(Parent == ParentColor, "parent shows %06lx, expected %06lx\n", Parent, ParentColor);
        for (i = 0; i < NUM_CELLS; i++)
        {
            COLORREF Got = ScreenPixel(20 + GAP + i * (CELLPX + GAP) + CELLPX / 2, 20 + GAP + CELLPX / 2);
            COLORREF Want = g_Cells[i].Shown ? g_Cells[i].Color : ParentColor;

            ok(Got == Want, "%s: pixel %06lx, expected %06lx (%s)\n", g_Cells[i].Name, Got, Want,
               g_Cells[i].Shown ? "shown" : "not shown");
        }

        /* not measured: the shown window has no attributes, and the application can still set its own */
        for (i = 0; i < NUM_CELLS; i++)
        {
            COLORREF Key;
            BYTE Alpha;
            DWORD Flags;

            if (!Leaf[i] || !g_Cells[i].Flip || !(g_Cells[i].ExStyle & WS_EX_LAYERED) || g_Cells[i].Slwa)
                continue;
            ok(!GetLayeredWindowAttributes(Leaf[i], &Key, &Alpha, &Flags),
               "%s: GetLayeredWindowAttributes succeeded\n", g_Cells[i].Name);
            if (i == 0)
            {
                HDC Screen = GetDC(NULL), Mem = CreateCompatibleDC(Screen);
                BITMAPINFO Bmi = { { sizeof(BITMAPINFOHEADER), CELLPX, -CELLPX, 1, 32, BI_RGB } };
                BLENDFUNCTION Blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
                SIZE Size = { CELLPX, CELLPX };
                POINT Zero = { 0, 0 };
                DWORD *Bits;
                HBITMAP Bm = CreateDIBSection(Mem, &Bmi, DIB_RGB_COLORS, (void **)&Bits, NULL, 0);
                int k;

                SelectObject(Mem, Bm);
                for (k = 0; k < CELLPX * CELLPX; k++)
                    Bits[k] = 0xff00ff00;
                ok(UpdateLayeredWindow(Leaf[i], Screen, NULL, &Size, Mem, &Zero, 0, &Blend, ULW_ALPHA),
                   "%s: the application's UpdateLayeredWindow failed, error %lu\n", g_Cells[i].Name, GetLastError());
                DeleteDC(Mem);
                DeleteObject(Bm);
                ReleaseDC(NULL, Screen);
            }
            else
                ok(SetLayeredWindowAttributes(Leaf[i], 0, 200, LWA_ALPHA),
                   "%s: the application's SetLayeredWindowAttributes failed, error %lu\n", g_Cells[i].Name, GetLastError());
        }
    }

Cleanup:
    for (i = 0; i < NUM_CELLS; i++)
    {
        if (Chain[i].View) ID3D11RenderTargetView_Release(Chain[i].View);
        if (Chain[i].SwapChain) IDXGISwapChain1_Release(Chain[i].SwapChain);
        if (Chain[i].Context) ID3D11DeviceContext_Release(Chain[i].Context);
        if (Leaf[i]) DestroyWindow(Leaf[i]);
    }
    if (Top) DestroyWindow(Top);
    if (Factory) IDXGIFactory2_Release(Factory);
    if (Adapter) IDXGIAdapter_Release(Adapter);
    if (DxgiDevice) IDXGIDevice_Release(DxgiDevice);
    ID3D11DeviceContext_Release(Context);
    ID3D11Device_Release(Device);
}
