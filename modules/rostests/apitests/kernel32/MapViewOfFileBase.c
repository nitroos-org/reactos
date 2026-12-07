/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     MapViewOfFileEx and the other calls that take a base address: every 64 KB boundary is a valid base
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows Server 2022 (measured, 64-bit and 32-bit callers) maps a view of a file or of the paging file at any
 * address that is a multiple of 64 KB that is free, ERROR_MAPPED_ALIGNMENT (1132) for one that is not, and
 * ERROR_INVALID_ADDRESS (487) for a range that is in use. In a 32-bit program on 64-bit ReactOS a base that
 * was not also a multiple of 128 KB was refused with ERROR_INVALID_PARAMETER. Built as a 32-bit program as well
 * (the 32-bit WoW64 selection of the kernel32 tests).
 */

#include "precomp.h"

#define GRANULE 0x10000

typedef PVOID (WINAPI *FN_VirtualAlloc2)(HANDLE, PVOID, SIZE_T, ULONG, ULONG, MEM_EXTENDED_PARAMETER *, ULONG);
typedef PVOID (WINAPI *FN_MapViewOfFile3)(HANDLE, HANDLE, PVOID, ULONG64, SIZE_T, ULONG, ULONG, MEM_EXTENDED_PARAMETER *, ULONG);
typedef BOOL (WINAPI *FN_UnmapViewOfFile2)(HANDLE, PVOID, ULONG);

static FN_VirtualAlloc2 pVirtualAlloc2;
static FN_MapViewOfFile3 pMapViewOfFile3;
static FN_UnmapViewOfFile2 pUnmapViewOfFile2;

/* The first 128 KB boundary of a free range of 16 granules */
static PUCHAR
FindHole(void)
{
    PUCHAR Ptr = VirtualAlloc(NULL, 24 * GRANULE, MEM_RESERVE, PAGE_NOACCESS);

    if (!Ptr)
        return NULL;
    VirtualFree(Ptr, 0, MEM_RELEASE);
    return (PUCHAR)(((ULONG_PTR)Ptr + 0x1FFFF) & ~(ULONG_PTR)0x1FFFF);
}

static void
TestSection(HANDLE Section, PCSTR What)
{
    PUCHAR Hole = FindHole(), View;
    ULONG i;

    if (!Hole)
    {
        skip("%s: no free address range\n", What);
        return;
    }

    for (i = 0; i < 8; i++)
    {
        PUCHAR Base = Hole + i * GRANULE;

        SetLastError(0xDEADBEEF);
        View = MapViewOfFileEx(Section, FILE_MAP_WRITE, 0, 0, GRANULE, Base);
        ok(View == Base, "%s: MapViewOfFileEx at %p returned %p, error %lu\n", What, Base, View, GetLastError());
        if (View)
        {
            View[0] = 1;
            ok(UnmapViewOfFile(View), "%s: UnmapViewOfFile failed\n", What);
        }

        /* the whole section, and a read-only view */
        SetLastError(0xDEADBEEF);
        View = MapViewOfFileEx(Section, FILE_MAP_READ, 0, 0, 0, Base);
        ok(View == Base, "%s: read-only MapViewOfFileEx at %p returned %p, error %lu\n", What, Base, View, GetLastError());
        if (View)
            UnmapViewOfFile(View);
    }

    /* an address that is not a multiple of 64 KB */
    SetLastError(0xDEADBEEF);
    View = MapViewOfFileEx(Section, FILE_MAP_WRITE, 0, 0, GRANULE, Hole + GRANULE + 0x1000);
    ok(View == NULL && GetLastError() == ERROR_MAPPED_ALIGNMENT, "%s: unaligned base: %p, error %lu\n",
       What, View, GetLastError());
    if (View)
        UnmapViewOfFile(View);

    /* a range that is in use, at an odd and at an even 64 KB boundary */
    for (i = 1; i < 3; i++)
    {
        PUCHAR Base = Hole + i * GRANULE;
        PUCHAR First = MapViewOfFileEx(Section, FILE_MAP_WRITE, 0, 0, GRANULE, Base);

        ok(First == Base, "%s: first view at %p: %p\n", What, Base, First);
        if (First)
        {
            SetLastError(0xDEADBEEF);
            View = MapViewOfFileEx(Section, FILE_MAP_WRITE, 0, 0, GRANULE, Base);
            ok(View == NULL && GetLastError() == ERROR_INVALID_ADDRESS, "%s: base in use: %p, error %lu\n",
               What, View, GetLastError());
            if (View)
                UnmapViewOfFile(View);
            UnmapViewOfFile(First);
        }
    }

    /* the other calls that name a base: reserve and commit, VirtualAlloc2, MapViewOfFile3 */
    for (i = 0; i < 4; i++)
    {
        PUCHAR Base = Hole + (8 + i) * GRANULE;
        PVOID Ptr;

        Ptr = VirtualAlloc(Base, GRANULE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        ok(Ptr == Base, "%s: VirtualAlloc at %p returned %p, error %lu\n", What, Base, Ptr, GetLastError());
        if (Ptr)
            VirtualFree(Ptr, 0, MEM_RELEASE);

        if (pVirtualAlloc2)
        {
            Ptr = pVirtualAlloc2(NULL, Base, GRANULE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE, NULL, 0);
            ok(Ptr == Base, "%s: VirtualAlloc2 at %p returned %p, error %lu\n", What, Base, Ptr, GetLastError());
            if (Ptr)
                VirtualFree(Ptr, 0, MEM_RELEASE);
        }

        if (pMapViewOfFile3)
        {
            Ptr = pMapViewOfFile3(Section, NULL, Base, 0, GRANULE, 0, PAGE_READWRITE, NULL, 0);
            ok(Ptr == Base, "%s: MapViewOfFile3 at %p returned %p, error %lu\n", What, Base, Ptr, GetLastError());
            if (Ptr)
            {
                if (pUnmapViewOfFile2)
                    pUnmapViewOfFile2(NULL, Ptr, 0);
                else
                    UnmapViewOfFile(Ptr);
            }
        }
    }
}

START_TEST(MapViewOfFileBase)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    HANDLE File, Section;
    static UCHAR Data[2 * GRANULE];
    DWORD Written;
    HMODULE Kernelbase = GetModuleHandleW(L"kernelbase.dll");

    if (Kernelbase)
    {
        pVirtualAlloc2 = (PVOID)GetProcAddress(Kernelbase, "VirtualAlloc2");
        pMapViewOfFile3 = (PVOID)GetProcAddress(Kernelbase, "MapViewOfFile3");
        pUnmapViewOfFile2 = (PVOID)GetProcAddress(Kernelbase, "UnmapViewOfFile2");
    }

    Section = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 2 * GRANULE, NULL);
    ok(Section != NULL, "CreateFileMapping of the paging file failed: %lu\n", GetLastError());
    if (Section)
    {
        TestSection(Section, "paging file");
        CloseHandle(Section);
    }

    GetTempPathW(RTL_NUMBER_OF(Dir), Dir);
    GetTempFileNameW(Dir, L"mvb", 0, Path);
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFile failed: %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    WriteFile(File, Data, sizeof(Data), &Written, NULL);
    Section = CreateFileMappingW(File, NULL, PAGE_READWRITE, 0, 0, NULL);
    ok(Section != NULL, "CreateFileMapping of the file failed: %lu\n", GetLastError());
    if (Section)
    {
        TestSection(Section, "file");
        CloseHandle(Section);
    }
    CloseHandle(File);
}
