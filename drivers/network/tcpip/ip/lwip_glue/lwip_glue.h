#ifndef _LWIP_GLUE_H_
#define _LWIP_GLUE_H_

#include <lwip/tcp.h>
#include <lwip/pbuf.h>
#include <lwip/ip_addr.h>
#include <tcpip.h>

#ifndef LWIP_TAG
    #define LWIP_TAG         'PIwl'
    #define LWIP_MESSAGE_TAG 'sMwl'
    #define LWIP_QUEUE_TAG   'uQwl'
    #define LWIP_ACCEPT_TAG  'cAwl'
    #define LWIP_REOPEN_TAG  'oRwl'
#endif

typedef struct tcp_pcb* PTCP_PCB;

typedef struct _QUEUE_ENTRY
{
    struct pbuf *p;
    ULONG Offset;
    /* The nonpaged pool this entry holds (its pbufs and itself), counted while it waits to be read */
    ULONG Mem;
    /* Non-zero: p is a coalescing chunk of the receive queue (LibTCPEnqueuePacket) with room for this many bytes;
       small segments are copied into it, and its len / tot_len grow as they are */
    ULONG Cap;
    LIST_ENTRY ListEntry;
} QUEUE_ENTRY, *PQUEUE_ENTRY;

struct lwip_callback_msg
{
    /* Synchronization */
    KEVENT Event;

    /* Input */
    union {
        struct {
            PVOID Arg;
        } Socket;
        struct {
            struct tcp_pcb* pcb;
        } FreeSocket;
        struct {
            PCONNECTION_ENDPOINT Connection;
            const ip_addr_t *IpAddress;
            u16_t Port;
            /* A connect's bind with a port chosen without knowing the remote endpoint (LibTCPBindForConnect):
               NULL for any other bind. RemotePort is in network order */
            const ip_addr_t *RemoteIp;
            u16_t RemotePort;
        } Bind;
        struct {
            PCONNECTION_ENDPOINT Connection;
            u8_t Backlog;
        } Listen;
        struct {
            PCONNECTION_ENDPOINT Connection;
            void *Data;
            u32_t DataLength;
            PTDI_BUCKET Bucket;
            int Urgent;
        } Send;
        struct {
            PCONNECTION_ENDPOINT Connection;
            const ip_addr_t *IpAddress;
            u16_t Port;
        } Connect;
        struct {
            PCONNECTION_ENDPOINT Connection;
            int shut_rx;
            int shut_tx;
        } Shutdown;
        struct {
            PCONNECTION_ENDPOINT Connection;
            int Callback;
        } Close;
    } Input;

    /* Output */
    union {
        struct {
            struct tcp_pcb *NewPcb;
        } Socket;
        struct {
            err_t Error;
            u16_t Port;
            BOOLEAN Moved;      /* LibTCPBindForConnect bound a port other than the one asked for */
        } Bind;
        struct {
            struct tcp_pcb *NewPcb;
        } Listen;
        struct {
            err_t Error;
            u32_t Information;
            ULONG LoopTicket;
        } Send;
        struct {
            err_t Error;
        } Connect;
        struct {
            err_t Error;
        } Shutdown;
        struct {
            err_t Error;
        } Close;
    } Output;
};

NTSTATUS    LibTCPGetDataFromConnectionQueue(PCONNECTION_ENDPOINT Connection, PUCHAR RecvBuffer, UINT RecvLen, UINT *Received);
VOID        LibTCPReturnReceiveCredit(PCONNECTION_ENDPOINT Connection);
NTSTATUS    LibTCPSetReceiveWindow(PCONNECTION_ENDPOINT Connection, ULONG Size);

/* Completions made under the core lock (transport/tcp/event.c) */
extern VOID TCPInitDeferredCompletions(VOID);
extern BOOLEAN TCPTakeDeferredCompletions(PLIST_ENTRY Taken);
extern VOID TCPRunDeferredCompletions(PLIST_ENTRY Taken, BOOLEAN TcpipThread);

/* External TCP event handlers */
extern void TCPConnectEventHandler(void *arg, const err_t err);
extern void TCPAcceptEventHandler(void *arg, PTCP_PCB newpcb);
extern void TCPSendEventHandler(void *arg, const u16_t space);
extern void TCPFinEventHandler(void *arg, const err_t err);
extern void TCPRecvEventHandler(void *arg);
/* The urgent byte of the peer is in the out-of-band slot of the pcb (the core lock is held) */
extern void TCPUrgEventHandler(void *arg, PTCP_PCB pcb);
/* Ends the receive of urgent data that waits, without a byte (the connection object lock is held) */
extern VOID FlushUrgentQueue(PCONNECTION_ENDPOINT Connection, const NTSTATUS Status);

extern BOOLEAN TCPIpv6Links;

/* A TA_IP_ADDRESS or TA_IP6_ADDRESS of an lwIP address and port (transport/tcp/tcp.c) */
NTSTATUS TCPBuildTransportAddress(const ip_addr_t *Ip, USHORT Port, PTRANSPORT_ADDRESS Address, ULONG Length,
                                  BOOLEAN CoreLocked);

/* Port bitmap (transport/tcp/tcp.c) */
extern UINT TCPAllocateEphemeralPort(BOOLEAN (*InUse)(ULONG Port));
extern VOID TCPFreePort(const UINT Port);

