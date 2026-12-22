/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A view of a SEC_NO_CHANGE section takes the protection it has and refuses every other; a view mapped
 *              with a guard keeps it through a refused protection change
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (19045), 64-bit and 32-bit callers, for a read-write view of 8 pages of a section made with
 * NtCreateSection and SEC_NO_CHANGE, backed by the paging file and by a data file: the protection the view has, asked
 * for the whole view or for a page, succeeds and reports it as the old protection; PAGE_READONLY, PAGE_NOACCESS,
 * PAGE_WRITECOPY and PAGE_READWRITE|PAGE_GUARD fail with STATUS_INVALID_PAGE_PROTECTION and report PAGE_NOACCESS as the
 * old protection; no page changes. A data file view mapped with PAGE_READWRITE|PAGE_GUARD (NtMapViewOfSection) works
 * for a SEC_NO_CHANGE section and for a normal one: the first read of a page raises the guard page exception and the page
 * becomes PAGE_READWRITE; a protect of the whole view to PAGE_READWRITE is refused for the SEC_NO_CHANGE section (old
 * protection PAGE_NOACCESS, the untouched pages keep their guard) and succeeds for the normal one (old protection
 * PAGE_READWRITE|PAGE_GUARD, no page raises the exception afterwards).
 *
 * Read-only views of the same sections (the paging file and a data file): PAGE_READONLY asked for the whole view or for
 * page 0 succeeds and reports PAGE_READONLY as the old protection; PAGE_READWRITE, PAGE_READWRITE|PAGE_GUARD,
 * PAGE_NOACCESS and PAGE_WRITECOPY asked for the whole view fail with STATUS_INVALID_PAGE_PROTECTION and report
 * PAGE_NOACCESS as the old protection. A data file view mapped with PAGE_READWRITE|PAGE_GUARD and touched on page 0:
 * a protect of the whole view to PAGE_READWRITE is refused in the same way and page 0 stays PAGE_READWRITE, the other
 * pages keep their guard. A protect of the whole view to PAGE_READWRITE|PAGE_GUARD, with no page touched, succeeds on
 * Windows 10 (old protection PAGE_READWRITE|PAGE_GUARD) and changes nothing: every page keeps its guard. After a
 * page was touched the same request is not the protection of every page: it is refused here, and no page changes.
 *
 * Two arms of the first part, which reach different code in this system:
 *  - a section backed by the paging file is an ARM3 view: MiProtectVirtualMemory and its check of the VAD;
 *  - a section backed by a data file is a view of the section code: MmProtectSectionView and the check of its regions.
 * Requests of the read-only views that were not measured (the ranges other than the whole view and page 0) are only
 * reported; what is checked for them is that no page changes.
 */

#include "precomp.h"

#include <pseh/pseh2.h>
#include <ndk/mmfuncs.h>

#define PG 4096
#define VIEW_PAGES 4
#define GUARD_PAGES 8

static NTSTATUS
Protect(PUCHAR View, ULONG FirstPage, ULONG Pages, ULONG NewProtect, PULONG Old)
{
    PVOID Base = View + FirstPage * PG;
    SIZE_T Size = Pages * PG;

    *Old = 0xDEADBEEF;
    return NtProtectVirtualMemory(NtCurrentProcess(), &Base, &Size, NewProtect, Old);
}

static VOID
CheckProtection(PUCHAR View, ULONG Pages, ULONG Expected, PCSTR What)
{
    ULONG i;

    for (i = 0; i < Pages; i++)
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
    const ULONG Others[] = { PAGE_READONLY, PAGE_READWRITE, PAGE_READWRITE | PAGE_GUARD, PAGE_NOACCESS, PAGE_WRITECOPY };
    ULONG j;
    BOOLEAN ReadWrite = (ViewProtect == PAGE_READWRITE);
    BOOLEAN Measured;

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
        CheckProtection(View, VIEW_PAGES, ViewProtect, What);
        for (i = 0; i < RTL_NUMBER_OF(Ranges); i++)
        {
            Status = Protect(View, Ranges[i].First, Ranges[i].Pages, ViewProtect, &Old);
            Measured = ReadWrite || i < 2;
            if (Measured)
            {
                ok(Status == STATUS_SUCCESS, "%s range %lu: own protection, status 0x%lx\n", What, i, Status);
                ok(Old == ViewProtect, "%s range %lu: own protection, old protection 0x%lx\n", What, i, Old);
            }
            else
            {
                trace("%s range %lu: own protection, status 0x%lx, old protection 0x%lx\n", What, i, Status, Old);
            }
            CheckProtection(View, VIEW_PAGES, ViewProtect, What);
            for (j = 0; j < RTL_NUMBER_OF(Others); j++)
            {
                if (Others[j] == ViewProtect)
                    continue;
                Status = Protect(View, Ranges[i].First, Ranges[i].Pages, Others[j], &Old);
                Measured = ReadWrite || i == 0;
                if (Measured)
                {
                    ok(Status == STATUS_INVALID_PAGE_PROTECTION, "%s range %lu, protection 0x%lx: status 0x%lx\n",
                       What, i, Others[j], Status);
                    ok(Old == PAGE_NOACCESS, "%s range %lu, protection 0x%lx: old protection 0x%lx\n",
                       What, i, Others[j], Old);
                }
                else
                {
                    trace("%s range %lu, protection 0x%lx: status 0x%lx, old protection 0x%lx\n",
                          What, i, Others[j], Status, Old);
                }
                CheckProtection(View, VIEW_PAGES, ViewProtect, What);
            }
        }
        NtUnmapViewOfSection(NtCurrentProcess(), Base);
    }
    NtClose(Section);
}

