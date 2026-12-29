/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lowbox (AppContainer) tokens: NtCreateLowBoxToken
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A lowbox token is a copy of an existing token that also carries an
 * AppContainer package SID, a set of capability SIDs, the AppContainer number
 * of the package in the token's session and kernel handles to the objects of
 * the handles its creator passed (Windows 8 and later; CreateAppContainerToken
 * and the Chromium sandbox pass the AppContainer named object directory, which
 * so keeps its name as long as the token exists: a named object loses its name
 * with its last handle, not with its last reference). The copy runs at low integrity at most and has
 * TOKEN_LOWBOX set. NtQueryInformationToken reports the AppContainer classes
 * from it (tokencls.c).
 *
 * Measured on Windows (a lowbox token made from an elevated administrator's
 * token): of the privileges only SeChangeNotifyPrivilege and
 * SeIncreaseWorkingSetPrivilege are left, as far as the source has them and
 * with the source's attributes; the groups are all kept with their
 * attributes. A capability must be S-1-15-3 and at least one more
 * sub-authority (any length up to the SID maximum); anything else (another
 * authority, a package SID, S-1-15-3 alone), the same capability twice and
 * the attributes 0xFFFFFFFF are STATUS_INVALID_PARAMETER; other attributes
 * are kept as passed. STATUS_ACCESS_DENIED: a caller whose process token or
 * impersonation token is a lowbox token (with its own token, a duplicate of
 * it or a token that is no lowbox token as the source), and a lowbox token
 * as the source for any caller; the pointers, the package SID and the source
 * handle are checked first, the capabilities after.
 *
 * The access checks apply the AppContainer pass to a lowbox token: it is
 * granted only what both its user and groups and its package SID,
 * capabilities and the application package groups are granted
 * (accesschk.c, SepAppContainerAllowedAccess).
 *
 * Not measured on Windows (the documented contract only): the statuses for
 * a SID that is not a package SID, a NULL capability or handle array with a
 * count, a NULL handle in the array, the handle and capability limits, and
 * the AppContainer numbers Windows hands out. Different from Windows, and the
 * stricter answer: once observed, Windows let a process in an AppContainer
 * make a lowbox token of a child package of its own package from its own
 * token; here a process in an AppContainer makes none.
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* DEFINES ********************************************************************/

/* At most this many handles are kept with a token (CreateAppContainerToken passes five, Chromium one) */
#define SEP_LOWBOX_MAX_HANDLES 64

/* The AppContainer number of a package in a session, shared by all its lowbox tokens */
typedef struct _SEP_LOWBOX_NUMBER
{
    LIST_ENTRY Link;
    ULONG References;
    ULONG SessionId;
    ULONG Number;
    PSID PackageSid;    /* follows the entry */
} SEP_LOWBOX_NUMBER, *PSEP_LOWBOX_NUMBER;

/* GLOBALS ********************************************************************/

static LIST_ENTRY SepLowboxNumbers = { &SepLowboxNumbers, &SepLowboxNumbers };
static EX_PUSH_LOCK SepLowboxNumberLock; /* zero: unlocked */

/* PRIVATE FUNCTIONS **********************************************************/

/* S-1-15-2 followed by seven sub-authorities (a package) or eleven (a child of one) */
static
BOOLEAN
SepIsPackageSid(
    _In_ PISID Sid)
{
    static const SID_IDENTIFIER_AUTHORITY AppPackageAuthority = { SECURITY_APP_PACKAGE_AUTHORITY };

    return RtlEqualMemory(&Sid->IdentifierAuthority, &AppPackageAuthority, sizeof(AppPackageAuthority)) &&
           (Sid->SubAuthorityCount == SECURITY_APP_PACKAGE_RID_COUNT ||
            Sid->SubAuthorityCount == SECURITY_CHILD_PACKAGE_RID_COUNT) &&
           Sid->SubAuthority[0] == SECURITY_APP_PACKAGE_BASE_RID;
}

/*
 * A capability SID: S-1-15-3 followed by at least one more sub-authority, of
 * any value and up to the SID maximum (measured: S-1-15-3-0, S-1-15-3-1-2-3,
 * fifteen sub-authorities; S-1-15-3 alone and S-1-15-1-1, S-1-15-4-1 refused).
 */
