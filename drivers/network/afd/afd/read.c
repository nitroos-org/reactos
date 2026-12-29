/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * FILE:             drivers/net/afd/afd/read.c
 * PURPOSE:          Ancillary functions driver
 * PROGRAMMER:       Art Yerkes (ayerkes@speakeasy.net)
 * UPDATE HISTORY:
 * 20040708 Created
 */

#include "afd.h"
#include <nitrotdi.h>
#include <ndk/psfuncs.h>

ULONG AfdNonPagedWindowBudget = 0x2000000;
volatile LONG AfdNonPagedWindowBytes;

PVOID AfdAllocRecvWindow( PAFD_FCB FCB, UINT Size, PBOOLEAN NonPaged, PEPROCESS *QuotaProcess )
{
    PVOID Window;
    PEPROCESS Process = FCB->OwnerProcess;

    *NonPaged = FALSE;
    *QuotaProcess = NULL;

    if (Size != 0 && Size <= AFD_NONPAGED_WINDOW_MAX && !(FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) && Process)
    {
        /* Take the share of the budget first, then the quota; any refusal (or a failed allocation)
         * gives back what was taken and falls through to the paged window, the connect never fails for it */
        if (InterlockedExchangeAdd(&AfdNonPagedWindowBytes, (LONG)Size) + (LONG)Size <= (LONG)AfdNonPagedWindowBudget)
        {
            if (NT_SUCCESS(PsChargeProcessNonPagedPoolQuota(Process, Size)))
            {
                Window = ExAllocatePoolWithTag(NonPagedPool, Size, TAG_AFD_DATA_BUFFER);
                if (Window)
                {
                    ObReferenceObject(Process);
                    *NonPaged = TRUE;
                    *QuotaProcess = Process;
                    return Window;
                }
                PsReturnProcessNonPagedPoolQuota(Process, Size);
            }
        }
        InterlockedExchangeAdd(&AfdNonPagedWindowBytes, -(LONG)Size);
    }

    return ExAllocatePoolWithTag(PagedPool, Size, TAG_AFD_DATA_BUFFER);
}

VOID AfdFreeRecvWindow( PVOID Window, UINT Size, BOOLEAN NonPaged, PEPROCESS QuotaProcess )
{
    ExFreePoolWithTag(Window, TAG_AFD_DATA_BUFFER);

    if (NonPaged)
    {
        InterlockedExchangeAdd(&AfdNonPagedWindowBytes, -(LONG)Size);
        if (QuotaProcess)
        {
            PsReturnProcessNonPagedPoolQuota(QuotaProcess, Size);
            ObDereferenceObject(QuotaProcess);
        }
    }
}

/* The receive into the window goes on after the call that starts it: a reader that refills the window, or the thread
 * that connects or accepts, may end right after. It belongs to no thread (TdiReceiveUnowned), so the exit of that
 * thread does not cancel it (a cancelled receive ends the stream: TdiReceiveClosed); ReceiveComplete frees it */
NTSTATUS AfdTdiReceiveWindow( PAFD_FCB FCB, PCHAR Buffer, UINT Length )
{
    return TdiReceiveUnowned( &FCB->ReceiveIrp.InFlightRequest,
                              FCB->Connection.Object,
                              TDI_RECEIVE_NORMAL,
                              Buffer,
                              Length,
                              FCB->Recv.NonPaged,
                              ReceiveComplete,
                              FCB );
}

/* After shutdown(SD_RECEIVE) only the receives that were pending are served: the buffer is refilled
 * for them alone (ForPending), when the data that arrived did not satisfy them all */
static VOID RefillSocketBufferEx( PAFD_FCB FCB, BOOLEAN ForPending )
{
    /* Make sure nothing's in flight first */
    if (FCB->ReceiveIrp.InFlightRequest) return;

    /* A receive that finished inside the call that started it waits for the loop of ReceiveComplete: it
     * refills when it has been handled, and only one can be waiting */
    if (FCB->RecvDeferred) return;

    /* Now ensure that receive is still allowed */
    if (FCB->TdiReceiveClosed) return;

    if (FCB->ReceiveShutdown && !ForPending) return;

    /* Check if the buffer is full */
    if (FCB->Recv.Content == FCB->Recv.Size)
    {
        /* If there are bytes used, we can solve this problem */
        if (FCB->Recv.BytesUsed != 0)
        {
            /* Reposition the unused portion to the beginning of the receive window */
            RtlMoveMemory(FCB->Recv.Window,
                          FCB->Recv.Window + FCB->Recv.BytesUsed,
                          FCB->Recv.Content - FCB->Recv.BytesUsed);

            FCB->Recv.Content -= FCB->Recv.BytesUsed;
            FCB->Recv.BytesUsed = 0;
        }
        else
        {
            /* No space in the buffer to receive */
            return;
        }
    }

    AFD_DbgPrint(MID_TRACE,("Replenishing buffer\n"));

    AfdTdiReceiveWindow( FCB,
                         FCB->Recv.Window + FCB->Recv.Content,
                         FCB->Recv.Size - FCB->Recv.Content );
}

static VOID RefillSocketBuffer( PAFD_FCB FCB )
{
    RefillSocketBufferEx( FCB, FALSE );
}

static VOID HandleReceiveComplete( PAFD_FCB FCB, NTSTATUS Status, ULONG_PTR Information )
{
    /* An aborted connection keeps its status; the transport flushing the receive changes nothing */
    if (FCB->ConnectionAborted)
        return;

    FCB->LastReceiveStatus = Status;

    /* The stream bytes the transport has handed over: the position of an urgent byte is counted in them */
    if (Status == STATUS_SUCCESS)
        FCB->RecvDelivered += (ULONG)Information;

    /* We got closed while the receive was in progress */
    if (FCB->TdiReceiveClosed)
    {
        /* Data that arrives after shutdown(SD_RECEIVE) with no receive pending resets the connection,
           as on Windows; after the peer's end or a failure it is discarded */
        if (FCB->LocalReceiveShutdown && Status == STATUS_SUCCESS && Information != 0)
            AfdAbortConnection(FCB);
    }
    /* Receive successful */
    else if (Status == STATUS_SUCCESS)
    {
        FCB->Recv.Content += Information;
        ASSERT(FCB->Recv.Content <= FCB->Recv.Size);

        /* Check for graceful closure */
        if (Information == 0)
        {
            /* Receive is closed */
            FCB->TdiReceiveClosed = TRUE;
        }
        else
        {
            /* Issue another receive IRP to keep the buffer well stocked */
            RefillSocketBuffer(FCB);
        }
    }
    /* Receive failed with no data (unexpected closure) */
    else
    {
        /* A reset discards the data not read yet, as on Windows; other failures keep it */
        if (Status == STATUS_CONNECTION_RESET)
        {
            FCB->Recv.Content = 0;
            FCB->Recv.BytesUsed = 0;
            AfdOobDiscardInline(FCB);
        }
        FCB->TdiReceiveClosed = TRUE;
    }
}

/* A stream socket starts with the small buffer (AfdReceiveWindowSize: thousands of sockets stay cheap) and gets one of
 * up to Want bytes once a reader proves to need it. Only when nothing is left in it and no receive is in flight
 * (the transport holds the buffer by raw pointer): the socket state lock is held. A failed allocation keeps the
 * buffer it has */
static VOID GrowReceiveWindow( PAFD_FCB FCB, UINT Want )
{
    PVOID Window;
    BOOLEAN NonPaged;
    PEPROCESS QuotaProcess;

    if (Want <= FCB->Recv.Size || !FCB->Recv.Window ||
        (FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) ||
        FCB->ReceiveIrp.InFlightRequest || FCB->RecvDeferred || FCB->TdiReceiveClosed ||
        FCB->Recv.Content != FCB->Recv.BytesUsed)
        return;

    Window = AfdAllocRecvWindow(FCB, Want, &NonPaged, &QuotaProcess);
    if (!Window)
        return;

    AfdFreeRecvWindow(FCB->Recv.Window, FCB->Recv.Size, FCB->Recv.NonPaged, FCB->Recv.QuotaProcess);
    FCB->Recv.Window = Window;
    FCB->Recv.Size = Want;
    FCB->Recv.NonPaged = NonPaged;
    FCB->Recv.QuotaProcess = QuotaProcess;
    FCB->Recv.Content = 0;
    FCB->Recv.BytesUsed = 0;
}

/* The bytes a read finds: what the window holds, and with SO_OOBINLINE the urgent bytes put back into the stream that
 * the stream has reached (the transport has handed over every byte before them) */
ULONG AfdRecvUnread( PAFD_FCB FCB ) {
    ULONG Count = FCB->Recv.Content - FCB->Recv.BytesUsed, i;

    if (FCB->OobInline)
    {
        for (i = 0; i < FCB->OobCount && (LONG)(FCB->OobQueue[i].Pos - FCB->RecvDelivered) <= 0; i++)
            Count++;
    }
    return Count;
}

static BOOLEAN CantReadMore( PAFD_FCB FCB ) {
    UINT BytesAvailable = AfdRecvUnread(FCB);

    return !BytesAvailable && FCB->TdiReceiveClosed;
}

/* Where the next byte for the caller goes: the buffer of the request and the offset in it */
typedef struct _RECV_CURSOR {
    UINT Index;
    UINT Offset;
} RECV_CURSOR;

/* Copies Len bytes of Source into the caller's buffers from the cursor on, as far as they hold them: the bytes copied */
static UINT CopyToRecvBuffers( PAFD_RECV_INFO RecvReq,
                               RECV_CURSOR *Cursor,
                               const UCHAR *Source,
                               UINT Len ) {
    UINT Total = 0, BytesToCopy;
    PAFD_MAPBUF Map = (PAFD_MAPBUF)(RecvReq->BufferArray + RecvReq->BufferCount);

    while( RecvReq->BufferArray &&
           Len &&
           Cursor->Index < RecvReq->BufferCount ) {
        UINT i = Cursor->Index;
        UINT Room = RecvReq->BufferArray[i].len - Cursor->Offset;

        BytesToCopy = MIN( Room, Len );

        if( Map[i].Mdl ) {
            Map[i].BufferAddress = MmMapLockedPages( Map[i].Mdl, KernelMode );

            AFD_DbgPrint(MID_TRACE,("Buffer %u: %p:%u\n",
                                    i,
                                    Map[i].BufferAddress,
                                    BytesToCopy));

            RtlCopyMemory( (PCHAR)Map[i].BufferAddress + Cursor->Offset,
                           Source,
                           BytesToCopy );

            MmUnmapLockedPages( Map[i].BufferAddress, Map[i].Mdl );

            Total += BytesToCopy;
            Source += BytesToCopy;
            Len -= BytesToCopy;
        }

        /* the buffer is full (or has no pages to copy to): the next one */
        if( BytesToCopy == Room || !Map[i].Mdl ) {
            Cursor->Index++;
            Cursor->Offset = 0;
        } else {
            Cursor->Offset += BytesToCopy;
        }
    }

    return Total;
}