/* The exception code of a read of the page, 0 when it was served */
static ULONG
ReadPage(PUCHAR Page)
{
    ULONG Code = 0;

    _SEH2_TRY
    {
        (VOID)*(volatile UCHAR *)(Page + 8);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Code = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    return Code;
}

static VOID
RunGuard(PCSTR What, BOOLEAN NoChange, HANDLE hFile)
{
    NTSTATUS Status;
    HANDLE Section;
    LARGE_INTEGER Size;
    PVOID Base = NULL;
    SIZE_T ViewSize = GUARD_PAGES * PG;
    PUCHAR View;
    ULONG i, Old;

    Size.QuadPart = GUARD_PAGES * PG;
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, &Size, PAGE_READWRITE,
                             SEC_COMMIT | (NoChange ? SEC_NO_CHANGE : 0), hFile);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &Base, 0, 0, NULL, &ViewSize, ViewShare, 0,
                                PAGE_READWRITE | PAGE_GUARD);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        MEMORY_BASIC_INFORMATION Info;

        View = Base;
        CheckProtection(View, GUARD_PAGES, PAGE_READWRITE | PAGE_GUARD, What);

        ok(ReadPage(View + 2 * PG) == STATUS_GUARD_PAGE_VIOLATION, "%s: first read of page 2 was not the guard exception\n", What);
        for (i = 0; i < GUARD_PAGES; i++)
        {
            ok(VirtualQuery(View + i * PG, &Info, sizeof(Info)) == sizeof(Info), "%s: no query\n", What);
            ok(Info.Protect == (i == 2 ? PAGE_READWRITE : (PAGE_READWRITE | PAGE_GUARD)),
               "%s: after the touch, page %lu protection 0x%lx\n", What, i, Info.Protect);
        }
        ok(ReadPage(View + 2 * PG) == 0, "%s: second read of page 2 was refused\n", What);

        Status = Protect(View, 0, GUARD_PAGES, PAGE_READWRITE, &Old);
        if (NoChange)
        {
            ok(Status == STATUS_INVALID_PAGE_PROTECTION, "%s: whole view to read-write, status 0x%lx\n", What, Status);
            ok(Old == PAGE_NOACCESS, "%s: whole view to read-write, old protection 0x%lx\n", What, Old);
        }
        else
        {
            ok(Status == STATUS_SUCCESS, "%s: whole view to read-write, status 0x%lx\n", What, Status);
            ok(Old == (PAGE_READWRITE | PAGE_GUARD), "%s: whole view to read-write, old protection 0x%lx\n", What, Old);
        }
        for (i = 0; i < GUARD_PAGES; i++)
        {
            ok(VirtualQuery(View + i * PG, &Info, sizeof(Info)) == sizeof(Info), "%s: no query\n", What);
            ok(Info.Protect == ((NoChange && i != 2) ? (PAGE_READWRITE | PAGE_GUARD) : PAGE_READWRITE),
               "%s: after the protect, page %lu protection 0x%lx\n", What, i, Info.Protect);
        }
        for (i = 0; i < GUARD_PAGES; i++)
        {
            ULONG Code = ReadPage(View + i * PG);
            ULONG Expected = (NoChange && i != 2) ? STATUS_GUARD_PAGE_VIOLATION : 0;

            ok(Code == Expected, "%s: read of page %lu, exception 0x%lx, expected 0x%lx\n", What, i, Code, Expected);
        }
        CheckProtection(View, GUARD_PAGES, PAGE_READWRITE, What);
        NtUnmapViewOfSection(NtCurrentProcess(), Base);
    }
    NtClose(Section);
}

