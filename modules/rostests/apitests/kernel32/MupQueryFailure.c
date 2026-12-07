/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test opening a UNC path when MUP cannot set up the query of a network provider
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Debug builds of MUP do not set up the provider query of a UNC path that contains MupDbgFailQuery (as when its
 * allocation fails while the paged pool is short). The open must fail cleanly, every time; before the fix the create
 * IRP was completed twice (a kernel stop). Skips when MUP does not fail that query (Release builds, or no network
 * provider registered).
 */

#include "precomp.h"

#define ROUNDS 20

START_TEST(MupQueryFailure)
{
    HANDLE File;
    DWORD Error, Start, i, Injected = 0;

    for (i = 0; i < ROUNDS; i++)
    {
        Start = GetTickCount();
        SetLastError(0xdeadbeef);
        File = CreateFileW(L"\\\\MupDbgFailQuery\\share\\file.txt", GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, 0, NULL);
        Error = GetLastError();
        ok(File == INVALID_HANDLE_VALUE, "round %lu: the open succeeded\n", i);
        if (File != INVALID_HANDLE_VALUE)
        {
            CloseHandle(File);
            break;
        }
        if (Error != ERROR_NO_SYSTEM_RESOURCES && Error != ERROR_NOT_ENOUGH_MEMORY)
        {
            if (i == 0)
            {
                skip("MUP did not fail the provider query (error %lu after %lu ms): no injection in this build\n",
                     Error, GetTickCount() - Start);
                return;
            }
            ok(0, "round %lu: error %lu, expected ERROR_NO_SYSTEM_RESOURCES\n", i, Error);
            continue;
        }
        Injected++;
        ok(GetTickCount() - Start < 30000, "round %lu: the open took %lu ms\n", i, GetTickCount() - Start);
    }
    ok(Injected == ROUNDS, "%lu of %u opens failed with the injected failure\n", Injected, ROUNDS);
}
