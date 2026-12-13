/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include "refs.h"

NTSTATUS RefsGetSecurity(REFS_VOLUME *Volume, const struct refs_record *Record,
                         PSECURITY_DESCRIPTOR *Result)
{
    SECURITY_DESCRIPTOR Absolute;
    ULONG AclBuffer[32];
    PACL Acl = (PACL)AclBuffer;
    ULONG Length = 0;
    NTSTATUS Status;
    u32 Bytes;
    int Error;
    *Result = NULL;
    if (Record->sec_hash || Record->sec_index)
    {
        Error = refs_security_get(Volume->Core, Record->sec_hash, Record->sec_index, NULL, 0, &Bytes);
        if (!Error)
        {
            Length = Bytes;
            *Result = refs_alloc(Length);
            if (!*Result)
                return STATUS_INSUFFICIENT_RESOURCES;
            Error = refs_security_get(Volume->Core, Record->sec_hash, Record->sec_index,
                                      *Result, Length, &Bytes);
            if (!Error && Length == Bytes &&
                RtlValidRelativeSecurityDescriptor(*Result, Length, OWNER_SECURITY_INFORMATION))
                return STATUS_SUCCESS;
            refs_free(*Result);
            *Result = NULL;
            return STATUS_INVALID_SECURITY_DESCR;
        }
        if (Error != -ENODATA && Error != -EOPNOTSUPP)
            return RefsStatus(Error);
    }
    RtlCreateAcl(Acl, sizeof(AclBuffer), ACL_REVISION);
    RtlAddAccessAllowedAce(Acl, ACL_REVISION, FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, SeExports->SeWorldSid);
    RtlCreateSecurityDescriptor(&Absolute, SECURITY_DESCRIPTOR_REVISION);
    RtlSetOwnerSecurityDescriptor(&Absolute, SeExports->SeAliasAdminsSid, FALSE);
    RtlSetGroupSecurityDescriptor(&Absolute, SeExports->SeLocalSystemSid, FALSE);
    RtlSetDaclSecurityDescriptor(&Absolute, TRUE, Acl, FALSE);
    RtlAbsoluteToSelfRelativeSD(&Absolute, NULL, &Length);
    *Result = refs_alloc(Length);
    if (!*Result)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = RtlAbsoluteToSelfRelativeSD(&Absolute, *Result, &Length);
    if (!NT_SUCCESS(Status))
    {
        refs_free(*Result);
        *Result = NULL;
    }
    return Status;
}

NTSTATUS RefsAccess(PIRP Irp, PIO_STACK_LOCATION Stack, PSECURITY_DESCRIPTOR Security, BOOLEAN Traverse)
{
    PACCESS_STATE State = Stack->Parameters.Create.SecurityContext->AccessState;
    ACCESS_MASK Desired, Granted, Previous;
    PPRIVILEGE_SET Used = NULL;
    NTSTATUS Status;
    BOOLEAN Allowed;
    if (!State || (Irp->RequestorMode == KernelMode && !(Stack->Flags & SL_FORCE_ACCESS_CHECK)) ||
        (Traverse && (State->Flags & TOKEN_HAS_TRAVERSE_PRIVILEGE)))
        return STATUS_SUCCESS;
    Previous = Traverse ? 0 : State->PreviouslyGrantedAccess;
    Desired = Traverse ? FILE_TRAVERSE : State->RemainingDesiredAccess;
    RtlMapGenericMask(&Desired, IoGetFileObjectGenericMapping());
    if (!(Desired & ~Previous))
        return STATUS_SUCCESS;
    SeLockSubjectContext(&State->SubjectSecurityContext);
    Allowed = SeAccessCheck(Security, &State->SubjectSecurityContext, TRUE, Desired, Previous,
                            &Used, IoGetFileObjectGenericMapping(), UserMode, &Granted, &Status);
    SeUnlockSubjectContext(&State->SubjectSecurityContext);
    if (Used)
    {
        if (Allowed)
            SeAppendPrivileges(State, Used);
        SeFreePrivileges(Used);
    }
    if (!Allowed)
        return NT_SUCCESS(Status) ? STATUS_ACCESS_DENIED : Status;
    if (!Traverse)
    {
        State->PreviouslyGrantedAccess |= Granted & ~REFS_WRITE_MASK;
        State->RemainingDesiredAccess &= ~(Granted | MAXIMUM_ALLOWED);
    }
    return STATUS_SUCCESS;
}