static VOID
RunGuardTouched(HANDLE hFile)
{
    NTSTATUS Status;
    HANDLE Section;
    LARGE_INTEGER Size;
    PVOID Base = NULL;
    SIZE_T ViewSize = GUARD_PAGES * PG;
    PUCHAR View;
    ULONG i, Old;

    Size.QuadPart = GUARD_PAGES * PG;
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, &Size, PAGE_READWRITE,
                             SEC_COMMIT | SEC_NO_CHANGE, hFile);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    Status = NtMapViewOfSection(Section, NtCurrentProcess(), &Base, 0, 0, NULL, &ViewSize, ViewShare, 0,
                                PAGE_READWRITE | PAGE_GUARD);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        MEMORY_BASIC_INFORMATION Info;

        View = Base;
        ok(ReadPage(View) == STATUS_GUARD_PAGE_VIOLATION, "touched view: first read of page 0 was not the guard exception\n");

        Status = Protect(View, 0, GUARD_PAGES, PAGE_READWRITE, &Old);
        ok(Status == STATUS_INVALID_PAGE_PROTECTION, "touched view: whole view to read-write, status 0x%lx\n", Status);
        ok(Old == PAGE_NOACCESS, "touched view: whole view to read-write, old protection 0x%lx\n", Old);
        for (i = 0; i < GUARD_PAGES; i++)
        {
            ok(VirtualQuery(View + i * PG, &Info, sizeof(Info)) == sizeof(Info), "touched view: no query\n");
            ok(Info.Protect == (i == 0 ? PAGE_READWRITE : (PAGE_READWRITE | PAGE_GUARD)),
               "touched view: after the protect, page %lu protection 0x%lx\n", i, Info.Protect);
        }

        /* The pages are not all guarded now: asking for the guard again is a change, and no page changes */
        Status = Protect(View, 0, GUARD_PAGES, PAGE_READWRITE | PAGE_GUARD, &Old);
        ok(!NT_SUCCESS(Status), "touched view: whole view to read-write with guard, status 0x%lx\n", Status);
        for (i = 0; i < GUARD_PAGES; i++)
        {
            ok(VirtualQuery(View + i * PG, &Info, sizeof(Info)) == sizeof(Info), "touched view: no query\n");
            ok(Info.Protect == (i == 0 ? PAGE_READWRITE : (PAGE_READWRITE | PAGE_GUARD)),
               "touched view: after the guard request, page %lu protection 0x%lx\n", i, Info.Protect);
        }

        /* Not touched: every page has the guard, and asking for the protection they have is not a change */
        NtUnmapViewOfSection(NtCurrentProcess(), Base);
        Base = NULL;
        ViewSize = GUARD_PAGES * PG;
        Status = NtMapViewOfSection(Section, NtCurrentProcess(), &Base, 0, 0, NULL, &ViewSize, ViewShare, 0,
                                    PAGE_READWRITE | PAGE_GUARD);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status))
        {
            NtClose(Section);
            return;
        }
        View = Base;
        Status = Protect(View, 0, GUARD_PAGES, PAGE_READWRITE | PAGE_GUARD, &Old);
        ok(Status == STATUS_SUCCESS, "guarded view: whole view to read-write with guard, status 0x%lx\n", Status);
        ok(Old == (PAGE_READWRITE | PAGE_GUARD), "guarded view: whole view to read-write with guard, old protection 0x%lx\n", Old);
        for (i = 0; i < GUARD_PAGES; i++)
        {
            ok(VirtualQuery(View + i * PG, &Info, sizeof(Info)) == sizeof(Info), "guarded view: no query\n");
            ok(Info.Protect == (PAGE_READWRITE | PAGE_GUARD), "guarded view: page %lu protection 0x%lx\n", i, Info.Protect);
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
        ok(SetFilePointer(hFile, GUARD_PAGES * PG, NULL, FILE_BEGIN) == GUARD_PAGES * PG, "SetFilePointer failed\n");
        ok(SetEndOfFile(hFile), "SetEndOfFile failed, error %lu\n", GetLastError());
        RunOn("data file, read-write view", PAGE_READWRITE, hFile);
        RunOn("data file, read-only view", PAGE_READONLY, hFile);
        RunGuard("data file, guarded view of a SEC_NO_CHANGE section", TRUE, hFile);
        RunGuard("data file, guarded view of a normal section", FALSE, hFile);
        RunGuardTouched(hFile);
        CloseHandle(hFile);
    }
}
