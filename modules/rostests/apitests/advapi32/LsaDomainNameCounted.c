/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LsaSetInformationPolicy stores the primary domain name by its counted length
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <ndk/umtypes.h>
#include <ntsecapi.h>

static void CheckDomainName(LSA_HANDLE Policy, PCWSTR Expected, ULONG Chars, const char *What)
{
    PPOLICY_PRIMARY_DOMAIN_INFO Info = NULL;
    NTSTATUS Status = LsaQueryInformationPolicy(Policy, PolicyPrimaryDomainInformation, (PVOID *)&Info);

    ok(Status == STATUS_SUCCESS, "%s: query returned %08lx\n", What, Status);
    if (Info != NULL)
    {
        ok(Info->Name.Length == Chars * sizeof(WCHAR) &&
           RtlEqualMemory(Info->Name.Buffer, Expected, Chars * sizeof(WCHAR)),
           "%s: name length %u, expected %lu characters\n", What, Info->Name.Length, Chars);
        /* the stored name is followed by a zero */
        if (Info->Name.MaximumLength >= Info->Name.Length + sizeof(WCHAR))
            ok(Info->Name.Buffer[Info->Name.Length / sizeof(WCHAR)] == UNICODE_NULL,
               "%s: the name is not followed by a zero (maximum length %u)\n", What, Info->Name.MaximumLength);
        LsaFreeMemory(Info);
    }
}

START_TEST(LsaDomainNameCounted)
{
    /* the text after the counted part is not part of the name */
    static const WCHAR Wide[] = L"CNTDSTRX-DOMAIN-AFTER";
    LSA_OBJECT_ATTRIBUTES Attributes = {0};
    PPOLICY_PRIMARY_DOMAIN_INFO Saved = NULL;
    POLICY_PRIMARY_DOMAIN_INFO Info;
    LSA_HANDLE Policy;
    NTSTATUS Status;

    Status = LsaOpenPolicy(NULL, &Attributes, POLICY_VIEW_LOCAL_INFORMATION | POLICY_TRUST_ADMIN, &Policy);
    if (Status == STATUS_ACCESS_DENIED)
    {
        skip("no POLICY_TRUST_ADMIN access\n");
        return;
    }
    ok(Status == STATUS_SUCCESS, "LsaOpenPolicy returned %08lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;

    Status = LsaQueryInformationPolicy(Policy, PolicyPrimaryDomainInformation, (PVOID *)&Saved);
    ok(Status == STATUS_SUCCESS, "query returned %08lx\n", Status);
    if (!NT_SUCCESS(Status) || Saved == NULL)
    {
        LsaClose(Policy);
        return;
    }

    /* Length smaller than MaximumLength: only the counted part is stored */
    Info.Name.Buffer = (PWSTR)Wide;
    Info.Name.Length = 8 * sizeof(WCHAR);
    Info.Name.MaximumLength = sizeof(Wide);
    Info.Sid = Saved->Sid;
    Status = LsaSetInformationPolicy(Policy, PolicyPrimaryDomainInformation, &Info);
    ok(Status == STATUS_SUCCESS, "set returned %08lx\n", Status);
    CheckDomainName(Policy, Wide, 8, "counted part");

    /* Exact length */
    Info.Name.Length = Info.Name.MaximumLength = 12 * sizeof(WCHAR);
    Status = LsaSetInformationPolicy(Policy, PolicyPrimaryDomainInformation, &Info);
    ok(Status == STATUS_SUCCESS, "set returned %08lx\n", Status);
    CheckDomainName(Policy, Wide, 12, "exact length");

    /* Put back what was there */
    Status = LsaSetInformationPolicy(Policy, PolicyPrimaryDomainInformation, Saved);
    ok(Status == STATUS_SUCCESS, "restore returned %08lx\n", Status);
    CheckDomainName(Policy, Saved->Name.Buffer, Saved->Name.Length / sizeof(WCHAR), "restored");

    LsaFreeMemory(Saved);
    LsaClose(Policy);
}
