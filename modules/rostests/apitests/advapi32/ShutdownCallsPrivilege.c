/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     AbortSystemShutdown and InitiateSystemShutdown on this machine, called with
 *              SeShutdownPrivilege enabled: the calls are served. With no shutdown pending the abort
 *              answers ERROR_NO_SHUTDOWN_IN_PROGRESS, also with the privilege disabled or removed; a
 *              shutdown started with a long timeout is aborted at once, so the machine is never shut down.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static BOOL SetShutdownPrivilege(DWORD Attributes)
{
    TOKEN_PRIVILEGES Privileges;
    HANDLE Token;
    BOOL Ret;

    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = Attributes;
    if (!LookupPrivilegeValueW(NULL, L"SeShutdownPrivilege", &Privileges.Privileges[0].Luid))
        return FALSE;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
        return FALSE;
    SetLastError(ERROR_SUCCESS);
    Ret = AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) &&
          GetLastError() != ERROR_NOT_ALL_ASSIGNED;
    CloseHandle(Token);
    return Ret;
}

static BOOL EnableShutdownPrivilege(VOID)
{
    return SetShutdownPrivilege(SE_PRIVILEGE_ENABLED);
}

static BOOL IsServerAvailable(DWORD Error)
{
    return Error != RPC_S_SERVER_UNAVAILABLE && Error != ERROR_FILE_NOT_FOUND &&
           Error != RPC_S_UNKNOWN_IF && Error != RPC_S_PROCNUM_OUT_OF_RANGE &&
           Error != RPC_S_SERVER_TOO_BUSY;
}

START_TEST(ShutdownCallsPrivilege)
{
    static WCHAR Message[] = L"api test";
    BOOL Ret;
    DWORD Error;

    if (!EnableShutdownPrivilege())
    {
        skip("SeShutdownPrivilege is not held by this token\n");
        return;
    }

    /* With no shutdown pending the answer is the "none in progress" one */
    SetLastError(0xdeadbeef);
    Ret = AbortSystemShutdownW(NULL);
    Error = GetLastError();
    if (!Ret && !IsServerAvailable(Error))
    {
        skip("The shutdown interface is not available (%lu)\n", Error);
        return;
    }
    ok(!Ret, "AbortSystemShutdownW with no shutdown pending succeeded\n");
    ok(Error == ERROR_NO_SHUTDOWN_IN_PROGRESS, "AbortSystemShutdownW error %lu, expected %u\n",
       Error, ERROR_NO_SHUTDOWN_IN_PROGRESS);

    /* A shutdown with a long timeout is started and aborted at once */
    SetLastError(0xdeadbeef);
    Ret = InitiateSystemShutdownW(NULL, Message, 3600, FALSE, FALSE);
    Error = GetLastError();
    ok(Ret, "InitiateSystemShutdownW failed with %lu\n", Error);
    if (Ret)
    {
        SetLastError(0xdeadbeef);
        Ret = AbortSystemShutdownW(NULL);
        Error = GetLastError();
        ok(Ret, "AbortSystemShutdownW of the pending shutdown failed with %lu\n", Error);
    }

    /* and nothing is pending afterwards */
    SetLastError(0xdeadbeef);
    Ret = AbortSystemShutdownW(NULL);
    Error = GetLastError();
    ok(!Ret, "AbortSystemShutdownW succeeded with nothing pending\n");
    ok(Error == ERROR_NO_SHUTDOWN_IN_PROGRESS, "AbortSystemShutdownW error %lu, expected %u\n",
       Error, ERROR_NO_SHUTDOWN_IN_PROGRESS);

    /* With nothing pending the abort answers the same when the privilege is disabled, and when it is removed
       from the token (the last cell: a removed privilege does not come back) */
    if (SetShutdownPrivilege(0))
    {
        SetLastError(0xdeadbeef);
        Ret = AbortSystemShutdownW(NULL);
        Error = GetLastError();
        ok(!Ret, "AbortSystemShutdownW succeeded with nothing pending\n");
        ok(Error == ERROR_NO_SHUTDOWN_IN_PROGRESS, "disabled: AbortSystemShutdownW error %lu, expected %u\n",
           Error, ERROR_NO_SHUTDOWN_IN_PROGRESS);
    }
    if (SetShutdownPrivilege(SE_PRIVILEGE_REMOVED))
    {
        SetLastError(0xdeadbeef);
        Ret = AbortSystemShutdownW(NULL);
        Error = GetLastError();
        ok(!Ret, "AbortSystemShutdownW succeeded with nothing pending\n");
        ok(Error == ERROR_NO_SHUTDOWN_IN_PROGRESS, "removed: AbortSystemShutdownW error %lu, expected %u\n",
           Error, ERROR_NO_SHUTDOWN_IN_PROGRESS);
    }
}
