/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.0-or-later (https://spdx.org/licenses/LGPL-2.0-or-later)
 * PURPOSE:     DLL with a read-only section marked IMAGE_SCN_MEM_NOT_CACHED and a pointer that needs a relocation
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>

#ifdef __GNUC__
/* A read-only data section; the build sets IMAGE_SCN_MEM_NOT_CACHED on it afterwards (pefixup) */
extern const int NotCachedValues[4] __asm__("NotCachedValues");
__asm__(".section .rnc, \"dr\"\n"
        ".globl NotCachedValues\n"
        "NotCachedValues:\n"
        ".long 0x4e43a001, 0x4e43a002, 0x4e43a003, 0x4e43a004\n"
        ".text\n");
#else
#pragma section(".rnc", read, nocache)
__declspec(allocate(".rnc")) const int NotCachedValues[4] = { 0x4e43a001, 0x4e43a002, 0x4e43a003, 0x4e43a004 };
#endif

/* In .data: holds an absolute address, so it is fixed up when the image is relocated */
__declspec(dllexport) const int *NotCachedPointer = NotCachedValues;

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE hinstDLL,
    _In_ DWORD fdwReason,
    _In_ LPVOID lpvReserved)
{
    return TRUE;
}
