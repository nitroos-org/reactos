/*
 * COPYRIGHT:  See COPYING in the top level directory
 * PROJECT:    ReactOS kernel
 * FILE:       drivers/filesystems/msfs/msfssup.c
 * PURPOSE:    Mailslot filesystem
 * PROGRAMMER: Nikita Pechenkin (n.pechenkin@mail.ru)
 */

/* INCLUDES ******************************************************************/
#include "msfs.h"

#define NDEBUG
#include <debug.h>

/*
 * The queue of reads that wait for a message, and their time limits.
 *
 * A read with a time limit carries an MSFS_DPC_CTX in DriverContext[0]. Everything
 * that happens to it happens under the queue lock of the mailslot:
 *
 * - MsfsInsertIrp puts the read into the queue and sets the timer, in one step.
 *   Nobody can find the read in the queue before its timer is set.
 * - MsfsRemoveIrp runs for every read that leaves the queue, whoever takes it out
 *   (a writer, the cancel routine, the cleanup of the handle, the timer). It parts the
 *   read from its context and stops the timer. A timer that was stopped never runs its
 *   routine, so the context is freed there. A timer that could not be stopped has
 *   expired: its routine runs, or will, and frees the context.
 * - MsfsTimeout, the routine of the timer, takes its read out of the queue if it is
 *   still there and completes it. A read that is in the queue only until its cancel
 *   routine gets the lock is parted from the context instead.
 *
 * So a context is freed once, by the one that the lock made its owner, and whoever
 * took a read out of the queue completes it without looking at a context.
 *
 * The routine of a timer needs the lock, which lives in the mailslot. The mailslot counts
 * the timers that were set and neither stopped nor finished (ArmedTimers), and MsfsClose
 * waits for that count to be zero before it frees the mailslot.
 */

/* FUNCTIONS *****************************************************************/

/* One timer less that can still use the mailslot; called with the queue lock held */
static VOID
MsfsTimerGone(PMSFS_FCB Fcb)
{
    ASSERT(Fcb->ArmedTimers != 0);

    if (--Fcb->ArmedTimers == 0)
        KeSetEvent(&Fcb->TimersIdle, IO_NO_INCREMENT, FALSE);
}

/*
 * A read is queued only if it has something to wait for; decided here, under the queue lock:
 *
 * - not after the cleanup of its handle (STATUS_CANCELLED): the cleanup marks the handle and
 *   empties the queue under this lock, so a read that comes later, or one that a writer took
 *   out and brings back, cannot stay behind in a queue that nobody empties again;
 * - not while a message is there (STATUS_RETRY, the caller reads again): a writer puts its
 *   message into the list first and looks for a waiting read afterwards, under this lock.
 *   Either the message is seen here, or the read is in the queue before the writer looks.
 */
NTSTATUS NTAPI
MsfsInsertIrp(PIO_CSQ Csq, PIRP Irp, PVOID InsertContext)
{
    PMSFS_FCB Fcb;
    PMSFS_CCB Ccb = InsertContext;
    PMSFS_DPC_CTX Context;
    BOOLEAN MessageWaits;

    Fcb = CONTAINING_RECORD(Csq, MSFS_FCB, CancelSafeQueue);

    if (Ccb->CleanedUp)
        return STATUS_CANCELLED;

    KeAcquireSpinLockAtDpcLevel(&Fcb->MessageListLock);
    MessageWaits = (Fcb->MessageCount > 0);
    KeReleaseSpinLockFromDpcLevel(&Fcb->MessageListLock);
    if (MessageWaits)
        return STATUS_RETRY;

    InsertTailList(&Fcb->PendingIrpQueue, &Irp->Tail.Overlay.ListEntry);

    Context = Irp->Tail.Overlay.DriverContext[0];
    if (Context != NULL)
    {
        Context->Irp = Irp;
        if (Fcb->ArmedTimers++ == 0)
            KeClearEvent(&Fcb->TimersIdle);
        KeSetTimer(&Context->Timer, Context->Timeout, &Context->Dpc);
    }

    return STATUS_SUCCESS;
}

