/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.0-or-later (https://spdx.org/licenses/LGPL-2.0-or-later)
 * PURPOSE:     A DLL with a read-only section marked IMAGE_SCN_MEM_NOT_CACHED loads at a base other than its
 *              preferred one, and its data reads back
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * After the relocation the loader restores the declared protection of the read-only sections. A protection change
 * of an image view does not take PAGE_NOCACHE (Windows 10, measured: ERROR_INVALID_PARAMETER), so the restore must
 * not ask for it, or the DLL fails to load.
 */

#include "precomp.h"

#include <winuser.h>

#define NOTCACHED_DLL_ID 109

static BOOL ExtractDll(PCWSTR Path)
{
    HRSRC hRsrc = FindResourceW(NULL, MAKEINTRESOURCEW(NOTCACHED_DLL_ID), (PCWSTR)RT_RCDATA);
    HGLOBAL hGlobal = hRsrc ? LoadResource(NULL, hRsrc) : NULL;
    PVOID Data = hGlobal ? LockResource(hGlobal) : NULL;
    DWORD Size = hRsrc ? SizeofResource(NULL, hRsrc) : 0, Written = 0;
    HANDLE hFile;
    BOOL Ret;

    if (!Data)
        return FALSE;
    hFile = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    Ret = WriteFile(hFile, Data, Size, &Written, NULL) && Written == Size;
    CloseHandle(hFile);
    return Ret;
}

START_TEST(LdrRelocateNotCached)
{
    WCHAR Path[MAX_PATH];
    PIMAGE_NT_HEADERS NtHeaders;
    PIMAGE_SECTION_HEADER Section;
    HRSRC hRsrc;
    PVOID Resource, Reserved, ImageBase;
    SIZE_T ImageSize;
    HMODULE hMod;
    const int * const *Pointer;
    BOOLEAN FoundNotCached = FALSE;
    ULONG i;

    hRsrc = FindResourceW(NULL, MAKEINTRESOURCEW(NOTCACHED_DLL_ID), (PCWSTR)RT_RCDATA);
    ok(hRsrc != NULL, "notcached_dll.dll is not embedded\n");
    if (!hRsrc)
        return;
    Resource = LockResource(LoadResource(NULL, hRsrc));
    NtHeaders = RtlImageNtHeader(Resource);
    ok(NtHeaders != NULL, "No NT headers in the embedded DLL\n");
    if (!NtHeaders)
        return;
    ImageBase = (PVOID)(ULONG_PTR)NtHeaders->OptionalHeader.ImageBase;
    ImageSize = NtHeaders->OptionalHeader.SizeOfImage;

    /* The point of the test: a read-only section with data and IMAGE_SCN_MEM_NOT_CACHED */
    Section = IMAGE_FIRST_SECTION(NtHeaders);
    for (i = 0; i < NtHeaders->FileHeader.NumberOfSections; i++, Section++)
    {
        if ((Section->Characteristics & IMAGE_SCN_MEM_NOT_CACHED) && Section->SizeOfRawData &&
            !(Section->Characteristics & (IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_SHARED)))
            FoundNotCached = TRUE;
    }
    ok(FoundNotCached, "The embedded DLL has no read-only section marked not cached\n");
    if (!FoundNotCached)
        return;

    GetTempPathW(_countof(Path), Path);
    wcscat(Path, L"notcached_dll.dll");
    ok(ExtractDll(Path), "Could not write %ls\n", Path);

    /* Take the preferred base, so that the loader has to relocate the image */
    Reserved = VirtualAlloc(ImageBase, ImageSize, MEM_RESERVE, PAGE_NOACCESS);
    ok(Reserved != NULL, "Could not reserve the preferred base %p, error %lu\n", ImageBase, GetLastError());

    SetLastError(0xdeadbeef);
    hMod = LoadLibraryW(Path);
    ok(hMod != NULL, "LoadLibrary failed with %lu\n", GetLastError());
    if (hMod)
    {
        ok(hMod != ImageBase, "Loaded at the reserved base %p\n", hMod);
        Pointer = (const int * const *)GetProcAddress(hMod, "NotCachedPointer");
        ok(Pointer != NULL, "NotCachedPointer not exported\n");
        if (Pointer)
        {
            ok((ULONG_PTR)*Pointer >= (ULONG_PTR)hMod && (ULONG_PTR)*Pointer < (ULONG_PTR)hMod + ImageSize,
               "Pointer %p was not relocated (module at %p)\n", *Pointer, hMod);
            if ((ULONG_PTR)*Pointer >= (ULONG_PTR)hMod && (ULONG_PTR)*Pointer < (ULONG_PTR)hMod + ImageSize)
            {
                for (i = 0; i < 4; i++)
                    ok((*Pointer)[i] == (int)(0x4e43a001 + i), "Value %lu is 0x%x\n", i, (*Pointer)[i]);
            }
        }
        FreeLibrary(hMod);
    }
    if (Reserved)
        VirtualFree(Reserved, 0, MEM_RELEASE);
    DeleteFileW(Path);
}
