/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Queries that return pointers into the buffer of the caller: token classes and the names
 *              of a key, of the image of a process and of a thread
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <winreg.h>

#define BUFFER_SIZE 0x4000

static PUCHAR Buffer, Other;

/* The queried data lies in [Buffer, Buffer + Length) and nothing behind it was written */
static
BOOL
Query(
    _In_ PCSTR Name,
    _In_ HANDLE Token,
    _In_ TOKEN_INFORMATION_CLASS Class,
    _Out_ PULONG Length)
{
    NTSTATUS Status;
    ULONG i, Needed = 0;

    Status = NtQueryInformationToken(Token, Class, NULL, 0, &Needed);
    ok(Status == STATUS_BUFFER_TOO_SMALL, "%s: class %d: 0x%lx\n", Name, Class, Status);
    if (Needed == 0 || Needed >= BUFFER_SIZE)
    {
        ok(FALSE, "%s: class %d: length %lu\n", Name, Class, Needed);
        return FALSE;
    }

    /* One byte less than needed: nothing is written */
    FillMemory(Buffer, BUFFER_SIZE, 0xA5);
    Status = NtQueryInformationToken(Token, Class, Buffer, Needed - 1, Length);
    ok(Status == STATUS_BUFFER_TOO_SMALL, "%s: class %d, short: 0x%lx\n", Name, Class, Status);
    ok(*Length == Needed, "%s: class %d, short: length %lu, expected %lu\n", Name, Class, *Length, Needed);
    for (i = 0; i < BUFFER_SIZE && Buffer[i] == 0xA5; i++);
    ok(i == BUFFER_SIZE, "%s: class %d, short: byte %lu was written\n", Name, Class, i);

    /* The pointer fields hold an address of this process that is not the right one */
    for (i = 0; i + sizeof(PVOID) <= Needed; i += sizeof(PVOID))
        *(PVOID *)(Buffer + i) = Other;
    FillMemory(Other, BUFFER_SIZE, 0x5A);
    Status = NtQueryInformationToken(Token, Class, Buffer, Needed, Length);
    ok(Status == STATUS_SUCCESS, "%s: class %d: 0x%lx\n", Name, Class, Status);
    ok(*Length == Needed, "%s: class %d: length %lu, expected %lu\n", Name, Class, *Length, Needed);
    for (i = Needed; i < BUFFER_SIZE && Buffer[i] == 0xA5; i++);
    ok(i == BUFFER_SIZE, "%s: class %d: byte %lu behind the data was written\n", Name, Class, i);
    for (i = 0; i < BUFFER_SIZE && Other[i] == 0x5A; i++);
    ok(i == BUFFER_SIZE, "%s: class %d: byte %lu of the other buffer was written\n", Name, Class, i);
    return NT_SUCCESS(Status);
}

static
BOOL
Inside(
    _In_ PVOID Pointer,
    _In_ ULONG Size,
    _In_ ULONG Length)
{
    return (PUCHAR)Pointer >= Buffer && (PUCHAR)Pointer <= Buffer + Length && Size <= Length - ((PUCHAR)Pointer - Buffer);
}

static
VOID
CompareSids(
    _In_ PCSTR Name,
    _In_ PCSTR What,
    _In_ PSID_AND_ATTRIBUTES Sids,
    _In_ PSID_AND_ATTRIBUTES Expected,
    _In_ ULONG Count,
    _In_ ULONG Length)
{
    ULONG i;

    ok(Inside(Sids, Count * sizeof(*Sids), Length), "%s: %s: the array is not in the buffer\n", Name, What);
    if (!Inside(Sids, Count * sizeof(*Sids), Length))
        return;
    for (i = 0; i < Count; i++)
    {
        ok(Inside(Sids[i].Sid, RtlLengthRequiredSid(0), Length), "%s: %s %lu: the SID is not in the buffer\n", Name, What, i);
        if (!Inside(Sids[i].Sid, RtlLengthRequiredSid(0), Length))
            continue;
        ok(RtlValidSid(Sids[i].Sid) && Inside(Sids[i].Sid, RtlLengthSid(Sids[i].Sid), Length) &&
           RtlEqualSid(Sids[i].Sid, Expected[i].Sid), "%s: %s %lu: another SID\n", Name, What, i);
        ok(Sids[i].Attributes == Expected[i].Attributes, "%s: %s %lu: attributes 0x%lx, expected 0x%lx\n",
           Name, What, i, Sids[i].Attributes, Expected[i].Attributes);
    }
}

static
PVOID
QueryCopy(
    _In_ HANDLE Token,
    _In_ TOKEN_INFORMATION_CLASS Class)
{
    ULONG Length = 0;
    PVOID Data;

    NtQueryInformationToken(Token, Class, NULL, 0, &Length);
    Data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Length + sizeof(PVOID));
    if (Data && !NT_SUCCESS(NtQueryInformationToken(Token, Class, Data, Length, &Length)))
    {
        HeapFree(GetProcessHeap(), 0, Data);
        Data = NULL;
    }
    return Data;
}

