/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * FILE:             drivers/net/afd/afd/write.c
 * PURPOSE:          Ancillary functions driver
 * PROGRAMMER:       Art Yerkes (ayerkes@speakeasy.net)
 * UPDATE HISTORY:
 * 20040708 Created
 */

#include "afd.h"

/* Largest user-supplied TDI transport address we accept for a datagram send.
 * msafd caps its own buffer at 128 bytes; every supported address type fits. */
#define AFD_MAX_SEND_TA_LENGTH 256

/* The socket cannot take more data now: it is not writable, and the FD_WRITE of a stream socket is signalled again
 * when it can (a datagram socket signals FD_WRITE when it is bound or connected only). A socket whose connection
 * failed stays writable: its sends fail at once */
#define AfdWriteBlocked(FCB) \
    do { \
        if ((FCB)->PollState & AFD_EVENT_ABORT) \
            break; \
        (FCB)->PollState &= ~AFD_EVENT_SEND; \
        if (!((FCB)->Flags & AFD_ENDPOINT_CONNECTIONLESS)) \
            (FCB)->EventSelectDisabled &= ~AFD_EVENT_SEND; \
    } while (0)

/* Caller-supplied buffer lengths are summed without wrapping: an overflow
 * would let a huge request pass the SendLength > SpaceAvail check. */
static __inline UINT AfdSaturatedAdd(UINT Total, UINT Add)
{
    return (Add > MAXULONG - Total) ? MAXULONG : Total + Add;
}

/* Copy the caller's destination TRANSPORT_ADDRESS into kernel memory and check
 * it. The pointer inside the (already captured) request is a raw user pointer,
 * so it is probed and read under SEH; afterwards only Captured is used. The
 * captured block is guaranteed to hold the address type's full TDI length. */
static
NTSTATUS
AfdCaptureSendAddress(PIRP Irp,
                      PTDI_CONNECTION_INFORMATION Info,
                      PVOID CapturedBuf,
                      PTRANSPORT_ADDRESS *Captured)
{
    PTRANSPORT_ADDRESS Source = Info->RemoteAddress;
    ULONG Length = Info->RemoteAddressLength;
    PTRANSPORT_ADDRESS Ta = CapturedBuf;
    UINT TypeLength;
    NTSTATUS Status = STATUS_SUCCESS;

    *Captured = NULL;

    /* Must at least hold the TRANSPORT_ADDRESS header plus the TA_ADDRESS header */
    if (!Source ||
        Length < sizeof(ULONG) + 2 * sizeof(USHORT) ||
        Length > AFD_MAX_SEND_TA_LENGTH)
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY {
        if (Irp->RequestorMode == UserMode)
            ProbeForRead(Source, Length, 1);
        RtlCopyMemory(Ta, Source, Length);
    } _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
        Status = STATUS_ACCESS_VIOLATION;
    } _SEH2_END;

    if (!NT_SUCCESS(Status))
        return Status;

    if (Ta->TAAddressCount < 1)
        return STATUS_INVALID_PARAMETER;

    /* TdiBuildConnectionInfo copies the by-type length out of the address */
    TypeLength = TaLengthOfTransportAddressByType(Ta->Address[0].AddressType);
    if (TypeLength == 0 || TypeLength > Length)
        return STATUS_INVALID_PARAMETER;

    *Captured = Ta;
    return STATUS_SUCCESS;
}

/* The state of a stream send request kept in its IRP while it is queued:
 * DriverContext[2]  the length of a send that AFD completes whole (AFD_SEND_WHOLE), 0 otherwise
 * DriverContext[3]  the bytes of the request in the send window that are not sent yet
 * IoStatus.Information  the bytes of the request copied into the window so far
 * A whole send stays queued, and is refilled from, until all of it is copied and sent. */
static __inline VOID AfdSetSendState(PIRP Irp, UINT Total, UINT InWindow)
{
    Irp->Tail.Overlay.DriverContext[2] = (PVOID)(ULONG_PTR)Total;
    Irp->Tail.Overlay.DriverContext[3] = (PVOID)(ULONG_PTR)InWindow;
}

/* The request still has bytes to copy into the window */
static __inline BOOLEAN AfdSendNeedsFill(PIRP Irp)
{
    ULONG_PTR Total = (ULONG_PTR)Irp->Tail.Overlay.DriverContext[2];

    if (Total != 0)
        return Irp->IoStatus.Information < Total;
    /* A request that is not whole is queued whole-or-partial once, with its window bytes recorded */
    return Irp->Tail.Overlay.DriverContext[3] == NULL;
}

/* The flags of the next TDI send: AFD_TDI_SEND_DELIVERED while a pending request asked for its data to be delivered
 * to a peer on this machine before it completes (TransmitFile). The transport completes the TDI send then, and with
 * it the requests it carried, when the data is in the peer's queue. Called with the socket's state lock held */
static USHORT AfdTdiSendFlags(PAFD_FCB FCB)
{
    PLIST_ENTRY Entry;

    for (Entry = FCB->PendingIrpList[FUNCTION_SEND].Flink;
         Entry != &FCB->PendingIrpList[FUNCTION_SEND];
         Entry = Entry->Flink)
    {
        PIRP Queued = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        PAFD_SEND_INFO Req = GetLockedData(Queued, IoGetCurrentIrpStackLocation(Queued));

        if (Req && (Req->AfdFlags & AFD_SEND_DELIVERED))
            return AFD_TDI_SEND_DELIVERED;
    }

    return 0;
}

/* Whether a queued send still has bytes to copy into the window (a whole send that is not all copied, or a send
 * that waits for room and has nothing in the window yet): later sends must not overtake it, or the stream would
 * carry their bytes before its own */
static BOOLEAN AfdSendQueueHasRemainder(PAFD_FCB FCB)
{
    PLIST_ENTRY Entry;

    for (Entry = FCB->PendingIrpList[FUNCTION_SEND].Flink;
         Entry != &FCB->PendingIrpList[FUNCTION_SEND];
         Entry = Entry->Flink)
    {
        PIRP Queued = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);

        if (AfdSendNeedsFill(Queued))
            return TRUE;
    }
    return FALSE;
}

/* Bytes in the send window that no request waits for: those of a stream send that was cancelled with them in
 * the window, and those of a send that completed when it was copied (it cannot wait). They are still sent, and
 * must not be counted against the requests behind them. They are kept as ghosts in window order, each with the
 * number of window bytes in front of it. The socket state lock is held */
VOID AfdFreeSendGhosts(PAFD_FCB FCB)
{
    while (!IsListEmpty(&FCB->SendGhosts))
    {
        PLIST_ENTRY Entry = RemoveHeadList(&FCB->SendGhosts);

        ExFreePoolWithTag(CONTAINING_RECORD(Entry, AFD_SEND_GHOST, ListEntry), TAG_AFD_SEND_GHOST);
    }
}

/* Bytes that are in the send window, Pos bytes from its front, and that no request waits for */
static VOID AfdAddSendGhost(PAFD_FCB FCB, UINT Pos, UINT Bytes)
{
    PLIST_ENTRY GhostEntry, Prev;
    PAFD_SEND_GHOST Ghost, New, Next;

    if (Bytes == 0 || Pos >= FCB->Send.BytesUsed)
        return;
    if (Bytes > FCB->Send.BytesUsed - Pos)
        Bytes = FCB->Send.BytesUsed - Pos;

    /* The last ghost that starts before Pos */
    Prev = &FCB->SendGhosts;
    for (GhostEntry = FCB->SendGhosts.Flink; GhostEntry != &FCB->SendGhosts; GhostEntry = GhostEntry->Flink)
    {
        Ghost = CONTAINING_RECORD(GhostEntry, AFD_SEND_GHOST, ListEntry);
        if (Ghost->Ahead >= Pos)
            break;
        Prev = GhostEntry;
    }

    Ghost = (Prev != &FCB->SendGhosts) ? CONTAINING_RECORD(Prev, AFD_SEND_GHOST, ListEntry) : NULL;
    if (Ghost && Ghost->Ahead + Ghost->Bytes == Pos)
    {
        Ghost->Bytes += Bytes;
    }
    else
    {
        /* Without the memory the bytes stay unattributed: the count of the sends behind is early by them */
        New = ExAllocatePoolWithTag(NonPagedPool, sizeof(*New), TAG_AFD_SEND_GHOST);
        if (!New)
            return;
        New->Ahead = Pos;
        New->Bytes = Bytes;
        InsertHeadList(Prev, &New->ListEntry);
        Ghost = New;
    }

    /* It may now touch the next one */
    if (Ghost->ListEntry.Flink != &FCB->SendGhosts)
    {
        Next = CONTAINING_RECORD(Ghost->ListEntry.Flink, AFD_SEND_GHOST, ListEntry);
        if (Next->Ahead == Ghost->Ahead + Ghost->Bytes)
        {
            Ghost->Bytes += Next->Bytes;
            RemoveEntryList(&Next->ListEntry);
            ExFreePoolWithTag(Next, TAG_AFD_SEND_GHOST);
        }
    }
}

