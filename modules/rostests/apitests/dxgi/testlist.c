/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_CreateSwapChainForComposition(void);
extern void func_D3D11StencilRefOption(void);
extern void func_DeviceWindowPumped(void);
extern void func_EnumWarpAdapter(void);
extern void func_FrameLatencyObject(void);
extern void func_LayeredChildFlip(void);
extern void func_PresentDirtyRects(void);
extern void func_SharedResource(void);
extern void func_SharedResourceChild(void);

const struct test winetest_testlist[] =
{
    { "CreateSwapChainForComposition", func_CreateSwapChainForComposition },
    { "D3D11StencilRefOption", func_D3D11StencilRefOption },
    { "DeviceWindowPumped", func_DeviceWindowPumped },
    { "EnumWarpAdapter", func_EnumWarpAdapter },
    { "FrameLatencyObject", func_FrameLatencyObject },
    { "LayeredChildFlip", func_LayeredChildFlip },
    { "PresentDirtyRects", func_PresentDirtyRects },
    { "SharedResource", func_SharedResource },
    { "SharedResourceChild", func_SharedResourceChild },

    { 0, 0 }
};
