/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Entry points that programs hook start with a hot-patch prologue
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* A program that hooks a function writes a 5-byte jump over its first instructions and copies whole instructions
 * into a trampoline. That fails when the first bytes are a short tail call (a jump relative to its own address, or a
 * register load followed by it): the sandbox of a PDF reader crashed in SelectClipRgn so. These entry points start
 * with the hot-patch prologue the compiler makes for DECLSPEC_HOTPATCH: on x64 "lea rsp,[rsp+0]" (8 bytes), on x86
 * "mov edi,edi; push ebp; mov ebp,esp". */

static void
TestEntry(PCSTR pszName)
{
#if defined(_M_AMD64)
    static const BYTE Prologue[] = { 0x48, 0x8d, 0xa4, 0x24, 0x00, 0x00, 0x00, 0x00 };
#elif defined(_M_IX86)
    static const BYTE Prologue[] = { 0x8b, 0xff, 0x55, 0x8b, 0xec };
#else
    static const BYTE Prologue[] = { 0 };
    skip("no prologue known for this architecture\n");
    return;
#endif
    HMODULE hGdi = GetModuleHandleW(L"gdi32.dll");
    const BYTE *pEntry = (const BYTE *)GetProcAddress(hGdi, pszName);

    ok(pEntry != NULL, "%s not found\n", pszName);
    if (!pEntry)
        return;
    ok(memcmp(pEntry, Prologue, sizeof(Prologue)) == 0,
       "%s starts with %02x %02x %02x %02x %02x %02x, not the hot-patch prologue\n", pszName,
       pEntry[0], pEntry[1], pEntry[2], pEntry[3], pEntry[4], pEntry[5]);
}

START_TEST(HotPatchEntry)
{
    TestEntry("SelectClipRgn");
    TestEntry("SetWorldTransform");
}
