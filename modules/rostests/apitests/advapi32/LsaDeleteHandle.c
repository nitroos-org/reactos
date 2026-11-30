/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LSA object handles: the handle of an object that LsaDelete deleted is not valid any more (not even
 *              when another object is created afterwards), and a handle of the wrong kind (policy where a secret
 *              is expected and the other way round) is refused and left usable
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@e2b.dev>
 *
 * Not run on the Windows 10 oracle: it creates LSA secrets there. What Windows answers to a deleted handle is not
 * recorded: verify on the Windows reference (the rows use the public API only).
 */

#include "precomp.h"
#include <ntsecapi.h>
#include <ndk/extypes.h>
#include <ndk/exfuncs.h>

#ifndef SECRET_ALL_ACCESS
#define SECRET_SET_VALUE    0x00000001
#define SECRET_QUERY_VALUE  0x00000002
#define SECRET_ALL_ACCESS   (STANDARD_RIGHTS_REQUIRED | SECRET_SET_VALUE | SECRET_QUERY_VALUE)
#endif

#define NAME_A L"G$LsaDeleteHandleA"
#define NAME_B L"G$LsaDeleteHandleB"

static VOID InitString(PLSA_UNICODE_STRING String, PCWSTR Text)
{
    String->Buffer = (PWSTR)Text;
    String->Length = (USHORT)(wcslen(Text) * sizeof(WCHAR));
    String->MaximumLength = String->Length + sizeof(WCHAR);
}

static LSA_HANDLE OpenPolicy(VOID)
{
    LSA_OBJECT_ATTRIBUTES Attributes = {0};
    LSA_HANDLE Policy = NULL;
    NTSTATUS Status;

    Status = LsaOpenPolicy(NULL, &Attributes, POLICY_ALL_ACCESS, &Policy);
    ok(NT_SUCCESS(Status), "LsaOpenPolicy failed: 0x%08lx\n", Status);
    return NT_SUCCESS(Status) ? Policy : NULL;
}

static LSA_HANDLE CreateSecret(LSA_HANDLE Policy, PCWSTR Name, PCWSTR Value)
{
    LSA_UNICODE_STRING Key, Data;
    LSA_HANDLE Secret = NULL;
    NTSTATUS Status;

    InitString(&Key, Name);
    Status = LsaCreateSecret(Policy, &Key, SECRET_ALL_ACCESS, &Secret);
    ok(Status == STATUS_SUCCESS, "LsaCreateSecret(%ls) 0x%08lx\n", Name, Status);
    if (!NT_SUCCESS(Status))
        return NULL;
    InitString(&Data, Value);
    Status = LsaSetSecret(Secret, &Data, NULL);
    ok(Status == STATUS_SUCCESS, "LsaSetSecret(%ls) 0x%08lx\n", Name, Status);
    return Secret;
}

/* The status of LsaQuerySecret; *pMatch tells whether the current value is Value */
static NTSTATUS ReadsAs(LSA_HANDLE Secret, PCWSTR Value, PBOOL pMatch)
{
    PLSA_UNICODE_STRING Current = NULL, Old = NULL;
    LARGE_INTEGER CurrentTime, OldTime;
    NTSTATUS Status;

    *pMatch = FALSE;
    Status = LsaQuerySecret(Secret, &Current, &CurrentTime, &Old, &OldTime);
    if (NT_SUCCESS(Status) && Current)
        *pMatch = Current->Length == wcslen(Value) * sizeof(WCHAR) &&
                  !memcmp(Current->Buffer, Value, Current->Length);
    if (Current)
        LsaFreeMemory(Current);
    if (Old)
        LsaFreeMemory(Old);
    return Status;
}

static VOID ExpectGone(PCWSTR Name)
{
    LSA_UNICODE_STRING Key;
    PLSA_UNICODE_STRING Data = NULL;
    LSA_HANDLE Policy = OpenPolicy();
    NTSTATUS Status;

    if (!Policy)
        return;
    InitString(&Key, Name);
    Status = LsaRetrievePrivateData(Policy, &Key, &Data);
    ok(Status == STATUS_OBJECT_NAME_NOT_FOUND, "%ls is still there after LsaDelete: 0x%08lx\n", Name, Status);
    if (Data)
        LsaFreeMemory(Data);
    LsaClose(Policy);
}

