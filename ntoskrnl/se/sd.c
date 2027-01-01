/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Security descriptors (SDs) implementation support
 * COPYRIGHT:   Copyright David Welch <welch@cwcom.net>
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

PSECURITY_DESCRIPTOR SePublicDefaultSd = NULL;
PSECURITY_DESCRIPTOR SePublicDefaultUnrestrictedSd = NULL;
PSECURITY_DESCRIPTOR SePublicOpenSd = NULL;
PSECURITY_DESCRIPTOR SePublicOpenUnrestrictedSd = NULL;
PSECURITY_DESCRIPTOR SeSystemDefaultSd = NULL;
PSECURITY_DESCRIPTOR SeUnrestrictedSd = NULL;
PSECURITY_DESCRIPTOR SeSystemAnonymousLogonSd = NULL;

/* PRIVATE FUNCTIONS **********************************************************/

/**
 * @brief
 * Initializes the known security descriptors in the system.
 *
 * @return
 * Returns TRUE if all the security descriptors have been initialized,
 * FALSE otherwise.
 */
CODE_SEG("INIT")
BOOLEAN
NTAPI
SepInitSDs(VOID)
{
    /* Create PublicDefaultSd */
    SePublicDefaultSd = ExAllocatePoolWithTag(PagedPool,
                                              sizeof(SECURITY_DESCRIPTOR), TAG_SD);
    if (SePublicDefaultSd == NULL)
        return FALSE;

    RtlCreateSecurityDescriptor(SePublicDefaultSd,
                                SECURITY_DESCRIPTOR_REVISION);
    RtlSetDaclSecurityDescriptor(SePublicDefaultSd,
                                 TRUE,
                                 SePublicDefaultDacl,
                                 FALSE);

    /* Create PublicDefaultUnrestrictedSd */
    SePublicDefaultUnrestrictedSd = ExAllocatePoolWithTag(PagedPool,
                                                          sizeof(SECURITY_DESCRIPTOR), TAG_SD);
    if (SePublicDefaultUnrestrictedSd == NULL)
        return FALSE;

    RtlCreateSecurityDescriptor(SePublicDefaultUnrestrictedSd,
                                SECURITY_DESCRIPTOR_REVISION);
    RtlSetDaclSecurityDescriptor(SePublicDefaultUnrestrictedSd,
                                 TRUE,
                                 SePublicDefaultUnrestrictedDacl,
                                 FALSE);

    /* Create PublicOpenSd */
    SePublicOpenSd = ExAllocatePoolWithTag(PagedPool,
                                           sizeof(SECURITY_DESCRIPTOR), TAG_SD);
    if (SePublicOpenSd == NULL)
        return FALSE;

    RtlCreateSecurityDescriptor(SePublicOpenSd,
                                SECURITY_DESCRIPTOR_REVISION);
    RtlSetDaclSecurityDescriptor(SePublicOpenSd,
                                 TRUE,
                                 SePublicOpenDacl,
                                 FALSE);

    /* Create PublicOpenUnrestrictedSd */
    SePublicOpenUnrestrictedSd = ExAllocatePoolWithTag(PagedPool,
                                                       sizeof(SECURITY_DESCRIPTOR), TAG_SD);
    if (SePublicOpenUnrestrictedSd == NULL)
        return FALSE;

    RtlCreateSecurityDescriptor(SePublicOpenUnrestrictedSd,
                                SECURITY_DESCRIPTOR_REVISION);
    RtlSetDaclSecurityDescriptor(SePublicOpenUnrestrictedSd,
                                 TRUE,
                                 SePublicOpenUnrestrictedDacl,
                                 FALSE);

    /* Create SystemDefaultSd */
    SeSystemDefaultSd = ExAllocatePoolWithTag(PagedPool,
                                              sizeof(SECURITY_DESCRIPTOR), TAG_SD);
    if (SeSystemDefaultSd == NULL)
        return FALSE;

    RtlCreateSecurityDescriptor(SeSystemDefaultSd,
                                SECURITY_DESCRIPTOR_REVISION);
    RtlSetDaclSecurityDescriptor(SeSystemDefaultSd,
                                 TRUE,
                                 SeSystemDefaultDacl,
                                 FALSE);

    /* Create UnrestrictedSd */
    SeUnrestrictedSd = ExAllocatePoolWithTag(PagedPool,
                                             sizeof(SECURITY_DESCRIPTOR), TAG_SD);
    if (SeUnrestrictedSd == NULL)
        return FALSE;

    RtlCreateSecurityDescriptor(SeUnrestrictedSd,
                                SECURITY_DESCRIPTOR_REVISION);
    RtlSetDaclSecurityDescriptor(SeUnrestrictedSd,
                                 TRUE,
                                 SeUnrestrictedDacl,
                                 FALSE);

    /* Create SystemAnonymousLogonSd */
    SeSystemAnonymousLogonSd = ExAllocatePoolWithTag(PagedPool,
                                                     sizeof(SECURITY_DESCRIPTOR), TAG_SD);
    if (SeSystemAnonymousLogonSd == NULL)
        return FALSE;

    RtlCreateSecurityDescriptor(SeSystemAnonymousLogonSd,
                                SECURITY_DESCRIPTOR_REVISION);
    RtlSetDaclSecurityDescriptor(SeSystemAnonymousLogonSd,
                                 TRUE,
                                 SeSystemAnonymousLogonDacl,
                                 FALSE);

    return TRUE;
}

/**
 * @brief
 * Sets a "World" security descriptor.
 *
 * @param[in] SecurityInformation
 * Security information details, alongside with the security
 * descriptor to set the World SD.
 *
 * @param[in] SecurityDescriptor
 * A security descriptor buffer.
 *
 * @param[in] BufferLength
 * Length size of the buffer.
 *
 * @return
 * Returns STATUS_SUCCESS if the World security descriptor has been
 * set. STATUS_ACCESS_DENIED is returned if the caller hasn't
 * provided security information details thus the SD cannot
 * be set.
 */
NTSTATUS
NTAPI
SeSetWorldSecurityDescriptor(
    _In_ SECURITY_INFORMATION SecurityInformation,
    _In_ PISECURITY_DESCRIPTOR SecurityDescriptor,
    _In_ PULONG BufferLength)
{
    ULONG Current;
    ULONG SidSize;
    ULONG SdSize;
    NTSTATUS Status;
    ULONG AclSize;
    /* The descriptor is built here: the caller's buffer can be user memory, it is only written, once and at the end */
    ULONG Buffer[(sizeof(SECURITY_DESCRIPTOR_RELATIVE) + 4 * sizeof(SID) +
                  2 * (sizeof(ACL) + sizeof(ACE))) / sizeof(ULONG)];
    PISECURITY_DESCRIPTOR_RELATIVE SdRel = (PISECURITY_DESCRIPTOR_RELATIVE)Buffer;

    DPRINT("SeSetWorldSecurityDescriptor() called\n");

    if (SecurityInformation == 0)
    {
        return STATUS_ACCESS_DENIED;
    }

    /* calculate the minimum size of the buffer */
    SidSize = RtlLengthSid(SeWorldSid);
    ASSERT(SidSize == sizeof(SID));
    AclSize = sizeof(ACL) + sizeof(ACE) + SidSize;
    SdSize = sizeof(SECURITY_DESCRIPTOR_RELATIVE);
    if (SecurityInformation & OWNER_SECURITY_INFORMATION)
        SdSize += SidSize;
    if (SecurityInformation & GROUP_SECURITY_INFORMATION)
        SdSize += SidSize;
    if (SecurityInformation & DACL_SECURITY_INFORMATION)
    {
        SdSize += AclSize;
    }
    if (SecurityInformation & SACL_SECURITY_INFORMATION)
    {
        SdSize += AclSize;
    }

    if (*BufferLength < SdSize)
    {
        *BufferLength = SdSize;
        return STATUS_BUFFER_TOO_SMALL;
    }

    *BufferLength = SdSize;

    ASSERT(SdSize <= sizeof(Buffer));
    RtlZeroMemory(Buffer, sizeof(Buffer));

    Status = RtlCreateSecurityDescriptorRelative(SdRel,
                                                 SECURITY_DESCRIPTOR_REVISION);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Current = sizeof(SECURITY_DESCRIPTOR_RELATIVE);

    if (SecurityInformation & OWNER_SECURITY_INFORMATION)
    {
        RtlCopyMemory((PUCHAR)SdRel + Current, SeWorldSid, SidSize);
        SdRel->Owner = Current;
        Current += SidSize;
    }

    if (SecurityInformation & GROUP_SECURITY_INFORMATION)
    {
        RtlCopyMemory((PUCHAR)SdRel + Current, SeWorldSid, SidSize);
        SdRel->Group = Current;
        Current += SidSize;
    }

    if (SecurityInformation & DACL_SECURITY_INFORMATION)
    {
        PACL Dacl = (PACL)((PUCHAR)SdRel + Current);

        Status = RtlCreateAcl(Dacl,
                              AclSize,
                              ACL_REVISION);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = RtlAddAccessAllowedAce(Dacl,
                                        ACL_REVISION,
                                        GENERIC_ALL,
                                        SeWorldSid);
        if (!NT_SUCCESS(Status))
            return Status;

        SdRel->Control |= SE_DACL_PRESENT;
        SdRel->Dacl = Current;
        Current += AclSize;
    }

    if (SecurityInformation & SACL_SECURITY_INFORMATION)
    {
        PACL Sacl = (PACL)((PUCHAR)SdRel + Current);

        Status = RtlCreateAcl(Sacl,
                              AclSize,
                              ACL_REVISION);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = RtlAddAuditAccessAce(Sacl,
                                      ACL_REVISION,
                                      ACCESS_SYSTEM_SECURITY | STANDARD_RIGHTS_ALL,
                                      SeWorldSid,
                                      TRUE,
                                      TRUE);
        if (!NT_SUCCESS(Status))
            return Status;

        SdRel->Control |= SE_SACL_PRESENT;
        SdRel->Sacl = Current;
        Current += AclSize;
    }

    ASSERT(Current == SdSize);
    RtlCopyMemory(SecurityDescriptor, Buffer, SdSize);

    return STATUS_SUCCESS;
}

/*
 * Whether every ACE of a valid ACL keeps the next one ULONG aligned, as ACL
 * propagation and descriptor layout assume. RtlValidAcl checks this only for
 * the ACE types it knows; Windows 10 rejects such ACLs at capture as well.
 */
