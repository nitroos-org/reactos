/* SPDX-License-Identifier: MIT */
/*
 * PROJECT:     ReactOS Intel Graphics Mode-Setting Miniport Driver
 * PURPOSE:     What the kernel and the boot loader tell about this start
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Origin: new code.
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
 * A file that includes miniport.h cannot include ntddk.h.
 */

#include <ntddk.h>

extern NTSYSAPI ULONG InitSafeBootMode;

BOOLEAN
NTAPI
IgfxIsSafeMode(VOID)
{
    return InitSafeBootMode != 0;
}

/*
 * Finds the video memory in the configuration data of a display controller: a
 * CM_FULL_RESOURCE_DESCRIPTOR whose first memory descriptor is that memory.
 */
BOOLEAN
NTAPI
IgfxFindVideoMemory(
    _In_reads_bytes_opt_(Length) const VOID *Data,
    _In_ ULONG Length,
    _Out_ PULONGLONG Address)
{
    const CM_FULL_RESOURCE_DESCRIPTOR *Full = Data;
    const CM_PARTIAL_RESOURCE_DESCRIPTOR *Descriptor;
    ULONG Offset = FIELD_OFFSET(CM_FULL_RESOURCE_DESCRIPTOR, PartialResourceList.PartialDescriptors), i;

    *Address = 0;
    if (!Full || Length < Offset)
        return FALSE;

    Descriptor = Full->PartialResourceList.PartialDescriptors;
    for (i = 0; i < Full->PartialResourceList.Count && Length - Offset >= sizeof(*Descriptor); i++, Descriptor++)
    {
        if (Descriptor->Type == CmResourceTypeMemory)
        {
            *Address = Descriptor->u.Memory.Start.QuadPart;
            return *Address != 0;
        }
        /* The data of this one follows it, and it is the last */
        if (Descriptor->Type == CmResourceTypeDeviceSpecific)
            break;
        Offset += sizeof(*Descriptor);
    }
    return FALSE;
}
