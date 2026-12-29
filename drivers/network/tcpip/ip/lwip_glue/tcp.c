#include <debug.h>
#include <lwip/tcpip.h>

#include "lwip_glue.h"
#include <nitrotdi.h>
#include <loopback.h>

/* tcp_process_refused_data hands over data held while a connection waited to be accepted */
#include <lwip/priv/tcp_priv.h>
#include <lwip/inet_chksum.h>
#include <lwip_hooks.h>

static const char * const tcp_state_str[] = {
  "CLOSED",
  "LISTEN",
  "SYN_SENT",
  "SYN_RCVD",
  "ESTABLISHED",
  "FIN_WAIT_1",
  "FIN_WAIT_2",
  "CLOSE_WAIT",
  "CLOSING",
  "LAST_ACK",
  "TIME_WAIT"
};

/* The way that lwIP does multi-threading is really not ideal for our purposes but
 * we best go along with it unless we want another unstable TCP library. lwIP uses
 * a thread called the "tcpip thread" which is the only one allowed to call raw API
 * functions. Since this is the case, for each of our LibTCP* functions, we queue a request
 * for a callback to "tcpip thread" which calls our LibTCP*Callback functions. Yes, this is
 * a lot of unnecessary thread swapping and it could definitely be faster, but I don't want
 * to going messing around in lwIP because I have no desire to create another mess like oskittcp
 *
 * lwIP's core locking (LOCK_TCPIP_CORE) lets any thread call the raw API while it holds the core
 * lock, as the tcpip thread does while it runs these callbacks. Sends and received packets use it
 * to stay on their own threads; the other requests still go through the tcpip thread. */

extern KEVENT TerminationEvent;
extern NPAGED_LOOKASIDE_LIST MessageLookasideList;
extern NPAGED_LOOKASIDE_LIST QueueEntryLookasideList;

/* Required for ERR_T to NTSTATUS translation in receive error handling */
NTSTATUS TCPTranslateError(const err_t err);

void
LibTCPDumpPcb(PVOID SocketContext)
{
    struct tcp_pcb *pcb = (struct tcp_pcb*)SocketContext;
    unsigned int addr = lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(&pcb->remote_ip)));
    char Text[IP6ADDR_STRLEN_MAX];

    DbgPrint("\tState: %s\n", tcp_state_str[pcb->state]);
    if (IP_IS_V6_VAL(pcb->remote_ip))
    {
        DbgPrint("\tRemote: ([%s], %d)\n", ip6addr_ntoa_r(ip_2_ip6(&pcb->remote_ip), Text, sizeof(Text)),
                 pcb->remote_port);
        return;
    }
    DbgPrint("\tRemote: (%d.%d.%d.%d, %d)\n",
    (addr >> 24) & 0xFF,
    (addr >> 16) & 0xFF,
    (addr >> 8) & 0xFF,
    addr & 0xFF,
    pcb->remote_port);
}

/* Received data that owners have not read is held in nonpaged pool, and the receive windows allow megabytes of it per
 * connection: connections whose owners do not read could take all of the pool and leave the rest of the system unable
 * to allocate (5,000 peers did, on a 2 GB machine of either kind). What is counted is the pool actually held for data
 * nobody has read (LibTCPQueuedMem): the receive queues below, lwIP's out-of-order segments and its refused_data. The
 * windows announced are not counted: a window is what a peer may send, not memory, and a connection that receives
 * nothing holds nothing, however many there are. Three limits, from the nonpaged pool's maximum and the memory:
 *
 * - LibTCPRxGrow: below it a window doubles, up to the size asked for, each time the peer fills half of it, even if the
 *   owner does not read (a sender gets about 2 MB from an application that does not read, as on Windows). Past it, only
 *   owners that read make their windows grow; the others keep 64K (128K for loopback segments: LibTCPGrowWindow).
 * - LibTCPRxPressure: past it ("pressure") autotuning stops (LibTCPGrowWindow: a window that is past the size asked
 *   for does not double again). Nothing is taken back and nothing inside a window is dropped for it: a segment inside
 *   the window the peer was told is taken, because its sender may send what it was announced (a reader that stops
 *   reading for 30 s makes the peer's window shut, and the peer waits with zero-window probes; before this, the
 *   segments of such a reader were dropped unacknowledged, and a sender that gives up on unacknowledged data reset
 *   the connection after 19 s).
 * - LibTCPRxMax: the hard limit. Up to it every segment inside a window is taken. Past it a segment is taken only for a
 *   connection that holds nothing or whose owner waits for data, or whose owner reads and that holds no more than
 *   LIBTCP_RX_READER_FLOOR or twice what its owner read lately.
 * The owner reads (LibTCPOwnerReads) when it has taken more from the connection than its socket buffer holds, and took
 * something over the last one to two seconds (LibTCPReadLately). AFD moves what arrives into the socket buffer (8K, or
 * SO_RCVBUF) whether the application reads or not: only an application that reads makes it take more, and AFD waits
 * for data with a receive only while its buffer has room. A remote peer cannot make a local owner read; a new download
 * proves it with its first read.
 * A segment that is not taken is dropped before lwIP acknowledges it (tcp_receive, NITRO_TCP_RX_ADMIT): its sender
 * sends it again, as for any loss, and nothing announced is taken back. Nothing already queued is touched, and no
 * connection is refused. So the queues of connections whose owners do not read hold at most LibTCPRxMax, plus one
 * segment for each such connection that held nothing, whatever the windows announced add up to; what connections
 * whose owners read hold besides is at most what
 * they read over a few seconds (and their windows), and once an owner stops reading its connection gets no more. A
 * reader that keeps up holds less than it reads and is not refused a segment. */
static LONG64 LibTCPRxGrow = 3LL * 1024 * 1024;         /* until LibTCPInitQueueLimits runs: a 2 GB 32-bit machine */
static LONG64 LibTCPRxPressure = 6LL * 1024 * 1024;
static LONG64 LibTCPRxMax = 48LL * 1024 * 1024;

/* What a connection whose owner reads may hold past LibTCPRxMax however little it read lately (a download that starts
   gets its first segments in bursts) */
#define LIBTCP_RX_READER_FLOOR  0x8000
/* AFD's socket buffer of a stream socket that set no SO_RCVBUF: what an owner takes whether its application reads or not */
#define LIBTCP_RX_OWNER_BUFFER  0x2000
/* "Lately": what the owner read over the last 1 to 2 seconds (LibTCPReadLately), in 100 ns units */
#define LIBTCP_RX_READ_SPAN     10000000ULL

/* The largest nonpaged pool Mm gives this machine, as mm/ARM3/i386/init.c and mm/amd64/init.c size it from the
 * physical memory (a registry value for the pool's size is not looked at): on a 32-bit machine the initial pool
 * (256K and 32K for every MB above 4, at most 128 MB) plus 128 MB, at most 256 MB, 192 MB with 2 GB; on a 64-bit one
 * 1 MB and 400K for every MB above 4. */
static
ULONGLONG
LibTCPNonPagedMax(ULONGLONG Bytes)
{
    ULONGLONG Mb = Bytes >> 20, Max;

    if (Mb <= 4)
        return 1ULL << 20;
#ifdef _WIN64
    Max = (1ULL << 20) + (Mb - 4) * 400 * 1024;
    Max = min(Max, 128ULL << 30);
#else
    {
        ULONGLONG Initial = min((256ULL << 10) + (Mb - 4) * (32ULL << 10), 128ULL << 20);

        /* 1 MB, the PFN database (24 bytes a page), and 200K a MB from 496 MB on (at least 128 MB), 400K below */
        Max = (1ULL << 20) + (Bytes >> PAGE_SHIFT) * 24;
        if (Mb >= 496)
            Max = max(Max + (Mb - 4) * (200ULL << 10), 128ULL << 20);
        else
            Max += (Mb - 4) * (400ULL << 10);
        Max = min(Max, 256ULL << 20);
        if (Max > (128ULL << 20))
            Max = min(Max, Initial + (128ULL << 20));
    }
#endif
    return Max;
}

/* Sets the limits from the physical memory (PASSIVE_LEVEL, at start): LibTCPRxMax is a quarter of the nonpaged
 * pool's maximum and at most 3/32 of the memory (where memory, not address space, limits the pool); 48 MB on a
 * 2 GB 32-bit machine, 192 MB on a 2 GB 64-bit one. Autotuning stops at an eighth of it, growth on fill at a sixteenth:
 * what connections that came first take is what the later ones cannot have once LibTCPRxMax is reached, so 2,000
 * connections whose owners do not read hold about 160 MB on that 64-bit machine */
VOID
LibTCPInitQueueLimits(VOID)
{
    PPHYSICAL_MEMORY_RANGE Ranges = MmGetPhysicalMemoryRanges();
    ULONGLONG Bytes = 0, Max;
    ULONG i;

    if (Ranges)
    {
        for (i = 0; Ranges[i].BaseAddress.QuadPart || Ranges[i].NumberOfBytes.QuadPart; i++)
            Bytes += Ranges[i].NumberOfBytes.QuadPart;
        ExFreePool(Ranges);
    }
    if (!Bytes)
        return; /* unknown: the defaults stay */

    Max = min(LibTCPNonPagedMax(Bytes) / 4, Bytes / 32 * 3);
    LibTCPRxMax = (LONG64)Max;
    LibTCPRxPressure = (LONG64)(Max / 8);
    LibTCPRxGrow = (LONG64)(Max / 16);
}

/* Memory follows payload. A queued pbuf costs its data plus about 170 bytes (the pbuf, the headers of the glue's
 * allocator and of the pool, the queue entry): a 1-byte segment costs ~170 times its payload, so a queue counted in
 * payload bytes bounded nothing (a peer that sent 1-byte segments to a slow reader took 741 MB of pool through one
 * connection). The queues are therefore counted in the pool they hold (LibTCPQueuedMem, QUEUE_ENTRY.Mem), and a
 * segment below LIBTCP_COAL_MAX bytes (or a chain of pbufs that average below it, as lwIP hands over after a hole)
 * that arrives while data is already waiting is copied into a pooled chunk of LIBTCP_COAL_CHUNK bytes at the tail of
 * the queue and its pbufs are freed: every segment of an Ethernet frame is (a 1460-byte one costs 1.17 times its bytes
 * as it came, with the frame's headers). What a connection holds is then its payload times a small factor: ~1.04 for
 * data that was coalesced, 1.13 for segments of LIBTCP_COAL_MAX bytes and more (the 16K segments of loopback), plus one
 * segment queued as it came when the queue was empty (a reader that keeps up never pays for a copy). */
#define LIBTCP_COAL_MAX     2048
#define LIBTCP_COAL_CHUNK   3840    /* with the pbuf and the headers the block stays below a page of pool */
#define LIBTCP_ENTRY_MEM    (sizeof(QUEUE_ENTRY) + 16)

static volatile LONG64 LibTCPQueuedMem;
/* Segments not taken past LibTCPRxMax (LibTCPReceiveAdmit; for the debugger) */
static volatile LONG64 LibTCPRxDropped;

static err_t InternalRecvEventHandler(void *arg, PTCP_PCB pcb, struct pbuf *p, const err_t err);

/* The nonpaged pool a pbuf chain takes (the blocks of the glue's allocator; an estimate for a pbuf that is not one) */
static
ULONG
LibTCPPbufMem(struct pbuf *p)
{
    ULONG Mem = 0;
    SIZE_T Block;

    for (; p; p = p->next)
    {
        Block = LibMemoryBlockSize(p);
        Mem += Block ? (ULONG)Block : (ULONG)(sizeof(struct pbuf) + p->len + 48);
    }
    return Mem;
}

/* The entry leaves the queue: the memory it held is no longer waiting */
static
VOID
LibTCPQueueRelease(PCONNECTION_ENDPOINT Connection, PQUEUE_ENTRY qp)
{
    InterlockedExchangeAdd64(&LibTCPQueuedMem, -(LONG64)qp->Mem);
    InterlockedExchangeAdd(&Connection->QueuedBytes, -(LONG)qp->Mem);
}

static
void
LibTCPEmptyQueue(PCONNECTION_ENDPOINT Connection)
{
    PLIST_ENTRY Entry;
    PQUEUE_ENTRY qp = NULL;

    ReferenceObject(Connection);

    while (!IsListEmpty(&Connection->PacketQueue))
    {
        Entry = RemoveHeadList(&Connection->PacketQueue);
        qp = CONTAINING_RECORD(Entry, QUEUE_ENTRY, ListEntry);

        /* We're in the tcpip thread here so this is safe */
        LibTCPQueueRelease(Connection, qp);
        pbuf_free(qp->p);

        ExFreeToNPagedLookasideList(&QueueEntryLookasideList, qp);
    }

    DereferenceObject(Connection);
}

/* Copies the payload of @p into the coalescing chunk at the tail of the queue and into new chunks after it, and frees
 * @p. The chunks it needs are made before anything is copied: when one cannot be, the segment stays lwIP's whole
 * (ERR_MEM: lwIP keeps it and offers it again), so no byte is ever taken twice or lost. Called with data already
 * waiting (the tail is a chunk with room, or a plain segment). The object lock is taken here. */
static
err_t
LibTCPEnqueueCopy(PCONNECTION_ENDPOINT Connection, struct pbuf *p)
{
    LIST_ENTRY Fresh;
    PQUEUE_ENTRY qp, Tail = NULL;
    ULONG Len = p->tot_len, Room = 0, Need, Done = 0, n;
    LONG64 Mem = 0;

    InitializeListHead(&Fresh);
    LockObject(Connection);
    if (!IsListEmpty(&Connection->PacketQueue))
    {
        Tail = CONTAINING_RECORD(Connection->PacketQueue.Blink, QUEUE_ENTRY, ListEntry);
        if (Tail->Cap > Tail->p->tot_len)
            Room = Tail->Cap - Tail->p->tot_len;
        else
            Tail = NULL;
    }
    for (Need = Len > Room ? Len - Room : 0; Need; Need -= min(Need, (ULONG)LIBTCP_COAL_CHUNK))
    {
        struct pbuf *c = NULL;

        qp = (PQUEUE_ENTRY)ExAllocateFromNPagedLookasideList(&QueueEntryLookasideList);
        if (qp)
            c = pbuf_alloc(PBUF_RAW, LIBTCP_COAL_CHUNK, PBUF_RAM);
        if (!c)
        {
            if (qp)
                ExFreeToNPagedLookasideList(&QueueEntryLookasideList, qp);
            while (!IsListEmpty(&Fresh))
            {
                qp = CONTAINING_RECORD(RemoveHeadList(&Fresh), QUEUE_ENTRY, ListEntry);
                pbuf_free(qp->p);
                ExFreeToNPagedLookasideList(&QueueEntryLookasideList, qp);
            }
            UnlockObject(Connection);
            return ERR_MEM;
        }
        /* An empty chunk: its len grows as bytes are copied in, up to Cap (the block is LIBTCP_COAL_CHUNK long) */
        c->len = c->tot_len = 0;
        qp->p = c;
        qp->Offset = 0;
        qp->Cap = LIBTCP_COAL_CHUNK;
        qp->Mem = LibTCPPbufMem(c) + LIBTCP_ENTRY_MEM;
        Mem += qp->Mem;
        InsertTailList(&Fresh, &qp->ListEntry);
    }

    if (Tail && Room)
    {
        n = min(Room, Len);
        pbuf_copy_partial(p, (u8_t *)Tail->p->payload + Tail->p->len, (u16_t)n, 0);
        Tail->p->len += (u16_t)n;
        Tail->p->tot_len += (u16_t)n;
        Done = n;
    }
    while (!IsListEmpty(&Fresh))
    {
        qp = CONTAINING_RECORD(RemoveHeadList(&Fresh), QUEUE_ENTRY, ListEntry);
        n = min((ULONG)LIBTCP_COAL_CHUNK, Len - Done);
        pbuf_copy_partial(p, qp->p->payload, (u16_t)n, (u16_t)Done);
        qp->p->len = qp->p->tot_len = (u16_t)n;
        Done += n;
        InsertTailList(&Connection->PacketQueue, &qp->ListEntry);
    }
    ASSERT(Done == Len);
    /* Counted before readers can take what was added (they release what they take) */
    InterlockedExchangeAdd64(&LibTCPQueuedMem, Mem);
    InterlockedExchangeAdd(&Connection->QueuedBytes, (LONG)Mem);
    UnlockObject(Connection);

    pbuf_free(p);
    return ERR_OK;
}

