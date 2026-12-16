/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LsaLookupNames2 splits a name at the domain separator only within its counted length
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <ndk/umtypes.h>
#include <ntsecapi.h>

static void InitCounted(PLSA_UNICODE_STRING String, PCWSTR Text, ULONG Chars)
{
    String->Buffer = (PWSTR)Text;
    String->Length = (USHORT)(Chars * sizeof(WCHAR));
    String->MaximumLength = String->Length;
}

static NTSTATUS Lookup(LSA_HANDLE Policy, PLSA_UNICODE_STRING Name, PSID *Sid, SID_NAME_USE *Use,
                       PWSTR DomainBuffer, ULONG DomainChars)
{
    PLSA_REFERENCED_DOMAIN_LIST Domains = NULL;
    PLSA_TRANSLATED_SID2 Sids = NULL;
    NTSTATUS Status;

    *Sid = NULL;
    DomainBuffer[0] = UNICODE_NULL;
    Status = LsaLookupNames2(Policy, 0, 1, Name, &Domains, &Sids);
    if (Sids != NULL && Sids[0].Use != SidTypeUnknown && Sids[0].Sid != NULL)
    {
        ULONG Length = GetLengthSid(Sids[0].Sid);

        *Sid = HeapAlloc(GetProcessHeap(), 0, Length);
        CopySid(Length, *Sid, Sids[0].Sid);
        *Use = Sids[0].Use;
        if (Sids[0].DomainIndex >= 0 && Domains != NULL && (ULONG)Sids[0].DomainIndex < Domains->Entries)
        {
            PLSA_UNICODE_STRING Domain = &Domains->Domains[Sids[0].DomainIndex].Name;

            if (Domain->Length / sizeof(WCHAR) < DomainChars)
            {
                RtlCopyMemory(DomainBuffer, Domain->Buffer, Domain->Length);
                DomainBuffer[Domain->Length / sizeof(WCHAR)] = UNICODE_NULL;
            }
        }
    }
    if (Domains != NULL)
        LsaFreeMemory(Domains);
    if (Sids != NULL)
        LsaFreeMemory(Sids);
    return Status;
}

/* The first Chars characters of Text, looked up, give the answer that Reference gives */
static void CheckSameAnswer(LSA_HANDLE Policy, PCWSTR Text, ULONG Chars, PCWSTR Reference, const char *What)
{
    LSA_UNICODE_STRING Name, RefName;
    WCHAR Domain[64], RefDomain[64];
    SID_NAME_USE Use = SidTypeUnknown, RefUse = SidTypeUnknown;
    PSID Sid, RefSid;
    NTSTATUS Status, RefStatus;

    InitCounted(&Name, Text, Chars);
    InitCounted(&RefName, Reference, (ULONG)wcslen(Reference));
    RefStatus = Lookup(Policy, &RefName, &RefSid, &RefUse, RefDomain, 64);
    Status = Lookup(Policy, &Name, &Sid, &Use, Domain, 64);
    ok(Status == RefStatus, "%s: status %08lx, expected %08lx\n", What, Status, RefStatus);
    ok(Use == RefUse, "%s: use %d, expected %d\n", What, Use, RefUse);
    ok(wcscmp(Domain, RefDomain) == 0, "%s: domain '%ls', expected '%ls'\n", What, Domain, RefDomain);
    ok((Sid == NULL) == (RefSid == NULL), "%s: SID %p, reference %p\n", What, Sid, RefSid);
    if (Sid != NULL && RefSid != NULL)
        ok(EqualSid(Sid, RefSid), "%s: SIDs differ\n", What);
    if (Sid != NULL)
        HeapFree(GetProcessHeap(), 0, Sid);
    if (RefSid != NULL)
        HeapFree(GetProcessHeap(), 0, RefSid);
}

START_TEST(LsaLookupNameSplit)
{
    /* The text after the counted part has a separator in it */
    static const WCHAR Counted1[] = L"Administrators\\Guest";
    static const WCHAR Counted2[] = L"Everyone\\x\\y";
    LSA_OBJECT_ATTRIBUTES Attributes = {0};
    LSA_HANDLE Policy;
    NTSTATUS Status;

    Status = LsaOpenPolicy(NULL, &Attributes, POLICY_LOOKUP_NAMES, &Policy);
    ok(Status == STATUS_SUCCESS, "LsaOpenPolicy returned %08lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;

    /* Separator inside the counted length: unchanged */
    CheckSameAnswer(Policy, L"BUILTIN\\Administrators", 22, L"BUILTIN\\Administrators", "domain and account");
    CheckSameAnswer(Policy, L"Administrators", 14, L"Administrators", "account only");
    CheckSameAnswer(Policy, L"NoSuchDomainX\\Administrators", 27, L"NoSuchDomainX\\Administrators", "unknown domain");

    /* Separator only after the counted length: the name is the counted part */
    CheckSameAnswer(Policy, Counted1, 14, L"Administrators", "separator after the count");
    CheckSameAnswer(Policy, Counted2, 8, L"Everyone", "separators after the count");

    /* Separator is the last counted character, and the first one */
    CheckSameAnswer(Policy, L"BUILTIN\\Administrators", 8, L"BUILTIN\\", "separator last");
    CheckSameAnswer(Policy, L"\\Administrators", 15, L"\\Administrators", "separator first");

    LsaClose(Policy);
}
