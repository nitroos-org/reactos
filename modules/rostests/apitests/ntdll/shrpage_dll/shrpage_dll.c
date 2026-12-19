/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.0-or-later (https://spdx.org/licenses/LGPL-2.0-or-later)
 * PURPOSE:     DLL with a writable shared section of 17 pages, for the page-out of written shared image pages
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>

#define SHRPAGE_PAGES 17

#ifdef __GNUC__
/* Data, writable, shared (gas flags), initialized: its pages come from the file */
extern unsigned char ShrPageData[] __asm__("ShrPageData");
__asm__(".section .kshr, \"dws\"\n"
        ".balign 4096\n"
        ".globl ShrPageData\n"
        "ShrPageData:\n"
        ".fill 17408, 4, 0x6b736872\n"
        ".text\n");
#else
#pragma section(".kshr", read, write, shared)
__declspec(allocate(".kshr")) __declspec(align(4096)) unsigned char ShrPageData[SHRPAGE_PAGES * 4096] = { 0x72 };
#endif

__declspec(dllexport) unsigned char *ShrPagePointer = ShrPageData;

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE hinstDLL,
    _In_ DWORD fdwReason,
    _In_ LPVOID lpvReserved)
{
    return TRUE;
}
