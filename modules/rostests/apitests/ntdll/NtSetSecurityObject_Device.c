/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the status of NtSetSecurityObject on a device
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define AUDIT_ACE_SIZE (FIELD_OFFSET(SYSTEM_AUDIT_ACE, SidStart) + 12)

/* The most entries an ACL can have: no other entry fits */
#define MAX_AUDIT_ACES ((MAXUSHORT - sizeof(ACL)) / AUDIT_ACE_SIZE)

static ULONG FillSacl(PACL Sacl, PSID Sid, ULONG Count)
{
    ULONG i;
    PSYSTEM_AUDIT_ACE Ace = (PSYSTEM_AUDIT_ACE)(Sacl + 1);

    RtlCreateAcl(Sacl, sizeof(ACL) + Count * AUDIT_ACE_SIZE, ACL_REVISION);
    for (i = 0; i < Count; i++)
    {
        Ace->Header.AceType = SYSTEM_AUDIT_ACE_TYPE;
        Ace->Header.AceFlags = FAILED_ACCESS_ACE_FLAG;
        Ace->Header.AceSize = AUDIT_ACE_SIZE;
        Ace->Mask = WRITE_OWNER;
        RtlCopySid(12, &Ace->SidStart, Sid);
        Ace = (PSYSTEM_AUDIT_ACE)((PUCHAR)Ace + AUDIT_ACE_SIZE);
    }
    Sacl->AceCount = (USHORT)Count;
    return Sacl->AclSize;
}

static ULONG QueryLength(HANDLE Handle, SECURITY_INFORMATION Information)
{
    ULONG Length = 0;
    NTSTATUS Status = NtQuerySecurityObject(Handle, Information, NULL, 0, &Length);

    ok_ntstatus(Status, STATUS_BUFFER_TOO_SMALL);
    return Length;
}

START_TEST(NtSetSecurityObject_Device)
{
    static SID WorldSid = { SID_REVISION, 1, { SECURITY_WORLD_SID_AUTHORITY }, { SECURITY_WORLD_RID } };
    static SID MediumSid = { SID_REVISION, 1, { SECURITY_MANDATORY_LABEL_AUTHORITY }, { SECURITY_MANDATORY_MEDIUM_RID } };
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Null");
    struct { ACL Acl; SYSTEM_MANDATORY_LABEL_ACE Ace; ULONG Rest[2]; } Label;
    SECURITY_DESCRIPTOR Descriptor;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle;
    NTSTATUS Status;
    BOOLEAN Old;
    PVOID OldSacl, OldLabel;
    ULONG OldSaclLength, OldLabelLength, Size, Length;
    PACL Sacl;

    Status = RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, TRUE, FALSE, &Old);
    if (!NT_SUCCESS(Status))
    {
        skip("The test needs the security privilege, status %lx\n", Status);
        return;
    }
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Handle, ACCESS_SYSTEM_SECURITY | READ_CONTROL | WRITE_OWNER, &Attributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    /* What must be there again at the end */
    OldSaclLength = QueryLength(Handle, SACL_SECURITY_INFORMATION);
    OldLabelLength = QueryLength(Handle, LABEL_SECURITY_INFORMATION);
    OldSacl = HeapAlloc(GetProcessHeap(), 0, OldSaclLength);
    OldLabel = HeapAlloc(GetProcessHeap(), 0, OldLabelLength);
    Status = NtQuerySecurityObject(Handle, SACL_SECURITY_INFORMATION, OldSacl, OldSaclLength, &Length);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Status = NtQuerySecurityObject(Handle, LABEL_SECURITY_INFORMATION, OldLabel, OldLabelLength, &Length);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* A small SACL is set */
    Sacl = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MAXUSHORT + 1);
    Size = FillSacl(Sacl, &WorldSid, 2);
    RtlCreateSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION);
    RtlSetSaclSecurityDescriptor(&Descriptor, TRUE, Sacl, FALSE);
    Status = NtSetSecurityObject(Handle, SACL_SECURITY_INFORMATION, &Descriptor);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_int(QueryLength(Handle, SACL_SECURITY_INFORMATION), sizeof(SECURITY_DESCRIPTOR_RELATIVE) + Size);
    ok_int(QueryLength(Handle, LABEL_SECURITY_INFORMATION), OldLabelLength);

    /* The largest one fits only if the device has no label, which would stay in the same ACL. The status says which it was */
    Length = QueryLength(Handle, SACL_SECURITY_INFORMATION);
    Size = FillSacl(Sacl, &WorldSid, MAX_AUDIT_ACES);
    Status = NtSetSecurityObject(Handle, SACL_SECURITY_INFORMATION, &Descriptor);
    trace("SACL of %lu bytes: status %lx\n", Size, Status);
    if (NT_SUCCESS(Status))
        Length = sizeof(SECURITY_DESCRIPTOR_RELATIVE) + Size;
    ok_int(QueryLength(Handle, SACL_SECURITY_INFORMATION), Length);
    if (NT_SUCCESS(Status))
    {

        /* The label has no room in the same ACL: the call fails and says so */
        RtlZeroMemory(&Label, sizeof(Label));
        RtlCreateAcl(&Label.Acl, sizeof(ACL) + AUDIT_ACE_SIZE, ACL_REVISION);
        Label.Ace.Header.AceType = SYSTEM_MANDATORY_LABEL_ACE_TYPE;
        Label.Ace.Header.AceSize = AUDIT_ACE_SIZE;
        Label.Ace.Mask = SYSTEM_MANDATORY_LABEL_NO_WRITE_UP;
        RtlCopySid(12, &Label.Ace.SidStart, &MediumSid);
        Label.Acl.AceCount = 1;
        RtlSetSaclSecurityDescriptor(&Descriptor, TRUE, &Label.Acl, FALSE);
        Status = NtSetSecurityObject(Handle, LABEL_SECURITY_INFORMATION, &Descriptor);
        ok(!NT_SUCCESS(Status), "status %lx\n", Status);
        ok_int(QueryLength(Handle, LABEL_SECURITY_INFORMATION), OldLabelLength);
        ok_int(QueryLength(Handle, SACL_SECURITY_INFORMATION), Length);
    }

    /* As before */
    Status = NtSetSecurityObject(Handle, SACL_SECURITY_INFORMATION, OldSacl);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = NtSetSecurityObject(Handle, LABEL_SECURITY_INFORMATION, OldLabel);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_int(QueryLength(Handle, LABEL_SECURITY_INFORMATION), OldLabelLength);

    HeapFree(GetProcessHeap(), 0, Sacl);
    HeapFree(GetProcessHeap(), 0, OldSacl);
    HeapFree(GetProcessHeap(), 0, OldLabel);
    NtClose(Handle);
    RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, Old, FALSE, &Old);
}
