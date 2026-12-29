/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TCP/IP protocol driver
 * FILE:        include/lan.h
 * PURPOSE:     LAN adapter definitions
 */

#pragma once

#include <chew.h>

/* Media we support */
#define MEDIA_ETH 0

#define MAX_MEDIA 1

#define IEEE_802_ADDR_LENGTH 6

/* Ethernet header layout */
typedef struct ETH_HEADER {
    UCHAR DstAddr[IEEE_802_ADDR_LENGTH]; /* Destination MAC address */
    UCHAR SrcAddr[IEEE_802_ADDR_LENGTH]; /* Source MAC address */
    USHORT EType;                        /* Ethernet protocol type */
} ETH_HEADER, *PETH_HEADER;

#define MAX_MEDIA_ETH sizeof(ETH_HEADER)

/* Broadcast masks */
#define BCAST_ETH_MASK 0x01

/* Broadcast values to check against */
#define BCAST_ETH_CHECK 0x01

/* Offset of broadcast address */
#define BCAST_ETH_OFFSET 0x00

/* Max packets queued for a single adapter */
#define IP_MAX_RECV_BACKLOG 0x20

/* TCP segments that may wait in an adapter's receive queue (lan.c says why so many, and what else bounds the queue).
   The NDIS packet descriptors of main.c are sized after it: one per segment, plus what the send path and the
   frames other than TCP use */
#define LAN_RECEIVE_QUEUE_LIMIT 8192

/* Per adapter information */
typedef struct LAN_ADAPTER {
    LIST_ENTRY ListEntry;                   /* Entry on list */
    KSPIN_LOCK Lock;                        /* Lock for this structure */
    UCHAR State, OldState;                  /* State of the adapter */
    BOOLEAN CompletingReset;                /* Reset is finishing */
    BOOLEAN IpConfigured;                   /* The IPv4 configuration was read: it stays over a media disconnect */
    KSPIN_LOCK ReconfigureLock;             /* Protects the next five; never held across NDIS calls */
    BOOLEAN Unbinding;                      /* LANUnregisterAdapter runs: no reconfiguration starts */
    BOOLEAN ReconfigureQueued;              /* Reconfiguration worker queued or running */
    BOOLEAN QueuedResetEnd;                 /* The queued request completes a reset */
    UCHAR QueuedState;                      /* Last state requested from that worker */
    ULONG ReconfigureRequests;              /* Requests made, to see new ones while it runs */
    KEVENT Event;                           /* Opening event */
    PVOID Context;                          /* Upper layer context information */
    NDIS_HANDLE NdisHandle;                 /* NDIS binding handle */
    EX_RUNDOWN_REF NdisHandleUsers;         /* Calls into NDIS with the handle outside Lock; the binding is closed after them */
    NDIS_STATUS NdisStatus;                 /* NDIS status of last request */
    NDIS_MEDIUM Media;                      /* Media type */
    ULONG FwIfType;                         /* NITROFW_IFTYPE_* of this adapter (fwiftype.h), set once at registration */
    UCHAR HWAddress[IEEE_802_ADDR_LENGTH];  /* Local HW address */
    UINT HWAddressLength;                   /* Length of HW address */
    UCHAR BCastMask;                        /* Mask for checking broadcast */
    UCHAR BCastCheck;                       /* Value to check against */
    UCHAR BCastOffset;                      /* Offset in frame to check against */
    UCHAR HeaderSize;                       /* Size of link-level header */
    UINT MTU;                               /* Maximum Transfer Unit */
    UINT MinFrameSize;                      /* Minimum frame size in bytes */
    UINT MaxPacketSize;                     /* Maximum packet size when sending */
    UINT MaxSendPackets;                    /* Maximum number of packets per send */
    UINT MacOptions;                        /* MAC options for NIC driver/adapter */
    UINT Speed;                             /* Link speed */
    UINT PacketFilter;                      /* Packet filter for this adapter */
    CHEW_SERIAL_QUEUE ReceiveQueue;         /* Received packets, in arrival order */
    LONG HeldPackets;                       /* Miniport packets waiting in ReceiveQueue */
    volatile LONG ReceiveQueuedBytes;       /* What the segments waiting in ReceiveQueue are charged with (lan.c) */
    volatile LONG ReceiveWorkItems;         /* Received frames queued as work items of their own */
    /* Multicast reception (LanSetMulticast; only IPv6 asks for it). Under ReconfigureLock: */
    BOOLEAN McastWanted;                    /* A list was asked for (McastCount/McastList hold it) */
    BOOLEAN McastReady;                     /* BindAdapter set the packet filter: a list can be applied */
    BOOLEAN McastQueued;                    /* LanMulticastWorker queued or running */
    BOOLEAN McastChanged;                   /* The list changed since the worker last took it */
    UCHAR McastTransient;                   /* Worker runs in a row that got a transient answer outside a reset */
    UCHAR McastCount;                       /* Addresses in McastList */
    UCHAR McastList[LL_MULTICAST_MAX * IEEE_802_ADDR_LENGTH];
    /* The worker's own (one runs at a time): */
    UINT McastFilter;                       /* Packet filter it last set; 0: still BindAdapter's PacketFilter */
    ULONG McastMaxList;                     /* OID_802_3_MAXIMUM_LIST_SIZE; 0: not asked yet */
    BOOLEAN McastVerified;                  /* Unicast was seen after the first list: not checked again */
    BOOLEAN McastNoList;                    /* No unicast after the list: the adapter gets all multicast, no list */
    BOOLEAN McastDropped;                   /* The empty list was set after McastNoList */
    /* The unicast check (LanVerifyStep; one at a time, driven by a timer, never sleeps): */
    KTIMER VerifyTimer;
    KDPC VerifyDpc;
    volatile LONG VerifyBusy;               /* Timer armed or step queued/running; unbinding waits for it */
    UCHAR VerifyState;                      /* LAN_VERIFY_WAIT / LAN_VERIFY_PROBE */
    BOOLEAN VerifyAfterDrop;                /* The second check, after the list was dropped (informational) */
    UINT VerifyBase;                        /* The interface's unicast count when the check started */
    UINT VerifyPoll;
    UINT VerifyRound;
} LAN_ADAPTER, *PLAN_ADAPTER;

