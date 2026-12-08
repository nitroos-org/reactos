/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TCP/IP protocol driver
 * FILE:        transport/tcp/tcp.c
 * PURPOSE:     Transmission Control Protocol
 * PROGRAMMERS: Casper S. Hornstrup (chorns@users.sourceforge.net)
 *              Art Yerkes (arty@users.sf.net)
 * REVISIONS:
 *   CSH 01/08-2000  Created
 *   arty 12/21/2004 Added accept
 */

#include "precomp.h"

LONG TCP_IPIdentification = 0;
static BOOLEAN TCPInitialized = FALSE;
PORT_SET TCPPorts;

#include "lwip/pbuf.h"
#include "lwip/ip.h"
#include "lwip/init.h"
#include "lwip/arch.h"
#include "lwip/tcpip.h"

#include <lwip_glue/lwip_glue.h>

NPAGED_LOOKASIDE_LIST TdiBucketLookasideList;

static
IO_WORKITEM_ROUTINE
DisconnectWorker;

_Use_decl_annotations_
VOID
NTAPI
DisconnectWorker(
    _Unreferenced_parameter_ PDEVICE_OBJECT DeviceObject,
    _In_ PVOID Context
)
{
    PCONNECTION_ENDPOINT Connection = (PCONNECTION_ENDPOINT)Context;
    PLIST_ENTRY Entry;
    PTDI_BUCKET Bucket;

    /* We timed out waiting for pending sends so force it to shutdown */
    TCPTranslateError(LibTCPShutdown(Connection, 0, 1));

    LockObject(Connection);

    while (!IsListEmpty(&Connection->SendRequest))
    {
        Entry = RemoveHeadList(&Connection->SendRequest);

        Bucket = CONTAINING_RECORD(Entry, TDI_BUCKET, Entry);

        Bucket->Information = 0;
        Bucket->Status = STATUS_FILE_CLOSED;

        CompleteBucket(Connection, Bucket, FALSE);
    }

    while (!IsListEmpty(&Connection->ShutdownRequest))
    {
        Entry = RemoveHeadList( &Connection->ShutdownRequest );

        Bucket = CONTAINING_RECORD( Entry, TDI_BUCKET, Entry );

        Bucket->Status = STATUS_TIMEOUT;
        Bucket->Information = 0;

        CompleteBucket(Connection, Bucket, FALSE);
    }

    UnlockObject(Connection);

    DereferenceObject(Connection);
}

VOID
NTAPI
DisconnectTimeoutDpc(PKDPC Dpc,
                     PVOID DeferredContext,
                     PVOID SystemArgument1,
                     PVOID SystemArgument2)
{
    PCONNECTION_ENDPOINT Connection = (PCONNECTION_ENDPOINT)DeferredContext;

    IoQueueWorkItem(Connection->DisconnectWorkItem, DisconnectWorker, DelayedWorkQueue, Connection);
}

VOID ConnectionFree(PVOID Object)
{
    PCONNECTION_ENDPOINT Connection = (PCONNECTION_ENDPOINT)Object;
    KIRQL OldIrql;

    TI_DbgPrint(DEBUG_TCP, ("Freeing TCP Endpoint\n"));

    TcpipAcquireSpinLock(&ConnectionEndpointListLock, &OldIrql);
    RemoveEntryList(&Connection->ListEntry);
    TcpipReleaseSpinLock(&ConnectionEndpointListLock, OldIrql);

    ExDeleteResourceLite(&Connection->Resource);
    IoFreeWorkItem(Connection->DisconnectWorkItem);

    ExFreePoolWithTag( Connection, CONN_ENDPT_TAG );
}

PCONNECTION_ENDPOINT TCPAllocateConnectionEndpoint( PVOID ClientContext )
{
    PCONNECTION_ENDPOINT Connection = (PCONNECTION_ENDPOINT)
        ExAllocatePoolWithTag(NonPagedPool, sizeof(CONNECTION_ENDPOINT), CONN_ENDPT_TAG);

    if (!Connection)
        return Connection;

    TI_DbgPrint(DEBUG_CPOINT, ("Connection point file object allocated at (0x%X).\n", Connection));

    RtlZeroMemory(Connection, sizeof(CONNECTION_ENDPOINT));

    /* Initialize spin lock that protects the connection endpoint file object */
    ExInitializeResourceLite(&Connection->Resource);
    InitializeListHead(&Connection->ConnectRequest);
    InitializeListHead(&Connection->ListenRequest);
    InitializeListHead(&Connection->ReceiveRequest);
    InitializeListHead(&Connection->OobRequest);
    InitializeListHead(&Connection->SendRequest);
    InitializeListHead(&Connection->ShutdownRequest);
    InitializeListHead(&Connection->PacketQueue);
    InitializeListHead(&Connection->PendingAccepts);

    /* Initialize disconnect timer */
    KeInitializeTimer(&Connection->DisconnectTimer);
    KeInitializeDpc(&Connection->DisconnectDpc, DisconnectTimeoutDpc, Connection);
    Connection->DisconnectWorkItem = IoAllocateWorkItem(TCPDeviceObject);
    if (!Connection->DisconnectWorkItem)
    {
        ExDeleteResourceLite(&Connection->Resource);
        ExFreePoolWithTag( Connection, CONN_ENDPT_TAG );
        return NULL;
    }

    /* Save client context pointer */
    Connection->ClientContext = ClientContext;

    Connection->RefCount = 1;
    Connection->Free = ConnectionFree;

    /* Add connection endpoint to global list */
    ExInterlockedInsertTailList(&ConnectionEndpointListHead,
                                &Connection->ListEntry,
                                &ConnectionEndpointListLock);

    return Connection;
}

NTSTATUS TCPSocket( PCONNECTION_ENDPOINT Connection,
                    UINT Family, UINT Type, UINT Proto )
{
    NTSTATUS Status;

    LockObject(Connection);

    TI_DbgPrint(DEBUG_TCP,("[IP, TCPSocket] Called: Connection %x, Family %d, Type %d, "
                           "Proto %d, sizeof(CONNECTION_ENDPOINT) = %d\n",
                           Connection, Family, Type, Proto, sizeof(CONNECTION_ENDPOINT)));

    Connection->SocketContext = LibTCPSocket(Connection);
    if (Connection->SocketContext)
        Status = STATUS_SUCCESS;
    else
        Status = STATUS_INSUFFICIENT_RESOURCES;

    UnlockObject(Connection);

    TI_DbgPrint(DEBUG_TCP,("[IP, TCPSocket] Leaving. Status = 0x%x\n", Status));

    return Status;
}

