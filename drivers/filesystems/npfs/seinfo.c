/*
 * PROJECT:     ReactOS Named Pipe FileSystem
 * LICENSE:     BSD - See COPYING.ARM in the top level directory
 * FILE:        drivers/filesystems/npfs/seinfo.c
 * PURPOSE:     Pipes Security Information
 * PROGRAMMERS: ReactOS Portable Systems Group
 */

/* INCLUDES *******************************************************************/

#include "npfs.h"

// File ID number for NPFS bugchecking support
#define NPFS_BUGCHECK_FILE_ID   (NPFS_BUGCHECK_SEINFO)

/* FUNCTIONS ******************************************************************/

/*
 * The answer is built in a pool buffer while the Vcb is held. The buffer of the request (Irp->UserBuffer) is either a buffer of
 * the object manager in kernel memory, or the buffer of a user mode caller that the system service probed once; nothing maps
 * it. It is written by NpFsdQuerySecurityInfo after the Vcb is released.
 */
NTSTATUS
NTAPI
NpCommonQuerySecurityInfo(IN PDEVICE_OBJECT DeviceObject,
                          IN PIRP Irp,
                          OUT PVOID *Answer,
                          OUT PULONG AnswerLength)
{
    NODE_TYPE_CODE NodeTypeCode;
    PIO_STACK_LOCATION IoStack;
    NTSTATUS Status;
    PNP_FCB Fcb;
    PNP_CCB Ccb;
    ULONG NamedPipeEnd;
    ULONG CallerLength, Needed = 0, Built;
    SECURITY_INFORMATION Information;
    PVOID Buffer;
    PAGED_CODE();

    *Answer = NULL;
    *AnswerLength = 0;
    IoStack = IoGetCurrentIrpStackLocation(Irp);

    NodeTypeCode = NpDecodeFileObject(IoStack->FileObject,
                                      (PVOID*)&Fcb,
                                      &Ccb,
                                      &NamedPipeEnd);
    if (!NodeTypeCode) return STATUS_PIPE_DISCONNECTED;
    if (NodeTypeCode != NPFS_NTC_CCB) return STATUS_INVALID_PARAMETER;

    /* The caller's length and the information are read once */
    CallerLength = IoStack->Parameters.QuerySecurity.Length;
    Information = IoStack->Parameters.QuerySecurity.SecurityInformation;

    /* The length the answer needs */
    Status = SeQuerySecurityDescriptorInfo(&Information, NULL, &Needed, &Fcb->SecurityDescriptor);
    if (Status != STATUS_BUFFER_TOO_SMALL) return Status;

    IoStack->Parameters.QuerySecurity.Length = Needed;
    if (CallerLength < Needed)
    {
        Irp->IoStatus.Information = Needed;
        return STATUS_BUFFER_OVERFLOW;
    }

    Buffer = ExAllocatePoolWithTag(PagedPool, Needed, NPFS_GLOBAL_TAG);
    if (!Buffer) return STATUS_INSUFFICIENT_RESOURCES;

    Built = Needed;
    Status = SeQuerySecurityDescriptorInfo(&Information, Buffer, &Built, &Fcb->SecurityDescriptor);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Buffer, NPFS_GLOBAL_TAG);
        return Status;
    }

    IoStack->Parameters.QuerySecurity.Length = Built;
    *Answer = Buffer;
    *AnswerLength = Built;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NpCommonSetSecurityInfo(IN PDEVICE_OBJECT DeviceObject,
                        IN PIRP Irp)
{
    NODE_TYPE_CODE NodeTypeCode;
    PIO_STACK_LOCATION IoStack;
    NTSTATUS Status;
    PNP_FCB Fcb;
    PNP_CCB Ccb;
    ULONG NamedPipeEnd;
    PSECURITY_DESCRIPTOR OldSecurityDescriptor;
    PSECURITY_DESCRIPTOR TempSecurityDescriptor;
    PSECURITY_DESCRIPTOR NewSecurityDescriptor;
    PAGED_CODE();

    IoStack = IoGetCurrentIrpStackLocation(Irp);

    NodeTypeCode = NpDecodeFileObject(IoStack->FileObject,
                                      (PVOID*)&Fcb,
                                      &Ccb,
                                      &NamedPipeEnd);
    if (!NodeTypeCode) return STATUS_PIPE_DISCONNECTED;
    if (NodeTypeCode != NPFS_NTC_CCB) return STATUS_INVALID_PARAMETER;

    OldSecurityDescriptor = TempSecurityDescriptor = Fcb->SecurityDescriptor;
    Status = SeSetSecurityDescriptorInfo(NULL,
                                         &IoStack->Parameters.SetSecurity.SecurityInformation,
                                         IoStack->Parameters.SetSecurity.SecurityDescriptor,
                                         &TempSecurityDescriptor,
                                         PagedPool,
                                         IoGetFileObjectGenericMapping());
    if (!NT_SUCCESS(Status)) return Status;

    Status = ObLogSecurityDescriptor(TempSecurityDescriptor, &NewSecurityDescriptor, 1);
    ASSERT(TempSecurityDescriptor != OldSecurityDescriptor);
    ExFreePoolWithTag(TempSecurityDescriptor, 0);

    if (!NT_SUCCESS(Status)) return Status;

    Fcb->SecurityDescriptor = NewSecurityDescriptor;
    ObDereferenceSecurityDescriptor(OldSecurityDescriptor, 1);
    return Status;
}

NTSTATUS
NTAPI
NpFsdQuerySecurityInfo(IN PDEVICE_OBJECT DeviceObject,
                       IN PIRP Irp)
{
    NTSTATUS Status;
    PVOID Answer;
    ULONG AnswerLength;
    PAGED_CODE();

    FsRtlEnterFileSystem();
    NpAcquireExclusiveVcb();

    Status = NpCommonQuerySecurityInfo(DeviceObject, Irp, &Answer, &AnswerLength);

    NpReleaseVcb();
    FsRtlExitFileSystem();

    /* The caller's buffer is written with no lock held, inside an exception frame */
    if (Answer != NULL)
    {
        _SEH2_TRY
        {
            RtlCopyMemory(Irp->UserBuffer, Answer, AnswerLength);
            Irp->IoStatus.Information = AnswerLength;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        ExFreePoolWithTag(Answer, NPFS_GLOBAL_TAG);
    }

    if (Status != STATUS_PENDING)
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NAMED_PIPE_INCREMENT);
    }

    return Status;
}

NTSTATUS
NTAPI
NpFsdSetSecurityInfo(IN PDEVICE_OBJECT DeviceObject,
                     IN PIRP Irp)
{
    NTSTATUS Status;
    PAGED_CODE();

    FsRtlEnterFileSystem();
    NpAcquireExclusiveVcb();

    Status = NpCommonSetSecurityInfo(DeviceObject, Irp);

    NpReleaseVcb();
    FsRtlExitFileSystem();

    if (Status != STATUS_PENDING)
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NAMED_PIPE_INCREMENT);
    }

    return Status;
}

/* EOF */