/* Called as a stream send is removed from the queue by a cancel: what of it is in the window is still sent */
VOID AfdOrphanStreamSend(PAFD_FCB FCB, PIRP Irp)
{
    PLIST_ENTRY Entry, GhostEntry;
    UINT Pos = 0, Bytes = (UINT)(ULONG_PTR)Irp->Tail.Overlay.DriverContext[3];

    if ((FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) || Bytes == 0 || FCB->Send.BytesUsed == 0)
        return;

    /* Where the request's bytes are in the window: behind the requests queued before it and the ghosts there */
    GhostEntry = FCB->SendGhosts.Flink;
    for (Entry = FCB->PendingIrpList[FUNCTION_SEND].Flink;
         Entry != &FCB->PendingIrpList[FUNCTION_SEND];
         Entry = Entry->Flink)
    {
        PIRP Queued = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);

        while (GhostEntry != &FCB->SendGhosts &&
               CONTAINING_RECORD(GhostEntry, AFD_SEND_GHOST, ListEntry)->Ahead <= Pos)
        {
            Pos += CONTAINING_RECORD(GhostEntry, AFD_SEND_GHOST, ListEntry)->Bytes;
            GhostEntry = GhostEntry->Flink;
        }
        if (Queued == Irp)
            break;
        Pos += (UINT)(ULONG_PTR)Queued->Tail.Overlay.DriverContext[3];
    }

    AfdAddSendGhost(FCB, Pos, Bytes);
}

/* Bytes of the window in front of the ghosts were sent: they move up */
static VOID AfdAdvanceSendGhosts(PAFD_FCB FCB, UINT Sent)
{
    PLIST_ENTRY Entry;

    for (Entry = FCB->SendGhosts.Flink; Entry != &FCB->SendGhosts; Entry = Entry->Flink)
    {
        PAFD_SEND_GHOST Ghost = CONTAINING_RECORD(Entry, AFD_SEND_GHOST, ListEntry);

        Ghost->Ahead = Ghost->Ahead > Sent ? Ghost->Ahead - Sent : 0;
    }
}

/* The bytes sent from the front of the window that belong to a cancelled send are used up first */
static VOID AfdConsumeFrontGhost(PAFD_FCB FCB, PUINT SendLength)
{
    PAFD_SEND_GHOST Ghost;
    UINT Used;

    if (IsListEmpty(&FCB->SendGhosts))
        return;
    Ghost = CONTAINING_RECORD(FCB->SendGhosts.Flink, AFD_SEND_GHOST, ListEntry);
    if (Ghost->Ahead != 0)
        return;

    Used = MIN(MIN(Ghost->Bytes, *SendLength), FCB->Send.BytesUsed);
    if (Used == 0)
    {
        /* The window holds less than the ghosts say: drop them rather than loop */
        AfdFreeSendGhosts(FCB);
        return;
    }
    Ghost->Bytes -= Used;
    FCB->Send.BytesUsed -= Used;
    *SendLength -= Used;

    /* The ghosts behind it move up too. A ghost that kept its old place (behind a request queued between the two)
     * took the bytes of the request after it as its own, and that request then waited, with its bytes counted in a
     * window that was empty, for a send completion that never came */
    AfdAdvanceSendGhosts(FCB, Used);

    if (Ghost->Bytes == 0)
    {
        RemoveEntryList(&Ghost->ListEntry);
        ExFreePoolWithTag(Ghost, TAG_AFD_SEND_GHOST);
    }
}

/* Sent bytes at the front of the window that no queued request has: a ghost's, or, up to the next ghost, bytes that
 * nothing records (a ghost that could not be allocated). Untracked bytes are used up only as far as the next ghost:
 * the ghost's own bytes come after them, and taking more would leave it counting bytes that are gone */
static VOID AfdConsumeUnowned(PAFD_FCB FCB, PUINT SendLength)
{
    PAFD_SEND_GHOST Ghost;
    UINT Used = *SendLength;

    if (!IsListEmpty(&FCB->SendGhosts))
    {
        Ghost = CONTAINING_RECORD(FCB->SendGhosts.Flink, AFD_SEND_GHOST, ListEntry);
        if (Ghost->Ahead == 0)
        {
            AfdConsumeFrontGhost(FCB, SendLength);
            return;
        }
        Used = MIN(Used, Ghost->Ahead);
    }

    Used = MIN(Used, FCB->Send.BytesUsed);
    if (Used == 0)
    {
        /* The window holds less than was sent: nothing in it can be told apart any more */
        AfdFreeSendGhosts(FCB);
        *SendLength = 0;
        return;
    }

    FCB->Send.BytesUsed -= Used;
    *SendLength -= Used;
    AfdAdvanceSendGhosts(FCB, Used);
}

static IO_COMPLETION_ROUTINE SendComplete;

/* Sends the window to the transport. The window ends the transport send at the urgent byte of a send with MSG_OOB (the
 * bytes behind it go with the next one), and that send says so: the transport marks the last byte of it as urgent data.
 * The socket state lock is held */
static
NTSTATUS
AfdTdiSendWindow(PAFD_FCB FCB, USHORT Flags)
{
    ULONG Length = FCB->Send.BytesUsed;

    if (FCB->SendUrgentOffset != 0 && FCB->SendUrgentOffset <= Length)
    {
        Length = FCB->SendUrgentOffset;
        Flags |= TDI_SEND_EXPEDITED;
    }

    /* A request of the socket, not of the thread that happens to start it: the thread may end while the transport
     * still holds the bytes (its last send completed once they were in the window), and they must still go out */
    return TdiSendUnowned(&FCB->SendIrp.InFlightRequest,
                          FCB->Connection.Object,
                          Flags,
                          FCB->Send.Window,
                          Length,
                          SendComplete,
                          FCB);
}

/* The transport failed the window with a reset. A socket that reads learns of a reset through its receive; one that
 * has no receive posted (its own buffer is full of data it has not read) learns of it only here. As on Windows
 * (measured on Windows 10 22H2, x64 and x86): the data not read is discarded, the socket polls writable with
 * POLLHUP|POLLERR, FD_WRITE and FD_CLOSE come, and send and recv fail with the reset. Other failures are not
 * measured and change nothing. The state lock is held */
static
VOID
AfdSendFailedReset
( PAFD_FCB FCB,
  NTSTATUS Status ) {
    /* A posted receive is completed with the same reset by the receive path, which reports it there and in order */
    if (Status != STATUS_CONNECTION_RESET || FCB->ConnectionAborted || FCB->TdiReceiveClosed ||
        FCB->ReceiveIrp.InFlightRequest || FCB->RecvDeferred ||
        (FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS))
        return;

    FCB->TdiReceiveClosed = TRUE;
    FCB->LastReceiveStatus = Status;
    FCB->Recv.Content = 0;
    FCB->Recv.BytesUsed = 0;
    AfdOobDiscardInline(FCB);
    FCB->PollState &= ~AFD_EVENT_RECEIVE;
    FCB->PollState |= AFD_EVENT_ABORT | AFD_EVENT_SEND;
    FCB->PollStatus[FD_CLOSE_BIT] = Status;
    FCB->PollStatus[FD_WRITE_BIT] = STATUS_SUCCESS;
    PollReeval(FCB->DeviceExt, FCB->FileObject);
}

/* What follows a send to the transport that sent Sent bytes of the window: completes the requests
 * whose bytes are all sent, refills the window and sends what is in it. The socket state lock is held */
