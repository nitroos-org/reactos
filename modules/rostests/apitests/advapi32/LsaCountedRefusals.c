/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests whose counted strings do not match their buffers are refused, the server keeps serving
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <ndk/umtypes.h>
#include <ntsecapi.h>
#include <pseh/pseh2.h>

static void ServerStillAnswers(LSA_HANDLE Policy, const char *What)
{
    LSA_UNICODE_STRING Name;
    PLSA_REFERENCED_DOMAIN_LIST Domains = NULL;
    PLSA_TRANSLATED_SID2 Sids = NULL;
    static WCHAR Text[] = L"BUILTIN\\Administrators";
    NTSTATUS Status;

    Name.Buffer = Text;
    Name.Length = sizeof(Text) - sizeof(WCHAR);
    Name.MaximumLength = sizeof(Text);
    Status = LsaLookupNames2(Policy, 0, 1, &Name, &Domains, &Sids);
    ok(Status == STATUS_SUCCESS, "%s: a following lookup returned %08lx\n", What, Status);
    if (Domains != NULL)
        LsaFreeMemory(Domains);
    if (Sids != NULL)
        LsaFreeMemory(Sids);
}

START_TEST(LsaCountedRefusals)
{
    static WCHAR Wide[] = L"CNTDREFU-DOMAIN";
    LSA_OBJECT_ATTRIBUTES Attributes = {0};
    PPOLICY_PRIMARY_DOMAIN_INFO Saved = NULL, After = NULL;
    POLICY_PRIMARY_DOMAIN_INFO Info;
    LSA_UNICODE_STRING Name;
    PLSA_REFERENCED_DOMAIN_LIST Domains = NULL;
    PLSA_TRANSLATED_SID2 Sids = NULL;
    LSA_HANDLE Policy;
    NTSTATUS Status;

    Status = LsaOpenPolicy(NULL, &Attributes,
                           POLICY_LOOKUP_NAMES | POLICY_VIEW_LOCAL_INFORMATION | POLICY_TRUST_ADMIN, &Policy);
    ok(Status == STATUS_SUCCESS, "LsaOpenPolicy returned %08lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;

    /* A name with a length and no buffer */
    Name.Buffer = NULL;
    Name.Length = 8;
    Name.MaximumLength = 8;
    _SEH2_TRY
    {
        Status = LsaLookupNames2(Policy, 0, 1, &Name, &Domains, &Sids);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    trace("lookup, NULL buffer, length 8: %08lx\n", Status);
    ok(!NT_SUCCESS(Status), "lookup of a name with no buffer returned %08lx\n", Status);
    if (Domains != NULL)
        LsaFreeMemory(Domains);
    if (Sids != NULL)
        LsaFreeMemory(Sids);
    ServerStillAnswers(Policy, "after NULL buffer");

    /* The primary domain: a name with a length and no buffer, and a length above the maximum length */
    Status = LsaQueryInformationPolicy(Policy, PolicyPrimaryDomainInformation, (PVOID *)&Saved);
    ok(Status == STATUS_SUCCESS, "query returned %08lx\n", Status);
    if (!NT_SUCCESS(Status) || Saved == NULL)
    {
        LsaClose(Policy);
        return;
    }

    Info.Sid = Saved->Sid;
    Info.Name.Buffer = NULL;
    Info.Name.Length = 8;
    Info.Name.MaximumLength = 8;
    _SEH2_TRY
    {
        Status = LsaSetInformationPolicy(Policy, PolicyPrimaryDomainInformation, &Info);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    trace("set primary domain, NULL buffer, length 8: %08lx\n", Status);
    ok(!NT_SUCCESS(Status), "set with no buffer returned %08lx\n", Status);

    Info.Name.Buffer = Wide;
    Info.Name.Length = 16;
    Info.Name.MaximumLength = 8;
    _SEH2_TRY
    {
        Status = LsaSetInformationPolicy(Policy, PolicyPrimaryDomainInformation, &Info);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    trace("set primary domain, length 16 above maximum 8: %08lx\n", Status);
    ok(!NT_SUCCESS(Status), "set with length above the maximum returned %08lx\n", Status);

    /* Nothing was stored */
    Status = LsaQueryInformationPolicy(Policy, PolicyPrimaryDomainInformation, (PVOID *)&After);
    ok(Status == STATUS_SUCCESS, "second query returned %08lx\n", Status);
    if (After != NULL)
    {
        ok(After->Name.Length == Saved->Name.Length &&
           RtlEqualMemory(After->Name.Buffer, Saved->Name.Buffer, Saved->Name.Length),
           "the primary domain name changed\n");
        LsaFreeMemory(After);
    }
    ServerStillAnswers(Policy, "after the refused sets");

    LsaFreeMemory(Saved);
    LsaClose(Policy);
}