static
BOOLEAN
SepIsCapabilitySid(
    _In_ PISID Sid)
{
    static const SID_IDENTIFIER_AUTHORITY AppPackageAuthority = { SECURITY_APP_PACKAGE_AUTHORITY };

    return RtlEqualMemory(&Sid->IdentifierAuthority, &AppPackageAuthority, sizeof(AppPackageAuthority)) &&
           Sid->SubAuthorityCount >= SECURITY_BUILTIN_CAPABILITY_RID_COUNT &&
           Sid->SubAuthority[0] == SECURITY_CAPABILITY_BASE_RID;
}

/*
 * Every capability of the captured array is a capability SID, and none is
 * there twice (whatever its attributes). The attributes are kept as passed,
 * but a bit outside 0xE000007F is refused (measured).
 */
#define SEP_LOWBOX_CAPABILITY_ATTRIBUTES 0xE000007F

static
NTSTATUS
SepValidateCapabilities(
    _In_ ULONG CapabilityCount,
    _In_reads_(CapabilityCount) PSID_AND_ATTRIBUTES Capabilities)
{
    ULONG i, j;

    for (i = 0; i < CapabilityCount; i++)
    {
        if (!SepIsCapabilitySid(Capabilities[i].Sid) || (Capabilities[i].Attributes & ~SEP_LOWBOX_CAPABILITY_ATTRIBUTES))
            return STATUS_INVALID_PARAMETER;
        for (j = 0; j < i; j++)
        {
            if (RtlEqualSid(Capabilities[j].Sid, Capabilities[i].Sid))
                return STATUS_INVALID_PARAMETER;
        }
    }
    return STATUS_SUCCESS;
}

static
BOOLEAN
SepIsLowboxToken(
    _In_ PTOKEN Token)
{
    /* Both are set when the token is made, before anybody else can see it */
    return Token->Lowbox != NULL || (Token->TokenFlags & TOKEN_LOWBOX) != 0;
}

/*
 * Whether the calling thread runs with a lowbox token: its process's primary
 * token is one, or the thread impersonates one. Either is enough.
 */
static
BOOLEAN
SepCallerHasLowboxToken(VOID)
{
    SECURITY_SUBJECT_CONTEXT SubjectContext;
    BOOLEAN Lowbox;

    PAGED_CODE();

    SeCaptureSubjectContext(&SubjectContext);
    Lowbox = (SubjectContext.PrimaryToken && SepIsLowboxToken(SubjectContext.PrimaryToken)) ||
             (SubjectContext.ClientToken && SepIsLowboxToken(SubjectContext.ClientToken));
    SeReleaseSubjectContext(&SubjectContext);
    return Lowbox;
}

/*
 * Deletes every privilege of the new lowbox token except SeChangeNotifyPrivilege
 * and SeIncreaseWorkingSetPrivilege, which keep the attributes they had. Nothing
 * is added. The token lock is held exclusively.
 */
static
VOID
SepLowboxReducePrivileges(
    _Inout_ PTOKEN Token)
{
    ULONG i;

    /* From the end, so that a removal does not move what is still to be looked at */
    for (i = Token->PrivilegeCount; i > 0; i--)
    {
        if (Token->Privileges[i - 1].Luid.HighPart == 0 &&
            (Token->Privileges[i - 1].Luid.LowPart == SE_CHANGE_NOTIFY_PRIVILEGE ||
             Token->Privileges[i - 1].Luid.LowPart == SE_INC_WORKING_SET_PRIVILEGE))
        {
            continue;
        }
        SepRemovePrivilegeToken(Token, i - 1);
    }

    /* The summary flags follow what is left */
    Token->TokenFlags &= ~(TOKEN_HAS_TRAVERSE_PRIVILEGE | TOKEN_HAS_BACKUP_PRIVILEGE |
                           TOKEN_HAS_RESTORE_PRIVILEGE | TOKEN_HAS_IMPERSONATE_PRIVILEGE);
    SepUpdatePrivilegeFlagsToken(Token);
}

/*
 * The number entry of a package in a session, created with the lowest number
 * not in use in that session when there is none. Every call takes a reference.
 */
