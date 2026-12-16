/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A guard page of a section view loses its guard flag when it is touched, and the regions of the view
 *              stay page aligned and cover the view exactly
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <pseh/pseh2.h>

#define PG 4096
#define VIEW_PAGES 4

/* Touches the second page of a four page view, which has PAGE_GUARD, at byte Offset of the page; then the guard flag is
   gone from that page only and VirtualQuery tiles the view with page aligned regions that cover it exactly.
   hFile is the file the view is of (a data file), or INVALID_HANDLE_VALUE for the paging file. The two kinds of view are
   kept by different parts of the memory manager: the touch of a guard page of a data file view is handled in the
   section code of the not present fault, which a view of the paging file does not reach. */
static VOID
ViewGuardTilingRunOn(HANDLE hFile, const char *Kind, ULONG Offset)
{
    HANDLE Map;
    PUCHAR View, Cur;
    DWORD Old, Hit = 0, i;
    BOOL Res;
    MEMORY_BASIC_INFORMATION Mbi;
    SIZE_T Covered = 0;
    ULONG Regions = 0;
    BOOL GuardLeft = FALSE;

    Map = CreateFileMappingW(hFile, NULL, PAGE_READWRITE, 0, VIEW_PAGES * PG, NULL);
    ok(Map != NULL, "%s: CreateFileMapping failed: %lu\n", Kind, GetLastError());
    if (!Map)
        return;
    View = MapViewOfFile(Map, FILE_MAP_WRITE, 0, 0, 0);
    ok(View != NULL, "%s: MapViewOfFile failed: %lu\n", Kind, GetLastError());
    if (!View)
    {
        CloseHandle(Map);
        return;
    }

    Res = VirtualProtect(View + PG, PG, PAGE_READWRITE | PAGE_GUARD, &Old);
    ok(Res, "%s: VirtualProtect(guard) failed: %lu\n", Kind, GetLastError());

    _SEH2_TRY
    {
        *(volatile UCHAR *)(View + PG + Offset) = 1;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Hit = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok(Hit == STATUS_GUARD_PAGE_VIOLATION, "%s offset 0x%lx: exception 0x%lx, expected the guard page violation\n",
       Kind, Offset, Hit);

    /* the tiling of the whole view */
    for (Cur = View; Cur < View + VIEW_PAGES * PG; Cur += Mbi.RegionSize)
    {
        if (!VirtualQuery(Cur, &Mbi, sizeof(Mbi)))
        {
            ok(0, "%s: VirtualQuery(%p) failed: %lu\n", Kind, Cur, GetLastError());
            break;
        }
        ok(Mbi.BaseAddress == Cur, "%s offset 0x%lx: region base %p, expected %p\n", Kind, Offset, Mbi.BaseAddress, Cur);
        ok(((ULONG_PTR)Mbi.BaseAddress % PG) == 0 && (Mbi.RegionSize % PG) == 0 && Mbi.RegionSize != 0,
           "%s offset 0x%lx: region %p size 0x%lx not page aligned\n", Kind, Offset, Mbi.BaseAddress, (ULONG)Mbi.RegionSize);
        if (Mbi.RegionSize == 0)
            break;
        if (Mbi.Protect & PAGE_GUARD)
            GuardLeft = TRUE;
        Covered += Mbi.RegionSize;
        Regions++;
    }
    ok(Covered == VIEW_PAGES * PG, "%s offset 0x%lx: the regions cover 0x%lx bytes of 0x%x\n",
       Kind, Offset, (ULONG)Covered, VIEW_PAGES * PG);
    ok(!GuardLeft, "%s offset 0x%lx: a region of the view still has PAGE_GUARD\n", Kind, Offset);
    ok(Regions >= 1, "%s offset 0x%lx: no regions\n", Kind, Offset);

    /* every page: its own protection, the guard gone from the touched page and from no other (none had it) */
    for (i = 0; i < VIEW_PAGES; i++)
    {
        if (VirtualQuery(View + i * PG, &Mbi, sizeof(Mbi)))
            ok(Mbi.Protect == PAGE_READWRITE, "%s offset 0x%lx: page %lu has protection 0x%lx\n",
               Kind, Offset, i, Mbi.Protect);
    }

    /* the page can be written now, and the other pages kept their protection */
    Hit = 0;
    _SEH2_TRY
    {
        *(volatile UCHAR *)(View + PG + Offset) = 2;
        *(volatile UCHAR *)(View) = 3;
        *(volatile UCHAR *)(View + 3 * PG + PG - 1) = 4;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Hit = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok(Hit == 0, "%s offset 0x%lx: write after the guard violation raised 0x%lx\n", Kind, Offset, Hit);

    UnmapViewOfFile(View);
    CloseHandle(Map);
}

/* a view of the paging file */
VOID
ViewGuardTilingRun(ULONG Offset)
{
    ViewGuardTilingRunOn(INVALID_HANDLE_VALUE, "pagefile view", Offset);
}

/* a view of a data file (a temporary file that goes with its last handle) */
VOID
ViewGuardTilingRunFile(ULONG Offset)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    HANDLE hFile;

    if (!GetTempPathW(ARRAYSIZE(Dir), Dir) || !GetTempFileNameW(Dir, L"vgt", 0, Path))
    {
        skip("no temporary file (%lu)\n", GetLastError());
        return;
    }
    hFile = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFile(%ls) failed: %lu\n", Path, GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    ok(SetFilePointer(hFile, VIEW_PAGES * PG, NULL, FILE_BEGIN) == VIEW_PAGES * PG && SetEndOfFile(hFile),
       "the file could not be given its size: %lu\n", GetLastError());
    ViewGuardTilingRunOn(hFile, "data file view", Offset);
    CloseHandle(hFile);
}

START_TEST(ViewGuardTiling)
{
    /* the first byte of the page: the address of the fault is the page's own */
    ViewGuardTilingRun(0);
    ViewGuardTilingRunFile(0);
    ViewGuardTilingRunFile(0x123);
    ViewGuardTilingRunFile(PG - 1);
}
