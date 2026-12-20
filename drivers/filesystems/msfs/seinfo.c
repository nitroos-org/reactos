/*
 * PROJECT:     ReactOS Mailslot FileSystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Query and set the security descriptor of a mailslot
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "msfs.h"
#include <pseh/pseh2.h>

#define NDEBUG
#include <debug.h>

NTSTATUS DEFAULTAPI
MsfsQuerySecurity(PDEVICE_OBJECT DeviceObject,
                  PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PMSFS_DEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;
    PMSFS_FCB Fcb = IoStack->FileObject->FsContext;
    NTSTATUS Status;
    ULONG CallerLength, Needed = 0, Built = 0;
    SECURITY_INFORMATION Information;
    PVOID Answer = NULL;

    Irp->IoStatus.Information = 0;

    /* The caller's length and the information are read once */
    CallerLength = IoStack->Parameters.QuerySecurity.Length;
    Information = IoStack->Parameters.QuerySecurity.SecurityInformation;

    /*
     * The answer is built in a pool buffer while the mutex is held. The buffer of the request (Irp->UserBuffer) is either a
     * buffer of the object manager in kernel memory, or the buffer of a user mode caller that the system service probed
     * once; nothing maps it. It is written after the mutex is released.
     */
    KeLockMutex(&DeviceExtension->FcbListLock);
    if (Fcb == NULL || Fcb->SecurityDescriptor == NULL)
    {
        Status = STATUS_INVALID_DEVICE_REQUEST;
    }
    else
    {
        Status = SeQuerySecurityDescriptorInfo(&Information, NULL, &Needed, &Fcb->SecurityDescriptor);
        if (Status == STATUS_BUFFER_TOO_SMALL)
        {
            IoStack->Parameters.QuerySecurity.Length = Needed;
            if (CallerLength < Needed)
            {
                Irp->IoStatus.Information = Needed;
                Status = STATUS_BUFFER_OVERFLOW;
            }
            else
            {
                Answer = ExAllocatePoolWithTag(PagedPool, Needed, 'sFsM');
                if (Answer == NULL)
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                }
                else
                {
                    Built = Needed;
                    Status = SeQuerySecurityDescriptorInfo(&Information, Answer, &Built, &Fcb->SecurityDescriptor);
                    if (NT_SUCCESS(Status))
                    {
                        IoStack->Parameters.QuerySecurity.Length = Built;
                    }
                    else
                    {
                        ExFreePoolWithTag(Answer, 'sFsM');
                        Answer = NULL;
                    }
                }
            }
        }
    }
    KeUnlockMutex(&DeviceExtension->FcbListLock);

    /* The caller's buffer is written with no lock held, inside an exception frame */
    if (Answer != NULL)
    {
        _SEH2_TRY
        {
            RtlCopyMemory(Irp->UserBuffer, Answer, Built);
            Irp->IoStatus.Information = Built;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        ExFreePoolWithTag(Answer, 'sFsM');
    }

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

NTSTATUS DEFAULTAPI
MsfsSetSecurity(PDEVICE_OBJECT DeviceObject,
                PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PMSFS_DEVICE_EXTENSION DeviceExtension = DeviceObject->DeviceExtension;
    PMSFS_FCB Fcb = IoStack->FileObject->FsContext;
    PSECURITY_DESCRIPTOR Old, Temp, New;
    NTSTATUS Status;

    Irp->IoStatus.Information = 0;

    KeLockMutex(&DeviceExtension->FcbListLock);
    if (Fcb == NULL || Fcb->SecurityDescriptor == NULL)
    {
        Status = STATUS_INVALID_DEVICE_REQUEST;
    }
    else
    {
        Old = Temp = Fcb->SecurityDescriptor;
        Status = SeSetSecurityDescriptorInfo(NULL,
                                             &IoStack->Parameters.SetSecurity.SecurityInformation,
                                             IoStack->Parameters.SetSecurity.SecurityDescriptor,
                                             &Temp,
                                             PagedPool,
                                             IoGetFileObjectGenericMapping());
        if (NT_SUCCESS(Status))
        {
            Status = ObLogSecurityDescriptor(Temp, &New, 1);
            ExFreePoolWithTag(Temp, 0);
            if (NT_SUCCESS(Status))
            {
                Fcb->SecurityDescriptor = New;
                ObDereferenceSecurityDescriptor(Old, 1);
            }
        }
    }
    KeUnlockMutex(&DeviceExtension->FcbListLock);

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}
