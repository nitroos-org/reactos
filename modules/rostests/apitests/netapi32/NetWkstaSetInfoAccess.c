/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     NetWkstaSetInfo changes the workstation settings for an administrator only
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A caller that is not an administrator gets ERROR_ACCESS_DENIED and the setting stays, as on Windows;
 * an administrator sets the value the computer has. The standard user is the process itself when it is
 * not an administrator, otherwise a filtered thread token (Administrators deny-only, no privileges).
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

/* The keep-connection time the computer has; 0 if it cannot be read */
static DWORD
GetKeepConn(void)
{
    LPBYTE Buffer = NULL;
    NET_API_STATUS st;
    DWORD Value = 0;

    st = NetWkstaGetInfo(NULL, 502, &Buffer);
    ok(st == NERR_Success, "NetWkstaGetInfo(502): %lu\n", st);
    if (st == NERR_Success && Buffer)
        Value = ((PWKSTA_INFO_502)Buffer)->wki502_keep_conn;
    if (Buffer)
        NetApiBufferFree(Buffer);
    return Value;
}

START_TEST(NetWkstaSetInfoAccess)
{
    WKSTA_INFO_1013 Info;
    NET_API_STATUS st;
    DWORD Original, Now, ParmErr;

    if (!InitTokens())
        return;
    Original = GetKeepConn();
    if (Original == 0)
    {
        skip("The keep-connection time cannot be read\n");
        return;
    }

    /* The standard user: refused, nothing changes */
    if (BeStandard())
    {
        Info.wki1013_keep_conn = (Original == 600) ? 601 : 600;
        ParmErr = 0;
        st = NetWkstaSetInfo(NULL, 1013, (LPBYTE)&Info, &ParmErr);
        BeSelf();
        ok(st == ERROR_ACCESS_DENIED, "NetWkstaSetInfo(1013) as a standard user: %lu\n", st);

        Now = GetKeepConn();
        ok(Now == Original, "Keep-connection time %lu after the refusal, was %lu\n", Now, Original);
        if (Now != Original && ProcessIsAdmin)
        {
            Info.wki1013_keep_conn = Original;
            NetWkstaSetInfo(NULL, 1013, (LPBYTE)&Info, &ParmErr);
        }
    }

    /* The administrator: the value the computer has is set */
    if (ProcessIsAdmin)
    {
        Info.wki1013_keep_conn = Original;
        ParmErr = 0;
        st = NetWkstaSetInfo(NULL, 1013, (LPBYTE)&Info, &ParmErr);
        ok(st == NERR_Success, "NetWkstaSetInfo(1013) as an administrator: %lu\n", st);
        Now = GetKeepConn();
        ok(Now == Original, "Keep-connection time %lu at the end, was %lu\n", Now, Original);
    }
    else
    {
        skip("Not an administrator: the change is not run\n");
    }

    if (StdImpersonation)
        CloseHandle(StdImpersonation);
}