NTSTATUS TCPClose( PCONNECTION_ENDPOINT Connection )
{
    LockObject(Connection);

    FlushAllQueues(Connection, STATUS_CANCELLED);

    UnlockObject(Connection);

    LibTCPClose(Connection, FALSE, TRUE);

    DereferenceObject(Connection);

    return STATUS_SUCCESS;
}

VOID TCPReceive(PIP_INTERFACE Interface, PIP_PACKET IPPacket)
/*
 * FUNCTION: Receives and queues TCP data
 * ARGUMENTS:
 *     IPPacket = Pointer to an IP packet that was received
 * NOTES:
 *     This is the low level interface for receiving TCP data
 */
{
    TI_DbgPrint(DEBUG_TCP,("Sending packet %d (%d) to lwIP\n",
                           IPPacket->TotalSize,
                           IPPacket->HeaderSize));

    LibIPInsertPacket(Interface->TCPContext, IPPacket->Header, IPPacket->TotalSize);
}

NTSTATUS TCPStartup(VOID)
/*
 * FUNCTION: Initializes the TCP subsystem
 * RETURNS:
 *     Status of operation
 */
{
    NTSTATUS Status;

    Status = PortsStartup(&TCPPorts, 1, 0xffff);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    ExInitializeNPagedLookasideList(&TdiBucketLookasideList,
                                    NULL,
                                    NULL,
                                    0,
                                    sizeof(TDI_BUCKET),
                                    TDI_BUCKET_TAG,
                                    0);

    /* Before any interface registers: they get IPv6 addresses only with it on */
    TCPReadIpv6Switch();
    if (TCPIpv6Enabled)
        TCP6ReadIdentifierSettings();
    /* the key of the connection numbers (after the identifier settings: it comes from their secret), and with it
       RFC 6056: the ephemeral ports of a start begin at a random port of the dynamic range, not at TCP_EPHEMERAL_FIRST
       in every start (NextPort is a host-order port, ports.c) */
    TCPConnectionKeyInit();
    TCPPorts.NextPort = TCP_EPHEMERAL_FIRST + TCPConnectionRandom() % (TCP_EPHEMERAL_LAST - TCP_EPHEMERAL_FIRST + 1);
    UDPRandomizeFirstPort();

    /* the lock of the persistent IPv6 configuration, which interfaces read when they start */
    TCP6PersistInit();

    /* Initialize our IP library */
    LibIPInitialize();

    /* the prefix policy table of IPv6 source address selection (the defaults when it cannot be read) */
    TCP6LoadPrefixPolicies();

    /* Register this protocol with IP layer */
    IPRegisterProtocol(IPPROTO_TCP, TCPReceive);

#if DBG
    TCPStartIpv6SelfTest();
#endif

    TCPInitialized = TRUE;

    return STATUS_SUCCESS;
}


NTSTATUS TCPShutdown(VOID)
/*
 * FUNCTION: Shuts down the TCP subsystem
 * RETURNS:
 *     Status of operation
 */
{
    if (!TCPInitialized)
        return STATUS_SUCCESS;

    LibIPShutdown();

    /* Deregister this protocol with IP layer */
    IPRegisterProtocol(IPPROTO_TCP, NULL);

    /* A completion still running returns its bucket to the lookaside list */
    ChewWaitIdle();
    ExDeleteNPagedLookasideList(&TdiBucketLookasideList);

    TCPInitialized = FALSE;

    PortsShutdown( &TCPPorts );

    return STATUS_SUCCESS;
}

NTSTATUS TCPTranslateError(const err_t err)
{
    NTSTATUS Status;

    switch (err)
    {
        case ERR_OK: Status = STATUS_SUCCESS; return Status; //0
        case ERR_MEM: Status = STATUS_INSUFFICIENT_RESOURCES; break; //-1
        case ERR_BUF: Status = STATUS_BUFFER_TOO_SMALL; break; //-2
        /* a connection attempt that got no answer (lwIP's SYN retransmissions ran out): WSAETIMEDOUT, as on
           Windows; STATUS_TIMEOUT is a success code */
        case ERR_TIMEOUT: Status = STATUS_IO_TIMEOUT; break; // -3
        case ERR_RTE: Status = STATUS_NETWORK_UNREACHABLE; break; //-4
        case ERR_INPROGRESS: Status = STATUS_PENDING; return Status; //-5
        case ERR_VAL: Status = STATUS_INVALID_PARAMETER; break; //-6
        case ERR_WOULDBLOCK: Status = STATUS_CANT_WAIT; break; //-7
        case ERR_USE: Status = STATUS_ADDRESS_ALREADY_EXISTS; break; //-8
        case ERR_ISCONN: Status = STATUS_UNSUCCESSFUL; break; //-9 (FIXME)
        case ERR_ABRT: Status = STATUS_LOCAL_DISCONNECT; break; //-10
        case ERR_RST: Status = STATUS_CONNECTION_RESET; break; //-11
        case ERR_CLSD: Status = STATUS_FILE_CLOSED; break; //-12
        case ERR_CONN: Status = STATUS_INVALID_CONNECTION; break; //-13
        case ERR_ARG: Status = STATUS_INVALID_PARAMETER; break; //-14
        case ERR_IF: Status = STATUS_UNEXPECTED_NETWORK_ERROR; break; //-15
        default:
            DbgPrint("Invalid error value: %d\n", err);
            ASSERT(FALSE);
            Status = STATUS_UNSUCCESSFUL;
            break;
    }

    TI_DbgPrint(DEBUG_TCP,("TCP operation failed: 0x%x (%d)\n", Status, err));

    return Status;
}

/* The rest of a connect, called with the connection locked (unlocked on return): binds the PCB to BindIp and the port
 * of the address file, then connects it to ConnectIp:RemotePort (network order). ConnectAddress4 is the IPv4 address
 * the connection leaves from (0 for IPv6) */