static
VOID
AfdSendCompleted
( PAFD_FCB FCB,
  NTSTATUS Status,
  ULONG_PTR Sent ) {
    PLIST_ENTRY NextIrpEntry;
    PIRP NextIrp = NULL;
    PIO_STACK_LOCATION NextIrpSp;
    PAFD_SEND_INFO SendReq = NULL;
    PAFD_MAPBUF Map;
    SIZE_T TotalBytesCopied = 0, TotalBytesProcessed = 0, SpaceAvail, i;
    UINT SendLength, BytesCopied;
    SIZE_T Skip;
    BOOLEAN FillFailed;

    /*
     * We need the IRPs of the stream between usermode and AFD. Those are
     * chained from FCB->PendingIrpList[FUNCTION_SEND] and you'll see them in
     * the code below as "NextIrp" ('cause they are the next usermode IRP to
     * be processed).
     */

    if( FCB->SharedData.State == SOCKET_STATE_CLOSED ) {
        /* Cleanup our IRP queue because the FCB is being destroyed */
        while( !IsListEmpty( &FCB->PendingIrpList[FUNCTION_SEND] ) ) {
            NextIrpEntry = RemoveHeadList(&FCB->PendingIrpList[FUNCTION_SEND]);
            NextIrp = CONTAINING_RECORD(NextIrpEntry, IRP, Tail.Overlay.ListEntry);
            NextIrpSp = IoGetCurrentIrpStackLocation( NextIrp );
            SendReq = GetLockedData(NextIrp, NextIrpSp);
            NextIrp->IoStatus.Status = STATUS_FILE_CLOSED;
            NextIrp->IoStatus.Information = 0;
            UnlockBuffers(SendReq->BufferArray, SendReq->BufferCount, FALSE);
            if (AfdRequestLocked(NextIrp)) UnlockRequest( NextIrp, IoGetCurrentIrpStackLocation( NextIrp ) );
            AfdClearCancelRoutine(NextIrp);
            IoCompleteRequest( NextIrp, IO_NETWORK_INCREMENT );
        }

        RetryDisconnectCompletion(FCB);

        return;
    }

    if( !NT_SUCCESS(Status) ) {
        AfdSendFailedReset( FCB, Status );

        /* Complete all following send IRPs with error */

        while( !IsListEmpty( &FCB->PendingIrpList[FUNCTION_SEND] ) ) {
            NextIrpEntry =
                RemoveHeadList(&FCB->PendingIrpList[FUNCTION_SEND]);
            NextIrp =
                CONTAINING_RECORD(NextIrpEntry, IRP, Tail.Overlay.ListEntry);
            NextIrpSp = IoGetCurrentIrpStackLocation( NextIrp );
            SendReq = GetLockedData(NextIrp, NextIrpSp);

            UnlockBuffers( SendReq->BufferArray,
                           SendReq->BufferCount,
                           FALSE );

            NextIrp->IoStatus.Status = Status;
            NextIrp->IoStatus.Information = 0;

            if (AfdRequestLocked(NextIrp)) UnlockRequest( NextIrp, IoGetCurrentIrpStackLocation( NextIrp ) );
            AfdClearCancelRoutine(NextIrp);
            IoCompleteRequest( NextIrp, IO_NETWORK_INCREMENT );
        }

        RetryDisconnectCompletion(FCB);

        return;
    }

    RtlMoveMemory( FCB->Send.Window,
                   FCB->Send.Window + Sent,
                   FCB->Send.BytesUsed - Sent );

    /* The urgent byte of a send with MSG_OOB moves with the window */
    if (FCB->SendUrgentOffset != 0)
        FCB->SendUrgentOffset = (FCB->SendUrgentOffset > Sent) ? FCB->SendUrgentOffset - (ULONG)Sent : 0;

    TotalBytesProcessed = 0;
    SendLength = (UINT)Sent;
    while (SendLength > 0) {
        /* Bytes that no request waits for, in front of the queued requests */
        if (!IsListEmpty(&FCB->SendGhosts) &&
            CONTAINING_RECORD(FCB->SendGhosts.Flink, AFD_SEND_GHOST, ListEntry)->Ahead == 0)
        {
            AfdConsumeFrontGhost(FCB, &SendLength);
            continue;
        }

        /* Nothing of the first request is in the window (nor of those behind it): the bytes in front are no request's */
        if (IsListEmpty(&FCB->PendingIrpList[FUNCTION_SEND]) ||
            CONTAINING_RECORD(FCB->PendingIrpList[FUNCTION_SEND].Flink, IRP,
                              Tail.Overlay.ListEntry)->Tail.Overlay.DriverContext[3] == NULL)
        {
            AfdConsumeUnowned(FCB, &SendLength);
            continue;
        }

        NextIrpEntry = RemoveHeadList(&FCB->PendingIrpList[FUNCTION_SEND]);
        NextIrp = CONTAINING_RECORD(NextIrpEntry, IRP, Tail.Overlay.ListEntry);
        NextIrpSp = IoGetCurrentIrpStackLocation( NextIrp );
        SendReq = GetLockedData(NextIrp, NextIrpSp);

        TotalBytesCopied = (ULONG_PTR)NextIrp->Tail.Overlay.DriverContext[3];

        /* If we didn't get enough, keep waiting */
        if (TotalBytesCopied > SendLength)
        {
            /* Update the bytes left to send */
            TotalBytesCopied -= SendLength;
            NextIrp->Tail.Overlay.DriverContext[3] = (PVOID)TotalBytesCopied;

            /* Update the state variables */
            FCB->Send.BytesUsed -= SendLength;
            TotalBytesProcessed += SendLength;
            AfdAdvanceSendGhosts(FCB, SendLength);
            SendLength = 0;

            /* Pend the IRP */
            InsertHeadList(&FCB->PendingIrpList[FUNCTION_SEND],
                           &NextIrp->Tail.Overlay.ListEntry);
            break;
        }

        FCB->Send.BytesUsed -= TotalBytesCopied;
        TotalBytesProcessed += TotalBytesCopied;
        SendLength -= TotalBytesCopied;
        AfdAdvanceSendGhosts(FCB, (UINT)TotalBytesCopied);

        /* All that was copied is sent, but a whole send has more to copy: it stays queued
         * and is refilled below; what was sent beyond it is no request's */
        if (AfdSendNeedsFill(NextIrp) && NextIrp->Tail.Overlay.DriverContext[2] != NULL)
        {
            NextIrp->Tail.Overlay.DriverContext[3] = NULL;
            InsertHeadList(&FCB->PendingIrpList[FUNCTION_SEND],
                           &NextIrp->Tail.Overlay.ListEntry);
            continue;
        }

        ASSERT(NextIrp->IoStatus.Information != 0);

        NextIrp->IoStatus.Status = Status;

        AfdClearCancelRoutine(NextIrp);

        UnlockBuffers( SendReq->BufferArray,
                       SendReq->BufferCount,
                       FALSE );

        if (AfdRequestLocked(NextIrp)) UnlockRequest(NextIrp, NextIrpSp);

        IoCompleteRequest(NextIrp, IO_NETWORK_INCREMENT);
    }

    /* Nothing is left in the window, so nothing that no request waits for either */
    if (FCB->Send.BytesUsed == 0)
        AfdFreeSendGhosts(FCB);

    /* Copy into the window from the queued requests that have bytes left to copy, in their order and as far as
     * the window has room: a request is copied only when the ones before it are all in the window, so the stream
     * carries the bytes in the order of the requests. One that is copied already waits for its bytes to be sent */
    for (NextIrpEntry = FCB->PendingIrpList[FUNCTION_SEND].Flink;
         NextIrpEntry != &FCB->PendingIrpList[FUNCTION_SEND];
         NextIrpEntry = NextIrpEntry->Flink) {
        NextIrp = CONTAINING_RECORD(NextIrpEntry, IRP, Tail.Overlay.ListEntry);
        NextIrpSp = IoGetCurrentIrpStackLocation( NextIrp );
        SendReq = GetLockedData(NextIrp, NextIrpSp);
        Map = (PAFD_MAPBUF)(SendReq->BufferArray + SendReq->BufferCount);

        if (!AfdSendNeedsFill(NextIrp))
            continue;

        {
            BOOLEAN Whole = NextIrp->Tail.Overlay.DriverContext[2] != NULL;
            BOOLEAN Fill = TRUE;

            AFD_DbgPrint(MID_TRACE,("SendReq @ %p\n", SendReq));

            SpaceAvail = FCB->Send.Size - FCB->Send.BytesUsed;
            TotalBytesCopied = 0;
            FillFailed = FALSE;

            /* Count the total transfer size and what of it is left */
            SendLength = 0;
            for (i = 0; i < SendReq->BufferCount; i++)
            {
                SendLength = AfdSaturatedAdd(SendLength, SendReq->BufferArray[i].len);
            }
            Skip = NextIrp->IoStatus.Information;
            SendLength -= (UINT)Skip;

            /* Make sure we've got the space */
            if (SendLength > SpaceAvail)
            {
               /* Blocking sockets have to wait here, but a whole send takes what there is */
               if (!Whole && SendLength <= FCB->Send.Size &&
                   !((SendReq->AfdFlags & AFD_IMMEDIATE) || (FCB->NonBlocking)))
               {
                   AfdWriteBlocked(FCB);

                   Fill = FALSE;
               }

               /* Check if we can send anything */
               if (SpaceAvail == 0)
               {
                   AfdWriteBlocked(FCB);

                   /* We should never be non-overlapped and get to this point */
                   ASSERT(SendReq->AfdFlags & AFD_OVERLAPPED);

                   Fill = FALSE;
               }
            }

            if (Fill)
            {
                for( i = 0; SpaceAvail > 0 && i < SendReq->BufferCount; i++ ) {
                    /* Zero-length (or NULL) WSABUFs have no MDL: nothing to copy */
                    if (Map[i].Mdl == NULL || SendReq->BufferArray[i].len == 0)
                        continue;

                    /* Skip what an earlier refill copied */
                    if (Skip >= SendReq->BufferArray[i].len)
                    {
                        Skip -= SendReq->BufferArray[i].len;
                        continue;
                    }

                    BytesCopied = MIN(SendReq->BufferArray[i].len - (UINT)Skip, SpaceAvail);

                    Map[i].BufferAddress =
                       MmMapLockedPagesSpecifyCache( Map[i].Mdl, KernelMode, MmCached,
                                                     NULL, FALSE, NormalPagePriority );
                    if (Map[i].BufferAddress == NULL)
                    {
                        FillFailed = TRUE;
                        break;
                    }

                    RtlCopyMemory( FCB->Send.Window + FCB->Send.BytesUsed,
                                   (PUCHAR)Map[i].BufferAddress + Skip,
                                   BytesCopied );

                    MmUnmapLockedPages( Map[i].BufferAddress, Map[i].Mdl );

                    Skip = 0;
                    TotalBytesCopied += BytesCopied;
                    SpaceAvail -= BytesCopied;
                    FCB->Send.BytesUsed += BytesCopied;
                }

                NextIrp->IoStatus.Information += TotalBytesCopied;
                NextIrp->Tail.Overlay.DriverContext[3] =
                    (PVOID)((ULONG_PTR)NextIrp->Tail.Overlay.DriverContext[3] + TotalBytesCopied);

                /* The last byte of a send with MSG_OOB that is copied whole by now is urgent data */
                if (!FillFailed && (SendReq->TdiFlags & TDI_SEND_EXPEDITED) &&
                    TotalBytesCopied != 0 && TotalBytesCopied == SendLength)
                    FCB->SendUrgentOffset = FCB->Send.BytesUsed;

                if (FillFailed)
                {
                    /* Out of resources: a whole send ends with what it has copied */
                    if (Whole)
                        NextIrp->Tail.Overlay.DriverContext[2] = (PVOID)NextIrp->IoStatus.Information;

                    if (NextIrp->Tail.Overlay.DriverContext[3] == NULL)
                    {
                        /* Nothing of it is in the window, so no completion would ever come */
                        RemoveEntryList(&NextIrp->Tail.Overlay.ListEntry);
                        NextIrp->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
                        AfdClearCancelRoutine(NextIrp);
                        UnlockBuffers(SendReq->BufferArray, SendReq->BufferCount, FALSE);
                        if (AfdRequestLocked(NextIrp)) UnlockRequest(NextIrp, NextIrpSp);
                        IoCompleteRequest(NextIrp, IO_NETWORK_INCREMENT);
                    }

                    /* The requests behind it are copied when the next send completes */
                    break;
                }
            }

            /* It waits for room, or the window is full: the requests behind it wait for it */
            if (!Fill || AfdSendNeedsFill(NextIrp) || FCB->Send.BytesUsed >= FCB->Send.Size)
                break;
        }
    }

    if (FCB->Send.Size - FCB->Send.BytesUsed != 0 && !FCB->SendClosed &&
        IsListEmpty(&FCB->PendingIrpList[FUNCTION_SEND]))
    {
        FCB->PollState |= AFD_EVENT_SEND;
        FCB->PollStatus[FD_WRITE_BIT] = STATUS_SUCCESS;
        PollReeval( FCB->DeviceExt, FCB->FileObject );
    }
    else
    {
        AfdWriteBlocked(FCB);
    }


    /* Some data is still waiting */
    if( FCB->Send.BytesUsed )
    {
        Status = AfdTdiSendWindow(FCB, AfdTdiSendFlags(FCB));

        /* The transport was not asked: no completion follows */
        if (!NT_SUCCESS(Status) && !FCB->SendIrp.InFlightRequest)
            AfdReleaseCloseHold(FCB);
    }
    else
    {
        /* Nothing is waiting so try to complete a pending disconnect */
        RetryDisconnectCompletion(FCB);
    }

}

