/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     VirtualProtect of a range that begins before a view of a section
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The range [a free page, the first page of a view] overlaps the view only. VirtualProtect must refuse it (the
 * range does not lie in one allocation) and leave the view as it was; the kernel must not look for the start
 * address in the view. Views of a file and of the paging file are kept by different code in the kernel: both.
 */

#include "precomp.h"

#include <ndk/mmfuncs.h>

#define PG 4096
#define GRANULE 0x10000

/* Returns the status of NtProtectVirtualMemory for [the free page, the first page of the view] (or -1) */
static NTSTATUS
TestView(HANDLE Section, PCSTR What)
{
    PUCHAR Hole, View;
    MEMORY_BASIC_INFORMATION Info;
    DWORD Old = 0xdeadbeef;
    BOOL Result;
    PVOID Base;
    SIZE_T Size;
    ULONG OldNt;
    NTSTATUS Status;

    /* Two free granules; the view goes into the second, the first stays free */
    Hole = VirtualAlloc(NULL, 2 * GRANULE, MEM_RESERVE, PAGE_NOACCESS);
    ok(Hole != NULL, "%s: VirtualAlloc failed: %lu\n", What, GetLastError());
    if (!Hole)
        return -1;
    VirtualFree(Hole, 0, MEM_RELEASE);

    View = MapViewOfFileEx(Section, FILE_MAP_WRITE, 0, 0, 2 * PG, Hole + GRANULE);
    if (!View)
    {
        skip("%s: MapViewOfFileEx at %p failed: %lu\n", What, Hole + GRANULE, GetLastError());
        return -1;
    }
    View[0] = 1;

    ok(VirtualQuery(View - PG, &Info, sizeof(Info)) == sizeof(Info) && Info.State == MEM_FREE,
       "%s: the page before the view is not free\n", What);

    /* The status for the range (the Windows value: verify on the reference) */
    Base = View - PG;
    Size = 2 * PG;
    Status = NtProtectVirtualMemory(NtCurrentProcess(), &Base, &Size, PAGE_READONLY, &OldNt);
    ok(!NT_SUCCESS(Status), "%s: NtProtectVirtualMemory over the free page and the view: 0x%lx\n", What, Status);
    trace("%s: NtProtectVirtualMemory over the free page and the view: 0x%lx\n", What, Status);

    /* From the last free page into the first page of the view */
    Result = VirtualProtect(View - PG, 2 * PG, PAGE_READONLY, &Old);
    ok(!Result, "%s: VirtualProtect over the free page and the view succeeded\n", What);

    /* From the middle of the free page */
    Result = VirtualProtect(View - PG / 2, PG, PAGE_READONLY, &Old);
    ok(!Result, "%s: VirtualProtect from inside the free page succeeded\n", What);

    /* The view is unchanged and still writable */
    ok(VirtualQuery(View, &Info, sizeof(Info)) == sizeof(Info) && Info.Protect == PAGE_READWRITE,
       "%s: view protection 0x%lx\n", What, Info.Protect);
    View[1] = 2;

    /* A range inside the view is still accepted */
    Old = 0xdeadbeef;
    ok(VirtualProtect(View, PG, PAGE_READONLY, &Old), "%s: VirtualProtect inside the view failed: %lu\n",
       What, GetLastError());
    ok(Old == PAGE_READWRITE, "%s: old protection 0x%lx\n", What, Old);

    UnmapViewOfFile(View);
    return Status;
}

START_TEST(ProtectViewRange)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    HANDLE File, Section;
    DWORD Written;
    NTSTATUS FileStatus = -1, PagingFileStatus = -1;
    static UCHAR Data[2 * PG];

    /* A view of a file */
    GetTempPathW(RTL_NUMBER_OF(Dir), Dir);
    GetTempFileNameW(Dir, L"pvr", 0, Path);
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFile failed: %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
    {
        ok(WriteFile(File, Data, sizeof(Data), &Written, NULL) && Written == sizeof(Data), "WriteFile failed\n");
        Section = CreateFileMappingW(File, NULL, PAGE_READWRITE, 0, 0, NULL);
        ok(Section != NULL, "CreateFileMapping of the file failed: %lu\n", GetLastError());
        if (Section)
        {
            FileStatus = TestView(Section, "file");
            CloseHandle(Section);
        }
        CloseHandle(File);
    }

    /* A view of the paging file */
    Section = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 2 * PG, NULL);
    ok(Section != NULL, "CreateFileMapping failed: %lu\n", GetLastError());
    if (Section)
    {
        PagingFileStatus = TestView(Section, "paging file");
        CloseHandle(Section);
    }

    /* Both kinds of views refuse the range the same way */
    ok(FileStatus == PagingFileStatus, "file view 0x%lx, paging file view 0x%lx\n", FileStatus, PagingFileStatus);
}