static
NTSTATUS
TCPBindAndConnect(
    PCONNECTION_ENDPOINT Connection,
    const ip_addr_t *BindIp,
    ULONG ConnectAddress4,
    const ip_addr_t *ConnectIp,
    USHORT RemotePort,
    PTCP_COMPLETION_ROUTINE Complete,
    PVOID Context)
{
    NTSTATUS Status;
    u16_t BoundPort;
    BOOLEAN Moved = FALSE;
    PTDI_BUCKET Bucket;

    if (AddrEphemeralPortMovable(Connection->AddressFile))
    {
        /* An IPv6 socket's port was chosen when it was opened, without the remote endpoint: if a TIME-WAIT of this
           remote endpoint holds it, the bind takes a port it does not (as the IPv4 connect's bind does) */
        Status = TCPTranslateError(LibTCPBindForConnect(Connection,
                                                        BindIp,
                                                        Connection->AddressFile->Port,
                                                        ConnectIp,
                                                        RemotePort,
                                                        &BoundPort,
                                                        &Moved));
    }
    else
    {
        Status = TCPTranslateError(LibTCPBind(Connection,
                                              BindIp,
                                              Connection->AddressFile->Port,
                                              &BoundPort));
    }

    if (!NT_SUCCESS(Status))
    {
        UnlockObject(Connection);
        return Status;
    }

    /* The address file keeps its unspecified address: after a failed or
       cancelled connect the socket is bound to it again, and a listen on it
       must not be limited to the interface this connect chose */
    Connection->ConnectAddress = ConnectAddress4;
    /* Check if we had an unspecified port */
    if (!Connection->AddressFile->Port)
    {
        /* LibTCPBind reserved an ephemeral port in the port bitmap */
        Connection->AddressFile->Port = BoundPort;
    }
    else if (Moved)
    {
        /* LibTCPBindForConnect reserved another port in the port bitmap: the address file takes it over */
        AddrMoveEphemeralPort(Connection->AddressFile, BoundPort);
    }

    Bucket = ExAllocateFromNPagedLookasideList(&TdiBucketLookasideList);
    if (!Bucket)
    {
        UnlockObject(Connection);
        return STATUS_NO_MEMORY;
    }

    Bucket->Request.RequestNotifyObject = (PVOID)Complete;
    Bucket->Request.RequestContext = Context;

    InsertTailList( &Connection->ConnectRequest, &Bucket->Entry );

    UnlockObject(Connection);

    Status = TCPTranslateError(LibTCPConnect(Connection,
                                                ConnectIp,
                                                RemotePort));
    if (!NT_SUCCESS(Status))
    {
        LockObject(Connection);
        RemoveEntryList(&Bucket->Entry);
        UnlockObject(Connection);
        ExFreeToNPagedLookasideList(&TdiBucketLookasideList, Bucket);
    }
    TI_DbgPrint(DEBUG_TCP,("[IP, TCPConnect] Leaving. Status = 0x%x\n", Status));

    return Status;
}

/* The IPv6 address of an address file (IP_ADDRESS_V6) with its zone, as lwIP takes it */
static
VOID
TCPAddrFileIp6(PADDRESS_FILE AddrFile, ip_addr_t *Ip)
{
    ip_addr_set_zero_ip6(Ip);
    RtlCopyMemory(ip_2_ip6(Ip)->addr, AddrFile->Address.Address.IPv6Address, 16);
    ip6_addr_set_zone(ip_2_ip6(Ip), AddrFile->Zone6);
}

/* A connect to an IPv6 address (a TA_IP6_ADDRESS from the client, AFD's copy of the caller's address): only an IPv6
 * socket makes one. ::ffff:a.b.c.d is an IPv4 connect, for a socket that takes IPv4 (IPV6_V6ONLY off); any other
 * address an IPv6 one, from a socket not bound to an IPv4 address. VERIFY ON ORACLE: the error of a mapped address
 * on a socket with IPV6_V6ONLY on, and of a link-local address whose scope id names no interface (both refused here
 * as an address that is not available) */