/* Hands the bytes of the window to the transport when no send of it is in flight. The state lock is held */
VOID AfdKickSendWindow( PAFD_FCB FCB ) {
    if (FCB->Send.BytesUsed != 0 && !FCB->SendIrp.InFlightRequest && !FCB->SendCompleteActive)
        AfdTdiSendWindow(FCB, AfdTdiSendFlags(FCB));
}

static NTSTATUS NTAPI SendComplete
( PDEVICE_OBJECT DeviceObject,
  PIRP Irp,
  PVOID Context ) {
    NTSTATUS Status = Irp->IoStatus.Status;
    ULONG_PTR Sent = Irp->IoStatus.Information;
    PAFD_FCB FCB = (PAFD_FCB)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    /*
     * The Irp parameter passed in is the IRP of the stream between AFD and
     * TDI driver. No thread owns it (TdiSendUnowned): it is freed here, and the
     * I/O manager is told to leave it alone.
     */

    AFD_DbgPrint(MID_TRACE,("Called, status %x, %u bytes used\n",
                            Irp->IoStatus.Status,
                            Irp->IoStatus.Information));

    if( !SocketAcquireStateLock( FCB ) )
    {
        AfdLeaveUnownedRequest(FCB ? &FCB->SendIrp : NULL, Irp);
        return STATUS_MORE_PROCESSING_REQUIRED;
    }

    ASSERT(FCB->SendIrp.InFlightRequest == Irp);
    FCB->SendIrp.InFlightRequest = NULL;
    /* Request is not in flight any longer: nothing else looks at it, it is freed under the lock that a cancel takes too */
    TdiFreeUnownedIrp(Irp);
    Irp = NULL;

    if( FCB->SendCompleteActive ) {
        /* The transport finished a send inside the send that an outer call of this routine makes
         * (a loopback connection does): leave it to that call, which loops, so that the stack does
         * not grow with every window of a large send */
        FCB->SendDeferred = TRUE;
        FCB->SendDeferredStatus = Status;
        FCB->SendDeferredBytes = Sent;
        SocketStateUnlock( FCB );
        return STATUS_MORE_PROCESSING_REQUIRED;
    }

    FCB->SendCompleteActive = TRUE;
    for(;;) {
        FCB->SendDeferred = FALSE;
        if (NT_SUCCESS(Status) && Sent != 0)
            AfdCloseHoldProgress(FCB);
        AfdSendCompleted( FCB, Status, Sent );
        if( !FCB->SendDeferred )
            break;
        Status = FCB->SendDeferredStatus;
        Sent = FCB->SendDeferredBytes;
    }
    FCB->SendCompleteActive = FALSE;

    /* A socket that was closed with bytes in its window is released once the transport has them all, or fails */
    if (FCB->CloseDrain &&
        (FCB->Send.BytesUsed == 0 || !NT_SUCCESS(Status) || FCB->SharedData.State == SOCKET_STATE_CLOSED))
        AfdReleaseCloseHold(FCB);

    SocketStateUnlock( FCB );

    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* The datagram of a cancelled send request is still in flight: it must not
 * complete whichever request now happens to head the list */
VOID AfdOrphanDatagramSend( PAFD_FCB FCB, PIRP Irp ) {
    PLIST_ENTRY Entry;

    for( Entry = FCB->DatagramSendList.Flink;
         Entry != &FCB->DatagramSendList;
         Entry = Entry->Flink ) {
        PAFD_DGRAM_SEND_CONTEXT Ctx =
            CONTAINING_RECORD(Entry, AFD_DGRAM_SEND_CONTEXT, ListEntry);
        if( Ctx->UserIrp == Irp )
            Ctx->UserIrp = NULL;
    }
}

/* Cancels every datagram still in the transport, each once. The socket state
 * lock is held. A cancel may complete its datagram inside IoCancelIrp, which
 * unlinks the entry (the lock is recursive), so the walk restarts after each. */
VOID AfdCancelDatagramSends( PAFD_FCB FCB ) {
    for(;;) {
        PLIST_ENTRY Entry;
        PAFD_DGRAM_SEND_CONTEXT Ctx = NULL;

        for( Entry = FCB->DatagramSendList.Flink;
             Entry != &FCB->DatagramSendList;
             Entry = Entry->Flink ) {
            PAFD_DGRAM_SEND_CONTEXT This =
                CONTAINING_RECORD(Entry, AFD_DGRAM_SEND_CONTEXT, ListEntry);
            if( !This->CancelRequested && This->TransportIrp ) {
                Ctx = This;
                break;
            }
        }
        if( !Ctx )
            return;
        Ctx->CancelRequested = TRUE;
        IoCancelIrp( Ctx->TransportIrp );
    }
}

static BOOLEAN DgramSendIsTracked( PAFD_FCB FCB, PAFD_DGRAM_SEND_CONTEXT Ctx ) {
    PLIST_ENTRY Entry;

    for( Entry = FCB->DatagramSendList.Flink;
         Entry != &FCB->DatagramSendList;
         Entry = Entry->Flink )
        if( CONTAINING_RECORD(Entry, AFD_DGRAM_SEND_CONTEXT, ListEntry) == Ctx )
            return TRUE;
    return FALSE;
}

static BOOLEAN DgramSendRequestQueued( PAFD_FCB FCB, PIRP Irp ) {
    PLIST_ENTRY Entry;

    for( Entry = FCB->PendingIrpList[FUNCTION_SEND].Flink;
         Entry != &FCB->PendingIrpList[FUNCTION_SEND];
         Entry = Entry->Flink )
        if( CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry) == Irp )
            return TRUE;
    return FALSE;
}