/* A deleted object's handle must not become the handle of an object that is created after it */
static VOID TestDeletedHandle(VOID)
{
    static const WCHAR ValueA[] = L"value-of-a";
    static const WCHAR ValueB[] = L"value-of-b";
    static const WCHAR Other[] = L"value-set-through-the-deleted-handle";
    LSA_HANDLE Policy, SecretA, SecretB, Others[16];
    PPOLICY_AUDIT_EVENTS_INFO Audit = NULL;
    LSA_UNICODE_STRING Data;
    BOOL Match, Alias;
    UINT i, Opened;
    NTSTATUS Status;

    Policy = OpenPolicy();
    if (!Policy)
        return;

    SecretA = CreateSecret(Policy, NAME_A, ValueA);
    if (!SecretA)
    {
        LsaClose(Policy);
        return;
    }

    Status = LsaDelete(SecretA);
    ok(Status == STATUS_SUCCESS, "LsaDelete 0x%08lx\n", Status);
    ExpectGone(NAME_A);

    /* more policy handles: the object of one of them may be allocated where the deleted one was, and the deleted
       handle would be a policy handle then */
    Alias = FALSE;
    for (i = 0; i < RTL_NUMBER_OF(Others) && !Alias; i++)
    {
        Others[i] = OpenPolicy();
        if (!Others[i])
            break;
        Audit = NULL;
        Status = LsaQueryInformationPolicy(SecretA, PolicyAuditEventsInformation, (PVOID *)&Audit);
        ok(Status == STATUS_INVALID_HANDLE, "LsaQueryInformationPolicy on the deleted handle returned 0x%08lx (after %u policy handles)\n",
           Status, i + 1);
        if (Audit)
            LsaFreeMemory(Audit);
        Alias = NT_SUCCESS(Status);
    }
    Opened = i;

    /* another secret: its object may be allocated where the deleted one was */
    SecretB = CreateSecret(Policy, NAME_B, ValueB);
    if (!SecretB)
    {
        while (Opened)
            LsaClose(Others[--Opened]);
        LsaClose(Policy);
        return;
    }

    Status = ReadsAs(SecretA, ValueB, &Match);
    ok(Status == STATUS_INVALID_HANDLE, "LsaQuerySecret on the deleted handle returned 0x%08lx (reads as the new secret: %d)\n",
       Status, Match);
    Alias = Alias || NT_SUCCESS(Status);

    InitString(&Data, Other);
    Status = LsaSetSecret(SecretA, &Data, NULL);
    ok(Status == STATUS_INVALID_HANDLE, "LsaSetSecret on the deleted handle returned 0x%08lx\n", Status);
    Alias = Alias || NT_SUCCESS(Status);

    Status = ReadsAs(SecretB, ValueB, &Match);
    ok(Status == STATUS_SUCCESS && Match, "the new secret does not read back as it was set: 0x%08lx match %d\n", Status, Match);

    if (!Alias)
    {
        /* The handle is not valid any more, and closing it releases what is left of it without touching the other
           secret */
        Status = LsaDelete(SecretA);
        ok(Status == STATUS_INVALID_HANDLE, "a second LsaDelete on the deleted handle returned 0x%08lx\n", Status);
        Status = LsaClose(SecretA);
        ok(Status == STATUS_INVALID_HANDLE, "LsaClose on the deleted handle returned 0x%08lx\n", Status);
        Status = ReadsAs(SecretB, ValueB, &Match);
        ok(Status == STATUS_SUCCESS && Match, "the new secret does not read back after the deleted handle was closed: 0x%08lx match %d\n",
           Status, Match);
    }
    else
    {
        skip("the deleted handle is the handle of the new secret: not deleting or closing it again\n");
    }

    Status = LsaDelete(SecretB);
    ok(Status == STATUS_SUCCESS, "LsaDelete of the second secret 0x%08lx\n", Status);
    ExpectGone(NAME_B);
    while (Opened)
        LsaClose(Others[--Opened]);
    LsaClose(Policy);
}