static
NTSTATUS
TCPConnect6(
    PCONNECTION_ENDPOINT Connection,
    PTDI_CONNECTION_INFORMATION ConnInfo,
    PTCP_COMPLETION_ROUTINE Complete,
    PVOID Context)
{
    PTA_IP6_ADDRESS Ta = (PTA_IP6_ADDRESS)ConnInfo->RemoteAddress;
    PADDRESS_FILE AddrFile;
    UCHAR Bytes[16], Zone = IP6_NO_ZONE;
    USHORT RemotePort;
    ULONG Scope, Remote4, Local4 = 0, i;
    ip_addr_t BindIp, ConnectIp;
    IP_ADDRESS RemoteAddress;
    PNEIGHBOR_CACHE_ENTRY NCE;
    BOOLEAN Mapped;

    /* The whole address, within what the client says it gave */
    if (ConnInfo->RemoteAddressLength < sizeof(TA_IP6_ADDRESS) || Ta->TAAddressCount < 1 ||
        Ta->Address[0].AddressLength < TDI_ADDRESS_LENGTH_IP6)
        return STATUS_INVALID_ADDRESS;

    RtlCopyMemory(&RemotePort, &Ta->Address[0].Address[0].sin6_port, sizeof(RemotePort));
    RtlCopyMemory(Bytes, Ta->Address[0].Address[0].sin6_addr, sizeof(Bytes));
    RtlCopyMemory(&Scope, &Ta->Address[0].Address[0].sin6_scope_id, sizeof(Scope));

    for (i = 0; i < 10 && Bytes[i] == 0; i++)
        ;
    Mapped = (i == 10 && Bytes[10] == 0xFF && Bytes[11] == 0xFF);

    LockObject(Connection);

    AddrFile = Connection->AddressFile;
    if (!AddrFile)
    {
        UnlockObject(Connection);
        return STATUS_INVALID_PARAMETER;
    }

    /* An IPv4 socket has no IPv6 connect (the answer it always got) */
    if (AddrFile->Family != TDI_ADDRESS_TYPE_IP6)
    {
        UnlockObject(Connection);
        return STATUS_INVALID_ADDRESS;
    }

    if (Mapped)
    {
        if (!AddrFileTakesType(AddrFile, IP_ADDRESS_V4))
        {
            UnlockObject(Connection);
            return STATUS_INVALID_ADDRESS;
        }

        RtlCopyMemory(&Remote4, &Bytes[12], sizeof(Remote4));
        if (AddrFile->Address.Type == IP_ADDRESS_V4 && !AddrIsUnspecified(&AddrFile->Address))
        {
            Local4 = AddrFile->Address.Address.IPv4Address;
        }
        else
        {
            /* As for an IPv4 socket on the wildcard address: the interface the peer is reached through */
            AddrInitIPv4(&RemoteAddress, Remote4);
            if (!(NCE = RouteGetRouteToDestination(&RemoteAddress)))
            {
                UnlockObject(Connection);
                return STATUS_NETWORK_UNREACHABLE;
            }
            Local4 = IFSelectSourceAddress(NCE->Interface, Remote4);
            NBDereferenceNeighbor(NCE);
        }

        ip_addr_set_ip4_u32_val(BindIp, Local4);
        ip_addr_set_ip4_u32_val(ConnectIp, Remote4);
    }
    else
    {
        if (AddrFile->Address.Type != IP_ADDRESS_V6)
        {
            UnlockObject(Connection);
            return STATUS_INVALID_ADDRESS;
        }

        ip_addr_set_zero_ip6(&ConnectIp);
        RtlCopyMemory(ip_2_ip6(&ConnectIp)->addr, Bytes, sizeof(Bytes));
        if (ip6_addr_isany(ip_2_ip6(&ConnectIp)) || ip6_addr_ismulticast(ip_2_ip6(&ConnectIp)))
        {
            UnlockObject(Connection);
            return STATUS_INVALID_ADDRESS;
        }

        /* A link-local peer is on the interface the scope id names; without one, the interface of the socket's
           bound address, else the one the route table prefers (Windows: the lowest metric; no adapter: no route) */
        if (ip6_addr_islinklocal(ip_2_ip6(&ConnectIp)))
        {
            if (Scope != 0)
            {
                Zone = TCPZoneOfInterface6(Scope);
                if (Zone == IP6_NO_ZONE)
                {
                    UnlockObject(Connection);
                    return STATUS_INVALID_ADDRESS;
                }
            }
            else if (AddrFile->Zone6 != IP6_NO_ZONE)
            {
                Zone = AddrFile->Zone6;
            }
            else
            {
                Zone = TCP6DefaultLinkLocalZone();
                if (Zone == IP6_NO_ZONE)
                {
                    UnlockObject(Connection);
                    return STATUS_NETWORK_UNREACHABLE;
                }
            }
            ip6_addr_set_zone(ip_2_ip6(&ConnectIp), Zone);
        }

        TCPAddrFileIp6(AddrFile, &BindIp);
    }

    return TCPBindAndConnect(Connection, &BindIp, Local4, &ConnectIp, RemotePort, Complete, Context);
}

NTSTATUS TCPConnect
( PCONNECTION_ENDPOINT Connection,
  PTDI_CONNECTION_INFORMATION ConnInfo,
  PTDI_CONNECTION_INFORMATION ReturnInfo,
  PTCP_COMPLETION_ROUTINE Complete,
  PVOID Context )
{
    NTSTATUS Status;
    ip4_addr_t bindaddr;
    ip_addr_t BindIp, ConnectIp;
    IP_ADDRESS RemoteAddress;
    USHORT RemotePort;
    PNEIGHBOR_CACHE_ENTRY NCE;

    TI_DbgPrint(DEBUG_TCP,("[IP, TCPConnect] Called\n"));

    /* An IPv6 address: only an IPv6 socket connects to one */
    if (((PTRANSPORT_ADDRESS)ConnInfo->RemoteAddress)->Address[0].AddressType == TDI_ADDRESS_TYPE_IP6)
        return TCPConnect6(Connection, ConnInfo, Complete, Context);

    Status = AddrBuildAddress
        ((PTRANSPORT_ADDRESS)ConnInfo->RemoteAddress,
         &RemoteAddress,
         &RemotePort);

    if (!NT_SUCCESS(Status))
    {
        TI_DbgPrint(DEBUG_TCP, ("Could not AddrBuildAddress in TCPConnect\n"));
        return Status;
    }

    /* Freed in TCPSocketState */
    TI_DbgPrint(DEBUG_TCP,
                ("Connecting to address %x:%x\n",
                 RemoteAddress.Address.IPv4Address,
                 RemotePort));

    LockObject(Connection);

    if (!Connection->AddressFile)
    {
        UnlockObject(Connection);
        return STATUS_INVALID_PARAMETER;
    }

    /* An IPv6 socket connects to IPv4 only through ::ffff:a.b.c.d (TCPConnect6) */
    if (Connection->AddressFile->Family == TDI_ADDRESS_TYPE_IP6)
    {
        UnlockObject(Connection);
        return STATUS_INVALID_ADDRESS;
    }

    if (AddrIsUnspecified(&Connection->AddressFile->Address))
    {
        if (!(NCE = RouteGetRouteToDestination(&RemoteAddress)))
        {
            UnlockObject(Connection);
            return STATUS_NETWORK_UNREACHABLE;
        }

        bindaddr.addr = IFSelectSourceAddress(NCE->Interface, RemoteAddress.Address.IPv4Address);
        NBDereferenceNeighbor(NCE);
    }
    else
    {
        bindaddr.addr = Connection->AddressFile->Address.Address.IPv4Address;
    }

    ip_addr_copy_from_ip4(BindIp, bindaddr);
    ip_addr_set_ip4_u32_val(ConnectIp, RemoteAddress.Address.IPv4Address);

    return TCPBindAndConnect(Connection, &BindIp, bindaddr.addr, &ConnectIp, RemotePort, Complete, Context);
}

