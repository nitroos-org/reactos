/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The descriptor of the devices that anybody may open: Everyone gets read, write and execute, no more
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Windows Server 2022 (measured, descriptors of the device objects, SDDL):
 *   \Device\NamedPipe, \Device\Null, \Device\Afd, \Device\Mailslot, \Device\KsecDD:
 *   O:BAG:SYD:(A;;0x1201bf;;;WD)(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1200a9;;;RC)
 *   \Device\Ip and \Device\Ip6: the same, checked here including the RC ACE
 */

#include "precomp.h"

static PACCESS_ALLOWED_ACE FindAce(PACL Dacl, PSID Sid)
{
    ULONG i;
    PACCESS_ALLOWED_ACE Ace;

    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (NT_SUCCESS(RtlGetAce(Dacl, i, (PVOID *)&Ace)) && RtlEqualSid(Sid, &Ace->SidStart))
            return Ace;
    }
    return NULL;
}

static void CheckDevice(PCWSTR Path, BOOLEAN ExpectRestrictedCode)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle;
    NTSTATUS Status;
    BYTE Buffer[1024];
    ULONG Length;
    PSECURITY_DESCRIPTOR Sd = (PSECURITY_DESCRIPTOR)Buffer;
    PACL Dacl;
    BOOLEAN Present, Defaulted;
    PACCESS_ALLOWED_ACE Ace;
    SID_IDENTIFIER_AUTHORITY WorldAuthority = { SECURITY_WORLD_SID_AUTHORITY };
    SID_IDENTIFIER_AUTHORITY NtAuthority = { SECURITY_NT_AUTHORITY };
    UCHAR WorldBuffer[16], SystemBuffer[16], AdminsBuffer[16], ServiceBuffer[16], RestrictedBuffer[16];
    PSID World = (PSID)WorldBuffer, System = (PSID)SystemBuffer, Admins = (PSID)AdminsBuffer, Service = (PSID)ServiceBuffer;
    PSID Restricted = (PSID)RestrictedBuffer;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Handle, READ_CONTROL, &Attributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0);
    if (!NT_SUCCESS(Status))
    {
        skip("%ls: cannot open (0x%08lx)\n", Path, Status);
        return;
    }
    Status = NtQuerySecurityObject(Handle, DACL_SECURITY_INFORMATION, Sd, sizeof(Buffer), &Length);
    NtClose(Handle);
    if (!NT_SUCCESS(Status))
    {
        skip("%ls: cannot read the descriptor (0x%08lx)\n", Path, Status);
        return;
    }

    RtlInitializeSid(World, &WorldAuthority, 1);
    *RtlSubAuthoritySid(World, 0) = SECURITY_WORLD_RID;
    RtlInitializeSid(System, &NtAuthority, 1);
    *RtlSubAuthoritySid(System, 0) = SECURITY_LOCAL_SYSTEM_RID;
    RtlInitializeSid(Admins, &NtAuthority, 2);
    *RtlSubAuthoritySid(Admins, 0) = SECURITY_BUILTIN_DOMAIN_RID;
    *RtlSubAuthoritySid(Admins, 1) = DOMAIN_ALIAS_RID_ADMINS;
    RtlInitializeSid(Service, &NtAuthority, 1);
    *RtlSubAuthoritySid(Service, 0) = SECURITY_NETWORK_SERVICE_RID;
    RtlInitializeSid(Restricted, &NtAuthority, 1);
    *RtlSubAuthoritySid(Restricted, 0) = SECURITY_RESTRICTED_CODE_RID;

    Status = RtlGetDaclSecurityDescriptor(Sd, &Present, &Dacl, &Defaulted);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status) || !Present || !Dacl)
    {
        ok(0, "%ls: no DACL\n", Path);
        return;
    }

    Ace = FindAce(Dacl, World);
    ok(Ace != NULL, "%ls: no ACE for Everyone\n", Path);
    if (Ace)
        ok(Ace->Mask == 0x001201bf, "%ls: Everyone has 0x%08lx, expected 0x001201bf\n", Path, Ace->Mask);

    Ace = FindAce(Dacl, System);
    ok(Ace != NULL, "%ls: no ACE for SYSTEM\n", Path);
    if (Ace)
        ok(Ace->Mask == 0x001f01ff, "%ls: SYSTEM has 0x%08lx, expected 0x001f01ff\n", Path, Ace->Mask);

    Ace = FindAce(Dacl, Admins);
    ok(Ace != NULL, "%ls: no ACE for Administrators\n", Path);
    if (Ace)
        ok(Ace->Mask == 0x001f01ff, "%ls: Administrators have 0x%08lx, expected 0x001f01ff\n", Path, Ace->Mask);

    /* Windows has no ACE for Network Service on these devices */
    ok(FindAce(Dacl, Service) == NULL, "%ls: has an ACE for Network Service\n", Path);

    /* the restricted code ACE (read and execute): a token whose only restricting SID is RC can open the IP devices
       for IcmpCreateFile; the TCP and raw devices have none */
    if (ExpectRestrictedCode)
    {
        Ace = FindAce(Dacl, Restricted);
        ok(Ace != NULL, "%ls: no ACE for the restricted code SID\n", Path);
        if (Ace)
            ok(Ace->Mask == 0x001200a9, "%ls: restricted code has 0x%08lx, expected 0x001200a9\n", Path, Ace->Mask);
    }
}

START_TEST(DeviceOpenDescriptor)
{
    CheckDevice(L"\\Device\\Null", FALSE);
    CheckDevice(L"\\Device\\NamedPipe", FALSE);
    CheckDevice(L"\\Device\\Mailslot", FALSE);
    CheckDevice(L"\\Device\\Afd", FALSE);
    CheckDevice(L"\\Device\\KsecDD", FALSE);
    CheckDevice(L"\\Device\\Ip", TRUE);
    CheckDevice(L"\\Device\\Ip6", TRUE);
}