/* TCP functions */
PTCP_PCB    LibTCPSocket(void *arg);
VOID        LibTCPFreeSocket(PTCP_PCB pcb);
/* ipaddr: an IPv4 or IPv6 address, or IP_ANY_TYPE for a dual stack socket on the unspecified address */
err_t       LibTCPBind(PCONNECTION_ENDPOINT Connection, const ip_addr_t *ipaddr, const u16_t port, u16_t *const BoundPort);
/* The bind of a connect to RemoteIp:RemotePort (network order) from a port that was chosen without knowing the remote
   endpoint (the implicit bind of an IPv6 socket). When a TIME-WAIT of that remote endpoint holds the port, another
   port is chosen as for an IPv4 connect (only a TIME-WAIT of this remote endpoint counts) and bound instead, and
   *Moved is set; the caller then owns the new port in the port bitmap and gives up the old one. Errors as LibTCPBind,
   ERR_USE when every free port has a TIME-WAIT of this remote endpoint, ERR_MEM when every port is taken */
err_t       LibTCPBindForConnect(PCONNECTION_ENDPOINT Connection, const ip_addr_t *ipaddr, const u16_t port,
                                 const ip_addr_t *RemoteIp, u16_t RemotePort, u16_t *const BoundPort, BOOLEAN *Moved);
/* RemoteIp NULL: no remote endpoint known, ports with any TIME-WAIT PCB are skipped. Otherwise only the TIME-WAIT of that
   remote endpoint (RemotePort in host order) counts. Returns the port in network order, (UINT)-1 when every port is taken,
   or LIBTCP_PORT_TIME_WAIT when only that remote endpoint's TIME-WAIT keeps the free ports from it */
#define LIBTCP_PORT_TIME_WAIT ((UINT)-2)
UINT        LibTCPAllocateEphemeralPort(const ip4_addr_t *RemoteIp, u16_t RemotePort);
PTCP_PCB    LibTCPListen(PCONNECTION_ENDPOINT Connection, UINT Backlog);
VOID        LibTCPClaimPendingAccept(PCONNECTION_ENDPOINT Listener);
err_t       LibTCPSend(PCONNECTION_ENDPOINT Connection, void *const dataptr, const u32_t len, ULONG *sent, const int safe, PTDI_BUCKET Bucket,
                       PULONG LoopTicket, const int Urgent);
/* The urgent data of the peer. LibTCPReceiveUrgent takes the urgent bytes out of the queue of the pcb into Buffer
   (NITRO_OOB_ENTRY records when it holds one or more, else one byte: nitrotdi.h; STATUS_SUCCESS, *Received the bytes
   written) or, with none there, queues Bucket as the waiting receive (STATUS_PENDING); a connection that cannot get any
   is completed with STATUS_SUCCESS and no byte. LibTCPTakeUrgent is for the urgent event (core lock held): it returns the
   bytes written to Buffer, 0 when the queue is empty */
NTSTATUS    LibTCPReceiveUrgent(PCONNECTION_ENDPOINT Connection, PUCHAR Buffer, ULONG BufferLength, PULONG Received, PTDI_BUCKET Bucket);
ULONG       LibTCPTakeUrgent(PTCP_PCB pcb, PUCHAR Buffer, ULONG BufferLength);
/* SO_OOBINLINE: the urgent byte stays in the stream */
void        LibTCPSetOobInline(PCONNECTION_ENDPOINT Connection, BOOLEAN Inline);
err_t       LibTCPConnect(PCONNECTION_ENDPOINT Connection, const ip_addr_t *ipaddr, const u16_t port);
err_t       LibTCPShutdown(PCONNECTION_ENDPOINT Connection, const int shut_rx, const int shut_tx);
err_t       LibTCPAbort(PCONNECTION_ENDPOINT Connection);
err_t       LibTCPClose(PCONNECTION_ENDPOINT Connection, const int safe, const int callback);

err_t       LibTCPGetPeerName(PTCP_PCB pcb, ip_addr_t *const ipaddr, u16_t *const port);
err_t       LibTCPGetHostName(PTCP_PCB pcb, ip_addr_t *const ipaddr, u16_t *const port);
void        LibTCPAccept(PTCP_PCB pcb, struct tcp_pcb *listen_pcb, void *arg);

/* The counters of the IPv6 path (ip/transport/tcp/nd6info.c) */
VOID        TCP6CountActiveOpen(VOID);
VOID        TCP6CountPassiveOpen(VOID);
void        LibTCPSetNoDelay(PTCP_PCB pcb, BOOLEAN Set);
void        LibTCPApplyOptions(PTCP_PCB pcb, UCHAR Set, BOOLEAN NoDelay, BOOLEAN KeepAlive, u32_t KeepAliveTime, u32_t KeepAliveInterval);
void        LibTCPSetKeepAlive(PTCP_PCB pcb, BOOLEAN Set);
void        LibTcpSetKeepAliveValues(PTCP_PCB pcb, u32_t KeepAliveTime, u32_t KeepAliveInterval);
void        LibTCPGetSocketStatus(PTCP_PCB pcb, PULONG State);
/* A connection in TIME-WAIT: addresses and ports in network byte order (the layout of TCP_TIMEWAIT_ROW) */
typedef struct _LIBTCP_TIMEWAIT_ROW
{
    ULONG LocalAddr;
    ULONG LocalPort;
    ULONG RemoteAddr;
    ULONG RemotePort;
} LIBTCP_TIMEWAIT_ROW, *PLIBTCP_TIMEWAIT_ROW;

ULONG       LibTCPEnumTimeWait(PLIBTCP_TIMEWAIT_ROW Rows, ULONG MaxRows);

VOID        LibTCPInitQueueLimits(VOID);

/* IP functions */
void LibIPInsertPacket(void *ifarg, const void *const data, const u32_t size);
void LibIPInitialize(void);
void LibIPShutdown(void);

/* Frees the blocks that malloc kept for reuse (memory.c) */
void LibMemoryTrim(void);

/* The nonpaged pool a block of lwIP's malloc takes, 0 if the pointer is not one (memory.c) */
SIZE_T LibMemoryBlockSize(const void *mem);

#endif
