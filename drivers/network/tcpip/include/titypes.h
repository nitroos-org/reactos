/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TCP/IP protocol driver
 * FILE:        include/titypes.h
 * PURPOSE:     TCP/IP protocol driver types
 */

#pragma once

/*
 * VOID ReferenceObject(
 *     PVOID Object)
 */
#define ReferenceObject(Object)                            \
{                                                          \
    ASSERT((Object)->RefCount);                            \
    InterlockedIncrement(&((Object)->RefCount));           \
}

/*
 * VOID DereferenceObject(
 *     PVOID Object)
 */
#define DereferenceObject(Object)                           \
{                                                           \
    ASSERT((Object)->RefCount);                             \
    if (InterlockedDecrement(&((Object)->RefCount)) == 0)   \
        (((Object)->Free)(Object));                         \
}

/*
 * VOID LockObject(PVOID Object)
 */
#define LockObject(Object) do                                   \
{                                                               \
    ReferenceObject(Object);                                    \
    KeEnterCriticalRegion();                                    \
    ExAcquireResourceExclusiveLite(&(Object)->Resource, TRUE);  \
} while(0)

/*
 * VOID UnlockObject(PVOID Object)
 */
#define UnlockObject(Object) do                             \
{                                                           \
    ExReleaseResourceLite(&(Object)->Resource);             \
    KeLeaveCriticalRegion();                                \
    DereferenceObject(Object);                              \
} while(0)

#define ASSERT_TCPIP_OBJECT_LOCKED(Object) ASSERT(ExIsResourceAcquiredExclusiveLite(&(Object)->Resource))

#include <ip.h>

struct _ADDRESS_FILE;

/***************************************************
* Connection-less communication support structures *
***************************************************/

typedef NTSTATUS (*DATAGRAM_SEND_ROUTINE)(
    struct _ADDRESS_FILE *AddrFile,
    PTDI_CONNECTION_INFORMATION ConnInfo,
    PCHAR Buffer,
    ULONG DataSize,
    PULONG DataUsed);

/* Datagram completion handler prototype */
typedef VOID (*DATAGRAM_COMPLETION_ROUTINE)(
    PVOID Context,
    NDIS_STATUS Status,
    ULONG Count);

typedef DATAGRAM_COMPLETION_ROUTINE PDATAGRAM_COMPLETION_ROUTINE;

typedef struct _DATAGRAM_RECEIVE_REQUEST {
    struct _ADDRESS_FILE *AddressFile;     /* AddressFile on behalf of */
    LIST_ENTRY ListEntry;                  /* Entry on list */
    IP_ADDRESS RemoteAddress;              /* Remote address we receive from (NULL means any) */
    USHORT RemotePort;                     /* Remote port we receive from (0 means any) */
    PTDI_CONNECTION_INFORMATION ReturnInfo;/* Return information */
    PCHAR Buffer;                          /* Pointer to receive buffer */
    ULONG BufferSize;                      /* Size of Buffer */
    DATAGRAM_COMPLETION_ROUTINE Complete;  /* Completion routine */
    PVOID Context;                         /* Pointer to context information */
    DATAGRAM_COMPLETION_ROUTINE UserComplete;   /* Completion routine */
    PVOID UserContext;                     /* Pointer to context information */
    PIRP Irp;                              /* IRP on behalf of */
    ULONG Flags;                           /* The TDI receive flags (TDI_RECEIVE_NITRO_PORT_UNREACHABLE) */
} DATAGRAM_RECEIVE_REQUEST, *PDATAGRAM_RECEIVE_REQUEST;

/* Datagram build routine prototype */
typedef NTSTATUS (*DATAGRAM_BUILD_ROUTINE)(
    PVOID Context,
    PIP_ADDRESS LocalAddress,
    USHORT LocalPort,
    PIP_PACKET *IPPacket);

typedef struct _DATAGRAM_SEND_REQUEST {
    LIST_ENTRY ListEntry;
    PNDIS_PACKET PacketToSend;
    DATAGRAM_COMPLETION_ROUTINE Complete; /* Completion routine */
    PVOID Context;                        /* Pointer to context information */
    IP_PACKET Packet;
    UINT BufferSize;
    IP_ADDRESS RemoteAddress;
    USHORT RemotePort;
    ULONG Flags;                          /* Protocol specific flags */
} DATAGRAM_SEND_REQUEST, *PDATAGRAM_SEND_REQUEST;

/* How an address file was bound (Winsock: none, SO_REUSEADDR, SO_EXCLUSIVEADDRUSE) */
#define ADDR_SHARE_UNIQUE     0
#define ADDR_SHARE_REUSE      1
#define ADDR_SHARE_EXCLUSIVE  2