static
NTSTATUS
SepAcquireLowboxNumber(
    _In_ ULONG SessionId,
    _In_ PSID PackageSid,
    _Out_ PSEP_LOWBOX_NUMBER *Result)
{
    PSEP_LOWBOX_NUMBER Entry, New;
    PLIST_ENTRY Link;
    ULONG SidLength = RtlLengthSid(PackageSid);
    ULONG Number;
    BOOLEAN Taken;

    PAGED_CODE();

    *Result = NULL;
    New = ExAllocatePoolWithTag(PagedPool, sizeof(SEP_LOWBOX_NUMBER) + SidLength, TAG_SE_LOWBOX);
    if (New == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    New->PackageSid = (PSID)(New + 1);
    RtlCopyMemory(New->PackageSid, PackageSid, SidLength);
    New->SessionId = SessionId;
    New->References = 1;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&SepLowboxNumberLock);

    for (Link = SepLowboxNumbers.Flink; Link != &SepLowboxNumbers; Link = Link->Flink)
    {
        Entry = CONTAINING_RECORD(Link, SEP_LOWBOX_NUMBER, Link);
        if (Entry->SessionId == SessionId && RtlEqualSid(Entry->PackageSid, PackageSid))
        {
            Entry->References++;
            ExReleasePushLockExclusive(&SepLowboxNumberLock);
            KeLeaveCriticalRegion();
            ExFreePoolWithTag(New, TAG_SE_LOWBOX);
            *Result = Entry;
            return STATUS_SUCCESS;
        }
    }

    /* The list holds one entry per package in use: the search below ends within its length */
    for (Number = 1; ; Number++)
    {
        Taken = FALSE;
        for (Link = SepLowboxNumbers.Flink; Link != &SepLowboxNumbers; Link = Link->Flink)
        {
            Entry = CONTAINING_RECORD(Link, SEP_LOWBOX_NUMBER, Link);
            if (Entry->SessionId == SessionId && Entry->Number == Number)
            {
                Taken = TRUE;
                break;
            }
        }
        if (!Taken)
            break;
    }
    New->Number = Number;
    InsertTailList(&SepLowboxNumbers, &New->Link);

    ExReleasePushLockExclusive(&SepLowboxNumberLock);
    KeLeaveCriticalRegion();

    *Result = New;
    return STATUS_SUCCESS;
}

static
VOID
SepReleaseLowboxNumber(
    _In_ PSEP_LOWBOX_NUMBER Entry)
{
    BOOLEAN Last;

    PAGED_CODE();

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&SepLowboxNumberLock);
    Last = (--Entry->References == 0);
    if (Last)
        RemoveEntryList(&Entry->Link);
    ExReleasePushLockExclusive(&SepLowboxNumberLock);
    KeLeaveCriticalRegion();

    if (Last)
        ExFreePoolWithTag(Entry, TAG_SE_LOWBOX);
}

/**
 * @brief
 * Takes a reference to the lowbox data of a token, for a copy of the token.
 */
VOID
NTAPI
SepReferenceLowbox(
    _In_ PSEP_LOWBOX Lowbox)
{
    ASSERT(Lowbox->References > 0);
    InterlockedIncrement(&Lowbox->References);
}

/**
 * @brief
 * Drops a reference to the lowbox data of a token. The last one releases the
 * AppContainer number, closes the kept handles and frees the block.
 */
VOID
NTAPI
SepDereferenceLowbox(
    _In_ PSEP_LOWBOX Lowbox)
{
    ULONG i;

    PAGED_CODE();

    ASSERT(Lowbox->References > 0);
    if (InterlockedDecrement(&Lowbox->References) != 0)
        return;

    for (i = 0; i < Lowbox->HandleCount; i++)
        ObCloseHandle(Lowbox->Handles[i], KernelMode);
    if (Lowbox->NumberEntry)
        SepReleaseLowboxNumber(Lowbox->NumberEntry);
    ExFreePoolWithTag(Lowbox, TAG_SE_LOWBOX);
}

/*
 * Builds the lowbox data from captured values: the package SID and the
 * capabilities are copied into the block, the kernel handles are taken over
 * by it. Nothing here touches caller memory.
 */
