/* SPDX-License-Identifier: MIT */
/*
 * PROJECT:     ReactOS Intel Graphics Mode-Setting Miniport Driver
 * PURPOSE:     Identification of the platform controller hub
 * COPYRIGHT:   Copyright (c) 2019 Intel Corporation
 *              Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Origin: Linux 6.12.63, drivers/gpu/drm/i915/soc/intel_pch.c (which device tells the hub).
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 *
 * The video port reads only the configuration space of the graphics device,
 * and a file that includes miniport.h cannot include ntddk.h.
 */

#include <ntddk.h>

USHORT
NTAPI
IgfxReadPchId(VOID)
{
    PCI_SLOT_NUMBER Slot;
    USHORT Ids[2];

    /* The LPC bridge of the hub is always bus 0, device 31, function 0 */
    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = 31;
    if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, Ids, 0, sizeof(Ids)) != sizeof(Ids) ||
        Ids[0] != 0x8086)
    {
        return 0;
    }
    return Ids[1];
}
