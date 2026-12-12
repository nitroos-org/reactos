/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The service's classification of its callers by token: who is refused, who may do what
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsvc.h>
#include <sddl.h>
#include "appxcore.h"
#include "appxsvc_c.h"

typedef LONG (NTAPI *PFN_CreateLowBox)(PHANDLE, HANDLE, ACCESS_MASK, PVOID, PSID, ULONG, PVOID, ULONG, HANDLE *);
static UCHAR AcPackage[] = { 1, 8, 0, 0, 0, 0, 0, 15, 2, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0,
                             4, 0, 0, 0, 5, 0, 0, 0, 6, 0, 0, 0, 7, 0, 0, 0 };

static BOOL IsAdmin(HANDLE Token)
{
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    PSID Admins;
    HANDLE Copy;
    BOOL Member = FALSE;

    /* CheckTokenMembership wants an impersonation token */
    if (!DuplicateTokenEx(Token, TOKEN_QUERY | TOKEN_DUPLICATE, NULL, SecurityImpersonation, TokenImpersonation, &Copy))
        return FALSE;
    AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins);
    if (!CheckTokenMembership(Copy, Admins, &Member)) Member = FALSE;
    FreeSid(Admins);
    CloseHandle(Copy);
    return Member;
}

START_TEST(AppxCaller)
{
    HANDLE Self, Primary, Identify, Impersonate, Restricted, Filtered, Lowbox = NULL, Anonymous = NULL;
    SID_IDENTIFIER_AUTHORITY World = { SECURITY_WORLD_SID_AUTHORITY }, Nt = { SECURITY_NT_AUTHORITY };
    SID_AND_ATTRIBUTES Restrict, Disable;
    PSID Everyone, Admins;
    struct appx_caller Caller;
    DWORD Error, Kind;
    PFN_CreateLowBox pNtCreateLowBoxToken = (PFN_CreateLowBox)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateLowBoxToken");
    BOOL SelfAdmin;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &Self))
    {
        skip("no process token\n");
        return;
    }
    SelfAdmin = IsAdmin(Self);
    AllocateAndInitializeSid(&World, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone);
    AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins);

    /* the process's own token: a primary token is taken as it is */
    Error = appx_caller_from_token(Self, &Caller);
    ok(Error == ERROR_SUCCESS, "the process token: %lu\n", Error);
    if (!Error)
    {
        ok(Caller.administrator == SelfAdmin, "administrator %d, expected %d\n", Caller.administrator, SelfAdmin);
        ok(Caller.user && IsValidSid(Caller.user), "no user\n");
        for (Kind = APPXSVC_OP_ADD; Kind <= APPXSVC_OP_REMOVE_ALL_USERS; Kind++)
        {
            BOOL Needs = Kind == APPXSVC_OP_PROVISION || Kind == APPXSVC_OP_DEPROVISION || Kind == APPXSVC_OP_REMOVE_ALL_USERS;

            ok(appx_caller_may(&Caller, Kind) == (!Needs || SelfAdmin), "kind %lu: may %d\n", Kind, appx_caller_may(&Caller, Kind));
        }
        ok(!appx_caller_may(&Caller, 0) && !appx_caller_may(&Caller, 8) && !appx_caller_may(&Caller, 0xFFFFFFFF), "an unknown kind is allowed\n");
        appx_caller_free(&Caller);
    }

    /* an impersonation token that can be acted for, and one that only identifies */
    ok(DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Impersonate), "DuplicateTokenEx failed\n");
    Error = appx_caller_from_token(Impersonate, &Caller);
    ok(Error == ERROR_SUCCESS, "an impersonation token: %lu\n", Error);
    if (!Error) appx_caller_free(&Caller);
    ok(DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityIdentification, TokenImpersonation, &Identify), "DuplicateTokenEx failed\n");
    /* the service only identifies callers (option O1): an identification-level token is taken, and what the service keeps of any
     * caller is an identification-level copy that can be asked questions but never impersonated */
    Error = appx_caller_from_token(Identify, &Caller);
    ok(Error == ERROR_SUCCESS, "an identify-level token: %lu\n", Error);
    if (!Error)
    {
        SECURITY_IMPERSONATION_LEVEL Level = SecurityImpersonation;
        DWORD Length;

        ok(GetTokenInformation(Caller.token, TokenImpersonationLevel, &Level, sizeof(Level), &Length) && Level == SecurityIdentification,
           "the kept token is at level %d\n", Level);
        appx_caller_free(&Caller);
    }
    Error = appx_caller_from_token(Impersonate, &Caller);
    if (!Error)
    {
        SECURITY_IMPERSONATION_LEVEL Level = SecurityImpersonation;
        DWORD Length;

        ok(GetTokenInformation(Caller.token, TokenImpersonationLevel, &Level, sizeof(Level), &Length) && Level == SecurityIdentification,
           "the token kept of an impersonation-level caller is at level %d\n", Level);
        appx_caller_free(&Caller);
    }
    {
        HANDLE Anon;

        if (DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityAnonymous, TokenImpersonation, &Anon))
        {
            Error = appx_caller_from_token(Anon, &Caller);
            ok(Error == ERROR_ACCESS_DENIED, "an anonymous-level token: %lu\n", Error);
            if (!Error) appx_caller_free(&Caller);
            CloseHandle(Anon);
        }
    }

    /* a restricted token (restricting SIDs), then the token of an elevated administrator that has Administrators denied only */
    Restrict.Sid = Everyone;
    Restrict.Attributes = 0;
    ok(CreateRestrictedToken(Self, 0, 0, NULL, 0, NULL, 1, &Restrict, &Restricted), "CreateRestrictedToken failed %lu\n", GetLastError());
    Error = appx_caller_from_token(Restricted, &Caller);
    ok(Error == ERROR_ACCESS_DENIED, "a restricted token: %lu\n", Error);
    if (!Error) appx_caller_free(&Caller);
    if (SelfAdmin)
    {
        Disable.Sid = Admins;
        Disable.Attributes = 0;
        ok(CreateRestrictedToken(Self, 0, 1, &Disable, 0, NULL, 0, NULL, &Filtered), "CreateRestrictedToken failed %lu\n", GetLastError());
        Error = appx_caller_from_token(Filtered, &Caller);
        ok(Error == ERROR_SUCCESS && !Caller.administrator, "an administrator with the group denied: %lu, administrator %d\n", Error, Caller.administrator);
        if (!Error)
        {
            ok(!appx_caller_may(&Caller, APPXSVC_OP_PROVISION), "provision allowed\n");
            ok(!appx_caller_may(&Caller, APPXSVC_OP_DEPROVISION), "deprovision allowed\n");
            ok(!appx_caller_may(&Caller, APPXSVC_OP_REMOVE_ALL_USERS), "remove for all users allowed\n");
            ok(appx_caller_may(&Caller, APPXSVC_OP_ADD) && appx_caller_may(&Caller, APPXSVC_OP_STAGE), "add or stage refused\n");
            appx_caller_free(&Caller);
        }
        CloseHandle(Filtered);
    }

    /* below Medium integrity: refused (finding H4); Medium is taken */
    {
        SID_IDENTIFIER_AUTHORITY Label = { SECURITY_MANDATORY_LABEL_AUTHORITY };
        PSID LowSid;
        HANDLE LowToken;

        AllocateAndInitializeSid(&Label, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &LowSid);
        if (DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &LowToken))
        {
            TOKEN_MANDATORY_LABEL Mandatory = { { LowSid, SE_GROUP_INTEGRITY } };

            ok(SetTokenInformation(LowToken, TokenIntegrityLevel, &Mandatory, sizeof(Mandatory)), "Low integrity: %lu\n", GetLastError());
            Error = appx_caller_from_token(LowToken, &Caller);
            ok(Error == ERROR_ACCESS_DENIED, "a Low integrity token: %lu\n", Error);
            if (!Error) appx_caller_free(&Caller);
            CloseHandle(LowToken);
        }
        FreeSid(LowSid);
    }

    /* the anonymous user */
    if (ImpersonateAnonymousToken(GetCurrentThread()))
    {
        OpenThreadToken(GetCurrentThread(), TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_IMPERSONATE, TRUE, &Anonymous);
        RevertToSelf();
        if (Anonymous)
        {
            Error = appx_caller_from_token(Anonymous, &Caller);
            ok(Error == ERROR_ACCESS_DENIED, "the anonymous token: %lu\n", Error);
            if (!Error) appx_caller_free(&Caller);
            CloseHandle(Anonymous);
        }
    }
    else
        skip("no anonymous token: %lu\n", GetLastError());

    /* an app container */
    if (pNtCreateLowBoxToken && DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Primary))
    {
        LONG Status = pNtCreateLowBoxToken(&Lowbox, Primary, TOKEN_ALL_ACCESS, NULL, (PSID)AcPackage, 0, NULL, 0, NULL);

        ok(Status == 0, "NtCreateLowBoxToken: %lx\n", Status);
        if (Status == 0)
        {
            Error = appx_caller_from_token(Lowbox, &Caller);
            ok(Error == ERROR_ACCESS_DENIED, "an app container token: %lu\n", Error);
            if (!Error) appx_caller_free(&Caller);
            CloseHandle(Lowbox);
        }
        CloseHandle(Primary);
    }
    else
        skip("no app container tokens\n");

    /* nothing at all */
    Error = appx_caller_from_token(NULL, &Caller);
    ok(Error == ERROR_ACCESS_DENIED, "no token: %lu\n", Error);
    Error = appx_caller_from_token((HANDLE)(ULONG_PTR)0x1234, &Caller);
    ok(Error == ERROR_ACCESS_DENIED, "a handle that is none: %lu\n", Error);

    CloseHandle(Restricted);
    CloseHandle(Identify);
    CloseHandle(Impersonate);
    FreeSid(Everyone);
    FreeSid(Admins);
    CloseHandle(Self);
}