static
VOID
TestToken(
    _In_ PCSTR Name,
    _In_ HANDLE Token,
    _In_ ULONG ExpectedRestricted)
{
    PTOKEN_GROUPS_AND_PRIVILEGES All = (PTOKEN_GROUPS_AND_PRIVILEGES)Buffer;
    PTOKEN_USER User = QueryCopy(Token, TokenUser);
    PTOKEN_GROUPS Groups = QueryCopy(Token, TokenGroups);
    PTOKEN_GROUPS Restricted = QueryCopy(Token, TokenRestrictedSids);
    PTOKEN_PRIVILEGES Privileges = QueryCopy(Token, TokenPrivileges);
    TOKEN_STATISTICS Statistics;
    ULONG Length, Size;
    NTSTATUS Status;
    PSID Sid;
    PACL Acl;

    ok(User && Groups && Restricted && Privileges, "%s: the separate classes failed\n", Name);
    if (!User || !Groups || !Restricted || !Privileges)
        goto Cleanup;

    /* Everything at once is what the separate classes return, the user before the groups */
    if (Query(Name, Token, TokenGroupsAndPrivileges, &Length))
    {
        ok(All->SidCount == Groups->GroupCount + 1, "%s: %lu SIDs, %lu groups\n", Name, All->SidCount, Groups->GroupCount);
        if (All->SidCount == Groups->GroupCount + 1)
        {
            CompareSids(Name, "user", All->Sids, &User->User, 1, Length);
            CompareSids(Name, "group", All->Sids + 1, Groups->Groups, Groups->GroupCount, Length);
        }
        ok(Restricted->GroupCount == ExpectedRestricted, "%s: %lu restricting SIDs\n", Name, Restricted->GroupCount);
        ok(All->RestrictedSidCount == ExpectedRestricted, "%s: %lu restricting SIDs\n", Name, All->RestrictedSidCount);
        if (All->RestrictedSidCount == ExpectedRestricted && ExpectedRestricted != 0)
            CompareSids(Name, "restricting SID", All->RestrictedSids, Restricted->Groups, ExpectedRestricted, Length);
        else
            ok(All->RestrictedSids == NULL, "%s: restricting SIDs at %p\n", Name, All->RestrictedSids);

        Size = Privileges->PrivilegeCount * sizeof(LUID_AND_ATTRIBUTES);
        ok(All->PrivilegeCount == Privileges->PrivilegeCount, "%s: %lu privileges, expected %lu\n",
           Name, All->PrivilegeCount, Privileges->PrivilegeCount);
        ok(All->PrivilegeLength == Size, "%s: privilege length %lu, expected %lu\n", Name, All->PrivilegeLength, Size);
        ok(Inside(All->Privileges, Size, Length), "%s: the privileges are not in the buffer\n", Name);
        if (All->PrivilegeCount == Privileges->PrivilegeCount && Inside(All->Privileges, Size, Length))
            ok(!memcmp(All->Privileges, Privileges->Privileges, Size), "%s: other privileges\n", Name);

        Status = NtQueryInformationToken(Token, TokenStatistics, &Statistics, sizeof(Statistics), &Size);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(RtlEqualLuid(&All->AuthenticationId, &Statistics.AuthenticationId), "%s: another authentication ID\n", Name);
    }

    if (Query(Name, Token, TokenOwner, &Length))
    {
        Sid = ((PTOKEN_OWNER)Buffer)->Owner;
        ok(Sid == Buffer + sizeof(TOKEN_OWNER), "%s: owner at %p, buffer %p\n", Name, Sid, Buffer);
        if (Sid == Buffer + sizeof(TOKEN_OWNER))
            ok(RtlValidSid(Sid) && RtlLengthSid(Sid) == Length - sizeof(TOKEN_OWNER), "%s: owner SID\n", Name);
    }
    if (Query(Name, Token, TokenPrimaryGroup, &Length))
    {
        Sid = ((PTOKEN_PRIMARY_GROUP)Buffer)->PrimaryGroup;
        ok(Sid == Buffer + sizeof(TOKEN_PRIMARY_GROUP), "%s: primary group at %p, buffer %p\n", Name, Sid, Buffer);
        if (Sid == Buffer + sizeof(TOKEN_PRIMARY_GROUP))
            ok(RtlValidSid(Sid) && RtlLengthSid(Sid) == Length - sizeof(TOKEN_PRIMARY_GROUP), "%s: primary group SID\n", Name);
    }
    if (Query(Name, Token, TokenDefaultDacl, &Length))
    {
        Acl = ((PTOKEN_DEFAULT_DACL)Buffer)->DefaultDacl;
        ok(Acl == (PACL)(Buffer + sizeof(TOKEN_DEFAULT_DACL)), "%s: default DACL at %p, buffer %p\n", Name, Acl, Buffer);
        if (Acl == (PACL)(Buffer + sizeof(TOKEN_DEFAULT_DACL)))
            ok(RtlValidAcl(Acl) && Acl->AclSize == Length - sizeof(TOKEN_DEFAULT_DACL), "%s: default DACL\n", Name);
    }

Cleanup:
    HeapFree(GetProcessHeap(), 0, User);
    HeapFree(GetProcessHeap(), 0, Groups);
    HeapFree(GetProcessHeap(), 0, Restricted);
    HeapFree(GetProcessHeap(), 0, Privileges);
}