NTSTATUS TCPDisconnect
( PCONNECTION_ENDPOINT Connection,
  UINT Flags,
  PLARGE_INTEGER Timeout,
  PTDI_CONNECTION_INFORMATION ConnInfo,
  PTDI_CONNECTION_INFORMATION ReturnInfo,
  PTCP_COMPLETION_ROUTINE Complete,
  PVOID Context )
{
    NTSTATUS Status = STATUS_INVALID_PARAMETER;
    PTDI_BUCKET Bucket;
    LARGE_INTEGER ActualTimeout;

    TI_DbgPrint(DEBUG_TCP,("[IP, TCPDisconnect] Called\n"));

    LockObject(Connection);

    if (Connection->SocketContext)
    {
        if (Flags & TDI_DISCONNECT_RELEASE)
        {
            if (IsListEmpty(&Connection->SendRequest))
            {
                ReferenceObject(Connection);
                UnlockObject(Connection);
                Status = TCPTranslateError(LibTCPShutdown(Connection, 0, 1));
                LockObject(Connection);
                DereferenceObject(Connection);
            }
            else if (Timeout && Timeout->QuadPart == 0)
            {
                FlushSendQueue(Connection, STATUS_FILE_CLOSED);
                ReferenceObject(Connection);
                UnlockObject(Connection);
                LibTCPShutdown(Connection, 0, 1);
                LockObject(Connection);
                DereferenceObject(Connection);
                Status = STATUS_TIMEOUT;
            }
            else
            {
                /* Use the timeout specified or 1 second if none was specified */
                if (Timeout)
                {
                    ActualTimeout = *Timeout;
                }
                else
                {
                    ActualTimeout.QuadPart = -1000000;
                }

                /* We couldn't complete the request now because we need to wait for outstanding I/O */
                Bucket = ExAllocateFromNPagedLookasideList(&TdiBucketLookasideList);
                if (!Bucket)
                {
                    UnlockObject(Connection);
                    return STATUS_NO_MEMORY;
                }

                Bucket->Request.RequestNotifyObject = (PVOID)Complete;
                Bucket->Request.RequestContext = Context;

                InsertTailList(&Connection->ShutdownRequest, &Bucket->Entry);

                ReferenceObject(Connection);
                if (KeSetTimer(&Connection->DisconnectTimer, ActualTimeout, &Connection->DisconnectDpc))
                {
                    /* Timer was already in the queue. */
                    DereferenceObject(Connection);
                }

                Status = STATUS_PENDING;
            }
        }

        if ((Flags & TDI_DISCONNECT_ABORT) || !Flags)
        {
            FlushReceiveQueue(Connection, STATUS_FILE_CLOSED);
            FlushSendQueue(Connection, STATUS_FILE_CLOSED);
            FlushShutdownQueue(Connection, STATUS_FILE_CLOSED);
            ReferenceObject(Connection);
            UnlockObject(Connection);
            /* An abortive disconnect resets the connection */
            if (Flags & TDI_DISCONNECT_ABORT)
                Status = TCPTranslateError(LibTCPAbort(Connection));
            else
                Status = TCPTranslateError(LibTCPShutdown(Connection, 1, 1));
            DereferenceObject(Connection);
        }
        else
        {
            UnlockObject(Connection);
        }
    }
    else
    {
        UnlockObject(Connection);
        /* We already got closed by the other side so just return success */
        Status = STATUS_SUCCESS;
    }

    TI_DbgPrint(DEBUG_TCP,("[IP, TCPDisconnect] Leaving. Status = 0x%x\n", Status));

    return Status;
}

NTSTATUS TCPReceiveData
( PCONNECTION_ENDPOINT Connection,
  PNDIS_BUFFER Buffer,
  ULONG ReceiveLength,
  PULONG BytesReceived,
  ULONG ReceiveFlags,
  PTCP_COMPLETION_ROUTINE Complete,
  PVOID Context )
{
    PTDI_BUCKET Bucket;
    PUCHAR DataBuffer;
    UINT DataLen, Received;
    NTSTATUS Status;

    TI_DbgPrint(DEBUG_TCP,("[IP, TCPReceiveData] Called for %d bytes (on socket %x)\n",
                           ReceiveLength, Connection->SocketContext));

    NdisQueryBuffer(Buffer, &DataBuffer, &DataLen);

    /* Allocated up front, so that the queue check and the insertion happen under one lock */
    Bucket = ExAllocateFromNPagedLookasideList(&TdiBucketLookasideList);
    if (!Bucket)
    {
        TI_DbgPrint(DEBUG_TCP,("[IP, TCPReceiveData] Failed to allocate bucket\n"));

        return STATUS_NO_MEMORY;
    }

    if (ReceiveFlags & TDI_RECEIVE_EXPEDITED)
    {
        /* The urgent bytes of the peer, as many as the buffer holds (one byte, or records with their position in
           the stream: nitrotdi.h). They never come from the queue of the stream (lwIP took them out of it), and a
           second request waits behind the first */
        if (DataLen == 0 || !IsListEmpty(&Connection->OobRequest))
        {
            ExFreeToNPagedLookasideList(&TdiBucketLookasideList, Bucket);
            return STATUS_INVALID_PARAMETER;
        }

        Bucket->Request.RequestNotifyObject = Complete;
        Bucket->Request.RequestContext = Context;

        {
            ULONG UrgentReceived;

            Status = LibTCPReceiveUrgent(Connection, DataBuffer, DataLen, &UrgentReceived, Bucket);
            if (Status != STATUS_PENDING)
                ExFreeToNPagedLookasideList(&TdiBucketLookasideList, Bucket);

            (*BytesReceived) = UrgentReceived;
        }
        return Status;
    }

    /* Data arriving between an empty check and the insertion would find no
       request to complete, and the read would wait for the next segment */
    LockObject(Connection);

    /* While urgent bytes are on their way to the owner (TCPUrgEventHandler) the read waits behind them: what it would
       take now (data after the urgent byte, the end of the stream) must not reach the owner first */
    if (Connection->UrgentCompletion)
        Status = STATUS_PENDING;
    else
        Status = LibTCPGetDataFromConnectionQueue(Connection, DataBuffer, DataLen, &Received);

    if (Status == STATUS_PENDING)
    {
        Bucket->Request.RequestNotifyObject = Complete;
        Bucket->Request.RequestContext = Context;

        InsertTailList( &Connection->ReceiveRequest, &Bucket->Entry );
        UnlockObject(Connection);
        TI_DbgPrint(DEBUG_TCP,("[IP, TCPReceiveData] Queued read irp\n"));

        TI_DbgPrint(DEBUG_TCP,("[IP, TCPReceiveData] Leaving. Status = STATUS_PENDING\n"));

        (*BytesReceived) = 0;
    }
    else
    {
        UnlockObject(Connection);
        ExFreeToNPagedLookasideList(&TdiBucketLookasideList, Bucket);

        (*BytesReceived) = Received;

        /* What was read makes room in the receive window */
        LibTCPReturnReceiveCredit(Connection);
    }

    return Status;
}

