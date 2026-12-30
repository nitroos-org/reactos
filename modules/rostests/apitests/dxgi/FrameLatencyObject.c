/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The frame latency waitable object of Direct3D 11 swap chains
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The object is a semaphore that starts with one frame. An application waits for it before it draws, and every
 * present that is not only a test gives one frame back, also when the window is minimized. A higher latency gives
 * the difference at once, a lower one takes nothing away. Only the flip model has the object, only when the swap
 * chain is made with the flag, and ResizeBuffers cannot add or remove it.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#define COBJMACROS
#include <d3d11.h>
#include <dxgi1_6.h>
#include "composition_common.h"

#define SIZEPX 120
#define ORIGIN 40
#define WAITABLE DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT

static ID3D11Device *g_Device;
static ID3D11DeviceContext *g_Context;
static IDXGIFactory2 *g_Factory;
static HWND g_Window;
static DWORD g_Pixels[SIZEPX * SIZEPX];

static void Pump(DWORD Ms)
{
    MSG Msg;
    DWORD Start = GetTickCount();

    do
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Msg);
        Sleep(10);
    } while (GetTickCount() - Start < Ms);
}

static HRESULT NewChain(DXGI_SWAP_EFFECT Effect, UINT Flags, IDXGISwapChain2 **SwapChain)
{
    DXGI_SWAP_CHAIN_DESC1 Desc = { 0 };
    IDXGISwapChain1 *SwapChain1;
    HRESULT hr;

    *SwapChain = NULL;
    Desc.Width = SIZEPX;
    Desc.Height = SIZEPX;
    Desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    Desc.SampleDesc.Count = 1;
    Desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    Desc.BufferCount = 2;
    Desc.SwapEffect = Effect;
    Desc.Flags = Flags;
    hr = IDXGIFactory2_CreateSwapChainForHwnd(g_Factory, (IUnknown *)g_Device, g_Window, &Desc, NULL, NULL, &SwapChain1);
    if (FAILED(hr))
        return hr;
    hr = IDXGISwapChain1_QueryInterface(SwapChain1, &IID_IDXGISwapChain2, (void **)SwapChain);
    IDXGISwapChain1_Release(SwapChain1);
    return hr;
}

static void FreeChain(IDXGISwapChain2 *SwapChain)
{
    IDXGISwapChain2_Release(SwapChain);
    ID3D11DeviceContext_ClearState(g_Context);
    ID3D11DeviceContext_Flush(g_Context);
}

/* Take all frames there are and compare their number */
#define CheckFrames(Object, Want) CheckFrames_(__LINE__, Object, Want)
static void CheckFrames_(int Line, HANDLE Object, UINT Want)
{
    UINT Got = 0;

    while (Got < 20 && WaitForSingleObject(Object, Got < Want ? 1000 : 50) == WAIT_OBJECT_0)
        Got++;
    ok_(__FILE__, Line)(Got == Want, "%u frames, expected %u\n", Got, Want);
}

static void CheckLatency_(int Line, IDXGISwapChain2 *SwapChain, UINT Want)
{
    UINT Latency = 0xdeadbeef;
    HRESULT hr = IDXGISwapChain2_GetMaximumFrameLatency(SwapChain, &Latency);

    ok_(__FILE__, Line)(hr == S_OK, "GetMaximumFrameLatency returned %08lx\n", hr);
    ok_(__FILE__, Line)(Latency == Want, "latency %u, expected %u\n", Latency, Want);
}
#define CheckLatency(SwapChain, Want) CheckLatency_(__LINE__, SwapChain, Want)

