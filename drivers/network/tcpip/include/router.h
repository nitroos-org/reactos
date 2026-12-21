/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TCP/IP protocol driver
 * FILE:        include/router.h
 * PURPOSE:     IP routing definitions
 */

#pragma once

#include <neighbor.h>


/* Forward Information Base Entry */
typedef struct _FIB_ENTRY {
    LIST_ENTRY ListEntry;         /* Entry on list */
    OBJECT_FREE_ROUTINE Free;     /* Routine used to free resources for the object */
    IP_ADDRESS NetworkAddress;    /* Address of network */
    IP_ADDRESS Netmask;           /* Netmask of network */
    PNEIGHBOR_CACHE_ENTRY Router; /* Pointer to NCE of router to use */
    UINT Metric;                  /* Cost of this route (with the metric of its interface unless Fixed) */
    UINT Own;                     /* Not Fixed: the part that belongs to the route, added to the interface metric */
    BOOLEAN Fixed;                /* The metric was given with the route: a change of the interface's leaves it */
} FIB_ENTRY, *PFIB_ENTRY;

/* The part of the cost that belongs to the route of a subnet on a link (measured on Windows 10: 256, so 271 with an
   interface metric of 15 in the route table and 256 in GetIpForwardTable2) */
#define ROUTER_ONLINK_METRIC 256
/* The metric of the loopback interface (Windows 10: 75) */
#define ROUTER_LOOPBACK_METRIC 75

PFIB_ENTRY RouterAddRoute(
    PIP_ADDRESS NetworkAddress,
    PIP_ADDRESS Netmask,
    PNEIGHBOR_CACHE_ENTRY Router,
    UINT Metric);

PFIB_ENTRY RouterAddRouteEx(
    PIP_ADDRESS NetworkAddress,
    PIP_ADDRESS Netmask,
    PNEIGHBOR_CACHE_ENTRY Router,
    UINT Metric,
    BOOLEAN Fixed);

PNEIGHBOR_CACHE_ENTRY RouterGetRoute(PIP_ADDRESS Destination);

PNEIGHBOR_CACHE_ENTRY RouterGetRouteEx(PIP_ADDRESS Destination, PIP_INTERFACE Only, PFIB_ENTRY Row);

struct IPROUTE_ENTRY;
NTSTATUS RouterLookupRoute(PIP_ADDRESS Destination, PIP_INTERFACE Only, struct IPROUTE_ENTRY *Out);

NTSTATUS RouterRemoveRoute(PIP_ADDRESS Target, PIP_ADDRESS Netmask, PIP_ADDRESS Router, PIP_INTERFACE Interface);

VOID RouterReplaceRouter(
    PNEIGHBOR_CACHE_ENTRY OldRouter,
    PNEIGHBOR_CACHE_ENTRY NewRouter);

PFIB_ENTRY RouterCreateRoute(
    PIP_ADDRESS NetworkAddress,
    PIP_ADDRESS Netmask,
    PIP_ADDRESS RouterAddress,
    PIP_INTERFACE Interface,
    UINT Metric);

NTSTATUS RouterStartup(
    VOID);

NTSTATUS RouterShutdown(
    VOID);

VOID RouterRemoveRoutesForInterface(PIP_INTERFACE Interface);

/* The IPv4 routes of the interface take its (changed) interface metric */
VOID RouterUpdateMetricsForInterface(PIP_INTERFACE Interface);

UINT CountFIBs(PIP_INTERFACE IF);

UINT CopyFIBs( PIP_INTERFACE IF, PFIB_ENTRY Target, UINT Capacity );

UINT ProcessAutoMetric(PIP_INTERFACE Interface);

/* The automatic interface metric for a link speed in bits per second (Windows 10 and later, non-wireless interfaces) */
ULONG RouterAutomaticMetric(ULONGLONG BitsPerSecond);

/* EOF */