/* Queues a received segment (or a chain lwIP joined after a hole) for the owner to read. The core lock is held. */
err_t LibTCPEnqueuePacket(PCONNECTION_ENDPOINT Connection, struct pbuf *p)
{
    PQUEUE_ENTRY qp;
    BOOLEAN Waiting;

    /* Small segments (pbufs that carry less than LIBTCP_COAL_MAX on average) are copied into the queue's chunks when
       data is already waiting; with an empty queue the reader is keeping up, and the segment is queued as it came */
    if (p->tot_len < (ULONG)LIBTCP_COAL_MAX * pbuf_clen(p))
    {
        LockObject(Connection);
        Waiting = !IsListEmpty(&Connection->PacketQueue);
        UnlockObject(Connection);
        if (Waiting)
            return LibTCPEnqueueCopy(Connection, p);
    }

    qp = (PQUEUE_ENTRY)ExAllocateFromNPagedLookasideList(&QueueEntryLookasideList);
    if (!qp)
        return ERR_MEM;

    qp->p = p;
    qp->Offset = 0;
    qp->Cap = 0;
    qp->Mem = LibTCPPbufMem(p) + LIBTCP_ENTRY_MEM;

    /* Counted before the segment is visible to readers, which release what they take */
    InterlockedExchangeAdd64(&LibTCPQueuedMem, qp->Mem);
    InterlockedExchangeAdd(&Connection->QueuedBytes, (LONG)qp->Mem);

    LockObject(Connection);
    InsertTailList(&Connection->PacketQueue, &qp->ListEntry);
    UnlockObject(Connection);

    return ERR_OK;
}

/* What the owner of @Connection took from its queue lately: over the last LIBTCP_RX_READ_SPAN to twice that (the mark
 * moves on once a span has passed; after two spans without a look, nothing). Reads count when the queue is read
 * (Consumed, object lock; read here without it: a stale value only delays a decision by one segment). The core lock
 * is held */
static
ULONG
LibTCPReadLately(PCONNECTION_ENDPOINT Connection)
{
    ULONGLONG Now = KeQueryInterruptTime(), Since = Now - Connection->ReadMarkTime;
    ULONG Consumed = Connection->Consumed;

    if (Since >= 2 * LIBTCP_RX_READ_SPAN)
    {
        Connection->ReadMarkOld = Connection->ReadMark = Consumed;
        Connection->ReadMarkTime = Now;
    }
    else if (Since >= LIBTCP_RX_READ_SPAN)
    {
        Connection->ReadMarkOld = Connection->ReadMark;
        Connection->ReadMark = Consumed;
        Connection->ReadMarkTime = Now;
    }
    return Consumed - Connection->ReadMarkOld;
}

/* Whether the owner of @Connection reads (see the limits above): it took more than its socket buffer holds, so its
 * application read (once is enough: ReadProven), and it took something lately (@Read, LibTCPReadLately). The core
 * lock is held */
static
BOOLEAN
LibTCPOwnerReads(PCONNECTION_ENDPOINT Connection, ULONG Read)
{
    ULONG Buffer = LIBTCP_RX_OWNER_BUFFER;

    if (!Connection->AutoTune && Connection->WndTarget > Buffer)
        Buffer = Connection->WndTarget;
    if (!Connection->ReadProven && Connection->Consumed > Buffer)
        Connection->ReadProven = TRUE;
    return Connection->ReadProven && Read != 0;
}

/* The connection of a pcb whose data goes to the glue's queue (NULL for one that waits for accept, whose data lwIP
 * keeps as refused_data, or one whose owner is gone) */
static
PCONNECTION_ENDPOINT
LibTCPRxConnection(struct tcp_pcb *pcb)
{
    return (pcb->recv == InternalRecvEventHandler) ? (PCONNECTION_ENDPOINT)pcb->callback_arg : NULL;
}

/* NITRO_TCP_RX_ADMIT: whether lwIP may take a segment of @Len sequence numbers from @Seqno (@p, its payload) for @pcb.
 * Called in tcp_receive before the segment is acknowledged or queued; returns 0 to drop it there unacknowledged.
 * See the limits above. The core lock is held */
int
LibTCPReceiveAdmit(struct tcp_pcb *pcb, u32_t Seqno, u32_t Len, struct pbuf *p)
{
    PCONNECTION_ENDPOINT Connection;
    LONG64 Total = LibTCPQueuedMem;
    ULONG Mem, Held, Read, Allowed;
    BOOLEAN Take, Reads, Waiting;

    /* Only new data inside the window is decided on: a duplicate, or a segment past the window, lwIP answers with
       what it expects next, as always */
    if (!TCP_SEQ_GT(Seqno + Len, pcb->rcv_nxt) || !TCP_SEQ_LT(Seqno, pcb->rcv_nxt + pcb->rcv_wnd))
        return 1;

    /* Up to the hard limit every segment inside the window the peer was told is taken, whoever its owner is: the
       window was announced, so its sender may send all of it and waits for the acknowledgements; a reader that is
       slow, or does not read for half a minute, fills its window and the peer then waits at a zero window. What
       bounds the queues is this limit, not the windows (see above) */
    Mem = LibTCPPbufMem(p) + (ULONG)LIBTCP_ENTRY_MEM;
    if (Total + Mem <= LibTCPRxMax)
        return 1;

    Connection = LibTCPRxConnection(pcb);
    Held = pcb->rx_ooseq_mem + pcb->rx_refused_mem + (Connection ? (ULONG)max(Connection->QueuedBytes, 0) : 0);
    Read = Connection ? LibTCPReadLately(Connection) : 0;
    Reads = Connection ? LibTCPOwnerReads(Connection, Read) : FALSE;
    Allowed = (Read > MAXULONG / 2) ? MAXULONG : 2 * Read;
    /* The owner waits for data: what arrives goes straight to its receive, unless urgent bytes are on their way to the
       owner, which the stream waits for (TCPRecvEventHandler). Read without the object lock: a stale answer only
       decides one segment. Only a segment in order goes to the receive: one behind a hole stays on the out-of-order
       queue while the receive keeps waiting, and the receive that waits is often AFD's own (it posts one at accept and
       connect while its buffer has room, whatever the application does), so a peer that leaves a hole would otherwise
       fill its whole window out of order past the limit, on every connection */
    Waiting = Connection && TCP_SEQ_LEQ(Seqno, pcb->rcv_nxt) && !IsListEmpty(&Connection->ReceiveRequest) &&
              !Connection->UrgentCompletion;

    if (Waiting)
        Take = TRUE;
    else
        Take = (Held == 0 || (Reads && Held + Mem <= max((ULONG)LIBTCP_RX_READER_FLOOR, Allowed)));

    if (!Take)
        InterlockedIncrement64(&LibTCPRxDropped);
    return Take;
}

/* NITRO_TCP_RX_SEG_CHARGE: @seg was made to go on @pcb's out-of-order queue: what it holds is counted until it is
 * freed (its pbuf may go on to the receive queue, which counts it again then). The core lock is held */
void
LibTCPReceiveSegCharge(struct tcp_pcb *pcb, struct tcp_seg *seg)
{
    if (!pcb || !seg->p)
        return;
    seg->rx_mem = LibTCPPbufMem(seg->p) + sizeof(struct tcp_seg) + 16;
    seg->rx_pcb = pcb;
    pcb->rx_ooseq_mem += seg->rx_mem;
    InterlockedExchangeAdd64(&LibTCPQueuedMem, seg->rx_mem);
}

/* NITRO_TCP_RX_SEG_RELEASE: the out-of-order segment is freed (its pcb still exists: a pcb's segments are freed before
 * it is). The core lock is held */
void
LibTCPReceiveSegRelease(struct tcp_seg *seg)
{
    ASSERT(seg->rx_pcb && seg->rx_pcb->rx_ooseq_mem >= seg->rx_mem);
    seg->rx_pcb->rx_ooseq_mem -= seg->rx_mem;
    InterlockedExchangeAdd64(&LibTCPQueuedMem, -(LONG64)seg->rx_mem);
    seg->rx_mem = 0;
    seg->rx_pcb = NULL;
}

/* NITRO_TCP_RX_REFUSED: @pcb's refused_data changed: what is counted for it becomes what it holds now. The core lock
 * is held */
void
LibTCPReceiveRefused(struct tcp_pcb *pcb)
{
    ULONG Mem = pcb->refused_data ? LibTCPPbufMem(pcb->refused_data) : 0;

    InterlockedExchangeAdd64(&LibTCPQueuedMem, (LONG64)Mem - (LONG64)pcb->rx_refused_mem);
    pcb->rx_refused_mem = Mem;
}

PQUEUE_ENTRY LibTCPDequeuePacket(PCONNECTION_ENDPOINT Connection)
{
    PLIST_ENTRY Entry;
    PQUEUE_ENTRY qp = NULL;

    if (IsListEmpty(&Connection->PacketQueue)) return NULL;

    Entry = RemoveHeadList(&Connection->PacketQueue);

    qp = CONTAINING_RECORD(Entry, QUEUE_ENTRY, ListEntry);

    return qp;
}

NTSTATUS LibTCPGetDataFromConnectionQueue(PCONNECTION_ENDPOINT Connection, PUCHAR RecvBuffer, UINT RecvLen, UINT *Received)
{
    PQUEUE_ENTRY qp;
    struct pbuf* p;
    NTSTATUS Status;
    UINT ReadLength, PayloadLength, Offset, Copied;

    (*Received) = 0;

    LockObject(Connection);

    if (!IsListEmpty(&Connection->PacketQueue))
    {
        while ((qp = LibTCPDequeuePacket(Connection)) != NULL)
        {
            p = qp->p;

            /* Calculate the payload length first */
            PayloadLength = p->tot_len;
            PayloadLength -= qp->Offset;
            Offset = qp->Offset;

            /* Check if we're reading the whole buffer */
            ReadLength = MIN(PayloadLength, RecvLen);
            ASSERT(ReadLength != 0);
            if (ReadLength != PayloadLength)
            {
                /* Save this one for later */
                qp->Offset += ReadLength;
                InsertHeadList(&Connection->PacketQueue, &qp->ListEntry);
                qp = NULL;
            }

            Copied = pbuf_copy_partial(p, RecvBuffer, ReadLength, Offset);
            ASSERT(Copied == ReadLength);

            /* Update trackers */
            RecvLen -= ReadLength;
            RecvBuffer += ReadLength;
            (*Received) += ReadLength;
            Connection->RecvCredit += ReadLength;
            Connection->Consumed += ReadLength;

            if (qp != NULL)
            {
                /* lwIP's memory functions may be called from any thread (SYS_LIGHTWEIGHT_PROT);
                 * the segment is ours since the receive callback took it */
                LibTCPQueueRelease(Connection, qp);
                pbuf_free(qp->p);

                ExFreeToNPagedLookasideList(&QueueEntryLookasideList, qp);
            }
            else
            {
                /* If we get here, it means we've filled the buffer */
                ASSERT(RecvLen == 0);
            }

            ASSERT((*Received) != 0);
            Status = STATUS_SUCCESS;

            if (!RecvLen)
                break;
        }
    }
    else
    {
        if (Connection->ReceiveShutdown)
            Status = Connection->ReceiveShutdownStatus;
        else
            Status = STATUS_PENDING;
    }

    UnlockObject(Connection);

    return Status;
}

/* The receive window. It shrinks as segments arrive and grows again with tcp_recved(), which is called
 * for the bytes the owner has read (RecvCredit, counted when the queue is read), not for those that
 * arrived: an owner that stops reading closes the window and the sender stalls once its share of the
 * buffer is full. The window of a connection is at most tcp_pcb.rcv_wnd_max, set from SO_RCVBUF. */

/* A connection starts with 64K (TCP_WND_DEFAULT: all its SYN can announce, and a peer may use all of it), and
 * a window is not taken back once announced: the smallest window is that, whatever SO_RCVBUF asks for */
#define LIBTCP_MIN_WINDOW TCP_WND_DEFAULT

/* The window of a connection whose owner set no SO_RCVBUF: 2 MB. Windows takes about that from a sender
 * while the application does not read, although SO_RCVBUF reads 64K (measured on Windows 10 22H2) */
#define LIBTCP_DEFAULT_WINDOW 0x200000

/* A smaller largest window (a later SO_RCVBUF below an earlier one) is reached as the peer uses the window it was
 * told: rcv_wnd_max goes down to the cap but never below rcv_wnd, which is what the peer may still send. lwIP takes
 * rcv_wnd == rcv_wnd_max as "nothing unread" (tcp_close_shutdown resets a connection otherwise, where a graceful
 * disconnect sends FIN) and tcp_recved cuts rcv_wnd to rcv_wnd_max, which would drop segments inside the announced
 * window. Called where rcv_wnd went down (data came) and before the window opens again. The core lock is held */
static
VOID
LibTCPApplyWindowCap(PCONNECTION_ENDPOINT Connection, PTCP_PCB pcb)
{
    if (!Connection->WndCap)
        return;
    if (pcb->rcv_wnd_max > Connection->WndCap)
        pcb->rcv_wnd_max = max(Connection->WndCap, (ULONG)pcb->rcv_wnd);
    if (pcb->rcv_wnd_max <= Connection->WndCap)
        Connection->WndCap = 0;
}

/* Opens the receive window by Bytes (as far as the connection's largest window allows) and announces it
 * once: tcp_recved() announces after each call, so a long run of calls is a burst of window updates. The core
 * lock is held */
static
VOID
LibTCPOpenWindow(PCONNECTION_ENDPOINT Connection, PTCP_PCB pcb, ULONG Bytes)
{
    tcpwnd_size_t Room;

    LibTCPApplyWindowCap(Connection, pcb);
    Room = TCP_WND_MAX(pcb) - pcb->rcv_wnd;
    if (pcb->rcv_wnd > TCP_WND_MAX(pcb))
        Room = 0;

    pcb->rcv_wnd += (tcpwnd_size_t)min(Bytes, Room);

    /* tcp_recved() would send a window update whenever the window has opened by a few segments. With a
     * large window the peer has room and the packet is waste (each one costs a guest exit: 20% of the speed
     * of a download); the update goes out on the next acknowledgement. It is sent when what the peer was told
     * is less than half of the largest window, the window being nearly shut or small.
     * After the peer's end (CLOSE_WAIT and the states behind it) nothing comes that needs a window. A peer that
     * has already dropped the connection answers the packet with a reset, and the reset costs the data that is
     * still to be read */
    {
        tcpwnd_size_t Max = TCP_WND_MAX(pcb);
        u32_t Inflation = tcp_update_rcv_ann_wnd(pcb);
        u32_t Left = TCP_SEQ_GT(pcb->rcv_ann_right_edge, pcb->rcv_nxt) ? pcb->rcv_ann_right_edge - pcb->rcv_nxt : 0;

        if (pcb->state < CLOSE_WAIT &&
            Inflation >= LWIP_MIN(TCP_WND_UPDATE_THRESHOLD, Max / 2) && Left < Max / 2)
        {
            tcp_ack_now(pcb);
            tcp_output(pcb);
        }
    }

    Connection->RecvWndNow = pcb->rcv_wnd;
    Connection->RecvWndMax = TCP_WND_MAX(pcb);
}