static
NTSTATUS
SepCreateLowbox(
    _In_ PSID PackageSid,
    _In_ ULONG CapabilityCount,
    _In_reads_opt_(CapabilityCount) PSID_AND_ATTRIBUTES Capabilities,
    _In_ ULONG HandleCount,
    _In_reads_opt_(HandleCount) HANDLE *Handles,
    _In_ ULONG SessionId,
    _Out_ PSEP_LOWBOX *Result)
{
    PSEP_LOWBOX Lowbox;
    ULONG PackageLength, CapabilitiesLength = 0, Size, Left;
    PVOID SidArea, SidEnd;
    NTSTATUS Status;

    PAGED_CODE();

    *Result = NULL;
    PackageLength = RtlLengthSid(PackageSid);
    if (CapabilityCount > 0)
        /* RtlLengthSidAndAttributes counts the array itself as well as the SIDs */
        CapabilitiesLength = RtlLengthSidAndAttributes(CapabilityCount, Capabilities);

    /* The block: header, handles, capability array and SIDs, package SID (pointer-aligned pieces) */
    Size = ALIGN_UP_BY(sizeof(SEP_LOWBOX), sizeof(PVOID)) +
           ALIGN_UP_BY(HandleCount * sizeof(HANDLE), sizeof(PVOID)) +
           ALIGN_UP_BY(CapabilitiesLength, sizeof(PVOID)) +
           PackageLength;
    Lowbox = ExAllocatePoolWithTag(PagedPool, Size, TAG_SE_LOWBOX);
    if (Lowbox == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Lowbox, Size);
    Lowbox->References = 1;

    Lowbox->Handles = (HANDLE *)((PUCHAR)Lowbox + ALIGN_UP_BY(sizeof(SEP_LOWBOX), sizeof(PVOID)));
    Lowbox->Capabilities = (PSID_AND_ATTRIBUTES)((PUCHAR)Lowbox->Handles +
                                                 ALIGN_UP_BY(HandleCount * sizeof(HANDLE), sizeof(PVOID)));
    Lowbox->PackageSid = (PSID)((PUCHAR)Lowbox->Capabilities + ALIGN_UP_BY(CapabilitiesLength, sizeof(PVOID)));
    RtlCopySid(PackageLength, Lowbox->PackageSid, PackageSid);

    if (CapabilityCount > 0)
    {
        SidArea = &Lowbox->Capabilities[CapabilityCount];
        Status = RtlCopySidAndAttributesArray(CapabilityCount,
                                              Capabilities,
                                              CapabilitiesLength - CapabilityCount * sizeof(SID_AND_ATTRIBUTES),
                                              Lowbox->Capabilities,
                                              SidArea,
                                              &SidEnd,
                                              &Left);
        if (!NT_SUCCESS(Status))
        {
            ExFreePoolWithTag(Lowbox, TAG_SE_LOWBOX);
            return Status;
        }
        Lowbox->CapabilityCount = CapabilityCount;
    }
    else
    {
        Lowbox->Capabilities = NULL;
    }

    Status = SepAcquireLowboxNumber(SessionId, Lowbox->PackageSid, &Lowbox->NumberEntry);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Lowbox, TAG_SE_LOWBOX);
        return Status;
    }
    Lowbox->Number = Lowbox->NumberEntry->Number;

    /* From here on the block owns the kernel handles */
    if (HandleCount > 0)
        RtlCopyMemory(Lowbox->Handles, Handles, HandleCount * sizeof(HANDLE));
    Lowbox->HandleCount = HandleCount;

    *Result = Lowbox;
    return STATUS_SUCCESS;
}

/*
 * The default DACL of a lowbox token gets an entry for its package SID with GENERIC_ALL, after the entries it had
 * (Windows Server 2022, measured: a lowbox token made from an administrator's token has the administrators,
 * the system, its logon SID and, last, its package SID). What the process of such a token creates, and its own
 * token, then name the package: the AppContainer pass of the access check grants the process its own token
 * (OpenProcessToken) and the objects it makes. The token lock is held.
 */
