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
