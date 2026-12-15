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

/* Touches the second page of a four page view of the paging file, which has PAGE_GUARD, at byte Offset of the page;
   then the guard flag is gone and VirtualQuery tiles the view with page aligned regions that cover it exactly */
VOID
ViewGuardTilingRun(ULONG Offset)
{
    HANDLE Map;
    PUCHAR View, Cur;
    DWORD Old, Hit = 0;
    BOOL Res;
    MEMORY_BASIC_INFORMATION Mbi;
    SIZE_T Covered = 0;
    ULONG Regions = 0;
    BOOL GuardLeft = FALSE;

    Map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, VIEW_PAGES * PG, NULL);
    ok(Map != NULL, "CreateFileMapping failed: %lu\n", GetLastError());
    if (!Map)
        return;
    View = MapViewOfFile(Map, FILE_MAP_WRITE, 0, 0, 0);
    ok(View != NULL, "MapViewOfFile failed: %lu\n", GetLastError());
    if (!View)
    {
        CloseHandle(Map);
        return;
    }

    Res = VirtualProtect(View + PG, PG, PAGE_READWRITE | PAGE_GUARD, &Old);
    ok(Res, "VirtualProtect(guard) failed: %lu\n", GetLastError());

    _SEH2_TRY
    {
        *(volatile UCHAR *)(View + PG + Offset) = 1;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Hit = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok(Hit == STATUS_GUARD_PAGE_VIOLATION, "offset 0x%lx: exception 0x%lx, expected the guard page violation\n", Offset, Hit);

    /* the tiling of the whole view */
    for (Cur = View; Cur < View + VIEW_PAGES * PG; Cur += Mbi.RegionSize)
    {
        if (!VirtualQuery(Cur, &Mbi, sizeof(Mbi)))
        {
            ok(0, "VirtualQuery(%p) failed: %lu\n", Cur, GetLastError());
            break;
        }
        ok(Mbi.BaseAddress == Cur, "offset 0x%lx: region base %p, expected %p\n", Offset, Mbi.BaseAddress, Cur);
        ok(((ULONG_PTR)Mbi.BaseAddress % PG) == 0 && (Mbi.RegionSize % PG) == 0 && Mbi.RegionSize != 0,
           "offset 0x%lx: region %p size 0x%lx not page aligned\n", Offset, Mbi.BaseAddress, (ULONG)Mbi.RegionSize);
        if (Mbi.RegionSize == 0)
            break;
        if (Mbi.Protect & PAGE_GUARD)
            GuardLeft = TRUE;
        Covered += Mbi.RegionSize;
        Regions++;
    }
    ok(Covered == VIEW_PAGES * PG, "offset 0x%lx: the regions cover 0x%lx bytes of 0x%x\n", Offset, (ULONG)Covered, VIEW_PAGES * PG);
    ok(!GuardLeft, "offset 0x%lx: a region of the view still has PAGE_GUARD\n", Offset);
    ok(Regions >= 1, "offset 0x%lx: no regions\n", Offset);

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
    ok(Hit == 0, "offset 0x%lx: write after the guard violation raised 0x%lx\n", Offset, Hit);

    UnmapViewOfFile(View);
    CloseHandle(Map);
}

START_TEST(ViewGuardTiling)
{
    /* the first byte of the page: the address of the fault is the page's own */
    ViewGuardTilingRun(0);
}