/* The core lock is held */
static
VOID
LibTCPReturnCreditLocked(PCONNECTION_ENDPOINT Connection)
{
    PTCP_PCB pcb;
    ULONG Credit;

    LockObject(Connection);
    pcb = Connection->SocketContext;
    Credit = Connection->RecvCredit;
    Connection->RecvCredit = 0;
    UnlockObject(Connection);

    /* No PCB: the connection is over, nothing is announced any more */
    if (!pcb || !Credit)
        return;

    LibTCPOpenWindow(Connection, pcb, Credit);
}

static
void
LibTCPReturnCreditCallback(void *arg)
{
    struct lwip_callback_msg *msg = arg;
    PCONNECTION_ENDPOINT Connection = msg->Input.Socket.Arg;

    LibTCPReturnCreditLocked(Connection);

    DereferenceObject(Connection);
    ExFreeToNPagedLookasideList(&MessageLookasideList, msg);
}

/* Gives lwIP the window of the bytes read from the queue. Called after the object lock is released,
 * from any thread that reads the queue (on the tcpip thread the core lock is already held) */
VOID
LibTCPReturnReceiveCredit(PCONNECTION_ENDPOINT Connection)
{
    struct lwip_callback_msg *msg;

    if (!Connection->RecvCredit)
        return;

    /* A reader that takes the core lock while the segments of a burst arrive waits for the receive worker,
     * which holds it for every one of them: the reader stalls for tens of milliseconds to a second, and with
     * it the window (a 200 MB download to a file ran 25% slower than before the window closed). While the
     * window is mostly open the credit waits for the next segment, which returns it under the lock the worker
     * has anyway; a window that is half shut or less is reopened by the reader. At the close of the connection
     * what is left is returned (LibTCPCloseCallback, LibTCPShutdownCallback). */
    if (!sys_tcpip_core_locked() && Connection->RecvWndMax && Connection->RecvWndNow > Connection->RecvWndMax / 2)
        return;

    if (sys_tcpip_core_locked())
    {
        LibTCPReturnCreditLocked(Connection);
    }
    else if (KeGetCurrentIrql() <= APC_LEVEL)
    {
        LOCK_TCPIP_CORE();
        LibTCPReturnCreditLocked(Connection);
        UNLOCK_TCPIP_CORE();
    }
    else
    {
        /* Too high for the core lock: the tcpip thread does it */
        msg = ExAllocateFromNPagedLookasideList(&MessageLookasideList);
        if (!msg)
            return; /* the credit stays and goes out with the next read */

        ReferenceObject(Connection);
        msg->Input.Socket.Arg = Connection;
        if (tcpip_callback_with_block(LibTCPReturnCreditCallback, msg, 0) != ERR_OK)
        {
            DereferenceObject(Connection);
            ExFreeToNPagedLookasideList(&MessageLookasideList, msg);
        }
    }
}

/* Lets the window grow with use (the core lock is held). Up to the window asked for (SO_RCVBUF, or
 * LIBTCP_DEFAULT_WINDOW; WndTarget) the connection keeps the 64K its SYN announced until it uses it: once its owner
 * has read half of it, or once its peer filled half of it (a default socket takes about 2 MB from a sender while its
 * owner does not read, as measured on Windows), doubling, while the receive queues hold less than LibTCPRxGrow. A
 * window of fewer than eight segments doubles past that too: a 64K window of loopback segments (16K) whose owner does
 * not read cannot announce what AFD took into its buffer (8K, less than a segment, so lwIP waits), and a 200 KB
 * blocking send to it (64K in AFD's send buffer and 72K in lwIP's) then waited for ever.
 * Granted at the first byte, a connection that receives a request now and then would let its peer fill 2 MB at any
 * time.
 * Past the window asked for, autotuning as Windows does (the same default socket took 2.7 MB from a sender that did
 * not read and 6.9 MB after it had read 64 MB): when the window shuts while the owner reads, the owner is slower than
 * the peer for a while (a download written to a file stalls for 0.3 to 1.7 s at a time), and the window doubles, up to
 * TCP_WND (32 MB), while the queues are below pressure. Before the window shut, such stalls were hidden by a queue
 * without limit: a 200 MB download ran 30% slower with a 2 MB window and as fast as before with a 32 MB one. An owner
 * that does not read gets no more. A SO_RCVBUF is kept as asked, as on Windows. A connection on its way down to a
 * smaller window asked for (WndCap) does not grow */
static
VOID
LibTCPGrowWindow(PCONNECTION_ENDPOINT Connection, PTCP_PCB pcb)
{
    ULONG Old = TCP_WND_MAX(pcb), Target = Connection->WndTarget, Want = 0, New;

    if (!Target || Connection->WndCap || !(pcb->flags & TF_WND_SCALE))
        return;

    if (Old < Target)
    {
        /* An owner that read half of it gets the window asked for at once; a peer that filled half of it while the
           owner did not read, a window twice as large: what many connections filled at the same moment while the
           queues were small is then one step each, not the whole size asked for */
        if (Connection->Consumed - Connection->AutoSeen >= Old / 2)
            Want = Target;
        else if (pcb->rcv_wnd <= Old / 2 && (LibTCPQueuedMem < LibTCPRxGrow || Old < 8 * (ULONG)pcb->mss))
            Want = min(Old * 2, Target);
    }
    else if (Connection->AutoTune && Old < TCP_WND && pcb->rcv_wnd < 2 * TCP_MSS &&
             Connection->Consumed != Connection->AutoSeen && LibTCPQueuedMem < LibTCPRxPressure)
    {
        Want = min(Old * 2, (ULONG)TCP_WND);
    }

    if (Want > Old)
    {
        Connection->AutoSeen = Connection->Consumed;
        pcb->rcv_wnd_max = Want;
        New = TCP_WND_MAX(pcb);
        if (New > Old)
            LibTCPOpenWindow(Connection, pcb, New - Old);
    }
}

/* Sets the largest receive window of an established connection (SO_RCVBUF, 0 for the default); PASSIVE_LEVEL.
 * A larger window is reached with use (LibTCPGrowWindow). A smaller one (a later SO_RCVBUF below an earlier one) is
 * reached as the peer uses what it was told (LibTCPApplyWindowCap) */
NTSTATUS
LibTCPSetReceiveWindow(PCONNECTION_ENDPOINT Connection, ULONG Size)
{
    PTCP_PCB pcb;
    NTSTATUS Status = STATUS_UNSUCCESSFUL;
    BOOLEAN Locked = sys_tcpip_core_locked();

    if (KeGetCurrentIrql() > APC_LEVEL)
        return STATUS_UNSUCCESSFUL;

    Connection->AutoTune = (Size == 0);
    if (Size == 0)
        Size = LIBTCP_DEFAULT_WINDOW;
    else if (Size < LIBTCP_MIN_WINDOW)
        Size = LIBTCP_MIN_WINDOW;
    if (Size > TCP_WND)
        Size = TCP_WND;

    if (!Locked)
        LOCK_TCPIP_CORE();

    LockObject(Connection);
    pcb = Connection->SocketContext;
    UnlockObject(Connection);

    if (pcb && pcb->state != LISTEN)
    {
        Connection->WndTarget = Size;
        Connection->AutoSeen = Connection->Consumed;

        /* A smaller SO_RCVBUF does not take back what was announced: the peer has data in flight inside
         * the window it was given, and a segment that no longer fits is dropped and comes back only by
         * retransmission with backed-off timeouts (a transfer that stalled for 20 s). The window shrinks
         * as segments arrive and is given back only up to the new limit (LibTCPOpenWindow) */
        if (Size < pcb->rcv_wnd_max)
        {
            Connection->WndCap = Size;
            LibTCPApplyWindowCap(Connection, pcb);
        }
        else
        {
            /* A smaller window asked for before is superseded by this one; data that came while the connection
               waited for accept may have used the first window already */
            Connection->WndCap = 0;
            LibTCPGrowWindow(Connection, pcb);
        }
        Connection->RecvWndNow = pcb->rcv_wnd;
        Connection->RecvWndMax = TCP_WND_MAX(pcb);

        Status = STATUS_SUCCESS;
    }

    if (!Locked)
        UNLOCK_TCPIP_CORE();

    return Status;
}

static
BOOLEAN
WaitForEventSafely(PRKEVENT Event)
{
    PVOID WaitObjects[] = {Event, &TerminationEvent};

    if (KeWaitForMultipleObjects(2,
                                 WaitObjects,
                                 WaitAny,
                                 Executive,
                                 KernelMode,
                                 FALSE,
                                 NULL,
                                 NULL) == STATUS_WAIT_0)
    {
        /* Signalled by the caller's event */
        return TRUE;
    }
    else /* if KeWaitForMultipleObjects() == STATUS_WAIT_1 */
    {
        /* Signalled by our termination event */
        return FALSE;
    }
}

/* Stack a request must have left to run lwIP on the caller's own thread */
#define LIBTCP_INLINE_STACK (KERNEL_STACK_SIZE / 2)

/* Runs a request callback under the core lock on the calling thread, as a send does, rather than
 * queueing it for the tcpip thread and waiting for the answer: that costs two thread switches per
 * request, and a connect, accept and close is eight of them. The tcpip thread runs the same callbacks
 * under the same lock, so they see the same state. With the lock held already (a request made from
 * an event handler) the callback just runs; with too little stack left it goes to the tcpip thread */
static
err_t
LibTCPDispatch(tcpip_callback_fn Function, void *Msg)
{
    if (sys_tcpip_core_locked())
    {
        Function(Msg);
        return ERR_OK;
    }

    if (IoGetRemainingStackSize() >= LIBTCP_INLINE_STACK)
    {
        LOCK_TCPIP_CORE();
        Function(Msg);
        UNLOCK_TCPIP_CORE();
        return ERR_OK;
    }

    return tcpip_callback_with_block(Function, Msg, 1);
}

static
err_t
InternalSendEventHandler(void *arg, PTCP_PCB pcb, const u16_t space)
{
    /* Make sure the socket didn't get closed */
    if (!arg) return ERR_OK;

    TCPSendEventHandler(arg, space);

    return ERR_OK;
}

static
err_t
InternalRecvEventHandler(void *arg, PTCP_PCB pcb, struct pbuf *p, const err_t err)
{
    PCONNECTION_ENDPOINT Connection = arg;

    /* Make sure the socket didn't get closed */
    if (!arg)
    {
        if (p)
            pbuf_free(p);

        return ERR_OK;
    }

    if (p)
    {
        /* On lookaside exhaustion let lwIP keep the pbuf and retry later
         * instead of dereferencing a NULL queue entry */
        if (LibTCPEnqueuePacket(Connection, p) != ERR_OK)
            return ERR_MEM;

        /* A peer on this machine gets every segment acknowledged at once. lwIP acknowledges every second
         * segment and the odd one after a timer tick; the sender's Nagle rule holds the short last segment of a
         * write back until everything before it is acknowledged, so a program that waits for its data before
         * it writes more (one 8K write is five full segments and a short one) waits a tick per write: 2 MB/s
         * for a loopback loop that does 50 MB/s when the window update of every segment used to acknowledge
         * it. Where the round trip costs nothing the extra packet is free */
        if ((ip_addr_isloopback(&pcb->remote_ip) || ip_addr_cmp(&pcb->remote_ip, &pcb->local_ip)) &&
            !LoopDataFollows(pcb))
            tcp_ack_now(pcb);

        /* The window shrank by what came: a smaller window asked for comes closer, or the window grows with use */
        LibTCPApplyWindowCap(Connection, pcb);
        LibTCPGrowWindow(Connection, pcb);

        Connection->RecvWndNow = pcb->rcv_wnd;
        Connection->RecvWndMax = TCP_WND_MAX(pcb);

        /* The window is given back as the data is read (LibTCPReturnReceiveCredit), not now:
         * a reader that stops reading closes the window, as on Windows */
        TCPRecvEventHandler(arg);
    }
    else if (err == ERR_OK)
    {
        /* Complete pending reads with 0 bytes to indicate a graceful closure,
         * but note that send is still possible in this state so we don't close the
         * whole socket here (by calling tcp_close()) as that would violate TCP specs
         */
        Connection->ReceiveShutdown = TRUE;
        Connection->ReceiveShutdownStatus = STATUS_SUCCESS;

        /* No urgent data comes after the end of the stream: the receive that waits for it ends with no byte */
        LockObject(Connection);
        FlushUrgentQueue(Connection, STATUS_SUCCESS);
        UnlockObject(Connection);

        /* If we already did a send shutdown, we're in TIME_WAIT so we can't use this PCB anymore */
        if (Connection->SendShutdown)
        {
            Connection->SocketContext = NULL;
            tcp_arg(pcb, NULL);
        }

        /* Indicate the graceful close event */
        TCPRecvEventHandler(arg);

        /* If the PCB is gone, clean up the connection */
        if (Connection->SendShutdown)
        {
            TCPFinEventHandler(Connection, ERR_CLSD);
        }
    }

    return ERR_OK;
}

static
void
InternalUrgEventHandler(void *arg, PTCP_PCB pcb)
{
    /* Make sure the socket didn't get closed */
    if (!arg) return;

    TCPUrgEventHandler(arg, pcb);
}

ULONG
LibTCPTakeUrgent(PTCP_PCB pcb, PUCHAR Buffer, ULONG BufferLength)
{
    u8_t b;
    u32_t p;
    ULONG Taken = 0;

    ASSERT(sys_tcpip_core_locked());

    if (BufferLength < sizeof(NITRO_OOB_ENTRY))
    {
        /* One byte, no position */
        if (BufferLength != 0 && tcp_urg_take(pcb, &b, &p))
        {
            *Buffer = b;
            Taken = 1;
        }
        return Taken;
    }

    while (BufferLength - Taken >= sizeof(NITRO_OOB_ENTRY) && tcp_urg_take(pcb, &b, &p))
    {
        NITRO_OOB_ENTRY Entry;

        RtlZeroMemory(&Entry, sizeof(Entry));
        Entry.Pos = p;
        Entry.Byte = b;
        RtlCopyMemory(Buffer + Taken, &Entry, sizeof(Entry));
        Taken += sizeof(Entry);
    }
    return Taken;
}

/* The receive of urgent data: the bytes if the peer sent some that nobody has read, else the request waits for them.
 * Queued under the core lock, so the urgent event that gives the bytes cannot come between the look and the queuing */
NTSTATUS
LibTCPReceiveUrgent(PCONNECTION_ENDPOINT Connection, PUCHAR Buffer, ULONG BufferLength, PULONG Received, PTDI_BUCKET Bucket)
{
    PTCP_PCB pcb;
    NTSTATUS Status;
    ULONG Taken;

    *Received = 0;

    LOCK_TCPIP_CORE();

    pcb = Connection->SocketContext;
    if (pcb && pcb->state == LISTEN)
    {
        /* A listener has no urgent data (and its pcb is the smaller struct tcp_pcb_listen) */
        Status = STATUS_INVALID_DEVICE_STATE;
    }
    else if (pcb && (Taken = LibTCPTakeUrgent(pcb, Buffer, BufferLength)) != 0)
    {
        *Received = Taken;
        Status = STATUS_SUCCESS;
    }
    else if (!pcb || Connection->ReceiveShutdown)
    {
        /* Nothing more will come */
        Status = STATUS_SUCCESS;
    }
    else
    {
        LockObject(Connection);
        InsertTailList(&Connection->OobRequest, &Bucket->Entry);
        UnlockObject(Connection);
        Status = STATUS_PENDING;
    }

    UNLOCK_TCPIP_CORE();

    return Status;
}

