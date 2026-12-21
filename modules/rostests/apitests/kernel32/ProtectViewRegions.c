/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     VirtualProtect over a view of a section: every page reads back with the protection it was given and
 *              behaves so, whichever way the range lies against the regions the view is already cut into
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A single-threaded contract on the arithmetic of the region list (splits, whole regions, final split, merges, the old
 * protection returned): no other thread runs, so no address space lock is dropped in the middle of a change.
 *
 * The ranges cover the whole view, its start, its end and its middle, and ranges that begin or end inside a region
 * and run over several others. Views of the paging file and of a data file are kept by the same region code but
 * mapped by different section code: both.
 */

#include "precomp.h"

#include <pseh/pseh2.h>

#define PG 4096
#define VIEW_PAGES 12

typedef struct
{
    ULONG First;
    ULONG Count;
    ULONG Protect;
} PROTECT_STEP;

static BOOL
CanRead(PUCHAR Page, PUCHAR Tag)
{
    BOOL Ok = TRUE;

    _SEH2_TRY
    {
        *Tag = *(volatile UCHAR *)(Page + 8);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Ok = FALSE;
    }
    _SEH2_END;
    return Ok;
}

static BOOL
CanWrite(PUCHAR Page, UCHAR Tag)
{
    BOOL Ok = TRUE;

    _SEH2_TRY
    {
        *(volatile UCHAR *)(Page + 8) = Tag;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Ok = FALSE;
    }
    _SEH2_END;
    return Ok;
}

/* The view reads back page by page with the protection of Expected, behaves so, and still holds its data */
static BOOLEAN Written[VIEW_PAGES];

static VOID
CheckView(PUCHAR View, const ULONG *Expected, PCSTR What, ULONG Step)
{
    ULONG i;

    for (i = 0; i < VIEW_PAGES; i++)
    {
        MEMORY_BASIC_INFORMATION Info;
        SIZE_T Run = PG;
        ULONG j;
        UCHAR Tag = 0;
        BOOL ReadOk;

        for (j = i + 1; j < VIEW_PAGES && Expected[j] == Expected[i]; j++)
            Run += PG;

        ok(VirtualQuery(View + i * PG, &Info, sizeof(Info)) == sizeof(Info), "%s step %lu page %lu: no query\n",
           What, Step, i);
        ok(Info.Protect == Expected[i], "%s step %lu page %lu: protection 0x%lx, expected 0x%lx\n",
           What, Step, i, Info.Protect, Expected[i]);
        ok(Info.BaseAddress == View + i * PG, "%s step %lu page %lu: base %p\n", What, Step, i, Info.BaseAddress);
        /* A page that does not begin a run is the tail of the region of the page before it */
        if (i == 0 || Expected[i - 1] != Expected[i])
            ok(Info.RegionSize == Run, "%s step %lu page %lu: region size 0x%Ix, expected 0x%Ix\n",
               What, Step, i, Info.RegionSize, Run);

        ReadOk = CanRead(View + i * PG, &Tag);
        ok(ReadOk == (Expected[i] != PAGE_NOACCESS), "%s step %lu page %lu: read is %s\n",
           What, Step, i, Expected[i] != PAGE_NOACCESS ? "refused" : "served");
        /* The tag written at an earlier step is still there, whatever the protection became since */
        if (ReadOk)
            ok(Tag == (Written[i] ? (UCHAR)(0x40 + i) : 0), "%s step %lu page %lu: tag 0x%x, expected 0x%x\n",
               What, Step, i, Tag, Written[i] ? 0x40 + i : 0);
        if (Expected[i] == PAGE_READWRITE)
        {
            ok(CanWrite(View + i * PG, (UCHAR)(0x40 + i)), "%s step %lu page %lu: write refused\n", What, Step, i);
            Written[i] = TRUE;
        }
        else
        {
            ok(!CanWrite(View + i * PG, 0xEE), "%s step %lu page %lu: write served\n", What, Step, i);
        }
    }
}

static VOID
RunSteps(PUCHAR View, PCSTR What)
{
    static const PROTECT_STEP Steps[] =
    {
        /* the whole view */
        { 0, 12, PAGE_READONLY },
        { 0, 12, PAGE_READWRITE },
        /* the start, the end, the middle: each cuts one region in two or three */
        { 0, 2, PAGE_READONLY },
        { 10, 2, PAGE_NOACCESS },
        { 5, 2, PAGE_READONLY },
        /* [0-1 RO][2-4 RW][5-6 RO][7-9 RW][10-11 NA]: from inside the first region to the start of the last one */
        { 1, 10, PAGE_NOACCESS },
        /* inside one region */
        { 3, 6, PAGE_READWRITE },
        /* the same protection again */
        { 4, 3, PAGE_READWRITE },
        /* a region per two pages, then a range from the tail of one to the head of another over whole ones */
        { 0, 2, PAGE_READONLY },
        { 2, 2, PAGE_READWRITE },
        { 4, 2, PAGE_READONLY },
        { 6, 2, PAGE_READWRITE },
        { 8, 2, PAGE_READONLY },
        { 10, 2, PAGE_READWRITE },
        { 1, 6, PAGE_NOACCESS },
        /* whole regions only, then the view's own tail */
        { 8, 4, PAGE_READWRITE },
        { 0, 7, PAGE_READONLY },
        { 3, 9, PAGE_READWRITE },
        /* back to one region */
        { 0, 12, PAGE_READWRITE },
    };
    ULONG Expected[VIEW_PAGES];
    ULONG Step, i;

    for (i = 0; i < VIEW_PAGES; i++)
    {
        Expected[i] = PAGE_READWRITE;
        Written[i] = FALSE;
    }
    CheckView(View, Expected, What, 0);

    for (Step = 0; Step < RTL_NUMBER_OF(Steps); Step++)
    {
        const PROTECT_STEP *Cur = &Steps[Step];
        DWORD Old = 0xDEADBEEF;

        ok(VirtualProtect(View + Cur->First * PG, Cur->Count * PG, Cur->Protect, &Old),
           "%s step %lu: VirtualProtect failed, error %lu\n", What, Step + 1, GetLastError());
        ok(Old == Expected[Cur->First], "%s step %lu: old protection 0x%lx, expected 0x%lx\n",
           What, Step + 1, Old, Expected[Cur->First]);
        for (i = 0; i < Cur->Count; i++)
            Expected[Cur->First + i] = Cur->Protect;
        CheckView(View, Expected, What, Step + 1);
    }
}

static VOID
RunOn(HANDLE hFile, PCSTR What)
{
    HANDLE Map;
    PUCHAR View;

    Map = CreateFileMappingW(hFile, NULL, PAGE_READWRITE, 0, VIEW_PAGES * PG, NULL);
    ok(Map != NULL, "%s: CreateFileMapping failed, error %lu\n", What, GetLastError());
    if (!Map)
        return;

    View = MapViewOfFile(Map, FILE_MAP_WRITE, 0, 0, VIEW_PAGES * PG);
    ok(View != NULL, "%s: MapViewOfFile failed, error %lu\n", What, GetLastError());
    if (View)
    {
        RunSteps(View, What);
        UnmapViewOfFile(View);
    }
    CloseHandle(Map);
}

START_TEST(ProtectViewRegions)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    HANDLE hFile;

    RunOn(INVALID_HANDLE_VALUE, "paging file view");

    GetTempPathW(RTL_NUMBER_OF(Dir), Dir);
    GetTempFileNameW(Dir, L"pvr", 0, Path);
    hFile = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "Could not create %ls, error %lu\n", Path, GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
    {
        RunOn(hFile, "data file view");
        CloseHandle(hFile);
    }
}