/* The options of ADDRESS_FILE.TcpOptSet */
#define TCP_OPT_NODELAY        0x01
#define TCP_OPT_KEEPALIVE      0x02
#define TCP_OPT_KEEPALIVEVALS  0x04

/* Transport address file context structure. The FileObject->FsContext2
   field holds a pointer to this structure */
typedef struct _ADDRESS_FILE {
    LIST_ENTRY ListEntry;                 /* Entry on list */
    LONG RefCount;                        /* Reference count */
    OBJECT_FREE_ROUTINE Free;             /* Routine to use to free resources for the object */
    ERESOURCE Resource;                   /* Resource to manipulate this structure */
    IP_ADDRESS Address;                   /* Address of this address file. An IPv6 socket bound to ::ffff:a.b.c.d
                                             (dual stack) has the IPv4 address a.b.c.d here */
    USHORT Family;                        /* Address family: the TDI address type the socket was opened with
                                             (TDI_ADDRESS_TYPE_IP, or TDI_ADDRESS_TYPE_IP6 for an IPv6 socket) */
    BOOLEAN DualStack;                    /* An IPv6 socket that takes IPv4 as well (IPV6_V6ONLY off) */
    UCHAR Zone6;                          /* The lwIP zone (netif index) of a link-local IPv6 address, else 0 */
    USHORT Protocol;                      /* Protocol number */
    USHORT Port;                          /* Network port (network byte order) */
    LONG Sharers;                         /* Number of file objects with this addr file */
    UCHAR ShareMode;                      /* ADDR_SHARE_xxx: SO_REUSEADDR / SO_EXCLUSIVEADDRUSE at bind */
    BOOLEAN PortReleased;                 /* The last handle is closed: no longer a bound endpoint, though
                                             connections may still hold the object */
    UCHAR TTL;                            /* Time to live stored in packets sent from this address file */
    UINT DF;                              /* Don't fragment */
    BOOLEAN DfRefuseOversize;             /* An ICMP echo request with DF: a datagram larger than the interface MTU
                                             is not sent (STATUS_INVALID_BUFFER_SIZE) instead of being fragmented */
    UINT BCast;                           /* Receive broadcast packets */
    UINT HeaderIncl;                      /* Include header in RawIP packets */
    DATAGRAM_COMPLETION_ROUTINE Complete; /* Completion routine for delete request */
    PVOID Context;                        /* Delete request context */
    DATAGRAM_SEND_ROUTINE Send;           /* Routine to send a datagram */
    LIST_ENTRY ReceiveQueue;              /* List of outstanding receive requests */
    LONG Completing;                      /* Receives being completed: the owner posts the next one when the
                                             completion returns (datagram.c) */
    LIST_ENTRY PendingDatagrams;          /* UDP datagrams that came during such a completion, for the receive it
                                             posts, in order. Bounded, under the object lock (datagram.c) */
    ULONG PendingCount;
    ULONG PendingBytes;
    BOOLEAN PendingBusy;                  /* A thread is handing the pending datagrams to receives */
    LIST_ENTRY TransmitQueue;            /* List of outstanding transmit requests */
    struct _CONNECTION_ENDPOINT *Connection;
    /* Associated connection or NULL if no associated connection exist */
    struct _CONNECTION_ENDPOINT *Listener;
    /* Associated listener (see transport/tcp/accept.c) */
    IP_ADDRESS AddrCache;                 /* One entry address cache (destination
                                             address of last packet transmitted) */
    HANDLE ProcessId;                     /* Creator process ID */
    PVOID SubProcessTag;                  /* Creator process tag */
    LARGE_INTEGER CreationTime;           /* Time of creation */
    LIST_ENTRY FwPortEntry;               /* Bucket of AddressFilePortHash (by Port), under AddressFileListLock: the inbound filter
                                             finds the owner of a local port without scanning every address file */
    PVOID FwCreator;                      /* Creator process (referenced EPROCESS) while the address file is listed: keeps its id from
                                             being handed out again, and says which process the id must still belong to (nitrofw.c) */
    PVOID FwImage;                        /* Creator image path for the inbound filter (nitrofw.c), lazy */
    BOOLEAN FwImageTried;                 /* Image resolution already attempted (nitrofw.c) */
    BOOLEAN ExplicitPort;                 /* The client asked for this port (not an ephemeral one): UDP listeners for the block prompt */
    /* The TCP options the socket set (INFO_TYPE_CONNECTION: TCP_NODELAY, SO_KEEPALIVE, SIO_KEEPALIVE_VALS). They
       are kept here, because the connection they are for may not exist yet (set before connect or listen), and given
       to every connection endpoint associated with the address file and to every connection a listener accepts
       (cinfo.c: TcpOptionsApply) */
    UCHAR TcpOptSet;                      /* TCP_OPT_xxx: which of the below were set */
    BOOLEAN TcpNoDelay;
    BOOLEAN TcpKeepAlive;
    ULONG TcpKeepAliveTime;               /* The values of SIO_KEEPALIVE_VALS, as lwIP takes them */
    ULONG TcpKeepAliveInterval;
    /* The multicast hop limit (TTL), loop and interface index of a datagram socket: IPV6_MULTICAST_* of an IPv6 UDP
       socket (ip/transport/udp/udp6.c), IP_MULTICAST_* of an IPv4 UDP or raw one (udp.c, rawip.c); and the IPv6
       groups it joined (allocated with the first one, under the object lock); TTL is its unicast hop limit */
    UCHAR McastHops;
    BOOLEAN McastLoop;
    ULONG McastIf;
    ULONG UnicastIf;                      /* IPv4 IP_UNICAST_IF: the interface index (IP_INTERFACE.Index) the socket's
                                             datagrams leave by, 0 = the route decides (udp.c) */
    struct _UDP6_MEMBERSHIPS *Groups6;
    /* The IPv4 groups a UDP or raw socket (or a dual stack IPv6 one) joined, each with its source filter (udp.c;
       allocated with the first one, changed under the object lock and the core lock) */
    struct _UDP4_MEMBERSHIPS *Groups4;
    /* A raw socket: whether its opener may use any protocol and the header-include option (Administrators,
       LocalSystem, LocalService, NetworkService; main.c). An unprivileged one (an ICMP or ICMPv6 socket of a
       standard user) sends echo requests only. HeaderIncl6: IPV6_HDRINCL of a raw IPv6 socket (off by default;
       HeaderIncl above is the IPv4 one, which is about receives as well) */
    BOOLEAN RawPrivileged;
    BOOLEAN HeaderIncl6;
    /* The user of the token that opened the address file (for AFD's open at bind: the application's), or NULL.
       Its options asked for by entity id from another process are its user's or an administrator's to set
       (TiCheckAddressFileAccess, main.c). Nonpaged, OWNER_SID_TAG; freed with the address file */
    PSID OwnerSid;

    /* The following members are used to control event notification */

    /* Connection indication handler */
    PTDI_IND_CONNECT ConnectHandler;
    PVOID ConnectHandlerContext;
    BOOLEAN RegisteredConnectHandler;
    /* Disconnect indication handler */
    PTDI_IND_DISCONNECT DisconnectHandler;
    PVOID DisconnectHandlerContext;
    BOOLEAN RegisteredDisconnectHandler;
    /* Error indication handler */
    PTDI_IND_ERROR ErrorHandler;
    PVOID ErrorHandlerContext;
    PVOID ErrorHandlerOwner;
    BOOLEAN RegisteredErrorHandler;
    /* Receive indication handler */
    PTDI_IND_RECEIVE ReceiveHandler;
    PVOID ReceiveHandlerContext;
    BOOLEAN RegisteredReceiveHandler;
    /* Receive datagram indication handler */
    PTDI_IND_RECEIVE_DATAGRAM ReceiveDatagramHandler;
    PVOID ReceiveDatagramHandlerContext;
    volatile LONG ReceiveHandlersActive;  /* Receive datagram handler calls in progress (under the object lock when started) */
    BOOLEAN RegisteredReceiveDatagramHandler;
    /* Expedited receive indication handler */
    PTDI_IND_RECEIVE_EXPEDITED ExpeditedReceiveHandler;
    PVOID ExpeditedReceiveHandlerContext;
    BOOLEAN RegisteredExpeditedReceiveHandler;
    /* Chained receive indication handler */
    PTDI_IND_CHAINED_RECEIVE ChainedReceiveHandler;
    PVOID ChainedReceiveHandlerContext;
    BOOLEAN RegisteredChainedReceiveHandler;
    /* Chained receive datagram indication handler */
    PTDI_IND_CHAINED_RECEIVE_DATAGRAM ChainedReceiveDatagramHandler;
    PVOID ChainedReceiveDatagramHandlerContext;
    BOOLEAN RegisteredChainedReceiveDatagramHandler;
    /* Chained expedited receive indication handler */
    PTDI_IND_CHAINED_RECEIVE_EXPEDITED ChainedReceiveExpeditedHandler;
    PVOID ChainedReceiveExpeditedHandlerContext;
    BOOLEAN RegisteredChainedReceiveExpeditedHandler;
} ADDRESS_FILE, *PADDRESS_FILE;