/* Copies what the window holds (from the first byte not used yet) into the caller's buffers from the cursor on. With
 * SO_OOBINLINE the urgent bytes that were taken out of the stream before the option was set go back into it where they
 * were (OobQueue: the number of stream bytes before each of them). A peek leaves the bytes in the window and the urgent
 * bytes in the queue, so it only ever copies the window once. Returns the bytes copied. */
static UINT CopyWindowToRecvBuffers( PAFD_FCB FCB,
                                     PAFD_RECV_INFO RecvReq,
                                     RECV_CURSOR *Cursor ) {
    UINT FcbBytesCopied = FCB->Recv.BytesUsed,
        BytesAvailable = FCB->Recv.Content - FCB->Recv.BytesUsed,
        Total = 0, Copied, Run, Taken = 0;
    BOOLEAN Peek = (RecvReq->TdiFlags & TDI_RECEIVE_PEEK) != 0;
    /* The position in the stream of the next byte of the window */
    ULONG Consumed = FCB->RecvDelivered - BytesAvailable;

    while( RecvReq->BufferArray &&
           Cursor->Index < RecvReq->BufferCount ) {
        if( FCB->OobInline && Taken < FCB->OobCount ) {
            LONG Gap = (LONG)(FCB->OobQueue[Taken].Pos - Consumed);

            if( Gap <= 0 ) {
                /* Every byte before it is read: it is the next one */
                UCHAR Byte = FCB->OobQueue[Taken].Byte;

                if( !CopyToRecvBuffers( RecvReq, Cursor, &Byte, 1 ) )
                    break;
                Total++;
                Taken++;
                continue;
            }
            Run = MIN( BytesAvailable, (UINT)Gap );
        } else {
            Run = BytesAvailable;
        }

        if( !Run )
            break;
        Copied = CopyToRecvBuffers( RecvReq, Cursor, (const UCHAR *)(FCB->Recv.Window + FcbBytesCopied), Run );
        if( !Copied )
            break;

        Total += Copied;
        FcbBytesCopied += Copied;
        BytesAvailable -= Copied;
        Consumed += Copied;

        if( !Peek )
            FCB->Recv.BytesUsed += Copied;
    }

    if( Taken && !Peek ) {
        FCB->OobCount -= Taken;
        if( FCB->OobCount )
            RtlMoveMemory( FCB->OobQueue, FCB->OobQueue + Taken, FCB->OobCount * sizeof(FCB->OobQueue[0]) );
    }

    return Total;
}

static NTSTATUS TryToSatisfyRecvRequestFromBuffer( PAFD_FCB FCB,
                                                   PAFD_RECV_INFO RecvReq,
                                                   PUINT TotalBytesCopied ) {
    UINT i, BytesAvailable = AfdRecvUnread(FCB);
    RECV_CURSOR Cursor = { 0, 0 };
    *TotalBytesCopied = 0;


    AFD_DbgPrint(MID_TRACE,("Called, BytesAvailable = %u\n", BytesAvailable));

    if( CantReadMore(FCB) ) return STATUS_SUCCESS;
    if( !BytesAvailable ) return STATUS_PENDING;

    AFD_DbgPrint(MID_TRACE,("Buffer Count: %u @ %p\n",
                            RecvReq->BufferCount,
                            RecvReq->BufferArray));
    *TotalBytesCopied = CopyWindowToRecvBuffers( FCB, RecvReq, &Cursor );

    /* A reader that takes the whole buffer and asked for more is reading faster than the buffer holds: let a recv
       return what it asks for, as on Windows (measured: a 64K recv returns 64K when that much is queued) */
    if (!(RecvReq->TdiFlags & TDI_RECEIVE_PEEK) && *TotalBytesCopied == FCB->Recv.Size)
    {
        UINT Capacity = 0, OldSize = FCB->Recv.Size;

        for (i = 0; RecvReq->BufferArray && i < RecvReq->BufferCount; i++)
            Capacity += RecvReq->BufferArray[i].len;
        GrowReceiveWindow(FCB, min(Capacity, AFD_NONPAGED_WINDOW_MAX));

        if (FCB->Recv.Size != OldSize)
        {
            /* The data the transport had queued behind the first window arrives while the receive into the new one
               is started (the transport completes it inside the call): give that to this recv too, as Windows
               returns everything that is queued up to the buffer of the caller. Data that comes later is for the
               next recv. */
            RefillSocketBuffer(FCB);
            *TotalBytesCopied += CopyWindowToRecvBuffers( FCB, RecvReq, &Cursor );
        }
    }

    /* Issue another receive IRP to keep the buffer well stocked */
    RefillSocketBuffer(FCB);

    return STATUS_SUCCESS;
}

/* Completes the pending receives of a stream socket with STATUS_CONNECTION_ABORTED: its
 * connection is being aborted (closesocket with a zero linger time). The state lock is held. */
VOID AfdAbortPendingReceives( PAFD_FCB FCB ) {
    PLIST_ENTRY NextIrpEntry;
    PIRP NextIrp;
    PIO_STACK_LOCATION NextIrpSp;
    PAFD_RECV_INFO RecvReq;

    while( !IsListEmpty( &FCB->PendingIrpList[FUNCTION_RECV] ) ) {
        NextIrpEntry = RemoveHeadList(&FCB->PendingIrpList[FUNCTION_RECV]);
        NextIrp = CONTAINING_RECORD(NextIrpEntry, IRP, Tail.Overlay.ListEntry);
        NextIrpSp = IoGetCurrentIrpStackLocation( NextIrp );
        RecvReq = GetLockedData(NextIrp, NextIrpSp);

        UnlockBuffers( RecvReq->BufferArray, RecvReq->BufferCount, FALSE );
        NextIrp->IoStatus.Status = STATUS_CONNECTION_ABORTED;
        NextIrp->IoStatus.Information = 0;
        if (AfdRequestLocked(NextIrp)) UnlockRequest( NextIrp, IoGetCurrentIrpStackLocation( NextIrp ) );
        AfdClearCancelRoutine(NextIrp);
        IoCompleteRequest( NextIrp, IO_NETWORK_INCREMENT );
    }
}

/* shutdown(SD_RECEIVE) with receives pending leaves them pending, as on Windows: they complete with the data
 * that arrives later, with the end or the reset of the connection, or are cancelled. When none is left the
 * shutdown takes effect, as it does at once for a socket without a pending receive. The state lock is held. */
VOID AfdCompleteReceiveShutdown( PAFD_FCB FCB ) {
    if( !FCB->ReceiveShutdown || !IsListEmpty( &FCB->PendingIrpList[FUNCTION_RECV] ) ) return;

    FCB->ReceiveShutdown = FALSE;
    FCB->ShutdownBoth = FALSE;
    if( !FCB->TdiReceiveClosed ) {
        FCB->TdiReceiveClosed = TRUE;
        FCB->LocalReceiveShutdown = TRUE;
        FCB->LastReceiveStatus = STATUS_SUCCESS;
    }

    /* Discard what has not been read */
    FCB->Recv.Content = 0;
    FCB->Recv.BytesUsed = 0;
    AfdOobDiscardInline(FCB);
    FCB->PollState &= ~AFD_EVENT_RECEIVE;

    /* The receive in flight, if any, ends by itself and its data is discarded (see AfdDisconnect) */
    if( FCB->ReceiveIrp.InFlightRequest && (FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) )
        IoCancelIrp( FCB->ReceiveIrp.InFlightRequest );
}

/* The urgent bytes the socket keeps for its reader are in an array that grows (up to AFD_OOB_MAX: the oldest goes
 * when more arrive). The socket state lock is held */
static VOID
AfdOobAdd(PAFD_FCB FCB, const NITRO_OOB_ENTRY *Entry)
{
    if (FCB->OobCount == FCB->OobCapacity)
    {
        PNITRO_OOB_ENTRY Larger = NULL;
        ULONG Capacity = FCB->OobCapacity ? FCB->OobCapacity * 2 : 2 * AFD_OOB_BATCH;

        if (Capacity > AFD_OOB_MAX)
            Capacity = AFD_OOB_MAX;
        if (Capacity > FCB->OobCapacity)
            Larger = ExAllocatePoolWithTag(NonPagedPool, Capacity * sizeof(*Larger), TAG_AFD_OOB_QUEUE);

        if (Larger)
        {
            if (FCB->OobCount)
                RtlCopyMemory(Larger, FCB->OobQueue, FCB->OobCount * sizeof(*Larger));
            if (FCB->OobQueue)
                ExFreePoolWithTag(FCB->OobQueue, TAG_AFD_OOB_QUEUE);
            FCB->OobQueue = Larger;
            FCB->OobCapacity = Capacity;
        }
        else if (FCB->OobCount == 0)
        {
            /* No room at all: this one is lost */
            return;
        }
        else
        {
            /* The oldest goes */
            FCB->OobCount--;
            RtlMoveMemory(FCB->OobQueue, FCB->OobQueue + 1, FCB->OobCount * sizeof(*FCB->OobQueue));
        }
    }

    FCB->OobQueue[FCB->OobCount++] = *Entry;
}

VOID
AfdOobFree(PAFD_FCB FCB)
{
    if (FCB->OobQueue)
        ExFreePoolWithTag(FCB->OobQueue, TAG_AFD_OOB_QUEUE);
    FCB->OobQueue = NULL;
    FCB->OobCount = 0;
    FCB->OobCapacity = 0;
}

/* The stream is discarded (a reset, an abort, shutdown of the receive side): with SO_OOBINLINE the urgent bytes that wait
 * in the queue are part of it and go too (else a read after a reset would return one of them). Without the option they
 * stay for recv(MSG_OOB). The socket state lock is held */
VOID
AfdOobDiscardInline(PAFD_FCB FCB)
{
    if (FCB->OobInline)
        FCB->OobCount = 0;
}