void
LibTCPSetOobInline(PCONNECTION_ENDPOINT Connection, BOOLEAN Inline)
{
    PTCP_PCB pcb;
    BOOLEAN Locked = sys_tcpip_core_locked();

    /* The core lock is taken at PASSIVE or APC level only (sys_lock_tcpip_core) */
    if (!Locked && KeGetCurrentIrql() > APC_LEVEL)
        return;

    if (!Locked)
        LOCK_TCPIP_CORE();

    pcb = Connection->SocketContext;
    /* A listen pcb is the smaller struct tcp_pcb_listen: it has no urgent state (the listener's own option is
       TCPSetListenOobInline) */
    if (pcb && pcb->state != LISTEN)
        tcp_urg_inline(pcb, Inline ? 1 : 0);

    if (!Locked)
        UNLOCK_TCPIP_CORE();
}

/* A SYN whose sequence number is above everything the previous connection on its 4-tuple received may
 * reopen that connection from TIME-WAIT (the sequence-number rule of RFC 6191), when the new initial
 * sequence number is above everything the old connection sent (RFC 1122 4.2.2.13). lwIP answers such a
 * SYN with an ACK (or a reset, inside the old receive window) for the whole of TIME-WAIT
 * (2 * TCP_MSL), so a client that reuses its port within that time cannot connect. The timestamp rule
 * of RFC 6191 is not used: lwIP does not reject old segments by their timestamps (PAWS), so only the
 * sequence numbers keep the two connections apart */

/* What an ended TIME-WAIT still protects until the new connection is accepted or the time it had left
   has passed: no SYN at or below the old receive sequence gets through, and no open of the 4-tuple
   starts below the old send sequence, even after an attempt to open the new connection fails */
typedef struct _TIME_WAIT_REOPEN
{
    LIST_ENTRY ListEntry;
    struct _TIME_WAIT_REOPEN *HashNext;
    ip_addr_t LocalIp;
    ip_addr_t RemoteIp;
    u16_t LocalPort;
    u16_t RemotePort;
    u32_t RcvNxt;
    u32_t IssFloor;
    /* Interrupt time: tcp_ticks stops when lwIP has no active or TIME-WAIT PCB, and the system time
       can be set */
    ULONGLONG Expires;
} TIME_WAIT_REOPEN, *PTIME_WAIT_REOPEN;

/* Beyond this, a SYN finds the TIME-WAIT as before */
#define MAX_TIME_WAIT_REOPENS 4096

/* ListEntry orders the records by creation; the hash finds the record of a 4-tuple without a walk */
#define REOPEN_HASH_SIZE 256

static LIST_ENTRY TimeWaitReopens = { &TimeWaitReopens, &TimeWaitReopens };
static PTIME_WAIT_REOPEN TimeWaitReopenHash[REOPEN_HASH_SIZE];
static ULONG TimeWaitReopenCount;

static
PTIME_WAIT_REOPEN *
LibTCPReopenBucket(const ip_addr_t *RemoteIp, u16_t LocalPort, u16_t RemotePort)
{
    u32_t h = (((u32_t)LocalPort << 16) | RemotePort) * 2654435761UL;

    if (IP_IS_V6_VAL(*RemoteIp))
    {
        const ip6_addr_t *Remote6 = ip_2_ip6(RemoteIp);

        h ^= Remote6->addr[0] ^ Remote6->addr[1] ^ Remote6->addr[2] ^ Remote6->addr[3];
    }
    else
    {
        h ^= ip4_addr_get_u32(ip_2_ip4(RemoteIp));
    }
    h ^= h >> 16;
    return &TimeWaitReopenHash[h & (REOPEN_HASH_SIZE - 1)];
}

static
VOID
LibTCPFreeReopen(PTIME_WAIT_REOPEN Reopen)
{
    PTIME_WAIT_REOPEN *Link = LibTCPReopenBucket(&Reopen->RemoteIp, Reopen->LocalPort, Reopen->RemotePort);

    while (*Link != Reopen)
        Link = &(*Link)->HashNext;
    *Link = Reopen->HashNext;
    RemoveEntryList(&Reopen->ListEntry);
    TimeWaitReopenCount--;
    ExFreePoolWithTag(Reopen, LWIP_REOPEN_TAG);
}

/* Frees records whose time has passed, oldest first. The records are in creation order and their
   times are close to that order, so a few at the head are enough on each call; All frees every one
   (used when the table is full) */
static
VOID
LibTCPExpireReopens(ULONGLONG Now, BOOLEAN All)
{
    PLIST_ENTRY Entry, Next;
    PTIME_WAIT_REOPEN Reopen;
    ULONG Budget = 8;

    for (Entry = TimeWaitReopens.Flink; Entry != &TimeWaitReopens; Entry = Next)
    {
        Next = Entry->Flink;
        Reopen = CONTAINING_RECORD(Entry, TIME_WAIT_REOPEN, ListEntry);
        if (Now >= Reopen->Expires)
            LibTCPFreeReopen(Reopen);
        else if (!All)
            break;
        if (!All && --Budget == 0)
            break;
    }
}

/* The record of a 4-tuple, if its time has not passed; frees the records whose time has */
static
PTIME_WAIT_REOPEN
LibTCPFindReopen(const ip_addr_t *LocalIp, u16_t LocalPort, const ip_addr_t *RemoteIp, u16_t RemotePort)
{
    PTIME_WAIT_REOPEN *Link, Reopen;
    ULONGLONG Now = KeQueryInterruptTime();

    LibTCPExpireReopens(Now, FALSE);
    for (Link = LibTCPReopenBucket(RemoteIp, LocalPort, RemotePort); (Reopen = *Link) != NULL; )
    {
        if (Now >= Reopen->Expires)
        {
            LibTCPFreeReopen(Reopen);
            continue;
        }
        if (Reopen->LocalPort == LocalPort && Reopen->RemotePort == RemotePort &&
            ip_addr_eq(&Reopen->LocalIp, LocalIp) && ip_addr_eq(&Reopen->RemoteIp, RemoteIp))
        {
            return Reopen;
        }
        Link = &Reopen->HashNext;
    }
    return NULL;
}

/* Called by LibIPShutdown once lwIP has stopped */
VOID
LibTCPFreeTimeWaitReopens(VOID)
{
    while (!IsListEmpty(&TimeWaitReopens))
        LibTCPFreeReopen(CONTAINING_RECORD(TimeWaitReopens.Flink, TIME_WAIT_REOPEN, ListEntry));
}

static
u16_t
LibTCPSegmentChecksum(const ip4_addr_t *Src, const ip4_addr_t *Dest, const void *Segment, u16_t Length)
{
    /* inet_chksum returns the complement of the sum */
    u32_t Sum = (u16_t)~inet_chksum(Segment, Length);

    Sum += (ip4_addr_get_u32(Src) & 0xFFFF) + (ip4_addr_get_u32(Src) >> 16);
    Sum += (ip4_addr_get_u32(Dest) & 0xFFFF) + (ip4_addr_get_u32(Dest) >> 16);
    Sum += lwip_htons(IP_PROTO_TCP) + lwip_htons(Length);
    Sum = FOLD_U32T(Sum);
    Sum = FOLD_U32T(Sum);
    return (u16_t)~Sum;
}

/* The room the owner of a listener (AFD) states with a listen request takes effect here, under the core lock, before a
   SYN is looked at: the claim that also applies it is posted to the lwIP thread, while a connect and the received
   packets run on the thread that has them. Connections the listener admits until then would not count against it */
void
LibTCPApplyListenRoom(struct tcp_pcb_listen *lpcb)
{
    PCONNECTION_ENDPOINT Listener = lpcb->callback_arg;
    LONG Room;

    if (!Listener || !Listener->ListenRoom)
        return;

    Room = InterlockedExchange(&Listener->ListenRoom, 0);
    if (Room)
    {
        Listener->RoomManaged = TRUE;
        lpcb->backlog = (u8_t)min(Room - 1, 0xFF);
    }
}

/* Whether the listener that tcp_input would choose can take a new connection */
static
struct tcp_pcb_listen *
LibTCPFindListener(const ip_addr_t *Dest, u16_t Port, struct netif *inp)
{
    struct tcp_pcb_listen *lpcb, *Any = NULL, *AnyType = NULL;

    for (lpcb = tcp_listen_pcbs.listen_pcbs; lpcb != NULL; lpcb = lpcb->next)
    {
        if ((lpcb->netif_idx != NETIF_NO_INDEX && lpcb->netif_idx != netif_get_index(inp)) ||
            lpcb->local_port != Port)
        {
            continue;
        }
        /* A segment of one family: tcp_input takes the listeners of that family, then a dual stack
           (IPADDR_TYPE_ANY) one, never one of the other family */
        if (IP_IS_ANY_TYPE_VAL(lpcb->local_ip))
            AnyType = lpcb;
        else if (IP_GET_TYPE(&lpcb->local_ip) != IP_GET_TYPE(Dest))
            continue;
        else if (ip_addr_isany(&lpcb->local_ip))
            Any = lpcb;
        else if (ip_addr_eq(&lpcb->local_ip, Dest))
            break;
    }
    if (!lpcb)
        lpcb = Any ? Any : AnyType;
    if (lpcb)
        LibTCPApplyListenRoom(lpcb);
    return lpcb;
}

static
BOOLEAN
LibTCPListenerHasRoom(const ip_addr_t *Dest, u16_t Port, struct netif *inp)
{
    struct tcp_pcb_listen *lpcb = LibTCPFindListener(Dest, Port, inp);

    if (!lpcb)
        return FALSE;
#if TCP_LISTEN_BACKLOG
    return lpcb->accepts_pending < lpcb->backlog;
#else
    return TRUE;
#endif
}

/* A SYN that a listener without room drops: lwIP would drop it too, silently, and the peer sends it
   again. Windows ends a loopback connect that finds the backlog full with WSAECONNREFUSED after its
   retries, so a loopback SYN that comes again from the same peer port is answered with a reset.
   Other peers keep retrying until their own timeout. Under the core lock */
#define MAX_DROPPED_SYNS 128
#define DROPPED_SYN_LIFETIME (10LL * 1000 * 10000)

static struct
{
    ip4_addr_t Src;
    u16_t SrcPort, DestPort;
    ULONGLONG Expires;
} DroppedSyns[MAX_DROPPED_SYNS];
static ULONG DroppedSynCount;

/* Takes the record out when it is there; FALSE when this peer port was not dropped before */
static
BOOLEAN
LibTCPTakeDroppedSyn(const ip4_addr_t *Src, u16_t SrcPort, u16_t DestPort, ULONGLONG Now)
{
    ULONG i;
    BOOLEAN Found = FALSE;

    for (i = 0; i < MAX_DROPPED_SYNS && DroppedSynCount; i++)
    {
        if (!DroppedSyns[i].Expires)
            continue;
        if (DroppedSyns[i].Expires < Now)
        {
            DroppedSyns[i].Expires = 0;
            DroppedSynCount--;
        }
        else if (DroppedSyns[i].SrcPort == SrcPort && DroppedSyns[i].DestPort == DestPort &&
                 ip4_addr_eq(&DroppedSyns[i].Src, Src))
        {
            DroppedSyns[i].Expires = 0;
            DroppedSynCount--;
            Found = TRUE;
        }
    }
    return Found;
}

static
VOID
LibTCPRememberDroppedSyn(const ip4_addr_t *Src, u16_t SrcPort, u16_t DestPort, ULONGLONG Now)
{
    ULONG i;

    for (i = 0; i < MAX_DROPPED_SYNS; i++)
    {
        if (!DroppedSyns[i].Expires || DroppedSyns[i].Expires < Now)
        {
            if (DroppedSyns[i].Expires)
                DroppedSynCount--;
            ip4_addr_copy(DroppedSyns[i].Src, *Src);
            DroppedSyns[i].SrcPort = SrcPort;
            DroppedSyns[i].DestPort = DestPort;
            DroppedSyns[i].Expires = Now + DROPPED_SYN_LIFETIME;
            DroppedSynCount++;
            return;
        }
    }
}

/* A plain SYN for a listener that has no room is consumed: dropped, or refused when it is a retry */
static
int
LibTCPFullListenerSyn(struct pbuf *p, struct netif *inp, const ip4_addr_t *Src, const ip4_addr_t *Dest,
                      u16_t SrcPort, u16_t DestPort, u32_t SeqNo, u8_t Flags)
{
    struct tcp_pcb_listen *lpcb;
    struct tcp_pcb *Active;
    ip_addr_t DestAddr;
    ULONGLONG Now;
    BOOLEAN Loopback;

    /* Only a plain SYN that ip4_input delivers on this interface */
    if (Flags != TCP_SYN || !netif_is_up(inp) ||
        (!ip4_addr_eq(Dest, netif_ip4_addr(inp)) &&
         !(ip4_addr_isloopback(Dest) && ip4_addr_isloopback(netif_ip4_addr(inp)))) ||
        ip4_addr_isbroadcast(Src, inp) || ip4_addr_ismulticast(Src))
    {
        return 0;
    }

    ip_addr_copy_from_ip4(DestAddr, *Dest);
    lpcb = LibTCPFindListener(&DestAddr, DestPort, inp);
    if (!lpcb)
        return 0;

    Now = KeQueryInterruptTime();
    if (lpcb->accepts_pending < lpcb->backlog)
    {
        /* This peer found room: nothing is left to refuse */
        if (DroppedSynCount)
            LibTCPTakeDroppedSyn(Src, SrcPort, DestPort, Now);
        return 0;
    }

    /* A SYN sent again by a peer whose connection is being set up answers with its SYN-ACK, as lwIP does */
    for (Active = tcp_active_pcbs; Active != NULL; Active = Active->next)
    {
        if (Active->remote_port == SrcPort && Active->local_port == DestPort &&
            IP_IS_V4_VAL(Active->remote_ip) && ip4_addr_eq(ip_2_ip4(&Active->remote_ip), Src))
        {
            return 0;
        }
    }

    Loopback = ip4_addr_isloopback(Dest) || ip4_addr_eq(Src, Dest);
    if (Loopback)
    {
#ifdef NITRO_TCP_SYN_RST_RETRIES
        /* The connecting side sends the SYN again after each reset and gives up after the last one (lwipopts.h):
           refused at once, the attempt fails after about 2 s as on Windows (a connect that finds room during its
           retries is accepted). Dropping the first SYN as well made the attempt alternate between a dropped SYN
           and a reset, and run into the connect timeout (21 s, WSAETIMEDOUT) */
        BOOLEAN Refuse = TRUE;
#else
        BOOLEAN Refuse = LibTCPTakeDroppedSyn(Src, SrcPort, DestPort, Now);
#endif

        if (Refuse)
        {
            ip_addr_t SrcAddr;

            ip_addr_copy_from_ip4(SrcAddr, *Src);
            /* What tcp_input answers a SYN for a port nobody listens on */
            tcp_rst_netif(inp, 0, SeqNo + 1, &DestAddr, &SrcAddr, DestPort, SrcPort);
        }
        else
        {
            LibTCPRememberDroppedSyn(Src, SrcPort, DestPort, Now);
        }
    }
    pbuf_free(p);
    return 1;
}

/* Ends the TIME-WAIT of a connection for a SYN that may reopen it (either family): the record of the 4-tuple (made
   here, or the older one that is kept) takes its limits and the time it had left, the PCB goes as when lwIP ends
   the TIME-WAIT (the glue let go of it when it entered TIME-WAIT). FALSE, with the TIME-WAIT left as it is, when
   there is no room for a record */