static IO_COMPLETION_ROUTINE PacketSocketSendComplete;
static NTSTATUS NTAPI PacketSocketSendComplete
( PDEVICE_OBJECT DeviceObject,
  PIRP Irp,
  PVOID Context ) {
    PAFD_DGRAM_SEND_CONTEXT Ctx = (PAFD_DGRAM_SEND_CONTEXT)Context;
    PAFD_FCB FCB = Ctx->FCB;
    PLIST_ENTRY NextIrpEntry;
    PIRP NextIrp;
    PAFD_SEND_INFO SendReq;

    UNREFERENCED_PARAMETER(DeviceObject);

    AFD_DbgPrint(MID_TRACE,("Called, status %x, %u bytes used\n",
                            Irp->IoStatus.Status,
                            Irp->IoStatus.Information));

    if( !SocketAcquireStateLock( FCB ) )
        return STATUS_FILE_CLOSED;

    /* This datagram is done; the request it belongs to is the one recorded
     * when it was sent (NULL when that request was cancelled meanwhile) */
    NextIrp = Ctx->UserIrp;
    RemoveEntryList( &Ctx->ListEntry );
    ExFreePoolWithTag( Ctx, TAG_AFD_DGRAM_SEND );

    /* Only clear the slot if it still names this request: another datagram
     * send may have replaced it while this one was in flight */
    if (FCB->SendIrp.InFlightRequest == Irp)
        FCB->SendIrp.InFlightRequest = NULL;
    /* Request is not in flight any longer */

    if( FCB->SharedData.State == SOCKET_STATE_CLOSED ) {
        /* Cleanup our IRP queue because the FCB is being destroyed */
        while( !IsListEmpty( &FCB->PendingIrpList[FUNCTION_SEND] ) ) {
            NextIrpEntry = RemoveHeadList(&FCB->PendingIrpList[FUNCTION_SEND]);
            NextIrp = CONTAINING_RECORD(NextIrpEntry, IRP, Tail.Overlay.ListEntry);
            /* its datagram may still be in flight: drop the stale pointer */
            AfdOrphanDatagramSend(FCB, NextIrp);
            SendReq = GetLockedData(NextIrp, IoGetCurrentIrpStackLocation(NextIrp));
            NextIrp->IoStatus.Status = STATUS_FILE_CLOSED;
            NextIrp->IoStatus.Information = 0;
            AfdClearCancelRoutine(NextIrp);
            UnlockBuffers(SendReq->BufferArray, SendReq->BufferCount, FALSE);
            UnlockRequest( NextIrp, IoGetCurrentIrpStackLocation( NextIrp ) );
            IoCompleteRequest( NextIrp, IO_NETWORK_INCREMENT );
        }
        SocketStateUnlock( FCB );
        return STATUS_FILE_CLOSED;
    }

    /* The owning request may be gone (cancelled, or completed by another
     * path); other requests stay queued for their own datagrams */
    if( !NextIrp || !DgramSendRequestQueued( FCB, NextIrp ) ) {
        AFD_DbgPrint(MIN_TRACE,("Datagram send completed with no pending request\n"));
        SocketStateUnlock( FCB );
        return STATUS_SUCCESS;
    }

    RemoveEntryList(&NextIrp->Tail.Overlay.ListEntry);

    SendReq = GetLockedData(NextIrp, IoGetCurrentIrpStackLocation(NextIrp));

    NextIrp->IoStatus.Status = Irp->IoStatus.Status;
    NextIrp->IoStatus.Information = Irp->IoStatus.Information;

    AfdClearCancelRoutine(NextIrp);

    UnlockBuffers(SendReq->BufferArray, SendReq->BufferCount, FALSE);

    UnlockRequest(NextIrp, IoGetCurrentIrpStackLocation(NextIrp));

    IoCompleteRequest(NextIrp, IO_NETWORK_INCREMENT);

    FCB->PollState |= AFD_EVENT_SEND;
    FCB->PollStatus[FD_WRITE_BIT] = STATUS_SUCCESS;
    PollReeval(FCB->DeviceExt, FCB->FileObject);

    SocketStateUnlock(FCB);

    return STATUS_SUCCESS;
}

/* Queue a datagram send request and hand its datagram to the transport,
 * recording which request the datagram completes. Returns FALSE, with the
 * request untouched, when the record cannot be allocated. Otherwise the
 * caller returns *Result: STATUS_PENDING when the request was queued (it
 * may have completed since), else the status of a request that was cancelled
 * before it could be queued and is completed already (it was not marked
 * pending). The socket state lock is held. */
