/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TDI interface
 * FILE:        enum.c
 * PURPOSE:     TDI entity enumeration
 */

#include "precomp.h"

#include "tdilib.h"

/* A generic thing-getting function which interacts in the right way with
 * TDI.  This may seem oblique, but I'm using it to reduce code and hopefully
 * make this thing easier to debug.
 *
 * The things returned can be any of:
 *   TDIEntityID
 *   TDIObjectID
 *   IFEntry
 *   IPSNMPInfo
 *   IPAddrEntry
 *   IPInterfaceInfo
 */
NTSTATUS tdiGetSetOfThings( HANDLE tcpFile,
                            DWORD toiClass,
                            DWORD toiType,
                            DWORD toiId,
                            DWORD teiEntity,
                            DWORD teiInstance,
                            DWORD fixedPart,
                            DWORD entrySize,
                            PVOID *tdiEntitySet,
                            PDWORD numEntries ) {
    TCP_REQUEST_QUERY_INFORMATION_EX req = TCP_REQUEST_QUERY_INFORMATION_INIT;
    PVOID entitySet = 0;
    NTSTATUS status = STATUS_SUCCESS;
    DWORD allocationSizeForEntityArray = entrySize * MAX_TDI_ENTITIES;
    IO_STATUS_BLOCK Iosb;

    req.ID.toi_class                = toiClass;
    req.ID.toi_type                 = toiType;
    req.ID.toi_id                   = toiId;
    req.ID.toi_entity.tei_entity    = teiEntity;
    req.ID.toi_entity.tei_instance  = teiInstance;

    /* There's a subtle problem here...
     * If an interface is added at this exact instant, (as if by a PCMCIA
     * card insertion), the array will still not have enough entries after
     * have allocated it after the first DeviceIoControl call.
     *
     * We'll get around this by repeating until the number of interfaces
     * stabilizes.
     */
    do {
        status = NtDeviceIoControlFile( tcpFile,
                                        NULL,
                                        NULL,
                                        NULL,
                                        &Iosb,
                                        IOCTL_TCP_QUERY_INFORMATION_EX,
                                        &req,
                                        sizeof(req),
                                        NULL,
                                        0);
        if (status == STATUS_PENDING)
        {
            status = NtWaitForSingleObject(tcpFile, FALSE, NULL);
            if (NT_SUCCESS(status)) status = Iosb.Status;
        }

        if(!NT_SUCCESS(status))
        {
            return status;
        }

        allocationSizeForEntityArray = Iosb.Information;
        entitySet = HeapAlloc( GetProcessHeap(), 0, allocationSizeForEntityArray );

        if( !entitySet ) {
            status = STATUS_INSUFFICIENT_RESOURCES;
            return status;
        }

        status = NtDeviceIoControlFile( tcpFile,
                                        NULL,
                                        NULL,
                                        NULL,
                                        &Iosb,
                                        IOCTL_TCP_QUERY_INFORMATION_EX,
                                        &req,
                                        sizeof(req),
                                        entitySet,
                                        allocationSizeForEntityArray);
        if (status == STATUS_PENDING)
        {
            status = NtWaitForSingleObject(tcpFile, FALSE, NULL);
            if (NT_SUCCESS(status)) status = Iosb.Status;
        }

        /* This is why we have the loop -- we might have added an adapter */
        if( Iosb.Information == allocationSizeForEntityArray )
            break;

        HeapFree( GetProcessHeap(), 0, entitySet );
        entitySet = 0;

        if(!NT_SUCCESS(status))
            return status;
    } while( TRUE ); /* We break if the array we received was the size we
                      * expected.  Therefore, we got here because it wasn't */

    *numEntries = (allocationSizeForEntityArray - fixedPart) / entrySize;
    *tdiEntitySet = entitySet;

    return STATUS_SUCCESS;
}

VOID tdiFreeThingSet( PVOID things ) {
    HeapFree( GetProcessHeap(), 0, things );
}

/* The TCP_IPV6_STATE_ flags of the stack (the header of its IP_IPV6_TABLE_ENTRY_ID answer) in *state: 0 while
 * IPv6 is off. The status says whether the stack answered: when it did not (or the answer is too short to
 * be one) *state is 0 and the status is a failure, which is not the same as "IPv6 is off" */
NTSTATUS tdiQueryIpv6StackState( HANDLE tcpFile, PULONG state ) {
    PTCP_IPV6_TABLE_HEADER header = NULL;
    DWORD size = 0;
    NTSTATUS status;

    *state = 0;
    status = tdiGetSetOfThings( tcpFile, INFO_CLASS_PROTOCOL, INFO_TYPE_PROVIDER, IP_IPV6_TABLE_ENTRY_ID,
                                CL_NL_ENTITY, 0, 0, 1, (PVOID *)&header, &size );
    if( !NT_SUCCESS(status) )
        return status;
    if( !header )
        return STATUS_UNSUCCESSFUL;

    if( size < sizeof(*header) )
        status = STATUS_UNSUCCESSFUL;
    else if( header->Enabled & TCP_IPV6_STATE_ON )
        *state = header->Enabled;

    tdiFreeThingSet( header );
    return status;
}

/* The same as a plain answer: 0 while IPv6 is off, and when the stack cannot be asked */
ULONG tdiGetIpv6StackState( HANDLE tcpFile ) {
    ULONG state;

    if( !NT_SUCCESS(tdiQueryIpv6StackState( tcpFile, &state )) )
        return 0;
    return state;
}

/* The route the stack chooses for a destination (IP_ROUTE_LOOKUP_ENTRY_ID): one IPRouteEntry in row. destination and source
 * are in network byte order, source and ifIndex confine the routes to an interface (0: no constraint) */
NTSTATUS tdiLookupRoute( HANDLE tcpFile,
                         DWORD destination,
                         DWORD source,
                         DWORD ifIndex,
                         PVOID row,
                         DWORD rowSize ) {
    TCP_REQUEST_QUERY_INFORMATION_EX req = TCP_REQUEST_QUERY_INFORMATION_INIT;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS status;
    DWORD context[3];

    req.ID.toi_class                = INFO_CLASS_PROTOCOL;
    req.ID.toi_type                 = INFO_TYPE_PROVIDER;
    req.ID.toi_id                   = IP_ROUTE_LOOKUP_ENTRY_ID;
    req.ID.toi_entity.tei_entity    = CL_NL_ENTITY;
    req.ID.toi_entity.tei_instance  = 0;
    context[0] = destination;
    context[1] = source;
    context[2] = ifIndex;
    RtlCopyMemory( req.Context, context, sizeof(context) );

    status = NtDeviceIoControlFile( tcpFile, NULL, NULL, NULL, &Iosb, IOCTL_TCP_QUERY_INFORMATION_EX,
                                    &req, sizeof(req), row, rowSize );
    if (status == STATUS_PENDING)
    {
        status = NtWaitForSingleObject(tcpFile, FALSE, NULL);
        if (NT_SUCCESS(status)) status = Iosb.Status;
    }
    return status;
}

NTSTATUS tdiGetEntityIDSet( HANDLE tcpFile,
                            TDIEntityID **entitySet,
                            PDWORD numEntities ) {
    NTSTATUS status = tdiGetSetOfThings( tcpFile,
                                         INFO_CLASS_GENERIC,
                                         INFO_TYPE_PROVIDER,
                                         ENTITY_LIST_ID,
                                         GENERIC_ENTITY,
                                         0,
                                         0,
                                         sizeof(TDIEntityID),
                                         (PVOID *)entitySet,
                                         numEntities );

    return status;
}

