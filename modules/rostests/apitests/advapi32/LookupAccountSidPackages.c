/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LookupAccountSid names the two groups of all application packages
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The permissions dialog shows these accounts by name only when the lookup resolves them. The domain
 * is the one measured on Windows 10 19045.
 */

#include "precomp.h"
#include <sddl.h>

static void CheckPackageGroup(PCSTR Text, PCWSTR ExpectedName)
{
    WCHAR Name[256], Domain[256];
    DWORD NameLength = RTL_NUMBER_OF(Name), DomainLength = RTL_NUMBER_OF(Domain);
    SID_NAME_USE Use = (SID_NAME_USE)0;
    PSID Sid = NULL, Back;
    BYTE Buffer[SECURITY_MAX_SID_SIZE];
    DWORD BackLength = sizeof(Buffer);
    WCHAR BackDomain[256];
    DWORD BackDomainLength = RTL_NUMBER_OF(BackDomain);
    BOOL Ok;

    ok(ConvertStringSidToSidA(Text, &Sid), "%s: ConvertStringSidToSid failed: %lu\n", Text, GetLastError());
    if (!Sid)
        return;

    Ok = LookupAccountSidW(NULL, Sid, Name, &NameLength, Domain, &DomainLength, &Use);
    ok(Ok, "%s: LookupAccountSid failed: %lu\n", Text, GetLastError());
    if (Ok)
    {
        ok(wcscmp(Name, ExpectedName) == 0, "%s: name '%ls', expected '%ls'\n", Text, Name, ExpectedName);
        ok(wcscmp(Domain, L"APPLICATION PACKAGE AUTHORITY") == 0, "%s: domain '%ls'\n", Text, Domain);
        ok(Use == SidTypeWellKnownGroup && Use == 5, "%s: use %d\n", Text, Use);

        /* and back from the name */
        Back = (PSID)Buffer;
        Use = (SID_NAME_USE)0;
        Ok = LookupAccountNameW(NULL, Name, Back, &BackLength, BackDomain, &BackDomainLength, &Use);
        ok(Ok, "%s: LookupAccountName of '%ls' failed: %lu\n", Text, Name, GetLastError());
        if (Ok)
            ok(EqualSid(Back, Sid), "%s: the name '%ls' gives another SID\n", Text, Name);
    }
    LocalFree(Sid);
}

/* No account: the lookup fails with ERROR_NONE_MAPPED, as on Windows 10 19045 */
static void CheckUnmapped(PCSTR Text)
{
    WCHAR Name[256], Domain[256];
    DWORD NameLength = RTL_NUMBER_OF(Name), DomainLength = RTL_NUMBER_OF(Domain);
    SID_NAME_USE Use = (SID_NAME_USE)0;
    PSID Sid = NULL;
    BOOL Ok;

    ok(ConvertStringSidToSidA(Text, &Sid), "%s: ConvertStringSidToSid failed: %lu\n", Text, GetLastError());
    if (!Sid)
        return;
    SetLastError(0xdeadbeef);
    Ok = LookupAccountSidW(NULL, Sid, Name, &NameLength, Domain, &DomainLength, &Use);
    ok(!Ok, "%s: LookupAccountSid succeeded: '%ls'\n", Text, Name);
    ok(GetLastError() == ERROR_NONE_MAPPED, "%s: error %lu\n", Text, GetLastError());
    LocalFree(Sid);
}

START_TEST(LookupAccountSidPackages)
{
    CheckPackageGroup("S-1-15-2-1", L"ALL APPLICATION PACKAGES");
    CheckPackageGroup("S-1-15-2-2", L"ALL RESTRICTED APPLICATION PACKAGES");
    CheckUnmapped("S-1-15-2");
    CheckUnmapped("S-1-15-3");
    CheckUnmapped("S-1-15-2-3");
    CheckUnmapped("S-1-15-2-1024");
    CheckUnmapped("S-1-15-2-4029061650-1208389157-1406561959-2701391244-2083355002-1934912689-929538357");
}
