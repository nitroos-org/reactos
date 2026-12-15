/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Regions of file and image views after sequences of protection changes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* Region coverage: the regions VirtualQuery reports tile the view exactly once and carry the protection last set */
static void CheckViewCoverage(PUCHAR Base, SIZE_T ViewSize, const ULONG *Model, const char *What, ULONG Step)
{
    PUCHAR Address = Base;
    MEMORY_BASIC_INFORMATION Mbi;
    SIZE_T Sum = 0, Page;

    while (Address < Base + ViewSize)
    {
        if (VirtualQuery(Address, &Mbi, sizeof(Mbi)) != sizeof(Mbi))
        {
            ok(0, "%s step %lu: VirtualQuery(%p) failed %lu\n", What, Step, Address, GetLastError());
            return;
        }
        if (Mbi.BaseAddress != Address || Mbi.RegionSize == 0 || (Mbi.RegionSize & (PAGE_SIZE - 1)) ||
            Address + Mbi.RegionSize > Base + ViewSize)
        {
            ok(0, "%s step %lu: region at %p: base %p size 0x%lx, view 0x%lx\n", What, Step, Address,
               Mbi.BaseAddress, (ULONG)Mbi.RegionSize, (ULONG)ViewSize);
            return;
        }
        for (Page = 0; Page < Mbi.RegionSize; Page += PAGE_SIZE)
        {
            ULONG Index = (ULONG)((Address + Page - Base) / PAGE_SIZE);
            if (Mbi.Protect != Model[Index])
            {
                ok(0, "%s step %lu: page %lu protect 0x%lx, expected 0x%lx\n", What, Step, Index, Mbi.Protect, Model[Index]);
                return;
            }
        }
        Sum += Mbi.RegionSize;
        Address += Mbi.RegionSize;
    }
    ok(Sum == ViewSize, "%s step %lu: regions add up to 0x%lx, view is 0x%lx\n", What, Step, (ULONG)Sum, (ULONG)ViewSize);
}

static void ReadModel(PUCHAR Base, SIZE_T ViewSize, ULONG *Model)
{
    ULONG i;
    MEMORY_BASIC_INFORMATION Mbi;

    for (i = 0; i < ViewSize / PAGE_SIZE; i++)
    {
        if (VirtualQuery(Base + i * PAGE_SIZE, &Mbi, sizeof(Mbi)) != sizeof(Mbi)) Model[i] = 0xFFFFFFFF;
        else Model[i] = Mbi.Protect;
    }
}

static void ProtectSequence(PUCHAR Base, SIZE_T ViewSize,
                            const ULONG *Choices, ULONG ChoiceCount, BOOLEAN CheckData, const char *What)
{
    ULONG Pages = (ULONG)(ViewSize / PAGE_SIZE);
    ULONG Model[256];
    ULONG Seed = 12345, Step, i, First, Count, Protect, Old;
    BOOL Ret;

    ok(Pages <= _countof(Model), "too many pages\n");
    if (Pages > _countof(Model)) return;
    if (CheckData)
    {
        for (i = 0; i < Pages; i++) Base[i * PAGE_SIZE] = (UCHAR)(i + 1);
    }
    ReadModel(Base, ViewSize, Model);
    CheckViewCoverage(Base, ViewSize, Model, What, 0);

    for (Step = 1; Step <= 300; Step++)
    {
        Seed = Seed * 1103515245 + 12345;
        First = (Seed >> 16) % Pages;
        Seed = Seed * 1103515245 + 12345;
        Count = 1 + ((Seed >> 16) % (Pages - First));
        Seed = Seed * 1103515245 + 12345;
        Protect = Choices[(Seed >> 16) % ChoiceCount];

        Old = 0;
        Ret = VirtualProtect(Base + First * PAGE_SIZE, Count * PAGE_SIZE, Protect, &Old);
        ok(Ret, "%s step %lu: VirtualProtect(%lu pages from %lu, 0x%lx) failed %lu\n", What, Step, Count, First, Protect, GetLastError());
        if (!Ret) return;
        ok(Old == Model[First], "%s step %lu: old protection 0x%lx, expected 0x%lx\n", What, Step, Old, Model[First]);
        for (i = First; i < First + Count; i++)
            Model[i] = Protect;
        CheckViewCoverage(Base, ViewSize, Model, What, Step);
    }

    if (CheckData)
    {
        Ret = VirtualProtect(Base, ViewSize, PAGE_READWRITE, &Old);
        ok(Ret, "%s: restore failed %lu\n", What, GetLastError());
        for (i = 0; Ret && i < Pages; i++)
            ok(Base[i * PAGE_SIZE] == (UCHAR)(i + 1), "%s: page %lu holds 0x%x\n", What, i, Base[i * PAGE_SIZE]);
    }
}