static BOOLEAN AfdQueueDatagramSend
( PAFD_FCB FCB, PIRP Irp, PAFD_SEND_INFO_UDP SendReq,
  PTDI_CONNECTION_INFORMATION TargetAddress, PNTSTATUS Result ) {
    NTSTATUS Status;
    PIRP SavedInFlight;
    PAFD_DGRAM_SEND_CONTEXT Ctx;

    *Result = STATUS_PENDING;

    Ctx = ExAllocatePoolWithTag( NonPagedPool, sizeof(*Ctx), TAG_AFD_DGRAM_SEND );
    if( !Ctx )
        return FALSE;
    Ctx->FCB = FCB;
    Ctx->UserIrp = Irp;
    Ctx->TransportIrp = NULL;
    Ctx->CancelRequested = FALSE;

    AfdWriteBlocked(FCB);

    Status = QueueUserModeIrp(FCB, Irp, FUNCTION_SEND);
    if (Status != STATUS_PENDING)
    {
        /* Cancelled before it could be queued: completed by the cancel handler */
        ExFreePoolWithTag( Ctx, TAG_AFD_DGRAM_SEND );
        *Result = Status;
        return TRUE;
    }

    if (SendReq->BufferCount > 1)
    {
        AFD_DbgPrint(MIN_TRACE,("WARN: More than one buffer %ld\n", SendReq->BufferCount));
    }

    InsertTailList( &FCB->DatagramSendList, &Ctx->ListEntry );
    /* A failed hand-off must not erase an earlier datagram's slot */
    SavedInFlight = FCB->SendIrp.InFlightRequest;
    Status = TdiSendDatagram(&FCB->SendIrp.InFlightRequest,
                             FCB->AddressFile.Object,
                             SendReq->BufferArray[0].buf,
                             SendReq->BufferArray[0].len,
                             TargetAddress,
                             PacketSocketSendComplete,
                             Ctx);
    if (Status == STATUS_PENDING)
    {
        /* The completion needs the state lock, which this thread holds, so the
         * record is still listed unless the transport completed it inline */
        if (DgramSendIsTracked( FCB, Ctx ))
            Ctx->TransportIrp = FCB->SendIrp.InFlightRequest;
        return TRUE;
    }

    /* Not pending: normally the transport never took the datagram and the
     * completion routine did not run. If it did run, it consumed Ctx and
     * completed the request. */
    if (DgramSendIsTracked( FCB, Ctx ))
    {
        RemoveEntryList( &Ctx->ListEntry );
        ExFreePoolWithTag( Ctx, TAG_AFD_DGRAM_SEND );
        FCB->SendIrp.InFlightRequest = SavedInFlight;
    }
    else
        return TRUE;

    /* Earlier datagrams may still be queued: unlink this request, not the head */
    if (DgramSendRequestQueued( FCB, Irp ))
    {
        RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = ((Status == STATUS_SUCCESS) ? SendReq->BufferArray[0].len : 0);
        AfdClearCancelRoutine(Irp);
        UnlockBuffers(SendReq->BufferArray, SendReq->BufferCount, FALSE);
        UnlockRequest(Irp, IoGetCurrentIrpStackLocation(Irp));
        IoCompleteRequest(Irp, IO_NETWORK_INCREMENT);
    }
    return TRUE;
}