static
BOOLEAN
LibTCPEndTimeWait(struct tcp_pcb *pcb, PTIME_WAIT_REOPEN Reopen, const ip_addr_t *Dest, u16_t DestPort,
                  const ip_addr_t *Src, u16_t SrcPort)
{
    PTIME_WAIT_REOPEN *Link;
    u32_t Age;
    ULONGLONG Expires;

    /* The time the TIME-WAIT has left, rounded up: tcp_slowtmr ends it once its age in ticks is above
       2 * TCP_MSL / TCP_SLOW_INTERVAL; interrupt time counts 100 ns units */
    Age = (u32_t)(tcp_ticks - pcb->tmr);
    if (Age > 2 * TCP_MSL / TCP_SLOW_INTERVAL)
        Age = 2 * TCP_MSL / TCP_SLOW_INTERVAL;
    Expires = KeQueryInterruptTime() +
              (ULONGLONG)(2 * TCP_MSL / TCP_SLOW_INTERVAL + 1 - Age) * TCP_SLOW_INTERVAL * 10000;
    if (!Reopen)
    {
        if (TimeWaitReopenCount >= MAX_TIME_WAIT_REOPENS)
            LibTCPExpireReopens(KeQueryInterruptTime(), TRUE);
        if (TimeWaitReopenCount >= MAX_TIME_WAIT_REOPENS)
            return FALSE;
        Reopen = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Reopen), LWIP_REOPEN_TAG);
        if (!Reopen)
            return FALSE;
        ip_addr_copy(Reopen->LocalIp, *Dest);
        ip_addr_copy(Reopen->RemoteIp, *Src);
        Reopen->LocalPort = DestPort;
        Reopen->RemotePort = SrcPort;
        Reopen->RcvNxt = pcb->rcv_nxt;
        Reopen->IssFloor = pcb->snd_nxt;
        Reopen->Expires = Expires;
        InsertTailList(&TimeWaitReopens, &Reopen->ListEntry);
        Link = LibTCPReopenBucket(Src, DestPort, SrcPort);
        Reopen->HashNext = *Link;
        *Link = Reopen;
        TimeWaitReopenCount++;
    }
    else
    {
        /* An older record keeps whichever limits are higher */
        if (TCP_SEQ_GT(pcb->rcv_nxt, Reopen->RcvNxt))
            Reopen->RcvNxt = pcb->rcv_nxt;
        if (TCP_SEQ_GT(pcb->snd_nxt, Reopen->IssFloor))
            Reopen->IssFloor = pcb->snd_nxt;
        if (Expires > Reopen->Expires)
            Reopen->Expires = Expires;
    }

    tcp_pcb_remove(&tcp_tw_pcbs, pcb);
    tcp_free(pcb);
    return TRUE;
}

/* LWIP_HOOK_IP4_INPUT: runs under the core lock before lwIP looks at the packet; consumes only a SYN
   that an ended TIME-WAIT still refuses */
int
LibTCPReopenTimeWait(struct pbuf *p, struct netif *inp)
{
    const struct ip_hdr *IpHeader = p->payload;
    const struct tcp_hdr *TcpHeader;
    struct tcp_pcb *pcb;
    PTIME_WAIT_REOPEN Reopen;
    ip4_addr_t Src, Dest;
    ip_addr_t SrcAddr, DestAddr;
    u16_t IpHeaderLength, IpLength, TcpHeaderLength, SrcPort, DestPort;
    u32_t SeqNo;
    u8_t Flags;

    /* Only an unfragmented SYN that the first buffer holds whole */
    if (p->len < IP_HLEN || IPH_V(IpHeader) != 4 || IPH_PROTO(IpHeader) != IP_PROTO_TCP ||
        (IPH_OFFSET(IpHeader) & PP_HTONS(IP_OFFMASK | IP_MF)) != 0)
    {
        return 0;
    }
    IpHeaderLength = IPH_HL_BYTES(IpHeader);
    IpLength = lwip_ntohs(IPH_LEN(IpHeader));
    if (IpHeaderLength < IP_HLEN || IpLength > p->len || IpLength < IpHeaderLength + TCP_HLEN)
        return 0;
    TcpHeader = (const struct tcp_hdr *)((const u8_t *)IpHeader + IpHeaderLength);
    TcpHeaderLength = TCPH_HDRLEN_BYTES(TcpHeader);
    Flags = TCPH_FLAGS(TcpHeader);
    /* Every segment that tcp_listen_input takes for a SYN */
    if (!(Flags & TCP_SYN) || (Flags & (TCP_RST | TCP_ACK)) ||
        TcpHeaderLength < TCP_HLEN || TcpHeaderLength > IpLength - IpHeaderLength)
    {
        return 0;
    }

    ip4_addr_copy(Src, IpHeader->src);
    ip4_addr_copy(Dest, IpHeader->dest);
    SrcPort = lwip_ntohs(TcpHeader->src);
    DestPort = lwip_ntohs(TcpHeader->dest);
    SeqNo = lwip_ntohl(TcpHeader->seqno);
    ip_addr_copy_from_ip4(SrcAddr, Src);
    ip_addr_copy_from_ip4(DestAddr, Dest);
    Reopen = LibTCPFindReopen(&DestAddr, DestPort, &SrcAddr, SrcPort);

    /* The same match as tcp_input's */
    pcb = tcp_tw_find(&DestAddr, DestPort, &SrcAddr, SrcPort, netif_get_index(inp));
    if (!pcb)
    {
        /* RFC 6191 drops a SYN that may not reopen the connection */
        if (Reopen && !TCP_SEQ_GT(SeqNo, Reopen->RcvNxt))
        {
            pbuf_free(p);
            return 1;
        }
        return LibTCPFullListenerSyn(p, inp, &Src, &Dest, SrcPort, DestPort, SeqNo, Flags);
    }

    /* Only a plain SYN that ip4_input delivers on this interface (to its address, from a unicast
       source), above the old receive sequences (this TIME-WAIT's and an older record's), ends a
       TIME-WAIT */
    if (Flags != TCP_SYN || !netif_is_up(inp) ||
        (!ip4_addr_eq(&Dest, netif_ip4_addr(inp)) &&
         !(ip4_addr_isloopback(&Dest) && ip4_addr_isloopback(netif_ip4_addr(inp)))) ||
        ip4_addr_isbroadcast(&Src, inp) || ip4_addr_ismulticast(&Src) ||
        !TCP_SEQ_GT(SeqNo, pcb->rcv_nxt) || (Reopen && !TCP_SEQ_GT(SeqNo, Reopen->RcvNxt)))
    {
        return 0;
    }

    /* Only a segment lwIP would accept may end the TIME-WAIT */
#if CHECKSUM_CHECK_IP
    IF__NETIF_CHECKSUM_ENABLED(inp, NETIF_CHECKSUM_CHECK_IP)
    {
        if (inet_chksum(IpHeader, IpHeaderLength) != 0)
            return 0;
    }
#endif
#if CHECKSUM_CHECK_TCP
    IF__NETIF_CHECKSUM_ENABLED(inp, NETIF_CHECKSUM_CHECK_TCP)
    {
        if (LibTCPSegmentChecksum(&Src, &Dest, TcpHeader, IpLength - IpHeaderLength) != 0)
            return 0;
    }
#endif

    /* Without a listener that takes the SYN, the TIME-WAIT stays and answers it as before */
    if (!LibTCPListenerHasRoom(&DestAddr, DestPort, inp))
        return 0;

    /* The record keeps the rest; tcp_input then finds no PCB for the 4-tuple and gives the SYN to the listener */
    LibTCPEndTimeWait(pcb, Reopen, &DestAddr, DestPort, &SrcAddr, SrcPort);
    return 0;
}

/* LWIP_HOOK_TCP_SYN_REOPEN: the same rule for IPv6, from tcp_input, which has verified the segment and found
   no active PCB for it (ip6_input has checked the destination). A plain SYN: Pcb is the TIME-WAIT PCB of its
   4-tuple, or NULL. Returns 1 when the SYN is dropped (it may not reopen the connection: RFC 6191), 2 when the
   TIME-WAIT has ended and the SYN goes on to the listener as if there were no PCB, 0 when nothing changes */
int
LibTCPReopenTimeWait6(struct tcp_pcb *pcb, const struct tcp_hdr *TcpHeader)
{
    const ip_addr_t *Src = ip_current_src_addr(), *Dest = ip_current_dest_addr();
    struct netif *inp = ip_current_input_netif();
    PTIME_WAIT_REOPEN Reopen;
    /* tcp_input has converted the header to host byte order */
    u16_t SrcPort = TcpHeader->src, DestPort = TcpHeader->dest;
    u32_t SeqNo = TcpHeader->seqno;

    if (!inp || !ip_current_is_v6())
        return 0;
    Reopen = LibTCPFindReopen(Dest, DestPort, Src, SrcPort);
    if (!pcb)
    {
        /* RFC 6191 drops a SYN that may not reopen the connection */
        return Reopen && !TCP_SEQ_GT(SeqNo, Reopen->RcvNxt) ? 1 : 0;
    }

    /* Above the old receive sequences (this TIME-WAIT's and an older record's) */
    if (!TCP_SEQ_GT(SeqNo, pcb->rcv_nxt) || (Reopen && !TCP_SEQ_GT(SeqNo, Reopen->RcvNxt)))
        return 0;

    /* Without a listener that takes the SYN (the firewall rule for an IPv6 listener included), the TIME-WAIT
       stays and answers it as before */
    if (!LibTCPListenerHasRoom(Dest, DestPort, inp) || !LibTCPListenerTakes6())
        return 0;

    return LibTCPEndTimeWait(pcb, Reopen, Dest, DestPort, Src, SrcPort) ? 2 : 0;
}

/* LWIP_HOOK_TCP_ISN: RFC 6528, a clock that counts every 4 microseconds (the system time: it goes on over a
   restart) plus a keyed hash of the four values of the connection (a secret key, iid6.c), raised
   for every connection that is opened or accepted. lwIP's own generator added tcp_ticks to a static 6510 and
   began at 6510 at every start; a peer that held a connection of the start before in TIME-WAIT dropped the SYN.
   An open of a reopened 4-tuple of ours is raised above the old connection (Reopen) */
u32_t
LibTCPNextIss(const ip_addr_t *LocalIp, u16_t LocalPort, const ip_addr_t *RemoteIp, u16_t RemotePort)
{
    static BOOLEAN ClockStarted;
    static LONGLONG StartTime;
    static LARGE_INTEGER StartCounter, CounterFrequency;
    PTIME_WAIT_REOPEN Reopen;
    LARGE_INTEGER Now, Counter;
    LONGLONG Elapsed;
    u32_t Next, Floor;

    /* The clock: the system time at the first use plus the performance counter since then. The system time alone
       moves once per clock tick (10-15 ms): two connections of one 4-tuple within a tick got the same number, and
       a SYN that is not above the old connection's is dropped by the peer in TIME-WAIT (the TIME-WAIT of our own
       listener included: ws2_32 timewait). The caller holds the core lock */
    if (!ClockStarted)
    {
        KeQuerySystemTime(&Now);
        StartTime = Now.QuadPart;
        StartCounter = KeQueryPerformanceCounter(&CounterFrequency);
        ClockStarted = TRUE;
    }
    Counter = KeQueryPerformanceCounter(NULL);
    Elapsed = Counter.QuadPart - StartCounter.QuadPart;
    Elapsed = (Elapsed / CounterFrequency.QuadPart) * 10000000 +
              (Elapsed % CounterFrequency.QuadPart) * 10000000 / CounterFrequency.QuadPart;
    Next = (u32_t)((StartTime + Elapsed) / 40) + TCPConnectionHash(LocalIp, LocalPort, RemoteIp, RemotePort);
    Reopen = LibTCPFindReopen(LocalIp, LocalPort, RemoteIp, RemotePort);
    if (Reopen)
    {
        /* tcp_connect, which never runs while a packet is processed, sends its SYN at ISS - 1 */
        Floor = Reopen->IssFloor + (ip_current_input_netif() == NULL ? 1 : 0);
        if (TCP_SEQ_LT(Next, Floor))
            Next = Floor;
    }
    return Next;
}

/* An established connection that no listen request has taken yet */
typedef struct _PENDING_ACCEPT
{
    LIST_ENTRY ListEntry;
    PCONNECTION_ENDPOINT Listener;
    PTCP_PCB Pcb;
    BOOLEAN PeerClosed;
} PENDING_ACCEPT, *PPENDING_ACCEPT;

/* Bounds the connections a listener keeps waiting, like the lwIP backlog */
#define MAX_PENDING_ACCEPTS 255

static
err_t
InternalPendingRecvEventHandler(void *arg, PTCP_PCB pcb, struct pbuf *p, const err_t err)
{
    PPENDING_ACCEPT Pending = arg;

    /* Refusing the data makes lwIP keep it until the connection is accepted */
    if (p)
        return ERR_MEM;

    if (Pending && err == ERR_OK)
        Pending->PeerClosed = TRUE;

    return ERR_OK;
}

static
void
InternalPendingErrorEventHandler(void *arg, const err_t err)
{
    PPENDING_ACCEPT Pending = arg;
    PCONNECTION_ENDPOINT Listener;

    /* lwIP already freed the PCB */
    if (!Pending)
        return;

    Listener = Pending->Listener;
    RemoveEntryList(&Pending->ListEntry);
    Listener->PendingAcceptCount--;
    ExFreePoolWithTag(Pending, LWIP_ACCEPT_TAG);
    DereferenceObject(Listener);
}

static void LibTCPClaimPendingAcceptCallback(void *arg);

static
VOID
LibTCPPostClaim(PCONNECTION_ENDPOINT Listener, u8_t Block)
{
    struct lwip_callback_msg *msg;

    msg = ExAllocateFromNPagedLookasideList(&MessageLookasideList);
    if (!msg)
        return;

    ReferenceObject(Listener);
    msg->Input.Socket.Arg = Listener;
    if (tcpip_callback_with_block(LibTCPClaimPendingAcceptCallback, msg, Block) != ERR_OK)
    {
        DereferenceObject(Listener);
        ExFreeToNPagedLookasideList(&MessageLookasideList, msg);
    }
}

static
BOOLEAN
LibTCPQueuePendingAccept(PCONNECTION_ENDPOINT Listener, PTCP_PCB pcb)
{
    PPENDING_ACCEPT Pending;

    if (Listener->PendingAcceptCount >= MAX_PENDING_ACCEPTS)
        return FALSE;

    Pending = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Pending), LWIP_ACCEPT_TAG);
    if (!Pending)
        return FALSE;

    /* Each pending connection keeps its listener */
    ReferenceObject(Listener);
    Pending->Listener = Listener;
    Pending->Pcb = pcb;
    Pending->PeerClosed = FALSE;
    InsertTailList(&Listener->PendingAccepts, &Pending->ListEntry);
    Listener->PendingAcceptCount++;

    tcp_arg(pcb, Pending);
    tcp_recv(pcb, InternalPendingRecvEventHandler);
    tcp_err(pcb, InternalPendingErrorEventHandler);
    tcp_sent(pcb, NULL);

    /* A waiting connection counts against the listen backlog, as a SYN_RCVD one does, until it is
       claimed: lwIP drops the SYN that would be one too many, before it answers */
    tcp_backlog_delayed(pcb);

    return TRUE;
}

/* This function MUST return an error value that is not ERR_ABRT or ERR_OK if the connection
 * is not accepted to avoid leaking the new PCB */
