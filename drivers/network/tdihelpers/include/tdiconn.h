#pragma once

typedef VOID *PTDI_CONNECTION_INFO_PAIR;

PTRANSPORT_ADDRESS TaCopyTransportAddress(PTRANSPORT_ADDRESS OtherAddress);
BOOLEAN TaTransportAddressFits(PTRANSPORT_ADDRESS Address, UINT AvailableLength);
PTRANSPORT_ADDRESS TaCopyTransportAddressBounded(PTRANSPORT_ADDRESS OtherAddress, UINT AvailableLength);
PTRANSPORT_ADDRESS TaBuildNullTransportAddress(UINT AddressType);
UINT TaLengthOfAddress(PTA_ADDRESS Addr);
UINT TaLengthOfTransportAddress(PTRANSPORT_ADDRESS Addr);
UINT TaLengthOfTransportAddressByType(UINT AddressType);
VOID TaCopyTransportAddressInPlace(PTRANSPORT_ADDRESS Target, PTRANSPORT_ADDRESS Source);
UINT TdiAddressSizeFromType(UINT Type);
UINT TdiAddressSizeFromName(PTRANSPORT_ADDRESS Name);
NTSTATUS TdiBuildConnectionInfoInPlace(PTDI_CONNECTION_INFORMATION ConnInfo, PTRANSPORT_ADDRESS Name);
NTSTATUS TdiBuildConnectionInfo(PTDI_CONNECTION_INFORMATION * ConnectionInfo, PTRANSPORT_ADDRESS Name);
NTSTATUS TdiBuildNullConnectionInfoInPlace(PTDI_CONNECTION_INFORMATION ConnInfo, ULONG Type);
NTSTATUS TdiBuildNullConnectionInfo(PTDI_CONNECTION_INFORMATION * ConnectionInfo, ULONG Type);

/* tdi.c */

BOOLEAN TdiIsTransportFileObject(PFILE_OBJECT FileObject);

NTSTATUS TdiOpenAddressFile(PUNICODE_STRING DeviceName,
    PTRANSPORT_ADDRESS Name,
    ULONG ShareType,
    PHANDLE AddressHandle,
    PFILE_OBJECT * AddressObject);

NTSTATUS TdiAssociateAddressFile(HANDLE AddressHandle, PFILE_OBJECT ConnectionObject);

NTSTATUS TdiDisassociateAddressFile(PFILE_OBJECT ConnectionObject);

NTSTATUS TdiListen(
    PIRP * Irp,
    PFILE_OBJECT ConnectionObject,
    PTDI_CONNECTION_INFORMATION * RequestConnectionInfo,
    PTDI_CONNECTION_INFORMATION * ReturnConnectionInfo,
    PIO_COMPLETION_ROUTINE CompletionRoutine,
    PVOID CompletionContext);

/* The same with TDI request flags; AFD states in the upper 16 bits how many connections it has room for */
NTSTATUS TdiListenEx(
    PIRP * Irp,
    PFILE_OBJECT ConnectionObject,
    PTDI_CONNECTION_INFORMATION * RequestConnectionInfo,
    PTDI_CONNECTION_INFORMATION * ReturnConnectionInfo,
    PIO_COMPLETION_ROUTINE CompletionRoutine,
    PVOID CompletionContext,
    ULONG Flags);

NTSTATUS TdiAccept(
    PIRP * Irp,
    PFILE_OBJECT AcceptConnectionObject,
    PTDI_CONNECTION_INFORMATION RequestConnectionInfo,
    PTDI_CONNECTION_INFORMATION ReturnConnectionInfo,
    PIO_COMPLETION_ROUTINE CompletionRoutine,
    PVOID CompletionContext);

NTSTATUS TdiReceive(
    PIRP * Irp,
    PFILE_OBJECT ConnectionObject,
    USHORT Flags,
    PCHAR Buffer,
    UINT BufferLength,
    PIO_COMPLETION_ROUTINE CompletionRoutine,
    PVOID CompletionContext);

/* As TdiReceive, for a Buffer in nonpaged pool: no page locking and no mapping */
NTSTATUS TdiReceiveNonPaged(
    PIRP * Irp,
    PFILE_OBJECT ConnectionObject,
    USHORT Flags,
    PCHAR Buffer,
    UINT BufferLength,
    PIO_COMPLETION_ROUTINE CompletionRoutine,
    PVOID CompletionContext);

NTSTATUS TdiSend(
    PIRP * Irp,
    PFILE_OBJECT ConnectionObject,
    USHORT Flags,
    PCHAR Buffer,
    UINT BufferLength,
    PIO_COMPLETION_ROUTINE CompletionRoutine,
    PVOID CompletionContext);

/* As TdiSend, but no thread owns the request: the exit of the thread that issues it does not cancel it. The
 * completion routine must free it with TdiFreeUnownedIrp and return STATUS_MORE_PROCESSING_REQUIRED */
NTSTATUS TdiSendUnowned(
    PIRP * Irp,
    PFILE_OBJECT ConnectionObject,
    USHORT Flags,
    PCHAR Buffer,
    UINT BufferLength,
    PIO_COMPLETION_ROUTINE CompletionRoutine,
    PVOID CompletionContext);

/* As TdiReceive (TdiReceiveNonPaged with NonPaged), but no thread owns the request: the exit of the thread that
 * issues it does not cancel it. Buffer is kernel memory. The completion routine must free it with TdiFreeUnownedIrp
 * and return STATUS_MORE_PROCESSING_REQUIRED */
NTSTATUS TdiReceiveUnowned(
    PIRP * Irp,
    PFILE_OBJECT ConnectionObject,
    USHORT Flags,
    PCHAR Buffer,
    UINT BufferLength,
    BOOLEAN NonPaged,
    PIO_COMPLETION_ROUTINE CompletionRoutine,
    PVOID CompletionContext);

/* As TdiConnect, but no thread owns the request: the exit of the thread that issues it does not cancel it. The
 * completion routine must free it with TdiFreeUnownedIrp and return STATUS_MORE_PROCESSING_REQUIRED */
NTSTATUS TdiConnectUnowned(
    PIRP * Irp,
    PFILE_OBJECT ConnectionObject,
    PTDI_CONNECTION_INFORMATION ConnectionCallInfo,
    PTDI_CONNECTION_INFORMATION ConnectionReturnInfo,
    PIO_COMPLETION_ROUTINE CompletionRoutine,
    PVOID CompletionContext);

/* Frees a request of TdiSendUnowned, TdiReceiveUnowned or TdiConnectUnowned */
VOID TdiFreeUnownedIrp(
    PIRP Irp);

NTSTATUS TdiReceiveDatagram(
    PIRP * Irp,
    PFILE_OBJECT TransportObject,
    USHORT Flags,
    PCHAR Buffer,
    UINT BufferLength,
    PTDI_CONNECTION_INFORMATION From,
    PIO_COMPLETION_ROUTINE CompletionRoutine,
    PVOID CompletionContext);

NTSTATUS TdiSendDatagram(
    PIRP * Irp,
    PFILE_OBJECT TransportObject,
    PCHAR Buffer,
    UINT BufferLength,
    PTDI_CONNECTION_INFORMATION To,
    PIO_COMPLETION_ROUTINE CompletionRoutine,
    PVOID CompletionContext);

NTSTATUS TdiQueryMaxDatagramLength(PFILE_OBJECT FileObject, PUINT MaxDatagramLength);