NTSTATUS NTAPI
AfdConnectedSocketWriteData(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                            PIO_STACK_LOCATION IrpSp, BOOLEAN Short) {
    NTSTATUS Status = STATUS_SUCCESS;
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    PAFD_SEND_INFO SendReq;
    UINT TotalBytesCopied = 0, i, SpaceAvail = 0, BytesCopied, SendLength;
    BOOLEAN Whole;
    KPROCESSOR_MODE LockMode;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Short);

    AFD_DbgPrint(MID_TRACE,("Called on %p\n", FCB));

    if( !SocketAcquireStateLock( FCB ) ) return LostSocket( Irp );

    /* A stream socket signals FD_WRITE when it is connected and again after a send that found no room for its
     * data (AfdWriteBlocked), not after each send (measured on Windows Server 2022: after a send that was taken
     * no FD_WRITE, and none comes with the FD_CLOSE of a reset); a datagram socket when it is bound or connected */

    if( FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS )
    {
        PAFD_SEND_INFO_UDP SendReq;
        PTDI_CONNECTION_INFORMATION TargetAddress;

        /* Without a peer there is nothing to send to, bound or not */
        if( !FCB->RemoteAddress )
        {
            return UnlockAndMaybeComplete( FCB, STATUS_INVALID_CONNECTION, Irp, 0 );
        }

        /* Check that the socket is bound */
        if( FCB->SharedData.State != SOCKET_STATE_BOUND )
        {
            AFD_DbgPrint(MIN_TRACE,("Invalid parameter\n"));
            return UnlockAndMaybeComplete( FCB, STATUS_INVALID_PARAMETER, Irp,
                                           0 );
        }

        /* Connected datagram sends use only the leading AFD_SEND_INFO fields */
        if( !AfdRequestLengthValid( Irp, IrpSp, FIELD_OFFSET(AFD_SEND_INFO_UDP, TdiRequest) ) )
            return UnlockAndMaybeComplete( FCB, STATUS_INVALID_PARAMETER, Irp, 0 );

        if( !(SendReq = LockRequest( Irp, IrpSp, FALSE, &LockMode )) )
            return UnlockAndMaybeComplete( FCB, STATUS_NO_MEMORY, Irp, 0 );

        /* The datagram is taken from BufferArray[0] below */
        if( SendReq->BufferCount == 0 )
            return UnlockAndMaybeComplete( FCB, STATUS_INVALID_PARAMETER, Irp, 0 );

        /* Must lock buffers before handing off user data */
        SendReq->BufferArray = LockBuffers( SendReq->BufferArray,
                                            SendReq->BufferCount,
                                            NULL, NULL,
                                            FALSE, FALSE, LockMode, NULL );

        if( !SendReq->BufferArray ) {
            return UnlockAndMaybeComplete( FCB, STATUS_ACCESS_VIOLATION,
                                           Irp, 0 );
        }

        Status = TdiBuildConnectionInfo( &TargetAddress, FCB->RemoteAddress );

        if( NT_SUCCESS(Status) ) {
            if (!AfdQueueDatagramSend(FCB, Irp, SendReq, TargetAddress, &Status)) {
                ExFreePoolWithTag(TargetAddress, TAG_AFD_TDI_CONNECTION_INFORMATION);
                UnlockBuffers(SendReq->BufferArray, SendReq->BufferCount, FALSE);
                return UnlockAndMaybeComplete( FCB, STATUS_NO_MEMORY, Irp, 0 );
            }

            ExFreePoolWithTag(TargetAddress, TAG_AFD_TDI_CONNECTION_INFORMATION);

            SocketStateUnlock(FCB);

            return Status;
        }
        else
        {
            UnlockBuffers(SendReq->BufferArray, SendReq->BufferCount, FALSE);
            return UnlockAndMaybeComplete( FCB, Status, Irp, 0 );
        }
    }

    /* The peer ended the connection and may have reset it since: nothing is outstanding to tell us */
    AfdCheckPeerReset(FCB, TRUE);

    if (FCB->PollState & AFD_EVENT_CLOSE)
    {
        AFD_DbgPrint(MIN_TRACE,("Connection reset by remote peer\n"));

        /* This is an unexpected remote disconnect */
        return UnlockAndMaybeComplete(FCB, FCB->PollStatus[FD_CLOSE_BIT], Irp, 0);
    }

    if (FCB->PollState & AFD_EVENT_ABORT)
    {
        AFD_DbgPrint(MIN_TRACE,("Connection aborted\n"));

        /* This is an abortive socket closure on our side */
        return UnlockAndMaybeComplete(FCB, FCB->PollStatus[FD_CLOSE_BIT], Irp, 0);
    }

    if (FCB->SendClosed)
    {
        AFD_DbgPrint(MIN_TRACE,("No more sends\n"));

        /* This is a graceful send closure */
        return UnlockAndMaybeComplete(FCB, STATUS_FILE_CLOSED, Irp, 0);
    }

    if( !AfdRequestLengthValid( Irp, IrpSp, sizeof(AFD_SEND_INFO) ) )
        return UnlockAndMaybeComplete
            ( FCB, STATUS_INVALID_PARAMETER, Irp, 0 );

    if( !(SendReq = LockRequest( Irp, IrpSp, FALSE, &LockMode )) )
        return UnlockAndMaybeComplete
            ( FCB, STATUS_NO_MEMORY, Irp, 0 );

    if( SendReq->BufferCount == 0 )
        return UnlockAndMaybeComplete
            ( FCB, STATUS_INVALID_PARAMETER, Irp, 0 );

    SendReq->BufferArray = LockBuffers( SendReq->BufferArray,
                                        SendReq->BufferCount,
                                        NULL, NULL,
                                        FALSE, FALSE, LockMode, NULL );

    if( !SendReq->BufferArray ) {
        return UnlockAndMaybeComplete( FCB, STATUS_ACCESS_VIOLATION,
                                       Irp, 0 );
    }

    /* A buffer that has a length but no address has no locked pages: the request names memory
     * that does not exist, and nothing of it may be copied */
    {
        PAFD_MAPBUF LockedMap = (PAFD_MAPBUF)(SendReq->BufferArray + SendReq->BufferCount);

        for( i = 0; i < SendReq->BufferCount; i++ ) {
            if( SendReq->BufferArray[i].len != 0 && LockedMap[i].Mdl == NULL ) {
                UnlockBuffers( SendReq->BufferArray, SendReq->BufferCount, FALSE );
                return UnlockAndMaybeComplete( FCB, STATUS_ACCESS_VIOLATION,
                                               Irp, 0 );
            }
        }
    }

    AFD_DbgPrint(MID_TRACE,("Socket state %u\n", FCB->SharedData.State));

    if( FCB->SharedData.State != SOCKET_STATE_CONNECTED ) {
        AFD_DbgPrint(MID_TRACE,("Socket not connected\n"));
        UnlockBuffers( SendReq->BufferArray, SendReq->BufferCount, FALSE );
        return UnlockAndMaybeComplete( FCB, STATUS_INVALID_CONNECTION, Irp, 0 );
    }

    /* Allocated by the first send on a connected socket, not when the socket is connected and not
     * by a send that fails because it is not (MakeSocketIntoConnection expects no send window) */
    if( !FCB->Send.Window )
    {
        FCB->Send.Window = ExAllocatePoolWithTag( PagedPool, FCB->Send.Size, TAG_AFD_DATA_BUFFER );
        if( !FCB->Send.Window )
        {
            UnlockBuffers( SendReq->BufferArray, SendReq->BufferCount, FALSE );
            return UnlockAndMaybeComplete( FCB, STATUS_NO_MEMORY, Irp, 0 );
        }
    }

    AFD_DbgPrint(MID_TRACE,("FCB->Send.BytesUsed = %u\n",
                            FCB->Send.BytesUsed));

    SpaceAvail = FCB->Send.Size - FCB->Send.BytesUsed;

    AFD_DbgPrint(MID_TRACE,("We can accept %u bytes\n",
                            SpaceAvail));

    /* Count the total transfer size */
    SendLength = 0;
    for (i = 0; i < SendReq->BufferCount; i++)
    {
        SendLength = AfdSaturatedAdd(SendLength, SendReq->BufferArray[i].len);
    }

    /* A stream send that the caller has no thread to continue (an event or a completion port) stays
     * queued until all of it is copied, as on Windows, also for a socket in non-blocking mode (msafd
     * asks for it only for an overlapped send, a plain send on such a socket takes what fits). The count
     * saturates only for a request AFD could not describe anyway */
    Whole = (SendReq->AfdFlags & AFD_SEND_WHOLE) &&
            (SendReq->AfdFlags & AFD_OVERLAPPED) &&
            SendLength != MAXULONG;

    /* An earlier whole send that is not copied yet goes first */
    if (SendLength != 0 && AfdSendQueueHasRemainder(FCB))
        SpaceAvail = 0;

    /* A send that cannot wait (AFD_IMMEDIATE, what msafd asks for on a non-blocking socket; no overlapped
     * request) takes what fits into the send window also while the transport holds an earlier send (which
     * happens once the peer's receive window is closed): it completes at once with those bytes, and fails as
     * WSAEWOULDBLOCK only when the window is full. The write state of the socket follows the free space of the
     * window, so select, WSAPoll and FD_WRITE never report a socket writable that fails the next send. */

    /* Make sure we've got the space */
    if (SendLength > SpaceAvail)
    {
        /* Blocking sockets have to wait here */
        if (SendLength <= FCB->Send.Size && !((SendReq->AfdFlags & AFD_IMMEDIATE) || (FCB->NonBlocking)))
        {
            AfdWriteBlocked(FCB);
            Irp->IoStatus.Information = 0;
            AfdSetSendState(Irp, Whole ? SendLength : 0, 0);
            return LeaveIrpUntilLater(FCB, Irp, FUNCTION_SEND);
        }

        /* Check if we can send anything */
        if (SpaceAvail == 0)
        {
            AfdWriteBlocked(FCB);

            /* Non-overlapped sockets will fail if we can send nothing */
            if (!(SendReq->AfdFlags & AFD_OVERLAPPED))
            {
                UnlockBuffers( SendReq->BufferArray, SendReq->BufferCount, FALSE );
                return UnlockAndMaybeComplete( FCB, STATUS_CANT_WAIT, Irp, 0 );
            }
            else
            {
                /* Overlapped sockets just pend */
                Irp->IoStatus.Information = 0;
                AfdSetSendState(Irp, Whole ? SendLength : 0, 0);
                return LeaveIrpUntilLater(FCB, Irp, FUNCTION_SEND);
            }
        }
    }

    /* The caller's memory is read through the locked pages (what the refill of a queued send does too),
     * not through the user address: another thread may unmap or free it while this one copies */
    {
        PAFD_MAPBUF CopyMap = (PAFD_MAPBUF)(SendReq->BufferArray + SendReq->BufferCount);
        BOOLEAN MapFailed = FALSE;

        for ( i = 0; SpaceAvail > 0 && i < SendReq->BufferCount; i++ )
        {
            PVOID Mapped;

            if (SendReq->BufferArray[i].len == 0 || CopyMap[i].Mdl == NULL)
                continue;

            BytesCopied = MIN(SendReq->BufferArray[i].len, SpaceAvail);

            AFD_DbgPrint(MID_TRACE,("Copying Buffer %u, %p:%u to %p\n",
                                    i,
                                    SendReq->BufferArray[i].buf,
                                    BytesCopied,
                                    FCB->Send.Window + FCB->Send.BytesUsed));

            Mapped = MmMapLockedPagesSpecifyCache(CopyMap[i].Mdl, KernelMode, MmCached,
                                                  NULL, FALSE, NormalPagePriority);
            if (Mapped == NULL)
            {
                MapFailed = TRUE;
                break;
            }

            RtlCopyMemory(FCB->Send.Window + FCB->Send.BytesUsed,
                          Mapped,
                          BytesCopied);
            MmUnmapLockedPages(Mapped, CopyMap[i].Mdl);

            TotalBytesCopied += BytesCopied;
            SpaceAvail -= BytesCopied;
            FCB->Send.BytesUsed += BytesCopied;
        }

        /* Out of resources before anything was taken: nothing is sent, nothing is queued */
        if (MapFailed && TotalBytesCopied == 0)
        {
            UnlockBuffers( SendReq->BufferArray, SendReq->BufferCount, FALSE );
            return UnlockAndMaybeComplete( FCB, STATUS_INSUFFICIENT_RESOURCES, Irp, 0 );
        }
    }

    Irp->IoStatus.Information = TotalBytesCopied;

    /* The last byte of a send with MSG_OOB that was copied whole is urgent data */
    if ((SendReq->TdiFlags & TDI_SEND_EXPEDITED) && TotalBytesCopied != 0 && TotalBytesCopied == SendLength)
        FCB->SendUrgentOffset = FCB->Send.BytesUsed;

    if( TotalBytesCopied == 0 ) {
        AFD_DbgPrint(MID_TRACE,("Empty send\n"));
        UnlockBuffers( SendReq->BufferArray, SendReq->BufferCount, FALSE );
        return UnlockAndMaybeComplete
        ( FCB, STATUS_SUCCESS, Irp, TotalBytesCopied );
    }

    if (SpaceAvail)
    {
        FCB->PollState |= AFD_EVENT_SEND;
        FCB->PollStatus[FD_WRITE_BIT] = STATUS_SUCCESS;
        PollReeval( FCB->DeviceExt, FCB->FileObject );
    }
    else
    {
        AfdWriteBlocked(FCB);
    }

    /* A send that cannot wait completes with what is in the window now. The transport takes the bytes when it
     * can (a closed peer window makes that long): AfdSendCompleted counts bytes that no request waits for */
    if (!Whole && (SendReq->AfdFlags & AFD_IMMEDIATE) && !(SendReq->AfdFlags & AFD_OVERLAPPED))
    {
        UnlockBuffers( SendReq->BufferArray, SendReq->BufferCount, FALSE );

        /* No request waits for these bytes: later requests must not be counted against them. Recorded before the
         * send to the transport, which can complete inside the call and take some of them */
        AfdAddSendGhost(FCB, FCB->Send.BytesUsed - TotalBytesCopied, TotalBytesCopied);

        if (!FCB->SendIrp.InFlightRequest)
        {
            AfdTdiSendWindow(FCB, 0);
        }

        return UnlockAndMaybeComplete( FCB, STATUS_SUCCESS, Irp, TotalBytesCopied );
    }

    /* A send whose bytes all went into the send window is complete at once, with the byte count, overlapped or on a
     * blocking socket (Windows: a send that fits the send buffer does not wait for the transport). The transport takes
     * the bytes of the window in the background; no request waits for them, so they are ghosts like those of a send
     * that cannot wait. A blocking send left queued here waited for the transport in an alertable wait, where the
     * completion routines of the thread's other requests ran inside the send instead of at its next alertable wait.
     * A send that asked to complete only once its data is with a peer on this machine (TransmitFile) stays queued:
     * the transport gets the delivery flag from the queued request (AfdTdiSendFlags) */
    if (TotalBytesCopied == SendLength && !(SendReq->AfdFlags & AFD_SEND_DELIVERED))
    {
        UnlockBuffers( SendReq->BufferArray, SendReq->BufferCount, FALSE );

        /* Recorded before the send to the transport, which can complete inside the call and take some of them:
         * recorded after it, those bytes were recorded nowhere */
        AfdAddSendGhost(FCB, FCB->Send.BytesUsed - TotalBytesCopied, TotalBytesCopied);

        if (!FCB->SendIrp.InFlightRequest)
        {
            AfdTdiSendWindow(FCB, 0);
        }

        return UnlockAndMaybeComplete( FCB, STATUS_SUCCESS, Irp, TotalBytesCopied );
    }

    /* We use the IRP tail for some temporary storage here */
    AfdSetSendState(Irp, Whole ? SendLength : 0, TotalBytesCopied);

    Status = QueueUserModeIrp(FCB, Irp, FUNCTION_SEND);
    if (Status == STATUS_PENDING && !FCB->SendIrp.InFlightRequest)
    {
        AfdTdiSendWindow(FCB, AfdTdiSendFlags(FCB));
    }

    SocketStateUnlock(FCB);

    /* A request cancelled before it could be queued is completed already and was not marked pending: its
       status, not STATUS_PENDING, else a WriteFile (deferred completion) is never completed for its caller */
    return Status;
}