static
err_t
InternalAcceptConnection(void *arg, PTCP_PCB newpcb, const err_t err)
{
    /* Make sure the socket didn't get closed */
    if (!arg)
        return ERR_CLSD;

    /* lwIP reports a failed PCB allocation through this callback too */
    if (!newpcb || err != ERR_OK)
        return ERR_VAL;

    /* lwIP gave the new PCB the listener's argument; only LibTCPAccept may set it */
    tcp_arg(newpcb, NULL);

    /* SO_OOBINLINE of the listening socket holds from the first segment: an urgent byte that arrives before the
       connection is accepted stays in the stream of a socket that wants it there */
    tcp_urg_inline(newpcb, ((PCONNECTION_ENDPOINT)arg)->ListenOobInline ? 1 : 0);

    /* Older connections are served first; the lwIP thread must not wait on its own queue */
    if (!IsListEmpty(&((PCONNECTION_ENDPOINT)arg)->PendingAccepts))
    {
        if (!LibTCPQueuePendingAccept(arg, newpcb))
            return ERR_CLSD;
        LibTCPPostClaim(arg, 0);
        return ERR_OK;
    }

    TCPAcceptEventHandler(arg, newpcb);

    /* Set in LibTCPAccept (called from TCPAcceptEventHandler) */
    if (newpcb->callback_arg)
        return ERR_OK;

    /* No listen request was queued, keep the connection until the next one comes */
    if (LibTCPQueuePendingAccept(arg, newpcb))
        return ERR_OK;

    return ERR_CLSD;
}

/* Once a reopened connection is accepted, its ended TIME-WAIT has nothing left to protect */
static
err_t
InternalAcceptEventHandler(void *arg, PTCP_PCB newpcb, const err_t err)
{
    PTIME_WAIT_REOPEN Reopen;
    ip_addr_t LocalIp, RemoteIp;
    u16_t LocalPort = 0, RemotePort = 0;
    err_t Result;

    /* The record of an ended TIME-WAIT, if the new connection has the 4-tuple of one */
    if (newpcb && err == ERR_OK)
    {
        ip_addr_copy(LocalIp, newpcb->local_ip);
        ip_addr_copy(RemoteIp, newpcb->remote_ip);
        LocalPort = newpcb->local_port;
        RemotePort = newpcb->remote_port;
    }

    Result = InternalAcceptConnection(arg, newpcb, err);

    if (Result == ERR_OK && LocalPort)
    {
        Reopen = LibTCPFindReopen(&LocalIp, LocalPort, &RemoteIp, RemotePort);
        if (Reopen)
            LibTCPFreeReopen(Reopen);
    }
    return Result;
}

static
void
LibTCPClaimPendingAcceptCallback(void *arg)
{
    struct lwip_callback_msg *msg = arg;
    PCONNECTION_ENDPOINT Listener = msg->Input.Socket.Arg;
    PPENDING_ACCEPT Pending;
    PTCP_PCB pcb;
    BOOLEAN PeerClosed;

    /* The owner of the listener states what it has room for; the SYNs lwIP takes from now on fit it */
    if (Listener->SocketContext)
        LibTCPApplyListenRoom((struct tcp_pcb_listen *)Listener->SocketContext);

    /* A closed listener has already aborted its pending connections */
    while (Listener->SocketContext && !IsListEmpty(&Listener->PendingAccepts))
    {
        Pending = CONTAINING_RECORD(Listener->PendingAccepts.Flink, PENDING_ACCEPT, ListEntry);
        pcb = Pending->Pcb;

        tcp_arg(pcb, NULL);
        TCPAcceptEventHandler(Listener, pcb);
        if (!pcb->callback_arg)
        {
            /* No listen request took it, keep it waiting */
            tcp_arg(pcb, Pending);
            break;
        }

        tcp_backlog_accepted(pcb);
        RemoveEntryList(&Pending->ListEntry);
        Listener->PendingAcceptCount--;
        PeerClosed = Pending->PeerClosed;
        ExFreePoolWithTag(Pending, LWIP_ACCEPT_TAG);
        DereferenceObject(Listener);

        /* Hand over what arrived while the connection waited */
        if (pcb->refused_data)
            tcp_process_refused_data(pcb);
        else if (PeerClosed)
            InternalRecvEventHandler(pcb->callback_arg, pcb, NULL, ERR_OK);
    }

    DereferenceObject(Listener);
    ExFreeToNPagedLookasideList(&MessageLookasideList, msg);
}

VOID
LibTCPClaimPendingAccept(PCONNECTION_ENDPOINT Listener)
{
    /* Not waited for: the caller may hold locks the accept path takes */
    LibTCPPostClaim(Listener, 1);
}

/* Runs on the lwIP thread when the listener closes */
static
void
LibTCPAbortPendingAccepts(PCONNECTION_ENDPOINT Listener)
{
    PPENDING_ACCEPT Pending;

    while (!IsListEmpty(&Listener->PendingAccepts))
    {
        Pending = CONTAINING_RECORD(RemoveHeadList(&Listener->PendingAccepts), PENDING_ACCEPT, ListEntry);
        tcp_arg(Pending->Pcb, NULL);
        tcp_abort(Pending->Pcb);
        ExFreePoolWithTag(Pending, LWIP_ACCEPT_TAG);
        DereferenceObject(Listener);
    }
    Listener->PendingAcceptCount = 0;
}

static
err_t
InternalConnectEventHandler(void *arg, PTCP_PCB pcb, const err_t err)
{
    /* Make sure the socket didn't get closed */
    if (!arg)
        return ERR_OK;

    TCPConnectEventHandler(arg, err);

    return ERR_OK;
}

/* Whether the stream was complete in both directions as far as it went: the peer's end was received in order and is
 * in the queue behind the data, and nothing is on its way to the peer or waits to be sent. Not while urgent
 * data is still in the PCB or on its way to the owner. The core lock and the object lock are held.
 * Asked in the error callback for ERR_RST only. The PCB is alive there when the reset came from the peer: tcp_input
 * frees it after the callback, and tcp_input_pcb is this PCB then. The slow timer (data that stayed unacknowledged,
 * also ERR_RST) has freed it before the callback: it must not be read, and the answer is no.
 * This rests on lwIP raising ERR_RST at two places only: tcp_input (core/tcp_in.c) and tcp_slowtmr (core/tcp.c) */
static
BOOLEAN
LibTCPQuietAfterEnd(PCONNECTION_ENDPOINT Connection, PTCP_PCB pcb)
{
    if (pcb != tcp_input_pcb)
        return FALSE;

    return pcb->state == CLOSE_WAIT &&
           pcb->unsent == NULL && pcb->unacked == NULL && pcb->snd_queuelen == 0 &&
           pcb->refused_data == NULL &&
           !tcp_urg_pending(pcb) && !Connection->UrgentCompletion &&
           Connection->ReceiveShutdown && Connection->ReceiveShutdownStatus == STATUS_SUCCESS &&
           !Connection->SendShutdown && IsListEmpty(&Connection->SendRequest);
}

static
void
InternalErrorEventHandler(void *arg, const err_t err)
{
    PCONNECTION_ENDPOINT Connection = arg;
    PTCP_PCB pcb;

    ASSERT(sys_tcpip_core_locked());

    /* Make sure the socket didn't get closed */
    if (!arg || Connection->SocketContext == NULL) return;

    /* The PCB is dead now, and may be freed already (see LibTCPQuietAfterEnd) */
    pcb = Connection->SocketContext;
    Connection->SocketContext = NULL;

    /* A reader that finds the queue empty must also find the failure: a reset
       discards what was received and not read yet, as on Windows. Not when it comes after
       the peer's end and nothing was on its way to the peer: the data and the end stay */
    LockObject(Connection);
    if (err == ERR_RST && LibTCPQuietAfterEnd(Connection, pcb))
    {
        Connection->ResetAfterEnd = TRUE;
    }
    else
    {
        if (err == ERR_RST)
            LibTCPEmptyQueue(Connection);
        Connection->ReceiveShutdown = TRUE;
        Connection->ReceiveShutdownStatus = TCPTranslateError(err);
    }
    UnlockObject(Connection);

    /* Give them one shot to receive the remaining data */
    TCPRecvEventHandler(Connection);

    /* Terminate the connection */
    TCPFinEventHandler(Connection, err);
}

static
void
LibTCPSocketCallback(void *arg)
{
    struct lwip_callback_msg *msg = arg;

    ASSERT(msg);

    msg->Output.Socket.NewPcb = tcp_new();

    if (msg->Output.Socket.NewPcb)
    {
        tcp_arg(msg->Output.Socket.NewPcb, msg->Input.Socket.Arg);
        tcp_err(msg->Output.Socket.NewPcb, InternalErrorEventHandler);
    }

    KeSetEvent(&msg->Event, IO_NO_INCREMENT, FALSE);
}

struct tcp_pcb *
LibTCPSocket(void *arg)
{
    struct lwip_callback_msg *msg = ExAllocateFromNPagedLookasideList(&MessageLookasideList);
    struct tcp_pcb *ret;

    if (msg)
    {
        KeInitializeEvent(&msg->Event, NotificationEvent, FALSE);
        msg->Input.Socket.Arg = arg;

        LibTCPDispatch(LibTCPSocketCallback, msg);

        if (WaitForEventSafely(&msg->Event))
            ret = msg->Output.Socket.NewPcb;
        else
            ret = NULL;

        ExFreeToNPagedLookasideList(&MessageLookasideList, msg);

        return ret;
    }

    return NULL;
}

static
void
LibTCPFreeSocketCallback(void *arg)
{
    struct lwip_callback_msg *msg = arg;

    ASSERT(msg);

    /* Calling tcp_close will free it */
    tcp_close(msg->Input.FreeSocket.pcb);

    KeSetEvent(&msg->Event, IO_NO_INCREMENT, FALSE);
}

void LibTCPFreeSocket(PTCP_PCB pcb)
{
    struct lwip_callback_msg msg;

    KeInitializeEvent(&msg.Event, NotificationEvent, FALSE);
    msg.Input.FreeSocket.pcb = pcb;

    LibTCPDispatch(LibTCPFreeSocketCallback, &msg);

    WaitForEventSafely(&msg.Event);
}


/* Local ports the PCBs of the listen, bound and active lists use; rebuilt for each ephemeral
   allocation and only touched with the core lock held. The TIME-WAIT PCBs (thousands in a connect
   loop) are asked through tcp_tw_port_used instead of walked */
static ULONG LibTCPUsedPorts[65536 / 32];

/* The remote endpoint of the connect the port is for, when it is known (core lock held while set). A port
   whose TIME-WAIT PCBs are all of other remote endpoints is free for it: the 4-tuple stays unique, as on
   Windows, so a loop of connects to different servers does not run out of ports after 16k of them */
static BOOLEAN LibTCPHintValid;
static ip_addr_t LibTCPHintIp;
static u16_t LibTCPHintPort;
/* Without the hint every port that has a TIME-WAIT PCB is skipped; with it a TIME-WAIT of another remote
   endpoint is ignored. Used by the search that tells "all taken by TIME-WAIT" from "all taken" */
static BOOLEAN LibTCPIgnoreTimeWait;
/* How many TIME-WAIT PCBs towards a port make it a port that connections just used up: a handful of them (a server
   that dropped a few hundred clients) block only the connects from those few ports, and a bind to port 0 that
   passed over every such port would run out of the others (16384 in the range) a few hundred sooner for the two
   minutes they last, so that the second pass came to ports that thousands of connections ended on */
#define LIBTCP_REMOTE_TIME_WAIT_MANY 128

/* Second pass of a bind: a TIME-WAIT of the port's own does not matter, one with the port as the remote port does
   when there are many of them */
static BOOLEAN LibTCPRemoteTimeWaitOnly;

/* Called with the core lock held (and the port lock): is this port (host order) marked? */
static
BOOLEAN
LibTCPLocalPortUsed(ULONG Port)
{
    u16_t Port16 = (u16_t)(Port & 0xFFFF);

    if ((LibTCPUsedPorts[Port16 / 32] & (1UL << (Port % 32))) != 0)
        return TRUE;
    if (LibTCPIgnoreTimeWait)
        return FALSE;
    if (LibTCPHintValid)
        return tcp_tw_remote_used(Port16, &LibTCPHintIp, LibTCPHintPort) != 0;
    /* No remote endpoint: the port is for a bind, maybe a server's. One that connections ended on a moment ago
       would fail every connect from the ports of those TIME-WAITs (next fit comes back to the port of a listener
       whose clients used up the range), so it is passed over as long as another port is free */
    if (LibTCPRemoteTimeWaitOnly)
        return tcp_tw_remote_port_count(Port16) >= LIBTCP_REMOTE_TIME_WAIT_MANY;
    return tcp_tw_port_used(Port16) != 0 || tcp_tw_remote_port_used(Port16) != 0;
}

/* Called with the core lock held: one pass over the PCB lists marks every used
   port, so that the search in the port bitmap only tests bits */
static
UINT
LibTCPAllocateEphemeralPortLocked(const ip_addr_t *RemoteIp, u16_t RemotePort)
{
    struct tcp_pcb *pcb;
    UINT Port;
    u8_t i;

    RtlZeroMemory(LibTCPUsedPorts, sizeof(LibTCPUsedPorts));
    for (i = 0; i < NUM_TCP_PCB_LISTS_NO_TIME_WAIT; i++)
    {
        for (pcb = *tcp_pcb_lists[i]; pcb != NULL; pcb = pcb->next)
            LibTCPUsedPorts[pcb->local_port / 32] |= 1UL << (pcb->local_port % 32);
    }

    LibTCPIgnoreTimeWait = FALSE;
    LibTCPHintValid = RemoteIp != NULL;
    if (RemoteIp)
    {
        ip_addr_copy(LibTCPHintIp, *RemoteIp);
        LibTCPHintPort = RemotePort;
    }

    LibTCPRemoteTimeWaitOnly = FALSE;
    Port = TCPAllocateEphemeralPort(LibTCPLocalPortUsed);
    if (Port == (UINT)-1 && !RemoteIp)
    {
        /* Every port has a TIME-WAIT of its own: still not a port that connections to a server on it ended on */
        LibTCPRemoteTimeWaitOnly = TRUE;
        Port = TCPAllocateEphemeralPort(LibTCPLocalPortUsed);
        LibTCPRemoteTimeWaitOnly = FALSE;
    }
    if (Port == (UINT)-1)
    {
        /* No port without a TIME-WAIT in the way (of any remote endpoint, or of this one). A TIME-WAIT does not
           keep a port from being bound; it only makes a connect to the remote endpoint it belongs to fail: with
           a remote endpoint known that is the answer (Windows: WSAEADDRINUSE; WSAENOBUFS when ports are all in
           use), without one the port is taken and a connect from it finds out */
        LibTCPIgnoreTimeWait = TRUE;
        Port = TCPAllocateEphemeralPort(LibTCPLocalPortUsed);
        LibTCPIgnoreTimeWait = FALSE;
        if (Port != (UINT)-1 && RemoteIp)
        {
            TCPFreePort(Port);
            Port = LIBTCP_PORT_TIME_WAIT;
        }
    }
    LibTCPHintValid = FALSE;

    return Port;
}

/* Every ephemeral TCP port comes from the port bitmap, which address files
   share; like lwIP's own allocator it skips ports a PCB still uses. Returns
   the port in network order, or (UINT)-1 if the range is exhausted */
UINT
LibTCPAllocateEphemeralPort(const ip4_addr_t *RemoteIp, u16_t RemotePort)
{
    UINT Port;
    ip_addr_t Remote;

    if (RemoteIp)
        ip_addr_copy_from_ip4(Remote, *RemoteIp);

    LOCK_TCPIP_CORE();
    Port = LibTCPAllocateEphemeralPortLocked(RemoteIp ? &Remote : NULL, RemotePort);
    UNLOCK_TCPIP_CORE();

    return Port;
}

