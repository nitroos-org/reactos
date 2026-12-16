/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     NetWkstaGetInfo levels 102 and 502 and NetWkstaUserEnum answer the callers that have the
 *              Administrators group or the LOCAL group enabled; levels 100 and 101 answer every caller
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 with UAC on: levels 102 and 502 and NetWkstaUserEnum 0 and 1 return 0 for an elevated
 * administrator, an unelevated administrator and a standard user running as a normal local process. They return
 * 5 (ERROR_ACCESS_DENIED) when the token does not have the LOCAL group (S-1-2-0) enabled (a deny-only LOCAL
 * flips the result from 0 to 5); levels 100 and 101 return data for every caller. An invalid level returns 124
 * (ERROR_INVALID_LEVEL) for every caller, also one without LOCAL.
 *
 * The callers are thread tokens made from the process token: "local" has the Administrators group deny-only
 * (and so is a standard user), "no LOCAL" has both Administrators and LOCAL deny-only.
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winnt.h>
#include <lm.h>

static HANDLE LocalToken;
static HANDLE NoLocalToken;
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

/* An impersonation token of the process token with the groups of Deny (Count of them) deny-only */
static BOOL
MakeToken(HANDLE Process, SID_AND_ATTRIBUTES *Deny, DWORD Count, HANDLE *Result)
{
    HANDLE Restricted = NULL;
    BOOL Ok;

    Ok = CreateRestrictedToken(Process, DISABLE_MAX_PRIVILEGE, Count, Deny, 0, NULL, 0, NULL, &Restricted);
    if (!Ok)
    {
        skip("CreateRestrictedToken failed: %lu\n", GetLastError());
        return FALSE;
    }
    Ok = DuplicateTokenEx(Restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation,
                          TokenImpersonation, Result);
    if (!Ok)
        skip("DuplicateTokenEx failed: %lu\n", GetLastError());
    CloseHandle(Restricted);
    return Ok;
}

static BOOL
InitTokens(void)
{
    SID_IDENTIFIER_AUTHORITY Nt = {SECURITY_NT_AUTHORITY};
    SID_IDENTIFIER_AUTHORITY Local = {SECURITY_LOCAL_SID_AUTHORITY};
    HANDLE Process;
    PSID Admins = NULL, LocalSid = NULL;
    SID_AND_ATTRIBUTES Deny[2];
    BOOL Ok = FALSE;

    ProcessIsAdmin = IsAdminNow();

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &Process))
    {
        skip("OpenProcessToken failed: %lu\n", GetLastError());
        return FALSE;
    }
    if (!AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &Admins) ||
        !AllocateAndInitializeSid(&Local, 1, SECURITY_LOCAL_RID, 0, 0, 0, 0, 0, 0, 0, &LocalSid))
        goto done;

    Deny[0].Sid = Admins;
    Deny[0].Attributes = 0;
    Deny[1].Sid = LocalSid;
    Deny[1].Attributes = 0;

    /* A caller that is not an administrator keeps its own token as the local caller */
    if (ProcessIsAdmin && !MakeToken(Process, Deny, 1, &LocalToken))
        goto done;
    Ok = MakeToken(Process, ProcessIsAdmin ? Deny : &Deny[1], ProcessIsAdmin ? 2 : 1, &NoLocalToken);

done:
    if (Admins)
        FreeSid(Admins);
    if (LocalSid)
        FreeSid(LocalSid);
    CloseHandle(Process);
    return Ok;
}

static BOOL
Be(HANDLE Token)
{
    if (!Token)
        return TRUE;
    if (!ImpersonateLoggedOnUser(Token))
    {
        ok(0, "ImpersonateLoggedOnUser failed: %lu\n", GetLastError());
        return FALSE;
    }
    return TRUE;
}

static const DWORD InfoLevels[] = { 100, 101, 102, 502 };
static const DWORD BadInfoLevels[] = { 0, 99, 103, 1013 };
static const DWORD UserLevels[] = { 0, 1 };

/* Granted: the caller has Administrators or LOCAL enabled */
static void
CheckCalls(const char *Who, BOOL Granted)
{
    LPBYTE Buffer;
    DWORD i, Read, Total, Resume;
    NET_API_STATUS st;

    for (i = 0; i < ARRAYSIZE(InfoLevels); i++)
    {
        BOOL Open = (InfoLevels[i] == 100 || InfoLevels[i] == 101);
        NET_API_STATUS Expected = (Open || Granted) ? NERR_Success : ERROR_ACCESS_DENIED;

        Buffer = NULL;
        st = NetWkstaGetInfo(NULL, InfoLevels[i], &Buffer);
        ok(st == Expected, "NetWkstaGetInfo(%lu) as %s: %lu, expected %lu\n", InfoLevels[i], Who, st, Expected);
        if (st == NERR_Success)
            ok(Buffer != NULL, "NetWkstaGetInfo(%lu) returned no buffer\n", InfoLevels[i]);
        else
            ok(Buffer == NULL, "NetWkstaGetInfo(%lu) returned a buffer with %lu\n", InfoLevels[i], st);
        if (Buffer)
            NetApiBufferFree(Buffer);
    }

    for (i = 0; i < ARRAYSIZE(BadInfoLevels); i++)
    {
        Buffer = NULL;
        st = NetWkstaGetInfo(NULL, BadInfoLevels[i], &Buffer);
        ok(st == ERROR_INVALID_LEVEL, "NetWkstaGetInfo(%lu) as %s: %lu\n", BadInfoLevels[i], Who, st);
        if (Buffer)
            NetApiBufferFree(Buffer);
    }

    for (i = 0; i < ARRAYSIZE(UserLevels); i++)
    {
        NET_API_STATUS Expected = Granted ? NERR_Success : ERROR_ACCESS_DENIED;

        Buffer = NULL;
        Read = Total = Resume = 0;
        st = NetWkstaUserEnum(NULL, UserLevels[i], &Buffer, MAX_PREFERRED_LENGTH, &Read, &Total, &Resume);
        ok(st == Expected, "NetWkstaUserEnum(%lu) as %s: %lu, expected %lu\n", UserLevels[i], Who, st, Expected);
        if (st != NERR_Success)
            ok(Read == 0, "NetWkstaUserEnum(%lu) as %s read %lu entries\n", UserLevels[i], Who, Read);
        if (Buffer)
            NetApiBufferFree(Buffer);
    }
}

START_TEST(NetWkstaReadAccess)
{
    if (!InitTokens())
        return;

    /* the process itself: an administrator, or the local caller that the test was started as */
    CheckCalls(ProcessIsAdmin ? "an administrator" : "a standard user", TRUE);

    if (LocalToken && Be(LocalToken))
    {
        CheckCalls("a standard user", TRUE);
        RevertToSelf();
    }

    if (Be(NoLocalToken))
    {
        CheckCalls("a caller without LOCAL", FALSE);
        RevertToSelf();
    }

    if (LocalToken)
        CloseHandle(LocalToken);
    if (NoLocalToken)
        CloseHandle(NoLocalToken);
}