NTSTATUS NTAPI
AfdPacketSocketWriteData(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                         PIO_STACK_LOCATION IrpSp) {
    NTSTATUS Status = STATUS_SUCCESS;
    PTDI_CONNECTION_INFORMATION TargetAddress;
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    PAFD_SEND_INFO_UDP SendReq;
    KPROCESSOR_MODE LockMode;
    PTRANSPORT_ADDRESS RemoteAddress;
    ULONG_PTR RemoteAddressBuf[(AFD_MAX_SEND_TA_LENGTH + sizeof(ULONG_PTR) - 1) / sizeof(ULONG_PTR)];

    UNREFERENCED_PARAMETER(DeviceObject);

    AFD_DbgPrint(MID_TRACE,("Called on %p\n", FCB));

    if( !SocketAcquireStateLock( FCB ) ) return LostSocket( Irp );

    /* A datagram socket signals FD_WRITE when it is bound or connected, not on each send */
    if( !(FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) )
        FCB->EventSelectDisabled &= ~AFD_EVENT_SEND;

    /* Check that the socket is bound */
    if( FCB->SharedData.State != SOCKET_STATE_BOUND &&
        FCB->SharedData.State != SOCKET_STATE_CREATED)
    {
        AFD_DbgPrint(MIN_TRACE,("Invalid socket state\n"));
        return UnlockAndMaybeComplete(FCB, STATUS_INVALID_PARAMETER, Irp, 0);
    }

    if (FCB->SendClosed)
    {
        AFD_DbgPrint(MIN_TRACE,("No more sends\n"));
        return UnlockAndMaybeComplete(FCB, STATUS_FILE_CLOSED, Irp, 0);
    }

    if( !AfdRequestLengthValid( Irp, IrpSp, sizeof(AFD_SEND_INFO_UDP) ) )
        return UnlockAndMaybeComplete(FCB, STATUS_INVALID_PARAMETER, Irp, 0);

    if( !(SendReq = LockRequest( Irp, IrpSp, FALSE, &LockMode )) )
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    /* The datagram is taken from BufferArray[0] below */
    if( SendReq->BufferCount == 0 )
        return UnlockAndMaybeComplete(FCB, STATUS_INVALID_PARAMETER, Irp, 0);

    /* The destination is a user pointer: capture and validate it once, and use
     * only the kernel copy from here on */
    Status = AfdCaptureSendAddress(Irp, &SendReq->TdiConnection,
                                   RemoteAddressBuf, &RemoteAddress);
    if( !NT_SUCCESS(Status) )
        return UnlockAndMaybeComplete(FCB, Status, Irp, 0);

    if (FCB->SharedData.State == SOCKET_STATE_CREATED)
    {
        if (FCB->LocalAddress)
        {
            ExFreePoolWithTag(FCB->LocalAddress, TAG_AFD_TRANSPORT_ADDRESS);
        }

        FCB->LocalAddress =
        TaBuildNullTransportAddress( RemoteAddress->Address[0].AddressType );

        if( FCB->LocalAddress ) {
            /* The explicit bind path builds AddressFrom before warming the
             * socket; the implicit bind must do the same. WarmSocketForBind
             * pre-posts a receive datagram with FCB->AddressFrom, and tcpip
             * dereferences it (DGReceiveDatagram), so leaving it NULL here
             * bugchecks the transport from an unbound raw sendto (T134). */
            /* One left by an earlier failed attempt describes that attempt's address (possibly of
             * another type, which the transport refuses as a filter): it is built again from this one.
             * Without an address file no receive uses it */
            if( FCB->AddressFrom && !FCB->AddressFile.Object )
            {
                ExFreePoolWithTag(FCB->AddressFrom, TAG_AFD_TDI_CONNECTION_INFORMATION);
                FCB->AddressFrom = NULL;
            }

            if( FCB->AddressFrom )
                Status = STATUS_SUCCESS;
            else
                Status = TdiBuildConnectionInfo( &FCB->AddressFrom,
                                                 FCB->LocalAddress );

            if( NT_SUCCESS(Status) )
                Status = WarmSocketForBind( FCB, AFD_SHARE_WILDCARD );

            if( NT_SUCCESS(Status) )
                FCB->SharedData.State = SOCKET_STATE_BOUND;
            else
                return UnlockAndMaybeComplete( FCB, Status, Irp, 0 );
        } else
            return UnlockAndMaybeComplete
            ( FCB, STATUS_NO_MEMORY, Irp, 0 );
    }

    SendReq->BufferArray = LockBuffers( SendReq->BufferArray,
                                        SendReq->BufferCount,
                                        NULL, NULL,
                                        FALSE, FALSE, LockMode, NULL );

    if( !SendReq->BufferArray )
        return UnlockAndMaybeComplete( FCB, STATUS_ACCESS_VIOLATION,
                                       Irp, 0 );

    AFD_DbgPrint
        (MID_TRACE,("RemoteAddress #%d Type %u\n",
                    RemoteAddress->TAAddressCount,
                    RemoteAddress->Address[0].AddressType));

    Status = TdiBuildConnectionInfo( &TargetAddress, RemoteAddress );

    /* Check the size of the Address given ... */

    if( NT_SUCCESS(Status) ) {
        if (!AfdQueueDatagramSend(FCB, Irp, SendReq, TargetAddress, &Status)) {
            ExFreePoolWithTag(TargetAddress, TAG_AFD_TDI_CONNECTION_INFORMATION);
            UnlockBuffers(SendReq->BufferArray, SendReq->BufferCount, FALSE);
            return UnlockAndMaybeComplete( FCB, STATUS_NO_MEMORY, Irp, 0 );
        }

        ExFreePoolWithTag(TargetAddress, TAG_AFD_TDI_CONNECTION_INFORMATION);

        SocketStateUnlock(FCB);

        return Status;
    }
    else
    {
        UnlockBuffers(SendReq->BufferArray, SendReq->BufferCount, FALSE);
        return UnlockAndMaybeComplete( FCB, Status, Irp, 0 );
    }
}