/* A policy handle where a secret handle is expected, and a secret handle where a policy handle is expected */
static VOID TestKinds(VOID)
{
    static const WCHAR ValueA[] = L"value-of-a";
    LSA_HANDLE Policy, Secret, Account = NULL;
    PLSA_UNICODE_STRING Current = NULL, Old = NULL;
    LARGE_INTEGER CurrentTime, OldTime;
    PPOLICY_AUDIT_EVENTS_INFO Audit = NULL;
    LSA_UNICODE_STRING Key, Data;
    PLSA_ENUMERATION_INFORMATION Accounts = NULL;
    ULONG Count = 0, Context = 0;
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    DWORD SidSize;
    BOOL Match;
    NTSTATUS Status;

    Policy = OpenPolicy();
    if (!Policy)
        return;
    Secret = CreateSecret(Policy, NAME_A, ValueA);
    if (!Secret)
    {
        LsaClose(Policy);
        return;
    }

    /* policy handle: functions of a secret */
    Status = LsaQuerySecret(Policy, &Current, &CurrentTime, &Old, &OldTime);
    ok(Status == STATUS_INVALID_HANDLE, "LsaQuerySecret on a policy handle returned 0x%08lx\n", Status);
    if (Current)
        LsaFreeMemory(Current);
    if (Old)
        LsaFreeMemory(Old);
    InitString(&Data, L"x");
    Status = LsaSetSecret(Policy, &Data, NULL);
    ok(Status == STATUS_INVALID_HANDLE, "LsaSetSecret on a policy handle returned 0x%08lx\n", Status);

    /* policy handle to LsaDelete: the policy object cannot be deleted, the handle works afterwards */
    Status = LsaDelete(Policy);
    ok(Status == STATUS_INVALID_PARAMETER, "LsaDelete on a policy handle returned 0x%08lx\n", Status);
    Status = LsaEnumerateAccounts(Policy, &Context, (PVOID *)&Accounts, 0x10000, &Count);
    ok(Status == STATUS_SUCCESS || Status == STATUS_NO_MORE_ENTRIES,
       "the policy handle does not work after the refused LsaDelete: 0x%08lx\n", Status);
    if (Accounts)
        LsaFreeMemory(Accounts);

    /* secret handle: functions of the policy */
    Status = LsaQueryInformationPolicy(Secret, PolicyAuditEventsInformation, (PVOID *)&Audit);
    ok(Status == STATUS_INVALID_HANDLE, "LsaQueryInformationPolicy on a secret handle returned 0x%08lx\n", Status);
    if (Audit)
        LsaFreeMemory(Audit);
    Accounts = NULL;
    Context = 0;
    Status = LsaEnumerateAccounts(Secret, &Context, (PVOID *)&Accounts, 0x10000, &Count);
    ok(Status == STATUS_INVALID_HANDLE, "LsaEnumerateAccounts on a secret handle returned 0x%08lx\n", Status);
    if (Accounts)
        LsaFreeMemory(Accounts);
    InitString(&Key, NAME_B);
    {
        LSA_HANDLE Other = NULL;
        Status = LsaCreateSecret(Secret, &Key, SECRET_ALL_ACCESS, &Other);
        ok(Status == STATUS_INVALID_HANDLE, "LsaCreateSecret on a secret handle returned 0x%08lx\n", Status);
        if (NT_SUCCESS(Status) && Other)
        {
            LsaDelete(Other);
        }
    }
    SidSize = sizeof(SidBuffer);
    if (CreateWellKnownSid(WinWorldSid, NULL, (PSID)SidBuffer, &SidSize))
    {
        Status = LsaOpenAccount(Secret, (PSID)SidBuffer, 0, &Account);
        ok(Status == STATUS_INVALID_HANDLE, "LsaOpenAccount on a secret handle returned 0x%08lx\n", Status);
    }
    else
    {
        Status = STATUS_UNSUCCESSFUL;
        skip("CreateWellKnownSid failed\n");
    }
    if (NT_SUCCESS(Status) && Account)
        LsaClose(Account);

    /* the secret still works */
    Status = ReadsAs(Secret, ValueA, &Match);
    ok(Status == STATUS_SUCCESS && Match, "the secret does not read back after the foreign calls: 0x%08lx match %d\n", Status, Match);

    Status = LsaDelete(Secret);
    ok(Status == STATUS_SUCCESS, "LsaDelete 0x%08lx\n", Status);
    ExpectGone(NAME_A);
    ExpectGone(NAME_B);
    LsaClose(Policy);
}

