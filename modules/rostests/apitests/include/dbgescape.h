/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Enable the privilege that the Debug build's ExtEscape fault injection requires
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _APITEST_DBGESCAPE_H
#define _APITEST_DBGESCAPE_H

/*
 * A Debug build of win32k only acts on its fault injection escapes for a caller whose token has SeDebugPrivilege
 * enabled. A test that arms one calls this first (child processes inherit the token). Returns FALSE when the token
 * does not hold the privilege.
 */
static __inline BOOL
EnableDebugEscapePrivilege(VOID)
{
    HANDLE hToken;
    TOKEN_PRIVILEGES tp;
    BOOL bRet = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken))
        return FALSE;

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, L"SeDebugPrivilege", &tp.Privileges[0].Luid))
    {
        AdjustTokenPrivileges(hToken, FALSE, &tp, 0, NULL, NULL);
        bRet = (GetLastError() == ERROR_SUCCESS);
    }
    CloseHandle(hToken);
    return bRet;
}

#endif /* _APITEST_DBGESCAPE_H */
