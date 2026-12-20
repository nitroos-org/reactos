/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LsaCreateSecret of a new name succeeds with a handle that sets and reads the value; the secret
 *              opens by its name and is gone after LsaDelete
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Run as an elevated administrator. The secret is made up and removed by the test; its value is fixed test text.
 * Not run on the Windows 10 oracle: it writes an LSA secret there.
 */

#include "precomp.h"
#include <ntsecapi.h>

#ifndef SECRET_ALL_ACCESS
#define SECRET_SET_VALUE    0x00000001
#define SECRET_QUERY_VALUE  0x00000002
#define SECRET_ALL_ACCESS   (STANDARD_RIGHTS_REQUIRED | SECRET_SET_VALUE | SECRET_QUERY_VALUE)
#endif

#ifndef STATUS_OBJECT_NAME_NOT_FOUND
#define STATUS_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034)
#endif

static VOID InitString(PLSA_UNICODE_STRING String, PWSTR Text)
{
    String->Buffer = Text;
    String->Length = (USHORT)(wcslen(Text) * sizeof(WCHAR));
    String->MaximumLength = String->Length + sizeof(WCHAR);
}

START_TEST(LsaCreateSecretResult)
{
    LSA_OBJECT_ATTRIBUTES Attributes = {0};
    LSA_HANDLE Policy = NULL, Secret = NULL;
    LSA_UNICODE_STRING Name, Value;
    PLSA_UNICODE_STRING Current = NULL;
    WCHAR Text[64], Data[] = L"lcsr-value";
    NTSTATUS Status;

    Status = LsaOpenPolicy(NULL, &Attributes, POLICY_ALL_ACCESS, &Policy);
    if (Status != STATUS_SUCCESS)
    {
        skip("LsaOpenPolicy failed: 0x%08lx (run as an elevated administrator)\n", Status);
        return;
    }

    swprintf(Text, ARRAYSIZE(Text), L"LcsrSecret%lu", GetCurrentProcessId());
    InitString(&Name, Text);
    InitString(&Value, Data);

    Secret = (LSA_HANDLE)(ULONG_PTR)0xdeadbeef;
    Status = LsaCreateSecret(Policy, &Name, SECRET_ALL_ACCESS, &Secret);
    ok(Status == STATUS_SUCCESS, "LsaCreateSecret: 0x%08lx\n", Status);
    ok(Secret != NULL && Secret != (LSA_HANDLE)(ULONG_PTR)0xdeadbeef, "no secret handle\n");
    if (Status != STATUS_SUCCESS)
    {
        LsaClose(Policy);
        return;
    }

    Status = LsaSetSecret(Secret, &Value, NULL);
    ok(Status == STATUS_SUCCESS, "LsaSetSecret: 0x%08lx\n", Status);
    Status = LsaQuerySecret(Secret, &Current, NULL, NULL, NULL);
    ok(Status == STATUS_SUCCESS, "LsaQuerySecret: 0x%08lx\n", Status);
    if (Current != NULL)
    {
        ok(Current->Length == Value.Length && !memcmp(Current->Buffer, Data, Value.Length), "the value read back differs\n");
        LsaFreeMemory(Current);
    }
    LsaClose(Secret);
    Secret = NULL;

    Status = LsaOpenSecret(Policy, &Name, SECRET_ALL_ACCESS, &Secret);
    ok(Status == STATUS_SUCCESS, "LsaOpenSecret: 0x%08lx\n", Status);
    if (Secret != NULL)
    {
        Status = LsaDelete(Secret);
        ok(Status == STATUS_SUCCESS, "LsaDelete: 0x%08lx\n", Status);
        Secret = NULL;
    }

    Status = LsaOpenSecret(Policy, &Name, SECRET_ALL_ACCESS, &Secret);
    ok(Status == STATUS_OBJECT_NAME_NOT_FOUND, "LsaOpenSecret after LsaDelete: 0x%08lx\n", Status);
    if (Secret != NULL)
        LsaClose(Secret);

    LsaClose(Policy);
}
