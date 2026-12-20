/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Privilege and account right names are their Length characters: a name whose buffer holds more
 *              characters after Length is found (in any case) by LsaLookupPrivilegeValue,
 *              LsaLookupPrivilegeDisplayName, LsaEnumerateAccountsWithUserRight, LsaAddAccountRights and
 *              LsaRemoveAccountRights; a name that is only the start of a known name is not
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Run as an elevated administrator. The rights are given to and taken from a SID made up by the test.
 */

#include "precomp.h"
#include <ntsecapi.h>

#ifndef STATUS_NO_SUCH_PRIVILEGE
#define STATUS_NO_SUCH_PRIVILEGE ((NTSTATUS)0xC0000060)
#endif

/* The first Chars characters of Text as a counted string whose buffer holds all of Text */
static VOID InitCounted(PLSA_UNICODE_STRING String, PWSTR Text, SIZE_T Chars)
{
    String->Buffer = Text;
    String->Length = (USHORT)(Chars * sizeof(WCHAR));
    String->MaximumLength = (USHORT)((wcslen(Text) + 1) * sizeof(WCHAR));
}

START_TEST(LsaPrivilegeNameCounted)
{
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    LSA_OBJECT_ATTRIBUTES Attributes = {0};
    LSA_HANDLE Policy = NULL;
    LSA_UNICODE_STRING Name;
    PLSA_UNICODE_STRING DisplayName = NULL;
    LSA_ENUMERATION_INFORMATION *Accounts = NULL;
    PLSA_UNICODE_STRING Rights = NULL;
    WCHAR Debug[] = L"SeDebugPrivilegeTail", DebugLower[] = L"sedebugprivilegetail", Short[] = L"SeDebugPrivilege";
    WCHAR Batch[] = L"SeBatchLogonRightTail", Backup[] = L"SeBackupPrivilegeTail";
    LUID Luid = {0, 0}, Expected = {0, 0};
    USHORT Language = 0;
    ULONG Count = 0, i;
    PSID Sid = NULL;
    BOOL Found;
    NTSTATUS Status;

    Status = LsaOpenPolicy(NULL, &Attributes, POLICY_ALL_ACCESS, &Policy);
    if (Status != STATUS_SUCCESS)
    {
        skip("LsaOpenPolicy failed: 0x%08lx (run as an elevated administrator)\n", Status);
        return;
    }

    /* LsaLookupPrivilegeValue: the counted characters, in either case */
    ok(LookupPrivilegeValueW(NULL, Short, &Expected), "LookupPrivilegeValueW failed: %lu\n", GetLastError());
    InitCounted(&Name, Debug, 16);
    Status = LsaLookupPrivilegeValue(Policy, &Name, &Luid);
    ok(Status == STATUS_SUCCESS, "LsaLookupPrivilegeValue (counted): 0x%08lx\n", Status);
    ok(Luid.LowPart == Expected.LowPart && Luid.HighPart == Expected.HighPart, "LUID %lu.%ld, expected %lu.%ld\n",
       Luid.LowPart, Luid.HighPart, Expected.LowPart, Expected.HighPart);
    InitCounted(&Name, DebugLower, 16);
    Status = LsaLookupPrivilegeValue(Policy, &Name, &Luid);
    ok(Status == STATUS_SUCCESS, "LsaLookupPrivilegeValue (counted, lower case): 0x%08lx\n", Status);

    /* The start of a known name is not the name */
    InitCounted(&Name, Short, 8);
    Status = LsaLookupPrivilegeValue(Policy, &Name, &Luid);
    ok(Status == STATUS_NO_SUCH_PRIVILEGE, "LsaLookupPrivilegeValue (first 8 characters): 0x%08lx\n", Status);

    /* LsaLookupPrivilegeDisplayName */
    InitCounted(&Name, Debug, 16);
    Status = LsaLookupPrivilegeDisplayName(Policy, &Name, &DisplayName, &Language);
    ok(Status == STATUS_SUCCESS, "LsaLookupPrivilegeDisplayName (counted): 0x%08lx\n", Status);
    if (DisplayName != NULL)
    {
        ok(DisplayName->Length != 0, "empty display name\n");
        LsaFreeMemory(DisplayName);
    }

    /* A SID of its own for the rights */
    if (!AllocateAndInitializeSid(&NtAuthority, 5, SECURITY_NT_NON_UNIQUE, 0x4e17, 0x5ec2, 0x2026,
                                  GetCurrentProcessId(), 0, 0, 0, &Sid))
    {
        skip("AllocateAndInitializeSid failed: %lu\n", GetLastError());
        LsaClose(Policy);
        return;
    }

    /* LsaAddAccountRights with a counted account right and a counted privilege */
    InitCounted(&Name, Batch, 17);
    Status = LsaAddAccountRights(Policy, Sid, &Name, 1);
    ok(Status == STATUS_SUCCESS, "LsaAddAccountRights (counted right): 0x%08lx\n", Status);
    InitCounted(&Name, Backup, 17);
    Status = LsaAddAccountRights(Policy, Sid, &Name, 1);
    ok(Status == STATUS_SUCCESS, "LsaAddAccountRights (counted privilege): 0x%08lx\n", Status);

    Status = LsaEnumerateAccountRights(Policy, Sid, &Rights, &Count);
    ok(Status == STATUS_SUCCESS, "LsaEnumerateAccountRights: 0x%08lx\n", Status);
    ok(Count == 2, "%lu rights, expected 2\n", Count);
    if (Rights != NULL)
        LsaFreeMemory(Rights);

    /* LsaEnumerateAccountsWithUserRight finds the SID through the counted name */
    InitCounted(&Name, Batch, 17);
    Count = 0;
    Status = LsaEnumerateAccountsWithUserRight(Policy, &Name, (PVOID *)&Accounts, &Count);
    ok(Status == STATUS_SUCCESS, "LsaEnumerateAccountsWithUserRight (counted): 0x%08lx\n", Status);
    Found = FALSE;
    for (i = 0; Accounts != NULL && i < Count; i++)
    {
        if (EqualSid(Accounts[i].Sid, Sid))
            Found = TRUE;
    }
    ok(Found, "the SID is not among the %lu accounts with the right\n", Count);
    if (Accounts != NULL)
        LsaFreeMemory(Accounts);

    /* LsaRemoveAccountRights with the counted names */
    InitCounted(&Name, Backup, 17);
    Status = LsaRemoveAccountRights(Policy, Sid, FALSE, &Name, 1);
    ok(Status == STATUS_SUCCESS, "LsaRemoveAccountRights (counted privilege): 0x%08lx\n", Status);
    InitCounted(&Name, Batch, 17);
    Status = LsaRemoveAccountRights(Policy, Sid, FALSE, &Name, 1);
    ok(Status == STATUS_SUCCESS, "LsaRemoveAccountRights (counted right): 0x%08lx\n", Status);

    Rights = NULL;
    Count = 0xdeadbeef;
    Status = LsaEnumerateAccountRights(Policy, Sid, &Rights, &Count);
    ok(Status == STATUS_OBJECT_NAME_NOT_FOUND || (Status == STATUS_SUCCESS && Count == 0),
       "after the removal: 0x%08lx, %lu rights\n", Status, Count);
    if (Rights != NULL)
        LsaFreeMemory(Rights);

    LsaRemoveAccountRights(Policy, Sid, TRUE, NULL, 0);
    FreeSid(Sid);
    LsaClose(Policy);
}
