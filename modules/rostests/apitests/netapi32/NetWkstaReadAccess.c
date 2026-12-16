/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     NetWkstaGetInfo levels 102 and 502 and NetWkstaUserEnum answer an administrator only;
 *              levels 100 and 101 answer every caller
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10: as a standard user levels 100 and 101 return data, 102 and 502 return 5
 * (ERROR_ACCESS_DENIED), NetWkstaUserEnum levels 0 and 1 return 5. The standard user is a filtered thread
 * token of the administrator running the test (Administrators deny-only, no privileges), or the process itself
 * when it is not an administrator.
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winnt.h>
#include <lm.h>

static HANDLE StdImpersonation;
static BOOL ProcessIsAdmin;

static BOOL
IsAdminNow(void)
{
    SID_IDENTIFIER_AUTHORITY Nt = {SECURITY_NT_AUTHORITY};
    PSID Admins = NULL;
    BOOL Member = FALSE;

    if (!AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &Admins))
        return FALSE;
    if (!CheckTokenMembership(NULL, Admins, &Member))
        Member = FALSE;
    FreeSid(Admins);
    return Member;
}

static BOOL
InitTokens(void)
{
    SID_IDENTIFIER_AUTHORITY Nt = {SECURITY_NT_AUTHORITY};
    HANDLE Process, Filtered = NULL;
    PSID Admins = NULL;
    SID_AND_ATTRIBUTES Deny;
    BOOL Ok;

    ProcessIsAdmin = IsAdminNow();
    if (!ProcessIsAdmin)
        return TRUE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &Process))
    {
        skip("OpenProcessToken failed: %lu\n", GetLastError());
        return FALSE;
    }
    if (!AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &Admins))
    {
        CloseHandle(Process);
        return FALSE;
    }
    Deny.Sid = Admins;
    Deny.Attributes = 0;
    Ok = CreateRestrictedToken(Process, DISABLE_MAX_PRIVILEGE, 1, &Deny, 0, NULL, 0, NULL, &Filtered);
    if (!Ok)
    {
        skip("CreateRestrictedToken failed: %lu\n", GetLastError());
    }
    else
    {
        Ok = DuplicateTokenEx(Filtered, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation,
                              TokenImpersonation, &StdImpersonation);
        if (!Ok)
            skip("DuplicateTokenEx failed: %lu\n", GetLastError());
        CloseHandle(Filtered);
    }
    FreeSid(Admins);
    CloseHandle(Process);
    return Ok;
}

static BOOL
BeStandard(void)
{
    if (!StdImpersonation)
        return TRUE;
    if (!ImpersonateLoggedOnUser(StdImpersonation))
    {
        ok(0, "ImpersonateLoggedOnUser failed: %lu\n", GetLastError());
        return FALSE;
    }
    return TRUE;
}

static void
BeSelf(void)
{
    if (StdImpersonation)
        RevertToSelf();
}

static const DWORD InfoLevels[] = { 100, 101, 102, 502 };
static const DWORD UserLevels[] = { 0, 1 };

static void
CheckCalls(BOOL Standard)
{
    LPBYTE Buffer;
    DWORD i, Read, Total, Resume;
    NET_API_STATUS st;

    for (i = 0; i < ARRAYSIZE(InfoLevels); i++)
    {
        BOOL Open = (InfoLevels[i] == 100 || InfoLevels[i] == 101);

        Buffer = NULL;
        st = NetWkstaGetInfo(NULL, InfoLevels[i], &Buffer);
        if (Standard && !Open)
            ok(st == ERROR_ACCESS_DENIED, "NetWkstaGetInfo(%lu) as a standard user: %lu\n", InfoLevels[i], st);
        else
            ok(st == NERR_Success, "NetWkstaGetInfo(%lu) as %s: %lu\n", InfoLevels[i],
               Standard ? "a standard user" : "an administrator", st);
        if (st == NERR_Success)
            ok(Buffer != NULL, "NetWkstaGetInfo(%lu) returned no buffer\n", InfoLevels[i]);
        else
            ok(Buffer == NULL, "NetWkstaGetInfo(%lu) returned a buffer with %lu\n", InfoLevels[i], st);
        if (Buffer)
            NetApiBufferFree(Buffer);
    }

    for (i = 0; i < ARRAYSIZE(UserLevels); i++)
    {
        Buffer = NULL;
        Read = Total = Resume = 0;
        st = NetWkstaUserEnum(NULL, UserLevels[i], &Buffer, MAX_PREFERRED_LENGTH, &Read, &Total, &Resume);
        if (Standard)
        {
            ok(st == ERROR_ACCESS_DENIED, "NetWkstaUserEnum(%lu) as a standard user: %lu\n", UserLevels[i], st);
            ok(Read == 0, "NetWkstaUserEnum(%lu) as a standard user read %lu entries\n", UserLevels[i], Read);
        }
        else
            ok(st == NERR_Success, "NetWkstaUserEnum(%lu) as an administrator: %lu\n", UserLevels[i], st);
        if (Buffer)
            NetApiBufferFree(Buffer);
    }
}

START_TEST(NetWkstaReadAccess)
{
    if (!InitTokens())
        return;

    if (BeStandard())
    {
        CheckCalls(TRUE);
        BeSelf();
    }

    if (ProcessIsAdmin)
        CheckCalls(FALSE);
    else
        skip("Not an administrator: the administrator calls are not run\n");

    if (StdImpersonation)
        CloseHandle(StdImpersonation);
}