/* Structure used to search through Address Files */
typedef struct _AF_SEARCH {
    PLIST_ENTRY Next;       /* Next address file to check */
    PIP_ADDRESS Address;    /* Pointer to address to be found */
    USHORT Port;            /* Network port */
    USHORT Protocol;        /* Protocol number */
} AF_SEARCH, *PAF_SEARCH;

/*******************************************************
* Connection-oriented communication support structures *
*******************************************************/

typedef struct _TCP_RECEIVE_REQUEST {
  LIST_ENTRY ListEntry;                 /* Entry on list */
  PNDIS_BUFFER Buffer;                  /* Pointer to receive buffer */
  ULONG BufferSize;                     /* Size of Buffer */
  DATAGRAM_COMPLETION_ROUTINE Complete; /* Completion routine */
  PVOID Context;                        /* Pointer to context information */
} TCP_RECEIVE_REQUEST, *PTCP_RECEIVE_REQUEST;

/* Connection states */
typedef enum {
  ctListen = 0,   /* Waiting for incoming connection requests */
  ctSynSent,      /* Waiting for matching connection request */
  ctSynReceived,  /* Waiting for connection request acknowledgment */
  ctEstablished,  /* Connection is open for data transfer */
  ctFinWait1,     /* Waiting for termination request or ack. for same */
  ctFinWait2,     /* Waiting for termination request from remote TCP */
  ctCloseWait,    /* Waiting for termination request from local user */
  ctClosing,      /* Waiting for termination ack. from remote TCP */
  ctLastAck,      /* Waiting for termination request ack. from remote TCP */
  ctTimeWait,     /* Waiting for enough time to pass to be sure the remote TCP
                     received the ack. of its connection termination request */
  ctClosed        /* Represents a closed connection */
} CONNECTION_STATE, *PCONNECTION_STATE;


