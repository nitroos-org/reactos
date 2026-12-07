/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The lookup calls of the LSA judge the handle: its kind and the granted access
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <ntsecapi.h>

/*
 * Measured on Windows Server 2022 (10.0.20348.587), 64-bit process, LsaLookupNames2 and
 * LsaLookupSids with:
 *   a policy handle opened with POLICY_LOOKUP_NAMES                   0
 *   a policy handle opened without POLICY_LOOKUP_NAMES                0xC0000022 (STATUS_ACCESS_DENIED)
 *   a secret handle (DPAPI_SYSTEM, opened for SECRET_QUERY_VALUE)     0xC0000008 (STATUS_INVALID_HANDLE)
 * An account handle was not measured on the reference: the row of it expects the same status as
 * a secret handle (a handle of another kind), which is the rule applied to every non-policy kind.
 * A refused call leaves the handle usable.
 */

#define SECRET_SET_VALUE    0x00000001
#define ACCOUNT_VIEW        0x00000001

static void InitString(PLSA_UNICODE_STRING String, PCWSTR Text)
{
    String->Buffer = (PWSTR)Text;
    String->Length = (USHORT)(wcslen(Text) * sizeof(WCHAR));
    String->MaximumLength = String->Length + sizeof(WCHAR);
}

static void CheckLookups(PCSTR What, LSA_HANDLE Handle, NTSTATUS Expected)
{
    LSA_UNICODE_STRING Name;
    PLSA_REFERENCED_DOMAIN_LIST Domains;
    PLSA_TRANSLATED_SID Sids;
    PLSA_TRANSLATED_SID2 Sids2;
    PLSA_TRANSLATED_NAME Names;
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    PSID Sid = SidBuffer;
    DWORD SidLength = sizeof(SidBuffer);
    WCHAR Domain[256];
    DWORD DomainLength = RTL_NUMBER_OF(Domain);
    SID_NAME_USE Use;
    NTSTATUS Status;

    InitString(&Name, L"Administrators");
    ok(LookupAccountNameW(NULL, L"Administrators", Sid, &SidLength, Domain, &DomainLength, &Use),
       "LookupAccountName failed: %lu\n", GetLastError());

    Domains = NULL;
    Sids = NULL;
    Status = LsaLookupNames(Handle, 1, &Name, &Domains, &Sids);
    ok(Status == Expected, "%s: LsaLookupNames returned %08lx, expected %08lx\n", What, Status, Expected);
    if (NT_SUCCESS(Status))
    {
        if (Domains) LsaFreeMemory(Domains);
        if (Sids) LsaFreeMemory(Sids);
    }
    else
    {
        ok(Domains == NULL, "%s: LsaLookupNames gave domains %p\n", What, Domains);
        ok(Sids == NULL, "%s: LsaLookupNames gave SIDs %p\n", What, Sids);
    }

    Domains = NULL;
    Sids2 = NULL;
    Status = LsaLookupNames2(Handle, 0, 1, &Name, &Domains, &Sids2);
    ok(Status == Expected, "%s: LsaLookupNames2 returned %08lx, expected %08lx\n", What, Status, Expected);
    if (NT_SUCCESS(Status))
    {
        if (Domains) LsaFreeMemory(Domains);
        if (Sids2) LsaFreeMemory(Sids2);
    }
    else
    {
        ok(Domains == NULL, "%s: LsaLookupNames2 gave domains %p\n", What, Domains);
        ok(Sids2 == NULL, "%s: LsaLookupNames2 gave SIDs %p\n", What, Sids2);
    }

    Domains = NULL;
    Names = NULL;
    Status = LsaLookupSids(Handle, 1, &Sid, &Domains, &Names);
    ok(Status == Expected, "%s: LsaLookupSids returned %08lx, expected %08lx\n", What, Status, Expected);
    if (NT_SUCCESS(Status))
    {
        if (Domains) LsaFreeMemory(Domains);
        if (Names) LsaFreeMemory(Names);
    }
    else
    {
        ok(Domains == NULL, "%s: LsaLookupSids gave domains %p\n", What, Domains);
        ok(Names == NULL, "%s: LsaLookupSids gave names %p\n", What, Names);
    }
}