/* LAN adapter state constants */
#define LAN_STATE_OPENING   0
#define LAN_STATE_RESETTING 1
#define LAN_STATE_STARTED   2
#define LAN_STATE_STOPPED   3

/* Size of out lookahead buffer */
#define LOOKAHEAD_SIZE  128

/* Ethernet types. We swap constants so we can compare values at runtime
   without swapping them there */
#define ETYPE_IPv4 WH2N(0x0800)
#define ETYPE_IPv6 WH2N(0x86DD)
#define ETYPE_ARP  WH2N(0x0806)

/* Protocols */
#define LAN_PROTO_IPv4 0x0000 /* Internet Protocol version 4 */
#define LAN_PROTO_IPv6 0x0001 /* Internet Protocol version 6 */
#define LAN_PROTO_ARP  0x0002 /* Address Resolution Protocol */


NDIS_STATUS LANRegisterAdapter(
    PNDIS_STRING AdapterName,
		PNDIS_STRING RegistryPath);

NDIS_STATUS LANUnregisterAdapter(
    PLAN_ADAPTER Adapter);

NTSTATUS LANRegisterProtocol(
    PNDIS_STRING Name);

VOID NTAPI
LANUnregisterProtocol(VOID);

/* Once a second (IPTimeoutDpcFn): queues the multicast worker of an adapter whose list is still to be applied */
VOID LanMulticastTick(VOID);

VOID LANStartup(VOID);
VOID LANShutdown(VOID);

NTSTATUS TcpipLanGetDwordOid( PIP_INTERFACE Interface, NDIS_OID Oid,
                              PULONG Result );

NDIS_STATUS NDISCall(
    PLAN_ADAPTER Adapter,
    NDIS_REQUEST_TYPE Type,
    NDIS_OID OID,
    PVOID Buffer,
    UINT Length);

/* EOF */

/* NITROFW_IFTYPE_* of the interface (LAN for the loopback and anything that is not a LAN adapter) */
ULONG LANGetFwIfType(PIP_INTERFACE Interface);