NTSTATUS TCPSendData
( PCONNECTION_ENDPOINT Connection,
  PCHAR BufferData,
  ULONG SendLength,
  PULONG BytesSent,
  ULONG Flags,
  PTCP_COMPLETION_ROUTINE Complete,
  PVOID Context )
{
    NTSTATUS Status;
    PTDI_BUCKET Bucket;
    ULONG LoopTicket = 0;

    ReferenceObject(Connection);

    TI_DbgPrint(DEBUG_TCP,("[IP, TCPSendData] Called for %d bytes (on socket %x)\n",
                           SendLength, Connection->SocketContext));

    TI_DbgPrint(DEBUG_TCP,("[IP, TCPSendData] Connection = %x\n", Connection));
    TI_DbgPrint(DEBUG_TCP,("[IP, TCPSendData] Connection->SocketContext = %x\n",
                           Connection->SocketContext));

    /* Allocated up front: a request that has to wait is queued under the lwIP core lock,
       so the sent event that makes room cannot come between the attempt and the queuing.
       Freed in TCPSocketState */
    Bucket = ExAllocateFromNPagedLookasideList(&TdiBucketLookasideList);
    if (Bucket)
    {
        Bucket->Request.RequestNotifyObject = Complete;
        Bucket->Request.RequestContext = Context;
        /* The last byte of the request is urgent data: written whole, it is marked as such (the send that
           waits for room keeps the flag in its bucket) */
        Bucket->Urgent = (Flags & TDI_SEND_EXPEDITED) != 0;
    }

    Status = TCPTranslateError(LibTCPSend(Connection,
                                          BufferData,
                                          SendLength,
                                          BytesSent,
                                          FALSE,
                                          Bucket,
                                          (Flags & TCP_SEND_DELIVERED) ? &LoopTicket : NULL,
                                          (Flags & TDI_SEND_EXPEDITED) != 0));

    TI_DbgPrint(DEBUG_TCP,("[IP, TCPSendData] Send: %x, %d\n", Status, SendLength));

    /* Keep this request around ... there was no data yet */
    if (Status == STATUS_PENDING)
    {
        if (!Bucket)
        {
            DereferenceObject(Connection);
            TI_DbgPrint(DEBUG_TCP,("[IP, TCPSendData] Failed to allocate bucket\n"));
            return STATUS_NO_MEMORY;
        }

        TI_DbgPrint(DEBUG_TCP,("[IP, TCPSendData] Queued write irp\n"));
    }
    else if (Bucket)
    {
        if (Status == STATUS_SUCCESS && LoopTicket != 0)
        {
            /* The segments went to a peer on this machine. The send completes when the loopback worker has handed
               them to the peer's connection, so that the peer finds the data when the sender goes on (as on
               Windows); the request stays pending until then, and nothing waits for it here */
            ReferenceObject(Connection);
            Bucket->AssociatedEndpoint = Connection;
            Bucket->Status = STATUS_SUCCESS;
            Bucket->Information = *BytesSent;
            if (LoopDeferCompletion(Bucket, LoopTicket))
            {
                DereferenceObject(Connection);
                return STATUS_PENDING;
            }
            DereferenceObject(Connection);
        }

        ExFreeToNPagedLookasideList(&TdiBucketLookasideList, Bucket);
    }


    TI_DbgPrint(DEBUG_TCP, ("[IP, TCPSendData] Leaving. Status = %x\n", Status));
    DereferenceObject(Connection);

    return Status;
}

UINT TCPAllocatePort(const UINT HintPort)
{
    if (HintPort)
    {
        if (AllocatePort(&TCPPorts, HintPort))
            return HintPort;
        else
        {
            TI_DbgPrint(MID_TRACE,("We got a hint port but couldn't allocate it\n"));
            return (UINT)-1;
        }
    }
    else
        return LibTCPAllocateEphemeralPort(NULL, 0);
}

/* An ephemeral port for a connect to RemoteAddress:RemotePort (network order): only a TIME-WAIT of that remote endpoint
   keeps a port from it. (UINT)-1: every port is taken (WSAENOBUFS); TCP_PORT_TIME_WAIT: free ports exist, but each has
   a TIME-WAIT of this remote endpoint (WSAEADDRINUSE, as Windows) */
UINT TCPAllocatePortForRemote(ULONG RemoteAddress, USHORT RemotePort)
{
    ip4_addr_t Remote;

    Remote.addr = RemoteAddress;
    return LibTCPAllocateEphemeralPort(&Remote, lwip_ntohs(RemotePort));
}

/* A free port of the dynamic range that InUse does not report as taken */
UINT TCPAllocateEphemeralPort(PPORT_IN_USE_ROUTINE InUse)
{
    return AllocatePortFromRangeUnless(&TCPPorts, TCP_EPHEMERAL_FIRST, TCP_EPHEMERAL_LAST, InUse);
}

BOOLEAN TCPReservePort(const UINT Port)
{
    return ReservePort(&TCPPorts, Port);
}

VOID TCPFreePort(const UINT Port)
{
    DeallocatePort(&TCPPorts, Port);
}

/* The transport address of an lwIP address and port (network order) in Address, Length bytes of room: a
 * TA_IP_ADDRESS for IPv4, a TA_IP6_ADDRESS for IPv6 (the scope id of a link-local address is the index of its
 * interface) and for a dual stack PCB that has no address yet (::). CoreLocked: called with the core lock held */
