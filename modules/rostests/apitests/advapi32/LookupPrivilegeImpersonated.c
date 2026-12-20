/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LookupPrivilegeValueW of a privilege name gives the same value for the process token, for a thread
 *              that impersonates its own token, and for a thread that impersonates a standard user (interactive
 *              and network logons); a name that is no privilege is ERROR_NO_SUCH_PRIVILEGE. The result for a
 *              thread at the identification level and for the anonymous user is printed, not checked.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <lm.h>

static WCHAR TestPassword[] = L"Lookup-Priv-2026!";
static LUID g_Plain;

static void CheckLookup(PCSTR Name)
{
    LUID Luid = {0xdead, 0xbeef};
    WCHAR Back[64];
    DWORD Length = RTL_NUMBER_OF(Back);
    BOOL Ret;

    Ret = LookupPrivilegeValueW(NULL, L"SeShutdownPrivilege", &Luid);
    ok(Ret, "%s: LookupPrivilegeValueW failed with %lu\n", Name, GetLastError());
    if (Ret)
    {
        ok(Luid.LowPart == g_Plain.LowPart && Luid.HighPart == g_Plain.HighPart,
           "%s: value %lx:%lx, the process token's lookup gave %lx:%lx\n", Name,
           Luid.HighPart, Luid.LowPart, g_Plain.HighPart, g_Plain.LowPart);
        Ret = LookupPrivilegeNameW(NULL, &Luid, Back, &Length);
        ok(Ret, "%s: LookupPrivilegeNameW failed with %lu\n", Name, GetLastError());
        if (Ret)
            ok(!wcscmp(Back, L"SeShutdownPrivilege"), "%s: name %ls\n", Name, Back);
    }

    SetLastError(0xdeadbeef);
    Ret = LookupPrivilegeValueW(NULL, L"SeNoSuchThingPrivilege", &Luid);
    ok(!Ret, "%s: an unknown privilege name was found\n", Name);
    ok(GetLastError() == ERROR_NO_SUCH_PRIVILEGE, "%s: error %lu, expected %u\n", Name, GetLastError(),
       ERROR_NO_SUCH_PRIVILEGE);
}

static void PrintLookup(PCSTR Name)
{
    LUID Luid;
    BOOL Ret;

    SetLastError(0xdeadbeef);
    Ret = LookupPrivilegeValueW(NULL, L"SeShutdownPrivilege", &Luid);
    trace("LPV %s: LookupPrivilegeValueW=%d error=%lu\n", Name, Ret, Ret ? 0 : GetLastError());
}

static void TestType(PCWSTR User, DWORD Type, PCSTR Name)
{
    HANDLE Token = NULL;

    if (!LogonUserW((LPWSTR)User, L".", TestPassword, Type, LOGON32_PROVIDER_DEFAULT, &Token))
    {
        ok(0, "%s: LogonUser failed: %lu\n", Name, GetLastError());
        return;
    }
    ok(ImpersonateLoggedOnUser(Token), "%s: ImpersonateLoggedOnUser failed: %lu\n", Name, GetLastError());
    CheckLookup(Name);
    RevertToSelf();
    CloseHandle(Token);
}

START_TEST(LookupPrivilegeImpersonated)
{
    WCHAR User[32];
    USER_INFO_1 Info;
    DWORD Err, Try;
    NET_API_STATUS Status = NERR_UserExists;

    ok(LookupPrivilegeValueW(NULL, L"SeShutdownPrivilege", &g_Plain), "LookupPrivilegeValueW failed with %lu\n",
       GetLastError());
    CheckLookup("process token");

    if (ImpersonateSelf(SecurityImpersonation))
    {
        CheckLookup("self, impersonation level");
        RevertToSelf();
    }
    if (ImpersonateSelf(SecurityIdentification))
    {
        PrintLookup("self, identification level");
        RevertToSelf();
    }
    if (ImpersonateAnonymousToken(GetCurrentThread()))
    {
        PrintLookup("anonymous");
        RevertToSelf();
    }

    for (Try = 0; Try < 5 && Status == NERR_UserExists; Try++)
    {
        StringCchPrintfW(User, RTL_NUMBER_OF(User), L"lpv%lx", (GetTickCount() + Try * 7919) & 0xffffff);
        ZeroMemory(&Info, sizeof(Info));
        Info.usri1_name = User;
        Info.usri1_password = TestPassword;
        Info.usri1_priv = USER_PRIV_USER;
        Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
        Status = NetUserAdd(NULL, 1, (PBYTE)&Info, &Err);
    }
    if (Status == ERROR_ACCESS_DENIED)
    {
        skip("NetUserAdd needs an elevated administrator\n");
        return;
    }
    ok(Status == NERR_Success, "NetUserAdd failed: %lu\n", Status);
    if (Status != NERR_Success)
        return;

    TestType(User, LOGON32_LOGON_INTERACTIVE, "standard user, interactive");
    TestType(User, LOGON32_LOGON_NETWORK_CLEARTEXT, "standard user, network");

    NetUserDel(NULL, User);
}
