/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for EnumDeviceDrivers and the base names of the drivers it lists
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <psapi.h>
#include <stdio.h>

START_TEST(EnumDeviceDrivers)
{
    LPVOID Small[2];
    LPVOID *Bases;
    DWORD Needed, Needed2, Count, i, Len;
    CHAR Name[MAX_PATH];
    BOOL Ret, FoundKernel = FALSE;

    /* A buffer far too small: the call returns and says how much room the whole list needs (this used to loop
     * forever in a 64-bit process, where the first entry is not directly behind the count) */
    Needed = 0;
    SetLastError(0xdeadbeef);
    Ret = EnumDeviceDrivers(Small, sizeof(Small), &Needed);
    ok(Ret != FALSE, "EnumDeviceDrivers failed with %lu\n", GetLastError());
    ok(Needed >= sizeof(Small), "Needed = %lu\n", Needed);
    if (!Ret || Needed == 0)
        return;

    Bases = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Needed + 64 * sizeof(LPVOID));
    ok(Bases != NULL, "No memory\n");
    if (!Bases)
        return;

    Needed2 = 0;
    Ret = EnumDeviceDrivers(Bases, Needed, &Needed2);
    ok(Ret != FALSE, "EnumDeviceDrivers failed with %lu\n", GetLastError());
    ok(Needed2 != 0, "Needed2 = %lu, Needed = %lu\n", Needed2, Needed);

    Count = min(Needed, Needed2) / sizeof(LPVOID);
    ok(Count > 1, "Only %lu drivers listed\n", Count);

    for (i = 0; i < Count; i++)
    {
        ok(Bases[i] != NULL, "Base %lu is NULL\n", i);

        Len = GetDeviceDriverBaseNameA(Bases[i], Name, sizeof(Name));
        ok(Len != 0, "GetDeviceDriverBaseNameA(%p) failed with %lu\n", Bases[i], GetLastError());
        if (Len != 0 && _strnicmp(Name, "ntoskrnl", 8) == 0)
            FoundKernel = TRUE;
    }
    ok(FoundKernel, "The kernel is not among the listed drivers\n");

    HeapFree(GetProcessHeap(), 0, Bases);
}
