/*
 * PROJECT:     ReactOS Realtek RTL8168/8111 NDIS miniport driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Query and set information (OIDs)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "rtl8168.h"

static const NDIS_OID SupportedOidList[] =
{
    OID_GEN_SUPPORTED_LIST,
    OID_GEN_HARDWARE_STATUS,
    OID_GEN_MEDIA_SUPPORTED,
    OID_GEN_MEDIA_IN_USE,
    OID_GEN_MAXIMUM_LOOKAHEAD,
    OID_GEN_MAXIMUM_FRAME_SIZE,
    OID_GEN_LINK_SPEED,
    OID_GEN_TRANSMIT_BUFFER_SPACE,
    OID_GEN_RECEIVE_BUFFER_SPACE,
    OID_GEN_TRANSMIT_BLOCK_SIZE,
    OID_GEN_RECEIVE_BLOCK_SIZE,
    OID_GEN_VENDOR_ID,
    OID_GEN_VENDOR_DESCRIPTION,
    OID_GEN_VENDOR_DRIVER_VERSION,
    OID_GEN_CURRENT_PACKET_FILTER,
    OID_GEN_CURRENT_LOOKAHEAD,
    OID_GEN_DRIVER_VERSION,
    OID_GEN_MAXIMUM_TOTAL_SIZE,
    OID_GEN_MAC_OPTIONS,
    OID_GEN_MEDIA_CONNECT_STATUS,
    OID_GEN_MAXIMUM_SEND_PACKETS,
    OID_GEN_PHYSICAL_MEDIUM,
    OID_GEN_XMIT_OK,
    OID_GEN_RCV_OK,
    OID_GEN_XMIT_ERROR,
    OID_GEN_RCV_ERROR,
    OID_GEN_RCV_NO_BUFFER,
    OID_802_3_PERMANENT_ADDRESS,
    OID_802_3_CURRENT_ADDRESS,
    OID_802_3_MULTICAST_LIST,
    OID_802_3_MAXIMUM_LIST_SIZE,
};

/* A counter is returned with 64 bits if they fit in the buffer, with the low 32 bits if only those do */
static
NDIS_STATUS
R8168ReturnCounter(
    _In_ ULONG64 Value,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG BytesWritten,
    _Out_ PULONG BytesNeeded)
{
    ULONG Size = (Length >= sizeof(ULONG64)) ? sizeof(ULONG64) : sizeof(ULONG);

    *BytesNeeded = sizeof(ULONG64);
    if (Length < sizeof(ULONG))
    {
        *BytesWritten = 0;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }
    NdisMoveMemory(Buffer, &Value, Size);
    *BytesWritten = Size;
    return NDIS_STATUS_SUCCESS;
}

NDIS_STATUS
NTAPI
MiniportQueryInformation(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN NDIS_OID Oid,
    IN PVOID InformationBuffer,
    IN ULONG InformationBufferLength,
    OUT PULONG BytesWritten,
    OUT PULONG BytesNeeded)
{
    static const CHAR VendorDescription[] = "Realtek RTL8168/8111 Gigabit Ethernet Adapter";
    PR8168_ADAPTER Adapter = MiniportAdapterContext;
    const VOID *Source;
    ULONG Length = sizeof(ULONG);
    ULONG Value = 0;
    USHORT Version;

    Source = &Value;
    *BytesWritten = 0;
    *BytesNeeded = 0;

    switch (Oid)
    {
        case OID_GEN_SUPPORTED_LIST:
            Source = SupportedOidList;
            Length = sizeof(SupportedOidList);
            break;

        case OID_GEN_HARDWARE_STATUS:
            Value = NdisHardwareStatusReady;
            break;

        case OID_GEN_MEDIA_SUPPORTED:
        case OID_GEN_MEDIA_IN_USE:
            Value = NdisMedium802_3;
            break;

        case OID_GEN_PHYSICAL_MEDIUM:
            Value = NdisPhysicalMedium802_3;
            break;

        case OID_GEN_MAXIMUM_LOOKAHEAD:
        case OID_GEN_CURRENT_LOOKAHEAD:
        case OID_GEN_MAXIMUM_FRAME_SIZE:
            Value = R8168_MTU;
            break;

        case OID_GEN_MAXIMUM_TOTAL_SIZE:
        case OID_GEN_TRANSMIT_BLOCK_SIZE:
        case OID_GEN_RECEIVE_BLOCK_SIZE:
            Value = R8168_MAX_FRAME;
            break;

        case OID_GEN_TRANSMIT_BUFFER_SPACE:
            Value = R8168_TX_COUNT * R8168_MAX_FRAME;
            break;

        case OID_GEN_RECEIVE_BUFFER_SPACE:
            Value = Adapter->RxCount * R8168_MAX_FRAME;
            break;

        case OID_GEN_LINK_SPEED:
            /* in units of 100 bit/s */
            Value = Adapter->LinkSpeedMbps * 10000;
            break;

        case OID_GEN_MEDIA_CONNECT_STATUS:
            Value = Adapter->LinkUp ? NdisMediaStateConnected : NdisMediaStateDisconnected;
            break;

        case OID_GEN_VENDOR_ID:
            /* the vendor part of the MAC address */
            Value = (Adapter->MacAddress[0] << 16) | (Adapter->MacAddress[1] << 8) | Adapter->MacAddress[2];
            break;

        case OID_GEN_VENDOR_DESCRIPTION:
            Source = VendorDescription;
            Length = sizeof(VendorDescription);
            break;

        case OID_GEN_VENDOR_DRIVER_VERSION:
            Value = 0x00010000;
            break;

        case OID_GEN_DRIVER_VERSION:
            Version = (NDIS_MINIPORT_MAJOR_VERSION << 8) + NDIS_MINIPORT_MINOR_VERSION;
            Source = &Version;
            Length = sizeof(Version);
            break;

        case OID_GEN_CURRENT_PACKET_FILTER:
            Value = Adapter->PacketFilter;
            break;

        case OID_GEN_MAC_OPTIONS:
            Value = NDIS_MAC_OPTION_RECEIVE_SERIALIZED | NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA |
                    NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_NO_LOOPBACK;
            break;

        case OID_GEN_MAXIMUM_SEND_PACKETS:
            Value = 16;
            break;

        case OID_802_3_PERMANENT_ADDRESS:
        case OID_802_3_CURRENT_ADDRESS:
            Source = Adapter->MacAddress;
            Length = ETH_LENGTH_OF_ADDRESS;
            break;

        case OID_802_3_MULTICAST_LIST:
            Source = Adapter->MulticastList;
            Length = Adapter->MulticastCount * ETH_LENGTH_OF_ADDRESS;
            break;

        case OID_802_3_MAXIMUM_LIST_SIZE:
            Value = R8168_MAX_MULTICAST;
            break;

        case OID_GEN_XMIT_OK:
            return R8168ReturnCounter(Adapter->TxOk, InformationBuffer, InformationBufferLength,
                                      BytesWritten, BytesNeeded);
        case OID_GEN_RCV_OK:
            return R8168ReturnCounter(Adapter->RxOk, InformationBuffer, InformationBufferLength,
                                      BytesWritten, BytesNeeded);
        case OID_GEN_XMIT_ERROR:
            return R8168ReturnCounter(Adapter->TxErrors, InformationBuffer, InformationBufferLength,
                                      BytesWritten, BytesNeeded);
        case OID_GEN_RCV_ERROR:
            return R8168ReturnCounter(Adapter->RxErrors, InformationBuffer, InformationBufferLength,
                                      BytesWritten, BytesNeeded);
        case OID_GEN_RCV_NO_BUFFER:
            return R8168ReturnCounter(R8168QueryMissedFrames(Adapter), InformationBuffer, InformationBufferLength,
                                      BytesWritten, BytesNeeded);

        default:
            /* also OID_PNP_CAPABILITIES: the adapter does not wake the system */
            return NDIS_STATUS_NOT_SUPPORTED;
    }

    *BytesNeeded = Length;
    if (Length > InformationBufferLength)
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    NdisMoveMemory(InformationBuffer, Source, Length);
    *BytesWritten = Length;
    return NDIS_STATUS_SUCCESS;
}

