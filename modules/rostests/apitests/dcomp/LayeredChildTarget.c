/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A composition swap chain committed to a layered child window is shown
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A Chromium-based window commits its composition to a layered child window that never had
 * SetLayeredWindowAttributes. Measured on Windows 10: in all seven cells the red content is shown, and
 * GetLayeredWindowAttributes still fails afterwards (it returns the values the application set when it called
 * SetLayeredWindowAttributes first). The
 * application's own UpdateLayeredWindow and SetLayeredWindowAttributes after the frames are not measured: they
 * are checked here as ours (they work on this system, and must keep working). A flip-sequential chain with two
 * buffers shows what was cleared before the Present, so the buffer is cleared before EACH Present. The pixel is
 * read from the screen.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#define COBJMACROS
#include <initguid.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include "../../../../dll/win32/dcomp/dcomp_private.h"
#include "../dxgi/composition_common.h"

#define Device_Commit(p) (p)->lpVtbl->Commit(p)
#define Device_CreateTargetForHwnd(p, a, b, c) (p)->lpVtbl->CreateTargetForHwnd(p, a, b, c)
#define Device_CreateVisual(p, a) (p)->lpVtbl->CreateVisual(p, a)
#define Target_SetRoot(p, a) (p)->lpVtbl->SetRoot(p, a)
#define Visual_SetContent(p, a) (p)->lpVtbl->SetContent(p, a)

typedef HRESULT (WINAPI *PFN_CREATE_DEVICE)(IDXGIDevice *, REFIID, void **);

static void Pump(DWORD Ms)
{
    DWORD Start = GetTickCount();
    MSG Msg;

    do
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(10);
    } while (GetTickCount() - Start < Ms);
}

static COLORREF ScreenPixel(HWND Window, int X, int Y)
{
    POINT Pt = { X, Y };
    COLORREF Color;
    HDC Dc;

    ClientToScreen(Window, &Pt);
    Dc = GetDC(NULL);
    Color = GetPixel(Dc, Pt.x, Pt.y);
    ReleaseDC(NULL, Dc);
    return Color;
}