/* The number of handles of lsass.exe, or 0 if it cannot be read */
static DWORD LsassHandleCount(VOID)
{
    PSYSTEM_PROCESS_INFORMATION Info, Entry;
    ULONG Size = 0x40000, Needed;
    DWORD Count = 0;
    NTSTATUS Status;

    /* read from the system process list: no access to lsass.exe is needed */
    for (;;)
    {
        Info = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Info)
            return 0;
        Status = NtQuerySystemInformation(SystemProcessInformation, Info, Size, &Needed);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            break;
        HeapFree(GetProcessHeap(), 0, Info);
        Size = Needed + 0x4000;
    }
    if (NT_SUCCESS(Status))
    {
        for (Entry = Info;; Entry = (PSYSTEM_PROCESS_INFORMATION)((PUCHAR)Entry + Entry->NextEntryOffset))
        {
            if (Entry->ImageName.Buffer && Entry->ImageName.Length == 9 * sizeof(WCHAR) &&
                !_wcsnicmp(Entry->ImageName.Buffer, L"lsass.exe", 9))
            {
                Count = Entry->HandleCount;
                break;
            }
            if (Entry->NextEntryOffset == 0)
                break;
        }
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return Count;
}

/* An object that is closed or deleted after the policy handle it was opened through leaves nothing behind in lsass: the
   policy object (and the key that it holds open) is freed with the last of its objects */
static VOID TestDeleteCycles(VOID)
{
    static const WCHAR ValueA[] = L"value-of-a";
    LSA_HANDLE Policy, Secret;
    LSA_UNICODE_STRING Key;
    DWORD Before, After;
    UINT i;
    NTSTATUS Status;

    Before = LsassHandleCount();
    if (!Before)
    {
        skip("the handle count of lsass.exe is not readable\n");
        return;
    }

    for (i = 0; i < 200; i++)
    {
        Policy = OpenPolicy();
        if (!Policy)
            return;
        Secret = CreateSecret(Policy, NAME_A, ValueA);
        if (!Secret)
        {
            LsaClose(Policy);
            return;
        }
        /* the policy handle goes first, then the secret is closed */
        Status = LsaClose(Policy);
        ok(Status == STATUS_SUCCESS, "LsaClose of the policy 0x%08lx\n", Status);
        Status = LsaClose(Secret);
        ok(Status == STATUS_SUCCESS, "LsaClose of the secret 0x%08lx\n", Status);

        /* the secret is opened and deleted, the policy handle goes first again */
        Policy = OpenPolicy();
        if (!Policy)
            return;
        InitString(&Key, NAME_A);
        Secret = NULL;
        Status = LsaOpenSecret(Policy, &Key, SECRET_ALL_ACCESS, &Secret);
        ok(Status == STATUS_SUCCESS, "LsaOpenSecret 0x%08lx\n", Status);
        Status = LsaClose(Policy);
        ok(Status == STATUS_SUCCESS, "LsaClose of the second policy 0x%08lx\n", Status);
        if (Secret)
        {
            Status = LsaDelete(Secret);
            ok(Status == STATUS_SUCCESS, "LsaDelete 0x%08lx\n", Status);
        }
    }
    ExpectGone(NAME_A);

    After = LsassHandleCount();
    ok(After < Before + 20, "lsass.exe has %lu handles after 200 create/close/open/delete cycles, had %lu\n", After, Before);
}

START_TEST(LsaDeleteHandle)
{
    TestDeletedHandle();
    TestKinds();
    TestDeleteCycles();
}