static PUCHAR MapTempFile(HANDLE *File, HANDLE *Mapping, ULONG Pages)
{
    WCHAR Path[MAX_PATH], Name[MAX_PATH];
    PUCHAR View;

    *Mapping = NULL;
    GetTempPathW(_countof(Path), Path);
    GetTempFileNameW(Path, L"svr", 0, Name);
    *File = CreateFileW(Name, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(*File != INVALID_HANDLE_VALUE, "CreateFile failed %lu\n", GetLastError());
    if (*File == INVALID_HANDLE_VALUE)
        return NULL;
    *Mapping = CreateFileMappingW(*File, NULL, PAGE_READWRITE, 0, Pages * PAGE_SIZE, NULL);
    ok(*Mapping != NULL, "CreateFileMapping failed %lu\n", GetLastError());
    if (!*Mapping)
        return NULL;
    View = MapViewOfFile(*Mapping, FILE_MAP_WRITE, 0, 0, 0);
    ok(View != NULL, "MapViewOfFile failed %lu\n", GetLastError());
    return View;
}

START_TEST(SectionViewRegionsStep)
{
    HANDLE File, Mapping;
    PUCHAR View;
    ULONG Model[8], Old, i;

    View = MapTempFile(&File, &Mapping, 8);
    if (!View)
        return;
    for (i = 0; i < 8; i++) Model[i] = PAGE_READWRITE;
    CheckViewCoverage(View, 8 * PAGE_SIZE, Model, "start", 0);

    /* Pages 2..5 read-only */
    ok(VirtualProtect(View + 2 * PAGE_SIZE, 4 * PAGE_SIZE, PAGE_READONLY, &Old), "protect failed %lu\n", GetLastError());
    for (i = 2; i < 6; i++) Model[i] = PAGE_READONLY;
    CheckViewCoverage(View, 8 * PAGE_SIZE, Model, "ro", 1);

    /* Read-only again from inside that region, running on into the next one */
    ok(VirtualProtect(View + 4 * PAGE_SIZE, 3 * PAGE_SIZE, PAGE_READONLY, &Old), "protect failed %lu\n", GetLastError());
    ok(Old == PAGE_READONLY, "old protection 0x%lx\n", Old);
    Model[6] = PAGE_READONLY;
    CheckViewCoverage(View, 8 * PAGE_SIZE, Model, "inside", 2);

    ok(VirtualProtect(View + 1 * PAGE_SIZE, 7 * PAGE_SIZE, PAGE_READWRITE, &Old), "protect failed %lu\n", GetLastError());
    for (i = 1; i < 8; i++) Model[i] = PAGE_READWRITE;
    CheckViewCoverage(View, 8 * PAGE_SIZE, Model, "all", 3);

    UnmapViewOfFile(View);
    CloseHandle(Mapping);
    CloseHandle(File);
}

START_TEST(SectionViewRegionsFile)
{
    static const ULONG DataChoices[] = { PAGE_NOACCESS, PAGE_READONLY, PAGE_READWRITE };
    HANDLE File, Mapping;
    PUCHAR View;

    View = MapTempFile(&File, &Mapping, 32);
    if (!View)
        return;
    ProtectSequence(View, 32 * PAGE_SIZE, DataChoices, _countof(DataChoices), TRUE, "file view");
    UnmapViewOfFile(View);
    CloseHandle(Mapping);
    CloseHandle(File);
}

/* The pages of one image allocation, however many regions they form */
START_TEST(SectionViewRegionsImage)
{
    static const ULONG ImageChoices[] = { PAGE_READONLY, PAGE_EXECUTE_READ };
    MEMORY_BASIC_INFORMATION Mbi;
    SIZE_T ImageSize = 0;
    PUCHAR Address, View;
    HMODULE Image;

    Image = LoadLibraryExW(L"version.dll", NULL, DONT_RESOLVE_DLL_REFERENCES);
    if (!Image)
    {
        skip("version.dll not loaded: %lu\n", GetLastError());
        return;
    }
    View = Address = (PUCHAR)((ULONG_PTR)Image & ~(ULONG_PTR)0xFFFF);
    while (VirtualQuery(Address, &Mbi, sizeof(Mbi)) == sizeof(Mbi) && Mbi.AllocationBase == View)
    {
        ImageSize += Mbi.RegionSize;
        Address += Mbi.RegionSize;
    }
    ok(ImageSize != 0, "image has no regions\n");
    if (ImageSize)
        ProtectSequence(View, ImageSize, ImageChoices, _countof(ImageChoices), FALSE, "image view");
    FreeLibrary(Image);
}