VOID NTAPI
MsfsRemoveIrp(PIO_CSQ Csq, PIRP Irp)
{
    PMSFS_FCB Fcb;
    PMSFS_DPC_CTX Context;

    Fcb = CONTAINING_RECORD(Csq, MSFS_FCB, CancelSafeQueue);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);

    Context = Irp->Tail.Overlay.DriverContext[0];
    if (Context != NULL)
    {
        Irp->Tail.Overlay.DriverContext[0] = NULL;
        Context->Irp = NULL;

        if (KeCancelTimer(&Context->Timer))
        {
            /* Stopped before it expired: MsfsTimeout does not run for it */
            MsfsTimerGone(Fcb);
            ExFreePoolWithTag(Context, 'NFsM');
        }
        /* else MsfsTimeout runs, finds no read and frees the context */
    }
}

/* PeekContext: NULL for any read, else the context of the read that is wanted */
PIRP NTAPI
MsfsPeekNextIrp(PIO_CSQ Csq, PIRP Irp, PVOID PeekContext)
{
    PMSFS_FCB Fcb;
    PIRP NextIrp = NULL;
    PLIST_ENTRY NextEntry, ListHead;

    Fcb = CONTAINING_RECORD(Csq, MSFS_FCB, CancelSafeQueue);

    ListHead = &Fcb->PendingIrpQueue;

    if (Irp == NULL)
    {
        NextEntry = ListHead->Flink;
    }
    else
    {
        NextEntry = Irp->Tail.Overlay.ListEntry.Flink;
    }

    for (; NextEntry != ListHead; NextEntry = NextEntry->Flink)
    {
        NextIrp = CONTAINING_RECORD(NextEntry, IRP, Tail.Overlay.ListEntry);

        if (PeekContext == NULL ||
            NextIrp->Tail.Overlay.DriverContext[0] == PeekContext)
        {
            break;
        }

        NextIrp = NULL;
    }

    return NextIrp;
}

VOID NTAPI
MsfsAcquireLock(PIO_CSQ Csq, PKIRQL Irql)
{
    PMSFS_FCB Fcb;

    Fcb = CONTAINING_RECORD(Csq, MSFS_FCB, CancelSafeQueue);
    KeAcquireSpinLock(&Fcb->QueueLock, Irql);
}


VOID NTAPI
MsfsReleaseLock(PIO_CSQ Csq, KIRQL Irql)
{
    PMSFS_FCB Fcb;

    Fcb = CONTAINING_RECORD(Csq, MSFS_FCB, CancelSafeQueue);
    KeReleaseSpinLock(&Fcb->QueueLock, Irql);
}

VOID NTAPI
MsfsCompleteCanceledIrp(PIO_CSQ Csq, PIRP Irp)
{

    UNREFERENCED_PARAMETER(Csq);

    /* MsfsRemoveIrp has dealt with the time limit of the read */
    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

VOID NTAPI
MsfsTimeout(PKDPC Dpc,
            PVOID DeferredContext,
            PVOID SystemArgument1,
            PVOID SystemArgument2)
{
    PMSFS_DPC_CTX Context;
    PMSFS_FCB Fcb;
    PIRP Irp;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    Context = (PMSFS_DPC_CTX)DeferredContext;
    Fcb = Context->Fcb;

    /* The read of this time limit, if it still waits and is not being cancelled */
    Irp = IoCsqRemoveNextIrp(&Fcb->CancelSafeQueue, Context);

    KeAcquireSpinLockAtDpcLevel(&Fcb->QueueLock);
    if (Context->Irp != NULL)
    {
        /* The read is still in the queue and was not handed out: its cancel routine
         * waits for the lock. It must not find a context that is freed below */
        Context->Irp->Tail.Overlay.DriverContext[0] = NULL;
        Context->Irp = NULL;
    }
    MsfsTimerGone(Fcb);
    KeReleaseSpinLockFromDpcLevel(&Fcb->QueueLock);

    /* The mailslot is not used below this line */
    ExFreePoolWithTag(Context, 'NFsM');

    if (Irp != NULL)
    {
        Irp->IoStatus.Status = STATUS_IO_TIMEOUT;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
}

/* EOF */
