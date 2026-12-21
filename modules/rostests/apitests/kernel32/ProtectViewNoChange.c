/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A view of a SEC_NO_CHANGE section refuses every other protection and keeps the one it has
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A single-threaded contract on the protection check of a view that cannot be changed: ranges over the whole view,
 * its start, its middle and its end, with protections other than the one the view has. A refusal changes nothing.
 *
 * Two arms, which reach different code:
 *  - a section backed by the paging file is an ARM3 view: the call is refused at the NoChange check of the VAD in
 *    MiProtectVirtualMemory;
 *  - a section backed by a data file is a view of the section code: the call reaches the check of the view's regions in
 *    MmProtectSectionView.
 * The expectations are the behaviour of this system, not measured on Windows. The answer for the protection the view
 * has is only reported (trace): today the paging file arm refuses it and the data file arm accepts it.
 */

#include "precomp.h"

#include <ndk/mmfuncs.h>

#define PG 4096
#define VIEW_PAGES 4

static NTSTATUS
Protect(PUCHAR View, ULONG FirstPage, ULONG Pages, ULONG NewProtect, PULONG Old)
{
    PVOID Base = View + FirstPage * PG;
    SIZE_T Size = Pages * PG;

    *Old = 0xDEADBEEF;
    return NtProtectVirtualMemory(NtCurrentProcess(), &Base, &Size, NewProtect, Old);
}

static VOID
CheckProtection(PUCHAR View, ULONG Expected, PCSTR What)
{
    ULONG i;

    for (i = 0; i < VIEW_PAGES; i++)
    {
        MEMORY_BASIC_INFORMATION Info;

        ok(VirtualQuery(View + i * PG, &Info, sizeof(Info)) == sizeof(Info), "%s: no query\n", What);
        ok(Info.Protect == Expected, "%s: page %lu protection 0x%lx, expected 0x%lx\n",
           What, i, Info.Protect, Expected);
    }
}

static VOID
RunOn(PCSTR What, ULONG ViewProtect, HANDLE hFile)
{
    static const struct { ULONG First, Pages; } Ranges[] =
    {
        { 0, VIEW_PAGES }, { 0, 1 }, { 1, 2 }, { VIEW_PAGES - 1, 1 }
    };
    NTSTATUS Status;
    HANDLE Section;
    LARGE_INTEGER Size;
    PVOID Base = NULL;
    SIZE_T ViewSize = 0;
    PUCHAR View;
    ULONG i, Old;
    const ULONG Others[] = { PAGE_READONLY, PAGE_READWRITE, PAGE_READWRITE | PAGE_GUARD, PAGE_NOACCESS };
    ULONG j;

    Size.QuadPart = VIEW_PAGES * PG;
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, &Size, PAGE_READWRITE,
                             SEC_COMMIT | SEC_NO_CHANGE, hFile);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &Base, 0, 0, NULL, &ViewSize, ViewUnmap, 0, ViewProtect);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        View = Base;
        CheckProtection(View, ViewProtect, What);
        for (i = 0; i < RTL_NUMBER_OF(Ranges); i++)
        {
            Status = Protect(View, Ranges[i].First, Ranges[i].Pages, ViewProtect, &Old);
            trace("%s range %lu: same protection, status 0x%lx, old protection 0x%lx\n", What, i, Status, Old);
            CheckProtection(View, ViewProtect, What);
            for (j = 0; j < RTL_NUMBER_OF(Others); j++)
            {
                if (Others[j] == ViewProtect)
                    continue;
                Status = Protect(View, Ranges[i].First, Ranges[i].Pages, Others[j], &Old);
                ok(Status == STATUS_INVALID_PAGE_PROTECTION, "%s range %lu, protection 0x%lx: status 0x%lx\n",
                   What, i, Others[j], Status);
                CheckProtection(View, ViewProtect, What);
            }
        }
        NtUnmapViewOfSection(NtCurrentProcess(), Base);
    }
    NtClose(Section);
}

START_TEST(ProtectViewNoChange)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    HANDLE hFile;

    RunOn("paging file, read-write view", PAGE_READWRITE, NULL);
    RunOn("paging file, read-only view", PAGE_READONLY, NULL);

    GetTempPathW(RTL_NUMBER_OF(Dir), Dir);
    GetTempFileNameW(Dir, L"pnc", 0, Path);
    hFile = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "Could not create %ls, error %lu\n", Path, GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
    {
        ok(SetFilePointer(hFile, VIEW_PAGES * PG, NULL, FILE_BEGIN) == VIEW_PAGES * PG, "SetFilePointer failed\n");
        ok(SetEndOfFile(hFile), "SetEndOfFile failed, error %lu\n", GetLastError());
        RunOn("data file, read-write view", PAGE_READWRITE, hFile);
        RunOn("data file, read-only view", PAGE_READONLY, hFile);
        CloseHandle(hFile);
    }
}