/* Structure for an TCP segment */
typedef struct _TCP_SEGMENT {
  LIST_ENTRY ListEntry;
  PIP_PACKET IPPacket;        /* Pointer to IP packet */
  PVOID SegmentData;          /* Pointer to segment data */
  ULONG SequenceNumber;       /* Sequence number of first byte in segment */
  ULONG Length;               /* Number of bytes in segment */
  ULONG BytesDelivered;       /* Number of bytes already delivered to the client */
} TCP_SEGMENT, *PTCP_SEGMENT;

#include <chew.h>

typedef struct _TDI_BUCKET {
    LIST_ENTRY Entry;
    struct _CONNECTION_ENDPOINT *AssociatedEndpoint;
    TDI_REQUEST Request;
    NTSTATUS Status;
    ULONG Information;
    ULONG LoopTicket;                  /* A send to a peer on this machine: completes when the loopback worker has this ticket done */
    BOOLEAN Urgent;                    /* A send whose last byte is urgent data (TDI_SEND_EXPEDITED) */
    CHEW_RESERVED_ITEM ReservedItem;   /* Completion when no Chew work item can be allocated */
} TDI_BUCKET, *PTDI_BUCKET;

/* Transport connection context structure A.K.A. Transmission Control Block
   (TCB) in TCP terminology. The FileObject->FsContext2 field holds a pointer
   to this structure */