/* The oldest urgent byte goes to the first buffer of the request that has room (a peek leaves it in the queue). The
 * socket state lock is held and the buffers are locked. *Copied is 1, or 0 when no buffer has room */
static NTSTATUS
AfdStoreUrgent(PAFD_FCB FCB, PAFD_RECV_INFO RecvReq, PUINT Copied)
{
    PAFD_MAPBUF Map = (PAFD_MAPBUF)(RecvReq->BufferArray + RecvReq->BufferCount);
    UINT i;

    *Copied = 0;

    for (i = 0; i < RecvReq->BufferCount; i++)
    {
        PVOID Mapped;

        if (RecvReq->BufferArray[i].len == 0 || Map[i].Mdl == NULL)
            continue;

        Mapped = MmMapLockedPagesSpecifyCache(Map[i].Mdl, KernelMode, MmCached, NULL, FALSE, NormalPagePriority);
        if (Mapped == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;
        *(PUCHAR)Mapped = FCB->OobQueue[0].Byte;
        MmUnmapLockedPages(Mapped, Map[i].Mdl);

        if (!(RecvReq->TdiFlags & TDI_RECEIVE_PEEK))
        {
            FCB->OobCount--;
            if (FCB->OobCount)
                RtlMoveMemory(FCB->OobQueue, FCB->OobQueue + 1, FCB->OobCount * sizeof(*FCB->OobQueue));
            if (FCB->OobCount == 0)
                FCB->PollState &= ~AFD_EVENT_OOB_RECEIVE;
        }
        *Copied = 1;
        return STATUS_SUCCESS;
    }

    return STATUS_SUCCESS;
}

/* A recv(MSG_OOB) of a socket that does not keep urgent data inline waits for urgent data (as on Windows): the pending
 * receives of that kind take the urgent bytes that have come, one each, in order. The socket state lock is held */
static VOID
AfdCompleteUrgentWaiters(PAFD_FCB FCB, PIRP Irp, PNTSTATUS RetStatus)
{
    PLIST_ENTRY Entry, Next;

    if (FCB->OobInline)
        return;

    for (Entry = FCB->PendingIrpList[FUNCTION_RECV].Flink;
         Entry != &FCB->PendingIrpList[FUNCTION_RECV] && FCB->OobCount != 0;
         Entry = Next)
    {
        PIRP NextIrp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        PIO_STACK_LOCATION NextIrpSp = IoGetCurrentIrpStackLocation(NextIrp);
        PAFD_RECV_INFO RecvReq = GetLockedData(NextIrp, NextIrpSp);
        NTSTATUS Status;
        UINT Copied;

        Next = Entry->Flink;
        if (!(RecvReq->TdiFlags & TDI_RECEIVE_EXPEDITED))
            continue;

        RemoveEntryList(Entry);
        Status = AfdStoreUrgent(FCB, RecvReq, &Copied);
        UnlockBuffers(RecvReq->BufferArray, RecvReq->BufferCount, FALSE);
        NextIrp->IoStatus.Status = Status;
        NextIrp->IoStatus.Information = Copied;
        if (NextIrp == Irp)
            *RetStatus = Status;
        if (AfdRequestLocked(NextIrp)) UnlockRequest(NextIrp, IoGetCurrentIrpStackLocation(NextIrp));
        AfdClearCancelRoutine(NextIrp);
        IoCompleteRequest(NextIrp, IO_NETWORK_INCREMENT);
    }
}

/* Whether a pending receive waits for the stream (one that waits for urgent data does not read it) */
static BOOLEAN AfdHasStreamReceiver( PAFD_FCB FCB ) {
    PLIST_ENTRY Entry;

    for( Entry = FCB->PendingIrpList[FUNCTION_RECV].Flink;
         Entry != &FCB->PendingIrpList[FUNCTION_RECV];
         Entry = Entry->Flink ) {
        PIRP PendingIrp = CONTAINING_RECORD( Entry, IRP, Tail.Overlay.ListEntry );
        PAFD_RECV_INFO PendingReq = GetLockedData( PendingIrp, IoGetCurrentIrpStackLocation( PendingIrp ) );

        if( !(PendingReq->TdiFlags & TDI_RECEIVE_EXPEDITED) || FCB->OobInline )
            return TRUE;
    }
    return FALSE;
}

static NTSTATUS ReceiveActivity( PAFD_FCB FCB, PIRP Irp ) {
    PLIST_ENTRY NextIrpEntry;
    PIRP NextIrp;
    PIO_STACK_LOCATION NextIrpSp;
    PAFD_RECV_INFO RecvReq;
    UINT TotalBytesCopied = 0;
    NTSTATUS Status = STATUS_SUCCESS, RetStatus = STATUS_PENDING;
    LIST_ENTRY Waiting;

    InitializeListHead( &Waiting );

    AFD_DbgPrint(MID_TRACE,("%p %p\n", FCB, Irp));

    /* Urgent data for the receives that wait for it comes first */
    AfdCompleteUrgentWaiters( FCB, Irp, &RetStatus );

    AFD_DbgPrint(MID_TRACE,("FCB %p Receive data waiting %u\n",
                            FCB, FCB->Recv.Content));

    /* An AcceptEx that received initial data leaves no receive in flight. Only for
     * completions: a receive completed inline would complete a request queued by
     * the caller behind its back */
    if (Irp == NULL && FCB->SharedData.State == SOCKET_STATE_CONNECTED)
        RefillSocketBuffer(FCB);

    if( CantReadMore( FCB ) ) {
        /* Success here means that we got an EOF.  Complete a pending read
         * with zero bytes if we haven't yet overread, then kill the others.
         */
        while( !IsListEmpty( &FCB->PendingIrpList[FUNCTION_RECV] ) ) {
            NextIrpEntry = RemoveHeadList(&FCB->PendingIrpList[FUNCTION_RECV]);
            NextIrp = CONTAINING_RECORD(NextIrpEntry, IRP, Tail.Overlay.ListEntry);
            NextIrpSp = IoGetCurrentIrpStackLocation( NextIrp );
            RecvReq = GetLockedData(NextIrp, NextIrpSp);

            AFD_DbgPrint(MID_TRACE,("Completing recv %p (%u)\n", NextIrp,
                                    TotalBytesCopied));
            UnlockBuffers( RecvReq->BufferArray,
                           RecvReq->BufferCount, FALSE );

            /* Unexpected disconnect by the remote host or graceful disconnect */
            Status = FCB->LastReceiveStatus;

            NextIrp->IoStatus.Status = Status;
            NextIrp->IoStatus.Information = 0;
            if( NextIrp == Irp ) RetStatus = Status;
            if (AfdRequestLocked(NextIrp)) UnlockRequest( NextIrp, IoGetCurrentIrpStackLocation( NextIrp ) );
            AfdClearCancelRoutine(NextIrp);
            IoCompleteRequest( NextIrp, IO_NETWORK_INCREMENT );
        }
    } else {
        /* Kick the user that receive would be possible now */
        /* XXX Not implemented yet */

        AFD_DbgPrint(MID_TRACE,("FCB %p Receive data waiting %u\n",
                                FCB, FCB->Recv.Content));
        /*OskitDumpBuffer( FCB->Recv.Window, FCB->Recv.Content );*/

        /* Try to clear some requests */
        while( !IsListEmpty( &FCB->PendingIrpList[FUNCTION_RECV] ) ) {
            NextIrpEntry = RemoveHeadList(&FCB->PendingIrpList[FUNCTION_RECV]);
            NextIrp = CONTAINING_RECORD(NextIrpEntry, IRP, Tail.Overlay.ListEntry);
            NextIrpSp = IoGetCurrentIrpStackLocation( NextIrp );
            RecvReq = GetLockedData(NextIrp, NextIrpSp);

            AFD_DbgPrint(MID_TRACE,("RecvReq @ %p\n", RecvReq));

            /* A recv(MSG_OOB) that waits for urgent data takes nothing from the stream */
            if( (RecvReq->TdiFlags & TDI_RECEIVE_EXPEDITED) && !FCB->OobInline ) {
                InsertTailList( &Waiting, &NextIrp->Tail.Overlay.ListEntry );
                continue;
            }

            Status = TryToSatisfyRecvRequestFromBuffer
            ( FCB, RecvReq, &TotalBytesCopied );

            if( Status == STATUS_PENDING ) {
                AFD_DbgPrint(MID_TRACE,("Ran out of data for %p\n", NextIrp));
                InsertHeadList(&FCB->PendingIrpList[FUNCTION_RECV],
                               &NextIrp->Tail.Overlay.ListEntry);
                break;
            } else {
                AFD_DbgPrint(MID_TRACE,("Completing recv %p (%u)\n", NextIrp,
                                        TotalBytesCopied));
                UnlockBuffers( RecvReq->BufferArray,
                               RecvReq->BufferCount, FALSE );
                NextIrp->IoStatus.Status = Status;
                NextIrp->IoStatus.Information = TotalBytesCopied;
                if( NextIrp == Irp ) {
                    RetStatus = Status;
                }
                if (AfdRequestLocked(NextIrp)) UnlockRequest( NextIrp, IoGetCurrentIrpStackLocation( NextIrp ) );
                AfdClearCancelRoutine(NextIrp);
                IoCompleteRequest( NextIrp, IO_NETWORK_INCREMENT );
            }
        }

        /* The receives that wait for urgent data stay where they were, before the ones behind them */
        while( !IsListEmpty( &Waiting ) ) {
            NextIrpEntry = RemoveTailList( &Waiting );
            InsertHeadList( &FCB->PendingIrpList[FUNCTION_RECV], NextIrpEntry );
        }
    }

    if( AfdRecvUnread(FCB) &&
        !AfdHasStreamReceiver(FCB) ) {
        FCB->PollState |= AFD_EVENT_RECEIVE;
        FCB->PollStatus[FD_READ_BIT] = STATUS_SUCCESS;
        PollReeval( FCB->DeviceExt, FCB->FileObject );
    }
    else if (!FCB->ConnectionAborted)
    {
        FCB->PollState &= ~AFD_EVENT_RECEIVE;
    }

    /* Signal FD_CLOSE when the socket can't receive any more (the peer's end or a failure), also while data it
     * delivered before is still unread: Windows reports FD_READ and FD_CLOSE at once (measured on Windows Server 2022).
     * A graceful end is a disconnect; a failure (a reset) is an abort, which polls as POLLHUP|POLLERR. */
    if (FCB->TdiReceiveClosed)
    {
        if (FCB->LastReceiveStatus == STATUS_SUCCESS)
        {
            FCB->PollState |= AFD_EVENT_DISCONNECT;
        }
        else
        {
            /* A failed connection is writable too (every send fails at once), also when a full send buffer had
             * cleared the state: select(write), FD_WRITE and POLLWRNORM report it, as on Windows (measured) */
            FCB->PollState |= AFD_EVENT_ABORT | AFD_EVENT_SEND;
            FCB->PollStatus[FD_WRITE_BIT] = STATUS_SUCCESS;
        }
        FCB->PollStatus[FD_CLOSE_BIT] = FCB->LastReceiveStatus;
        PollReeval(FCB->DeviceExt, FCB->FileObject);
    }

    /* The receives that shutdown(SD_RECEIVE) kept and the data did not satisfy wait for more */
    if( FCB->ReceiveShutdown && !IsListEmpty( &FCB->PendingIrpList[FUNCTION_RECV] ) )
        RefillSocketBufferEx( FCB, TRUE );

    AfdCompleteReceiveShutdown( FCB );

    AFD_DbgPrint(MID_TRACE,("RetStatus for irp %p is %x\n", Irp, RetStatus));

    return RetStatus;
}

NTSTATUS NTAPI
AcceptExReceiveComplete(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    PAFD_FCB FCB = (PAFD_FCB)Context;

    if (!SocketAcquireStateLock(FCB))
        return STATUS_FILE_CLOSED;

    ASSERT(FCB->ReceiveIrp.InFlightRequest == Irp);
    ASSERT(FCB->AcceptIrp != NULL);
    FCB->ReceiveIrp.InFlightRequest = NULL;

    /* The bytes the receive took are the first bytes of the stream */
    if (NT_SUCCESS(Irp->IoStatus.Status))
        FCB->RecvDelivered += (ULONG)Irp->IoStatus.Information;

    /* On a closed socket the AcceptEx request still completes with the receive's result */
    if (FCB->SharedData.State != SOCKET_STATE_CLOSED)
        FCB->SharedData.State = SOCKET_STATE_CONNECTED;

    /* Complete the AcceptEx IRP as the data has been received */
    MmUnlockPages((PMDL)FCB->AcceptIrp->Tail.Overlay.DriverContext[3]);
    IoFreeMdl((PMDL)FCB->AcceptIrp->Tail.Overlay.DriverContext[3]);
    FCB->AcceptIrp->IoStatus.Information = Irp->IoStatus.Information;
    FCB->AcceptIrp->IoStatus.Status = Irp->IoStatus.Status;
    if (AfdRequestLocked(FCB->AcceptIrp))
        UnlockRequest(FCB->AcceptIrp, IoGetCurrentIrpStackLocation(FCB->AcceptIrp));
    AfdClearCancelRoutine(FCB->AcceptIrp);
    IoCompleteRequest(FCB->AcceptIrp, IO_NETWORK_INCREMENT);
    FCB->AcceptIrp = NULL;

    /* Continue receive activity */
    if (FCB->SharedData.State != SOCKET_STATE_CLOSED)
        ReceiveActivity(FCB, NULL);

    SocketStateUnlock(FCB);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ReceiveComplete
( PDEVICE_OBJECT DeviceObject,
  PIRP Irp,
  PVOID Context ) {
    PAFD_FCB FCB = (PAFD_FCB)Context;
    PLIST_ENTRY NextIrpEntry;
    PIRP NextIrp;
    PAFD_RECV_INFO RecvReq;
    PIO_STACK_LOCATION NextIrpSp;
    NTSTATUS Status = Irp->IoStatus.Status;
    ULONG_PTR Bytes = Irp->IoStatus.Information;

    UNREFERENCED_PARAMETER(DeviceObject);

    AFD_DbgPrint(MID_TRACE,("Called\n"));

    /*
     * The request belongs to no thread (AfdTdiReceiveWindow): it is freed here, on every path, and the I/O manager is
     * told to leave it alone (STATUS_MORE_PROCESSING_REQUIRED). It is freed under the lock, after its slot is cleared:
     * AfdCloseSocket cancels what the slot names under the same lock, and a receive started below (the re-arm) is a
     * new request
     */
    if( !SocketAcquireStateLock( FCB ) )
    {
        AfdLeaveUnownedRequest(FCB ? &FCB->ReceiveIrp : NULL, Irp);
        return STATUS_MORE_PROCESSING_REQUIRED;
    }

    ASSERT(FCB->ReceiveIrp.InFlightRequest == Irp);
    FCB->ReceiveIrp.InFlightRequest = NULL;
    TdiFreeUnownedIrp(Irp);
    Irp = NULL;

    if( FCB->SharedData.State == SOCKET_STATE_CLOSED ) {
        /* Cleanup our IRP queue because the FCB is being destroyed */
        while( !IsListEmpty( &FCB->PendingIrpList[FUNCTION_RECV] ) ) {
            NextIrpEntry = RemoveHeadList(&FCB->PendingIrpList[FUNCTION_RECV]);
            NextIrp = CONTAINING_RECORD(NextIrpEntry, IRP, Tail.Overlay.ListEntry);
            NextIrpSp = IoGetCurrentIrpStackLocation(NextIrp);
            RecvReq = GetLockedData(NextIrp, NextIrpSp);
            NextIrp->IoStatus.Status = STATUS_FILE_CLOSED;
            NextIrp->IoStatus.Information = 0;
            UnlockBuffers(RecvReq->BufferArray, RecvReq->BufferCount, FALSE);
            if (AfdRequestLocked(NextIrp)) UnlockRequest( NextIrp, IoGetCurrentIrpStackLocation( NextIrp ) );
            AfdClearCancelRoutine(NextIrp);
            IoCompleteRequest( NextIrp, IO_NETWORK_INCREMENT );
        }
        SocketStateUnlock( FCB );
        return STATUS_MORE_PROCESSING_REQUIRED;
    } else if( FCB->SharedData.State == SOCKET_STATE_LISTENING ) {
        AFD_DbgPrint(MIN_TRACE,("!!! LISTENER GOT A RECEIVE COMPLETE !!!\n"));
        SocketStateUnlock( FCB );
        return STATUS_MORE_PROCESSING_REQUIRED;
    }

    if( FCB->RecvCompleteActive ) {
        /* The transport finished a receive inside the receive that an outer call of this routine starts
         * (it had data queued): leave it to that call, which loops. The refill of every 8K of a queue of
         * megabytes would otherwise nest, one transport call and one completion each, until the kernel
         * stack is gone */
        FCB->RecvDeferred = TRUE;
        FCB->RecvDeferredStatus = Status;
        FCB->RecvDeferredBytes = Bytes;
        SocketStateUnlock( FCB );
        return STATUS_MORE_PROCESSING_REQUIRED;
    }

    FCB->RecvCompleteActive = TRUE;
    for(;;) {
        FCB->RecvDeferred = FALSE;
        HandleReceiveComplete( FCB, Status, Bytes );
        ReceiveActivity( FCB, NULL );
        if( !FCB->RecvDeferred )
            break;
        Status = FCB->RecvDeferredStatus;
        Bytes = FCB->RecvDeferredBytes;
    }
    FCB->RecvCompleteActive = FALSE;

    SocketStateUnlock( FCB );

    return STATUS_MORE_PROCESSING_REQUIRED;
}

static IO_WORKITEM_ROUTINE RelaunchPacketReceiveWorker;

/* The flags of a datagram socket's receive: a UDP socket that reports port unreachable (SIO_UDP_CONNRESET on, the
   default) asks the transport for it (nitrotdi.h). bind.c too */
USHORT
AfdDatagramReceiveFlags(PAFD_FCB FCB)
{
    return FCB->NoPortUnreachable ? 0 : TDI_RECEIVE_NITRO_PORT_UNREACHABLE;
}

/* Datagrams of no data that one datagram socket keeps waiting for a read */
#define AFD_MAX_QUEUED_EMPTY_DATAGRAMS 1024

/* Called with the socket state lock held */
static VOID
RelaunchPacketReceive(PAFD_FCB FCB)
{
    /* Nothing to do while a receive is in flight or about to be started, the
     * socket is closing or shut down for receiving, or the stored datagrams
     * still fill the receive window */
    if (FCB->ReceiveIrp.InFlightRequest ||
        FCB->RecvRelaunchQueued ||
        FCB->SharedData.State == SOCKET_STATE_CLOSED ||
        FCB->TdiReceiveClosed ||
        !FCB->AddressFile.Object ||
        FCB->Recv.Content >= FCB->Recv.Size)
    {
        return;
    }

    /* The receive IRP belongs to the thread that builds it and is cancelled
     * when that thread exits, so an application thread hands the start over
     * to a system worker thread. The work item is allocated at bind, so this
     * cannot fail */
    if (!PsIsSystemThread(PsGetCurrentThread()))
    {
        if (FCB->RecvRelaunchWorkItem)
        {
            FCB->RecvRelaunchQueued = TRUE;
            /* Keeps the FCB until the worker has run */
            ObReferenceObject(FCB->FileObject);
            IoQueueWorkItem(FCB->RecvRelaunchWorkItem,
                            RelaunchPacketReceiveWorker,
                            DelayedWorkQueue,
                            FCB);
        }
        return;
    }

    TdiReceiveDatagram(&FCB->ReceiveIrp.InFlightRequest,
                       FCB->AddressFile.Object,
                       AfdDatagramReceiveFlags(FCB),
                       FCB->Recv.Window,
                       FCB->Recv.Size,
                       FCB->AddressFrom,
                       PacketSocketRecvComplete,
                       FCB);
}

static
VOID
NTAPI
RelaunchPacketReceiveWorker(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    PAFD_FCB FCB = Context;
    PFILE_OBJECT FileObject = FCB->FileObject;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (SocketAcquireStateLock(FCB))
    {
        FCB->RecvRelaunchQueued = FALSE;
        RelaunchPacketReceive(FCB);
        SocketStateUnlock(FCB);
    }

    ObDereferenceObject(FileObject);
}

/* Writes through a locked slot of the request (the slot has no MDL when the caller gave no pointer) */
static VOID
StoreToLockedBuffer(
    _In_ PAFD_MAPBUF Map,
    _In_ PVOID Data,
    _In_ ULONG Length)
{
    if( !Map->Mdl )
        return;

    Map->BufferAddress = MmGetSystemAddressForMdlSafe( Map->Mdl, NormalPagePriority );
    if( Map->BufferAddress )
        RtlCopyMemory( Map->BufferAddress, Data, MIN(Length, MmGetMdlByteCount(Map->Mdl)) );
}

/*
 * The control data of a received datagram for WSARecvMsg, as Windows hands it out: with
 * IP_PKTINFO enabled one message (level IPPROTO_IP, type IP_PKTINFO, an in_pktinfo with the
 * destination address and the interface index), laid out like the WSACMSGHDR of the caller
 * (the header is 12 bytes for a 32-bit process, 16 for a 64-bit one, and the data follows it).
 * The control length reports the full size of the message, the buffer receives as much of it
 * as it can take (a byte-wise cut for a 64-bit caller, as Windows does) and MSG_CTRUNC flags
 * the difference.
 * Without IP_PKTINFO there is no control data and nothing to truncate.
 * An IPv6 datagram of an IPv6 socket gets an IPV6_PKTINFO message (in6_pktinfo: the destination
 * and the interface index) and an IPV6_HOPLIMIT one (an INT) when the socket enabled them, in that
 * order; a message after another starts at the alignment of the header (8 bytes for a 64-bit
 * caller, 4 for a 32-bit one), as WSA_CMSG_NXTHDR finds it, and the control length counts every
 * message with its padding (Windows 10, oracle). An IPv4 datagram of a dual stack socket gets the
 * IP_PKTINFO message as an IPv4 socket does (oracle), none for IPV6_PKTINFO alone.
 *
 * Returns TRUE when the message is truncated (the receive then fails with WSAEMSGSIZE).
 */
static ULONG
AddControlMessage(
    _Inout_updates_bytes_(Room) PUCHAR Cmsg,
    _In_ ULONG Room,
    _In_ ULONG Total,
    _In_ ULONG HeaderSize,
    _In_ INT Level,
    _In_ INT Type,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    ULONG Align = (HeaderSize == 12) ? 4 : 8;
    ULONG Start = (Total + Align - 1) & ~(Align - 1);
    ULONG Len = HeaderSize + Length;

    if (Start + Len > Room)
    {
        ASSERT(FALSE);
        return Total;
    }

    /* cmsg_len is a SIZE_T (its low ULONG is enough), followed by two INT: cmsg_level and cmsg_type */
    RtlCopyMemory(Cmsg + Start, &Len, sizeof(Len));
    RtlCopyMemory(Cmsg + Start + HeaderSize - 2 * sizeof(INT), &Level, sizeof(Level));
    RtlCopyMemory(Cmsg + Start + HeaderSize - sizeof(INT), &Type, sizeof(Type));
    RtlCopyMemory(Cmsg + Start + HeaderSize, Data, Length);
    /* The control length counts each message with its padding (WSA_CMSG_SPACE), as Windows reports it (oracle:
     * 40 for an IPV6_PKTINFO message alone, 64 with an IPV6_HOPLIMIT one, 64-bit) */
    return (Start + Len + Align - 1) & ~(Align - 1);
}

static BOOLEAN
StoreMessageControl(
    _In_ PAFD_RECV_INFO_UDP RecvReq,
    _In_ PAFD_MAPBUF Map,
    _In_ PAFD_STORED_DATAGRAM DatagramRecv,
    _In_ BOOLEAN DatagramTruncated)
{
    PAFD_RECV_INFO_MSG Msg = (PAFD_RECV_INFO_MSG)RecvReq;
    PAFD_WSABUF Slots = RecvReq->BufferArray + RecvReq->BufferCount;
    UCHAR Cmsg[AFD_MAX_CONTROL_LOCK];
    ULONG HeaderSize = Msg->CmsgHdrSize;
    ULONG Total = 0, Capacity = Slots[EXTRA_LOCK_CONTROL].buf ? Slots[EXTRA_LOCK_CONTROL].len : 0;
    ULONG Flags = DatagramTruncated ? MSG_TRUNC : 0;
    ULONG Ends[2], Count = 0, i;
    PAFD_RECV_PKTINFO Info = &DatagramRecv->PktInfo;

    RtlZeroMemory(Cmsg, sizeof(Cmsg));

    if( (Msg->Options & AFD_RECV_MSG_PKTINFO) && (Info->Valid & AFD_PKTINFO_V4) ) {
        ULONG Data[2];

        Data[0] = Info->DstAddress;
        Data[1] = Info->IfIndex;
        Total = AddControlMessage(Cmsg, sizeof(Cmsg), Total, HeaderSize, IPPROTO_IP, 19 /* IP_PKTINFO */,
                                  Data, sizeof(Data));
        Ends[Count++] = Total;
    }
    else if( Info->Valid & AFD_PKTINFO_V6 ) {
        if( Msg->Options & AFD_RECV_MSG_PKTINFO6 ) {
            UCHAR Data[20];

            RtlCopyMemory(Data, Info->DstAddress6, 16);
            RtlCopyMemory(Data + 16, &Info->IfIndex, sizeof(ULONG));
            Total = AddControlMessage(Cmsg, sizeof(Cmsg), Total, HeaderSize, 41 /* IPPROTO_IPV6 */,
                                      19 /* IPV6_PKTINFO */, Data, sizeof(Data));
            Ends[Count++] = Total;
        }
        if( Msg->Options & AFD_RECV_MSG_HOPLIMIT ) {
            INT Hops = (INT)Info->HopLimit;

            Total = AddControlMessage(Cmsg, sizeof(Cmsg), Total, HeaderSize, 41 /* IPPROTO_IPV6 */,
                                      21 /* IPV6_HOPLIMIT */, &Hops, sizeof(Hops));
            Ends[Count++] = Total;
        }
    }

    if( Total ) {
        if( Capacity < Total )
            Flags |= MSG_CTRUNC;

        /* A 64-bit process gets as many bytes as fit. A 32-bit one (whose messages the
         * 64-bit system converts) gets the whole messages that fit, then the header of
         * the next one when that fits, and the data only whole. */
        if( HeaderSize == 12 && Capacity < Total ) {
            ULONG Start = 0, Keep = 0;

            for( i = 0; i < Count; i++ ) {
                if( Ends[i] <= Capacity ) {
                    Keep = Ends[i];
                    Start = (Ends[i] + 3) & ~3;
                    continue;
                }
                if( Start + HeaderSize <= Capacity )
                    Keep = Start + HeaderSize;
                break;
            }
            Capacity = Keep;
        }
        StoreToLockedBuffer(&Map[RecvReq->BufferCount + EXTRA_LOCK_CONTROL], Cmsg, MIN(Capacity, Total));
    }

    StoreToLockedBuffer(&Map[RecvReq->BufferCount + EXTRA_LOCK_CONTROL_LENGTH], &Total, sizeof(Total));
    StoreToLockedBuffer(&Map[RecvReq->BufferCount + EXTRA_LOCK_MSG_FLAGS], &Flags, sizeof(Flags));

    return (Flags & MSG_CTRUNC) != 0;
}

static NTSTATUS NTAPI
SatisfyPacketRecvRequest( PAFD_FCB FCB, PIRP Irp,
                         PAFD_STORED_DATAGRAM DatagramRecv,
                         PUINT TotalBytesCopied ) {
    NTSTATUS Status = STATUS_SUCCESS;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation( Irp );
    PAFD_RECV_INFO RecvReq =
    GetLockedData(Irp, IrpSp);
    UINT BytesToCopy, BytesCopied = 0, BytesAvailable = DatagramRecv->Len;
    UINT AddrLen, i;
    PAFD_MAPBUF Map;
    BOOLEAN ExtraBuffers = CheckUnlockExtraBuffers(FCB, IrpSp);

    Map = (PAFD_MAPBUF)(RecvReq->BufferArray +
                        RecvReq->BufferCount +
                        (ExtraBuffers ? EXTRA_LOCK_BUFFERS : 0));

    /* A port unreachable report (PacketSocketRecvComplete): the receive fails with it, no data, no address */
    if (DatagramRecv->Error)
    {
        *TotalBytesCopied = 0;
        Irp->IoStatus.Information = 0;
        Status = Irp->IoStatus.Status = DatagramRecv->Error;
        if (!(RecvReq->TdiFlags & TDI_RECEIVE_PEEK))
        {
            ExFreePoolWithTag(DatagramRecv->Address, TAG_AFD_TRANSPORT_ADDRESS);
            ExFreePoolWithTag(DatagramRecv, TAG_AFD_STORED_DATAGRAM);
        }
        return Status;
    }

    /* LockBuffers puts the address and its length after the data buffers */
    if( ExtraBuffers &&
        Map[RecvReq->BufferCount].Mdl &&
        Map[RecvReq->BufferCount + 1].Mdl ) {
        PAFD_MAPBUF AddrMap = &Map[RecvReq->BufferCount];
        PAFD_MAPBUF AddrLenMap = &Map[RecvReq->BufferCount + 1];

        if( DatagramRecv->Address->TAAddressCount != 1 ) {
            AFD_DbgPrint
            (MIN_TRACE,
             ("Wierd address count %d\n",
              DatagramRecv->Address->TAAddressCount));
        }

        AddrLen = MIN(DatagramRecv->Address->Address->AddressLength +
                      sizeof(USHORT),
                      RecvReq->BufferArray[RecvReq->BufferCount].len);

        AFD_DbgPrint(MID_TRACE,("Copying %u bytes of address\n", AddrLen));

        AddrMap->BufferAddress = MmGetSystemAddressForMdlSafe( AddrMap->Mdl, NormalPagePriority );
        if( AddrMap->BufferAddress )
            RtlCopyMemory( AddrMap->BufferAddress,
                          &DatagramRecv->Address->Address->AddressType,
                          AddrLen );

        AddrLenMap->BufferAddress = MmGetSystemAddressForMdlSafe( AddrLenMap->Mdl, NormalPagePriority );
        if( AddrLenMap->BufferAddress )
            *((PINT)AddrLenMap->BufferAddress) = AddrLen;
    }

    /* Scatter the datagram over the data buffers in order */
    for( i = 0; i < RecvReq->BufferCount && BytesCopied < BytesAvailable; i++ ) {
        if( !Map[i].Mdl )
            continue;

        BytesToCopy = MIN( RecvReq->BufferArray[i].len,
                           BytesAvailable - BytesCopied );

        Map[i].BufferAddress = MmGetSystemAddressForMdlSafe( Map[i].Mdl, NormalPagePriority );

        AFD_DbgPrint(MID_TRACE,("Buffer %u: %p:%u\n",
                                i,
                                Map[i].BufferAddress,
                                BytesToCopy));

        if( Map[i].BufferAddress )
            RtlCopyMemory( Map[i].BufferAddress,
                          DatagramRecv->Buffer + BytesCopied,
                          BytesToCopy );

        BytesCopied += BytesToCopy;
    }

    *TotalBytesCopied = BytesCopied;

    if (*TotalBytesCopied == DatagramRecv->Len)
    {
        /* We copied the whole datagram */
        Status = Irp->IoStatus.Status = STATUS_SUCCESS;
    }
    else
    {
        /* We only copied part of the datagram */
        Status = Irp->IoStatus.Status = STATUS_BUFFER_OVERFLOW;
    }

    /* WSARecvMsg: the control data and the message flags */
    if( ExtraBuffers && (RecvReq->AfdFlags & AFD_RECV_MSG) ) {
        if( StoreMessageControl((PAFD_RECV_INFO_UDP)RecvReq, Map, DatagramRecv, Status == STATUS_BUFFER_OVERFLOW) )
            Status = Irp->IoStatus.Status = STATUS_BUFFER_OVERFLOW;
    }

    Irp->IoStatus.Information = *TotalBytesCopied;

    if (!(RecvReq->TdiFlags & TDI_RECEIVE_PEEK))
    {
        FCB->Recv.Content -= DatagramRecv->Len;
        ExFreePoolWithTag(DatagramRecv->Address, TAG_AFD_TRANSPORT_ADDRESS);
        ExFreePoolWithTag(DatagramRecv, TAG_AFD_STORED_DATAGRAM);

        /* The receive stops while the stored datagrams fill the window;
         * restart it now that there is room again */
        RelaunchPacketReceive(FCB);
    }

    AFD_DbgPrint(MID_TRACE,("Done\n"));

    return Status;
}

/* The urgent byte of the peer, taken out of the stream by the transport, has arrived (or the transport has no more of it:
 * the connection ended). The socket state lock is taken */
static NTSTATUS NTAPI
OobReceiveComplete(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    PAFD_FCB FCB = (PAFD_FCB)Context;
    NTSTATUS Status = Irp->IoStatus.Status;
    ULONG_PTR Bytes = Irp->IoStatus.Information;

    UNREFERENCED_PARAMETER(DeviceObject);

    /* No thread owns the request (AfdPostOobReceive): freed here on every path, under the lock once its slot is
     * cleared, as the window receive (ReceiveComplete) */
    if (!SocketAcquireStateLock(FCB))
    {
        AfdLeaveUnownedRequest(FCB ? &FCB->OobIrp : NULL, Irp);
        return STATUS_MORE_PROCESSING_REQUIRED;
    }

    ASSERT(FCB->OobIrp.InFlightRequest == Irp);
    FCB->OobIrp.InFlightRequest = NULL;
    TdiFreeUnownedIrp(Irp);
    Irp = NULL;

    if (FCB->SharedData.State == SOCKET_STATE_CLOSED)
    {
        SocketStateUnlock(FCB);
        return STATUS_MORE_PROCESSING_REQUIRED;
    }

    if (NT_SUCCESS(Status) && Bytes >= sizeof(NITRO_OOB_ENTRY))
    {
        ULONG i, Count = (ULONG)(Bytes / sizeof(NITRO_OOB_ENTRY));

        for (i = 0; i < Count && i < AFD_OOB_BATCH; i++)
            AfdOobAdd(FCB, &FCB->OobRecv[i]);

        /* The exception condition (a socket that keeps urgent data inline has none), the receives that wait for the
         * bytes, and the stream with the bytes put back into it */
        AfdOobModeChanged(FCB);

        /* The transport may hold more, and has room for more now */
        AfdPostOobReceive(FCB);
    }
    else
    {
        /* The end of the connection, or a transport that does not know urgent data: no more receives */
        FCB->OobClosed = TRUE;
    }

    SocketStateUnlock(FCB);

    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Has the transport hand over the urgent bytes of the peer when they arrive: one receive for them waits at a time. The
 * socket state lock is held */
VOID
AfdPostOobReceive(PAFD_FCB FCB)
{
    /* The transport completes the receive inside the call when it has urgent bytes queued, and that completion posts the
     * next receive: nested, it would not end while the peer keeps sending urgent bytes (the stack of a thread is gone
     * after a few). A call that finds one running asks it to post again when it is back instead */
    if (FCB->OobPosting)
    {
        FCB->OobPostAgain = TRUE;
        return;
    }

    FCB->OobPosting = TRUE;
    do
    {
        FCB->OobPostAgain = FALSE;

        if ((FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) ||
            FCB->SharedData.State != SOCKET_STATE_CONNECTED ||
            !FCB->Connection.Object ||
            FCB->OobIrp.InFlightRequest || FCB->OobClosed ||
            FCB->OobCount + AFD_OOB_BATCH > AFD_OOB_MAX)
            break;

        /* Also after the end of the stream: the urgent byte may have come with the last data (the transport keeps it
         * until a receive asks for it, and ends the receive without a byte when it has none) */

        /* The thread that posts it (one that connects, accepts, reads or sets SO_OOBINLINE) may end while it waits:
         * it belongs to no thread, else that exit would cancel it and no urgent byte would come any more */
        if (TdiReceiveUnowned(&FCB->OobIrp.InFlightRequest,
                              FCB->Connection.Object,
                              TDI_RECEIVE_EXPEDITED,
                              (PCHAR)FCB->OobRecv,
                              sizeof(FCB->OobRecv),
                              TRUE,
                              OobReceiveComplete,
                              FCB) != STATUS_PENDING)
        {
            FCB->OobClosed = TRUE;
            break;
        }
    } while (FCB->OobPostAgain);
    FCB->OobPosting = FALSE;
}

/* The urgent bytes the socket holds are read apart from the stream, or (SO_OOBINLINE) are part of it: tell who waits
 * for either. The socket state lock is held */
VOID
AfdOobModeChanged(PAFD_FCB FCB)
{
    if (FCB->OobInline || FCB->OobCount == 0)
    {
        FCB->PollState &= ~AFD_EVENT_OOB_RECEIVE;
    }
    else
    {
        FCB->PollState |= AFD_EVENT_OOB_RECEIVE;
        FCB->PollStatus[FD_OOB_BIT] = STATUS_SUCCESS;
    }
    PollReeval(FCB->DeviceExt, FCB->FileObject);

    /* The receives that wait for urgent data, or for the stream that has the bytes in it now */
    if (!(FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) && FCB->SharedData.State == SOCKET_STATE_CONNECTED)
        ReceiveActivity(FCB, NULL);
}

/* recv(MSG_OOB) of a socket that does not keep urgent data inline: the oldest urgent byte if the peer sent one. Without
 * it a receive that cannot wait fails (STATUS_CANT_WAIT: WSAEWOULDBLOCK); one that can wait waits for urgent data (as on
 * Windows: the stream is not read for it). The socket state lock is held and the buffers are locked; Done is set when
 * the request is complete */
static NTSTATUS
AfdReceiveUrgent(PAFD_FCB FCB, PIRP Irp, PAFD_RECV_INFO RecvReq, PBOOLEAN Done)
{
    *Done = TRUE;

    if (FCB->OobCount != 0)
    {
        UINT Copied;
        NTSTATUS Status = AfdStoreUrgent(FCB, RecvReq, &Copied);

        UnlockBuffers(RecvReq->BufferArray, RecvReq->BufferCount, FALSE);
        /* Room for more in the transport's queue */
        AfdPostOobReceive(FCB);
        /* (No room for the byte: a read of no bytes) */
        return UnlockAndMaybeComplete(FCB, Status, Irp, Copied);
    }

    if (!(RecvReq->AfdFlags & AFD_OVERLAPPED) &&
        ((RecvReq->AfdFlags & AFD_IMMEDIATE) || FCB->NonBlocking))
    {
        UnlockBuffers(RecvReq->BufferArray, RecvReq->BufferCount, FALSE);
        return UnlockAndMaybeComplete(FCB, STATUS_CANT_WAIT, Irp, 0);
    }

    *Done = FALSE;
    return STATUS_PENDING;
}

NTSTATUS NTAPI
AfdConnectedSocketReadData(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                           PIO_STACK_LOCATION IrpSp, BOOLEAN Short) {
    NTSTATUS Status = STATUS_INVALID_PARAMETER;
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    PAFD_RECV_INFO RecvReq;
    UINT TotalBytesCopied = 0;
    PAFD_STORED_DATAGRAM DatagramRecv;
    PLIST_ENTRY ListEntry;
    KPROCESSOR_MODE LockMode;
    BOOLEAN Marked;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Short);

    AFD_DbgPrint(MID_TRACE,("Called on %p\n", FCB));

    if( !SocketAcquireStateLock( FCB ) ) return LostSocket( Irp );

    FCB->EventSelectDisabled &= ~AFD_EVENT_RECEIVE;

    if( !(FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) &&
        FCB->SharedData.State != SOCKET_STATE_CONNECTED &&
        FCB->SharedData.State != SOCKET_STATE_CONNECTING ) {
        AFD_DbgPrint(MIN_TRACE,("Called recv on wrong kind of socket (s%x)\n",
                                FCB->SharedData.State));
        /* As a send on it: a stream socket that is not connected (fresh, bound, listening, after a
         * failed connect) is WSAENOTCONN on Windows (checked on Windows 10 22H2). Oracle Net reads
         * the socket after a refused connect (lsnrctl start) and was given WSAEINVAL */
        return UnlockAndMaybeComplete( FCB, STATUS_INVALID_CONNECTION,
                                       Irp, 0 );
    }

    /* The peer ended the connection and may have reset it since: nothing is outstanding to tell us */
    AfdCheckPeerReset(FCB, FALSE);

    if( !AfdRequestLengthValid( Irp, IrpSp, sizeof(AFD_RECV_INFO) ) )
        return UnlockAndMaybeComplete( FCB, STATUS_INVALID_PARAMETER,
                                       Irp, 0 );

    if( !(RecvReq = LockRequest( Irp, IrpSp, FALSE, &LockMode )) )
        return UnlockAndMaybeComplete( FCB, STATUS_NO_MEMORY,
                                       Irp, 0 );

    AFD_DbgPrint(MID_TRACE,("Recv flags %x\n", RecvReq->AfdFlags));

    RecvReq->BufferArray = LockBuffers( RecvReq->BufferArray,
                                       RecvReq->BufferCount,
                                       NULL, NULL,
                                       TRUE, FALSE, LockMode, NULL );

    if( !RecvReq->BufferArray ) {
        return UnlockAndMaybeComplete( FCB, STATUS_ACCESS_VIOLATION,
                                      Irp, 0 );
    }

    if( FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS )
    {
        if (!IsListEmpty(&FCB->DatagramList))
        {
            ListEntry = RemoveHeadList(&FCB->DatagramList);
            DatagramRecv = CONTAINING_RECORD(ListEntry, AFD_STORED_DATAGRAM, ListEntry);
            Status = SatisfyPacketRecvRequest(FCB, Irp, DatagramRecv,
                                              (PUINT)&Irp->IoStatus.Information);

            if (RecvReq->TdiFlags & TDI_RECEIVE_PEEK)
            {
                InsertHeadList(&FCB->DatagramList,
                               &DatagramRecv->ListEntry);
            }

            if (!IsListEmpty(&FCB->DatagramList))
            {
                FCB->PollState |= AFD_EVENT_RECEIVE;
                FCB->PollStatus[FD_READ_BIT] = STATUS_SUCCESS;
                PollReeval( FCB->DeviceExt, FCB->FileObject );
            }
            else
                FCB->PollState &= ~AFD_EVENT_RECEIVE;

            UnlockBuffers(RecvReq->BufferArray, RecvReq->BufferCount, FALSE);

            return UnlockAndMaybeComplete(FCB, Status, Irp, Irp->IoStatus.Information);
        }
        else if (!(RecvReq->AfdFlags & AFD_OVERLAPPED) &&
                ((RecvReq->AfdFlags & AFD_IMMEDIATE) || (FCB->NonBlocking)))
        {
            AFD_DbgPrint(MID_TRACE,("Nonblocking\n"));
            Status = STATUS_CANT_WAIT;
            FCB->PollState &= ~AFD_EVENT_RECEIVE;
            UnlockBuffers( RecvReq->BufferArray, RecvReq->BufferCount, FALSE );
            return UnlockAndMaybeComplete( FCB, Status, Irp, 0 );
        }
        else
        {
            FCB->PollState &= ~AFD_EVENT_RECEIVE;
            return LeaveIrpUntilLater( FCB, Irp, FUNCTION_RECV );
        }
    }

    if ((RecvReq->TdiFlags & TDI_RECEIVE_EXPEDITED) && !FCB->OobInline)
    {
        BOOLEAN Done;

        Status = AfdReceiveUrgent(FCB, Irp, RecvReq, &Done);
        if (Done)
            return Status;
    }

    Irp->IoStatus.Status = STATUS_PENDING;
    Irp->IoStatus.Information = 0;

    InsertTailList( &FCB->PendingIrpList[FUNCTION_RECV],
                    &Irp->Tail.Overlay.ListEntry );

    /************ From this point, the IRP is not ours ************/

    Status = ReceiveActivity( FCB, Irp );

    if( Status == STATUS_PENDING &&
        !(RecvReq->AfdFlags & AFD_OVERLAPPED) &&
        ((RecvReq->AfdFlags & AFD_IMMEDIATE) || (FCB->NonBlocking))) {
        AFD_DbgPrint(MID_TRACE,("Nonblocking\n"));
        Status = STATUS_CANT_WAIT;
        TotalBytesCopied = 0;
        RemoveEntryList( &Irp->Tail.Overlay.ListEntry );
        UnlockBuffers( RecvReq->BufferArray, RecvReq->BufferCount, FALSE );
        return UnlockAndMaybeComplete( FCB, Status, Irp,
                                       TotalBytesCopied );
    } else if( Status == STATUS_PENDING ) {
        AFD_DbgPrint(MID_TRACE,("Leaving read irp\n"));
        IoMarkIrpPending( Irp );
        /* A cancel that came before the routine was set found nothing to call */
        IoAcquireCancelSpinLock(&Irp->CancelIrql);
        Marked = AfdCancelAfterCleanup(FCB, Irp, FUNCTION_RECV);
        if (!Irp->Cancel)
        {
            (void)IoSetCancelRoutine(Irp, AfdCancelHandler);
            IoReleaseCancelSpinLock(Irp->CancelIrql);
        }
        else
        {
            AfdCancelHandler(IoGetCurrentIrpStackLocation(Irp)->DeviceObject, Irp);
            AfdEndCancelAfterCleanup(FCB, Marked);
        }
    } else {
        AFD_DbgPrint(MID_TRACE,("Completed with status %x\n", Status));
    }

    /* Urgent bytes the receives took leave room in the transport's queue */
    AfdPostOobReceive( FCB );

    SocketStateUnlock( FCB );
    return Status;
}

/* Hands the stored datagrams (and port unreachable reports) to the receives waiting, in order, and sets the read
   readiness from what is left (state lock held) */
static VOID
AfdSatisfyPacketReceives(PAFD_FCB FCB)
{
    PIRP NextIrp;
    PIO_STACK_LOCATION NextIrpSp;
    PLIST_ENTRY ListEntry;
    PAFD_RECV_INFO RecvReq;
    PAFD_STORED_DATAGRAM DatagramRecv;
    NTSTATUS Status;

    while( !IsListEmpty( &FCB->DatagramList ) &&
           !IsListEmpty( &FCB->PendingIrpList[FUNCTION_RECV] ) ) {
        AFD_DbgPrint(MID_TRACE,("Looping trying to satisfy request\n"));
        ListEntry = RemoveHeadList( &FCB->DatagramList );
        DatagramRecv = CONTAINING_RECORD( ListEntry, AFD_STORED_DATAGRAM,
                                          ListEntry );
        ListEntry = RemoveHeadList( &FCB->PendingIrpList[FUNCTION_RECV] );
        NextIrp = CONTAINING_RECORD( ListEntry, IRP, Tail.Overlay.ListEntry );
        NextIrpSp = IoGetCurrentIrpStackLocation( NextIrp );
        RecvReq = GetLockedData(NextIrp, NextIrpSp);

        AFD_DbgPrint(MID_TRACE,("RecvReq: %p, DatagramRecv: %p\n",
                                RecvReq, DatagramRecv));

        AFD_DbgPrint(MID_TRACE,("Satisfying\n"));
        Status = SatisfyPacketRecvRequest
        ( FCB, NextIrp, DatagramRecv,
         (PUINT)&NextIrp->IoStatus.Information );

        if (RecvReq->TdiFlags & TDI_RECEIVE_PEEK)
        {
            InsertHeadList(&FCB->DatagramList,
                           &DatagramRecv->ListEntry);
        }

        AFD_DbgPrint(MID_TRACE,("Unlocking\n"));
        UnlockBuffers( RecvReq->BufferArray, RecvReq->BufferCount, CheckUnlockExtraBuffers(FCB, NextIrpSp) );
        if (AfdRequestLocked(NextIrp)) UnlockRequest( NextIrp, IoGetCurrentIrpStackLocation( NextIrp ) );

        AFD_DbgPrint(MID_TRACE,("Completing\n"));
        AfdClearCancelRoutine(NextIrp);
        NextIrp->IoStatus.Status = Status;

        IoCompleteRequest( NextIrp, IO_NETWORK_INCREMENT );
    }

    if( !IsListEmpty( &FCB->DatagramList ) && IsListEmpty(&FCB->PendingIrpList[FUNCTION_RECV]) ) {
        AFD_DbgPrint(MID_TRACE,("Signalling\n"));
        FCB->PollState |= AFD_EVENT_RECEIVE;
        FCB->PollStatus[FD_READ_BIT] = STATUS_SUCCESS;
        PollReeval( FCB->DeviceExt, FCB->FileObject );
    } else
        FCB->PollState &= ~AFD_EVENT_RECEIVE;

}

NTSTATUS NTAPI
PacketSocketRecvComplete(
        PDEVICE_OBJECT DeviceObject,
        PIRP Irp,
        PVOID Context ) {
    NTSTATUS Status = STATUS_SUCCESS;
    PAFD_FCB FCB = Context;
    PIRP NextIrp;
    PIO_STACK_LOCATION NextIrpSp;
    PLIST_ENTRY ListEntry;
    PAFD_RECV_INFO RecvReq;
    PAFD_STORED_DATAGRAM DatagramRecv;
    UINT DGSize = Irp->IoStatus.Information + sizeof( AFD_STORED_DATAGRAM );
    PLIST_ENTRY NextIrpEntry, DatagramRecvEntry;

    UNREFERENCED_PARAMETER(DeviceObject);

    AFD_DbgPrint(MID_TRACE,("Called on %p\n", FCB));

    if( !SocketAcquireStateLock( FCB ) )
        return STATUS_FILE_CLOSED;

    ASSERT(FCB->ReceiveIrp.InFlightRequest == Irp);
    FCB->ReceiveIrp.InFlightRequest = NULL;

    if( FCB->SharedData.State == SOCKET_STATE_CLOSED ) {
        /* Cleanup our IRP queue because the FCB is being destroyed */
        while( !IsListEmpty( &FCB->PendingIrpList[FUNCTION_RECV] ) ) {
            NextIrpEntry = RemoveHeadList(&FCB->PendingIrpList[FUNCTION_RECV]);
            NextIrp = CONTAINING_RECORD(NextIrpEntry, IRP, Tail.Overlay.ListEntry);
            NextIrpSp = IoGetCurrentIrpStackLocation( NextIrp );
            RecvReq = GetLockedData(NextIrp, NextIrpSp);
            NextIrp->IoStatus.Status = STATUS_FILE_CLOSED;
            NextIrp->IoStatus.Information = 0;
            UnlockBuffers(RecvReq->BufferArray, RecvReq->BufferCount, CheckUnlockExtraBuffers(FCB, NextIrpSp));
            if (AfdRequestLocked(NextIrp)) UnlockRequest( NextIrp, IoGetCurrentIrpStackLocation( NextIrp ) );
            AfdClearCancelRoutine(NextIrp);
            IoCompleteRequest( NextIrp, IO_NETWORK_INCREMENT );
        }

        /* Free all items on the datagram list */
        while( !IsListEmpty( &FCB->DatagramList ) ) {
               DatagramRecvEntry = RemoveHeadList(&FCB->DatagramList);
               DatagramRecv = CONTAINING_RECORD(DatagramRecvEntry, AFD_STORED_DATAGRAM, ListEntry);
               ExFreePoolWithTag(DatagramRecv->Address, TAG_AFD_TRANSPORT_ADDRESS);
               ExFreePoolWithTag(DatagramRecv, TAG_AFD_STORED_DATAGRAM);
        }

        SocketStateUnlock( FCB );
        return STATUS_FILE_CLOSED;
    }

    if (Irp->IoStatus.Status == STATUS_PORT_UNREACHABLE)
    {
        /* An ICMP port unreachable for a datagram the socket sent: the next receive fails with it (WSAECONNRESET),
           in order with the datagrams, one per message, as on Windows; nothing while SIO_UDP_CONNRESET is off */
        if (!FCB->NoPortUnreachable && !FCB->TdiReceiveClosed)
        {
            DatagramRecv = ExAllocatePoolWithTag(NonPagedPool, sizeof(AFD_STORED_DATAGRAM), TAG_AFD_STORED_DATAGRAM);
            if (DatagramRecv)
            {
                RtlZeroMemory(DatagramRecv, sizeof(AFD_STORED_DATAGRAM));
                DatagramRecv->Error = STATUS_PORT_UNREACHABLE;
                DatagramRecv->Address = TaCopyTransportAddress(FCB->AddressFrom->RemoteAddress);
                if (DatagramRecv->Address)
                {
                    InsertTailList(&FCB->DatagramList, &DatagramRecv->ListEntry);
                    AfdSatisfyPacketReceives(FCB);
                }
                else
                {
                    ExFreePoolWithTag(DatagramRecv, TAG_AFD_STORED_DATAGRAM);
                }
            }
        }
        RelaunchPacketReceive(FCB);
        SocketStateUnlock(FCB);
        return STATUS_SUCCESS;
    }

    if (Irp->IoStatus.Status != STATUS_SUCCESS)
    {
        /* A datagram larger than the receive window arrives truncated with
         * STATUS_BUFFER_OVERFLOW: drop it and keep receiving. A cancel that
         * is not from a close or a shutdown comes from the exit of the thread
         * that owned the receive: start a new one */
        if (Irp->IoStatus.Status == STATUS_BUFFER_OVERFLOW ||
            Irp->IoStatus.Status == STATUS_CANCELLED)
        {
            RelaunchPacketReceive(FCB);
        }

        SocketStateUnlock(FCB);
        return Irp->IoStatus.Status;
    }

    if (FCB->TdiReceiveClosed)
    {
        SocketStateUnlock(FCB);
        return STATUS_FILE_CLOSED;
    }

    /* A datagram without data takes nothing from the receive window, but each one still costs a
     * non-paged allocation: past a number of waiting datagrams it is dropped, as one that does not
     * fit the window is. (Only an empty datagram needs the count; the others fill the window.) */
    if( Irp->IoStatus.Information == 0 )
    {
        UINT Waiting = 0;

        for( ListEntry = FCB->DatagramList.Flink;
             ListEntry != &FCB->DatagramList && Waiting < AFD_MAX_QUEUED_EMPTY_DATAGRAMS;
             ListEntry = ListEntry->Flink )
        {
            Waiting++;
        }

        if( Waiting >= AFD_MAX_QUEUED_EMPTY_DATAGRAMS )
        {
            RelaunchPacketReceive(FCB);
            SocketStateUnlock( FCB );
            return STATUS_SUCCESS;
        }
    }

    DatagramRecv = ExAllocatePoolWithTag(NonPagedPool,
                                         DGSize,
                                         TAG_AFD_STORED_DATAGRAM);

    if( DatagramRecv ) {
        DatagramRecv->Len = Irp->IoStatus.Information;
        DatagramRecv->Error = STATUS_SUCCESS;
        RtlCopyMemory( DatagramRecv->Buffer, FCB->Recv.Window,
                       DatagramRecv->Len );
        AFD_DbgPrint(MID_TRACE,("Received (A %p)\n",
                                FCB->AddressFrom->RemoteAddress));
        DatagramRecv->Address =
            TaCopyTransportAddress( FCB->AddressFrom->RemoteAddress );

        /* What the transport reported besides the source (AddressFrom->Options),
         * for a WSARecvMsg that asks for IP_PKTINFO. The next datagram starts clean. */
        DatagramRecv->PktInfo = FCB->RecvPktInfo;
        RtlZeroMemory( &FCB->RecvPktInfo, sizeof(FCB->RecvPktInfo) );

        if( !DatagramRecv->Address ) Status = STATUS_NO_MEMORY;

    } else Status = STATUS_NO_MEMORY;

    if( !NT_SUCCESS( Status ) ) {

        if (DatagramRecv)
        {
            ExFreePoolWithTag(DatagramRecv, TAG_AFD_STORED_DATAGRAM);
        }

        /* The datagram is lost, but later ones can still be received */
        RelaunchPacketReceive(FCB);

        SocketStateUnlock( FCB );
        return Status;
    } else {
        FCB->Recv.Content += DatagramRecv->Len;
        InsertTailList( &FCB->DatagramList, &DatagramRecv->ListEntry );
    }

    /* Satisfy as many requests as we can */
    AfdSatisfyPacketReceives(FCB);

    /* The receive that was kept after shutdown(SD_RECEIVE) is served */
    AfdCompleteReceiveShutdown(FCB);

    /* Now relaunch the datagram request */
    RelaunchPacketReceive(FCB);

    SocketStateUnlock( FCB );

    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
AfdPacketSocketReadData(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                        PIO_STACK_LOCATION IrpSp ) {
    NTSTATUS Status = STATUS_SUCCESS;
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    PAFD_RECV_INFO_UDP RecvReq;
    PAFD_RECV_INFO_MSG Msg = NULL;
    PLIST_ENTRY ListEntry;
    PAFD_STORED_DATAGRAM DatagramRecv;
    KPROCESSOR_MODE LockMode;

    UNREFERENCED_PARAMETER(DeviceObject);

    AFD_DbgPrint(MID_TRACE,("Called on %p\n", FCB));

    if( !SocketAcquireStateLock( FCB ) ) return LostSocket( Irp );

    FCB->EventSelectDisabled &= ~AFD_EVENT_RECEIVE;

    /* Check that the socket is bound */
    if( FCB->SharedData.State != SOCKET_STATE_BOUND )
    {
        AFD_DbgPrint(MIN_TRACE,("Invalid socket state\n"));
        return UnlockAndMaybeComplete(FCB, STATUS_INVALID_PARAMETER, Irp, 0);
    }

    if (FCB->TdiReceiveClosed)
    {
        AFD_DbgPrint(MIN_TRACE,("Receive closed\n"));
        return UnlockAndMaybeComplete(FCB, STATUS_FILE_CLOSED, Irp, 0);
    }

    if( !AfdRequestLengthValid( Irp, IrpSp, sizeof(AFD_RECV_INFO_UDP) ) )
        return UnlockAndMaybeComplete(FCB, STATUS_INVALID_PARAMETER, Irp, 0);

    if( !(RecvReq = LockRequest( Irp, IrpSp, FALSE, &LockMode )) )
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    AFD_DbgPrint(MID_TRACE,("Recv flags %x\n", RecvReq->AfdFlags));

    /* WSARecvMsg: the control data pointers follow the AFD_RECV_INFO_UDP. They
     * were copied with the request; the structure must hold them. */
    if( RecvReq->AfdFlags & AFD_RECV_MSG ) {
        PAFD_RECV_INFO_MSG MsgReq = (PAFD_RECV_INFO_MSG)RecvReq;

        if( IrpSp->Parameters.DeviceIoControl.InputBufferLength < sizeof(AFD_RECV_INFO_MSG) ||
            (MsgReq->CmsgHdrSize != 12 && MsgReq->CmsgHdrSize != 16) ) {
            return UnlockAndMaybeComplete(FCB, STATUS_INVALID_PARAMETER, Irp, 0);
        }
        Msg = MsgReq;
    }

    RecvReq->BufferArray = LockBuffers( RecvReq->BufferArray,
                                        RecvReq->BufferCount,
                                        RecvReq->Address,
                                        RecvReq->AddressLength,
                                        TRUE, TRUE, LockMode, Msg );

    if( !RecvReq->BufferArray ) { /* access violation in userspace */
        return UnlockAndMaybeComplete(FCB, STATUS_ACCESS_VIOLATION, Irp, 0);
    }

    if (!IsListEmpty(&FCB->DatagramList))
    {
        ListEntry = RemoveHeadList(&FCB->DatagramList);
        DatagramRecv = CONTAINING_RECORD(ListEntry, AFD_STORED_DATAGRAM, ListEntry);
        Status = SatisfyPacketRecvRequest(FCB, Irp, DatagramRecv,
                                          (PUINT)&Irp->IoStatus.Information);

        if (RecvReq->TdiFlags & TDI_RECEIVE_PEEK)
        {
            InsertHeadList(&FCB->DatagramList,
                           &DatagramRecv->ListEntry);
        }

        if (!IsListEmpty(&FCB->DatagramList))
        {
            FCB->PollState |= AFD_EVENT_RECEIVE;
            FCB->PollStatus[FD_READ_BIT] = STATUS_SUCCESS;
            PollReeval( FCB->DeviceExt, FCB->FileObject );
        }
        else
            FCB->PollState &= ~AFD_EVENT_RECEIVE;

        UnlockBuffers(RecvReq->BufferArray, RecvReq->BufferCount, TRUE);

        return UnlockAndMaybeComplete(FCB, Status, Irp, Irp->IoStatus.Information);
    }
    else if (!(RecvReq->AfdFlags & AFD_OVERLAPPED) &&
            ((RecvReq->AfdFlags & AFD_IMMEDIATE) || (FCB->NonBlocking)))
    {
        AFD_DbgPrint(MID_TRACE,("Nonblocking\n"));
        Status = STATUS_CANT_WAIT;
        FCB->PollState &= ~AFD_EVENT_RECEIVE;
        UnlockBuffers( RecvReq->BufferArray, RecvReq->BufferCount, TRUE );
        return UnlockAndMaybeComplete( FCB, Status, Irp, 0 );
    }
    else
    {
        FCB->PollState &= ~AFD_EVENT_RECEIVE;
        return LeaveIrpUntilLater( FCB, Irp, FUNCTION_RECV );
    }
}