NDIS_STATUS
NTAPI
MiniportSetInformation(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN NDIS_OID Oid,
    IN PVOID InformationBuffer,
    IN ULONG InformationBufferLength,
    OUT PULONG BytesRead,
    OUT PULONG BytesNeeded)
{
    PR8168_ADAPTER Adapter = MiniportAdapterContext;
    ULONG Value;

    *BytesRead = 0;
    *BytesNeeded = 0;

    switch (Oid)
    {
        case OID_GEN_CURRENT_PACKET_FILTER:
        case OID_GEN_CURRENT_LOOKAHEAD:
            if (InformationBufferLength < sizeof(ULONG))
            {
                *BytesNeeded = sizeof(ULONG);
                return NDIS_STATUS_INVALID_LENGTH;
            }
            NdisMoveMemory(&Value, InformationBuffer, sizeof(ULONG));

            if (Oid == OID_GEN_CURRENT_LOOKAHEAD)
            {
                /* Whole frames are indicated, so any lookahead is served */
                if (Value > R8168_MTU)
                    return NDIS_STATUS_INVALID_DATA;
            }
            else
            {
                if (Value & ~(NDIS_PACKET_TYPE_DIRECTED | NDIS_PACKET_TYPE_MULTICAST |
                              NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_BROADCAST |
                              NDIS_PACKET_TYPE_PROMISCUOUS | NDIS_PACKET_TYPE_MAC_FRAME))
                {
                    return NDIS_STATUS_NOT_SUPPORTED;
                }
                Adapter->PacketFilter = Value;
                R8168ApplyFilter(Adapter);
                R8168_TRACE("packet filter %lx\n", Value);
            }
            *BytesRead = sizeof(ULONG);
            return NDIS_STATUS_SUCCESS;

        case OID_802_3_MULTICAST_LIST:
            if (InformationBufferLength % ETH_LENGTH_OF_ADDRESS)
                return NDIS_STATUS_INVALID_LENGTH;
            if (InformationBufferLength > sizeof(Adapter->MulticastList))
            {
                *BytesNeeded = sizeof(Adapter->MulticastList);
                return NDIS_STATUS_MULTICAST_FULL;
            }
            /* A reset reads the list with the lock held or with the adapter to itself */
            NdisAcquireSpinLock(&Adapter->Lock);
            NdisMoveMemory(Adapter->MulticastList, InformationBuffer, InformationBufferLength);
            Adapter->MulticastCount = InformationBufferLength / ETH_LENGTH_OF_ADDRESS;
            NdisReleaseSpinLock(&Adapter->Lock);
            R8168ApplyFilter(Adapter);
            *BytesRead = InformationBufferLength;
            return NDIS_STATUS_SUCCESS;

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}