static void TestWithout(void)
{
    static const DXGI_SWAP_EFFECT Blt[] = { DXGI_SWAP_EFFECT_DISCARD, DXGI_SWAP_EFFECT_SEQUENTIAL };
    IDXGISwapChain2 *SwapChain;
    UINT Latency = 0xdeadbeef, i;
    HANDLE Object;
    HRESULT hr;

    hr = NewChain(DXGI_SWAP_EFFECT_FLIP_DISCARD, 0, &SwapChain);
    ok(hr == S_OK, "the swap chain gave %08lx\n", hr);
    if (FAILED(hr))
        return;
    hr = IDXGISwapChain2_GetMaximumFrameLatency(SwapChain, &Latency);
    ok(hr == DXGI_ERROR_INVALID_CALL, "GetMaximumFrameLatency returned %08lx\n", hr);
    ok(Latency == 0xdeadbeef, "latency %u\n", Latency);
    hr = IDXGISwapChain2_SetMaximumFrameLatency(SwapChain, 1);
    ok(hr == DXGI_ERROR_INVALID_CALL, "SetMaximumFrameLatency returned %08lx\n", hr);
    Object = IDXGISwapChain2_GetFrameLatencyWaitableObject(SwapChain);
    ok(Object == NULL, "object %p\n", Object);
    hr = IDXGISwapChain2_ResizeBuffers(SwapChain, 2, SIZEPX, SIZEPX, DXGI_FORMAT_UNKNOWN, WAITABLE);
    ok(hr == E_INVALIDARG, "ResizeBuffers returned %08lx\n", hr);
    hr = IDXGISwapChain2_ResizeBuffers(SwapChain, 2, SIZEPX, SIZEPX, DXGI_FORMAT_UNKNOWN, 0);
    ok(hr == S_OK, "ResizeBuffers returned %08lx\n", hr);
    FreeChain(SwapChain);

    for (i = 0; i < ARRAYSIZE(Blt); i++)
    {
        hr = NewChain(Blt[i], WAITABLE, &SwapChain);
        ok(hr == DXGI_ERROR_INVALID_CALL, "swap effect %u: %08lx\n", Blt[i], hr);
        if (SwapChain)
            FreeChain(SwapChain);
    }
}

static void TestFrames(DXGI_SWAP_EFFECT Effect)
{
    DXGI_PRESENT_PARAMETERS Params = { 0 };
    DXGI_SWAP_CHAIN_DESC1 Desc = { 0 };
    IDXGISwapChain2 *SwapChain;
    HANDLE Object, Second;
    HRESULT hr;
    UINT i;

    hr = NewChain(Effect, WAITABLE, &SwapChain);
    ok(hr == S_OK, "the swap chain gave %08lx\n", hr);
    if (FAILED(hr))
        return;
    hr = IDXGISwapChain2_GetDesc1(SwapChain, &Desc);
    ok(hr == S_OK, "GetDesc1 returned %08lx\n", hr);
    ok(Desc.Flags == WAITABLE, "flags %x\n", Desc.Flags);

    Object = IDXGISwapChain2_GetFrameLatencyWaitableObject(SwapChain);
    Second = IDXGISwapChain2_GetFrameLatencyWaitableObject(SwapChain);
    ok(Object != NULL && Second != NULL && Object != Second, "objects %p and %p\n", Object, Second);
    if (!Object || !Second)
    {
        FreeChain(SwapChain);
        return;
    }
    ok(CloseHandle(Second), "CloseHandle failed, error %lu\n", GetLastError());

    CheckFrames(Object, 1);
    CheckLatency(SwapChain, 1);
    hr = IDXGISwapChain2_SetMaximumFrameLatency(SwapChain, 0);
    ok(hr == DXGI_ERROR_INVALID_CALL, "SetMaximumFrameLatency returned %08lx\n", hr);
    CheckLatency(SwapChain, 1);
    hr = IDXGISwapChain2_SetMaximumFrameLatency(SwapChain, 3);
    ok(hr == S_OK, "SetMaximumFrameLatency returned %08lx\n", hr);
    CheckLatency(SwapChain, 3);
    CheckFrames(Object, 2);
    hr = IDXGISwapChain2_SetMaximumFrameLatency(SwapChain, 1);
    ok(hr == S_OK, "SetMaximumFrameLatency returned %08lx\n", hr);
    CheckLatency(SwapChain, 1);
    CheckFrames(Object, 0);

    /* one present, one frame */
    for (i = 0; i < 3; i++)
    {
        hr = IDXGISwapChain2_Present(SwapChain, 0, 0);
        ok(hr == S_OK, "Present returned %08lx\n", hr);
        CheckFrames(Object, 1);
    }
    for (i = 0; i < 5; i++)
    {
        hr = i & 1 ? IDXGISwapChain2_Present1(SwapChain, 0, 0, &Params) : IDXGISwapChain2_Present(SwapChain, 0, 0);
        ok(hr == S_OK, "present %u returned %08lx\n", i, hr);
    }
    CheckFrames(Object, 5);

    /* a test or a wrong call is no frame */
    hr = IDXGISwapChain2_Present(SwapChain, 0, DXGI_PRESENT_TEST);
    ok(hr == S_OK, "Present returned %08lx\n", hr);
    hr = IDXGISwapChain2_Present(SwapChain, 5, 0);
    ok(hr == DXGI_ERROR_INVALID_CALL, "Present returned %08lx\n", hr);
    CheckFrames(Object, 0);

    /* a minimized window; Windows 10 may answer S_OK */
    ShowWindow(g_Window, SW_MINIMIZE);
    Pump(100);
    hr = IDXGISwapChain2_Present(SwapChain, 0, DXGI_PRESENT_TEST);
    ok(hr == DXGI_STATUS_OCCLUDED || hr == S_OK, "Present returned %08lx\n", hr);
    CheckFrames(Object, 0);
    for (i = 0; i < 2; i++)
    {
        hr = IDXGISwapChain2_Present(SwapChain, 0, 0);
        ok(hr == DXGI_STATUS_OCCLUDED || hr == S_OK, "Present returned %08lx\n", hr);
        CheckFrames(Object, 1);
    }
    ShowWindow(g_Window, SW_RESTORE);
    Pump(100);

    /* the object stays the same in a resized chain */
    hr = IDXGISwapChain2_ResizeBuffers(SwapChain, 2, SIZEPX, SIZEPX, DXGI_FORMAT_UNKNOWN, 0);
    ok(hr == E_INVALIDARG || hr == DXGI_ERROR_INVALID_CALL, "ResizeBuffers returned %08lx\n", hr);
    hr = IDXGISwapChain2_ResizeBuffers(SwapChain, 2, SIZEPX, SIZEPX, DXGI_FORMAT_UNKNOWN, WAITABLE);
    ok(hr == S_OK, "ResizeBuffers returned %08lx\n", hr);
    hr = IDXGISwapChain2_Present(SwapChain, 0, 0);
    ok(hr == S_OK, "Present returned %08lx\n", hr);
    CheckFrames(Object, 1);

    /* the handle belongs to the application */
    FreeChain(SwapChain);
    CheckFrames(Object, 0);
    ok(CloseHandle(Object), "CloseHandle failed, error %lu\n", GetLastError());
}