START_TEST(LsaLookupHandles)
{
    LSA_OBJECT_ATTRIBUTES Attributes = {0};
    LSA_UNICODE_STRING SecretName;
    LSA_HANDLE Lookup = NULL, NoLookup = NULL, Secret = NULL, Account = NULL;
    PVOID Info;
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    DWORD SidLength = sizeof(SidBuffer);
    WCHAR Domain[256];
    DWORD DomainLength = RTL_NUMBER_OF(Domain);
    SID_NAME_USE Use;
    NTSTATUS Status;
    ULONG Round;

    Attributes.Length = sizeof(Attributes);

    Status = LsaOpenPolicy(NULL, &Attributes, POLICY_LOOKUP_NAMES | POLICY_CREATE_SECRET, &Lookup);
    if (Status != STATUS_SUCCESS)
        Status = LsaOpenPolicy(NULL, &Attributes, POLICY_LOOKUP_NAMES, &Lookup);
    ok(Status == STATUS_SUCCESS, "LsaOpenPolicy(LOOKUP_NAMES) returned %08lx\n", Status);
    if (Status != STATUS_SUCCESS)
        return;

    Status = LsaOpenPolicy(NULL, &Attributes, POLICY_VIEW_LOCAL_INFORMATION, &NoLookup);
    ok(Status == STATUS_SUCCESS, "LsaOpenPolicy(VIEW_LOCAL_INFORMATION) returned %08lx\n", Status);
    if (Status != STATUS_SUCCESS)
    {
        LsaClose(Lookup);
        return;
    }

    /* The control: the right is held, the lookups translate */
    CheckLookups("policy with POLICY_LOOKUP_NAMES", Lookup, STATUS_SUCCESS);

    /* Without the right (measured) */
    CheckLookups("policy without POLICY_LOOKUP_NAMES", NoLookup, STATUS_ACCESS_DENIED);

    /* The refusals leave both handles working, and again and again */
    for (Round = 0; Round < 3; Round++)
    {
        CheckLookups("policy without POLICY_LOOKUP_NAMES (again)", NoLookup, STATUS_ACCESS_DENIED);
        CheckLookups("policy with POLICY_LOOKUP_NAMES (again)", Lookup, STATUS_SUCCESS);
    }

    Info = NULL;
    Status = LsaQueryInformationPolicy(NoLookup, PolicyAccountDomainInformation, &Info);
    ok(Status == STATUS_SUCCESS, "LsaQueryInformationPolicy on the handle that was refused returned %08lx\n", Status);
    if (Info)
        LsaFreeMemory(Info);

    /* A secret handle (measured on DPAPI_SYSTEM; a secret of the test where the policy may create one) */
    InitString(&SecretName, L"LsaLookupHandlesTestSecret");
    Status = LsaCreateSecret(Lookup, &SecretName, SECRET_SET_VALUE | DELETE, &Secret);
    if (Status == STATUS_SUCCESS)
    {
        CheckLookups("secret handle", Secret, STATUS_INVALID_HANDLE);
        Status = LsaDelete(Secret);
        ok(Status == STATUS_SUCCESS, "LsaDelete of the secret returned %08lx\n", Status);
    }
    else
    {
        skip("LsaCreateSecret returned %08lx, no secret handle\n", Status);
    }

    /* An account handle: not measured on the reference */
    if (LookupAccountNameW(NULL, L"Administrators", SidBuffer, &SidLength, Domain, &DomainLength, &Use))
    {
        Status = LsaOpenAccount(Lookup, SidBuffer, ACCOUNT_VIEW, &Account);
        if (Status == STATUS_SUCCESS)
        {
            CheckLookups("account handle (not measured)", Account, STATUS_INVALID_HANDLE);
            LsaClose(Account);
        }
        else
        {
            skip("LsaOpenAccount returned %08lx, no account handle\n", Status);
        }
    }

    /* After every refusal the policy handles still work */
    CheckLookups("policy with POLICY_LOOKUP_NAMES (last)", Lookup, STATUS_SUCCESS);

    LsaClose(NoLookup);
    LsaClose(Lookup);
}