typedef struct _CONNECTION_ENDPOINT {
    PVOID SocketContext;        /* Context for lower layer (MUST be first member in struct) */
    LIST_ENTRY ListEntry;       /* Entry on list */
    LONG RefCount;              /* Reference count */
    OBJECT_FREE_ROUTINE Free;   /* Routine to use to free resources for the object */
    ERESOURCE Resource;         /* The lock protecting this structure */
    PVOID ClientContext;        /* Pointer to client context information */
    PADDRESS_FILE AddressFile;  /* Associated address file object (NULL if none) */
    IPv4_RAW_ADDRESS ConnectAddress; /* Local address of the connect, if the address file has none */

    /* Requests */
    LIST_ENTRY ConnectRequest; /* Queued connect requests */
    LIST_ENTRY ListenRequest;  /* Queued listen requests */
    LIST_ENTRY ReceiveRequest; /* Queued receive requests */
    LIST_ENTRY OobRequest;     /* The queued receive of urgent data (TDI_RECEIVE_EXPEDITED), at most one */
    /* That receive, completed with urgent bytes and not yet handed to its owner: the receives of the stream wait
       until it is (event.c), so the owner learns of the urgent byte before the data behind it or the end (object lock) */
    struct _TDI_BUCKET *UrgentCompletion;
    LIST_ENTRY SendRequest;    /* Queued send requests */
    LIST_ENTRY ShutdownRequest;/* Queued shutdown requests */

    LIST_ENTRY PacketQueue;    /* Queued received packets waiting to be processed */

    /* Accepted connections no listen request has taken yet (lwIP thread only) */
    LIST_ENTRY PendingAccepts;
    ULONG PendingAcceptCount;

    /* Connections the owner of a listener (AFD) has room for, stated by a listen request, plus one
       (0: none stated); the lwIP thread takes it and then admits no more than that. A connection handed
       over before the lwIP thread takes it is taken off it (LibTCPAccept) */
    volatile LONG ListenRoom;
    BOOLEAN RoomManaged;
    /* Connections handed over to a listen request since the last one was made: the owner has not counted them
       in its queue yet when it states the room again (TCPSetListenRoom) */
    volatile LONG ListenHanded;
    /* SO_OOBINLINE of the owner of a listener: the connections it takes keep the urgent byte in the stream from
       their first segment (TCPSetListenOobInline) */
    BOOLEAN ListenOobInline;

    /* Disconnect Timer */
    KTIMER DisconnectTimer;
    KDPC DisconnectDpc;
    PIO_WORKITEM DisconnectWorkItem;

    /* Socket state */
    BOOLEAN SendShutdown;
    BOOLEAN ReceiveShutdown;
    NTSTATUS ReceiveShutdownStatus;
    /* A reset came after the peer's end while nothing was on its way to the peer: sends fail, the data that
       arrived stays and ends normally (InternalErrorEventHandler) */
    BOOLEAN ResetAfterEnd;
    BOOLEAN Closing;

    /* Receive window (lwip_glue/tcp.c): bytes read from the queue that lwIP was not told yet (object lock) */
    ULONG RecvCredit;
    /* The nonpaged pool held by the segments waiting in PacketQueue (counted in lwip_glue/tcp.c) */
    LONG QueuedBytes;
    /* The receive window as the lwIP side last saw it, and its largest size (core lock; read by readers
       without it): a reader does not take the core lock while the window is mostly open */
    ULONG RecvWndNow, RecvWndMax;
    /* The window grows with use (lwip_glue/tcp.c): bytes read so far (object lock) and as of the last growth, whether
       it autotunes (a socket that set no SO_RCVBUF), the window asked for (0: not set yet), and a smaller one asked
       for, reached as the peer uses what it was told (0: none) (core lock) */
    BOOLEAN AutoTune;
    ULONG Consumed, AutoSeen;
    ULONG WndTarget, WndCap;
    /* What the owner read lately, for the receive memory limits: Consumed at the last two marks and when the last
       one was set (core lock) */
    ULONG ReadMark, ReadMarkOld;
    ULONGLONG ReadMarkTime;
    /* The owner took more than its socket buffer holds: its application reads (core lock) */
    BOOLEAN ReadProven;

    struct _CONNECTION_ENDPOINT *Next; /* Next connection in address file list */
} CONNECTION_ENDPOINT, *PCONNECTION_ENDPOINT;



/*************************
* TDI support structures *
*************************/

/* Transport control channel context structure. The FileObject->FsContext2
   field holds a pointer to this structure */
typedef struct _CONTROL_CHANNEL {
    LIST_ENTRY ListEntry;       /* Entry on list */
    LONG RefCount;              /* Reference count */
    OBJECT_FREE_ROUTINE Free;   /* Routine to use to free resources for the object */
    KSPIN_LOCK Lock;            /* Spin lock to protect this structure */
} CONTROL_CHANNEL, *PCONTROL_CHANNEL;

/* Transport (TCP/UDP) endpoint context structure. The FileObject->FsContext
   field holds a pointer to this structure */
typedef struct _TRANSPORT_CONTEXT {
    union {
        HANDLE AddressHandle;
        CONNECTION_CONTEXT ConnectionContext;
        HANDLE ControlChannel;
    } Handle;
    BOOLEAN CancelIrps;
    KEVENT CleanupEvent;
} TRANSPORT_CONTEXT, *PTRANSPORT_CONTEXT;

typedef struct _TI_QUERY_CONTEXT {
    PIRP Irp;
    PMDL InputMdl;
    PMDL OutputMdl;
    TCP_REQUEST_QUERY_INFORMATION_EX QueryInfo;
} TI_QUERY_CONTEXT, *PTI_QUERY_CONTEXT;

/* EOF */
