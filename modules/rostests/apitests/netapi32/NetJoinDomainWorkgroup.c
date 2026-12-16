/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     NetJoinDomain to a workgroup changes the workgroup for an administrator only
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The workgroup service changes the workgroup name for an administrator only. A caller that is not an administrator
 * gets ERROR_ACCESS_DENIED and the name stays; an administrator changes it (and the test puts it back).
 * The standard user is the process itself when it is not an administrator, otherwise a filtered thread token
 * (Administrators deny-only, no privileges), as in NetScheduleJob.
 * The error Windows returns to a standard user is not measured (VERIFY ON ORACLE).
 *
 * The computer name path of the System dialog (SetComputerNameExW with the name the computer has) is run
 * as both too: the administrator may set it.
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winnt.h>
#include <lm.h>

#define TEST_WORKGROUP L"K18TESTWG"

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

/* The current join name and status; returns FALSE if they cannot be read */
static BOOL
GetJoin(PWSTR Name, SIZE_T Characters, NETSETUP_JOIN_STATUS *Status)
{
    LPWSTR Buffer = NULL;
    NET_API_STATUS st;

    st = NetGetJoinInformation(NULL, &Buffer, Status);
    ok(st == NERR_Success, "NetGetJoinInformation: %lu\n", st);
    if (st != NERR_Success)
        return FALSE;
    Name[0] = UNICODE_NULL;
    if (Buffer)
    {
        lstrcpynW(Name, Buffer, (int)Characters);
        NetApiBufferFree(Buffer);
    }
    return TRUE;
}

START_TEST(NetJoinDomainWorkgroup)
{
    WCHAR Original[DNLEN + 1], Now[DNLEN + 1], Computer[MAX_COMPUTERNAME_LENGTH + 1];
    NETSETUP_JOIN_STATUS OriginalStatus, NowStatus;
    DWORD Size;
    NET_API_STATUS st;
    BOOL Ret;

    if (!InitTokens())
        return;
    if (!GetJoin(Original, _countof(Original), &OriginalStatus))
        return;
    if (OriginalStatus != NetSetupWorkgroupName || Original[0] == UNICODE_NULL)
    {
        skip("Not in a workgroup (status %d)\n", OriginalStatus);
        return;
    }

    /* The standard user: refused, nothing changes */
    if (BeStandard())
    {
        st = NetJoinDomain(NULL, TEST_WORKGROUP, NULL, NULL, NULL, 0);
        BeSelf();
        ok(st == ERROR_ACCESS_DENIED, "NetJoinDomain as a standard user: %lu\n", st);
        if (GetJoin(Now, _countof(Now), &NowStatus))
        {
            ok(NowStatus == NetSetupWorkgroupName, "Status %d after the refusal\n", NowStatus);
            ok(lstrcmpiW(Now, Original) == 0, "Workgroup '%S' after the refusal, was '%S'\n", Now, Original);
            if (lstrcmpiW(Now, Original) != 0 && ProcessIsAdmin)
                NetJoinDomain(NULL, Original, NULL, NULL, NULL, 0);
        }
    }

    /* The administrator: changed, then put back */
    if (ProcessIsAdmin)
    {
        st = NetJoinDomain(NULL, TEST_WORKGROUP, NULL, NULL, NULL, 0);
        ok(st == NERR_Success, "NetJoinDomain as an administrator: %lu\n", st);
        if (GetJoin(Now, _countof(Now), &NowStatus))
        {
            ok(NowStatus == NetSetupWorkgroupName, "Status %d after the change\n", NowStatus);
            ok(lstrcmpiW(Now, TEST_WORKGROUP) == 0, "Workgroup '%S' after the change\n", Now);
        }
        st = NetJoinDomain(NULL, Original, NULL, NULL, NULL, 0);
        ok(st == NERR_Success, "NetJoinDomain back to '%S': %lu\n", Original, st);
        if (GetJoin(Now, _countof(Now), &NowStatus))
            ok(lstrcmpiW(Now, Original) == 0, "Workgroup '%S' at the end, was '%S'\n", Now, Original);
    }
    else
    {
        skip("Not an administrator: the change is not run\n");
    }

    /* The computer name path of the System dialog, with the name the computer has */
    Size = _countof(Computer);
    if (GetComputerNameExW(ComputerNamePhysicalDnsHostname, Computer, &Size))
    {
        if (BeStandard())
        {
            Ret = SetComputerNameExW(ComputerNamePhysicalDnsHostname, Computer);
            trace("SetComputerNameExW as a standard user: %d (error %lu)\n", Ret, Ret ? 0 : GetLastError());
            BeSelf();
        }
        if (ProcessIsAdmin)
        {
            Ret = SetComputerNameExW(ComputerNamePhysicalDnsHostname, Computer);
            ok(Ret, "SetComputerNameExW as an administrator: %lu\n", GetLastError());
        }
    }
    else
    {
        skip("GetComputerNameExW failed: %lu\n", GetLastError());
    }

    if (StdImpersonation)
        CloseHandle(StdImpersonation);
}
