/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A lookup request holds at most 1000 names or 20480 SIDs; a counted name is used by whole characters
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <ndk/umtypes.h>
#include <ntsecapi.h>
#include <sddl.h>

#define MAX_NAMES   1000
#define MAX_SIDS    20480

static SID_IDENTIFIER_AUTHORITY WorldAuthority = {SECURITY_WORLD_SID_AUTHORITY};

static void FreeResults(PVOID Domains, PVOID Result)
{
    if (Domains != NULL)
        LsaFreeMemory(Domains);
    if (Result != NULL)
        LsaFreeMemory(Result);
}

static NTSTATUS LookupNames(LSA_HANDLE Policy, PLSA_UNICODE_STRING Names, ULONG Count)
{
    PLSA_REFERENCED_DOMAIN_LIST Domains = NULL;
    PLSA_TRANSLATED_SID2 Sids = NULL;
    NTSTATUS Status = LsaLookupNames2(Policy, 0, Count, Names, &Domains, &Sids);

    FreeResults(Domains, Sids);
    return Status;
}

static NTSTATUS LookupSids(LSA_HANDLE Policy, PSID *Sids, ULONG Count)
{
    PLSA_REFERENCED_DOMAIN_LIST Domains = NULL;
    PLSA_TRANSLATED_NAME Names = NULL;
    NTSTATUS Status = LsaLookupSids(Policy, Count, Sids, &Domains, &Names);

    FreeResults(Domains, Names);
    return Status;
}

static void TestNameCount(LSA_HANDLE Policy)
{
    static WCHAR Text[] = L"Administrators";
    PLSA_UNICODE_STRING Names;
    NTSTATUS Status;
    ULONG i;

    Names = HeapAlloc(GetProcessHeap(), 0, (MAX_NAMES + 1) * sizeof(*Names));
    if (Names == NULL)
    {
        skip("no memory\n");
        return;
    }
    for (i = 0; i < MAX_NAMES + 1; i++)
    {
        Names[i].Buffer = Text;
        Names[i].Length = sizeof(Text) - sizeof(WCHAR);
        Names[i].MaximumLength = sizeof(Text);
    }

    Status = LookupNames(Policy, Names, 1);
    ok(Status == STATUS_SUCCESS, "1 name: %08lx\n", Status);
    Status = LookupNames(Policy, Names, MAX_NAMES);
    ok(Status == STATUS_SUCCESS, "%d names: %08lx\n", MAX_NAMES, Status);
    Status = LookupNames(Policy, Names, MAX_NAMES + 1);
    ok(Status == STATUS_INVALID_PARAMETER, "%d names: %08lx\n", MAX_NAMES + 1, Status);
    /* and the server still answers */
    Status = LookupNames(Policy, Names, 1);
    ok(Status == STATUS_SUCCESS, "1 name after the refusal: %08lx\n", Status);
    HeapFree(GetProcessHeap(), 0, Names);
}

static void TestSidCount(LSA_HANDLE Policy)
{
    PSID Everyone, *Sids;
    NTSTATUS Status;
    ULONG i;

    if (!AllocateAndInitializeSid(&WorldAuthority, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone))
    {
        skip("no SID\n");
        return;
    }
    Sids = HeapAlloc(GetProcessHeap(), 0, (MAX_SIDS + 1) * sizeof(*Sids));
    if (Sids == NULL)
    {
        skip("no memory\n");
        FreeSid(Everyone);
        return;
    }
    for (i = 0; i < MAX_SIDS + 1; i++)
        Sids[i] = Everyone;

    Status = LookupSids(Policy, Sids, 1);
    ok(Status == STATUS_SUCCESS, "1 SID: %08lx\n", Status);
    Status = LookupSids(Policy, Sids, MAX_SIDS);
    ok(Status == STATUS_SUCCESS, "%d SIDs: %08lx\n", MAX_SIDS, Status);
    Status = LookupSids(Policy, Sids, MAX_SIDS + 1);
    ok(Status == STATUS_INVALID_PARAMETER, "%d SIDs: %08lx\n", MAX_SIDS + 1, Status);
    Status = LookupSids(Policy, Sids, 1);
    ok(Status == STATUS_SUCCESS, "1 SID after the refusal: %08lx\n", Status);
    HeapFree(GetProcessHeap(), 0, Sids);
    FreeSid(Everyone);
}

/* A counted name with an odd number of bytes: the whole characters are the name */
static void TestOddLength(LSA_HANDLE Policy)
{
    static WCHAR Text[] = L"AdministratorsX";
    LSA_UNICODE_STRING Name;
    PLSA_REFERENCED_DOMAIN_LIST Domains = NULL;
    PLSA_TRANSLATED_SID2 Sids = NULL;
    NTSTATUS Status;

    Name.Buffer = Text;
    Name.Length = 14 * sizeof(WCHAR) + 1;
    Name.MaximumLength = sizeof(Text);
    Status = LsaLookupNames2(Policy, 0, 1, &Name, &Domains, &Sids);
    ok(Status == STATUS_SUCCESS, "odd length: %08lx\n", Status);
    if (Sids != NULL)
    {
        ok(Sids[0].Use == SidTypeAlias, "odd length: use %d\n", Sids[0].Use);
        if (Sids[0].Sid != NULL)
        {
            PSID Expected;

            if (ConvertStringSidToSidW(L"S-1-5-32-544", &Expected))
            {
                ok(EqualSid(Sids[0].Sid, Expected), "odd length: not the Administrators alias\n");
                LocalFree(Expected);
            }
        }
    }
    FreeResults(Domains, Sids);
}

START_TEST(LsaLookupCounts)
{
    LSA_OBJECT_ATTRIBUTES Attributes = {0};
    LSA_HANDLE Policy;
    NTSTATUS Status;

    Status = LsaOpenPolicy(NULL, &Attributes, POLICY_LOOKUP_NAMES, &Policy);
    ok(Status == STATUS_SUCCESS, "LsaOpenPolicy returned %08lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;

    TestNameCount(Policy);
    TestSidCount(Policy);
    TestOddLength(Policy);
    LsaClose(Policy);
}
