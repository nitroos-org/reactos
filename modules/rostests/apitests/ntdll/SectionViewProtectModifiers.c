/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     VirtualProtect with PAGE_NOCACHE or PAGE_WRITECOMBINE on a page of a data file view, a copy view
 *              and an image view fails with ERROR_INVALID_PARAMETER and leaves the protection as it was
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define VIEW_PAGES  2

/* Measured on Windows 10 x64: every one of these fails with ERROR_INVALID_PARAMETER on every view below */
static const ULONG Modified[] =
{
    PAGE_READWRITE | PAGE_NOCACHE,
    PAGE_READONLY | PAGE_NOCACHE,
    PAGE_READWRITE | PAGE_WRITECOMBINE,
    PAGE_WRITECOPY | PAGE_NOCACHE,
    PAGE_NOACCESS | PAGE_NOCACHE,
};

static void CheckPage(PUCHAR Page, ULONG Type, const char *What)
{
    MEMORY_BASIC_INFORMATION Before, After;
    DWORD Old;
    BOOL Ret;
    ULONG i;

    /* The page is in memory */
    (void)*(volatile UCHAR *)Page;

    ok(VirtualQuery(Page, &Before, sizeof(Before)) == sizeof(Before), "%s: VirtualQuery failed %lu\n", What,
       GetLastError());
    ok(Before.Type == Type, "%s: type 0x%lx\n", What, Before.Type);
    trace("%s: protection 0x%lx\n", What, Before.Protect);

    for (i = 0; i < _countof(Modified); i++)
    {
        Old = 0xdead;
        SetLastError(0xdeadbeef);
        Ret = VirtualProtect(Page, PAGE_SIZE, Modified[i], &Old);
        ok(!Ret, "%s, 0x%lx: VirtualProtect succeeded\n", What, Modified[i]);
        ok(GetLastError() == ERROR_INVALID_PARAMETER, "%s, 0x%lx: error %lu\n", What, Modified[i], GetLastError());
        ok(VirtualQuery(Page, &After, sizeof(After)) == sizeof(After), "%s: VirtualQuery failed %lu\n", What,
           GetLastError());
        ok(After.Protect == Before.Protect, "%s, 0x%lx: protection 0x%lx, was 0x%lx\n", What, Modified[i],
           After.Protect, Before.Protect);
        ok(After.Type == Type, "%s, 0x%lx: type 0x%lx\n", What, Modified[i], After.Type);

        /* Where the call was taken, put the page back for the next value */
        if (Ret)
            VirtualProtect(Page, PAGE_SIZE, Before.Protect, &Old);
    }
}

static void CheckFileViews(void)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    UCHAR Data[VIEW_PAGES * PAGE_SIZE];
    HANDLE File, Mapping;
    PUCHAR View;
    DWORD Written;

    GetTempPathW(_countof(Dir), Dir);
    GetTempFileNameW(Dir, L"svm", 0, Path);
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFile failed %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    memset(Data, 0x3c, sizeof(Data));
    ok(WriteFile(File, Data, sizeof(Data), &Written, NULL) && Written == sizeof(Data), "WriteFile failed %lu\n",
       GetLastError());

    /* A data file view mapped for write */
    Mapping = CreateFileMappingW(File, NULL, PAGE_READWRITE, 0, 0, NULL);
    ok(Mapping != NULL, "CreateFileMapping(PAGE_READWRITE) failed %lu\n", GetLastError());
    if (Mapping)
    {
        View = MapViewOfFile(Mapping, FILE_MAP_WRITE, 0, 0, 0);
        ok(View != NULL, "MapViewOfFile(FILE_MAP_WRITE) failed %lu\n", GetLastError());
        if (View)
        {
            CheckPage(View + PAGE_SIZE, MEM_MAPPED, "data file view");
            UnmapViewOfFile(View);
        }
        CloseHandle(Mapping);
    }

    /* A copy view of a PAGE_WRITECOPY mapping */
    Mapping = CreateFileMappingW(File, NULL, PAGE_WRITECOPY, 0, 0, NULL);
    ok(Mapping != NULL, "CreateFileMapping(PAGE_WRITECOPY) failed %lu\n", GetLastError());
    if (Mapping)
    {
        View = MapViewOfFile(Mapping, FILE_MAP_COPY, 0, 0, 0);
        ok(View != NULL, "MapViewOfFile(FILE_MAP_COPY) failed %lu\n", GetLastError());
        if (View)
        {
            CheckPage(View + PAGE_SIZE, MEM_MAPPED, "copy view");
            UnmapViewOfFile(View);
        }
        CloseHandle(Mapping);
    }

    CloseHandle(File);
}

/* A second image view of the test program's own file: nothing runs in it */
static void CheckImageView(void)
{
    WCHAR Path[MAX_PATH];
    HANDLE File, Section;
    PVOID View = NULL;
    SIZE_T Size = 0;
    PIMAGE_NT_HEADERS Nt;
    PIMAGE_SECTION_HEADER Header;
    NTSTATUS Status;
    BOOLEAN SeenData = FALSE, SeenRdata = FALSE;
    ULONG i;

    ok(GetModuleFileNameW(NULL, Path, _countof(Path)) != 0, "GetModuleFileName failed %lu\n", GetLastError());
    File = CreateFileW(Path, GENERIC_READ | GENERIC_EXECUTE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFile of the test program failed %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, NULL, PAGE_EXECUTE_READ, SEC_IMAGE, File);
    ok(NT_SUCCESS(Status), "NtCreateSection(SEC_IMAGE) 0x%lx\n", Status);
    if (!NT_SUCCESS(Status))
    {
        CloseHandle(File);
        return;
    }
    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &View, 0, 0, NULL, &Size, ViewUnmap, 0,
                                PAGE_READWRITE);
    ok(NT_SUCCESS(Status), "NtMapViewOfSection 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        Nt = RtlImageNtHeader(View);
        ok(Nt != NULL, "no NT headers\n");
        if (Nt)
        {
            Header = IMAGE_FIRST_SECTION(Nt);
            for (i = 0; i < Nt->FileHeader.NumberOfSections; i++, Header++)
            {
                if (!SeenData && !memcmp(Header->Name, ".data\0\0\0", 8))
                {
                    CheckPage((PUCHAR)View + Header->VirtualAddress, MEM_IMAGE, "image view .data");
                    SeenData = TRUE;
                }
                else if (!SeenRdata && !memcmp(Header->Name, ".rdata\0\0", 8))
                {
                    CheckPage((PUCHAR)View + Header->VirtualAddress, MEM_IMAGE, "image view .rdata");
                    SeenRdata = TRUE;
                }
            }
            ok(SeenData, "the test program has no .data section\n");
            if (!SeenRdata)
                skip("the test program has no .rdata section\n");
        }
        NtUnmapViewOfSection(NtCurrentProcess(), View);
    }
    NtClose(Section);
    CloseHandle(File);
}

START_TEST(SectionViewProtectModifiers)
{
    CheckFileViews();
    CheckImageView();
}
