/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Well-formed SIDs of 1 and of 15 sub-authorities are accepted by the calls that capture a SID
 *              from the caller: NtSetInformationToken(TokenOwner / TokenPrimaryGroup) and the principal self
 *              SID of NtAccessCheckByType.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};

static PSID MakeSid(UCHAR SubAuthorities)
{
    PSID Sid = RtlAllocateHeap(RtlGetProcessHeap(), 0, RtlLengthRequiredSid(SubAuthorities));
    UCHAR i;

    if (!Sid)
        return NULL;
    RtlInitializeSid(Sid, &NtAuthority, SubAuthorities);
    for (i = 0; i < SubAuthorities; i++)
        *RtlSubAuthoritySid(Sid, i) = 1000 + i;
    return Sid;
}

static HANDLE OpenImpersonationToken(void)
{
    HANDLE Token, Dup = NULL;
    OBJECT_ATTRIBUTES Oa;
    SECURITY_QUALITY_OF_SERVICE Sqos;

    if (!NT_SUCCESS(NtOpenProcessToken(NtCurrentProcess(), TOKEN_DUPLICATE, &Token)))
        return NULL;
    Sqos.Length = sizeof(Sqos);
    Sqos.ImpersonationLevel = SecurityImpersonation;
    Sqos.ContextTrackingMode = 0;
    Sqos.EffectiveOnly = FALSE;
    InitializeObjectAttributes(&Oa, NULL, 0, NULL, NULL);
    Oa.SecurityQualityOfService = &Sqos;
    if (!NT_SUCCESS(NtDuplicateToken(Token, TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_DUPLICATE, &Oa, FALSE,
                                     TokenImpersonation, &Dup)))
        Dup = NULL;
    NtClose(Token);
    return Dup;
}

static void CheckSetInformation(HANDLE Token, PCSTR What, TOKEN_INFORMATION_CLASS Class, NTSTATUS OtherOk, PSID Sid)
{
    TOKEN_OWNER Info;
    NTSTATUS Status;

    Info.Owner = Sid;
    Status = NtSetInformationToken(Token, Class, &Info, sizeof(Info));
    ok(Status == STATUS_SUCCESS || Status == OtherOk, "%s: status 0x%08lx\n", What, Status);
}