static
void
LibTCPBindCallback(void *arg)
{
    struct lwip_callback_msg *msg = arg;
    PTCP_PCB pcb = msg->Input.Bind.Connection->SocketContext;
    UINT Port = msg->Input.Bind.Port;
    ip_addr_t BindAddr;
    BOOLEAN Moved = FALSE;

    ASSERT(msg);

    msg->Output.Bind.Moved = FALSE;

    if (!msg->Input.Bind.Connection->SocketContext)
    {
        msg->Output.Bind.Error = ERR_CLSD;
        goto done;
    }

    /* We're guaranteed that the local address is valid to bind at this point */
    pcb->so_options |= SOF_REUSEADDR;

    if (!Port)
    {
        /* lwIP would pick a port the bitmap may have given to an address file */
        Port = LibTCPAllocateEphemeralPortLocked(NULL, 0);
        if (Port == (UINT)-1)
        {
            /* Every ephemeral port is taken: WSAENOBUFS, as on Windows */
            msg->Output.Bind.Error = ERR_MEM;
            goto done;
        }
    }

    /* The port of an IPv6 socket was chosen when it was opened, before its connect named the remote endpoint,
       so a TIME-WAIT of this very remote endpoint may hold it (the 4-tuple would be taken: WSAEADDRINUSE). Choose
       as an IPv4 connect does, which knows the remote endpoint then: a port only a TIME-WAIT of another remote
       endpoint holds is as good as a free one */
    if (Port && msg->Input.Bind.RemoteIp &&
        tcp_tw_remote_used(lwip_ntohs((u16_t)Port), msg->Input.Bind.RemoteIp,
                           lwip_ntohs(msg->Input.Bind.RemotePort)))
    {
        UINT NewPort = LibTCPAllocateEphemeralPortLocked(msg->Input.Bind.RemoteIp,
                                                         lwip_ntohs(msg->Input.Bind.RemotePort));

        if (NewPort == LIBTCP_PORT_TIME_WAIT)
        {
            /* Every free port has a TIME-WAIT of this remote endpoint */
            msg->Output.Bind.Error = ERR_USE;
            goto done;
        }
        if (NewPort == (UINT)-1)
        {
            msg->Output.Bind.Error = ERR_MEM;
            goto done;
        }
        Port = NewPort;
        Moved = TRUE;
    }

    /* An IPv4 address as before; an IPv6 one (with its zone) or IP_ANY_TYPE (dual stack) makes the PCB of that
       type: tcp_bind sets the local address whenever its type differs from the PCB's */
    ip_addr_copy(BindAddr, *msg->Input.Bind.IpAddress);
    msg->Output.Bind.Error = tcp_bind(pcb,
                                      &BindAddr,
                                      lwip_ntohs((u16_t)Port));

    if (!msg->Input.Bind.Port || Moved)
    {
        if (msg->Output.Bind.Error == ERR_OK)
        {
            msg->Output.Bind.Port = (u16_t)Port;
            msg->Output.Bind.Moved = Moved;
        }
        else
            TCPFreePort(Port);
    }

done:
    KeSetEvent(&msg->Event, IO_NO_INCREMENT, FALSE);
}

/* Port 0 binds an ephemeral port, which stays reserved in the port bitmap;
   it is returned in *BoundPort (network order) */
static
err_t
LibTCPBindWithRemote(PCONNECTION_ENDPOINT Connection, const ip_addr_t *ipaddr, const u16_t port,
                     const ip_addr_t *RemoteIp, u16_t RemotePort, u16_t *const BoundPort, BOOLEAN *Moved)
{
    struct lwip_callback_msg *msg;
    err_t ret;

    msg = ExAllocateFromNPagedLookasideList(&MessageLookasideList);
    if (msg)
    {
        KeInitializeEvent(&msg->Event, NotificationEvent, FALSE);
        msg->Input.Bind.Connection = Connection;
        msg->Input.Bind.IpAddress = ipaddr;
        msg->Input.Bind.Port = port;
        msg->Input.Bind.RemoteIp = RemoteIp;
        msg->Input.Bind.RemotePort = RemotePort;
        msg->Output.Bind.Port = port;
        msg->Output.Bind.Moved = FALSE;

        LibTCPDispatch(LibTCPBindCallback, msg);

        if (WaitForEventSafely(&msg->Event))
            ret = msg->Output.Bind.Error;
        else
            ret = ERR_CLSD;

        if (ret == ERR_OK && BoundPort)
            *BoundPort = msg->Output.Bind.Port;
        if (ret == ERR_OK && Moved)
            *Moved = msg->Output.Bind.Moved;

        ExFreeToNPagedLookasideList(&MessageLookasideList, msg);

        return ret;
    }

    return ERR_MEM;
}

err_t
LibTCPBind(PCONNECTION_ENDPOINT Connection, const ip_addr_t *ipaddr, const u16_t port, u16_t *const BoundPort)
{
    return LibTCPBindWithRemote(Connection, ipaddr, port, NULL, 0, BoundPort, NULL);
}

err_t
LibTCPBindForConnect(PCONNECTION_ENDPOINT Connection, const ip_addr_t *ipaddr, const u16_t port,
                     const ip_addr_t *RemoteIp, u16_t RemotePort, u16_t *const BoundPort, BOOLEAN *Moved)
{
    return LibTCPBindWithRemote(Connection, ipaddr, port, RemoteIp, RemotePort, BoundPort, Moved);
}

static
void
LibTCPListenCallback(void *arg)
{
    struct lwip_callback_msg *msg = arg;

    ASSERT(msg);

    if (!msg->Input.Listen.Connection->SocketContext)
    {
        msg->Output.Listen.NewPcb = NULL;
        goto done;
    }

    msg->Output.Listen.NewPcb = tcp_listen_with_backlog((PTCP_PCB)msg->Input.Listen.Connection->SocketContext, msg->Input.Listen.Backlog);

    if (msg->Output.Listen.NewPcb)
    {
        tcp_accept(msg->Output.Listen.NewPcb, InternalAcceptEventHandler);
    }

done:
    KeSetEvent(&msg->Event, IO_NO_INCREMENT, FALSE);
}

PTCP_PCB
LibTCPListen(PCONNECTION_ENDPOINT Connection, UINT Backlog)
{
    struct lwip_callback_msg *msg;
    PTCP_PCB ret;

    msg = ExAllocateFromNPagedLookasideList(&MessageLookasideList);
    if (msg)
    {
        KeInitializeEvent(&msg->Event, NotificationEvent, FALSE);
        msg->Input.Listen.Connection = Connection;
        /* lwIP keeps the backlog in a u8_t, a plain cast turned 1024 into 0 */
        msg->Input.Listen.Backlog = (u8_t)min(Backlog, 0xFF);

        LibTCPDispatch(LibTCPListenCallback, msg);

        if (WaitForEventSafely(&msg->Event))
            ret = msg->Output.Listen.NewPcb;
        else
            ret = NULL;

        ExFreeToNPagedLookasideList(&MessageLookasideList, msg);

        return ret;
    }

    return NULL;
}

/* The most tcp_write is given at a time (its length is 16 bits) */
#define LIBTCP_WRITE_PIECE 0x8000

/* Called with the core lock held */
static
err_t
LibTCPSendLocked(PCONNECTION_ENDPOINT Connection, void *Data, u32_t DataLength, PTDI_BUCKET Bucket, u32_t *Information,
                 PULONG LoopTicket, int Urgent)
{
    PTCP_PCB pcb = Connection->SocketContext;
    ULONG SendLength;
    UCHAR SendFlags;
    ULONG LoopSeq;
    err_t Error;

    ASSERT(sys_tcpip_core_locked());

    if (!pcb && Connection->ResetAfterEnd)
    {
        /* A send finds the reset: from here on the connection is a reset one for the reader too */
        LockObject(Connection);
        Connection->ResetAfterEnd = FALSE;
        LibTCPEmptyQueue(Connection);
        Connection->ReceiveShutdownStatus = STATUS_CONNECTION_RESET;
        UnlockObject(Connection);
    }

    if (!pcb || Connection->SendShutdown)
        return ERR_CLSD;

    SendFlags = TCP_WRITE_FLAG_COPY;
    SendLength = DataLength;
    if (tcp_sndbuf(pcb) == 0)
    {
        /* No buffer space so return pending */
        Error = ERR_INPROGRESS;
    }
    else
    {
        if (tcp_sndbuf(pcb) < SendLength)
        {
            /* We've got some room so let's send what we can */
            SendLength = tcp_sndbuf(pcb);

            /* Don't set the push flag */
            SendFlags |= TCP_WRITE_FLAG_MORE;
        }

        /* tcp_write takes a 16 bit length: a long request is written in pieces, and only the last piece
         * of a request that fits is written without the "more follows" flag */
        u32_t Written = 0;

        Error = ERR_OK;
        while (Written < SendLength)
        {
            u32_t Piece = SendLength - Written;
            UCHAR PieceFlags = SendFlags;

            if (Piece > LIBTCP_WRITE_PIECE)
                Piece = LIBTCP_WRITE_PIECE;
            if (Written + Piece < SendLength)
                PieceFlags |= TCP_WRITE_FLAG_MORE;

            Error = tcp_write(pcb, (PUCHAR)Data + Written, (u16_t)Piece, PieceFlags);
            if (Error != ERR_OK)
                break;
            Written += Piece;
        }

        if (Written != 0)
        {
            /* The last byte of a request that was written whole is urgent data: the segments that carry the
               bytes up to it announce it (a request written in part is sent again by the caller, with the flag) */
            if (Urgent && Written == DataLength)
                tcp_urg_mark(pcb);

            /* Queued: try to send it. What was not written stays with the caller, who sends it again */
            LoopSeq = LoopCoreSeq;
            if (((LoopTicket &&
                  (ip_addr_isloopback(&pcb->remote_ip) || ip_addr_cmp(&pcb->remote_ip, &pcb->local_ip))) ||
                 (Urgent && Written == DataLength)) &&
                !tcp_nagle_disabled(pcb))
            {
                /* A peer on this machine acknowledges at once on Windows, so a short segment is never held back
                 * behind an unacknowledged one; here the acknowledgement waits in the loopback queue, and a send
                 * would complete with its data not sent. The caller's TCP_NODELAY setting is not changed */
                tcp_nagle_disable(pcb);
                tcp_output(pcb);
                tcp_nagle_enable(pcb);
            }
            else
            {
                tcp_output(pcb);
            }
            /* A datagram that went to the loopback worker: the caller can wait for it to be done */
            if (LoopTicket && LoopCoreSeq != LoopSeq)
                *LoopTicket = LoopCoreTicket;
            *Information = Written;
            Error = ERR_OK;
        }
        else if (Error == ERR_MEM)
        {
            /* The queue is too long */
            Error = ERR_INPROGRESS;
        }
    }

    /* Sent events are delivered under the core lock, so the request is in the queue
     * before the next one can look for it */
    if (Error == ERR_INPROGRESS && Bucket)
    {
        LockObject(Connection);
        InsertTailList(&Connection->SendRequest, &Bucket->Entry);
        UnlockObject(Connection);
    }

    return Error;
}

static
void
LibTCPSendCallback(void *arg)
{
    struct lwip_callback_msg *msg = arg;

    ASSERT(msg);

    msg->Output.Send.Error = LibTCPSendLocked(msg->Input.Send.Connection,
                                              msg->Input.Send.Data,
                                              msg->Input.Send.DataLength,
                                              msg->Input.Send.Bucket,
                                              &msg->Output.Send.Information,
                                              &msg->Output.Send.LoopTicket,
                                              msg->Input.Send.Urgent);

    KeSetEvent(&msg->Event, IO_NO_INCREMENT, FALSE);
}

/* Stack a sender must have left to run lwIP's output path on its own thread */
#define LIBTCP_SEND_INLINE_STACK (KERNEL_STACK_SIZE / 2)

/* Bucket, if not NULL, is queued as a waiting send request if the data cannot be sent now */
err_t
LibTCPSend(PCONNECTION_ENDPOINT Connection, void *const dataptr, const u32_t len, ULONG *sent, const int safe, PTDI_BUCKET Bucket,
           PULONG LoopTicket, const int Urgent)
{
    err_t ret;
    u32_t Information = 0;
    struct lwip_callback_msg *msg;

    /* The ticket of the last datagram this send gave to the loopback worker, 0 if it gave it none */
    if (LoopTicket)
        *LoopTicket = 0;

    if (safe)
    {
        /* From a sent event: the core lock is already held */
        ret = LibTCPSendLocked(Connection, dataptr, len, Bucket, &Information, LoopTicket, Urgent);
    }
    else if (IoGetRemainingStackSize() >= LIBTCP_SEND_INLINE_STACK)
    {
        /* Send on the caller's thread rather than switching to the tcpip thread and back */
        LOCK_TCPIP_CORE();
        ret = LibTCPSendLocked(Connection, dataptr, len, Bucket, &Information, LoopTicket, Urgent);
        UNLOCK_TCPIP_CORE();
    }
    else
    {
        msg = ExAllocateFromNPagedLookasideList(&MessageLookasideList);
        if (!msg)
            return ERR_MEM;

        KeInitializeEvent(&msg->Event, NotificationEvent, FALSE);
        msg->Input.Send.Connection = Connection;
        msg->Input.Send.Data = dataptr;
        msg->Input.Send.DataLength = len;
        msg->Input.Send.Bucket = Bucket;
        msg->Input.Send.Urgent = Urgent;
        msg->Output.Send.LoopTicket = 0;

        tcpip_callback_with_block(LibTCPSendCallback, msg, 1);

        if (WaitForEventSafely(&msg->Event))
        {
            ret = msg->Output.Send.Error;
            Information = msg->Output.Send.Information;
            if (LoopTicket)
                *LoopTicket = msg->Output.Send.LoopTicket;
        }
        else
            ret = ERR_CLSD;

        ExFreeToNPagedLookasideList(&MessageLookasideList, msg);
    }

    if (ret == ERR_OK)
        *sent = Information;
    else
        *sent = 0;

    return ret;
}

static
void
LibTCPConnectCallback(void *arg)
{
    struct lwip_callback_msg *msg = arg;
    ip_addr_t ConnectAddr;
    err_t Error;

    ASSERT(arg);

    if (!msg->Input.Connect.Connection->SocketContext)
    {
        msg->Output.Connect.Error = ERR_CLSD;
        goto done;
    }

    tcp_recv((PTCP_PCB)msg->Input.Connect.Connection->SocketContext, InternalRecvEventHandler);
    tcp_urg((PTCP_PCB)msg->Input.Connect.Connection->SocketContext, InternalUrgEventHandler);
    tcp_sent((PTCP_PCB)msg->Input.Connect.Connection->SocketContext, InternalSendEventHandler);

    ip_addr_copy(ConnectAddr, *msg->Input.Connect.IpAddress);
    if (IP_IS_V6(&ConnectAddr))
        TCP6CountActiveOpen();
    Error = tcp_connect((PTCP_PCB)msg->Input.Connect.Connection->SocketContext,
                        &ConnectAddr, lwip_ntohs(msg->Input.Connect.Port),
                        InternalConnectEventHandler);

    msg->Output.Connect.Error = Error == ERR_OK ? ERR_INPROGRESS : Error;

done:
    KeSetEvent(&msg->Event, IO_NO_INCREMENT, FALSE);
}