NTSTATUS
TCPBuildTransportAddress(
    const ip_addr_t *Ip,
    USHORT Port,
    PTRANSPORT_ADDRESS Address,
    ULONG Length,
    BOOLEAN CoreLocked)
{
    if (IP_IS_V4(Ip))
    {
        PTA_IP_ADDRESS AddressIP = (PTA_IP_ADDRESS)Address;

        if (Length < sizeof(TA_IP_ADDRESS))
            return STATUS_BUFFER_TOO_SMALL;

        AddressIP->TAAddressCount = 1;
        AddressIP->Address[0].AddressLength = TDI_ADDRESS_LENGTH_IP;
        AddressIP->Address[0].AddressType = TDI_ADDRESS_TYPE_IP;
        AddressIP->Address[0].Address[0].sin_port = Port;
        AddressIP->Address[0].Address[0].in_addr = ip4_addr_get_u32(ip_2_ip4(Ip));
        RtlZeroMemory(&AddressIP->Address[0].Address[0].sin_zero,
                      sizeof(AddressIP->Address[0].Address[0].sin_zero));
    }
    else
    {
        PTA_IP6_ADDRESS Address6 = (PTA_IP6_ADDRESS)Address;
        ULONG Scope = 0, Flow = 0;

        if (Length < sizeof(TA_IP6_ADDRESS))
            return STATUS_BUFFER_TOO_SMALL;

        Address6->TAAddressCount = 1;
        Address6->Address[0].AddressLength = TDI_ADDRESS_LENGTH_IP6;
        Address6->Address[0].AddressType = TDI_ADDRESS_TYPE_IP6;
        RtlCopyMemory(&Address6->Address[0].Address[0].sin6_port, &Port, sizeof(Port));
        RtlCopyMemory(&Address6->Address[0].Address[0].sin6_flowinfo, &Flow, sizeof(Flow));
        if (IP_IS_V6(Ip))
        {
            RtlCopyMemory(Address6->Address[0].Address[0].sin6_addr, ip_2_ip6(Ip)->addr, 16);
            if (ip6_addr_islinklocal(ip_2_ip6(Ip)) && ip6_addr_has_zone(ip_2_ip6(Ip)))
                Scope = TCPInterfaceOfZone6(ip6_addr_zone(ip_2_ip6(Ip)), CoreLocked);
        }
        else
        {
            /* IPADDR_TYPE_ANY: a dual stack PCB on the unspecified address */
            RtlZeroMemory(Address6->Address[0].Address[0].sin6_addr, 16);
        }
        RtlCopyMemory(&Address6->Address[0].Address[0].sin6_scope_id, &Scope, sizeof(Scope));
    }

    return STATUS_SUCCESS;
}

/* The address of an address file as a transport address (TDI_QUERY_ADDRESS_INFO): a TA_IP_ADDRESS for an IPv4
 * address (that of a dual stack socket bound to ::ffff:a.b.c.d too), a TA_IP6_ADDRESS otherwise. Length is the
 * room at Address. PASSIVE_LEVEL */
NTSTATUS
TCPAddrFileTransportAddress(
    PADDRESS_FILE AddrFile,
    PTRANSPORT_ADDRESS Address,
    ULONG Length)
{
    ip_addr_t Ip;

    if (AddrFile->Address.Type == IP_ADDRESS_V6)
        TCPAddrFileIp6(AddrFile, &Ip);
    else
        ip_addr_set_ip4_u32_val(Ip, AddrFile->Address.Address.IPv4Address);

    return TCPBuildTransportAddress(&Ip, AddrFile->Port, Address, Length, FALSE);
}

/* The local address of a connection of an IPv6 socket (TDI_QUERY_ADDRESS_INFO), called with the connection NOT
 * locked: once it is connected (or accepted) the address it has, which the stack chose for a socket bound to the
 * unspecified address (an IPv4 one for an IPv4 peer of a dual stack socket); before that the address of its
 * address file. AFD and the Winsock provider need no route lookup of their own for it. The two locks are never
 * held together, as in TCPGetConnectionEnds: the PCB is read under the core lock (lwIP frees a PCB it aborts before
 * its error callback clears SocketContext), the address file under the connection lock, and the transport address
 * is built with neither (it takes the core lock for a link-local address). lwIP's callbacks take the connection lock
 * under the core lock: a getsockname that took the core lock with the connection locked, racing the peer's first
 * data, held one each and waited for the other. PASSIVE_LEVEL */
NTSTATUS
TCPGetLocalAddress6(
    PCONNECTION_ENDPOINT Connection,
    PTRANSPORT_ADDRESS Address,
    ULONG Length)
{
    PADDRESS_FILE AddrFile;
    PTCP_PCB pcb;
    ip_addr_t Ip;
    USHORT Port = 0;
    BOOLEAN Found = FALSE;

    LOCK_TCPIP_CORE();
    pcb = Connection->SocketContext;
    if (pcb && pcb->state != CLOSED && pcb->state != LISTEN)
    {
        ip_addr_copy(Ip, pcb->local_ip);
        Port = lwip_htons(pcb->local_port);
        Found = TRUE;
    }
    UNLOCK_TCPIP_CORE();

    if (!Found)
    {
        LockObject(Connection);

        /* A concurrent close can disassociate the connection from its address */
        AddrFile = Connection->AddressFile;
        if (AddrFile == NULL)
        {
            UnlockObject(Connection);
            return STATUS_INVALID_CONNECTION;
        }

        if (AddrFile->Address.Type == IP_ADDRESS_V6)
            TCPAddrFileIp6(AddrFile, &Ip);
        else
            ip_addr_set_ip4_u32_val(Ip, AddrFile->Address.Address.IPv4Address);
        Port = AddrFile->Port;

        UnlockObject(Connection);
    }

    return TCPBuildTransportAddress(&Ip, Port, Address, Length, FALSE);
}

BOOLEAN TCPRemoveIRP( PCONNECTION_ENDPOINT Endpoint, PIRP Irp )
{
    PLIST_ENTRY Entry;
    PLIST_ENTRY ListHead[6];
    PTDI_BUCKET Bucket;
    UINT i = 0;
    BOOLEAN Found = FALSE;

    ListHead[0] = &Endpoint->SendRequest;
    ListHead[1] = &Endpoint->ReceiveRequest;
    ListHead[2] = &Endpoint->ConnectRequest;
    ListHead[3] = &Endpoint->ListenRequest;
    ListHead[4] = &Endpoint->ShutdownRequest;
    ListHead[5] = &Endpoint->OobRequest;

    LockObject(Endpoint);

    for( i = 0; i < 6; i++ )
    {
        for( Entry = ListHead[i]->Flink;
             Entry != ListHead[i];
             Entry = Entry->Flink )
        {
            Bucket = CONTAINING_RECORD( Entry, TDI_BUCKET, Entry );
            if( Bucket->Request.RequestContext == Irp )
            {
                RemoveEntryList( &Bucket->Entry );
                ExFreeToNPagedLookasideList(&TdiBucketLookasideList, Bucket);
                Found = TRUE;
                /* The connect was abandoned: the socket reports the address file's address again */
                if (ListHead[i] == &Endpoint->ConnectRequest && IsListEmpty(&Endpoint->ConnectRequest))
                    Endpoint->ConnectAddress = 0;
                break;
            }
        }
    }

    UnlockObject(Endpoint);

    return Found;
}

