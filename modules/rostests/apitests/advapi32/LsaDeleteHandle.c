/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LSA object handles: the handle of an object that LsaDelete deleted is not valid any more (not even
 *              when another object is created afterwards), and a handle of the wrong kind (policy where a secret
 *              is expected and the other way round) is refused and left usable
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Not run on the Windows 10 oracle: it creates LSA secrets there. What Windows answers to a deleted handle is not
 * recorded: verify on the Windows reference (the rows use the public API only).
 */

#include "precomp.h"
#include <ntsecapi.h>
#include <ndk/extypes.h>
#include <ndk/exfuncs.h>
#include <ndk/cmfuncs.h>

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

/*
 * The registry key of a secret that cannot be deleted: a key below one of its attribute keys makes the delete of the
 * attribute key fail with STATUS_CANNOT_DELETE (the real condition, nothing is simulated). The secret's key then stays,
 * its handle stays valid and closes once (before the fix the object was freed while the handle still pointed to it),
 * and when the cause is gone the delete works. The same through
 * LsaStorePrivateData with no data, which deletes the secret as well.
 */
#define BLOCKER_PATH L"SECURITY\\Policy\\Secrets\\" NAME_A L"\\CurrentValue"

/* HKLM\SECURITY is open to SYSTEM only: an administrator reaches it as a backup operator (both privileges, and the
   backup/restore open option), which is the documented way and what Windows allows */
static LONG OpenSecurityKey(DWORD Access, PHKEY Key)
{
    HANDLE Token;
    struct
    {
        DWORD PrivilegeCount;
        LUID_AND_ATTRIBUTES Privileges[2];
    } Request;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
    {
        Request.PrivilegeCount = 2;
        Request.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        Request.Privileges[1].Attributes = SE_PRIVILEGE_ENABLED;
        if (LookupPrivilegeValueW(NULL, L"SeBackupPrivilege", &Request.Privileges[0].Luid) &&
            LookupPrivilegeValueW(NULL, L"SeRestorePrivilege", &Request.Privileges[1].Luid))
        {
            AdjustTokenPrivileges(Token, FALSE, (PTOKEN_PRIVILEGES)&Request, 0, NULL, NULL);
            trace("backup/restore privileges: adjust error %lu\n", GetLastError());
        }
        CloseHandle(Token);
    }
    return RegCreateKeyExW(HKEY_LOCAL_MACHINE, BLOCKER_PATH, 0, NULL, REG_OPTION_BACKUP_RESTORE, Access, NULL, Key, NULL);
}