err_t
LibTCPConnect(PCONNECTION_ENDPOINT Connection, const ip_addr_t *ipaddr, const u16_t port)
{
    struct lwip_callback_msg *msg;
    err_t ret;

    msg = ExAllocateFromNPagedLookasideList(&MessageLookasideList);
    if (msg)
    {
        KeInitializeEvent(&msg->Event, NotificationEvent, FALSE);
        msg->Input.Connect.Connection = Connection;
        msg->Input.Connect.IpAddress = ipaddr;
        msg->Input.Connect.Port = port;

        LibTCPDispatch(LibTCPConnectCallback, msg);

        if (WaitForEventSafely(&msg->Event))
        {
            ret = msg->Output.Connect.Error;
        }
        else
            ret = ERR_CLSD;

        ExFreeToNPagedLookasideList(&MessageLookasideList, msg);

        return ret;
    }

    return ERR_MEM;
}

static
void
LibTCPShutdownCallback(void *arg)
{
    struct lwip_callback_msg *msg = arg;
    PTCP_PCB pcb = msg->Input.Shutdown.Connection->SocketContext;

    if (!msg->Input.Shutdown.Connection->SocketContext)
    {
        msg->Output.Shutdown.Error = ERR_CLSD;
        goto done;
    }

    LibTCPReturnCreditLocked(msg->Input.Shutdown.Connection);

    /* LwIP makes the (questionable) assumption that SHUTDOWN_RDWR is equivalent to tcp_close().
     * This assumption holds even if the shutdown calls are done separately (even through multiple
     * WinSock shutdown() calls). This assumption means that lwIP has the right to deallocate our
     * PCB without telling us if we shutdown TX and RX. To avoid these problems, we'll clear the
     * socket context if we have called shutdown for TX and RX.
     */
    if (msg->Input.Shutdown.shut_rx != msg->Input.Shutdown.shut_tx) {
        if (msg->Input.Shutdown.shut_rx) {
            msg->Output.Shutdown.Error = tcp_shutdown(pcb, TRUE, FALSE);
        }
        if (msg->Input.Shutdown.shut_tx) {
            msg->Output.Shutdown.Error = tcp_shutdown(pcb, FALSE, TRUE);
        }
    }
    else if (msg->Input.Shutdown.shut_rx) {
        /* We received both RX and TX requests, which seems to mean closing connection from TDI.
         * So call tcp_close, otherwise we risk to be put in TCP_WAIT_* states, which makes further
         * attempts to close the socket to fail in this state.
         *
         * tcp_close frees the PCB on success, so detach the socket context and the
         * callback argument before the call (mirroring LibTCPCloseCallback) and restore
         * them if the close fails and the PCB survives. Clearing SocketContext also stops
         * the epilogue below from touching the freed PCB.
         */
        msg->Input.Shutdown.Connection->SocketContext = NULL;
        tcp_arg(pcb, NULL);
        msg->Output.Shutdown.Error = tcp_close(pcb);
        if (msg->Output.Shutdown.Error)
        {
            msg->Input.Shutdown.Connection->SocketContext = pcb;
            tcp_arg(pcb, msg->Input.Shutdown.Connection);
        }
    }
    else {
        /* This case shouldn't happen */
        DbgPrint("Requested socket shutdown(0, 0) !\n");
    }

    if (!msg->Output.Shutdown.Error)
    {
        if (msg->Input.Shutdown.shut_rx)
        {
            msg->Input.Shutdown.Connection->ReceiveShutdown = TRUE;
            msg->Input.Shutdown.Connection->ReceiveShutdownStatus = STATUS_FILE_CLOSED;
        }

        if (msg->Input.Shutdown.shut_tx)
            msg->Input.Shutdown.Connection->SendShutdown = TRUE;

        if (msg->Input.Shutdown.Connection->ReceiveShutdown &&
            msg->Input.Shutdown.Connection->SendShutdown)
        {
            /* The PCB is not ours anymore. If the tcp_close path above already
             * detached and freed it, SocketContext is NULL and the PCB must not
             * be touched; only detach here when it is still alive (the
             * tcp_shutdown path).
             */
            if (msg->Input.Shutdown.Connection->SocketContext)
            {
                msg->Input.Shutdown.Connection->SocketContext = NULL;
                tcp_arg(pcb, NULL);
            }
            TCPFinEventHandler(msg->Input.Shutdown.Connection, ERR_CLSD);
        }
    }

done:
    KeSetEvent(&msg->Event, IO_NO_INCREMENT, FALSE);
}

err_t
LibTCPShutdown(PCONNECTION_ENDPOINT Connection, const int shut_rx, const int shut_tx)
{
    struct lwip_callback_msg *msg;
    err_t ret;

    msg = ExAllocateFromNPagedLookasideList(&MessageLookasideList);
    if (msg)
    {
        KeInitializeEvent(&msg->Event, NotificationEvent, FALSE);

        msg->Input.Shutdown.Connection = Connection;
        msg->Input.Shutdown.shut_rx = shut_rx;
        msg->Input.Shutdown.shut_tx = shut_tx;

        LibTCPDispatch(LibTCPShutdownCallback, msg);

        if (WaitForEventSafely(&msg->Event))
            ret = msg->Output.Shutdown.Error;
        else
            ret = ERR_CLSD;

        ExFreeToNPagedLookasideList(&MessageLookasideList, msg);

        return ret;
    }

    return ERR_MEM;
}

static
void
LibTCPAbortCallback(void *arg)
{
    struct lwip_callback_msg *msg = arg;
    PCONNECTION_ENDPOINT Connection = msg->Input.Shutdown.Connection;
    PTCP_PCB pcb = Connection->SocketContext;

    if (!pcb)
    {
        msg->Output.Shutdown.Error = ERR_CLSD;
        KeSetEvent(&msg->Event, IO_NO_INCREMENT, FALSE);
        return;
    }

    /* A listening PCB has no peer to reset */
    if (pcb->state == LISTEN)
    {
        msg->Input.Shutdown.shut_rx = 1;
        msg->Input.Shutdown.shut_tx = 1;
        LibTCPShutdownCallback(msg);
        return;
    }

    /* The PCB is not ours anymore; tcp_abort frees it after it sends a reset.
     * Hold the connection lock so readers of SocketContext under it are done. */
    LockObject(Connection);
    Connection->SocketContext = NULL;
    tcp_arg(pcb, NULL);
    tcp_abort(pcb);

    Connection->ReceiveShutdown = TRUE;
    Connection->ReceiveShutdownStatus = STATUS_FILE_CLOSED;
    Connection->SendShutdown = TRUE;
    UnlockObject(Connection);

    msg->Output.Shutdown.Error = ERR_OK;
    TCPFinEventHandler(Connection, ERR_CLSD);

    KeSetEvent(&msg->Event, IO_NO_INCREMENT, FALSE);
}

err_t
LibTCPAbort(PCONNECTION_ENDPOINT Connection)
{
    struct lwip_callback_msg *msg;
    err_t ret;

    msg = ExAllocateFromNPagedLookasideList(&MessageLookasideList);
    if (!msg)
        return ERR_MEM;

    KeInitializeEvent(&msg->Event, NotificationEvent, FALSE);
    msg->Input.Shutdown.Connection = Connection;

    if (LibTCPDispatch(LibTCPAbortCallback, msg) != ERR_OK)
        ret = ERR_MEM;
    else if (WaitForEventSafely(&msg->Event))
        ret = msg->Output.Shutdown.Error;
    else
        ret = ERR_CLSD;

    ExFreeToNPagedLookasideList(&MessageLookasideList, msg);

    return ret;
}

static
void
LibTCPCloseCallback(void *arg)
{
    struct lwip_callback_msg *msg = arg;
    PTCP_PCB pcb = msg->Input.Close.Connection->SocketContext;

    /* Empty the queue even if we're already "closed" */
    LibTCPEmptyQueue(msg->Input.Close.Connection);
    LibTCPAbortPendingAccepts(msg->Input.Close.Connection);

    /* Check if we've already been closed */
    if (msg->Input.Close.Connection->Closing)
    {
        msg->Output.Close.Error = ERR_OK;
        goto done;
    }

    /* Enter "closing" mode if we're doing a normal close */
    if (msg->Input.Close.Callback)
        msg->Input.Close.Connection->Closing = TRUE;

    /* Check if the PCB was already "closed" but the client doesn't know it yet */
    if (!msg->Input.Close.Connection->SocketContext)
    {
        msg->Output.Close.Error = ERR_OK;
        goto done;
    }

    /* What the owner read and lwIP was not told yet: without it the close sees unread data and resets */
    LibTCPReturnCreditLocked(msg->Input.Close.Connection);

    /* Clear the PCB pointer and stop callbacks */
    msg->Input.Close.Connection->SocketContext = NULL;
    tcp_arg(pcb, NULL);

    /* This may generate additional callbacks but we don't care,
     * because they're too inconsistent to rely on */
    msg->Output.Close.Error = tcp_close(pcb);

    if (msg->Output.Close.Error)
    {
        /* Restore the PCB pointer */
        msg->Input.Close.Connection->SocketContext = pcb;
        msg->Input.Close.Connection->Closing = FALSE;
    }
    else if (msg->Input.Close.Callback)
    {
        TCPFinEventHandler(msg->Input.Close.Connection, ERR_CLSD);
    }

done:
    KeSetEvent(&msg->Event, IO_NO_INCREMENT, FALSE);
}

err_t
LibTCPClose(PCONNECTION_ENDPOINT Connection, const int safe, const int callback)
{
    err_t ret;
    struct lwip_callback_msg *msg;

    msg = ExAllocateFromNPagedLookasideList(&MessageLookasideList);
    if (msg)
    {
        KeInitializeEvent(&msg->Event, NotificationEvent, FALSE);

        msg->Input.Close.Connection = Connection;
        msg->Input.Close.Callback = callback;

        if (safe)
            LibTCPCloseCallback(msg);
        else
            LibTCPDispatch(LibTCPCloseCallback, msg);

        if (WaitForEventSafely(&msg->Event))
            ret = msg->Output.Close.Error;
        else
            ret = ERR_CLSD;

        ExFreeToNPagedLookasideList(&MessageLookasideList, msg);

        return ret;
    }

    return ERR_MEM;
}

void
LibTCPAccept(PTCP_PCB pcb, struct tcp_pcb *listen_pcb, void *arg)
{
    ASSERT(arg);

    tcp_arg(pcb, NULL);
    tcp_recv(pcb, InternalRecvEventHandler);
    tcp_urg(pcb, InternalUrgEventHandler);
    tcp_sent(pcb, InternalSendEventHandler);
    tcp_err(pcb, InternalErrorEventHandler);
    tcp_arg(pcb, arg);

    if (IP_IS_V6(&pcb->remote_ip))
        TCP6CountPassiveOpen();

    /* The room the owner stated shrinks with each connection handed over; its next listen request
       states what is left. A room stated with a listen request that the lwIP thread has not applied
       yet shrinks too, else applying it would give back this connection's place and let one
       connection too many in. The backlog in force shrinks in any case: the SYNs that come before
       the stated room is applied must not see this connection's place free */
    if (listen_pcb && listen_pcb->callback_arg)
    {
        PCONNECTION_ENDPOINT Listener = listen_pcb->callback_arg;

        InterlockedIncrement(&Listener->ListenHanded);
        if (Listener->ListenRoom > 1)
            InterlockedDecrement(&Listener->ListenRoom);
        if (Listener->RoomManaged && ((struct tcp_pcb_listen *)listen_pcb)->backlog)
            ((struct tcp_pcb_listen *)listen_pcb)->backlog--;
    }

    tcp_accepted(listen_pcb);
}

err_t
LibTCPGetHostName(PTCP_PCB pcb, ip_addr_t *const ipaddr, u16_t *const port)
{
    if (!pcb)
        return ERR_CLSD;

    /* IPv4, IPv6 (with its zone) or, for a dual stack PCB not connected yet, IPADDR_TYPE_ANY */
    ip_addr_copy(*ipaddr, pcb->local_ip);
    /* lwIP keeps ports in host order, our callers want network order */
    *port = lwip_htons(pcb->local_port);

    return ERR_OK;
}

err_t
LibTCPGetPeerName(PTCP_PCB pcb, ip_addr_t * const ipaddr, u16_t * const port)
{
    if (!pcb)
        return ERR_CLSD;

    ip_addr_copy(*ipaddr, pcb->remote_ip);
    *port = lwip_htons(pcb->remote_port);

    return ERR_OK;
}

void
LibTCPSetNoDelay(
    PTCP_PCB pcb,
    BOOLEAN Set)
{
    if (Set)
        pcb->flags |= TF_NODELAY;
    else
        pcb->flags &= ~TF_NODELAY;
}

/* Gives a connection the TCP options its socket set before the connection existed (TCP_OPT_xxx in Set; see
   ADDRESS_FILE). A listening PCB is left alone: it has no such fields, and what it accepts is given the options
   when it is accepted. */
void
LibTCPApplyOptions(
    PTCP_PCB pcb,
    UCHAR Set,
    BOOLEAN NoDelay,
    BOOLEAN KeepAlive,
    u32_t KeepAliveTime,
    u32_t KeepAliveInterval)
{
    if (!pcb || pcb->state == LISTEN)
        return;

    if (Set & TCP_OPT_NODELAY)
        LibTCPSetNoDelay(pcb, NoDelay);
    if (Set & TCP_OPT_KEEPALIVE)
        LibTCPSetKeepAlive(pcb, KeepAlive);
    if (Set & TCP_OPT_KEEPALIVEVALS)
        LibTcpSetKeepAliveValues(pcb, KeepAliveTime, KeepAliveInterval);
}

void
LibTCPSetKeepAlive(
    PTCP_PCB pcb,
    BOOLEAN Set)
{
    if (Set)
        pcb->so_options |= SOF_KEEPALIVE;
    else
        pcb->so_options &= ~SOF_KEEPALIVE;
}

void
LibTcpSetKeepAliveValues(
    PTCP_PCB pcb,
    u32_t KeepAliveTime,
    u32_t KeepAliveInterval
)
{
    pcb->keep_idle = KeepAliveTime;
    pcb->keep_intvl = KeepAliveInterval;
    pcb->keep_cnt = 10;
}

void
LibTCPGetSocketStatus(
    PTCP_PCB pcb,
    PULONG State)
{
    /* Translate state from enum tcp_state -> MIB_TCP_STATE */
    *State = pcb->state + 1;
}

/* Copies up to MaxRows of the connections in TIME-WAIT (lwIP keeps them in tcp_tw_pcbs, with no
   connection endpoint any more) and returns how many there are, which may be more than MaxRows.
   Only IPv4 connections are listed. The caller must not hold the core lock */
ULONG
LibTCPEnumTimeWait(
    PLIBTCP_TIMEWAIT_ROW Rows,
    ULONG MaxRows)
{
    struct tcp_pcb *pcb;
    ULONG Total = 0;

    LOCK_TCPIP_CORE();
    for (pcb = tcp_tw_pcbs; pcb != NULL; pcb = pcb->next)
    {
        if (!IP_IS_V4_VAL(pcb->local_ip) || !IP_IS_V4_VAL(pcb->remote_ip))
            continue;

        if (Total < MaxRows)
        {
            Rows[Total].LocalAddr = ip4_addr_get_u32(ip_2_ip4(&pcb->local_ip));
            Rows[Total].LocalPort = lwip_htons(pcb->local_port);
            Rows[Total].RemoteAddr = ip4_addr_get_u32(ip_2_ip4(&pcb->remote_ip));
            Rows[Total].RemotePort = lwip_htons(pcb->remote_port);
        }
        Total++;
    }
    UNLOCK_TCPIP_CORE();

    return Total;
}