static
NTSTATUS
SepLowboxGrantPackageDefaultDacl(
    _In_ PTOKEN Token,
    _In_ PSID PackageSid)
{
    PACL Old = Token->DefaultDacl, New;
    PACE FreeAce = NULL;
    ULONG NewSize, NewDynamicLength, AcesLength = 0;
    NTSTATUS Status;

    NewSize = ALIGN_UP_BY((Old ? Old->AclSize : sizeof(ACL)) + sizeof(ACCESS_ALLOWED_ACE) - sizeof(ULONG) +
                          RtlLengthSid(PackageSid), sizeof(ULONG));
    NewDynamicLength = NewSize + RtlLengthSid(Token->PrimaryGroup);
    if (NewDynamicLength > Token->DynamicCharged)
        return STATUS_ALLOTTED_SPACE_EXCEEDED;

    /* Zeroed: the free room of the old DACL is copied and reported with the entries */
    New = ExAllocatePoolZero(PagedPool, NewSize, TAG_SE_LOWBOX);
    if (New == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = RtlCreateAcl(New, NewSize, ACL_REVISION);
    if (NT_SUCCESS(Status) && Old != NULL && Old->AceCount > 0)
    {
        if (!RtlFirstFreeAce(Old, &FreeAce) || FreeAce == NULL)
        {
            Status = STATUS_INVALID_ACL;
        }
        else
        {
            AcesLength = (ULONG)((PUCHAR)FreeAce - (PUCHAR)(Old + 1));
            Status = RtlAddAce(New, ACL_REVISION, MAXULONG, (PACE)(Old + 1), AcesLength);
        }
    }
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(New, ACL_REVISION, GENERIC_ALL, PackageSid);
    if (NT_SUCCESS(Status))
        Status = SepRebuildDynamicPartOfToken(Token, NewDynamicLength);
    if (NT_SUCCESS(Status))
    {
        /* As NtSetInformationToken(TokenDefaultDacl) does it: the old DACL's room is free again, the new one's taken */
        if (Token->DefaultDacl)
            Token->DynamicAvailable += Token->DefaultDacl->AclSize;
        if ((PULONG)(Token->PrimaryGroup) != Token->DynamicPart)
        {
            RtlMoveMemory(Token->DynamicPart, Token->PrimaryGroup, RtlLengthSid(Token->PrimaryGroup));
            Token->PrimaryGroup = (PSID)(Token->DynamicPart);
        }
        Token->DynamicAvailable -= New->AclSize;
        Token->DefaultDacl = (PACL)((ULONG_PTR)Token->DynamicPart + RtlLengthSid(Token->PrimaryGroup));
        RtlCopyMemory(Token->DefaultDacl, New, New->AclSize);
    }
    ExFreePoolWithTag(New, TAG_SE_LOWBOX);
    return Status;
}

/*
 * The descriptor of the token object of a lowbox token. Windows Server 2022 (measured, a process of an AppContainer and a
 * token made by NtCreateLowBoxToken): every entry of the default DACL of the token with all token rights (the user, the
 * system and the package SID), the administrators with TOKEN_QUERY, and a mandatory label of the token's level with
 * no write up. The process of the token opens its own token (to query it, as Chromium and the runtime do) through
 * the package SID's entry; the AppContainer pass grants nothing without one. Called for the object just inserted.
 */
NTSTATUS
NTAPI
SepLowboxAssignTokenSecurity(
    _In_ PTOKEN Token)
{
    typedef struct _LOWBOX_LABEL_SACL
    {
        ACL Acl;
        struct
        {
            ACE_HEADER Header;
            ACCESS_MASK Mask;
            SID Sid;
        } Label;
    } LOWBOX_LABEL_SACL;
    LOWBOX_LABEL_SACL Sacl;
    SECURITY_DESCRIPTOR Sd;
    PACL Old, Dacl;
    ULONG Size, i;
    ULONG LabelRid;
    NTSTATUS Status;

    SepAcquireTokenLockShared(Token);
    Old = Token->DefaultDacl;
    LabelRid = Token->IntegrityLevel;
    Size = sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) - sizeof(ULONG) + RtlLengthSid(SeAliasAdminsSid);
    if (Old != NULL)
        Size += Old->AclSize;
    /* Zeroed: entries left out below leave free room, which is stored in the descriptor */
    Dacl = ExAllocatePoolZero(PagedPool, Size, TAG_SE_LOWBOX);
    if (Dacl == NULL)
    {
        SepReleaseTokenLock(Token);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = RtlCreateAcl(Dacl, Size, ACL_REVISION);
    for (i = 0; NT_SUCCESS(Status) && Old != NULL && i < Old->AceCount; i++)
    {
        PACCESS_ALLOWED_ACE Ace;
        ACCESS_MASK Mask;

        if (!NT_SUCCESS(RtlGetAce(Old, i, (PVOID *)&Ace)) || Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE ||
            (Ace->Header.AceFlags & INHERIT_ONLY_ACE))
            continue;
        Mask = Ace->Mask;
        RtlMapGenericMask(&Mask, &SeTokenObjectType->TypeInfo.GenericMapping);
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, Mask, (PSID)&Ace->SidStart);
    }
    SepReleaseTokenLock(Token);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, TOKEN_QUERY, SeAliasAdminsSid);

    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&Sacl, sizeof(Sacl));
        Sacl.Acl.AclRevision = ACL_REVISION;
        Sacl.Acl.AclSize = sizeof(Sacl);
        Sacl.Acl.AceCount = 1;
        Sacl.Label.Header.AceType = SYSTEM_MANDATORY_LABEL_ACE_TYPE;
        Sacl.Label.Header.AceSize = sizeof(Sacl.Label);
        Sacl.Label.Mask = SYSTEM_MANDATORY_LABEL_NO_WRITE_UP;
        Sacl.Label.Sid.Revision = SID_REVISION;
        Sacl.Label.Sid.SubAuthorityCount = 1;
        Sacl.Label.Sid.IdentifierAuthority = (SID_IDENTIFIER_AUTHORITY){SECURITY_MANDATORY_LABEL_AUTHORITY};
        Sacl.Label.Sid.SubAuthority[0] = LabelRid;

        Status = RtlCreateSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION);
        if (NT_SUCCESS(Status))
            Status = RtlSetDaclSecurityDescriptor(&Sd, TRUE, Dacl, FALSE);
        if (NT_SUCCESS(Status))
            Status = RtlSetSaclSecurityDescriptor(&Sd, TRUE, &Sacl.Acl, FALSE);
        if (NT_SUCCESS(Status))
            Status = ObSetSecurityObjectByPointer(Token, DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION, &Sd);
    }
    ExFreePoolWithTag(Dacl, TAG_SE_LOWBOX);
    return Status;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/**
 * @brief
 * Creates a lowbox (AppContainer) token from an existing token.
 *
 * @param[out] TokenHandle
 * Receives a handle to the new token.
 *
 * @param[in] ExistingTokenHandle
 * The token to copy, opened with TOKEN_DUPLICATE; not a lowbox token. The copy
 * keeps its type, impersonation level, user, groups and restricting SIDs, and
 * of its privileges SeChangeNotifyPrivilege and SeIncreaseWorkingSetPrivilege.
 *
 * @param[in] DesiredAccess
 * The access of the new handle; 0 gives the access of ExistingTokenHandle.
 *
 * @param[in] ObjectAttributes
 * Optional attributes of the new token object.
 *
 * @param[in] PackageSid
 * The AppContainer SID: S-1-15-2 and seven more sub-authorities, or eleven for a child AppContainer.
 *
 * @param[in] CapabilityCount, Capabilities
 * The capability SIDs of the token (no more than a token can have groups), each
 * once: S-1-15-3 and at least one more sub-authority, attribute bits within 0xE000007F.
 *
 * @param[in] HandleCount, Handles
 * Handles whose objects the token keeps open (a kernel handle each) while it exists (at most SEP_LOWBOX_MAX_HANDLES).
 *
 * @return
 * STATUS_SUCCESS, STATUS_ACCESS_DENIED when the caller's process token or the
 * token its thread impersonates is a lowbox token or when the existing token is
 * one, STATUS_INVALID_PARAMETER for a SID that is no package SID, a capability
 * that is no capability SID, is there twice or has an attribute bit outside 0xE000007F, or too many handles,
 * STATUS_BAD_IMPERSONATION_LEVEL for an impersonation token below SecurityImpersonation,
 * STATUS_INVALID_SID for a malformed SID, STATUS_ACCESS_VIOLATION for bad caller memory, or the status
 * of referencing a handle or creating the token.
 */