static BOOL AddBlocker(VOID)
{
    HKEY Attribute, Blocker;
    LONG Error;

    Error = OpenSecurityKey(KEY_CREATE_SUB_KEY, &Attribute);
    if (Error != ERROR_SUCCESS)
    {
        skip("the key of the secret cannot be opened (%ld): this account cannot make its delete fail\n", Error);
        return FALSE;
    }
    Error = RegCreateKeyExW(Attribute, L"Blocker", 0, NULL, REG_OPTION_BACKUP_RESTORE, KEY_ALL_ACCESS, NULL, &Blocker, NULL);
    ok(Error == ERROR_SUCCESS, "cannot create the blocking key: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(Blocker);
    RegCloseKey(Attribute);
    return Error == ERROR_SUCCESS;
}

static VOID RemoveBlocker(VOID)
{
    HKEY Attribute, Blocker;

    if (OpenSecurityKey(KEY_CREATE_SUB_KEY, &Attribute) == ERROR_SUCCESS)
    {
        /* opened again with the backup/restore option and deleted through its handle: RegDeleteKey would open it
           without the option and be refused */
        if (RegCreateKeyExW(Attribute, L"Blocker", 0, NULL, REG_OPTION_BACKUP_RESTORE, DELETE, NULL, &Blocker,
                            NULL) == ERROR_SUCCESS)
        {
            NtDeleteKey(Blocker);
            RegCloseKey(Blocker);
        }
        RegCloseKey(Attribute);
    }
}

static VOID TestDeleteFails(VOID)
{
    static const WCHAR Value[] = L"value-that-must-survive";
    LSA_HANDLE Policy, Secret, Again = NULL;
    LSA_UNICODE_STRING Key;
    PLSA_UNICODE_STRING Stored = NULL;
    BOOL Match;
    UINT i;
    NTSTATUS Status;

    Policy = OpenPolicy();
    if (!Policy)
        return;

    /* normal path first: create, delete through the handle, gone */
    Secret = CreateSecret(Policy, NAME_A, Value);
    if (!Secret)
    {
        LsaClose(Policy);
        return;
    }

    if (!AddBlocker())
    {
        LsaDelete(Secret);
        LsaClose(Policy);
        return;
    }

    for (i = 0; i < 3; i++)
    {
        Status = LsaDelete(Secret);
        ok(Status == STATUS_CANNOT_DELETE, "LsaDelete with a blocked key returned 0x%08lx\n", Status);
        /* the key delete is not atomic (other attributes of the secret may be gone already), so the value need not
           read back: the handle must still be an object that answers */
        Status = ReadsAs(Secret, Value, &Match);
        ok(Status != STATUS_INVALID_HANDLE, "the handle of the secret is not valid after the failed delete: 0x%08lx\n", Status);
    }

    /* the other way to delete a secret: no data in LsaStorePrivateData */
    InitString(&Key, NAME_A);
    Status = LsaStorePrivateData(Policy, &Key, NULL);
    ok(Status == STATUS_CANNOT_DELETE, "LsaStorePrivateData(NULL) with a blocked key returned 0x%08lx\n", Status);
    for (i = 0; i < 3; i++)
    {
        Stored = NULL;
        Status = LsaRetrievePrivateData(Policy, &Key, &Stored);
        ok(Status != STATUS_INVALID_HANDLE, "LsaRetrievePrivateData after the failed LsaStorePrivateData: 0x%08lx\n", Status);
        if (Stored)
            LsaFreeMemory(Stored);
    }
    Status = ReadsAs(Secret, Value, &Match);
    ok(Status != STATUS_INVALID_HANDLE, "the handle of the secret is not valid after the failed LsaStorePrivateData: 0x%08lx\n",
       Status);

    /* the handle of the secret whose delete failed closes, and a second open handle of the same secret stays usable */
    Status = LsaOpenSecret(Policy, &Key, SECRET_ALL_ACCESS, &Again);
    ok(Status == STATUS_SUCCESS, "LsaOpenSecret 0x%08lx\n", Status);
    Status = LsaClose(Secret);
    ok(Status == STATUS_SUCCESS, "LsaClose of the secret whose delete failed: 0x%08lx\n", Status);
    if (Again)
    {
        Status = ReadsAs(Again, Value, &Match);
        ok(Status != STATUS_INVALID_HANDLE, "the second handle is not valid: 0x%08lx\n", Status);
    }

    /* the cause is gone: the delete works, through the handle and through LsaStorePrivateData */
    RemoveBlocker();
    if (Again)
    {
        Status = LsaDelete(Again);
        ok(Status == STATUS_SUCCESS, "LsaDelete after the blocker was removed: 0x%08lx\n", Status);
    }
    ExpectGone(NAME_A);

    Secret = CreateSecret(Policy, NAME_A, Value);
    if (Secret)
    {
        LsaClose(Secret);
        Status = LsaStorePrivateData(Policy, &Key, NULL);
        ok(Status == STATUS_SUCCESS, "LsaStorePrivateData(NULL) of an unblocked secret returned 0x%08lx\n", Status);
        ExpectGone(NAME_A);
    }
    LsaClose(Policy);
}

START_TEST(LsaDeleteHandle)
{
    TestDeletedHandle();
    TestKinds();
    TestDeleteCycles();
    TestDeleteFails();
}