/* What an application does: set the latency, take the object, then wait, draw and present */
static void TestPicture(void)
{
    static const DWORD Colors[] = { 0xff0000, 0x00ff00, 0x0000ff };
    IDXGISwapChain2 *SwapChain;
    ID3D11Texture2D *Buffer;
    COLORREF Got = 0;
    HANDLE Object;
    DWORD Start;
    HRESULT hr;
    HDC Screen;
    UINT i, k;

    hr = NewChain(DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, WAITABLE, &SwapChain);
    ok(hr == S_OK, "the swap chain gave %08lx\n", hr);
    if (FAILED(hr))
        return;
    hr = IDXGISwapChain2_SetMaximumFrameLatency(SwapChain, 1);
    ok(hr == S_OK, "SetMaximumFrameLatency returned %08lx\n", hr);
    Object = IDXGISwapChain2_GetFrameLatencyWaitableObject(SwapChain);
    ok(Object != NULL, "no object\n");
    for (i = 0; Object && i < ARRAYSIZE(Colors); i++)
    {
        ok(WaitForSingleObject(Object, 1000) == WAIT_OBJECT_0, "frame %u: the wait failed\n", i);
        for (k = 0; k < SIZEPX * SIZEPX; k++)
            g_Pixels[k] = 0xff000000 | Colors[i];
        hr = IDXGISwapChain2_GetBuffer(SwapChain, 0, &IID_ID3D11Texture2D, (void **)&Buffer);
        ok(hr == S_OK, "GetBuffer returned %08lx\n", hr);
        if (FAILED(hr))
            break;
        ID3D11DeviceContext_UpdateSubresource(g_Context, (ID3D11Resource *)Buffer, 0, NULL, g_Pixels, SIZEPX * 4, 0);
        ID3D11Texture2D_Release(Buffer);
        hr = IDXGISwapChain2_Present(SwapChain, 1, 0);
        ok(hr == S_OK, "Present returned %08lx\n", hr);
        Start = GetTickCount();
        do
        {
            Pump(20);
            Screen = GetDC(NULL);
            Got = GetPixel(Screen, ORIGIN + SIZEPX / 2, ORIGIN + SIZEPX / 2);
            ReleaseDC(NULL, Screen);
            Got = (GetRValue(Got) << 16) | (GetGValue(Got) << 8) | GetBValue(Got);
        } while (Got != Colors[i] && GetTickCount() - Start < 2000);
        ok(Got == Colors[i], "frame %u: the window shows %06lx, expected %06lx\n", i, Got, Colors[i]);
    }
    if (Object)
        CloseHandle(Object);
    FreeChain(SwapChain);
}