static
BOOLEAN
SepAclHasAlignedAces(
    _In_ PACL Acl)
{
    PACE_HEADER Ace = (PACE_HEADER)(Acl + 1);
    ULONG Index;

    for (Index = 0; Index < Acl->AceCount; ++Index)
    {
        if (Ace->AceSize % sizeof(ULONG))
            return FALSE;
        Ace = (PACE_HEADER)((PUCHAR)Ace + Ace->AceSize);
    }
    return TRUE;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/**
 * @brief
 * Determines the size of a SID.
 *
 * @param[in] Sid
 * A security identifier where its size is to be determined.
 *
 * @param[in,out] OutSAC
 * The returned sub authority count of the security
 * identifier.
 *
 * @param[in] ProcessorMode
 * Processor level access mode.
 *
 * @return
 * Returns the size length of a security identifier (SID).
 */
static
ULONG
DetermineSIDSize(
    _In_ PISID Sid,
    _Inout_ PULONG OutSAC,
    _In_ KPROCESSOR_MODE ProcessorMode)
{
    ULONG Size;

    if (!Sid)
    {
        *OutSAC = 0;
        return 0;
    }

    if (ProcessorMode != KernelMode)
    {
        /* Securely access the buffers! */
        *OutSAC = ProbeForReadUchar(&Sid->SubAuthorityCount);
        Size = RtlLengthRequiredSid(*OutSAC);
        ProbeForRead(Sid, Size, sizeof(ULONG));
    }
    else
    {
        *OutSAC = Sid->SubAuthorityCount;
        Size = RtlLengthRequiredSid(*OutSAC);
    }

    return Size;
}

/**
 * @brief
 * Determines the size of an ACL.
 *
 * @param[in] Acl
 * An access control list where its size is to be
 * determined.
 *
 * @param[in] ProcessorMode
 * Processor level access mode.
 *
 * @return
 * Returns the size length of a an access control
 * list (ACL).
 */
static
ULONG
DetermineACLSize(
    _In_ PACL Acl,
    _In_ KPROCESSOR_MODE ProcessorMode)
{
    ULONG Size;

    if (!Acl) return 0;

    if (ProcessorMode == KernelMode) return Acl->AclSize;

    /* Probe the buffers! */
    Size = ProbeForReadUshort(&Acl->AclSize);
    ProbeForRead(Acl, Size, sizeof(ULONG));

    return Size;
}

/* Protection and inheritance state of an ACL, which goes with it when it is kept or replaced */
#define SEP_DACL_INHERIT_BITS (SE_DACL_PROTECTED | SE_DACL_AUTO_INHERITED)
#define SEP_SACL_INHERIT_BITS (SE_SACL_PROTECTED | SE_SACL_AUTO_INHERITED)

/*
 * Mandatory labels live in the SACL as SYSTEM_MANDATORY_LABEL_ACE entries.
 * As on NT 6, LABEL_SECURITY_INFORMATION shows and changes those entries
 * only, and SACL_SECURITY_INFORMATION the other (audit) entries only; both
 * together the whole SACL.
 */

/*
 * Which ACEs of a SACL a part of the descriptor is made of (Select, SECURITY_INFORMATION
 * bits): LABEL_SECURITY_INFORMATION the mandatory label ACEs, SACL_SECURITY_INFORMATION
 * every other ACE, and ATTRIBUTE_, SCOPE_ and PROCESS_TRUST_LABEL_SECURITY_INFORMATION the
 * ACEs of their own type (a query for one of them on Windows 10 returns the SACL part, as
 * one for the label does: oracle, registry keys).
 */
static
BOOLEAN
SepAceSelected(
    _In_ UCHAR AceType,
    _In_ SECURITY_INFORMATION Select)
{
    if (AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE)
        return (Select & LABEL_SECURITY_INFORMATION) != 0;
    if (Select & SACL_SECURITY_INFORMATION)
        return TRUE;
    switch (AceType)
    {
        case SYSTEM_RESOURCE_ATTRIBUTE_ACE_TYPE:
            return (Select & ATTRIBUTE_SECURITY_INFORMATION) != 0;
        case SYSTEM_SCOPED_POLICY_ID_ACE_TYPE:
            return (Select & SCOPE_SECURITY_INFORMATION) != 0;
        case SYSTEM_PROCESS_TRUST_LABEL_ACE_TYPE:
            return (Select & PROCESS_TRUST_LABEL_SECURITY_INFORMATION) != 0;
        default:
            return FALSE;
    }
}

/* The label ACEs (TRUE) or the other ACEs (FALSE), as a selection */
#define SEP_SELECT_LABELS(Labels) ((Labels) ? LABEL_SECURITY_INFORMATION : SACL_SECURITY_INFORMATION)

/* Bytes and number of the selected ACEs of a stored ACL */
static
ULONG
SepAceBytes(
    _In_ PACL Acl,
    _In_ SECURITY_INFORMATION Select,
    _Out_ PULONG Count)
{
    PUCHAR End = (PUCHAR)Acl + Acl->AclSize;
    PACE_HEADER Ace = (PACE_HEADER)(Acl + 1);
    ULONG Bytes = 0, i;

    *Count = 0;
    for (i = 0; i < Acl->AceCount; i++)
    {
        if ((PUCHAR)(Ace + 1) > End || Ace->AceSize < sizeof(ACE_HEADER) || (PUCHAR)Ace + Ace->AceSize > End)
            break;
        if (SepAceSelected(Ace->AceType, Select))
        {
            Bytes += Ace->AceSize;
            (*Count)++;
        }
        Ace = (PACE_HEADER)((PUCHAR)Ace + Ace->AceSize);
    }
    return Bytes;
}

/* Appends the selected ACEs of Source to Dest, which has room for them */
static
VOID
SepAppendAces(
    _Inout_ PACL Dest,
    _Inout_ PULONG Used,
    _In_ PACL Source,
    _In_ SECURITY_INFORMATION Select)
{
    PUCHAR End = (PUCHAR)Source + Source->AclSize;
    PACE_HEADER Ace = (PACE_HEADER)(Source + 1);
    ULONG i;

    for (i = 0; i < Source->AceCount; i++)
    {
        if ((PUCHAR)(Ace + 1) > End || Ace->AceSize < sizeof(ACE_HEADER) || (PUCHAR)Ace + Ace->AceSize > End)
            break;
        if (SepAceSelected(Ace->AceType, Select))
        {
            RtlCopyMemory((PUCHAR)Dest + *Used, Ace, Ace->AceSize);
            *Used += Ace->AceSize;
            Dest->AceCount++;
        }
        Ace = (PACE_HEADER)((PUCHAR)Ace + Ace->AceSize);
    }
}

/*
 * Maps the generic rights of the ACEs that apply to the object (not inherit-only)
 * to the object's specific and standard rights, in place. What a set stores on
 * Windows Server 2022 (NtSetSecurityObject, SetKernelObjectSecurity, RegSetKeySecurity,
 * SetFileSecurity, SetServiceObjectSecurity on keys, files, directories, events,
 * mutants, sections, processes, threads, tokens, services; read back): every ACE
 * that is not inherit-only has its generic rights mapped, those with inheritance
 * flags too, audit ACEs of a SACL as well; an inherit-only ACE keeps them (it is
 * mapped when it is inherited); nothing else changes (no ACE is merged, split or
 * dropped). The access check does not map ACE masks (Windows does not either):
 * a generic right left in an effective ACE would grant or deny nothing there.
 * Label ACEs carry no generic rights and are left alone.
 *
 * Restrict: the access rights of an allow or deny ACE of a DACL that is not
 * inherit-only are reduced to the rights of the object type (its GenericAll),
 * as Windows Server 2022 stores them (measured with every single bit and
 * combinations on event, mutant, semaphore, section, token, process, thread,
 * key, file, directory and service: an ACE (A;;0x1F01FF;;;SY) reads back as
 * 0x1F0003 on an event, 0x1F0001 on a mutant, 0xF001F on a section, 0xF01FF
 * on a token and a service, 0x1FFFFF on a process and a thread, 0xF003F on a
 * key; ACCESS_SYSTEM_SECURITY and MAXIMUM_ALLOWED are dropped; the ACE stays
 * with whatever mask is left, also none, deny ACEs the same). The SACL's
 * audit ACEs and the other ACE types are not restricted (not measured).
 */
static
VOID
SepMapGenericAcl(
    _Inout_opt_ PACL Acl,
    _In_ PGENERIC_MAPPING GenericMapping,
    _In_ BOOLEAN Restrict)
{
    PUCHAR End;
    PACE_HEADER Ace;
    PACCESS_MASK Mask;
    ULONG i;

    if (Acl == NULL || GenericMapping == NULL)
        return;

    End = (PUCHAR)Acl + Acl->AclSize;
    Ace = (PACE_HEADER)(Acl + 1);
    for (i = 0; i < Acl->AceCount; i++)
    {
        if ((PUCHAR)(Ace + 1) > End || Ace->AceSize < sizeof(ACE_HEADER) + sizeof(ACCESS_MASK) ||
            (PUCHAR)Ace + Ace->AceSize > End)
        {
            break;
        }

        /* Every ACE type up to the callback object ACEs has its mask right after the header */
        if (!(Ace->AceFlags & INHERIT_ONLY_ACE) && Ace->AceType <= SYSTEM_ALARM_CALLBACK_OBJECT_ACE_TYPE)
        {
            Mask = (PACCESS_MASK)(Ace + 1);
            if (*Mask & (GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | GENERIC_ALL))
                RtlMapGenericMask(Mask, GenericMapping);

            if (Restrict && GenericMapping->GenericAll != 0 &&
                (Ace->AceType == ACCESS_ALLOWED_ACE_TYPE || Ace->AceType == ACCESS_DENIED_ACE_TYPE))
            {
                *Mask &= GenericMapping->GenericAll;
            }
        }

        Ace = (PACE_HEADER)((PUCHAR)Ace + Ace->AceSize);
    }
}

/**
 * @brief
 * Captures a security descriptor.
 *
 * @param[in] _OriginalSecurityDescriptor
 * An already existing and valid security descriptor
 * to be captured.
 *
 * @param[in] CurrentMode
 * Processor level access mode.
 *
 * @param[in] PoolType
 * Pool type to be used when allocating the captured
 * buffer.
 *
 * @param[in] CaptureIfKernel
 * Set this to TRUE if capturing is done within the
 * kernel.
 *
 * @param[out] CapturedSecurityDescriptor
 * The captured security descriptor.
 *
 * @return
 * Returns STATUS_SUCCESS if the operations have been
 * completed successfully and that the security descriptor
 * has been captured. STATUS_UNKNOWN_REVISION is returned
 * if the security descriptor has an unknown revision.
 * STATUS_INSUFFICIENT_RESOURCES is returned if memory
 * pool allocation for the captured buffer has failed.
 * A failure NTSTATUS code is returned otherwise.
 */
NTSTATUS
NTAPI
SeCaptureSecurityDescriptor(
    _In_ PSECURITY_DESCRIPTOR _OriginalSecurityDescriptor,
    _In_ KPROCESSOR_MODE CurrentMode,
    _In_ POOL_TYPE PoolType,
    _In_ BOOLEAN CaptureIfKernel,
    _Out_ PSECURITY_DESCRIPTOR *CapturedSecurityDescriptor)
{
    PISECURITY_DESCRIPTOR OriginalDescriptor = _OriginalSecurityDescriptor;
    SECURITY_DESCRIPTOR DescriptorCopy;
    PISECURITY_DESCRIPTOR_RELATIVE NewDescriptor;
    ULONG OwnerSAC = 0, GroupSAC = 0;
    ULONG OwnerSize = 0, GroupSize = 0;
    ULONG SaclSize = 0, DaclSize = 0;
    ULONG DescriptorSize = 0;
    ULONG Offset;

    if (!OriginalDescriptor)
    {
        /* Nothing to do... */
        *CapturedSecurityDescriptor = NULL;
        return STATUS_SUCCESS;
    }

    /* Quick path */
    if (CurrentMode == KernelMode && !CaptureIfKernel)
    {
        /* Check descriptor version */
        if (OriginalDescriptor->Revision != SECURITY_DESCRIPTOR_REVISION1)
        {
            return STATUS_UNKNOWN_REVISION;
        }

        *CapturedSecurityDescriptor = _OriginalSecurityDescriptor;
        return STATUS_SUCCESS;
    }

    _SEH2_TRY
    {
        if (CurrentMode != KernelMode)
        {
            ProbeForRead(OriginalDescriptor,
                         sizeof(SECURITY_DESCRIPTOR_RELATIVE),
                         sizeof(ULONG));
        }

        /* Check the descriptor version */
        if (OriginalDescriptor->Revision != SECURITY_DESCRIPTOR_REVISION1)
        {
            _SEH2_YIELD(return STATUS_UNKNOWN_REVISION);
        }

        if (CurrentMode != KernelMode)
        {
            /* Get the size of the descriptor */
            DescriptorSize = (OriginalDescriptor->Control & SE_SELF_RELATIVE) ?
                sizeof(SECURITY_DESCRIPTOR_RELATIVE) : sizeof(SECURITY_DESCRIPTOR);

            /* Probe the entire security descriptor structure. The SIDs
             * and ACLs will be probed and copied later though */
            ProbeForRead(OriginalDescriptor, DescriptorSize, sizeof(ULONG));
        }

        /* Now capture all fields and convert to an absolute descriptor */
        DescriptorCopy.Revision = OriginalDescriptor->Revision;
        DescriptorCopy.Sbz1 = OriginalDescriptor->Sbz1;
        DescriptorCopy.Control = OriginalDescriptor->Control & ~SE_SELF_RELATIVE;
        DescriptorCopy.Owner = SepGetOwnerFromDescriptor(OriginalDescriptor);
        DescriptorCopy.Group = SepGetGroupFromDescriptor(OriginalDescriptor);
        DescriptorCopy.Sacl = SepGetSaclFromDescriptor(OriginalDescriptor);
        DescriptorCopy.Dacl = SepGetDaclFromDescriptor(OriginalDescriptor);
        DescriptorSize = sizeof(SECURITY_DESCRIPTOR_RELATIVE);

        /*
         * The helpers read the caller's control bits again, which may have
         * changed: an ACL counts only if the bits captured above say it is
         * present, so that sizing and copying below agree.
         */
        if (!(DescriptorCopy.Control & SE_SACL_PRESENT))
            DescriptorCopy.Sacl = NULL;
        if (!(DescriptorCopy.Control & SE_DACL_PRESENT))
            DescriptorCopy.Dacl = NULL;

        /* Determine owner and group sizes */
        OwnerSize = DetermineSIDSize(DescriptorCopy.Owner, &OwnerSAC, CurrentMode);
        DescriptorSize += ROUND_UP(OwnerSize, sizeof(ULONG));
        GroupSize = DetermineSIDSize(DescriptorCopy.Group, &GroupSAC, CurrentMode);
        DescriptorSize += ROUND_UP(GroupSize, sizeof(ULONG));

        /* Determine the size of the ACLs */
        if (DescriptorCopy.Control & SE_SACL_PRESENT)
        {
            /* Get the size and probe if user mode */
            SaclSize = DetermineACLSize(DescriptorCopy.Sacl, CurrentMode);
            if (DescriptorCopy.Sacl && SaclSize < sizeof(ACL))
                _SEH2_YIELD(return STATUS_INVALID_ACL);
            DescriptorSize += ROUND_UP(SaclSize, sizeof(ULONG));
        }

        if (DescriptorCopy.Control & SE_DACL_PRESENT)
        {
            /* Get the size and probe if user mode */
            DaclSize = DetermineACLSize(DescriptorCopy.Dacl, CurrentMode);
            if (DescriptorCopy.Dacl && DaclSize < sizeof(ACL))
                _SEH2_YIELD(return STATUS_INVALID_ACL);
            DescriptorSize += ROUND_UP(DaclSize, sizeof(ULONG));
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /*
     * Allocate enough memory to store a complete copy of a self-relative
     * security descriptor
     */
    NewDescriptor = ExAllocatePoolWithTag(PoolType,
                                          DescriptorSize,
                                          TAG_SD);
    if (!NewDescriptor) return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(NewDescriptor, DescriptorSize);
    NewDescriptor->Revision = DescriptorCopy.Revision;
    NewDescriptor->Sbz1 = DescriptorCopy.Sbz1;
    NewDescriptor->Control = DescriptorCopy.Control | SE_SELF_RELATIVE;

    _SEH2_TRY
    {
        /*
         * Setup the offsets and copy the SIDs and ACLs to the new
         * self-relative security descriptor. Probing the pointers is not
         * neccessary anymore as we did that when collecting the sizes!
         * Make sure to validate the SIDs and ACLs *again* as they could have
         * been modified in the meanwhile!
         */
        Offset = sizeof(SECURITY_DESCRIPTOR_RELATIVE);

        if (DescriptorCopy.Owner)
        {
            if (!RtlValidSid(DescriptorCopy.Owner)) RtlRaiseStatus(STATUS_INVALID_SID);
            NewDescriptor->Owner = Offset;
            RtlCopyMemory((PUCHAR)NewDescriptor + Offset,
                          DescriptorCopy.Owner,
                          OwnerSize);
            /* The caller may have changed it since it was sized: check the copy against the size taken */
            if (!RtlValidSid((PSID)((PUCHAR)NewDescriptor + Offset)) ||
                RtlLengthSid((PSID)((PUCHAR)NewDescriptor + Offset)) != OwnerSize)
            {
                RtlRaiseStatus(STATUS_INVALID_SID);
            }
            Offset += ROUND_UP(OwnerSize, sizeof(ULONG));
        }

        if (DescriptorCopy.Group)
        {
            if (!RtlValidSid(DescriptorCopy.Group)) RtlRaiseStatus(STATUS_INVALID_SID);
            NewDescriptor->Group = Offset;
            RtlCopyMemory((PUCHAR)NewDescriptor + Offset,
                          DescriptorCopy.Group,
                          GroupSize);
            /* The caller may have changed it since it was sized: check the copy against the size taken */
            if (!RtlValidSid((PSID)((PUCHAR)NewDescriptor + Offset)) ||
                RtlLengthSid((PSID)((PUCHAR)NewDescriptor + Offset)) != GroupSize)
            {
                RtlRaiseStatus(STATUS_INVALID_SID);
            }
            Offset += ROUND_UP(GroupSize, sizeof(ULONG));
        }

        if (DescriptorCopy.Sacl)
        {
            if (!RtlValidAcl(DescriptorCopy.Sacl)) RtlRaiseStatus(STATUS_INVALID_ACL);
            NewDescriptor->Sacl = Offset;
            RtlCopyMemory((PUCHAR)NewDescriptor + Offset,
                          DescriptorCopy.Sacl,
                          SaclSize);
            /* The caller may have changed it since it was sized: check the copy against the size taken */
            if (((PACL)((PUCHAR)NewDescriptor + Offset))->AclSize != SaclSize ||
                !RtlValidAcl((PACL)((PUCHAR)NewDescriptor + Offset)) ||
                !SepAclHasAlignedAces((PACL)((PUCHAR)NewDescriptor + Offset)))
            {
                RtlRaiseStatus(STATUS_INVALID_ACL);
            }
            Offset += ROUND_UP(SaclSize, sizeof(ULONG));
        }

        if (DescriptorCopy.Dacl)
        {
            if (!RtlValidAcl(DescriptorCopy.Dacl)) RtlRaiseStatus(STATUS_INVALID_ACL);
            NewDescriptor->Dacl = Offset;
            RtlCopyMemory((PUCHAR)NewDescriptor + Offset,
                          DescriptorCopy.Dacl,
                          DaclSize);
            /* The caller may have changed it since it was sized: check the copy against the size taken */
            if (((PACL)((PUCHAR)NewDescriptor + Offset))->AclSize != DaclSize ||
                !RtlValidAcl((PACL)((PUCHAR)NewDescriptor + Offset)) ||
                !SepAclHasAlignedAces((PACL)((PUCHAR)NewDescriptor + Offset)))
            {
                RtlRaiseStatus(STATUS_INVALID_ACL);
            }
            Offset += ROUND_UP(DaclSize, sizeof(ULONG));
        }

        /* Make sure the size was correct */
        ASSERT(Offset == DescriptorSize);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* We failed to copy the data to the new descriptor */
        ExFreePoolWithTag(NewDescriptor, TAG_SD);
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    /*
     * We're finally done!
     * Copy the pointer to the captured descriptor to to the caller.
     */
    *CapturedSecurityDescriptor = NewDescriptor;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Queries information details about a security
 * descriptor.
 *
 * @param[in] SecurityInformation
 * Security information details to be queried
 * from a security descriptor.
 *
 * @param[out] SecurityDescriptor
 * The returned security descriptor with security information
 * data.
 *
 * @param[in,out] Length
 * The returned length of a security descriptor.
 *
 * @param[in,out] ObjectsSecurityDescriptor
 * The returned object security descriptor.
 *
 * @return
 * Returns STATUS_SUCCESS if the operations have been
 * completed successfully and that the specific information
 * about the security descriptor has been queried.
 * STATUS_BUFFER_TOO_SMALL is returned if the buffer size
 * is too small to contain the queried info about the
 * security descriptor.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
SeQuerySecurityDescriptorInfo(
    _In_ PSECURITY_INFORMATION SecurityInformation,
    _Out_writes_bytes_(*Length) PSECURITY_DESCRIPTOR SecurityDescriptor,
    _Inout_ PULONG Length,
    _Inout_ PSECURITY_DESCRIPTOR *ObjectsSecurityDescriptor)
{
    PISECURITY_DESCRIPTOR ObjectSd;
    PISECURITY_DESCRIPTOR_RELATIVE RelSD;
    PSID Owner = NULL;
    PSID Group = NULL;
    PACL Dacl = NULL;
    PACL Sacl = NULL;
    PACL LabelSource = NULL;
    ULONG OwnerLength = 0;
    ULONG GroupLength = 0;
    ULONG DaclLength = 0;
    ULONG SaclLength = 0;
    ULONG LabelCount = 0, LabelAclSize = 0;
    SECURITY_INFORMATION SaclParts = 0;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    SECURITY_INFORMATION Information;
    ULONG_PTR Current;
    ULONG SdLength;

    PAGED_CODE();

    RelSD = (PISECURITY_DESCRIPTOR_RELATIVE)SecurityDescriptor;

    if (*ObjectsSecurityDescriptor == NULL)
    {
        if (*Length < sizeof(SECURITY_DESCRIPTOR_RELATIVE))
        {
            *Length = sizeof(SECURITY_DESCRIPTOR_RELATIVE);
            return STATUS_BUFFER_TOO_SMALL;
        }

        *Length = sizeof(SECURITY_DESCRIPTOR_RELATIVE);
        RtlCreateSecurityDescriptorRelative(RelSD,
                                            SECURITY_DESCRIPTOR_REVISION);
        return STATUS_SUCCESS;
    }

    ObjectSd = *ObjectsSecurityDescriptor;

    /* BACKUP_SECURITY_INFORMATION is every part (on Windows 10 a key query with it returns owner, group, DACL and SACL) */
    Information = *SecurityInformation;
    if (Information & BACKUP_SECURITY_INFORMATION)
    {
        Information |= OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
                       SACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION;
    }

    /* Calculate the required security descriptor length */
    Control = SE_SELF_RELATIVE;
    if (Information & OWNER_SECURITY_INFORMATION)
    {
        Owner = SepGetOwnerFromDescriptor(ObjectSd);
        if (Owner != NULL)
        {
            OwnerLength = ROUND_UP(RtlLengthSid(Owner), 4);
            Control |= (ObjectSd->Control & SE_OWNER_DEFAULTED);
        }
    }

    if (Information & GROUP_SECURITY_INFORMATION)
    {
        Group = SepGetGroupFromDescriptor(ObjectSd);
        if (Group != NULL)
        {
            GroupLength = ROUND_UP(RtlLengthSid(Group), 4);
            Control |= (ObjectSd->Control & SE_GROUP_DEFAULTED);
        }
    }

    if ((Information & DACL_SECURITY_INFORMATION) &&
        (ObjectSd->Control & SE_DACL_PRESENT))
    {
        Dacl = SepGetDaclFromDescriptor(ObjectSd);
        if (Dacl != NULL)
        {
            DaclLength = ROUND_UP((ULONG)Dacl->AclSize, 4);
        }

        Control |= (ObjectSd->Control & (SE_DACL_DEFAULTED | SE_DACL_PRESENT | SEP_DACL_INHERIT_BITS));
    }

    if ((Information & SACL_SECURITY_INFORMATION) &&
        (Information & LABEL_SECURITY_INFORMATION) &&
        (ObjectSd->Control & SE_SACL_PRESENT))
    {
        Sacl = SepGetSaclFromDescriptor(ObjectSd);
        if (Sacl != NULL)
        {
            SaclLength = ROUND_UP(Sacl->AclSize, 4);
        }

        Control |= (ObjectSd->Control & (SE_SACL_DEFAULTED | SE_SACL_PRESENT | SEP_SACL_INHERIT_BITS));
    }
    else if ((Information & (SACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION |
                             ATTRIBUTE_SECURITY_INFORMATION | SCOPE_SECURITY_INFORMATION |
                             PROCESS_TRUST_LABEL_SECURITY_INFORMATION)) &&
             (ObjectSd->Control & SE_SACL_PRESENT))
    {
        /*
         * The label ACEs only, or the other ACEs only (or the attribute,
         * scope or trust label ACEs), of a present SACL: possibly none,
         * which is an empty ACL (as after the last label was removed), not
         * an absent one. A NULL SACL comes back as a present NULL SACL.
         */
        SaclParts = Information & (SACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION |
                                   ATTRIBUTE_SECURITY_INFORMATION | SCOPE_SECURITY_INFORMATION |
                                   PROCESS_TRUST_LABEL_SECURITY_INFORMATION);
        LabelSource = SepGetSaclFromDescriptor(ObjectSd);
        if (LabelSource != NULL)
        {
            /* The ACL's own size, and the DWORD-rounded room it takes in the descriptor */
            LabelAclSize = sizeof(ACL) + SepAceBytes(LabelSource, SaclParts, &LabelCount);
            ASSERT(LabelAclSize <= LabelSource->AclSize);
            SaclLength = ROUND_UP(LabelAclSize, 4);
        }
        Control |= (ObjectSd->Control & (SE_SACL_DEFAULTED | SE_SACL_PRESENT | SEP_SACL_INHERIT_BITS));
    }
    else if (Information & (SACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION))
    {
        /*
         * No SACL, but its auto-inherit and protection marks are reported all
         * the same (Windows 10: the control of a key or a file made below a
         * parent with no SACL has SE_SACL_AUTO_INHERITED, or SE_SACL_PROTECTED)
         */
        Control |= (ObjectSd->Control & SEP_SACL_INHERIT_BITS);
    }

    SdLength = OwnerLength + GroupLength + DaclLength +
    SaclLength + sizeof(SECURITY_DESCRIPTOR_RELATIVE);
    if (*Length < SdLength)
    {
        *Length = SdLength;
        return STATUS_BUFFER_TOO_SMALL;
    }

    /* Build the new security descrtiptor */
    RtlCreateSecurityDescriptorRelative(RelSD,
                                        SECURITY_DESCRIPTOR_REVISION);
    RelSD->Control = Control;

    Current = (ULONG_PTR)(RelSD + 1);

    if (OwnerLength != 0)
    {
        RtlCopyMemory((PVOID)Current,
                      Owner,
                      OwnerLength);
        RelSD->Owner = (ULONG)(Current - (ULONG_PTR)SecurityDescriptor);
        Current += OwnerLength;
    }

    if (GroupLength != 0)
    {
        RtlCopyMemory((PVOID)Current,
                      Group,
                      GroupLength);
        RelSD->Group = (ULONG)(Current - (ULONG_PTR)SecurityDescriptor);
        Current += GroupLength;
    }

    if (DaclLength != 0)
    {
        RtlCopyMemory((PVOID)Current,
                      Dacl,
                      DaclLength);
        RelSD->Dacl = (ULONG)(Current - (ULONG_PTR)SecurityDescriptor);
        Current += DaclLength;
    }

    if (SaclLength != 0 && LabelSource != NULL)
    {
        PACL LabelAcl = (PACL)Current;
        ULONG Used = sizeof(ACL);

        RtlZeroMemory(LabelAcl, SaclLength);
        LabelAcl->AclRevision = LabelSource->AclRevision;
        LabelAcl->AclSize = (USHORT)LabelAclSize;
        SepAppendAces(LabelAcl, &Used, LabelSource, SaclParts);
        RelSD->Sacl = (ULONG)(Current - (ULONG_PTR)SecurityDescriptor);
        Current += SaclLength;
    }
    else if (SaclLength != 0)
    {
        RtlCopyMemory((PVOID)Current,
                      Sacl,
                      SaclLength);
        RelSD->Sacl = (ULONG)(Current - (ULONG_PTR)SecurityDescriptor);
        Current += SaclLength;
    }

    *Length = SdLength;

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Releases a captured security descriptor buffer.
 *
 * @param[in] CapturedSecurityDescriptor
 * The captured security descriptor to be freed.
 *
 * @param[in] CurrentMode
 * Processor level access mode.
 *
 * @param[in] CaptureIfKernelMode
 * Set this to TRUE if the releasing is to be done within
 * the kernel.
 *
 * @return
 * Returns STATUS_SUCCESS.
 */
NTSTATUS
NTAPI
SeReleaseSecurityDescriptor(
    _In_ PSECURITY_DESCRIPTOR CapturedSecurityDescriptor,
    _In_ KPROCESSOR_MODE CurrentMode,
    _In_ BOOLEAN CaptureIfKernelMode)
{
    PAGED_CODE();

    /*
     * WARNING! You need to call this function with the same value for CurrentMode
     * and CaptureIfKernelMode that you previously passed to
     * SeCaptureSecurityDescriptor() in order to avoid memory leaks!
     */
    if (CapturedSecurityDescriptor != NULL &&
        (CurrentMode != KernelMode ||
         (CurrentMode == KernelMode && CaptureIfKernelMode)))
    {
        /* Only delete the descriptor when SeCaptureSecurityDescriptor() allocated one! */
        ExFreePoolWithTag(CapturedSecurityDescriptor, TAG_SD);
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Modifies some information data about a security
 * descriptor.
 *
 * @param[in] Object
 * If specified, the function will use this arbitrary
 * object that points to an object security descriptor.
 *
 * @param[in] SecurityInformation
 * Security information details to be set.
 *
 * @param[in] SecurityDescriptor
 * A security descriptor where its info is to be changed.
 *
 * @param[in,out] ObjectsSecurityDescriptor
 * The returned pointer to security descriptor objects.
 *
 * @param[in] PoolType
 * Pool type for the new security descriptor to allocate.
 *
 * @param[in] GenericMapping
 * The generic mapping of access rights masks.
 *
 * @return
 * See SeSetSecurityDescriptorInfoEx.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
SeSetSecurityDescriptorInfo(
    _In_opt_ PVOID Object,
    _In_ PSECURITY_INFORMATION SecurityInformation,
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _Inout_ PSECURITY_DESCRIPTOR *ObjectsSecurityDescriptor,
    _In_ POOL_TYPE PoolType,
    _In_ PGENERIC_MAPPING GenericMapping)
{
    PAGED_CODE();

    return SeSetSecurityDescriptorInfoEx(Object,
                                         SecurityInformation,
                                         SecurityDescriptor,
                                         ObjectsSecurityDescriptor,
                                         0,
                                         PoolType,
                                         GenericMapping);
}

/**
 * @brief
 * An extended function that sets new information data to
 * a security descriptor.
 *
 * @param[in] Object
 * If specified, the function will use this arbitrary
 * object that points to an object security descriptor.
 *
 * @param[in] SecurityInformation
 * Security information details to be set.
 *
 * @param[in] SecurityDescriptor
 * A security descriptor where its info is to be changed.
 *
 * @param[in,out] ObjectsSecurityDescriptor
 * The returned pointer to security descriptor objects.
 *
 * @param[in] AutoInheritFlags
 * Flags bitmask inheritation, influencing how the security
 * descriptor can be inherited and if it can be in the first
 * place.
 *
 * @param[in] PoolType
 * Pool type for the new security descriptor to allocate.
 *
 * @param[in] GenericMapping
 * The generic mapping of the object's type: the generic rights in the
 * ACEs of the DACL and SACL being set that apply to the object are mapped
 * with it before the descriptor is stored (see SepMapGenericAcl).
 *
 * @return
 * Returns STATUS_SUCCESS if the operations have been
 * completed without problems and that new info has been
 * set to the security descriptor. STATUS_NO_SECURITY_ON_OBJECT
 * is returned if the object does not have a security descriptor.
 * STATUS_INSUFFICIENT_RESOURCES is returned if memory pool allocation
 * for the new security descriptor with new info set has failed.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
SeSetSecurityDescriptorInfoEx(
    _In_opt_ PVOID Object,
    _In_ PSECURITY_INFORMATION _SecurityInformation,
    _In_ PSECURITY_DESCRIPTOR _SecurityDescriptor,
    _Inout_ PSECURITY_DESCRIPTOR *ObjectsSecurityDescriptor,
    _In_ ULONG AutoInheritFlags,
    _In_ POOL_TYPE PoolType,
    _In_ PGENERIC_MAPPING GenericMapping)
{
    PISECURITY_DESCRIPTOR_RELATIVE ObjectSd;
    PISECURITY_DESCRIPTOR_RELATIVE NewSd;
    PISECURITY_DESCRIPTOR SecurityDescriptor = _SecurityDescriptor;
    PSID Owner;
    PSID Group;
    PACL Dacl;
    PACL Sacl;
    PACL OldSacl, NewLabels, MergedSacl = NULL;
    ULONG OwnerLength;
    ULONG GroupLength;
    ULONG DaclLength;
    ULONG SaclLength;
    ULONG KeepBytes = 0, KeepCount = 0, LabelBytes = 0, LabelCount = 0, Used;
    BOOLEAN HasLabel;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    ULONG Current;
    SECURITY_INFORMATION SecurityInformation;
    NTSTATUS Status;

    PAGED_CODE();

    ObjectSd = *ObjectsSecurityDescriptor;

    /* The object does not have a security descriptor. */
    if (!ObjectSd)
        return STATUS_NO_SECURITY_ON_OBJECT;

    ASSERT(ObjectSd->Control & SE_SELF_RELATIVE);

    SecurityInformation = *_SecurityInformation;

    /* Get owner and owner size */
    if (SecurityInformation & OWNER_SECURITY_INFORMATION)
    {
        Owner = SepGetOwnerFromDescriptor(SecurityDescriptor);
        Control |= (SecurityDescriptor->Control & SE_OWNER_DEFAULTED);
    }
    else
    {
        Owner = SepGetOwnerFromDescriptor(ObjectSd);
        Control |= (ObjectSd->Control & SE_OWNER_DEFAULTED);
    }
    OwnerLength = Owner ? RtlLengthSid(Owner) : 0;
    ASSERT(OwnerLength % sizeof(ULONG) == 0);

    /* Get group and group size */
    if (SecurityInformation & GROUP_SECURITY_INFORMATION)
    {
        Group = SepGetGroupFromDescriptor(SecurityDescriptor);
        Control |= (SecurityDescriptor->Control & SE_GROUP_DEFAULTED);
    }
    else
    {
        Group = SepGetGroupFromDescriptor(ObjectSd);
        Control |= (ObjectSd->Control & SE_GROUP_DEFAULTED);
    }
    GroupLength = Group ? RtlLengthSid(Group) : 0;
    ASSERT(GroupLength % sizeof(ULONG) == 0);

    /* Get DACL and DACL size */
    if (SecurityInformation & DACL_SECURITY_INFORMATION)
    {
        Dacl = SepGetDaclFromDescriptor(SecurityDescriptor);
        Control |= (SecurityDescriptor->Control & (SE_DACL_DEFAULTED | SE_DACL_PRESENT | SEP_DACL_INHERIT_BITS));
    }
    else
    {
        Dacl = SepGetDaclFromDescriptor(ObjectSd);
        Control |= (ObjectSd->Control & (SE_DACL_DEFAULTED | SE_DACL_PRESENT | SEP_DACL_INHERIT_BITS));
    }
    DaclLength = Dacl ? ROUND_UP((ULONG)Dacl->AclSize, 4) : 0;

    /* Get SACL and SACL size */
    if (SecurityInformation & LABEL_SECURITY_INFORMATION)
    {
        /* Only well-formed labels */
        Status = SepGetDescriptorLabel(SecurityDescriptor, &HasLabel, NULL, NULL);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if ((SecurityInformation & SACL_SECURITY_INFORMATION) &&
        (SecurityInformation & LABEL_SECURITY_INFORMATION))
    {
        Sacl = SepGetSaclFromDescriptor(SecurityDescriptor);
        Control |= (SecurityDescriptor->Control & (SE_SACL_DEFAULTED | SE_SACL_PRESENT | SEP_SACL_INHERIT_BITS));
    }
    else if (!(SecurityInformation & (SACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION)))
    {
        Sacl = SepGetSaclFromDescriptor(ObjectSd);
        Control |= (ObjectSd->Control & (SE_SACL_DEFAULTED | SE_SACL_PRESENT | SEP_SACL_INHERIT_BITS));
    }
    else
    {
        /*
         * One kind of entry is replaced by the new descriptor's (labels for
         * LABEL_SECURITY_INFORMATION, the others for SACL_SECURITY_INFORMATION);
         * the object's entries of the other kind stay.
         */
        BOOLEAN TakeLabels = (SecurityInformation & LABEL_SECURITY_INFORMATION) != 0;

        OldSacl = (ObjectSd->Control & SE_SACL_PRESENT) ? SepGetSaclFromDescriptor(ObjectSd) : NULL;
        NewLabels = (SecurityDescriptor->Control & SE_SACL_PRESENT) ? SepGetSaclFromDescriptor(SecurityDescriptor) : NULL;
        if (OldSacl)
            KeepBytes = SepAceBytes(OldSacl, SEP_SELECT_LABELS(!TakeLabels), &KeepCount);
        if (NewLabels)
            LabelBytes = SepAceBytes(NewLabels, SEP_SELECT_LABELS(TakeLabels), &LabelCount);

        Sacl = NULL;
        /* A label change keeps the SACL's protection and inheritance state; an audit change sets it */
        if (TakeLabels)
            Control |= (ObjectSd->Control & (SE_SACL_DEFAULTED | SE_SACL_PRESENT | SEP_SACL_INHERIT_BITS));
        else
            Control |= (SecurityDescriptor->Control & (SE_SACL_DEFAULTED | SE_SACL_PRESENT | SEP_SACL_INHERIT_BITS));

        if (OldSacl || LabelCount || (!TakeLabels && NewLabels))
        {
            SaclLength = ROUND_UP(sizeof(ACL) + KeepBytes + LabelBytes, 4);
            if (SaclLength > MAXUSHORT)
                return STATUS_INVALID_ACL;

            MergedSacl = ExAllocatePoolWithTag(PagedPool, SaclLength, TAG_ACL);
            if (MergedSacl == NULL)
                return STATUS_INSUFFICIENT_RESOURCES;
            RtlZeroMemory(MergedSacl, SaclLength);
            MergedSacl->AclRevision = max(OldSacl ? OldSacl->AclRevision : ACL_REVISION,
                                          NewLabels ? NewLabels->AclRevision : ACL_REVISION);
            MergedSacl->AclSize = (USHORT)SaclLength;
            Used = sizeof(ACL);
            if (OldSacl)
                SepAppendAces(MergedSacl, &Used, OldSacl, SEP_SELECT_LABELS(!TakeLabels));
            if (NewLabels)
                SepAppendAces(MergedSacl, &Used, NewLabels, SEP_SELECT_LABELS(TakeLabels));

            Sacl = MergedSacl;
            Control |= SE_SACL_PRESENT;
        }
    }
    SaclLength = Sacl ? ROUND_UP((ULONG)Sacl->AclSize, 4) : 0;

    /*
     * Explicit protection requests count only with the ACL they qualify:
     * setting that ACL is what the caller was checked for (WRITE_DAC,
     * ACCESS_SYSTEM_SECURITY).
     */
    if (SecurityInformation & DACL_SECURITY_INFORMATION)
    {
        if (SecurityInformation & PROTECTED_DACL_SECURITY_INFORMATION)
            Control |= SE_DACL_PROTECTED;
        else if (SecurityInformation & UNPROTECTED_DACL_SECURITY_INFORMATION)
            Control &= ~SE_DACL_PROTECTED;
    }
    if (SecurityInformation & SACL_SECURITY_INFORMATION)
    {
        if (SecurityInformation & PROTECTED_SACL_SECURITY_INFORMATION)
            Control |= SE_SACL_PROTECTED;
        else if (SecurityInformation & UNPROTECTED_SACL_SECURITY_INFORMATION)
            Control &= ~SE_SACL_PROTECTED;
    }

    NewSd = ExAllocatePoolWithTag(PoolType,
                                  sizeof(SECURITY_DESCRIPTOR_RELATIVE) +
                                  OwnerLength + GroupLength +
                                  DaclLength + SaclLength,
                                  TAG_SD);
    if (NewSd == NULL)
    {
        if (MergedSacl)
            ExFreePoolWithTag(MergedSacl, TAG_ACL);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCreateSecurityDescriptorRelative(NewSd, SECURITY_DESCRIPTOR_REVISION1);

    Current = sizeof(SECURITY_DESCRIPTOR_RELATIVE);

    if (OwnerLength != 0)
    {
        RtlCopyMemory((PUCHAR)NewSd + Current, Owner, OwnerLength);
        NewSd->Owner = Current;
        Current += OwnerLength;
    }

    if (GroupLength != 0)
    {
        RtlCopyMemory((PUCHAR)NewSd + Current, Group, GroupLength);
        NewSd->Group = Current;
        Current += GroupLength;
    }

    if (DaclLength != 0)
    {
        RtlCopyMemory((PUCHAR)NewSd + Current, Dacl, DaclLength);
        NewSd->Dacl = Current;
        Current += DaclLength;
    }

    if (SaclLength != 0)
    {
        RtlCopyMemory((PUCHAR)NewSd + Current, Sacl, SaclLength);
        NewSd->Sacl = Current;
        Current += SaclLength;
    }

    if (MergedSacl)
        ExFreePoolWithTag(MergedSacl, TAG_ACL);

    /* What the caller set is stored with its generic rights mapped (see SepMapGenericAcl) */
    if ((SecurityInformation & DACL_SECURITY_INFORMATION) && NewSd->Dacl)
        SepMapGenericAcl((PACL)((PUCHAR)NewSd + NewSd->Dacl), GenericMapping, TRUE);
    if ((SecurityInformation & SACL_SECURITY_INFORMATION) && NewSd->Sacl)
        SepMapGenericAcl((PACL)((PUCHAR)NewSd + NewSd->Sacl), GenericMapping, FALSE);

    NewSd->Control |= Control;
    *ObjectsSecurityDescriptor = NewSd;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Determines if a security descriptor is valid according
 * to the general security requirements and conditions
 * set by the kernel.
 *
 * @param[in] Length
 * The length of a security descriptor.
 *
 * @param[in] _SecurityDescriptor
 * A security descriptor where its properties are to be
 * checked for validity.
 *
 * @return
 * Returns TRUE if the given security descriptor is valid,
 * FALSE otherwise.
 */
BOOLEAN NTAPI
SeValidSecurityDescriptor(
    _In_ ULONG Length,
    _In_ PSECURITY_DESCRIPTOR _SecurityDescriptor)
{
    ULONG SdLength;
    PISID Sid;
    PACL Acl;
    PISECURITY_DESCRIPTOR_RELATIVE SecurityDescriptor = _SecurityDescriptor;

    if (Length < SECURITY_DESCRIPTOR_MIN_LENGTH)
    {
        DPRINT1("Invalid Security Descriptor length\n");
        return FALSE;
    }

    if (SecurityDescriptor->Revision != SECURITY_DESCRIPTOR_REVISION1)
    {
        DPRINT1("Invalid Security Descriptor revision\n");
        return FALSE;
    }

    if (!(SecurityDescriptor->Control & SE_SELF_RELATIVE))
    {
        DPRINT1("No self-relative Security Descriptor\n");
        return FALSE;
    }

    SdLength = sizeof(*SecurityDescriptor);

    /* Check Owner SID */
    if (!SecurityDescriptor->Owner)
    {
        DPRINT1("No Owner SID\n");
        return FALSE;
    }

    if (SecurityDescriptor->Owner % sizeof(ULONG))
    {
        DPRINT1("Invalid Owner SID alignment\n");
        return FALSE;
    }

    /* Ensure the Owner SID is within the bounds of the security descriptor */
    if ((SecurityDescriptor->Owner > Length) ||
        (Length - SecurityDescriptor->Owner < sizeof(SID)))
    {
        DPRINT1("Owner SID not within bounds\n");
        return FALSE;
    }

    /* Reference it */
    Sid = (PISID)((ULONG_PTR)SecurityDescriptor + SecurityDescriptor->Owner);
    if (Sid->Revision != SID_REVISION)
    {
        DPRINT1("Invalid Owner SID revision\n");
        return FALSE;
    }

    // NOTE: Same as SeLengthSid(Sid); but doesn't use hardcoded values.
    SdLength += (sizeof(SID) + (Sid->SubAuthorityCount - 1) * sizeof(ULONG));
    if (Length < SdLength)
    {
        DPRINT1("Invalid Owner SID size\n");
        return FALSE;
    }

    /* Check Group SID */
    if (SecurityDescriptor->Group)
    {
        if (SecurityDescriptor->Group % sizeof(ULONG))
        {
            DPRINT1("Invalid Group SID alignment\n");
            return FALSE;
        }

        /* Ensure the Group SID is within the bounds of the security descriptor */
        if ((SecurityDescriptor->Group > Length) ||
            (Length - SecurityDescriptor->Group < sizeof(SID)))
        {
            DPRINT1("Group SID not within bounds\n");
            return FALSE;
        }

        /* Reference it */
        Sid = (PSID)((ULONG_PTR)SecurityDescriptor + SecurityDescriptor->Group);
        if (Sid->Revision != SID_REVISION)
        {
            DPRINT1("Invalid Group SID revision\n");
            return FALSE;
        }

        // NOTE: Same as SeLengthSid(Sid); but doesn't use hardcoded values.
        SdLength += (sizeof(SID) + (Sid->SubAuthorityCount - 1) * sizeof(ULONG));
        if (Length < SdLength)
        {
            DPRINT1("Invalid Group SID size\n");
            return FALSE;
        }
    }

    /* Check DACL */
    if (SecurityDescriptor->Dacl)
    {
        if (SecurityDescriptor->Dacl % sizeof(ULONG))
        {
            DPRINT1("Invalid DACL alignment\n");
            return FALSE;
        }

        /* Ensure the DACL is within the bounds of the security descriptor */
        if ((SecurityDescriptor->Dacl > Length) ||
            (Length - SecurityDescriptor->Dacl < sizeof(ACL)))
        {
            DPRINT1("DACL not within bounds\n");
            return FALSE;
        }

        /* Reference it */
        Acl = (PACL)((ULONG_PTR)SecurityDescriptor + SecurityDescriptor->Dacl);

        SdLength += Acl->AclSize;
        if (Length < SdLength)
        {
            DPRINT1("Invalid DACL size\n");
            return FALSE;
        }

        if (!RtlValidAcl(Acl))
        {
            DPRINT1("Invalid DACL\n");
            return FALSE;
        }
    }

    /* Check SACL */
    if (SecurityDescriptor->Sacl)
    {
        if (SecurityDescriptor->Sacl % sizeof(ULONG))
        {
            DPRINT1("Invalid SACL alignment\n");
            return FALSE;
        }

        /* Ensure the SACL is within the bounds of the security descriptor */
        if ((SecurityDescriptor->Sacl > Length) ||
            (Length - SecurityDescriptor->Sacl < sizeof(ACL)))
        {
            DPRINT1("SACL not within bounds\n");
            return FALSE;
        }

        /* Reference it */
        Acl = (PACL)((ULONG_PTR)SecurityDescriptor + SecurityDescriptor->Sacl);

        SdLength += Acl->AclSize;
        if (Length < SdLength)
        {
            DPRINT1("Invalid SACL size\n");
            return FALSE;
        }

        if (!RtlValidAcl(Acl))
        {
            DPRINT1("Invalid SACL\n");
            return FALSE;
        }
    }

    return TRUE;
}

/**
 * @brief
 * Frees a security descriptor.
 *
 * @param[in] SecurityDescriptor
 * A security descriptor to be freed from memory.
 *
 * @return
 * Returns STATUS_SUCCESS.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
SeDeassignSecurity(
    _Inout_ PSECURITY_DESCRIPTOR *SecurityDescriptor)
{
    PAGED_CODE();

    if (*SecurityDescriptor != NULL)
    {
        ExFreePoolWithTag(*SecurityDescriptor, TAG_SD);
        *SecurityDescriptor = NULL;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * An extended function that assigns a security descriptor for a new
 * object.
 *
 * @param[in] _ParentDescriptor
 * A security descriptor of the parent object that is being
 * created.
 *
 * @param[in] _ExplicitDescriptor
 * An explicit security descriptor that is applied to a new
 * object.
 *
 * @param[out] NewDescriptor
 * The new allocated security descriptor.
 *
 * @param[in] ObjectType
 * The type of the new object.
 *
 * @param[in] IsDirectoryObject
 * Set this to TRUE if the newly created object is a directory
 * object, otherwise set this to FALSE.
 *
 * @param[in] AutoInheritFlags
 * Automatic inheritance flags that influence how access control
 * entries within ACLs from security descriptors are inherited.
 *
 * @param[in] SubjectContext
 * Security subject context of the new object.
 *
 * @param[in] GenericMapping
 * Generic mapping of access mask rights.
 *
 * @param[in] PoolType
 * This parameter is unused.
 *
 * @return
 * Returns STATUS_SUCCESS if the operations have been completed
 * successfully and that the security descriptor has been
 * assigned to the new object. STATUS_NO_TOKEN is returned
 * if the caller hasn't supplied a valid argument to a security
 * subject context. STATUS_INVALID_OWNER is returned if the caller
 * hasn't supplied a parent descriptor that belongs to the main
 * user (owner). STATUS_INVALID_PRIMARY_GROUP is returned
 * by the same reason as with the previous NTSTATUS code.
 * The two NTSTATUS codes are returned if the calling thread
 * stated that the owner and/or group is defaulted to the
 * parent descriptor (SEF_DEFAULT_OWNER_FROM_PARENT and/or
 * SEF_DEFAULT_GROUP_FROM_PARENT respectively).
 * STATUS_INSUFFICIENT_RESOURCES is returned if memory pool allocation
 * for the descriptor buffer has failed. A failure NTSTATUS is returned
 * otherwise.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
SeAssignSecurityEx(
    _In_opt_ PSECURITY_DESCRIPTOR _ParentDescriptor,
    _In_opt_ PSECURITY_DESCRIPTOR _ExplicitDescriptor,
    _Out_ PSECURITY_DESCRIPTOR *NewDescriptor,
    _In_opt_ GUID *ObjectType,
    _In_ BOOLEAN IsDirectoryObject,
    _In_ ULONG AutoInheritFlags,
    _In_ PSECURITY_SUBJECT_CONTEXT SubjectContext,
    _In_ PGENERIC_MAPPING GenericMapping,
    _In_ POOL_TYPE PoolType)
{
    UNREFERENCED_PARAMETER(PoolType);

    PAGED_CODE();

    /* The explicit descriptor is the requestor's: its owner is checked in the mode the request came from */
    return SepAssignSecurity(_ParentDescriptor,
                             _ExplicitDescriptor,
                             NewDescriptor,
                             ObjectType,
                             IsDirectoryObject,
                             AutoInheritFlags,
                             SubjectContext,
                             GenericMapping,
                             TRUE,
                             ExGetPreviousMode());
}

/*
 * Whether an ACL holds a mandatory label that counts for the object itself:
 * a label ACE that is not inherit-only (as SepMandatoryAllowedAccess reads
 * it). The ACL is one this module has just built.
 */
static
BOOLEAN
SepAclHasEffectiveLabel(
    _In_ PACL Acl)
{
    SEP_ACE_CURSOR Cursor;
    PACE_HEADER Ace;
    ULONG Index;

    SepInitAceCursor(&Cursor, Acl);
    for (Index = 0; Index < Acl->AceCount; Index++)
    {
        if (!SepNextAce(&Cursor, (PVOID *)&Ace))
            break;
        if (Ace->AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE && !(Ace->AceFlags & INHERIT_ONLY_ACE))
            return TRUE;
    }
    return FALSE;
}

/*
 * Whether an ACL holds a mandatory label ACE (Label), or an ACE with any of
 * the flags AnyFlags. The ACL may be one a caller supplied: each ACE is
 * checked to lie within it before it is read.
 */
static
BOOLEAN
SepSaclHasAce(
    _In_opt_ PACL Sacl,
    _In_ BOOLEAN Label,
    _In_ UCHAR AnyFlags)
{
    PUCHAR Current, End;
    PACE_HEADER Ace;
    ULONG Index;

    if (Sacl == NULL || Sacl->AclSize < sizeof(ACL))
        return FALSE;

    Current = (PUCHAR)(Sacl + 1);
    End = (PUCHAR)Sacl + Sacl->AclSize;
    for (Index = 0; Index < Sacl->AceCount; Index++)
    {
        if ((ULONG_PTR)Current >= (ULONG_PTR)End ||
            (ULONG_PTR)End - (ULONG_PTR)Current < sizeof(ACE_HEADER))
            break;
        Ace = (PACE_HEADER)Current;
        if (Ace->AceSize < sizeof(ACE_HEADER) ||
            Ace->AceSize > (ULONG_PTR)End - (ULONG_PTR)Current)
            break;
        if (Label ? (Ace->AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE) : ((Ace->AceFlags & AnyFlags) != 0))
            return TRUE;
        Current += Ace->AceSize;
    }
    return FALSE;
}

/**
 * @brief
 * Whether the SACL of a new object that has a parent is auto-inherited, as
 * the object manager and the registry decide it (Windows 10 build 19045, the
 * descriptors of keys, object directories and their events, mutants,
 * sections and sub-directories made under parents with a label and an audit
 * ACE, with a protected DACL, and with a protected DACL and an audit ACE):
 * a SACL that the creator supplies is marked auto-inherited when it holds a
 * mandatory label ACE (a bare audit SACL is not, when the parent has nothing
 * to give it); without one of its own the new object's SACL is auto-inherited
 * when the parent's is, also when the parent has no SACL at all.
 *
 * Only the control bit and INHERITED_ACE on the ACEs taken from the parent
 * follow from it: which ACEs the new descriptor gets does not, and no access
 * check reads the bit or the flag.
 *
 * @param[in] ParentDescriptor
 * The parent's descriptor, NULL when there is none.
 *
 * @param[in] ExplicitDescriptor
 * The descriptor the creator supplied, NULL when there is none.
 *
 * @return
 * SEF_SACL_AUTO_INHERIT, or 0, for SeAssignSecurityEx.
 */
ULONG
NTAPI
SepSaclAutoInheritFlag(
    _In_opt_ PSECURITY_DESCRIPTOR ParentDescriptor,
    _In_opt_ PSECURITY_DESCRIPTOR ExplicitDescriptor)
{
    PISECURITY_DESCRIPTOR Explicit = ExplicitDescriptor;
    PISECURITY_DESCRIPTOR Parent = ParentDescriptor;

    if (Explicit != NULL && (Explicit->Control & SE_SACL_PRESENT))
    {
        /*
         * A label of the creator's is what marks its SACL. Without one, the SACL is
         * marked only when the parent has inheritable ACEs to merge into it (they
         * are merged and marked as they always were, so that none is dropped:
         * a label of the parent's counts in the access check).
         */
        if (SepSaclHasAce(SepGetSaclFromDescriptor(Explicit), TRUE, 0))
            return SEF_SACL_AUTO_INHERIT;
        if (Parent != NULL && SepSaclHasAce(SepGetSaclFromDescriptor(Parent), FALSE,
                                            OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE))
            return SEF_SACL_AUTO_INHERIT;
        return 0;
    }

    if (Parent != NULL && (Parent->Control & SE_SACL_AUTO_INHERITED))
        return SEF_SACL_AUTO_INHERIT;
    return 0;
}

/*
 * An explicit label of a new object may not be above the creator's level
 * (Token, the client token when the creator impersonates) unless
 * SeRelabelPrivilege is enabled in it. The caller holds the subject context
 * locked. Inherit-only labels count like labels of the object itself.
 */
static
NTSTATUS
SepCheckExplicitLabel(
    _In_ PISECURITY_DESCRIPTOR ExplicitDescriptor,
    _In_ PTOKEN Token)
{
    LUID_AND_ATTRIBUTES Relabel;
    BOOLEAN HasLabel;
    ULONG ExplicitLevel;
    NTSTATUS Status;

    Status = SepGetDescriptorLabel(ExplicitDescriptor, &HasLabel, &ExplicitLevel, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!HasLabel || ExplicitLevel <= Token->IntegrityLevel)
        return STATUS_SUCCESS;

    Relabel.Luid = SeRelabelPrivilege;
    Relabel.Attributes = SE_PRIVILEGE_ENABLED;
    if (SepPrivilegeCheck(Token, &Relabel, 1, PRIVILEGE_SET_ALL_NECESSARY, UserMode))
        return STATUS_SUCCESS;

    /*
     * Measured on Windows Server 2022 (V13): a creator below Medium
     * whose only labels above its level are inherit-only gets
     * ERROR_INVALID_LABEL (CreateDirectory of a Low process with
     * S:(ML;OICIIO;NW;;;HI)); every other case (an object label
     * above the creator, or a Medium creator) ERROR_PRIVILEGE_NOT_HELD
     */
    if (Token->IntegrityLevel < SECURITY_MANDATORY_MEDIUM_RID &&
        !SepDescriptorHasObjectLabelAbove(ExplicitDescriptor, Token->IntegrityLevel))
    {
        return STATUS_INVALID_LABEL;
    }
    return STATUS_PRIVILEGE_NOT_HELD;
}

/*
 * The label check of a new access token (SepAssignSecurity does not make it,
 * a token has a label of its own): a user-mode creator may not give the new
 * token a label above its own level unless SeRelabelPrivilege is enabled;
 * measured on Windows Server 2022 for DuplicateTokenEx,
 * ERROR_PRIVILEGE_NOT_HELD with or without privileges and for an
 * administrator and a standard user alike. An inherit-only label counts as
 * well, with the statuses of SepCheckExplicitLabel (measured for
 * DuplicateTokenEx with S:(ML;OICIIO;NW;;;HI): a Medium creator
 * ERROR_PRIVILEGE_NOT_HELD, a Low creator ERROR_INVALID_LABEL, a High
 * creator succeeds). Kernel-mode requestors, and descriptors a kernel
 * component built itself, are not checked.
 */
NTSTATUS
NTAPI
SepCheckTokenCreatorLabel(
    _In_opt_ PSECURITY_DESCRIPTOR ExplicitDescriptor,
    _In_ PSECURITY_SUBJECT_CONTEXT SubjectContext,
    _In_ KPROCESSOR_MODE RequestorMode)
{
    PISECURITY_DESCRIPTOR Descriptor = ExplicitDescriptor;
    PTOKEN Token;
    NTSTATUS Status;

    PAGED_CODE();

    if (Descriptor == NULL || RequestorMode == KernelMode ||
        !(Descriptor->Control & SE_SACL_PRESENT))
    {
        return STATUS_SUCCESS;
    }

    SeLockSubjectContext(SubjectContext);
    Token = SubjectContext->ClientToken != NULL ?
            SubjectContext->ClientToken : SubjectContext->PrimaryToken;
    Status = SepCheckExplicitLabel(Descriptor, Token);
    SeUnlockSubjectContext(SubjectContext);
    return Status;
}

/**
 * @brief
 * SeAssignSecurityEx, with the choice whether an object created by a subject
 * below Medium integrity gets the subject's level as its label.
 *
 * @remarks
 * "Windows Integrity Mechanism Design" (Default integrity level; Labeling
 * objects created by low subjects): every securable object created by a
 * subject below the default level (Medium) is explicitly labelled by the
 * security subsystem, "all kernel objects, registry keys, and file system
 * objects are explicitly labeled at low when the subject integrity level is
 * low", so that the subject can open again for write what it created;
 * objects created at Medium and above get no label (implicit Medium). An
 * explicit label from the creator, or one inherited from the parent
 * container, counts instead (Mandatory label inheritance; Inheritance and
 * explicit labels); an inherit-only label is not a label of the object
 * (Inherit-only restriction), so the creator's level is added before it.
 * The label added has the default policy NO_WRITE_UP ("Mandatory Integrity
 * Control": "By default, the system creates every object with an access mask
 * of SYSTEM_MANDATORY_LABEL_NO_WRITE_UP") and no inheritance flags. The
 * subject is the client token when the creator impersonates, else the
 * primary token. Token, process, thread and job objects have labels of
 * their own (ObAssignSecurity) and are assigned with CreatorLabel FALSE.
 *
 * An owner in the explicit descriptor must be one the subject may assign
 * (SepCheckOwnerSid: its user, a group of it with SE_GROUP_OWNER, or any
 * SID with SeRestorePrivilege enabled), else STATUS_INVALID_OWNER, when
 * the request came from user mode (RequestorMode). Measured on Windows
 * Server 2022 (an elevated administrator with SeRestorePrivilege and
 * SeTakeOwnershipPrivilege each enabled and not, and a standard user):
 * events named and unnamed, mutexes, sections, named pipes, files and
 * directories on NTFS, registry keys and token duplicates are all refused
 * the same way, ERROR_INVALID_OWNER; SeTakeOwnershipPrivilege does not
 * help, the primary group is not checked. Kernel-mode requestors and
 * callers that pass SEF_AVOID_OWNER_CHECK are not checked.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
SepAssignSecurity(
    _In_opt_ PSECURITY_DESCRIPTOR _ParentDescriptor,
    _In_opt_ PSECURITY_DESCRIPTOR _ExplicitDescriptor,
    _Out_ PSECURITY_DESCRIPTOR *NewDescriptor,
    _In_opt_ GUID *ObjectType,
    _In_ BOOLEAN IsDirectoryObject,
    _In_ ULONG AutoInheritFlags,
    _In_ PSECURITY_SUBJECT_CONTEXT SubjectContext,
    _In_ PGENERIC_MAPPING GenericMapping,
    _In_ BOOLEAN CreatorLabel,
    _In_ KPROCESSOR_MODE RequestorMode)
{
    PISECURITY_DESCRIPTOR ParentDescriptor = _ParentDescriptor;
    PISECURITY_DESCRIPTOR ExplicitDescriptor = _ExplicitDescriptor;
    PISECURITY_DESCRIPTOR_RELATIVE Descriptor;
    PTOKEN Token;
    ULONG OwnerLength;
    ULONG GroupLength;
    ULONG DaclLength;
    ULONG SaclLength;
    ULONG Length;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    ULONG Current;
    PSID Owner = NULL;
    PSID Group = NULL;
    PACL ExplicitAcl;
    BOOLEAN ExplicitPresent;
    BOOLEAN ExplicitDefaulted;
    PACL ParentAcl;
    PACL Dacl = NULL;
    PACL Sacl = NULL;
    PACL DaclInherited;
    PACL SaclInherited;
    BOOLEAN ExplicitProtected;
    BOOLEAN DaclAutoInherit = BooleanFlagOn(AutoInheritFlags, SEF_DACL_AUTO_INHERIT);
    BOOLEAN SaclAutoInherit = BooleanFlagOn(AutoInheritFlags, SEF_SACL_AUTO_INHERIT);
    BOOLEAN DaclPresent;
    BOOLEAN SaclPresent;
    ULONG LabelLevel = 0;
    ULONG LabelRoom = 0;
    PACL NewSacl;
    ULONG LabelAce[(SEP_LABEL_ACE_SIZE + sizeof(ULONG) - 1) / sizeof(ULONG)];
    PSYSTEM_MANDATORY_LABEL_ACE Label = (PSYSTEM_MANDATORY_LABEL_ACE)LabelAce;
    NTSTATUS Status;

    DBG_UNREFERENCED_PARAMETER(ObjectType);

    PAGED_CODE();

    *NewDescriptor = NULL;

    if (!ARGUMENT_PRESENT(SubjectContext))
    {
        return STATUS_NO_TOKEN;
    }

    /* An owner the requestor names must be one it may assign (see the remarks) */
    if (ExplicitDescriptor != NULL && RequestorMode != KernelMode &&
        !(AutoInheritFlags & SEF_AVOID_OWNER_CHECK))
    {
        Owner = SepGetOwnerFromDescriptor(ExplicitDescriptor);
        if (Owner != NULL)
        {
            Status = SepCheckOwnerSid(Owner, SubjectContext, RequestorMode);
            if (!NT_SUCCESS(Status))
                return Status;
            Owner = NULL;
        }
    }

    /* Lock subject context */
    SeLockSubjectContext(SubjectContext);

    if (SubjectContext->ClientToken != NULL)
    {
        Token = SubjectContext->ClientToken;
    }
    else
    {
        Token = SubjectContext->PrimaryToken;
    }

    /*
     * An explicit label from the creator may not be above the creator's own
     * level (inherit-only ones included) unless SeRelabelPrivilege is enabled:
     * "Windows Integrity Mechanism Design", How to create an object with a
     * specific mandatory label ("the integrity level on the new object must be
     * less than or equal to the integrity level of the creating process"),
     * Inheritance and explicit labels, Inherit-only restriction. The status is
     * the one measured for an explicit process or thread label above the
     * creator (STATUS_PRIVILEGE_NOT_HELD, SeAssignProcessObjectLabel, which
     * keeps deciding for token, process and thread objects: CreatorLabel
     * FALSE). Labels inherited from the parent are not the creator's and are
     * not checked.
     */
    if (CreatorLabel && ExplicitDescriptor != NULL && (ExplicitDescriptor->Control & SE_SACL_PRESENT))
    {
        Status = SepCheckExplicitLabel(ExplicitDescriptor, Token);
        if (!NT_SUCCESS(Status))
        {
            SeUnlockSubjectContext(SubjectContext);
            return Status;
        }
    }

    /* Inherit the Owner SID */
    if (ExplicitDescriptor != NULL)
    {
        DPRINT("Use explicit owner sid!\n");
        Owner = SepGetOwnerFromDescriptor(ExplicitDescriptor);
    }
    if (!Owner)
    {
        if (AutoInheritFlags & SEF_DEFAULT_OWNER_FROM_PARENT)
        {
            DPRINT("Use parent owner sid!\n");
            if (!ARGUMENT_PRESENT(ParentDescriptor))
            {
                SeUnlockSubjectContext(SubjectContext);
                return STATUS_INVALID_OWNER;
            }

            Owner = SepGetOwnerFromDescriptor(ParentDescriptor);
            if (!Owner)
            {
                SeUnlockSubjectContext(SubjectContext);
                return STATUS_INVALID_OWNER;
            }
        }
        else
        {
            DPRINT("Use token owner sid!\n");
            Owner = Token->UserAndGroups[Token->DefaultOwnerIndex].Sid;
        }
    }
    OwnerLength = RtlLengthSid(Owner);
    ASSERT(OwnerLength % sizeof(ULONG) == 0);

    /* Inherit the Group SID */
    if (ExplicitDescriptor != NULL)
    {
        Group = SepGetGroupFromDescriptor(ExplicitDescriptor);
    }
    if (!Group)
    {
        if (AutoInheritFlags & SEF_DEFAULT_GROUP_FROM_PARENT)
        {
            DPRINT("Use parent group sid!\n");
            if (!ARGUMENT_PRESENT(ParentDescriptor))
            {
                SeUnlockSubjectContext(SubjectContext);
                return STATUS_INVALID_PRIMARY_GROUP;
            }

            Group = SepGetGroupFromDescriptor(ParentDescriptor);
            if (!Group)
            {
                SeUnlockSubjectContext(SubjectContext);
                return STATUS_INVALID_PRIMARY_GROUP;
            }
        }
        else
        {
            DPRINT("Use token group sid!\n");
            Group = Token->PrimaryGroup;
        }
    }
    if (!Group)
    {
        SeUnlockSubjectContext(SubjectContext);
        return STATUS_INVALID_PRIMARY_GROUP;
    }
    GroupLength = RtlLengthSid(Group);
    ASSERT(GroupLength % sizeof(ULONG) == 0);

    /* Inherit the DACL */
    DaclLength = 0;
    ExplicitAcl = NULL;
    ExplicitPresent = FALSE;
    ExplicitDefaulted = FALSE;
    ExplicitProtected = FALSE;
    if (ExplicitDescriptor != NULL &&
        (ExplicitDescriptor->Control & SE_DACL_PRESENT))
    {
        ExplicitAcl = SepGetDaclFromDescriptor(ExplicitDescriptor);
        ExplicitPresent = TRUE;
        if (ExplicitDescriptor->Control & SE_DACL_DEFAULTED)
            ExplicitDefaulted = TRUE;
        else if (ExplicitDescriptor->Control & SE_DACL_PROTECTED)
            ExplicitProtected = TRUE;
    }
    ParentAcl = NULL;
    if (ParentDescriptor != NULL &&
        (ParentDescriptor->Control & SE_DACL_PRESENT))
    {
        ParentAcl = SepGetDaclFromDescriptor(ParentDescriptor);
    }
    Dacl = SepSelectAcl(ExplicitAcl,
                        ExplicitPresent,
                        ExplicitDefaulted,
                        ParentAcl,
                        Token->DefaultDacl,
                        &DaclLength,
                        Owner,
                        Group,
                        &DaclPresent,
                        &DaclInherited,
                        ExplicitProtected,
                        DaclAutoInherit,
                        IsDirectoryObject,
                        GenericMapping);
    if (DaclPresent)
        Control |= SE_DACL_PRESENT;
    if (ExplicitProtected)
        Control |= SE_DACL_PROTECTED;
    if (DaclAutoInherit)
        Control |= SE_DACL_AUTO_INHERITED;
    ASSERT(DaclLength % sizeof(ULONG) == 0);

    /* Inherit the SACL */
    SaclLength = 0;
    ExplicitAcl = NULL;
    ExplicitPresent = FALSE;
    ExplicitDefaulted = FALSE;
    ExplicitProtected = FALSE;
    if (ExplicitDescriptor != NULL &&
        (ExplicitDescriptor->Control & SE_SACL_PRESENT))
    {
        ExplicitAcl = SepGetSaclFromDescriptor(ExplicitDescriptor);
        ExplicitPresent = TRUE;
        if (ExplicitDescriptor->Control & SE_SACL_DEFAULTED)
            ExplicitDefaulted = TRUE;
        else if (ExplicitDescriptor->Control & SE_SACL_PROTECTED)
            ExplicitProtected = TRUE;
    }
    ParentAcl = NULL;
    if (ParentDescriptor != NULL &&
        (ParentDescriptor->Control & SE_SACL_PRESENT))
    {
        ParentAcl = SepGetSaclFromDescriptor(ParentDescriptor);
    }
    Sacl = SepSelectAcl(ExplicitAcl,
                        ExplicitPresent,
                        ExplicitDefaulted,
                        ParentAcl,
                        NULL,
                        &SaclLength,
                        Owner,
                        Group,
                        &SaclPresent,
                        &SaclInherited,
                        ExplicitProtected,
                        SaclAutoInherit,
                        IsDirectoryObject,
                        GenericMapping);
    if (SaclPresent)
        Control |= SE_SACL_PRESENT;
    if (ExplicitProtected)
        Control |= SE_SACL_PROTECTED;
    if (SaclAutoInherit)
        Control |= SE_SACL_AUTO_INHERITED;
    ASSERT(SaclLength % sizeof(ULONG) == 0);

    /*
     * A subject below Medium labels what it creates with its own level,
     * unless the SACL brings a label of the object (see the remarks): room
     * for the label ACE, and for an ACL header when there is no SACL
     */
    if (CreatorLabel && Token->IntegrityLevel < SECURITY_MANDATORY_MEDIUM_RID)
    {
        LabelLevel = Token->IntegrityLevel;
        LabelRoom = SEP_LABEL_ACE_SIZE + (SaclLength == 0 ? sizeof(ACL) : 0);
    }

    /* A merged ACL can exceed what AclSize can describe */
    if (DaclLength > MAXUSHORT || SaclLength + LabelRoom > MAXUSHORT)
    {
        SeUnlockSubjectContext(SubjectContext);
        return STATUS_BAD_INHERITANCE_ACL;
    }

    /* Allocate and initialize the new security descriptor */
    Length = sizeof(SECURITY_DESCRIPTOR_RELATIVE) +
        OwnerLength + GroupLength + DaclLength + SaclLength + LabelRoom;

    DPRINT("L: sizeof(SECURITY_DESCRIPTOR) %u OwnerLength %lu GroupLength %lu DaclLength %lu SaclLength %lu\n",
           sizeof(SECURITY_DESCRIPTOR),
           OwnerLength,
           GroupLength,
           DaclLength,
           SaclLength);

    Descriptor = ExAllocatePoolWithTag(PagedPool, Length, TAG_SD);
    if (Descriptor == NULL)
    {
        DPRINT1("ExAlloctePool() failed\n");
        SeUnlockSubjectContext(SubjectContext);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Descriptor, Length);
    RtlCreateSecurityDescriptor(Descriptor, SECURITY_DESCRIPTOR_REVISION);

    Descriptor->Control = Control | SE_SELF_RELATIVE;

    Current = sizeof(SECURITY_DESCRIPTOR_RELATIVE);

    if (SaclLength != 0 || LabelRoom != 0)
    {
        NewSacl = (PACL)((PUCHAR)Descriptor + Current);
        if (SaclLength != 0)
        {
            Status = SepPropagateAcl(NewSacl,
                                     &SaclLength,
                                     Sacl,
                                     SaclInherited,
                                     Owner,
                                     Group,
                                     SaclAutoInherit,
                                     IsDirectoryObject,
                                     GenericMapping);
            ASSERT(Status == STATUS_SUCCESS);
        }
        else
        {
            Status = RtlCreateAcl(NewSacl, sizeof(ACL), ACL_REVISION);
            ASSERT(Status == STATUS_SUCCESS);
            Descriptor->Control |= SE_SACL_PRESENT;
        }

        /* The creator's label goes first, where the access check looks */
        if (LabelRoom != 0 && !SepAclHasEffectiveLabel(NewSacl))
        {
            Label->Header.AceType = SYSTEM_MANDATORY_LABEL_ACE_TYPE;
            Label->Header.AceFlags = 0;
            Label->Header.AceSize = SEP_LABEL_ACE_SIZE;
            Label->Mask = SYSTEM_MANDATORY_LABEL_NO_WRITE_UP;
            SepInitializeMandatoryLabelSid((PSID)&Label->SidStart, LabelLevel);

            NewSacl->AclSize += SEP_LABEL_ACE_SIZE;
            Status = RtlAddAce(NewSacl, NewSacl->AclRevision, 0, Label, SEP_LABEL_ACE_SIZE);
            ASSERT(Status == STATUS_SUCCESS);
        }

        Descriptor->Sacl = Current;
        Current += NewSacl->AclSize;
    }

    if (DaclLength != 0)
    {
        Status = SepPropagateAcl((PACL)((PUCHAR)Descriptor + Current),
                                 &DaclLength,
                                 Dacl,
                                 DaclInherited,
                                 Owner,
                                 Group,
                                 DaclAutoInherit,
                                 IsDirectoryObject,
                                 GenericMapping);
        ASSERT(Status == STATUS_SUCCESS);
        Descriptor->Dacl = Current;
        Current += DaclLength;
    }

    if (OwnerLength != 0)
    {
        RtlCopyMemory((PUCHAR)Descriptor + Current, Owner, OwnerLength);
        Descriptor->Owner = Current;
        Current += OwnerLength;
        DPRINT("Owner of %p at %x\n", Descriptor, Descriptor->Owner);
    }
    else
    {
        DPRINT("Owner of %p is zero length\n", Descriptor);
    }

    if (GroupLength != 0)
    {
        RtlCopyMemory((PUCHAR)Descriptor + Current, Group, GroupLength);
        Descriptor->Group = Current;
    }

    /* Unlock subject context */
    SeUnlockSubjectContext(SubjectContext);

    *NewDescriptor = Descriptor;

    DPRINT("Descriptor %p\n", Descriptor);
    ASSERT(RtlLengthSecurityDescriptor(Descriptor));

    return STATUS_SUCCESS;
}

/**
 * @brief
 * The checks made on a creator's explicit security descriptor before it is
 * assigned to a new object on behalf of a user-mode caller, as Windows 10
 * makes them when a registry key is created with one (oracle probe of the
 * registry ACL follow-up, NtCreateKey statuses):
 *  - a SACL that is present (a NULL or an empty one included) needs
 *    SeSecurityPrivilege enabled, unless it holds nothing but mandatory label
 *    ACEs: STATUS_PRIVILEGE_NOT_HELD. This is checked first;
 *  - an owner must be the token's user or one of its groups that has
 *    SE_GROUP_OWNER (a deny-only group does not), unless SeRestorePrivilege
 *    is enabled: STATUS_INVALID_OWNER. SeTakeOwnershipPrivilege does not
 *    help, and the primary group is not checked.
 * Kernel-mode callers are not checked.
 *
 * @param[in] ExplicitDescriptor
 * The creator's descriptor (captured).
 *
 * @param[in] SubjectContext
 * The creator's subject context.
 *
 * @param[in] AccessMode
 * The mode the request came from.
 *
 * @return
 * STATUS_SUCCESS, STATUS_PRIVILEGE_NOT_HELD or STATUS_INVALID_OWNER.
 */
NTSTATUS
NTAPI
SepCheckCreatorDescriptor(
    _In_ PSECURITY_DESCRIPTOR ExplicitDescriptor,
    _In_ PSECURITY_SUBJECT_CONTEXT SubjectContext,
    _In_ KPROCESSOR_MODE AccessMode)
{
    PRIVILEGE_SET Privilege;
    BOOLEAN Present, Defaulted, LabelOnly;
    PACL Sacl;
    PSID Owner;
    SEP_ACE_CURSOR Cursor;
    PACE_HEADER Ace;
    ULONG i;

    PAGED_CODE();

    if (AccessMode == KernelMode || !ExplicitDescriptor)
        return STATUS_SUCCESS;

    Privilege.PrivilegeCount = 1;
    Privilege.Control = PRIVILEGE_SET_ALL_NECESSARY;
    Privilege.Privilege[0].Attributes = SE_PRIVILEGE_ENABLED;

    /* The SACL */
    if (NT_SUCCESS(RtlGetSaclSecurityDescriptor(ExplicitDescriptor, &Present, &Sacl, &Defaulted)) && Present)
    {
        LabelOnly = (Sacl != NULL && Sacl->AceCount != 0);
        if (LabelOnly)
            SepInitAceCursor(&Cursor, Sacl);
        for (i = 0; LabelOnly && i < Sacl->AceCount; i++)
        {
            if (!SepNextAce(&Cursor, (PVOID *)&Ace) ||
                Ace->AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
            {
                LabelOnly = FALSE;
            }
        }
        Privilege.Privilege[0].Luid = SeSecurityPrivilege;
        if (!LabelOnly && !SePrivilegeCheck(&Privilege, SubjectContext, AccessMode))
            return STATUS_PRIVILEGE_NOT_HELD;
    }

    /* The owner */
    if (!NT_SUCCESS(RtlGetOwnerSecurityDescriptor(ExplicitDescriptor, &Owner, &Defaulted)) || !Owner)
        return STATUS_SUCCESS;

    return SepCheckOwnerSid(Owner, SubjectContext, AccessMode);
}

/**
 * @brief
 * Whether a caller may make a SID the owner of an object, as Windows 10
 * decides it when a registry key is created with an owner (oracle probe of
 * the registry ACL follow-up) or the owner of a key is set: the token's user
 * or one of its groups that has SE_GROUP_OWNER (not a deny-only one), or any
 * SID with SeRestorePrivilege enabled. SeTakeOwnershipPrivilege does not
 * help (it opens for WRITE_OWNER; it does not choose the owner). The primary
 * group is not checked. Kernel-mode callers are not checked. Windows Server
 * 2022 decides it the same way for every object type it was measured with,
 * on create and on set (see SepAssignSecurity).
 *
 * @param[in] Owner
 * The owner to be set (captured).
 *
 * @param[in] SubjectContext
 * The caller's subject context.
 *
 * @param[in] AccessMode
 * The mode the request came from.
 *
 * @return
 * STATUS_SUCCESS or STATUS_INVALID_OWNER.
 */
NTSTATUS
NTAPI
SepCheckOwnerSid(
    _In_ PSID Owner,
    _In_ PSECURITY_SUBJECT_CONTEXT SubjectContext,
    _In_ KPROCESSOR_MODE AccessMode)
{
    PRIVILEGE_SET Privilege;
    BOOLEAN Valid = FALSE;
    PTOKEN Token;
    ULONG i;

    PAGED_CODE();

    if (AccessMode == KernelMode)
        return STATUS_SUCCESS;

    Privilege.PrivilegeCount = 1;
    Privilege.Control = PRIVILEGE_SET_ALL_NECESSARY;
    Privilege.Privilege[0].Attributes = SE_PRIVILEGE_ENABLED;

    SeLockSubjectContext(SubjectContext);
    Token = SubjectContext->ClientToken ? SubjectContext->ClientToken : SubjectContext->PrimaryToken;
    if (Token)
    {
        for (i = 0; i < Token->UserAndGroupCount && !Valid; i++)
        {
            if (!RtlEqualSid(Token->UserAndGroups[i].Sid, Owner))
                continue;
            /* Index 0 is the user; nothing that is deny-only */
            Valid = !(Token->UserAndGroups[i].Attributes & SE_GROUP_USE_FOR_DENY_ONLY) &&
                    (i == 0 || (Token->UserAndGroups[i].Attributes & SE_GROUP_OWNER));
        }
    }
    SeUnlockSubjectContext(SubjectContext);
    if (Valid)
        return STATUS_SUCCESS;

    Privilege.Privilege[0].Luid = SeRestorePrivilege;
    if (SePrivilegeCheck(&Privilege, SubjectContext, AccessMode))
        return STATUS_SUCCESS;
    return STATUS_INVALID_OWNER;
}

/**
 * @brief
 * Assigns a security descriptor for a new object.
 *
 * @param[in] ParentDescriptor
 * A security descriptor of the parent object that is being
 * created.
 *
 * @param[in] ExplicitDescriptor
 * An explicit security descriptor that is applied to a new
 * object.
 *
 * @param[out] NewDescriptor
 * The new allocated security descriptor.
 *
 * @param[in] IsDirectoryObject
 * Set this to TRUE if the newly created object is a directory
 * object, otherwise set this to FALSE.
 *
 * @param[in] SubjectContext
 * Security subject context of the new object.
 *
 * @param[in] GenericMapping
 * Generic mapping of access mask rights.
 *
 * @param[in] PoolType
 * This parameter is unused.
 *
 * @return
 * See SeAssignSecurityEx.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
SeAssignSecurity(
    _In_opt_ PSECURITY_DESCRIPTOR ParentDescriptor,
    _In_opt_ PSECURITY_DESCRIPTOR ExplicitDescriptor,
    _Out_ PSECURITY_DESCRIPTOR *NewDescriptor,
    _In_ BOOLEAN IsDirectoryObject,
    _In_ PSECURITY_SUBJECT_CONTEXT SubjectContext,
    _In_ PGENERIC_MAPPING GenericMapping,
    _In_ POOL_TYPE PoolType)
{
    PAGED_CODE();

    return SeAssignSecurityEx(ParentDescriptor,
                              ExplicitDescriptor,
                              NewDescriptor,
                              NULL,
                              IsDirectoryObject,
                              0,
                              SubjectContext,
                              GenericMapping,
                              PoolType);
}

/**
 * @brief
 * Computes the quota size of a security descriptor.
 *
 * @param[in] SecurityDescriptor
 * A security descriptor.
 *
 * @param[out] QuotaInfoSize
 * The returned quota size of the given security descriptor to
 * the caller. The function may return 0 to this parameter if
 * the descriptor doesn't have a group or a discretionary
 * access control list (DACL) even.
 *
 * @return
 * Returns STATUS_SUCCESS if the quota size of a security
 * descriptor has been computed successfully. STATUS_UNKNOWN_REVISION
 * is returned if the security descriptor has an invalid revision.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
SeComputeQuotaInformationSize(
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _Out_ PULONG QuotaInfoSize)
{
    PSID Group;
    PACL Dacl;

    PAGED_CODE();

    *QuotaInfoSize = 0;

    /* Validate security descriptor revision */
    if (((PISECURITY_DESCRIPTOR)SecurityDescriptor)->Revision != SECURITY_DESCRIPTOR_REVISION1)
    {
        return STATUS_UNKNOWN_REVISION;
    }

    /* Get group and DACL, if any */
    Group = SepGetGroupFromDescriptor(SecurityDescriptor);
    Dacl = SepGetDaclFromDescriptor(SecurityDescriptor);

    /* Return SID length if any */
    if (Group != NULL)
    {
        *QuotaInfoSize = ALIGN_UP_BY(RtlLengthSid(Group), sizeof(ULONG));
    }

    /* Return DACL if any */
    if (Dacl != NULL)
    {
        *QuotaInfoSize += ALIGN_UP_BY(Dacl->AclSize, sizeof(ULONG));
    }

    return STATUS_SUCCESS;
}

/* EOF */