NTSTATUS
TCPSetNoDelay(
    PCONNECTION_ENDPOINT Connection,
    BOOLEAN Set)
{
    PTCP_PCB Pcb;

    if (!Connection)
        return STATUS_UNSUCCESSFUL;

    /* The PCB is used under the core lock, with no connection lock held (see TCPGetConnectionEnds) */
    LOCK_TCPIP_CORE();
    Pcb = Connection->SocketContext;
    if (Pcb == NULL)
    {
        UNLOCK_TCPIP_CORE();
        return STATUS_UNSUCCESSFUL;
    }

    LibTCPSetNoDelay(Pcb, Set);
    UNLOCK_TCPIP_CORE();
    return STATUS_SUCCESS;
}

VOID
TCPApplyAddressFileOptions(
    PADDRESS_FILE AddressFile,
    PCONNECTION_ENDPOINT Connection)
{
    PTCP_PCB Pcb;

    if (!AddressFile || !Connection || !AddressFile->TcpOptSet)
        return;

    /* The PCB is used under the core lock, with no connection lock held (see TCPSetNoDelay) */
    LOCK_TCPIP_CORE();
    Pcb = Connection->SocketContext;
    if (Pcb != NULL)
    {
        LibTCPApplyOptions(Pcb,
                           AddressFile->TcpOptSet,
                           AddressFile->TcpNoDelay,
                           AddressFile->TcpKeepAlive,
                           AddressFile->TcpKeepAliveTime,
                           AddressFile->TcpKeepAliveInterval);
    }
    UNLOCK_TCPIP_CORE();
}

NTSTATUS
TCPSetReceiveWindow(
    PCONNECTION_ENDPOINT Connection,
    ULONG Size)
{
    if (!Connection)
        return STATUS_UNSUCCESSFUL;

    return LibTCPSetReceiveWindow(Connection, Size);
}

VOID
TCPSetOobInline(
    PCONNECTION_ENDPOINT Connection,
    BOOLEAN Inline)
{
    if (Connection)
        LibTCPSetOobInline(Connection, Inline);
}

NTSTATUS
TCPSetKeepAlive(
    PCONNECTION_ENDPOINT Connection,
    BOOLEAN Value)
{
    PTCP_PCB Pcb;

    if (!Connection)
        return STATUS_UNSUCCESSFUL;

    LOCK_TCPIP_CORE();
    Pcb = Connection->SocketContext;
    if (Pcb == NULL)
    {
        UNLOCK_TCPIP_CORE();
        return STATUS_UNSUCCESSFUL;
    }

    LibTCPSetKeepAlive(Pcb, Value);
    UNLOCK_TCPIP_CORE();
    return STATUS_SUCCESS;
}

NTSTATUS
TCPSetKeepAliveValues(
    PCONNECTION_ENDPOINT Connection,
    DWORD KeepAliveTime,
    DWORD KeepAliveInterval)
{
    PTCP_PCB Pcb;

    if (!Connection)
        return STATUS_UNSUCCESSFUL;

    LOCK_TCPIP_CORE();
    Pcb = Connection->SocketContext;
    if (Pcb == NULL)
    {
        UNLOCK_TCPIP_CORE();
        return STATUS_UNSUCCESSFUL;
    }

    LibTcpSetKeepAliveValues(Pcb, KeepAliveTime, KeepAliveInterval);
    UNLOCK_TCPIP_CORE();
    return STATUS_SUCCESS;
}

NTSTATUS
TCPGetConnectionEnds(
    PCONNECTION_ENDPOINT Connection,
    PTRANSPORT_ADDRESS Local,
    PTRANSPORT_ADDRESS Remote,
    ULONG Length,
    PULONG State)
{
    ip_addr_t LocalIp, RemoteIp;
    u16_t LocalPort = 0, RemotePort = 0;
    NTSTATUS Status;
    PTCP_PCB Pcb;

    /* The PCB is read under the core lock, not the connection lock: lwIP frees a PCB it aborts (tcp_abandon, the
       slow timer) before its error callback clears SocketContext, and only the core lock is held across both. A
       reader holding the connection lock alone could find SocketContext still set and read a freed PCB. The core
       lock is never taken here with the connection lock held (the lwIP thread takes the connection lock under the
       core lock) */
    LOCK_TCPIP_CORE();
    Pcb = Connection->SocketContext;
    if (Pcb == NULL)
    {
        UNLOCK_TCPIP_CORE();
        return STATUS_UNSUCCESSFUL;
    }

    Status = TCPTranslateError(LibTCPGetHostName(Pcb, &LocalIp, &LocalPort));
    if (NT_SUCCESS(Status))
        Status = TCPTranslateError(LibTCPGetPeerName(Pcb, &RemoteIp, &RemotePort));
    if (NT_SUCCESS(Status))
        LibTCPGetSocketStatus(Pcb, State);
    UNLOCK_TCPIP_CORE();

    if (!NT_SUCCESS(Status))
        return Status;

    Status = TCPBuildTransportAddress(&LocalIp, LocalPort, Local, Length, FALSE);
    if (NT_SUCCESS(Status))
        Status = TCPBuildTransportAddress(&RemoteIp, RemotePort, Remote, Length, FALSE);
    return Status;
}

ULONG
TCPEnumTimeWait(
    PTCP_TIMEWAIT_ROW Rows,
    ULONG MaxRows)
{
    C_ASSERT(sizeof(LIBTCP_TIMEWAIT_ROW) == sizeof(TCP_TIMEWAIT_ROW));

    return LibTCPEnumTimeWait((PLIBTCP_TIMEWAIT_ROW)Rows, MaxRows);
}

/* EOF */
