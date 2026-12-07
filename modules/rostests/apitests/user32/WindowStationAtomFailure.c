/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test CreateWindowStation when the window station's atom table cannot be created
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Debug builds of win32k give a new window station whose name ends in WinStaDbgFailAtoms no atom table, as when the
 * pool is short. CreateWindowStation must fail for such a name, every time, and work for another name afterwards.
 * Before the fix the half-made window station was deleted through a NULL atom table (a kernel stop).
 * Without the hook (Release builds) the first creation succeeds and the rows are skipped.
 */

#include "precomp.h"

#define ROUNDS 10

START_TEST(WindowStationAtomFailure)
{
    WCHAR Name[64];
    HWINSTA hWinSta;
    ULONG i, Failed = 0;
    DWORD Error;

    _snwprintf(Name, _countof(Name), L"WinStaTest%luWinStaDbgFailAtoms", GetCurrentProcessId());
    for (i = 0; i < ROUNDS; i++)
    {
        SetLastError(0xdeadbeef);
        hWinSta = CreateWindowStationW(Name, 0, WINSTA_ALL_ACCESS, NULL);
        Error = GetLastError();
        if (hWinSta)
        {
            if (i == 0)
            {
                skip("The window station was created (no failure injection in this build)\n");
                CloseWindowStation(hWinSta);
                return;
            }
            ok(0, "row %lu: the window station was created\n", i);
            CloseWindowStation(hWinSta);
            continue;
        }
        ok(Error != ERROR_SUCCESS && Error != 0xdeadbeef, "row %lu: no error set: %lu\n", i, Error);
        Failed++;
    }
    ok(Failed == ROUNDS, "%lu of %u creations failed\n", Failed, ROUNDS);

    /* Another name works */
    _snwprintf(Name, _countof(Name), L"WinStaTest%luAtoms", GetCurrentProcessId());
    hWinSta = CreateWindowStationW(Name, 0, WINSTA_ALL_ACCESS, NULL);
    ok(hWinSta != NULL, "CreateWindowStationW failed: %lu\n", GetLastError());
    if (hWinSta)
        CloseWindowStation(hWinSta);
}