/* The name of a key with every buffer length. The buffer ends at a page that cannot be accessed. */
static
VOID
TestKeyName(VOID)
{
    static const WCHAR KeyName[] = L"\\REGISTRY\\MACHINE\\SOFTWARE";
    const ULONG NameLength = sizeof(KeyName) - sizeof(WCHAR);
    const ULONG Full = sizeof(OBJECT_NAME_INFORMATION) + sizeof(KeyName);
    ULONG Length, Copied, ReturnLength, OldProtect;
    POBJECT_NAME_INFORMATION Info;
    PUCHAR Pages;
    NTSTATUS Status;
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE", 0, KEY_READ | KEY_WOW64_64KEY, &Key))
    {
        skip("no key\n");
        return;
    }
    Pages = VirtualAlloc(NULL, 0x2000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!Pages || !VirtualProtect(Pages + 0x1000, 0x1000, PAGE_NOACCESS, &OldProtect))
    {
        skip("no memory\n");
        RegCloseKey(Key);
        return;
    }

    for (Length = 0; Length <= Full + 8; Length++)
    {
        Info = (POBJECT_NAME_INFORMATION)(Pages + 0x1000 - Length);
        FillMemory(Pages, 0x1000, 0xA5);
        if (Length >= sizeof(*Info))
            Info->Name.Buffer = (PWSTR)Other;
        FillMemory(Other, BUFFER_SIZE, 0x5A);
        ReturnLength = 0x55555555;
        Status = NtQueryObject(Key, ObjectNameInformation, Info, Length, &ReturnLength);
        ok(ReturnLength == Full, "length %lu: needs %lu, expected %lu\n", Length, ReturnLength, Full);
        ok(Other[0] == 0x5A && Other[1] == 0x5A && Other[NameLength] == 0x5A, "length %lu: the other buffer was written\n", Length);
        ok(Pages[0x1000 - Length - 1] == 0xA5, "length %lu: written before the buffer\n", Length);
        if (Length >= Full)
        {
            ok(Status == STATUS_SUCCESS, "length %lu: 0x%lx\n", Length, Status);
            ok(Info->Name.Length == NameLength, "length %lu: name length %u\n", Length, Info->Name.Length);
            ok(Info->Name.Buffer == (PWSTR)(Info + 1), "length %lu: name at %p, buffer %p\n", Length, Info->Name.Buffer, Info);
            ok(!_wcsicmp((PWSTR)(Info + 1), KeyName), "length %lu: another name\n", Length);
            continue;
        }
        ok(Status == STATUS_INFO_LENGTH_MISMATCH, "length %lu: 0x%lx\n", Length, Status);
        if (Length < sizeof(*Info) + sizeof(WCHAR))
        {
            /* Not even the terminator fits: nothing is written */
            if (Length > sizeof(*Info))
                ok(((PUCHAR)(Info + 1))[0] == 0xA5, "length %lu: written\n", Length);
            continue;
        }
        /* The beginning of the name, terminated */
        Copied = (Length - sizeof(*Info)) / sizeof(WCHAR) - 1;
        ok(!_wcsnicmp((PWSTR)(Info + 1), KeyName, Copied), "length %lu: another beginning\n", Length);
        ok(((PWSTR)(Info + 1))[Copied] == UNICODE_NULL, "length %lu: not terminated\n", Length);
    }

    VirtualFree(Pages, 0, MEM_RELEASE);
    RegCloseKey(Key);
}

