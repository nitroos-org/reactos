/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     NetWkstaSetInfo without a structure for the level
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The workgroup service answers a level without its structure with ERROR_INVALID_PARAMETER and changes
 * nothing. The error Windows returns is not measured (VERIFY ON ORACLE).
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <lm.h>

START_TEST(NetWkstaSetInfoNull)
{
    static const DWORD Levels[] = {502, 1013, 1018, 1046};
    LPBYTE Before = NULL, After = NULL;
    NET_API_STATUS st;
    DWORD ParmErr, i;

    st = NetWkstaGetInfo(NULL, 502, &Before);
    ok(st == NERR_Success, "NetWkstaGetInfo(502): %lu\n", st);

    for (i = 0; i < _countof(Levels); i++)
    {
        /* The client stub sends the buffer as the union of the interface, whose arms are pointers: a union
           holding a NULL arm */
        PVOID NullArm = NULL;

        ParmErr = 0;
        st = NetWkstaSetInfo(NULL, Levels[i], (LPBYTE)&NullArm, &ParmErr);
        ok(st == ERROR_INVALID_PARAMETER, "Level %lu without a structure: %lu\n", Levels[i], st);
    }

    /* The service still answers and nothing changed */
    st = NetWkstaGetInfo(NULL, 502, &After);
    ok(st == NERR_Success, "NetWkstaGetInfo(502) at the end: %lu\n", st);
    if (Before && After)
        ok(memcmp(Before, After, sizeof(WKSTA_INFO_502)) == 0, "The 502 settings changed\n");

    if (Before)
        NetApiBufferFree(Before);
    if (After)
        NetApiBufferFree(After);
}