/* A swap chain without a window answers in the same way */
static void TestComposition(DXGI_SWAP_EFFECT Effect, UINT Flags)
{
    IDXGISwapChain2 *SwapChain = NULL;
    IDXGISwapChain1 *SwapChain1;
    DXGI_SWAP_CHAIN_DESC1 Desc;
    UINT Latency = 0xdeadbeef;
    HANDLE Object;
    HRESULT hr;
    UINT i;

    FillCompositionDesc(&Desc, 64, 32);
    Desc.SwapEffect = Effect;
    Desc.Flags = Flags;
    hr = IDXGIFactory2_CreateSwapChainForComposition(g_Factory, (IUnknown *)g_Device, &Desc, NULL, &SwapChain1);
    ok(hr == S_OK, "CreateSwapChainForComposition returned %08lx\n", hr);
    if (FAILED(hr))
        return;
    hr = IDXGISwapChain1_QueryInterface(SwapChain1, &IID_IDXGISwapChain2, (void **)&SwapChain);
    ok(hr == S_OK, "QueryInterface returned %08lx\n", hr);
    IDXGISwapChain1_Release(SwapChain1);
    if (FAILED(hr))
        return;
    memset(&Desc, 0, sizeof(Desc));
    hr = IDXGISwapChain2_GetDesc1(SwapChain, &Desc);
    ok(hr == S_OK, "GetDesc1 returned %08lx\n", hr);
    ok(Desc.Flags == Flags, "flags %x, expected %x\n", Desc.Flags, Flags);
    Object = IDXGISwapChain2_GetFrameLatencyWaitableObject(SwapChain);
    ok(!Object == !Flags, "flags %x: object %p\n", Flags, Object);
    if (Flags)
    {
        CheckLatency(SwapChain, 1);
    }
    else
    {
        hr = IDXGISwapChain2_GetMaximumFrameLatency(SwapChain, &Latency);
        ok(hr == DXGI_ERROR_INVALID_CALL, "GetMaximumFrameLatency returned %08lx\n", hr);
        ok(Latency == 0xdeadbeef, "latency %u\n", Latency);
    }
    if (Object)
        CheckFrames(Object, 1);
    hr = IDXGISwapChain2_SetMaximumFrameLatency(SwapChain, 2);
    ok(hr == (Flags ? S_OK : DXGI_ERROR_INVALID_CALL), "SetMaximumFrameLatency returned %08lx\n", hr);
    if (Object)
        CheckFrames(Object, 1);
    for (i = 0; i < 2; i++)
    {
        hr = IDXGISwapChain2_Present(SwapChain, 0, 0);
        ok(hr == S_OK, "Present returned %08lx\n", hr);
        if (Object)
            CheckFrames(Object, 1);
    }
    hr = IDXGISwapChain2_ResizeBuffers(SwapChain, 2, 32, 32, DXGI_FORMAT_UNKNOWN, Flags ^ WAITABLE);
    ok(hr == E_INVALIDARG, "ResizeBuffers returned %08lx\n", hr);
    hr = IDXGISwapChain2_ResizeBuffers(SwapChain, 2, 32, 32, DXGI_FORMAT_UNKNOWN, Flags);
    ok(hr == S_OK, "ResizeBuffers returned %08lx\n", hr);
    if (Object)
        CloseHandle(Object);
    FreeChain(SwapChain);
}

START_TEST(FrameLatencyObject)
{
    WNDCLASSW Class = { 0 };
    HRESULT hr;

    if (!(g_Device = CreateD3D11Device()))
    {
        skip("no Direct3D 11 device\n");
        return;
    }
    ID3D11Device_GetImmediateContext(g_Device, &g_Context);
    hr = CreateDXGIFactory1(&IID_IDXGIFactory2, (void **)&g_Factory);
    ok(hr == S_OK, "CreateDXGIFactory1 returned %08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        Class.lpfnWndProc = DefWindowProcW;
        Class.hInstance = GetModuleHandleW(NULL);
        Class.lpszClassName = L"FrameLatencyObjectTest";
        RegisterClassW(&Class);
        g_Window = CreateWindowExW(WS_EX_TOPMOST, Class.lpszClassName, L"", WS_POPUP | WS_VISIBLE, ORIGIN, ORIGIN,
                                   SIZEPX, SIZEPX, NULL, NULL, Class.hInstance, NULL);
        ok(g_Window != NULL, "no window\n");
        Pump(100);
        TestWithout();
        TestPicture();
        TestFrames(DXGI_SWAP_EFFECT_FLIP_DISCARD);
        TestFrames(DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL);
        TestComposition(DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, 0);
        TestComposition(DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, WAITABLE);
        TestComposition(DXGI_SWAP_EFFECT_FLIP_DISCARD, WAITABLE);
        DestroyWindow(g_Window);
        IDXGIFactory2_Release(g_Factory);
    }
    ID3D11DeviceContext_Release(g_Context);
    ID3D11Device_Release(g_Device);
}