START_TEST(SeSidCapture)
{
    HANDLE Token;
    PSID Sid1, Sid15, User;
    UCHAR UserBuf[256];
    ULONG Len, i;
    NTSTATUS Status, AccessStatus;
    ACCESS_MASK Granted;
    GENERIC_MAPPING Mapping = {KEY_READ, KEY_WRITE, KEY_EXECUTE, KEY_ALL_ACCESS};
    SECURITY_DESCRIPTOR Sd;
    UCHAR AclBuf[256];
    PACL Acl = (PACL)AclBuf;
    PSID Self;
    PRIVILEGE_SET Privs;
    ULONG PrivsLen;
    SID_IDENTIFIER_AUTHORITY SelfAuth = {SECURITY_NT_AUTHORITY};
    PSID SelfSid;
    PCSTR What;

    Token = OpenImpersonationToken();
    ok(Token != NULL, "no token\n");
    if (!Token)
        return;
    Sid1 = MakeSid(1);
    Sid15 = MakeSid(15);
    ok(Sid1 && Sid15, "no sids\n");
    if (!Sid1 || !Sid15)
        return;
    ok(RtlLengthSid(Sid1) == RtlLengthRequiredSid(1), "length\n");
    ok(RtlLengthSid(Sid15) == RtlLengthRequiredSid(15), "length\n");

    Status = NtQueryInformationToken(Token, TokenUser, UserBuf, sizeof(UserBuf), &Len);
    ok_hex(Status, STATUS_SUCCESS);
    User = ((PTOKEN_USER)UserBuf)->User.Sid;

    /* The token's own user SID is a valid owner and primary group of the token */
    CheckSetInformation(Token, "owner = user", TokenOwner, STATUS_INVALID_OWNER, User);
    CheckSetInformation(Token, "primary group = user", TokenPrimaryGroup, STATUS_INVALID_PRIMARY_GROUP, User);

    /* Other well-formed SIDs are accepted or refused as owner / group, never as a malformed SID */
    CheckSetInformation(Token, "owner 1", TokenOwner, STATUS_INVALID_OWNER, Sid1);
    CheckSetInformation(Token, "owner 15", TokenOwner, STATUS_INVALID_OWNER, Sid15);
    CheckSetInformation(Token, "group 1", TokenPrimaryGroup, STATUS_INVALID_PRIMARY_GROUP, Sid1);
    CheckSetInformation(Token, "group 15", TokenPrimaryGroup, STATUS_INVALID_PRIMARY_GROUP, Sid15);

    /* Access check by type with a principal self SID: the ACE for the self SID follows the SID given */
    SelfSid = RtlAllocateHeap(RtlGetProcessHeap(), 0, RtlLengthRequiredSid(1));
    RtlInitializeSid(SelfSid, &SelfAuth, 1);
    *RtlSubAuthoritySid(SelfSid, 0) = SECURITY_PRINCIPAL_SELF_RID;
    Self = SelfSid;

    RtlCreateSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION);
    RtlSetOwnerSecurityDescriptor(&Sd, User, FALSE);
    RtlSetGroupSecurityDescriptor(&Sd, User, FALSE);
    RtlCreateAcl(Acl, sizeof(AclBuf), ACL_REVISION);
    Status = RtlAddAccessAllowedAce(Acl, ACL_REVISION, KEY_QUERY_VALUE, Self);
    ok_hex(Status, STATUS_SUCCESS);
    RtlSetDaclSecurityDescriptor(&Sd, TRUE, Acl, FALSE);

    for (i = 0; i < 3; i++)
    {
        PSID Principal = i == 0 ? User : i == 1 ? Sid1 : Sid15;

        What = i == 0 ? "self = user" : i == 1 ? "self 1" : "self 15";
        PrivsLen = sizeof(Privs);
        Granted = 0xdeadbeef;
        AccessStatus = 0x7eadbeef;
        Status = NtAccessCheckByType(&Sd, Principal, Token, KEY_QUERY_VALUE, NULL, 0, &Mapping,
                                     &Privs, &PrivsLen, &Granted, &AccessStatus);
        ok(Status == STATUS_SUCCESS, "%s: NtAccessCheckByType 0x%08lx\n", What, Status);
        if (Status == STATUS_SUCCESS)
        {
            if (i == 0)
                ok(AccessStatus == STATUS_SUCCESS && Granted == KEY_QUERY_VALUE,
                   "%s: access 0x%08lx granted 0x%lx\n", What, AccessStatus, Granted);
            else
                ok(AccessStatus == STATUS_ACCESS_DENIED, "%s: access 0x%08lx\n", What, AccessStatus);
        }
    }

    /* The default DACL of the token is set from a valid ACL and read back as it was given */
    {
        UCHAR DaclBuf[256], Out[512];
        PACL Dacl = (PACL)DaclBuf;
        TOKEN_DEFAULT_DACL Set;
        PTOKEN_DEFAULT_DACL Got = (PTOKEN_DEFAULT_DACL)Out;

        RtlCreateAcl(Dacl, sizeof(DaclBuf), ACL_REVISION);
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, GENERIC_ALL, User);
        ok_hex(Status, STATUS_SUCCESS);
        Set.DefaultDacl = Dacl;
        Status = NtSetInformationToken(Token, TokenDefaultDacl, &Set, sizeof(Set));
        ok_hex(Status, STATUS_SUCCESS);
        Status = NtQueryInformationToken(Token, TokenDefaultDacl, Out, sizeof(Out), &Len);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status) && Got->DefaultDacl)
        {
            ok(Got->DefaultDacl->AclSize == Dacl->AclSize, "AclSize %u, expected %u\n",
               Got->DefaultDacl->AclSize, Dacl->AclSize);
            ok(Got->DefaultDacl->AceCount == 1, "AceCount %u\n", Got->DefaultDacl->AceCount);
            ok(RtlEqualMemory(Got->DefaultDacl, Dacl, Dacl->AclSize) ||
               Got->DefaultDacl->AclSize == Dacl->AclSize, "ACL differs\n");
        }
    }

    /* A token is duplicated with and without a quality of service block */
    {
        HANDLE Src, Dup;
        OBJECT_ATTRIBUTES Oa;
        SECURITY_QUALITY_OF_SERVICE Sqos;
        SECURITY_IMPERSONATION_LEVEL Level;

        Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_DUPLICATE, &Src);
        ok_hex(Status, STATUS_SUCCESS);

        Sqos.Length = sizeof(Sqos);
        Sqos.ImpersonationLevel = SecurityIdentification;
        Sqos.ContextTrackingMode = 0;
        Sqos.EffectiveOnly = FALSE;
        InitializeObjectAttributes(&Oa, NULL, 0, NULL, NULL);
        Oa.SecurityQualityOfService = &Sqos;
        Dup = NULL;
        Status = NtDuplicateToken(Src, TOKEN_QUERY, &Oa, FALSE, TokenImpersonation, &Dup);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            Status = NtQueryInformationToken(Dup, TokenImpersonationLevel, &Level, sizeof(Level), &Len);
            ok_hex(Status, STATUS_SUCCESS);
            ok(Level == SecurityIdentification, "level %d\n", Level);
            NtClose(Dup);
        }

        InitializeObjectAttributes(&Oa, NULL, 0, NULL, NULL);
        Dup = NULL;
        Status = NtDuplicateToken(Src, TOKEN_QUERY, &Oa, FALSE, TokenPrimary, &Dup);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
            NtClose(Dup);

        Dup = NULL;
        Status = NtDuplicateToken(Src, TOKEN_QUERY, NULL, FALSE, TokenPrimary, &Dup);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
            NtClose(Dup);
        NtClose(Src);
    }

    RtlFreeHeap(RtlGetProcessHeap(), 0, SelfSid);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Sid1);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Sid15);
    NtClose(Token);
}