NTSTATUS
NTAPI
NtCreateLowBoxToken(
    _Out_ PHANDLE TokenHandle,
    _In_ HANDLE ExistingTokenHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_ PSID PackageSid,
    _In_ ULONG CapabilityCount,
    _In_reads_opt_(CapabilityCount) PSID_AND_ATTRIBUTES Capabilities,
    _In_ ULONG HandleCount,
    _In_reads_opt_(HandleCount) HANDLE *Handles)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    ULONG PackageBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    PISID Package = (PISID)PackageBuffer;
    HANDLE CapturedHandles[SEP_LOWBOX_MAX_HANDLES];
    HANDLE KernelHandles[SEP_LOWBOX_MAX_HANDLES];
    PSID_AND_ATTRIBUTES CapturedCapabilities = NULL;
    ULONG CapturedLength, KernelHandleCount = 0, i;
    PVOID Object;
    UCHAR SubAuthorityCount;
    OBJECT_HANDLE_INFORMATION HandleInformation;
    PTOKEN Token = NULL, NewToken = NULL, InsertedToken;
    PSEP_LOWBOX Lowbox = NULL;
    HANDLE NewHandle;
    NTSTATUS Status;

    PAGED_CODE();

    if (PackageSid == NULL || HandleCount > SEP_LOWBOX_MAX_HANDLES)
        return STATUS_INVALID_PARAMETER;

    /* Probe the output and copy the package SID and the handle array once */
    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
        {
            ProbeForWriteHandle(TokenHandle);
            ProbeForRead(PackageSid, FIELD_OFFSET(SID, SubAuthority), sizeof(UCHAR));
        }
        SubAuthorityCount = ((PISID)PackageSid)->SubAuthorityCount;
        if (SubAuthorityCount > SID_MAX_SUB_AUTHORITIES)
            _SEH2_YIELD(return STATUS_INVALID_SID);
        if (PreviousMode != KernelMode)
            ProbeForRead(PackageSid, RtlLengthRequiredSid(SubAuthorityCount), sizeof(UCHAR));
        RtlCopyMemory(Package, PackageSid, RtlLengthRequiredSid(SubAuthorityCount));

        if (HandleCount > 0)
        {
            if (PreviousMode != KernelMode)
                ProbeForRead(Handles, HandleCount * sizeof(HANDLE), sizeof(ULONG));
            RtlCopyMemory(CapturedHandles, Handles, HandleCount * sizeof(HANDLE));
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /* Only the copy counts from here on; the caller may have changed the count between the reads */
    if (Package->SubAuthorityCount != SubAuthorityCount || !RtlValidSid(Package))
        return STATUS_INVALID_SID;
    if (!SepIsPackageSid(Package))
        return STATUS_INVALID_PARAMETER;

    /* The capabilities: probed, bounded (SE_MAXIMUM_GROUP_LIMIT) and validated by the capture */
    if (CapabilityCount > 0)
    {
        Status = SeCaptureSidAndAttributesArray(Capabilities,
                                                CapabilityCount,
                                                PreviousMode,
                                                NULL,
                                                0,
                                                PagedPool,
                                                TRUE,
                                                &CapturedCapabilities,
                                                &CapturedLength);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("NtCreateLowBoxToken(): capturing the capabilities failed (Status 0x%lx)\n", Status);
            return Status;
        }
    }

    Status = ObReferenceObjectByHandle(ExistingTokenHandle,
                                       TOKEN_DUPLICATE,
                                       SeTokenObjectType,
                                       PreviousMode,
                                       (PVOID *)&Token,
                                       &HandleInformation);
    if (!NT_SUCCESS(Status))
    {
        Token = NULL;
        goto Quit;
    }

    /*
     * A caller in an AppContainer does not make another one, nor changes its own capabilities;
     * nor is a lowbox token the source of another one, whoever holds a handle to it. Measured:
     * the pointers, the package SID and the source handle are checked before this refusal, the
     * capabilities after it.
     */
    if (SepCallerHasLowboxToken() || SepIsLowboxToken(Token))
    {
        Status = STATUS_ACCESS_DENIED;
        goto Quit;
    }

    /* An impersonation token below SecurityImpersonation is no source (measured) */
    if (Token->TokenType == TokenImpersonation && Token->ImpersonationLevel < SecurityImpersonation)
    {
        Status = STATUS_BAD_IMPERSONATION_LEVEL;
        goto Quit;
    }

    /* Checked on the captured copy, which is what the token gets */
    Status = SepValidateCapabilities(CapabilityCount, CapturedCapabilities);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* A kernel handle (no access) to the object of each handle of the captured copy */
    for (i = 0; i < HandleCount; i++)
    {
        Status = ObReferenceObjectByHandle(CapturedHandles[i],
                                           0,
                                           NULL,
                                           PreviousMode,
                                           &Object,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("NtCreateLowBoxToken(): handle %lu is not valid (Status 0x%lx)\n", i, Status);
            goto Quit;
        }
        Status = ObOpenObjectByPointer(Object,
                                       OBJ_KERNEL_HANDLE,
                                       NULL,
                                       0,
                                       NULL,
                                       KernelMode,
                                       &KernelHandles[i]);
        ObDereferenceObject(Object);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("NtCreateLowBoxToken(): handle %lu could not be kept (Status 0x%lx)\n", i, Status);
            goto Quit;
        }
        KernelHandleCount++;
    }

    /* The copy is always a primary token (measured) */
    Status = SepDuplicateToken(Token,
                               ObjectAttributes,
                               FALSE,
                               TokenPrimary,
                               SecurityAnonymous,
                               PreviousMode,
                               &NewToken);
    if (!NT_SUCCESS(Status))
    {
        NewToken = NULL;
        goto Quit;
    }

    /* Nobody else sees the new token yet; it takes over the kernel handles */
    Status = SepCreateLowbox(Package,
                             CapabilityCount,
                             CapturedCapabilities,
                             KernelHandleCount,
                             KernelHandles,
                             NewToken->SessionId,
                             &Lowbox);
    if (!NT_SUCCESS(Status))
        goto Quit;
    KernelHandleCount = 0;

    SepAcquireTokenLockExclusive(NewToken);

    /* The source is no lowbox token (checked above), so neither is its copy; should it be one, it drops the old data */
    ASSERT(NewToken->Lowbox == NULL);
    if (NewToken->Lowbox)
        SepDereferenceLowbox(NewToken->Lowbox);
    NewToken->Lowbox = Lowbox;
    Lowbox = NULL;
    NewToken->TokenFlags |= TOKEN_LOWBOX;

    /* Of the privileges only SeChangeNotifyPrivilege and SeIncreaseWorkingSetPrivilege stay */
    SepLowboxReducePrivileges(NewToken);

    /* A lowbox token runs at low integrity at most; an integrity group follows the level */
    if (NewToken->IntegrityLevel > SECURITY_MANDATORY_LOW_RID)
    {
        NewToken->IntegrityLevel = SECURITY_MANDATORY_LOW_RID;
        for (i = 1; i < NewToken->UserAndGroupCount; i++)
        {
            if ((NewToken->UserAndGroups[i].Attributes & SE_GROUP_INTEGRITY) &&
                SepIsMandatoryLabelSid(NewToken->UserAndGroups[i].Sid, NULL))
            {
                *RtlSubAuthoritySid(NewToken->UserAndGroups[i].Sid, 0) = SECURITY_MANDATORY_LOW_RID;
            }
        }
    }
    /* The default DACL names the package, as on Windows */
    Status = SepLowboxGrantPackageDefaultDacl(NewToken, Package);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtCreateLowBoxToken(): adding the package to the default DACL failed (Status 0x%lx)\n", Status);
        SepReleaseTokenLock(NewToken);
        goto Quit;
    }

    ExAllocateLocallyUniqueId(&NewToken->ModifiedId);

    SepReleaseTokenLock(NewToken);

    /* ObInsertObject dereferences the token when it fails; the extra reference keeps it for its descriptor */
    InsertedToken = NewToken;
    ObReferenceObject(InsertedToken);
    Status = ObInsertObject(NewToken,
                            NULL,
                            DesiredAccess ? DesiredAccess : HandleInformation.GrantedAccess,
                            0,
                            NULL,
                            &NewHandle);
    NewToken = NULL;
    if (NT_SUCCESS(Status))
    {
        /* The descriptor of the token names its package, as on Windows; the caller's handle stays as granted */
        SepLowboxAssignTokenSecurity(InsertedToken);
    }
    ObDereferenceObject(InsertedToken);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtCreateLowBoxToken(): inserting the token failed (Status 0x%lx)\n", Status);
        goto Quit;
    }

    _SEH2_TRY
    {
        *TokenHandle = NewHandle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* As NtDuplicateToken: the handle stays with the process */
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

Quit:
    if (NewToken)
        ObDereferenceObject(NewToken);
    for (i = 0; i < KernelHandleCount; i++)
        ObCloseHandle(KernelHandles[i], KernelMode);
    if (Token)
        ObDereferenceObject(Token);
    if (CapturedCapabilities)
        SeReleaseSidAndAttributesArray(CapturedCapabilities, PreviousMode, TRUE);

    return Status;
}

/* EOF */