/* A red composition swap chain committed to Child (a child of Top); returns the pixel in the middle of Child */
static COLORREF CommitRed(IDCompositionDevice *Device, ID3D11Device *D3D, IDXGIFactory2 *Factory, HWND Top, HWND Child, BOOL Topmost)
{
    static const float Red[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
    ID3D11RenderTargetView *View;
    ID3D11DeviceContext *Context;
    IDXGISwapChain1 *SwapChain;
    IDCompositionTarget *Target = NULL;
    IDCompositionVisual *Visual = NULL;
    DXGI_SWAP_CHAIN_DESC1 Desc;
    ID3D11Texture2D *Buffer;
    COLORREF Color = CLR_INVALID;
    HRESULT hr;
    int Frame;

    FillCompositionDesc(&Desc, 100, 60);
    hr = IDXGIFactory2_CreateSwapChainForComposition(Factory, (IUnknown *)D3D, &Desc, NULL, &SwapChain);
    ok(hr == S_OK, "CreateSwapChainForComposition returned %08lx\n", hr);
    if (FAILED(hr))
        return Color;
    hr = Device_CreateTargetForHwnd(Device, Child, Topmost, &Target);
    ok(hr == S_OK, "CreateTargetForHwnd returned %08lx\n", hr);
    hr = Device_CreateVisual(Device, &Visual);
    ok(hr == S_OK, "CreateVisual returned %08lx\n", hr);
    if (SUCCEEDED(hr) && Target)
    {
        ok(Visual_SetContent(Visual, (IUnknown *)SwapChain) == S_OK, "SetContent failed\n");
        ok(Target_SetRoot(Target, Visual) == S_OK, "SetRoot failed\n");
        ok(Device_Commit(Device) == S_OK, "Commit failed\n");
        ID3D11Device_GetImmediateContext(D3D, &Context);
        for (Frame = 0; Frame < 2; Frame++)
        {
            /* the current back buffer is cleared before each Present */
            hr = IDXGISwapChain1_GetBuffer(SwapChain, 0, &IID_ID3D11Texture2D, (void **)&Buffer);
            ok(hr == S_OK, "GetBuffer returned %08lx\n", hr);
            if (SUCCEEDED(hr))
            {
                hr = ID3D11Device_CreateRenderTargetView(D3D, (ID3D11Resource *)Buffer, NULL, &View);
                if (SUCCEEDED(hr))
                {
                    ID3D11DeviceContext_ClearRenderTargetView(Context, View, Red);
                    ID3D11RenderTargetView_Release(View);
                }
                ID3D11Texture2D_Release(Buffer);
            }
            hr = IDXGISwapChain1_Present(SwapChain, 0, 0);
            ok(hr == S_OK, "Present returned %08lx\n", hr);
            Pump(300);
        }
        Color = ScreenPixel(Top, 20 + 50, 10 + 30);
        ID3D11DeviceContext_Release(Context);
    }
    if (Visual)
        IDCompositionVisual_Release(Visual);
    if (Target)
        IDCompositionTarget_Release(Target);
    IDXGISwapChain1_Release(SwapChain);
    return Color;
}

START_TEST(LayeredChildTarget)
{
    static const struct
    {
        const char *Name;
        DWORD ExStyle;
        DWORD Style;
        DWORD TopExStyle;
        BOOL Topmost;       /* the target is "topmost" (drawn over the child windows) */
        BOOL Slwa;
        int Post;           /* 1: the application's UpdateLayeredWindow afterwards, 2: its SetLayeredWindowAttributes */
    } Cells[] =
    {
        { "layered child, target over children, topmost parent", WS_EX_LAYERED, 0, WS_EX_TOPMOST, TRUE, FALSE, 0 },
        { "layered child, target over children", WS_EX_LAYERED, 0, 0, TRUE, FALSE, 1 },
        { "layered child, target under children", WS_EX_LAYERED, 0, 0, FALSE, FALSE, 2 },
        { "layered transparent disabled child, target over children", WS_EX_LAYERED | WS_EX_TRANSPARENT, WS_DISABLED, 0, TRUE, FALSE, 0 },
        { "layered transparent disabled child, target under children", WS_EX_LAYERED | WS_EX_TRANSPARENT, WS_DISABLED, 0, FALSE, FALSE, 0 },
        { "layered child with SetLayeredWindowAttributes(255)", WS_EX_LAYERED, 0, 0, TRUE, TRUE, 0 },
        { "plain child", 0, 0, 0, TRUE, FALSE, 0 },
    };
    PFN_CREATE_DEVICE pCreateDevice;
    IDCompositionDevice *Device = NULL;
    WNDCLASSW wc = { 0 };
    IDXGIFactory2 *Factory = NULL;
    ID3D11Device *D3D;
    HMODULE Module;
    HRESULT hr;
    UINT i;

    /* a window class that draws nothing of its own, as a rendering surface does */
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"LayeredChildTargetLeaf";
    ok(RegisterClassW(&wc) != 0, "RegisterClassW failed\n");

    Module = LoadLibraryW(L"dcomp.dll");
    pCreateDevice = Module ? (PFN_CREATE_DEVICE)GetProcAddress(Module, "DCompositionCreateDevice") : NULL;
    if (!pCreateDevice)
    {
        skip("no DCompositionCreateDevice\n");
        return;
    }
    D3D = CreateD3D11Device();
    if (!D3D)
    {
        skip("no Direct3D 11 device\n");
        return;
    }
    hr = pCreateDevice(NULL, &IID_IDCompositionDevice, (void **)&Device);
    ok(hr == S_OK, "DCompositionCreateDevice returned %08lx\n", hr);
    hr = CreateDXGIFactory1(&IID_IDXGIFactory2, (void **)&Factory);
    ok(hr == S_OK, "CreateDXGIFactory1 returned %08lx\n", hr);
    if (FAILED(hr) || !Device)
        goto Cleanup;

    for (i = 0; i < ARRAYSIZE(Cells); i++)
    {
        HWND Top, Child;
        COLORREF Color, Key;
        BYTE Alpha;
        DWORD Flags;
        BOOL ret;

        Top = CreateWindowExW(Cells[i].TopExStyle, L"static", L"dcomp", WS_POPUP | WS_VISIBLE, 40, 40, 200, 120, NULL, NULL, NULL, NULL);
        Child = CreateWindowExW(Cells[i].ExStyle, L"LayeredChildTargetLeaf", L"", WS_CHILD | WS_VISIBLE | Cells[i].Style, 20, 10, 100, 60, Top, NULL, NULL, NULL);
        ok(Child != NULL, "%s: child not created (error %lu)\n", Cells[i].Name, GetLastError());
        if (Child)
        {
            if (Cells[i].Slwa)
                ok(SetLayeredWindowAttributes(Child, 0, 255, LWA_ALPHA), "SetLayeredWindowAttributes failed\n");
            Pump(100);
            Color = CommitRed(Device, D3D, Factory, Top, Child, Cells[i].Topmost);
            ok(Color == RGB(255, 0, 0), "%s: pixel %06lx, expected the red content\n", Cells[i].Name, Color);
            /* measured on Windows 10: no attributes are given by the composition */
            SetLastError(0xdeadbeef);
            ret = GetLayeredWindowAttributes(Child, &Key, &Alpha, &Flags);
            if (Cells[i].Slwa)
                ok(ret && Alpha == 255 && Flags == LWA_ALPHA, "%s: GetLayeredWindowAttributes %d, alpha %u, flags %lx\n", Cells[i].Name, ret, Alpha, Flags);
            else if (Cells[i].ExStyle & WS_EX_LAYERED)
                ok(!ret, "%s: GetLayeredWindowAttributes succeeded\n", Cells[i].Name);
            else
                ok(!ret, "%s: GetLayeredWindowAttributes succeeded\n", Cells[i].Name);
            /* ours, not measured */
            if (Cells[i].Post == 1)
            {
                HDC Screen = GetDC(NULL), Mem = CreateCompatibleDC(Screen);
                BITMAPINFO Bmi = { { sizeof(BITMAPINFOHEADER), 100, -60, 1, 32, BI_RGB } };
                BLENDFUNCTION Blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
                SIZE Size = { 100, 60 };
                POINT Zero = { 0, 0 };
                DWORD *Bits;
                HBITMAP Bm = CreateDIBSection(Mem, &Bmi, DIB_RGB_COLORS, (void **)&Bits, NULL, 0);
                int k;

                SelectObject(Mem, Bm);
                for (k = 0; k < 100 * 60; k++)
                    Bits[k] = 0xff00ff00;
                ok(UpdateLayeredWindow(Child, Screen, NULL, &Size, Mem, &Zero, 0, &Blend, ULW_ALPHA),
                   "%s: the application's UpdateLayeredWindow failed, error %lu\n", Cells[i].Name, GetLastError());
                DeleteDC(Mem);
                DeleteObject(Bm);
                ReleaseDC(NULL, Screen);
            }
            else if (Cells[i].Post == 2)
            {
                ok(SetLayeredWindowAttributes(Child, 0, 200, LWA_ALPHA),
                   "%s: the application's SetLayeredWindowAttributes failed, error %lu\n", Cells[i].Name, GetLastError());
            }
            DestroyWindow(Child);
        }
        DestroyWindow(Top);
    }

Cleanup:
    if (Factory)
        IDXGIFactory2_Release(Factory);
    if (Device)
        IDCompositionDevice_Release(Device);
    ID3D11Device_Release(D3D);
}
