/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The fault injection escapes of a Debug build of win32k need SeDebugPrivilege enabled in the token
 *              of the caller. Without it an escape code is an ordinary unknown code: it arms nothing and returns
 *              no counter. Skips on a build without the escapes.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <dbgescape.h>

#define ESCAPE_FAIL_REGION_ALLOC 0x7FFE5247
#define ESCAPE_REGION_COUNT      0x7FFE5243

static INT
ArmRegionAllocFailure(LONG lAllowed)
{
    return ExtEscape(NULL, ESCAPE_FAIL_REGION_ALLOC, sizeof(lAllowed), (LPCSTR)&lAllowed, 0, NULL);
}

static BOOL
SetDebugPrivilege(BOOL bEnable)
{
    HANDLE hToken;
    TOKEN_PRIVILEGES tp;
    BOOL bRet = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken))
        return FALSE;

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = bEnable ? SE_PRIVILEGE_ENABLED : 0;
    if (LookupPrivilegeValueW(NULL, L"SeDebugPrivilege", &tp.Privileges[0].Luid))
    {
        AdjustTokenPrivileges(hToken, FALSE, &tp, 0, NULL, NULL);
        bRet = (GetLastError() == ERROR_SUCCESS);
    }
    CloseHandle(hToken);
    return bRet;
}

START_TEST(DbgEscapePrivilege)
{
    INT ret, iCount;
    HRGN hrgn;

    if (!EnableDebugEscapePrivilege())
    {
        skip("The token does not hold SeDebugPrivilege\n");
        return;
    }

    /* With the privilege, a Debug build answers (1: was not armed, 2: was armed and fired) and this disarms */
    ret = ArmRegionAllocFailure(-1);
    if (ret != 1 && ret != 2)
    {
        skip("No fault injection escapes (not a Debug build of win32k)\n");
        return;
    }
    iCount = ExtEscape(NULL, ESCAPE_REGION_COUNT, 0, NULL, 0, NULL);
    ok(iCount > 0, "The region counter gave %d with the privilege\n", iCount);

    /* Without it the same codes do nothing */
    ok(SetDebugPrivilege(FALSE), "Could not disable the privilege\n");

    ret = ArmRegionAllocFailure(0);
    ok(ret != 1 && ret != 2, "The failure was armed without the privilege, escape returned %d\n", ret);
    hrgn = CreateRectRgn(0, 0, 10, 10);
    ok(hrgn != NULL, "CreateRectRgn() failed after an escape without the privilege\n");
    if (hrgn)
        DeleteObject(hrgn);

    ret = ExtEscape(NULL, ESCAPE_REGION_COUNT, 0, NULL, 0, NULL);
    ok(ret <= 0, "The region counter gave %d without the privilege\n", ret);

    /* Whatever happened above, leave nothing armed */
    ok(SetDebugPrivilege(TRUE), "Could not enable the privilege\n");
    ArmRegionAllocFailure(-1);
    hrgn = CreateRectRgn(0, 0, 10, 10);
    ok(hrgn != NULL, "CreateRectRgn() failed after the escapes\n");
    if (hrgn)
        DeleteObject(hrgn);
}
