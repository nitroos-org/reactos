/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that the primary group and the default DACL of a token do not change each other
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static BYTE DaclBuffer[1024], GroupsBuffer[4096];

static void CheckToken(HANDLE Token, PSID Group, PACL Dacl, int Line)
{
    static BYTE Buffer[1024];
    ULONG Length;
    NTSTATUS Status;

    Status = NtQueryInformationToken(Token, TokenPrimaryGroup, Buffer, sizeof(Buffer), &Length);
    ok_(__FILE__, Line)(Status == STATUS_SUCCESS, "status %lx\n", Status);
    if (NT_SUCCESS(Status))
        ok_(__FILE__, Line)(RtlEqualSid(((PTOKEN_PRIMARY_GROUP)Buffer)->PrimaryGroup, Group), "wrong group\n");

    Status = NtQueryInformationToken(Token, TokenDefaultDacl, Buffer, sizeof(Buffer), &Length);
    ok_(__FILE__, Line)(Status == STATUS_SUCCESS, "status %lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        PACL Current = ((PTOKEN_DEFAULT_DACL)Buffer)->DefaultDacl;

        ok_(__FILE__, Line)(Current && Current->AclSize == Dacl->AclSize && !memcmp(Current, Dacl, Dacl->AclSize),
                            "the default DACL changed\n");
    }
}

static ULONG MakeDacl(PSID Sid, ULONG Entries)
{
    PACL Dacl = (PACL)DaclBuffer;
    ULONG Size = sizeof(ACL) + Entries * (FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(Sid)), i;

    RtlCreateAcl(Dacl, Size, ACL_REVISION);
    for (i = 0; i < Entries; i++)
        RtlAddAccessAllowedAce(Dacl, ACL_REVISION, GENERIC_READ + i, Sid);
    return Size;
}

START_TEST(NtSetInformationToken_PrimaryGroup)
{
    static const ULONG Entries[] = { 6, 1, 10, 0, 3 };
    PTOKEN_GROUPS Groups = (PTOKEN_GROUPS)GroupsBuffer;
    PACL Dacl = (PACL)DaclBuffer;
    TOKEN_PRIMARY_GROUP Group;
    TOKEN_DEFAULT_DACL Default;
    HANDLE Process, Token;
    ULONG Length, i, j;
    NTSTATUS Status;

    Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Process);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = NtDuplicateToken(Process, TOKEN_ALL_ACCESS, NULL, FALSE, TokenPrimary, &Token);
    ok_ntstatus(Status, STATUS_SUCCESS);
    NtClose(Process);
    if (!NT_SUCCESS(Status))
        return;
    Status = NtQueryInformationToken(Token, TokenGroups, Groups, sizeof(GroupsBuffer), &Length);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status) || !Groups->GroupCount)
    {
        NtClose(Token);
        return;
    }

    /* Each new DACL is followed by changes of the group: SIDs of different lengths, some of them twice */
    for (i = 0; i < _countof(Entries); i++)
    {
        Length = MakeDacl(Groups->Groups[0].Sid, Entries[i]);
        Default.DefaultDacl = Dacl;
        Status = NtSetInformationToken(Token, TokenDefaultDacl, &Default, sizeof(Default));
        ok(Status == STATUS_SUCCESS, "%lu bytes: status %lx\n", Length, Status);
        if (!NT_SUCCESS(Status))
            break;
        for (j = 0; j < 2 * Groups->GroupCount; j++)
        {
            Group.PrimaryGroup = Groups->Groups[j / 2].Sid;
            Status = NtSetInformationToken(Token, TokenPrimaryGroup, &Group, sizeof(Group));
            ok(Status == STATUS_SUCCESS, "group %lu: status %lx\n", j / 2, Status);
            if (NT_SUCCESS(Status))
                CheckToken(Token, Group.PrimaryGroup, Dacl, __LINE__);
        }
    }
    NtClose(Token);
}
