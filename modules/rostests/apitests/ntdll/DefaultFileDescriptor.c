/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The security descriptor of a file whose driver does not answer security queries
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define SID_SIZE    12                                  /* S-1-1-0 */
#define ACL_SIZE    (sizeof(ACL) + 8 + SID_SIZE)        /* one ACE for it */

static const SID g_World = { SID_REVISION, 1, { SECURITY_WORLD_SID_AUTHORITY }, { SECURITY_WORLD_RID } };

/* One ACL with one ACE for everyone. Returns the offset behind it */
static ULONG CheckAcl(PBYTE Sd, ULONG Offset, ULONG Expected, UCHAR Type, UCHAR Flags, ACCESS_MASK Mask)
{
    PACL Acl = (PACL)(Sd + Offset);
    PACCESS_ALLOWED_ACE Ace = (PACCESS_ALLOWED_ACE)(Acl + 1);

    ok(Offset == Expected, "The ACL is at %lu, expected %lu\n", Offset, Expected);
    if (Offset != Expected)
        return Expected + ACL_SIZE;
    ok(RtlValidAcl(Acl), "The ACL is not valid\n");
    ok(Acl->AclRevision == ACL_REVISION, "Revision %u\n", Acl->AclRevision);
    ok(Acl->AclSize == ACL_SIZE, "Size %u\n", Acl->AclSize);
    ok(Acl->AceCount == 1, "%u ACEs\n", Acl->AceCount);
    ok(Ace->Header.AceType == Type, "ACE type %u\n", Ace->Header.AceType);
    ok(Ace->Header.AceFlags == Flags, "ACE flags %x\n", Ace->Header.AceFlags);
    ok(Ace->Header.AceSize == 8 + SID_SIZE, "ACE size %u\n", Ace->Header.AceSize);
    ok(Ace->Mask == Mask, "ACE mask %lx\n", Ace->Mask);
    ok(!memcmp(&Ace->SidStart, &g_World, SID_SIZE), "The ACE is not for everyone\n");
    return Expected + ACL_SIZE;
}

