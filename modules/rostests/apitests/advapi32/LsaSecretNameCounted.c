/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The name of an LSA secret is its counted string: a secret made through a name whose buffer holds
 *              more characters after Length is found by the Length characters alone, through the secret object
 *              functions and through LsaStorePrivateData / LsaRetrievePrivateData
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Run as an elevated administrator. The secrets are made up and removed by the test; the value is made at run
 * time and never printed. Not run on the Windows 10 oracle: it writes LSA secrets there.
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

/* InitString: the whole text; InitCounted: only the first Chars characters of a longer text */
static VOID InitString(PLSA_UNICODE_STRING String, PWSTR Text)
{
    String->Buffer = Text;
    String->Length = (USHORT)(wcslen(Text) * sizeof(WCHAR));
    String->MaximumLength = String->Length + sizeof(WCHAR);
}

static VOID InitCounted(PLSA_UNICODE_STRING String, PWSTR TextWithTail, SIZE_T Chars)
{
    String->Buffer = TextWithTail;
    String->Length = (USHORT)(Chars * sizeof(WCHAR));
    String->MaximumLength = (USHORT)((wcslen(TextWithTail) + 1) * sizeof(WCHAR));
}

START_TEST(LsaSecretNameCounted)
{
    LSA_OBJECT_ATTRIBUTES Attributes = {0};
    LSA_HANDLE Policy = NULL, Secret = NULL;
    LSA_UNICODE_STRING Name, Long, Counted, Data;
    PLSA_UNICODE_STRING Read = NULL;
    WCHAR Plain[64], WithTail[80], Value[16];
    SIZE_T Chars;
    NTSTATUS Status;
    ULONG i;

    Status = LsaOpenPolicy(NULL, &Attributes, POLICY_ALL_ACCESS, &Policy);
    if (Status != STATUS_SUCCESS)
    {
        skip("LsaOpenPolicy failed: 0x%08lx (run as an elevated administrator)\n", Status);
        return;
    }

    /* The secret object functions */
    swprintf(Plain, ARRAYSIZE(Plain), L"LsncObject%lu", GetCurrentProcessId());
    Chars = wcslen(Plain);
    swprintf(WithTail, ARRAYSIZE(WithTail), L"%sTail", Plain);
    InitString(&Name, Plain);
    InitString(&Long, WithTail);
    InitCounted(&Counted, WithTail, Chars);

    Status = LsaCreateSecret(Policy, &Counted, SECRET_ALL_ACCESS, &Secret);
    ok(Status == STATUS_SUCCESS, "LsaCreateSecret (counted name): 0x%08lx\n", Status);
    if (Secret != NULL)
    {
        LsaClose(Secret);
        Secret = NULL;
    }

    Status = LsaOpenSecret(Policy, &Name, SECRET_ALL_ACCESS, &Secret);
    ok(Status == STATUS_SUCCESS, "LsaOpenSecret (the counted characters): 0x%08lx\n", Status);
    if (Secret != NULL)
    {
        Status = LsaDelete(Secret);
        ok(Status == STATUS_SUCCESS, "LsaDelete: 0x%08lx\n", Status);
        Secret = NULL;
    }

    Status = LsaOpenSecret(Policy, &Long, SECRET_ALL_ACCESS, &Secret);
    ok(Status == STATUS_OBJECT_NAME_NOT_FOUND, "LsaOpenSecret (with the tail): 0x%08lx\n", Status);
    if (Secret != NULL)
    {
        LsaDelete(Secret);
        Secret = NULL;
    }

    /* LsaStorePrivateData / LsaRetrievePrivateData */
    swprintf(Plain, ARRAYSIZE(Plain), L"LsncPrivate%lu", GetCurrentProcessId());
    Chars = wcslen(Plain);
    swprintf(WithTail, ARRAYSIZE(WithTail), L"%sTail", Plain);
    InitString(&Name, Plain);
    InitString(&Long, WithTail);
    InitCounted(&Counted, WithTail, Chars);

    for (i = 0; i < ARRAYSIZE(Value) - 1; i++)
        Value[i] = (WCHAR)(L'a' + ((GetTickCount() + i * 7) % 26));
    Value[ARRAYSIZE(Value) - 1] = UNICODE_NULL;
    InitString(&Data, Value);

    Status = LsaStorePrivateData(Policy, &Counted, &Data);
    ok(Status == STATUS_SUCCESS, "LsaStorePrivateData (counted name): 0x%08lx\n", Status);

    Status = LsaRetrievePrivateData(Policy, &Name, &Read);
    ok(Status == STATUS_SUCCESS, "LsaRetrievePrivateData (the counted characters): 0x%08lx\n", Status);
    if (Read != NULL)
    {
        ok(Read->Length == Data.Length && !memcmp(Read->Buffer, Value, Data.Length),
           "the value read back differs (length %u, stored %u)\n", Read->Length, Data.Length);
        LsaFreeMemory(Read);
        Read = NULL;
    }

    Status = LsaRetrievePrivateData(Policy, &Long, &Read);
    ok(Status == STATUS_OBJECT_NAME_NOT_FOUND, "LsaRetrievePrivateData (with the tail): 0x%08lx\n", Status);
    if (Read != NULL)
    {
        LsaFreeMemory(Read);
        Read = NULL;
    }

    Status = LsaStorePrivateData(Policy, &Counted, NULL);
    ok(Status == STATUS_SUCCESS, "LsaStorePrivateData (delete, counted name): 0x%08lx\n", Status);

    Status = LsaRetrievePrivateData(Policy, &Name, &Read);
    ok(Status == STATUS_OBJECT_NAME_NOT_FOUND, "LsaRetrievePrivateData after the delete: 0x%08lx\n", Status);
    if (Read != NULL)
        LsaFreeMemory(Read);

    SecureZeroMemory(Value, sizeof(Value));
    LsaClose(Policy);
}