/* A UNICODE_STRING with its characters behind it, as the process and thread classes return it */
static
VOID
CheckName(
    _In_ PCSTR What,
    _In_ NTSTATUS Status,
    _In_ ULONG ReturnLength,
    _In_ ULONG Needed,
    _In_opt_ PCWSTR Expected)
{
    PUNICODE_STRING String = (PUNICODE_STRING)Buffer;
    ULONG i;

    ok(Status == STATUS_SUCCESS, "%s: 0x%lx\n", What, Status);
    ok(ReturnLength == Needed, "%s: length %lu, expected %lu\n", What, ReturnLength, Needed);
    ok(String->Buffer == (PWSTR)(String + 1), "%s: name at %p, buffer %p\n", What, String->Buffer, String);
    ok(String->Length != 0 && String->Length <= Needed - sizeof(*String), "%s: name length %u\n", What, String->Length);
    if (Expected)
    {
        ok(String->Length == wcslen(Expected) * sizeof(WCHAR) && !memcmp(String + 1, Expected, String->Length),
           "%s: another name\n", What);
    }
    for (i = Needed; i < BUFFER_SIZE && Buffer[i] == 0xA5; i++);
    ok(i == BUFFER_SIZE, "%s: byte %lu behind the data was written\n", What, i);
    for (i = 0; i < BUFFER_SIZE && Other[i] == 0x5A; i++);
    ok(i == BUFFER_SIZE, "%s: byte %lu of the other buffer was written\n", What, i);
}

static
VOID
TestImageAndThreadName(VOID)
{
    static WCHAR Name[] = L"output pointer test";
    PUNICODE_STRING String = (PUNICODE_STRING)Buffer;
    WCHAR Path[MAX_PATH];
    UNICODE_STRING ThreadName;
    ULONG Needed, Length;
    NTSTATUS Status;

    Needed = 0;
    Status = NtQueryInformationProcess(NtCurrentProcess(), ProcessImageFileNameWin32, NULL, 0, &Needed);
    ok_ntstatus(Status, STATUS_INFO_LENGTH_MISMATCH);
    ok(Needed > sizeof(*String) && Needed < BUFFER_SIZE, "image name: needs %lu\n", Needed);
    if (Needed > sizeof(*String) && Needed < BUFFER_SIZE)
    {
        FillMemory(Buffer, BUFFER_SIZE, 0xA5);
        FillMemory(Other, BUFFER_SIZE, 0x5A);
        String->Buffer = (PWSTR)Other;
        Status = NtQueryInformationProcess(NtCurrentProcess(), ProcessImageFileNameWin32, Buffer, Needed, &Length);
        CheckName("image name", Status, Length, Needed, NULL);
        if (GetModuleFileNameW(NULL, Path, _countof(Path)) && NT_SUCCESS(Status))
        {
            ok(String->Length == wcslen(Path) * sizeof(WCHAR) && !_wcsnicmp((PWSTR)(String + 1), Path, wcslen(Path)),
               "image name: another name than %ls\n", Path);
        }
    }

    RtlInitUnicodeString(&ThreadName, Name);
    Status = NtSetInformationThread(NtCurrentThread(), ThreadNameInformation, &ThreadName, sizeof(ThreadName));
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Needed = 0;
    Status = NtQueryInformationThread(NtCurrentThread(), ThreadNameInformation, NULL, 0, &Needed);
    ok_ntstatus(Status, STATUS_BUFFER_TOO_SMALL);
    ok(Needed == sizeof(*String) + ThreadName.Length, "thread name: needs %lu\n", Needed);
    if (Needed == sizeof(*String) + ThreadName.Length)
    {
        FillMemory(Buffer, BUFFER_SIZE, 0xA5);
        FillMemory(Other, BUFFER_SIZE, 0x5A);
        String->Buffer = (PWSTR)Other;
        Status = NtQueryInformationThread(NtCurrentThread(), ThreadNameInformation, Buffer, Needed, &Length);
        CheckName("thread name", Status, Length, Needed, Name);
    }
}

START_TEST(NtQueryOutputPointers)
{
    SID_IDENTIFIER_AUTHORITY WorldAuthority = { SECURITY_WORLD_SID_AUTHORITY };
    TOKEN_GROUPS Restrict;
    HANDLE Token, Filtered;
    NTSTATUS Status;
    PSID World;

    Buffer = VirtualAlloc(NULL, BUFFER_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    Other = VirtualAlloc(NULL, BUFFER_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!Buffer || !Other)
    {
        skip("no memory\n");
        return;
    }

    TestKeyName();
    TestImageAndThreadName();

    Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Token);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    TestToken("process", Token, 0);

    Status = RtlAllocateAndInitializeSid(&WorldAuthority, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &World);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Restrict.GroupCount = 1;
        Restrict.Groups[0].Sid = World;
        Restrict.Groups[0].Attributes = 0;
        Status = NtFilterToken(Token, DISABLE_MAX_PRIVILEGE, NULL, NULL, &Restrict, &Filtered);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            TestToken("restricted", Filtered, 1);
            NtClose(Filtered);
        }
        RtlFreeSid(World);
    }
    NtClose(Token);
    VirtualFree(Buffer, 0, MEM_RELEASE);
    VirtualFree(Other, 0, MEM_RELEASE);
}