/*
 * The descriptor of a raw volume open: a self-relative copy of the volume device's own descriptor (ObGetObjectSecurity), never
 * one of this driver's, so the volume handle grants nothing the device does not (the I/O manager checked the open against
 * the same descriptor, IopParseDevice).  No descriptor on the device: the open is refused.
 */
NTSTATUS RefsDeviceSecurity(REFS_VOLUME *Volume, PSECURITY_DESCRIPTOR *Result)
{
    PSECURITY_DESCRIPTOR Device;
    BOOLEAN Allocated;
    ULONG Length = 0;
    NTSTATUS Status;
    *Result = NULL;
    Status = ObGetObjectSecurity(Volume->Vpb->RealDevice, &Device, &Allocated);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Device)
        return STATUS_ACCESS_DENIED;
    if (((PISECURITY_DESCRIPTOR)Device)->Control & SE_SELF_RELATIVE)
        Length = RtlLengthSecurityDescriptor(Device);
    else
        RtlAbsoluteToSelfRelativeSD(Device, NULL, &Length);
    *Result = Length ? refs_alloc(Length) : NULL;
    if (!*Result)
        Status = STATUS_INSUFFICIENT_RESOURCES;
    else if (((PISECURITY_DESCRIPTOR)Device)->Control & SE_SELF_RELATIVE)
    {
        RtlCopyMemory(*Result, Device, Length);
        Status = STATUS_SUCCESS;
    }
    else
        Status = RtlAbsoluteToSelfRelativeSD(Device, *Result, &Length);
    ObReleaseObjectSecurity(Device, Allocated);
    if (!NT_SUCCESS(Status))
    {
        refs_free(*Result);
        *Result = NULL;
    }
    return Status;
}

/*
 * Whether a raw volume open may lock, unlock and dismount the volume.  The rule is ntfsng's (nt/create.c, NgOpenVolume):
 * a kernel-mode open that is not checked; SeManageVolumePrivilege held and enabled; or the volume device's descriptor
 * granting the opener both FILE_READ_DATA and FILE_WRITE_DATA, whatever the handle was opened for.  fastfat accepts any
 * specific right other than traverse that the open was granted (acchksup.c, FatExplicitDeviceAccessGranted), and cdfs
 * checks nothing for lock and dismount; both are weaker than this rule (noted for the platform ticket on raw volume opens).
 */
BOOLEAN RefsManageVolume(REFS_VOLUME *Volume, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PACCESS_STATE State = Stack->Parameters.Create.SecurityContext->AccessState;
    PRIVILEGE_SET Privileges;
    PSECURITY_DESCRIPTOR Device;
    ACCESS_MASK Granted;
    BOOLEAN Allocated, Allowed;
    NTSTATUS Status;
    if (Irp->RequestorMode == KernelMode && !(Stack->Flags & SL_FORCE_ACCESS_CHECK))
        return TRUE;
    if (!State)
        return FALSE;
    Privileges.PrivilegeCount = 1;
    Privileges.Control = PRIVILEGE_SET_ALL_NECESSARY;
    Privileges.Privilege[0].Luid = SeExports->SeManageVolumePrivilege;
    Privileges.Privilege[0].Attributes = 0;
    if (SePrivilegeCheck(&Privileges, &State->SubjectSecurityContext, UserMode))
        return TRUE;
    if (!NT_SUCCESS(ObGetObjectSecurity(Volume->Vpb->RealDevice, &Device, &Allocated)) || !Device)
        return FALSE;
    SeLockSubjectContext(&State->SubjectSecurityContext);
    Allowed = SeAccessCheck(Device, &State->SubjectSecurityContext, TRUE, FILE_READ_DATA | FILE_WRITE_DATA, 0, NULL,
                            IoGetFileObjectGenericMapping(), UserMode, &Granted, &Status);
    SeUnlockSubjectContext(&State->SubjectSecurityContext);
    ObReleaseObjectSecurity(Device, Allocated);
    return Allowed;
}

NTSTATUS RefsQuerySecurity(REFS_FILE *File, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    ULONG Length = Stack->Parameters.QuerySecurity.Length;
    SECURITY_INFORMATION Info = Stack->Parameters.QuerySecurity.SecurityInformation;
    NTSTATUS Status;
    _SEH2_TRY
    {
        if (Irp->RequestorMode == UserMode)
            ProbeForWrite(Irp->UserBuffer, Length, 1);
        Status = SeQuerySecurityDescriptorInfo(&Info, Irp->UserBuffer, &Length, &File->Security);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (Status == STATUS_BUFFER_TOO_SMALL)
        Status = STATUS_BUFFER_OVERFLOW;
    if (NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW)
        Irp->IoStatus.Information = Length;
    return Status;
}