static void TestQuery(HANDLE File, SECURITY_INFORMATION Information)
{
    ULONG Buffer[64], Length, Needed, Offset = sizeof(SECURITY_DESCRIPTOR_RELATIVE);
    SECURITY_DESCRIPTOR_RELATIVE *Sd = (PVOID)Buffer;
    PBYTE Bytes = (PBYTE)Buffer;
    SECURITY_DESCRIPTOR_CONTROL Control = SE_SELF_RELATIVE;
    NTSTATUS Status;
    ULONG i;

    Needed = sizeof(SECURITY_DESCRIPTOR_RELATIVE);
    if (Information & OWNER_SECURITY_INFORMATION) Needed += SID_SIZE;
    if (Information & GROUP_SECURITY_INFORMATION) Needed += SID_SIZE;
    if (Information & DACL_SECURITY_INFORMATION) Needed += ACL_SIZE, Control |= SE_DACL_PRESENT;
    if (Information & SACL_SECURITY_INFORMATION) Needed += ACL_SIZE, Control |= SE_SACL_PRESENT;

    Length = 0xdead;
    Status = NtQuerySecurityObject(File, Information, NULL, 0, &Length);
    ok(Status == STATUS_BUFFER_TOO_SMALL, "No buffer: status %lx\n", Status);
    ok(Length == Needed, "No buffer: length %lu, expected %lu\n", Length, Needed);

    memset(Buffer, 0xcc, sizeof(Buffer));
    Length = 0xdead;
    Status = NtQuerySecurityObject(File, Information, Sd, Needed - 1, &Length);
    ok(Status == STATUS_BUFFER_TOO_SMALL, "A byte too small: status %lx\n", Status);
    ok(Length == Needed, "A byte too small: length %lu, expected %lu\n", Length, Needed);
    for (i = 0; i < sizeof(Buffer) && Bytes[i] == 0xcc; i++);
    ok(i == sizeof(Buffer), "A byte too small: byte %lu is written\n", i);

    Length = 0xdead;
    Status = NtQuerySecurityObject(File, Information, Sd, Needed, &Length);
    ok(Status == STATUS_SUCCESS, "Status %lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;
    ok(Length == Needed, "Length %lu, expected %lu\n", Length, Needed);
    for (i = Needed; i < sizeof(Buffer) && Bytes[i] == 0xcc; i++);
    ok(i == sizeof(Buffer), "Byte %lu behind the descriptor is written\n", i);

    ok(RtlValidRelativeSecurityDescriptor(Sd, Needed, Information), "The descriptor is not valid\n");
    ok(Sd->Revision == SECURITY_DESCRIPTOR_REVISION, "Revision %u\n", Sd->Revision);
    ok(Sd->Control == Control, "Control %x, expected %x\n", Sd->Control, Control);

    if (Information & OWNER_SECURITY_INFORMATION)
    {
        ok(Sd->Owner == Offset, "The owner is at %lu, expected %lu\n", Sd->Owner, Offset);
        ok(!memcmp(Bytes + Offset, &g_World, SID_SIZE), "The owner is not everyone\n");
        Offset += SID_SIZE;
    }
    else
        ok(!Sd->Owner, "The owner is at %lu\n", Sd->Owner);
    if (Information & GROUP_SECURITY_INFORMATION)
    {
        ok(Sd->Group == Offset, "The group is at %lu, expected %lu\n", Sd->Group, Offset);
        ok(!memcmp(Bytes + Offset, &g_World, SID_SIZE), "The group is not everyone\n");
        Offset += SID_SIZE;
    }
    else
        ok(!Sd->Group, "The group is at %lu\n", Sd->Group);
    if (Information & DACL_SECURITY_INFORMATION)
        Offset = CheckAcl(Bytes, Sd->Dacl, Offset, ACCESS_ALLOWED_ACE_TYPE, 0, GENERIC_ALL);
    else
        ok(!Sd->Dacl, "The DACL is at %lu\n", Sd->Dacl);
    if (Information & SACL_SECURITY_INFORMATION)
        Offset = CheckAcl(Bytes, Sd->Sacl, Offset, SYSTEM_AUDIT_ACE_TYPE,
                          SUCCESSFUL_ACCESS_ACE_FLAG | FAILED_ACCESS_ACE_FLAG,
                          ACCESS_SYSTEM_SECURITY | STANDARD_RIGHTS_ALL);
    else
        ok(!Sd->Sacl, "The SACL is at %lu\n", Sd->Sacl);
}

START_TEST(DefaultFileDescriptor)
{
    static const SECURITY_INFORMATION Tests[] =
    {
        OWNER_SECURITY_INFORMATION,
        GROUP_SECURITY_INFORMATION,
        DACL_SECURITY_INFORMATION,
        SACL_SECURITY_INFORMATION,
        OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION,
        OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
        DACL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION,
        OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION,
    };
    /* The device takes any file name and has no answer to a security query */
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Null\\file");
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    BOOLEAN WasEnabled;
    NTSTATUS Status;
    HANDLE File;
    ULONG i;

    if (!is_reactos())
    {
        skip("The default descriptor is not measured on Windows\n");
        return;
    }

    /* for the SACL */
    Status = RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, TRUE, FALSE, &WasEnabled);
    if (!NT_SUCCESS(Status))
    {
        skip("No security privilege: %lx\n", Status);
        return;
    }
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&File, READ_CONTROL | ACCESS_SYSTEM_SECURITY | SYNCHRONIZE, &ObjectAttributes, &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT);
    ok(Status == STATUS_SUCCESS, "NtOpenFile: %lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        for (i = 0; i < _countof(Tests); i++)
        {
            winetest_push_context("Information %lx", Tests[i]);
            TestQuery(File, Tests[i]);
            winetest_pop_context();
        }
        NtClose(File);
    }
    RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, WasEnabled, FALSE, &WasEnabled);
}
