/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * FILE:             drivers/net/afd/afd/main.c
 * PURPOSE:          Ancillary functions driver
 * PROGRAMMER:       Art Yerkes (ayerkes@speakeasy.net)
 * UPDATE HISTORY:
 * 20040630 Created
 *
 * Suggestions: Uniform naming (AfdXxx)
 */

/* INCLUDES */

#include "afd.h"
#include "wdm.h"
#include <ndk/exfuncs.h>

#if DBG

/* See debug.h for debug/trace constants */
//DWORD DebugTraceLevel = DEBUG_ULTRA;
DWORD DebugTraceLevel = MIN_TRACE;

#endif /* DBG */

/* AFD's receive buffer of a stream socket when it starts. A reader that takes all of it and asks for more makes it
 * grow to what it asks for, up to AFD_NONPAGED_WINDOW_MAX (read.c, GrowReceiveWindow): a recv returns what is queued up
 * to its buffer, as on Windows (a 64K recv returns 64K; measured on Windows Server 2022, loopback). With 8 KB for good
 * a program that sends 64 KB and reads what is ready fell behind, its unread data grew to tens of MB, and the exchange
 * stalled for seconds or never finished. 64K for every socket does not do: 5000 socket pairs ran out of memory.
 * FIXME: should depend on SystemSize */
ULONG AfdReceiveWindowSize = 0x2000;
/* The send window of a socket (what SO_SNDBUF reads, and how much a sender can queue before it waits for
 * the transport). Windows 10 22H2 reports SO_SNDBUF 65536 on a fresh TCP socket, on loopback and Ethernet,
 * in x64 and WoW64 processes (oracle probe 2026-11-11), and 8 KB made every large send a round trip. */
ULONG AfdSendWindowSize = 0x10000;
/* The receive buffer of a datagram socket: Windows 10 reads SO_RCVBUF as 64K and keeps datagrams until the
 * queued bytes reach it (47 of 1400 bytes, 656 of 100 bytes). It is also the largest datagram AFD can take. */
ULONG AfdDatagramReceiveWindowSize = 0x10000;

void OskitDumpBuffer( PCHAR Data, UINT Len ) {
    unsigned int i;

    for( i = 0; i < Len; i++ ) {
        if( i && !(i & 0xf) ) DbgPrint( "\n" );
        if( !(i & 0xf) ) DbgPrint( "%p: ", (Data + i) );
        DbgPrint( " %02x", Data[i] & 0xff );
    }
    DbgPrint("\n");
}

/* FUNCTIONS */

NTSTATUS NTAPI
DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath);

NTSTATUS NTAPI
AfdGetDisconnectOptions(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                        PIO_STACK_LOCATION IrpSp)
{
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    UINT BufferSize = IrpSp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!SocketAcquireStateLock(FCB)) return LostSocket(Irp);

    if (FCB->DisconnectOptionsSize == 0)
    {
        AFD_DbgPrint(MIN_TRACE,("Invalid parameter\n"));
        return UnlockAndMaybeComplete(FCB, STATUS_INVALID_PARAMETER, Irp, 0);
    }

    ASSERT(FCB->DisconnectOptions);

    if (FCB->FilledDisconnectOptions < BufferSize) BufferSize = FCB->FilledDisconnectOptions;

    /* METHOD_NEITHER: probe the caller's output and copy under SEH */
    Status = AfdCopyToUserOutput(Irp, IrpSp, FCB->DisconnectOptions, BufferSize);

    return UnlockAndMaybeComplete(FCB, Status, Irp, NT_SUCCESS(Status) ? BufferSize : 0);
}

NTSTATUS
NTAPI
AfdSetDisconnectOptions(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                        PIO_STACK_LOCATION IrpSp)
{
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    PVOID DisconnectOptions = LockRequest(Irp, IrpSp, FALSE, NULL);
    UINT DisconnectOptionsSize = IrpSp->Parameters.DeviceIoControl.InputBufferLength;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!SocketAcquireStateLock(FCB)) return LostSocket(Irp);

    if (!DisconnectOptions)
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    if (FCB->DisconnectOptions)
    {
        ExFreePoolWithTag(FCB->DisconnectOptions, TAG_AFD_DISCONNECT_OPTIONS);
        FCB->DisconnectOptions = NULL;
        FCB->DisconnectOptionsSize = 0;
        FCB->FilledDisconnectOptions = 0;
    }

    FCB->DisconnectOptions = ExAllocatePoolWithTag(PagedPool,
                                                   DisconnectOptionsSize,
                                                   TAG_AFD_DISCONNECT_OPTIONS);

    if (!FCB->DisconnectOptions)
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    RtlCopyMemory(FCB->DisconnectOptions,
                  DisconnectOptions,
                  DisconnectOptionsSize);

    FCB->DisconnectOptionsSize = DisconnectOptionsSize;

    return UnlockAndMaybeComplete(FCB, STATUS_SUCCESS, Irp, 0);
}

NTSTATUS
NTAPI
AfdSetDisconnectOptionsSize(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                      PIO_STACK_LOCATION IrpSp)
{
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    PUINT DisconnectOptionsSize = LockRequest(Irp, IrpSp, FALSE, NULL);
    UINT BufferSize = IrpSp->Parameters.DeviceIoControl.InputBufferLength;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!SocketAcquireStateLock(FCB)) return LostSocket(Irp);

    if (!DisconnectOptionsSize)
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    if (BufferSize < sizeof(UINT))
    {
        AFD_DbgPrint(MIN_TRACE,("Buffer too small\n"));
        return UnlockAndMaybeComplete(FCB, STATUS_BUFFER_TOO_SMALL, Irp, 0);
    }

    if (FCB->DisconnectOptions)
    {
        ExFreePoolWithTag(FCB->DisconnectOptions, TAG_AFD_DISCONNECT_OPTIONS);
        FCB->DisconnectOptionsSize = 0;
        FCB->FilledDisconnectOptions = 0;
    }

    FCB->DisconnectOptions = ExAllocatePoolWithTag(PagedPool,
                                                   *DisconnectOptionsSize,
                                                   TAG_AFD_DISCONNECT_OPTIONS);

    if (!FCB->DisconnectOptions) return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    FCB->DisconnectOptionsSize = *DisconnectOptionsSize;

    return UnlockAndMaybeComplete(FCB, STATUS_SUCCESS, Irp, 0);
}

NTSTATUS NTAPI
AfdGetDisconnectData(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                  PIO_STACK_LOCATION IrpSp)
{
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    UINT BufferSize = IrpSp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!SocketAcquireStateLock(FCB)) return LostSocket(Irp);

    if (FCB->DisconnectDataSize == 0)
    {
        AFD_DbgPrint(MIN_TRACE,("Invalid parameter\n"));
        return UnlockAndMaybeComplete(FCB, STATUS_INVALID_PARAMETER, Irp, 0);
    }

    ASSERT(FCB->DisconnectData);

    if (FCB->FilledDisconnectData < BufferSize)
        BufferSize = FCB->FilledDisconnectData;

    /* METHOD_NEITHER: probe the caller's output and copy under SEH */
    Status = AfdCopyToUserOutput(Irp, IrpSp, FCB->DisconnectData, BufferSize);

    return UnlockAndMaybeComplete(FCB, Status, Irp, NT_SUCCESS(Status) ? BufferSize : 0);
}

NTSTATUS
NTAPI
AfdSetDisconnectData(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                     PIO_STACK_LOCATION IrpSp)
{
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    PVOID DisconnectData = LockRequest(Irp, IrpSp, FALSE, NULL);
    UINT DisconnectDataSize = IrpSp->Parameters.DeviceIoControl.InputBufferLength;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!SocketAcquireStateLock(FCB)) return LostSocket(Irp);

    if (!DisconnectData)
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    if (FCB->DisconnectData)
    {
        ExFreePoolWithTag(FCB->DisconnectData, TAG_AFD_DISCONNECT_DATA);
        FCB->DisconnectData = NULL;
        FCB->DisconnectDataSize = 0;
        FCB->FilledDisconnectData = 0;
    }

    FCB->DisconnectData = ExAllocatePoolWithTag(PagedPool,
                                                DisconnectDataSize,
                                                TAG_AFD_DISCONNECT_DATA);

    if (!FCB->DisconnectData)
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    RtlCopyMemory(FCB->DisconnectData,
                  DisconnectData,
                  DisconnectDataSize);

    FCB->DisconnectDataSize = DisconnectDataSize;

    return UnlockAndMaybeComplete(FCB, STATUS_SUCCESS, Irp, 0);
}

NTSTATUS
NTAPI
AfdSetDisconnectDataSize(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                      PIO_STACK_LOCATION IrpSp)
{
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    PUINT DisconnectDataSize = LockRequest(Irp, IrpSp, FALSE, NULL);
    UINT BufferSize = IrpSp->Parameters.DeviceIoControl.InputBufferLength;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!SocketAcquireStateLock(FCB)) return LostSocket(Irp);

    if (!DisconnectDataSize)
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    if (BufferSize < sizeof(UINT))
    {
        AFD_DbgPrint(MIN_TRACE,("Buffer too small\n"));
        return UnlockAndMaybeComplete(FCB, STATUS_BUFFER_TOO_SMALL, Irp, 0);
    }

    if (FCB->DisconnectData)
    {
        ExFreePoolWithTag(FCB->DisconnectData, TAG_AFD_DISCONNECT_DATA);
        FCB->DisconnectDataSize = 0;
        FCB->FilledDisconnectData = 0;
    }

    FCB->DisconnectData = ExAllocatePoolWithTag(PagedPool,
                                                *DisconnectDataSize,
                                                TAG_AFD_DISCONNECT_DATA);

    if (!FCB->DisconnectData)
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    FCB->DisconnectDataSize = *DisconnectDataSize;

    return UnlockAndMaybeComplete(FCB, STATUS_SUCCESS, Irp, 0);
}

static NTSTATUS NTAPI
AfdGetTdiHandles(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                PIO_STACK_LOCATION IrpSp)
{
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    PULONG HandleFlags;
    PAFD_TDI_HANDLE_DATA HandleData = Irp->UserBuffer;
    NTSTATUS Status;
#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
    BOOLEAN Wow64 = IoIs32bitProcess(Irp);

    if (Wow64 && (!IrpSp->Parameters.DeviceIoControl.Type3InputBuffer ||
                  IrpSp->Parameters.DeviceIoControl.InputBufferLength < sizeof(ULONG) ||
                  IrpSp->Parameters.DeviceIoControl.OutputBufferLength < 2 * sizeof(ULONG)))
    {
        Irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NETWORK_INCREMENT);
        return STATUS_BUFFER_TOO_SMALL;
    }
#endif

    UNREFERENCED_PARAMETER(DeviceObject);

    HandleFlags = LockRequest(Irp, IrpSp, TRUE, NULL);
    if (!SocketAcquireStateLock(FCB)) return LostSocket(Irp);

    if (!HandleFlags)
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

#if defined(_WIN64) && defined(BUILD_WOW64_ENABLED)
    if (Wow64)
    {
        PULONG Handles32 = Irp->UserBuffer;
        Status = STATUS_SUCCESS;
        _SEH2_TRY
        {
            ProbeForWrite(Handles32, 2 * sizeof(ULONG), sizeof(ULONG));
            if (*HandleFlags & AFD_ADDRESS_HANDLE)
                Handles32[0] = HandleToUlong(FCB->AddressFile.Handle);
            if (*HandleFlags & AFD_CONNECTION_HANDLE)
                Handles32[1] = HandleToUlong(FCB->Connection.Handle);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        return UnlockAndMaybeComplete(FCB, Status, Irp, 0);
    }
#endif

    if (IrpSp->Parameters.DeviceIoControl.InputBufferLength < sizeof(ULONG) ||
        IrpSp->Parameters.DeviceIoControl.OutputBufferLength < sizeof(*HandleData))
    {
        AFD_DbgPrint(MIN_TRACE,("Buffer too small\n"));
        return UnlockAndMaybeComplete(FCB, STATUS_BUFFER_TOO_SMALL, Irp, 0);
    }

    /* METHOD_NEITHER: HandleData is the caller's raw output pointer. Probe it
     * for the write (user-mode requests) and write under SEH, as the WoW64
     * path above does, so it cannot become a kernel-mode write. */
    Status = STATUS_SUCCESS;
    _SEH2_TRY
    {
        if (Irp->RequestorMode != KernelMode)
            ProbeForWrite(HandleData, sizeof(*HandleData), sizeof(ULONG));

        if ((*HandleFlags) & AFD_ADDRESS_HANDLE)
            HandleData->TdiAddressHandle = FCB->AddressFile.Handle;

        if ((*HandleFlags) & AFD_CONNECTION_HANDLE)
            HandleData->TdiConnectionHandle = FCB->Connection.Handle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        AFD_DbgPrint(MIN_TRACE,("Exception writing the TDI handles\n"));
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return UnlockAndMaybeComplete(FCB, Status, Irp, 0);
}

/*
 * The AFD create packet (the EA passed when opening \Device\Afd) has two
 * wire layouts and no version field to tell them apart:
 *
 *   NT5  (AFD_CREATE_PACKET)     - what ReactOS msafd.dll sends.
 *   NT6+ (AFD_CREATE_PACKET_NT6) - what Windows mswsock sends on Vista and
 *                                  later; it inserts AddressFamily, SocketType
 *                                  and Protocol (three DWORDs) ahead of
 *                                  SizeOfTransportName, shifting the transport
 *                                  name by 12 bytes.
 *
 * EndpointFlags and GroupID keep the same offset in both, so only the
 * transport name moves. We detect the layout from content: an AFD transport
 * name is always a "\Device\..." string, so a correctly located name begins
 * with L'\\' and its declared byte count fits the bytes after the header.
 * We switch to the NT6 layout only when it is self-consistent and the NT5
 * interpretation is not, so a genuine NT5 packet is parsed exactly as before.
 */
static
BOOLEAN
AfdCreatePacketNameConsistent(ULONG SizeOfTransportName,
                              const WCHAR *TransportName,
                              ULONG BytesAvailable)
{
    /* A non-empty, WCHAR-sized name that fits and looks like a device path. */
    if( SizeOfTransportName < sizeof(WCHAR) ||
        SizeOfTransportName > BytesAvailable ||
        (SizeOfTransportName % sizeof(WCHAR)) != 0 )
    {
        return FALSE;
    }

    return (TransportName[0] == L'\\');
}

static
BOOLEAN
AfdIsCreatePacketNt6(PAFD_CREATE_PACKET ConnectInfo, ULONG EaValueLength)
{
    PAFD_CREATE_PACKET_NT6 ConnectInfo6 = (PAFD_CREATE_PACKET_NT6)ConnectInfo;
    BOOLEAN Nt5Consistent, Nt6Consistent;

    /* Too small to even contain the larger NT6 header: cannot be NT6. */
    if( EaValueLength < FIELD_OFFSET(AFD_CREATE_PACKET_NT6, TransportName) )
        return FALSE;

    Nt5Consistent =
        EaValueLength >= FIELD_OFFSET(AFD_CREATE_PACKET, TransportName) &&
        AfdCreatePacketNameConsistent(ConnectInfo->SizeOfTransportName,
                                      ConnectInfo->TransportName,
                                      EaValueLength - FIELD_OFFSET(AFD_CREATE_PACKET, TransportName));

    Nt6Consistent =
        AfdCreatePacketNameConsistent(ConnectInfo6->SizeOfTransportName,
                                      ConnectInfo6->TransportName,
                                      EaValueLength - FIELD_OFFSET(AFD_CREATE_PACKET_NT6, TransportName));

    return (Nt6Consistent && !Nt5Consistent);
}

/*
 * Raw sockets: who may open one. Windows (Windows Server 2022 and 10, evidence v6raw-20261116) lets Administrators,
 * LocalSystem, LocalService and NetworkService open raw sockets of any protocol and everybody else only IPPROTO_ICMP
 * and IPPROTO_ICMPV6 ones, in either family: socket() fails with WSAEACCES for the others. Checked here, at the
 * socket's creation, against the creator's token (the transport checks every raw address it opens as well, and
 * holds an unprivileged ICMP socket to echo requests).
 */
static PSECURITY_DESCRIPTOR AfdRawSD;

static NTSTATUS
AfdCreateRawSD(VOID)
{
    PSID Sids[4];
    SECURITY_DESCRIPTOR AbsSD;
    ULONG DaclSize, RelSize = 0, i;
    PACL Dacl;
    NTSTATUS Status;

    Sids[0] = SeExports->SeAliasAdminsSid;
    Sids[1] = SeExports->SeLocalSystemSid;
    Sids[2] = SeExports->SeLocalServiceSid;
    Sids[3] = SeExports->SeNetworkServiceSid;

    DaclSize = sizeof(ACL);
    for (i = 0; i < RTL_NUMBER_OF(Sids); i++)
        DaclSize += sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(Sids[i]);
    Dacl = ExAllocatePoolWithTag(PagedPool, DaclSize, TAG_AFD_DATA_BUFFER);
    if (!Dacl)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = RtlCreateSecurityDescriptor(&AbsSD, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlCreateAcl(Dacl, DaclSize, ACL_REVISION);
    for (i = 0; NT_SUCCESS(Status) && i < RTL_NUMBER_OF(Sids); i++)
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, FILE_ALL_ACCESS, Sids[i]);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(&AbsSD, TRUE, Dacl, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetOwnerSecurityDescriptor(&AbsSD, SeExports->SeAliasAdminsSid, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetGroupSecurityDescriptor(&AbsSD, SeExports->SeLocalSystemSid, FALSE);
    if (NT_SUCCESS(Status))
    {
        Status = RtlAbsoluteToSelfRelativeSD(&AbsSD, NULL, &RelSize);
        if (Status == STATUS_BUFFER_TOO_SMALL)
        {
            AfdRawSD = ExAllocatePoolWithTag(PagedPool, RelSize, TAG_AFD_DATA_BUFFER);
            Status = AfdRawSD ? RtlAbsoluteToSelfRelativeSD(&AbsSD, AfdRawSD, &RelSize) : STATUS_INSUFFICIENT_RESOURCES;
            if (!NT_SUCCESS(Status) && AfdRawSD)
            {
                ExFreePoolWithTag(AfdRawSD, TAG_AFD_DATA_BUFFER);
                AfdRawSD = NULL;
            }
        }
        else if (NT_SUCCESS(Status))
        {
            Status = STATUS_UNSUCCESSFUL;
        }
    }
    ExFreePoolWithTag(Dacl, TAG_AFD_DATA_BUFFER);
    return Status;
}

/* A transport name \Device\RawIp[\<protocol>] (any case): TRUE and the protocol (255 when none can be read) */
static BOOLEAN
AfdRawTransportProtocol(const WCHAR *Name, ULONG Size, PULONG Protocol)
{
    static const WCHAR Prefix[] = L"\\Device\\RawIp";
    UNICODE_STRING Have, Want;
    ULONG Chars = Size / sizeof(WCHAR), Len = RTL_NUMBER_OF(Prefix) - 1, i, Value = 0;

    if (Chars < Len)
        return FALSE;
    Have.Buffer = (PWCH)Name;
    Have.Length = Have.MaximumLength = (USHORT)(Len * sizeof(WCHAR));
    RtlInitUnicodeString(&Want, Prefix);
    if (!RtlEqualUnicodeString(&Have, &Want, TRUE))
        return FALSE;
    if (Chars > Len && Name[Len] != L'\\')
        return FALSE;

    *Protocol = 255;
    if (Chars > Len + 1)
    {
        for (i = Len + 1; i < Chars && Name[i] >= L'0' && Name[i] <= L'9' && Value <= 255; i++)
            Value = Value * 10 + (Name[i] - L'0');
        if (i == Chars && i > Len + 1 && Value <= 255)
            *Protocol = Value;
    }
    return TRUE;
}

/* May the creator of this socket open a raw socket of Protocol (a kernel-mode creator always may) */
static BOOLEAN
AfdRawAllowed(PIRP Irp, PIO_STACK_LOCATION IrpSp, ULONG Protocol)
{
    PIO_SECURITY_CONTEXT Sc = IrpSp->Parameters.Create.SecurityContext;
    ACCESS_MASK Granted;
    NTSTATUS AccessStatus;
    BOOLEAN Allowed;

    /* ICMP and ICMPv6 sockets are open to every user (Windows: a standard user may make them). AFD does not look at
       the token for them, so tcpip's send and option gates (RawIpUnprivilegedMaySend, RawIp6UnprivilegedMaySend,
       the IP_HDRINCL / IPV6_HDRINCL refusal in ainfo.c, and TiRawCallerPrivileged at every address open) are the
       only enforcement for these two protocols: an unprivileged socket sends echo requests only. */
    if (Protocol == IPPROTO_ICMP || Protocol == 58 /* IPPROTO_ICMPV6 */)
        return TRUE;
    if (Irp->RequestorMode == KernelMode)
        return TRUE;
    if (!AfdRawSD || !Sc || !Sc->AccessState)
        return FALSE;

    SeLockSubjectContext(&Sc->AccessState->SubjectSecurityContext);
    Allowed = SeAccessCheck(AfdRawSD, &Sc->AccessState->SubjectSecurityContext, TRUE, FILE_WRITE_DATA, 0, NULL,
                            IoGetFileObjectGenericMapping(), UserMode, &Granted, &AccessStatus);
    SeUnlockSubjectContext(&Sc->AccessState->SubjectSecurityContext);
    return Allowed;
}

/*
 * Settles the transport of a socket that is being created. Runs in the thread of the creator.
 *
 * The name in the create packet is the caller's: it is opened once here, for the attributes only, with every
 * sharing, with no extended attribute and never creating anything, and closed again before this function returns.
 * The object that this open ends on is then looked at, not the name: it must be a file of a transport device
 * (TdiIsTransportFileObject). The socket keeps that device object, referenced, and the device's own name in the
 * object namespace followed by the file part of the open. The address and connection files of the socket are
 * opened later by that name and are used only if they are files of that same device (WarmSocketForBind,
 * WarmSocketForConnection): the caller's name is never opened for more than its attributes, and no TDI request
 * goes to an object that was not verified.
 *
 * The open is not checked against the creator's token. A socket never needed access to the transport device (its
 * files were always opened by this driver), and the descriptors of the transport devices grant nothing to an
 * AppContainer or to a restricted token without Everyone, whose sockets work: who may have which socket is decided
 * where it was before (the raw socket check below, the transport's own checks, the firewall).
 *
 * Returns the status of the open if the name cannot be opened, STATUS_OBJECT_TYPE_MISMATCH if it opens something
 * that is not a transport.
 */
static NTSTATUS
AfdResolveTransport(PIRP Irp, const WCHAR *Name, ULONG Size, PUNICODE_STRING Canonical, PDEVICE_OBJECT *Device)
{
    UNICODE_STRING Given;
    OBJECT_ATTRIBUTES Attr;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle;
    PFILE_OBJECT File;
    POBJECT_NAME_INFORMATION Info;
    ULONG InfoSize = sizeof(OBJECT_NAME_INFORMATION) + 128 * sizeof(WCHAR), Needed, Total;
    NTSTATUS Status;

    RtlInitEmptyUnicodeString(Canonical, NULL, 0);
    *Device = NULL;

    if (Size == 0 || (Size % sizeof(WCHAR)) != 0 || Size > MAXUSHORT - sizeof(WCHAR))
        return STATUS_OBJECT_NAME_INVALID;

    Given.Buffer = (PWCH)Name;
    Given.Length = Given.MaximumLength = (USHORT)Size;

    InitializeObjectAttributes(&Attr,
                               &Given,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);
    Status = ZwCreateFile(&Handle,
                          FILE_READ_ATTRIBUTES,
                          &Attr,
                          &Iosb,
                          NULL,
                          0,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          FILE_OPEN,
                          0,
                          NULL,
                          0);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ObReferenceObjectByHandle(Handle, 0, *IoFileObjectType, KernelMode, (PVOID *)&File, NULL);
    if (!NT_SUCCESS(Status))
    {
        ZwClose(Handle);
        return Status;
    }

    if (!TdiIsTransportFileObject(File))
    {
        Status = STATUS_OBJECT_TYPE_MISMATCH;
        goto Done;
    }

    /* The name of the device itself: one retry with the size the object manager asks for */
    Info = ExAllocatePoolWithTag(PagedPool, InfoSize, TAG_AFD_TRANSPORT_ADDRESS);
    if (!Info)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }
    Needed = 0;
    Status = ObQueryNameString(File->DeviceObject, Info, InfoSize, &Needed);
    if (Status == STATUS_INFO_LENGTH_MISMATCH && Needed > InfoSize)
    {
        ExFreePoolWithTag(Info, TAG_AFD_TRANSPORT_ADDRESS);
        InfoSize = Needed;
        Info = ExAllocatePoolWithTag(PagedPool, InfoSize, TAG_AFD_TRANSPORT_ADDRESS);
        if (!Info)
        {
            Status = STATUS_NO_MEMORY;
            goto Done;
        }
        Status = ObQueryNameString(File->DeviceObject, Info, InfoSize, &Needed);
    }
    if (NT_SUCCESS(Status) && (!Info->Name.Buffer || !Info->Name.Length))
    {
        /* A device without a name cannot be opened again */
        Status = STATUS_OBJECT_TYPE_MISMATCH;
    }
    if (NT_SUCCESS(Status))
    {
        Total = (ULONG)Info->Name.Length + File->FileName.Length;
        if (Total > MAXUSHORT - sizeof(WCHAR))
        {
            Status = STATUS_OBJECT_NAME_INVALID;
        }
        else
        {
            Canonical->Buffer = ExAllocatePoolWithTag(NonPagedPool, Total, TAG_AFD_TRANSPORT_ADDRESS);
            if (!Canonical->Buffer)
            {
                Status = STATUS_NO_MEMORY;
            }
            else
            {
                RtlCopyMemory(Canonical->Buffer, Info->Name.Buffer, Info->Name.Length);
                if (File->FileName.Length)
                {
                    RtlCopyMemory((PUCHAR)Canonical->Buffer + Info->Name.Length,
                                  File->FileName.Buffer,
                                  File->FileName.Length);
                }
                Canonical->Length = Canonical->MaximumLength = (USHORT)Total;
                *Device = File->DeviceObject;
                ObReferenceObject(*Device);
            }
        }
    }
    ExFreePoolWithTag(Info, TAG_AFD_TRANSPORT_ADDRESS);

Done:
    ObDereferenceObject(File);
    ZwClose(Handle);
    return Status;
}

static NTSTATUS NTAPI
AfdCreateSocket(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                PIO_STACK_LOCATION IrpSp) {
    PAFD_FCB FCB;
    PFILE_OBJECT FileObject;
    PAFD_DEVICE_EXTENSION DeviceExt;
    PFILE_FULL_EA_INFORMATION EaInfo;
    PAFD_CREATE_PACKET ConnectInfo = NULL;
    //ULONG EaLength;
    PWCHAR EaInfoValue = NULL;
    PWCHAR TransportName = NULL;
    ULONG SizeOfTransportName = 0;
    UNICODE_STRING Transport = { 0, 0, NULL };
    PDEVICE_OBJECT TransportDevice = NULL;
    //UINT Disposition;
    UINT i;
    NTSTATUS Status = STATUS_SUCCESS;

    AFD_DbgPrint(MID_TRACE,("AfdCreate(DeviceObject %p Irp %p)\n",
                            DeviceObject, Irp));

    DeviceExt = DeviceObject->DeviceExtension;
    FileObject = IrpSp->FileObject;
    FileObject->Flags |= FO_NAMED_PIPE;
    //Disposition = (IrpSp->Parameters.Create.Options >> 24) & 0xff;

    Irp->IoStatus.Information = 0;

    EaInfo = Irp->AssociatedIrp.SystemBuffer;

    if( EaInfo ) {
        ULONG HeaderSize = FIELD_OFFSET(AFD_CREATE_PACKET, TransportName);

        ConnectInfo = (PAFD_CREATE_PACKET)(EaInfo->EaName + EaInfo->EaNameLength + 1);

        //EaLength = sizeof(FILE_FULL_EA_INFORMATION) + EaInfo->EaNameLength + EaInfo->EaValueLength;

        /* Select the create-packet layout the caller used (see
         * AfdIsCreatePacketNt6) and read the transport name from its offset. */
        if( AfdIsCreatePacketNt6(ConnectInfo, EaInfo->EaValueLength) )
        {
            PAFD_CREATE_PACKET_NT6 ConnectInfo6 = (PAFD_CREATE_PACKET_NT6)ConnectInfo;

            HeaderSize = FIELD_OFFSET(AFD_CREATE_PACKET_NT6, TransportName);
            SizeOfTransportName = ConnectInfo6->SizeOfTransportName;
            TransportName = ConnectInfo6->TransportName;
        }
        else
        {
            SizeOfTransportName = ConnectInfo->SizeOfTransportName;
            TransportName = ConnectInfo->TransportName;
        }
        EaInfoValue = TransportName;

        /* The EA value must span the create-packet header and the transport
         * name it declares; without this, reading SizeOfTransportName and then
         * copying that many bytes from TransportName over-reads the EA pool
         * block (the declared name length is a DWORD, up to 64KB-1). */
        if( EaInfo->EaValueLength < HeaderSize ||
            SizeOfTransportName > EaInfo->EaValueLength - HeaderSize )
        {
            AFD_DbgPrint(MIN_TRACE,("Invalid AFD_CREATE_PACKET EA length\n"));
            Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
            IoCompleteRequest( Irp, IO_NO_INCREMENT );
            return STATUS_INVALID_PARAMETER;
        }

        /* The transport the name stands for, opened as the creator and verified. A socket with no transport name
           is made as before and cannot be bound or connected (STATUS_NO_SUCH_DEVICE). */
        if( SizeOfTransportName != 0 )
        {
            Status = AfdResolveTransport(Irp, TransportName, SizeOfTransportName, &Transport, &TransportDevice);
            if( !NT_SUCCESS(Status) )
            {
                AFD_DbgPrint(MIN_TRACE,("Transport name refused (0x%x)\n", Status));
                Irp->IoStatus.Status = Status;
                IoCompleteRequest( Irp, IO_NO_INCREMENT );
                return Status;
            }
        }

        /* A raw socket of a protocol its creator may not use: WSAEACCES, as on Windows. The name looked at is the
           transport's own, so the answer does not depend on the spelling or on a link the caller used. */
        {
            ULONG RawProtocol;

            if( Transport.Buffer &&
                AfdRawTransportProtocol(Transport.Buffer, Transport.Length, &RawProtocol) &&
                !AfdRawAllowed(Irp, IrpSp, RawProtocol) )
            {
                AFD_DbgPrint(MIN_TRACE,("Raw protocol %lu refused\n", RawProtocol));
                ExFreePoolWithTag(Transport.Buffer, TAG_AFD_TRANSPORT_ADDRESS);
                ObDereferenceObject(TransportDevice);
                Irp->IoStatus.Status = STATUS_ACCESS_DENIED;
                IoCompleteRequest( Irp, IO_NO_INCREMENT );
                return STATUS_ACCESS_DENIED;
            }
        }

        AFD_DbgPrint(MID_TRACE,("EaInfo: %p, EaInfoValue: %p\n",
                                EaInfo, EaInfoValue));
    }

    AFD_DbgPrint(MID_TRACE,("About to allocate the new FCB\n"));

    FCB = ExAllocatePoolWithTag(NonPagedPool, sizeof(AFD_FCB), TAG_AFD_FCB);
    if( FCB == NULL ) {
        if (Transport.Buffer)
            ExFreePoolWithTag(Transport.Buffer, TAG_AFD_TRANSPORT_ADDRESS);
        if (TransportDevice)
            ObDereferenceObject(TransportDevice);
        Irp->IoStatus.Status = STATUS_NO_MEMORY;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_NO_MEMORY;
    }

    AFD_DbgPrint(MID_TRACE,("Initializing the new FCB @ %p (FileObject %p Flags %x)\n",
                            FCB, FileObject, ConnectInfo ? ConnectInfo->EndpointFlags : 0));

    RtlZeroMemory( FCB, sizeof( *FCB ) );

    FCB->Flags = ConnectInfo ? ConnectInfo->EndpointFlags : 0;
    FCB->GroupID = ConnectInfo ? ConnectInfo->GroupID : 0;
    FCB->GroupType = 0; /* FIXME */
    FCB->SharedData.State = SOCKET_STATE_CREATED;
    FCB->FileObject = FileObject;
    FCB->DeviceExt = DeviceExt;
    FCB->AddressFile.Handle = INVALID_HANDLE_VALUE;
    FCB->Connection.Handle = INVALID_HANDLE_VALUE;
    FCB->Recv.Size = (FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) ? AfdDatagramReceiveWindowSize :
                                                                 AfdReceiveWindowSize;
    FCB->Send.Size = AfdSendWindowSize;

    /* The process that pays for the socket's nonpaged receive window (a stream socket's) */
    if (!(FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS))
    {
        FCB->OwnerProcess = PsGetCurrentProcess();
        ObReferenceObject(FCB->OwnerProcess);
    }

    InitializeListHead( &FCB->SendGhosts );
    InitializeListHead( &FCB->TransmitHolds );
    KeInitializeMutex( &FCB->Mutex, 0 );
    KeInitializeEvent( &FCB->RelistenIdle, NotificationEvent, TRUE );
    KeInitializeEvent( &FCB->AcceptWorkIdle, NotificationEvent, TRUE );
    KeInitializeEvent( &FCB->InFlightIdle, NotificationEvent, FALSE );

    for( i = 0; i < MAX_FUNCTIONS; i++ ) {
        InitializeListHead( &FCB->PendingIrpList[i] );
    }

    InitializeListHead( &FCB->DatagramList );
    InitializeListHead( &FCB->DatagramSendList );
    InitializeListHead( &FCB->PendingConnections );

    AFD_DbgPrint(MID_TRACE,("%p: Checking command channel\n", FCB));

    if( ConnectInfo ) {
        /* The verified transport: its name and its device object are the socket's from here on */
        FCB->TdiDeviceName = Transport;
        FCB->TdiDeviceObject = TransportDevice;

        AFD_DbgPrint(MID_TRACE,("Success: %s %wZ\n",
                                EaInfo->EaName, &FCB->TdiDeviceName));
    } else {
        AFD_DbgPrint(MID_TRACE,("Success: Control connection\n"));
    }

    FileObject->FsContext = FCB;

    /* It seems that UDP sockets are writable from inception */
    if( FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS ) {
        AFD_DbgPrint(MID_TRACE,("Packet oriented socket\n"));

        /* A datagram socket is always sendable */
        FCB->PollState |= AFD_EVENT_SEND;
        FCB->PollStatus[FD_WRITE_BIT] = STATUS_SUCCESS;
        /* but FD_WRITE is only signalled once the socket is bound */
        FCB->EventSelectDisabled |= AFD_EVENT_SEND;
        PollReeval( FCB->DeviceExt, FCB->FileObject );
    }

    if( !NT_SUCCESS(Status) ) {
        if (FCB->TdiDeviceName.Buffer)
        {
            ExFreePoolWithTag(FCB->TdiDeviceName.Buffer, TAG_AFD_TRANSPORT_ADDRESS);
        }
        if (FCB->TdiDeviceObject)
            ObDereferenceObject(FCB->TdiDeviceObject);
        if (FCB->OwnerProcess)
            ObDereferenceObject(FCB->OwnerProcess);
        ExFreePoolWithTag(FCB, TAG_AFD_FCB);
        FileObject->FsContext = NULL;
    }

    Irp->IoStatus.Status = Status;
    IoCompleteRequest( Irp, IO_NETWORK_INCREMENT );

    return Status;
}

static NTSTATUS NTAPI
AfdCleanupSocket(PDEVICE_OBJECT DeviceObject, PIRP Irp,
                 PIO_STACK_LOCATION IrpSp)
{
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    PLIST_ENTRY CurrentEntry, NextEntry;
    UINT Function;
    PIRP CurrentIrp;

    UNREFERENCED_PARAMETER(DeviceObject);

    if( !SocketAcquireStateLock( FCB ) ) return LostSocket(Irp);

    /* A request that a thread issued before the handle closed can still reach the driver after
       this cleanup; it finds the flag and is cancelled, else it would wait for ever (the file
       object stays referenced by it, so the socket is never closed) */
    FCB->CleanedUp = TRUE;

    /* Closing a stream socket that holds received data nobody read resets the connection instead of ending it
       gracefully, as on Windows: the peer's operations fail with a reset, not after its next send */
    if (AfdRecvUnread(FCB) != 0 &&
        !(FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) &&
        FCB->SharedData.State == SOCKET_STATE_CONNECTED)
        AfdAbortConnection(FCB);

    for (Function = 0; Function < MAX_FUNCTIONS; Function++)
    {
        /* Closing a stream socket aborts its pending receives (STATUS_CONNECTION_ABORTED,
           as Windows does); every other request, and any receive of a datagram socket, is cancelled,
           and so is a receive that shutdown(SD_BOTH) left pending */
        FCB->AbortingReceives = AfdAbortsReceivesOnCleanup(FCB, Function);

        CurrentEntry = FCB->PendingIrpList[Function].Flink;
        while (CurrentEntry != &FCB->PendingIrpList[Function])
        {
           NextEntry = CurrentEntry->Flink;
           CurrentIrp = CONTAINING_RECORD(CurrentEntry, IRP, Tail.Overlay.ListEntry);

           /* The cancel routine will remove the IRP from the list */
           IoCancelIrp(CurrentIrp);

           CurrentEntry = NextEntry;
        }
    }
    FCB->AbortingReceives = FALSE;

    KillSelectsForFCB( FCB->DeviceExt, FileObject, FALSE );

    /* A TransmitFile whose worker is gone (its process ended) */
    AfdCompleteTransmitHolds( FCB );

    AfdHoldCloseForSend( FCB );

    return UnlockAndMaybeComplete(FCB, STATUS_SUCCESS, Irp, 0);
}

static VOID NTAPI
CloseDrainWorker(PVOID Context)
{
    PAFD_FCB FCB = Context;

    /* The last reference: the close request follows, which frees the socket and with it this work item. The item is
     * embedded in the socket and nothing here touches it after the call: the worker thread reads the item again only
     * on its failure paths after a routine returned with APCs disabled, at the wrong IRQL or impersonating */
    ObDereferenceObject(FCB->FileObject);
}

/* How long a closed socket is kept for its send while the transport takes no byte of the window (the peer keeps its
 * window closed and answers the probes with nothing to acknowledge): then the hold ends and the socket is closed as it
 * is without the hold. PROVISIONAL: Windows was measured holding such a socket for at least 15 minutes (it kept the
 * data and delivered all of it when the peer finally read); its own limit is not measured. What protects memory is the
 * limit on the sockets and bytes held in all, below */
#define AFD_CLOSE_HOLD_IDLE_MS (30UL * 60 * 1000)
/* The most sockets, and the most bytes of their windows, that closed sockets hold in all; past it a close gets no hold */
#define AFD_CLOSE_HOLD_MAX_SOCKETS 1000UL
#define AFD_CLOSE_HOLD_MAX_BYTES (64UL * 1024 * 1024)
/* How often the held sockets are looked at for the idle time */
#define AFD_CLOSE_HOLD_SCAN_MS 5000UL

/* AfdCloseHoldLock guards the list, the counts and the timer state, and is a leaf: nothing is taken while it is held.
 * The state lock of a socket is always taken before it */
static KSPIN_LOCK AfdCloseHoldLock;
static LIST_ENTRY AfdCloseHoldList;
static ULONG AfdCloseHoldCount;
static ULONG AfdCloseHoldBytes;
static KTIMER AfdCloseHoldTimer;
static KDPC AfdCloseHoldDpcObject;
static BOOLEAN AfdCloseHoldTimerArmed;
static BOOLEAN AfdCloseHoldScanQueued;
static WORK_QUEUE_ITEM AfdCloseHoldScanItem;
static KEVENT AfdCloseHoldScanIdle;

static ULONG
AfdCloseHoldNowMs(VOID)
{
    return (ULONG)(KeQueryInterruptTime() / 10000);
}

/* Starts the timer while sockets are held and it is not running. The list lock is held */
static VOID
AfdCloseHoldArmTimerLocked(VOID)
{
    LARGE_INTEGER Due;

    if (AfdCloseHoldTimerArmed || IsListEmpty(&AfdCloseHoldList))
        return;

    AfdCloseHoldTimerArmed = TRUE;
    Due.QuadPart = -(LONGLONG)AFD_CLOSE_HOLD_SCAN_MS * 10000;
    KeSetTimer(&AfdCloseHoldTimer, Due, &AfdCloseHoldDpcObject);
}

/* A stream socket that is closed while its send window still holds bytes (a send that cannot wait completes
 * as soon as the window has them) keeps its file object until the transport has taken every byte: closing at
 * once would cancel the send that the transport holds and drop the window, and the peer would get the stream
 * cut short, yet ended in order. The close is not delayed for the caller. The state lock is held */
VOID
AfdHoldCloseForSend(PAFD_FCB FCB)
{
    KIRQL OldIrql;

    if (FCB->CloseDrain ||
        (FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) ||
        FCB->SharedData.State != SOCKET_STATE_CONNECTED ||
        FCB->ConnectionAborted ||
        !FCB->Connection.Object ||
        FCB->Send.BytesUsed == 0)
        return;

    /* closesocket asks for a graceful disconnect before it closes the handle, which sets SendClosed: the end of the
     * stream is held back until the transport has the window (RetryDisconnectCompletion), so that is held for here too.
     * An abortive one drops what is queued, as it should */
    if (FCB->SendClosed && !(FCB->DisconnectPending && !(FCB->DisconnectFlags & TDI_DISCONNECT_ABORT)))
        return;

    /* The hold is only worth taking while a send is at the transport, whose completion ends it: bytes in the window
     * with no send in flight (an earlier hand-over that failed) are handed over now, and no hold if that fails */
    if (!FCB->SendIrp.InFlightRequest)
        AfdKickSendWindow(FCB);

    if (FCB->Send.BytesUsed == 0 || !FCB->SendIrp.InFlightRequest)
        return;

    /* A bound on what closed sockets hold in all: past it the close gets no hold and the tail of the stream is lost
     * as it is without the hold */
    KeAcquireSpinLock(&AfdCloseHoldLock, &OldIrql);
    if (AfdCloseHoldCount >= AFD_CLOSE_HOLD_MAX_SOCKETS ||
        AfdCloseHoldBytes + FCB->Send.BytesUsed > AFD_CLOSE_HOLD_MAX_BYTES)
    {
        KeReleaseSpinLock(&AfdCloseHoldLock, OldIrql);
        return;
    }
    ExInitializeWorkItem(&FCB->CloseDrainItem, CloseDrainWorker, FCB);
    ObReferenceObject(FCB->FileObject);
    FCB->CloseDrain = TRUE;
    FCB->CloseHoldBytes = FCB->Send.BytesUsed;
    FCB->CloseHoldProgress = AfdCloseHoldNowMs();
    InsertTailList(&AfdCloseHoldList, &FCB->CloseHoldEntry);
    AfdCloseHoldCount++;
    AfdCloseHoldBytes += FCB->CloseHoldBytes;
    AfdCloseHoldArmTimerLocked();
    KeReleaseSpinLock(&AfdCloseHoldLock, OldIrql);
}

/* The transport has taken bytes of the window of a held socket (it is the peer's acknowledgements that make room in
 * the transport's queue): the time without progress starts again. The state lock is held */
VOID
AfdCloseHoldProgress(PAFD_FCB FCB)
{
    if (FCB->CloseDrain)
        FCB->CloseHoldProgress = AfdCloseHoldNowMs();
}

/* The transport has taken the whole window, or can take no more of it (the connection failed), or the hold ran out of
 * time. The state lock is held; CloseDrain says it is done once, whichever of these comes first */
VOID
AfdReleaseCloseHold(PAFD_FCB FCB)
{
    KIRQL OldIrql;

    if (!FCB->CloseDrain)
        return;

    FCB->CloseDrain = FALSE;
    KeAcquireSpinLock(&AfdCloseHoldLock, &OldIrql);
    RemoveEntryList(&FCB->CloseHoldEntry);
    AfdCloseHoldCount--;
    AfdCloseHoldBytes -= FCB->CloseHoldBytes;
    KeReleaseSpinLock(&AfdCloseHoldLock, OldIrql);
    ExQueueWorkItem(&FCB->CloseDrainItem, DelayedWorkQueue);
}

/* The work item of the timer: releases the held sockets that the transport has taken no byte of for the time of the
 * bound. The list lock is never held while the state lock of a socket is taken (the state lock comes first
 * everywhere else), so a socket is picked under the list lock, kept alive by a reference of its own, and looked at
 * again under its state lock: a release that ran meanwhile has cleared CloseDrain, and nothing is released twice */
static VOID NTAPI
AfdCloseHoldScan(PVOID Context)
{
    UINT Rounds;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(Context);

    for (Rounds = 0; Rounds < 100000; Rounds++)
    {
        PAFD_FCB Found = NULL;
        PFILE_OBJECT FileObject = NULL;
        PLIST_ENTRY Entry;
        ULONG Now = AfdCloseHoldNowMs();

        KeAcquireSpinLock(&AfdCloseHoldLock, &OldIrql);
        for (Entry = AfdCloseHoldList.Flink; Entry != &AfdCloseHoldList; Entry = Entry->Flink)
        {
            PAFD_FCB FCB = CONTAINING_RECORD(Entry, AFD_FCB, CloseHoldEntry);

            if ((ULONG)(Now - FCB->CloseHoldProgress) >= AFD_CLOSE_HOLD_IDLE_MS)
            {
                /* on the list: the hold's own reference on the file object is there, so the socket is alive */
                Found = FCB;
                FileObject = FCB->FileObject;
                ObReferenceObject(FileObject);
                break;
            }
        }
        KeReleaseSpinLock(&AfdCloseHoldLock, OldIrql);

        if (!Found)
            break;

        if (SocketAcquireStateLock(Found))
        {
            if (Found->CloseDrain && (ULONG)(AfdCloseHoldNowMs() - Found->CloseHoldProgress) >= AFD_CLOSE_HOLD_IDLE_MS)
                AfdReleaseCloseHold(Found);
            SocketStateUnlock(Found);
        }

        /* may be the last reference: the close request runs from here */
        ObDereferenceObject(FileObject);
    }

    KeAcquireSpinLock(&AfdCloseHoldLock, &OldIrql);
    AfdCloseHoldScanQueued = FALSE;
    AfdCloseHoldArmTimerLocked();
    /* under the lock, so that a scan the timer queues next clears the event after this sets it */
    KeSetEvent(&AfdCloseHoldScanIdle, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&AfdCloseHoldLock, OldIrql);
}

static VOID NTAPI
AfdCloseHoldDpc(PKDPC Dpc, PVOID Context, PVOID Arg1, PVOID Arg2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    KeAcquireSpinLockAtDpcLevel(&AfdCloseHoldLock);
    AfdCloseHoldTimerArmed = FALSE;
    if (!AfdCloseHoldScanQueued && !IsListEmpty(&AfdCloseHoldList))
    {
        AfdCloseHoldScanQueued = TRUE;
        KeClearEvent(&AfdCloseHoldScanIdle);
        ExQueueWorkItem(&AfdCloseHoldScanItem, DelayedWorkQueue);
    }
    KeReleaseSpinLockFromDpcLevel(&AfdCloseHoldLock);
}

VOID
AfdCloseHoldInit(VOID)
{
    KeInitializeSpinLock(&AfdCloseHoldLock);
    InitializeListHead(&AfdCloseHoldList);
    KeInitializeTimer(&AfdCloseHoldTimer);
    KeInitializeDpc(&AfdCloseHoldDpcObject, AfdCloseHoldDpc, NULL);
    ExInitializeWorkItem(&AfdCloseHoldScanItem, AfdCloseHoldScan, NULL);
    KeInitializeEvent(&AfdCloseHoldScanIdle, NotificationEvent, TRUE);
}

/* The driver unloads only when no file object of it is left, and a held socket keeps one: the list is empty here.
 * What is left to do is to stop the timer and wait for a scan that is running */
VOID
AfdCloseHoldShutdown(VOID)
{
    KeCancelTimer(&AfdCloseHoldTimer);
    KeFlushQueuedDpcs();
    KeWaitForSingleObject(&AfdCloseHoldScanIdle, Executive, KernelMode, FALSE, NULL);
}

/* Called with the state lock held. A cancel does not dequeue a request the
 * transport already took and completes from a work item, and a worker or a
 * completion may issue a request after the first cancel; their completions
 * still use the FCB. Every unlock of the closed socket wakes the wait */
static VOID
WaitForInFlightRequests(PAFD_FCB FCB, PAFD_IN_FLIGHT_REQUEST *InFlightRequest)
{
    UINT i;

    while (AfdHasInFlightRequest(FCB))
    {
        for (i = 0; i < IN_FLIGHT_REQUESTS; i++)
        {
            if (InFlightRequest[i]->InFlightRequest)
                IoCancelIrp(InFlightRequest[i]->InFlightRequest);
        }
        AfdCancelDatagramSends(FCB);

        if (!AfdHasInFlightRequest(FCB))
            break;

        /* Not SocketStateUnlock, which would wake this wait at once */
        KeClearEvent(&FCB->InFlightIdle);
        KeReleaseMutex(&FCB->Mutex, FALSE);
        KeWaitForSingleObject(&FCB->InFlightIdle, Executive, KernelMode, FALSE, NULL);
        SocketAcquireStateLock(FCB);
    }
}

static NTSTATUS NTAPI
AfdCloseSocket(PDEVICE_OBJECT DeviceObject, PIRP Irp,
               PIO_STACK_LOCATION IrpSp)
{
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    UINT i;
    PAFD_IN_FLIGHT_REQUEST InFlightRequest[IN_FLIGHT_REQUESTS];
    PAFD_TDI_OBJECT_QELT Qelt;
    PLIST_ENTRY QeltEntry;


    AFD_DbgPrint(MID_TRACE,("AfdClose(DeviceObject %p Irp %p)\n",
                            DeviceObject, Irp));

    if( !SocketAcquireStateLock( FCB ) ) return STATUS_FILE_CLOSED;

    FCB->SharedData.State = SOCKET_STATE_CLOSED;

    InFlightRequest[0] = &FCB->ListenIrp;
    InFlightRequest[1] = &FCB->ReceiveIrp;
    InFlightRequest[2] = &FCB->SendIrp;
    InFlightRequest[3] = &FCB->ConnectIrp;
    InFlightRequest[4] = &FCB->DisconnectIrp;
    InFlightRequest[5] = &FCB->OobIrp;

    /* Cancel our pending requests */
    for( i = 0; i < IN_FLIGHT_REQUESTS; i++ ) {
        if( InFlightRequest[i]->InFlightRequest ) {
            AFD_DbgPrint(MID_TRACE,("Cancelling in flight irp %u (%p)\n",
                                    i, InFlightRequest[i]->InFlightRequest));
            IoCancelIrp(InFlightRequest[i]->InFlightRequest);
        }
    }

    /* The slot above names only the last datagram sent */
    AfdCancelDatagramSends(FCB);

    KillSelectsForFCB( FCB->DeviceExt, FileObject, FALSE );

    ASSERT(IsListEmpty(&FCB->PendingIrpList[FUNCTION_CONNECT]));
    ASSERT(IsListEmpty(&FCB->PendingIrpList[FUNCTION_CONNECTEX]));
    ASSERT(IsListEmpty(&FCB->PendingIrpList[FUNCTION_SEND]));
    ASSERT(IsListEmpty(&FCB->PendingIrpList[FUNCTION_RECV]));
    ASSERT(IsListEmpty(&FCB->PendingIrpList[FUNCTION_PREACCEPT]));
    ASSERT(IsListEmpty(&FCB->PendingIrpList[FUNCTION_DISCONNECT]));

    while (!IsListEmpty(&FCB->PendingConnections))
    {
        QeltEntry = RemoveHeadList(&FCB->PendingConnections);
        Qelt = CONTAINING_RECORD(QeltEntry, AFD_TDI_OBJECT_QELT, ListEntry);

        /* We have to close all pending connections or the listen won't get closed */
        TdiDisassociateAddressFile(Qelt->Object.Object);
        ObDereferenceObject(Qelt->Object.Object);
        ZwClose(Qelt->Object.Handle);

        FreeQueuedConnection(Qelt);
    }

    SocketStateUnlock( FCB );

    /* No relisten is queued once the socket is closed; wait for one already queued */
    if (FCB->RelistenWorkItem)
        KeWaitForSingleObject(&FCB->RelistenIdle, Executive, KernelMode, FALSE, NULL);

    /* Likewise for the AcceptEx work item */
    if (FCB->AcceptWorkItem)
        KeWaitForSingleObject(&FCB->AcceptWorkIdle, Executive, KernelMode, FALSE, NULL);

    /* Taking the lock waits for the worker */
    SocketAcquireStateLock(FCB);
    WaitForInFlightRequests(FCB, InFlightRequest);
    FreeListenConnectionInfo(FCB);

    /* Datagrams that arrived and were never read. A socket whose queue is full has no
       receive in flight, so nothing else would free them */
    while (!IsListEmpty(&FCB->DatagramList))
    {
        PAFD_STORED_DATAGRAM DatagramRecv =
            CONTAINING_RECORD(RemoveHeadList(&FCB->DatagramList), AFD_STORED_DATAGRAM, ListEntry);

        if (DatagramRecv->Address)
            ExFreePoolWithTag(DatagramRecv->Address, TAG_AFD_TRANSPORT_ADDRESS);
        ExFreePoolWithTag(DatagramRecv, TAG_AFD_STORED_DATAGRAM);
    }
    SocketStateUnlock(FCB);

    if (FCB->RelistenWorkItem)
        IoFreeWorkItem(FCB->RelistenWorkItem);

    if (FCB->AcceptWorkItem)
        IoFreeWorkItem(FCB->AcceptWorkItem);

    if( FCB->EventSelect )
        ObDereferenceObject( FCB->EventSelect );

    if (FCB->Context)
        ExFreePoolWithTag(FCB->Context, TAG_AFD_SOCKET_CONTEXT);

    if (FCB->Recv.Window)
        AfdFreeRecvWindow(FCB->Recv.Window, FCB->Recv.Size, FCB->Recv.NonPaged, FCB->Recv.QuotaProcess);

    AfdOobFree(FCB);

    if (FCB->OwnerProcess)
        ObDereferenceObject(FCB->OwnerProcess);

    if (FCB->RecvRelaunchWorkItem)
        IoFreeWorkItem(FCB->RecvRelaunchWorkItem);

    AfdFreeSendGhosts(FCB);

    if (FCB->Send.Window)
        ExFreePoolWithTag(FCB->Send.Window, TAG_AFD_DATA_BUFFER);

    if (FCB->AddressFrom)
        ExFreePoolWithTag(FCB->AddressFrom, TAG_AFD_TDI_CONNECTION_INFORMATION);

    if (FCB->ConnectCallInfo)
        ExFreePoolWithTag(FCB->ConnectCallInfo, TAG_AFD_TDI_CONNECTION_INFORMATION);

    if (FCB->ConnectReturnInfo)
        ExFreePoolWithTag(FCB->ConnectReturnInfo, TAG_AFD_TDI_CONNECTION_INFORMATION);

    if (FCB->ConnectData)
        ExFreePoolWithTag(FCB->ConnectData, TAG_AFD_CONNECT_DATA);

    if (FCB->DisconnectData)
        ExFreePoolWithTag(FCB->DisconnectData, TAG_AFD_DISCONNECT_DATA);

    if (FCB->ConnectOptions)
        ExFreePoolWithTag(FCB->ConnectOptions, TAG_AFD_CONNECT_OPTIONS);

    if (FCB->DisconnectOptions)
        ExFreePoolWithTag(FCB->DisconnectOptions, TAG_AFD_DISCONNECT_OPTIONS);

    if (FCB->LocalAddress)
        ExFreePoolWithTag(FCB->LocalAddress, TAG_AFD_TRANSPORT_ADDRESS);

    if (FCB->RemoteAddress)
        ExFreePoolWithTag(FCB->RemoteAddress, TAG_AFD_TRANSPORT_ADDRESS);

    if (FCB->OnConnectSendBuffer)
        ExFreePoolWithTag(FCB->OnConnectSendBuffer, TAG_AFD_SUPER_CONNECT_BUFFER);

    if( FCB->Connection.Object )
    {
        TdiDisassociateAddressFile(FCB->Connection.Object);
        ObDereferenceObject(FCB->Connection.Object);
    }

    if( FCB->AddressFile.Object )
        ObDereferenceObject(FCB->AddressFile.Object);

    if( FCB->AddressFile.Handle != INVALID_HANDLE_VALUE )
    {
        if (ZwClose(FCB->AddressFile.Handle) == STATUS_INVALID_HANDLE)
        {
            DbgPrint("INVALID ADDRESS FILE HANDLE VALUE: %p %p\n", FCB->AddressFile.Handle, FCB->AddressFile.Object);
        }
    }

    if( FCB->Connection.Handle != INVALID_HANDLE_VALUE )
    {
        if (ZwClose(FCB->Connection.Handle) == STATUS_INVALID_HANDLE)
        {
            DbgPrint("INVALID CONNECTION HANDLE VALUE: %p %p\n", FCB->Connection.Handle, FCB->Connection.Object);
        }
    }

    if (FCB->TdiDeviceName.Buffer)
    {
        ExFreePoolWithTag(FCB->TdiDeviceName.Buffer, TAG_AFD_TRANSPORT_ADDRESS);
    }
    if (FCB->TdiDeviceObject)
        ObDereferenceObject(FCB->TdiDeviceObject);

    ExFreePoolWithTag(FCB, TAG_AFD_FCB);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NETWORK_INCREMENT);

    AFD_DbgPrint(MID_TRACE, ("Returning success.\n"));

    return STATUS_SUCCESS;
}

static IO_COMPLETION_ROUTINE DisconnectComplete;
static
NTSTATUS
NTAPI
DisconnectComplete(PDEVICE_OBJECT DeviceObject,
                   PIRP Irp,
                   PVOID Context)
{
    PAFD_FCB FCB = Context;
    PIRP CurrentIrp;
    PLIST_ENTRY CurrentEntry;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!SocketAcquireStateLock(FCB))
        return STATUS_FILE_CLOSED;

    ASSERT(FCB->DisconnectIrp.InFlightRequest == Irp);
    FCB->DisconnectIrp.InFlightRequest = NULL;

    ASSERT(FCB->DisconnectPending);
    ASSERT((IsListEmpty(&FCB->PendingIrpList[FUNCTION_SEND]) && !FCB->SendIrp.InFlightRequest) ||
           (FCB->DisconnectFlags & TDI_DISCONNECT_ABORT));

    if (NT_SUCCESS(Irp->IoStatus.Status) && (FCB->DisconnectFlags & TDI_DISCONNECT_RELEASE))
    {
        /* The return info reports OptionsLength = sizeof(ULONG) with no
           Options buffer (TdiBuildConnectionInfo) and the transport does not
           fill it in: copy only what has a source */
        FCB->FilledDisconnectData = 0;
        if (FCB->ConnectReturnInfo && FCB->ConnectReturnInfo->UserData)
            FCB->FilledDisconnectData = MIN(FCB->DisconnectDataSize, FCB->ConnectReturnInfo->UserDataLength);
        if (FCB->FilledDisconnectData)
        {
            RtlCopyMemory(FCB->DisconnectData,
                          FCB->ConnectReturnInfo->UserData,
                          FCB->FilledDisconnectData);
        }

        FCB->FilledDisconnectOptions = 0;
        if (FCB->ConnectReturnInfo && FCB->ConnectReturnInfo->Options)
            FCB->FilledDisconnectOptions = MIN(FCB->DisconnectOptionsSize, FCB->ConnectReturnInfo->OptionsLength);
        if (FCB->FilledDisconnectOptions)
        {
            RtlCopyMemory(FCB->DisconnectOptions,
                          FCB->ConnectReturnInfo->Options,
                          FCB->FilledDisconnectOptions);
        }
    }

    FCB->DisconnectPending = FALSE;

    while (!IsListEmpty(&FCB->PendingIrpList[FUNCTION_DISCONNECT]))
    {
        CurrentEntry = RemoveHeadList(&FCB->PendingIrpList[FUNCTION_DISCONNECT]);
        CurrentIrp = CONTAINING_RECORD(CurrentEntry, IRP, Tail.Overlay.ListEntry);
        CurrentIrp->IoStatus.Status = FCB->ConnectionAborted ? STATUS_SUCCESS : Irp->IoStatus.Status;
        CurrentIrp->IoStatus.Information = 0;
        UnlockRequest(CurrentIrp, IoGetCurrentIrpStackLocation(CurrentIrp));
        AfdClearCancelRoutine(CurrentIrp);
        IoCompleteRequest(CurrentIrp, IO_NETWORK_INCREMENT );
    }

    if (FCB->ConnectionAborted)
    {
        /* The state was set when the connection was aborted (AfdAbortConnection) */
    }
    else if (!(FCB->DisconnectFlags & TDI_DISCONNECT_RELEASE))
    {
        /* Signal complete connection closure immediately */
        FCB->PollState |= AFD_EVENT_ABORT;
        FCB->PollStatus[FD_CLOSE_BIT] = Irp->IoStatus.Status;
        FCB->LastReceiveStatus = STATUS_FILE_CLOSED;
        PollReeval(FCB->DeviceExt, FCB->FileObject);
    }

    SocketStateUnlock(FCB);

    return Irp->IoStatus.Status;
}

static
NTSTATUS
DoDisconnect(PAFD_FCB FCB)
{
    NTSTATUS Status;

    ASSERT(FCB->DisconnectPending);
    ASSERT((IsListEmpty(&FCB->PendingIrpList[FUNCTION_SEND]) && !FCB->SendIrp.InFlightRequest) ||
           (FCB->DisconnectFlags & TDI_DISCONNECT_ABORT));

    if (FCB->DisconnectIrp.InFlightRequest)
    {
        return STATUS_PENDING;
    }

    FCB->ConnectCallInfo->UserData = FCB->DisconnectData;
    FCB->ConnectCallInfo->UserDataLength = FCB->DisconnectDataSize;
    FCB->ConnectCallInfo->Options = FCB->DisconnectOptions;
    FCB->ConnectCallInfo->OptionsLength = FCB->DisconnectOptionsSize;

    Status = TdiDisconnect(&FCB->DisconnectIrp.InFlightRequest,
                           FCB->Connection.Object,
                           &FCB->DisconnectTimeout,
                           FCB->DisconnectFlags,
                           DisconnectComplete,
                           FCB,
                           FCB->ConnectCallInfo,
                           FCB->ConnectReturnInfo);
    if (Status != STATUS_PENDING)
    {
        FCB->DisconnectPending = FALSE;
    }

    return Status;
}

VOID
RetryDisconnectCompletion(PAFD_FCB FCB)
{
    ASSERT(FCB->RemoteAddress);

    if (IsListEmpty(&FCB->PendingIrpList[FUNCTION_SEND]) && !FCB->SendIrp.InFlightRequest && FCB->DisconnectPending)
    {
        /* Sends are done; fire off a TDI_DISCONNECT request */
        DoDisconnect(FCB);
    }
}

/* The state of a connection that shutdown(SD_RECEIVE) reset because data was unread or arrived with no
 * receive pending: Windows fails every later operation of the socket with WSAECONNABORTED and reports
 * the socket readable and writable (the operations fail at once) and FD_CLOSE with the same error.
 * The state lock is held. */
static VOID
AfdMarkConnectionAborted(PAFD_FCB FCB, BOOLEAN Unread)
{
    FCB->ConnectionAborted = TRUE;
    FCB->ReceiveShutdown = FALSE;
    FCB->ShutdownBoth = FALSE;
    FCB->TdiReceiveClosed = TRUE;
    FCB->SendClosed = TRUE;
    FCB->Recv.Content = 0;
    FCB->Recv.BytesUsed = 0;
    AfdOobDiscardInline(FCB);
    FCB->LastReceiveStatus = STATUS_CONNECTION_ABORTED;
    FCB->PollState &= ~AFD_EVENT_RECEIVE;
    FCB->PollState |= AFD_EVENT_ABORT | AFD_EVENT_SEND;
    /* data that was queued still signals FD_READ, as on Windows (data that arrives later does not) */
    if (Unread)
    {
        FCB->PollState |= AFD_EVENT_RECEIVE;
        FCB->PollStatus[FD_READ_BIT] = STATUS_SUCCESS;
    }
    FCB->PollStatus[FD_CLOSE_BIT] = STATUS_CONNECTION_ABORTED;
    FCB->PollStatus[FD_WRITE_BIT] = STATUS_SUCCESS;
    PollReeval(FCB->DeviceExt, FCB->FileObject);

    /* An aborted connection delivers nothing more: a closed socket that waits for the transport to take its window
     * is let go (the send in flight ends with the reset, and the close cancels it as it always did) */
    AfdReleaseCloseHold(FCB);
}

/* Aborts the connection of a stream socket whose receive direction was shut down by shutdown(SD_RECEIVE)
 * when data arrives: an RST goes to the peer and the socket fails as AfdMarkConnectionAborted says.
 * The state lock is held. */
VOID
AfdAbortConnection(PAFD_FCB FCB)
{
    if (FCB->ConnectionAborted ||
        (FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) ||
        FCB->SharedData.State != SOCKET_STATE_CONNECTED ||
        !FCB->ConnectCallInfo ||
        !FCB->Connection.Object)
        return;

    AfdMarkConnectionAborted(FCB, FALSE);

    /* A graceful disconnect that the transport is working on ends by itself */
    if (FCB->DisconnectIrp.InFlightRequest)
        return;

    FCB->DisconnectFlags = TDI_DISCONNECT_ABORT;
    FCB->DisconnectTimeout.QuadPart = -1000000LL;
    FCB->DisconnectPending = TRUE;
    DoDisconnect(FCB);
}

/* A stream socket whose peer ended the connection gracefully (its receive request is done: nothing is outstanding)
 * learns of a later reset only by asking the transport. Windows resets the connection of a peer that has closed
 * when more data reaches it: the sender's operations then fail with WSAECONNABORTED, the data it did not read is
 * lost and FD_CLOSE comes again with that error. Asked by the operations that would otherwise go on as if the
 * connection lived. A reset that answered nothing of ours leaves the data and the end to the reader, as on Windows
 * (measured on Windows 10 22H2), until a send or a shutdown of the send direction (Sending) finds it: the send
 * fails and the data is lost. For these the end may still be in the transport, behind data that the full window
 * has no room for; a receive that is under way means there is none. Returns STATUS_CONNECTION_RESET,
 * STATUS_GRACEFUL_DISCONNECT for the reset that left the data (Sending only), or STATUS_SUCCESS. The state lock is
 * held. */
static
NTSTATUS
AfdFindPeerReset(PAFD_FCB FCB, BOOLEAN Sending)
{
    NTSTATUS Status;

    if (FCB->ConnectionAborted ||
        (FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) ||
        FCB->SharedData.State != SOCKET_STATE_CONNECTED ||
        !FCB->Connection.Object ||
        (!FCB->TdiReceiveClosed && (!Sending || FCB->ReceiveIrp.InFlightRequest)) ||
        FCB->LocalReceiveShutdown ||
        FCB->LastReceiveStatus != STATUS_SUCCESS)
        return STATUS_SUCCESS;

    Status = AfdQueryConnectionStatus(FCB->Connection.Object);
    if ((Status == STATUS_CONNECTION_RESET && FCB->TdiReceiveClosed) ||
        (Status == STATUS_GRACEFUL_DISCONNECT && Sending))
        return Status;
    return STATUS_SUCCESS;
}

VOID
AfdCheckPeerReset(PAFD_FCB FCB, BOOLEAN Sending)
{
    if (AfdFindPeerReset(FCB, Sending) != STATUS_SUCCESS)
        AfdMarkConnectionAborted(FCB, FALSE);
}

static NTSTATUS NTAPI
AfdDisconnect(PDEVICE_OBJECT DeviceObject, PIRP Irp,
              PIO_STACK_LOCATION IrpSp) {
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    PAFD_DISCONNECT_INFO DisReq;
    NTSTATUS Status = STATUS_SUCCESS;
    USHORT Flags;
    PLIST_ENTRY CurrentEntry;
    PIRP CurrentIrp;
    BOOLEAN AbortConnection = FALSE;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!SocketAcquireStateLock(FCB)) return LostSocket(Irp);

    if (!AfdRequestLengthValid(Irp, IrpSp, sizeof(AFD_DISCONNECT_INFO)))
        return UnlockAndMaybeComplete( FCB, STATUS_INVALID_PARAMETER,
                                       Irp, 0 );

    if (!(DisReq = LockRequest(Irp, IrpSp, FALSE, NULL)))
        return UnlockAndMaybeComplete( FCB, STATUS_NO_MEMORY,
                                       Irp, 0 );

    /* shutdown(SD_SEND) that finds a reset which came after the peer's end fails, and the data is lost, as on Windows */
    if ((DisReq->DisconnectType & AFD_DISCONNECT_SEND) &&
        !(DisReq->DisconnectType & (AFD_DISCONNECT_RECV | AFD_DISCONNECT_ABORT | AFD_DISCONNECT_CLOSE)) &&
        AfdFindPeerReset(FCB, TRUE) == STATUS_GRACEFUL_DISCONNECT)
    {
        AfdMarkConnectionAborted(FCB, FALSE);
        return UnlockAndMaybeComplete( FCB, STATUS_CONNECTION_RESET, Irp, 0 );
    }

    /* The connection is reset already (see AfdAbortConnection): a shutdown succeeds and does nothing */
    if (FCB->ConnectionAborted)
        return UnlockAndMaybeComplete( FCB, STATUS_SUCCESS, Irp, 0 );

    /* Send direction only */
    if ((DisReq->DisconnectType & AFD_DISCONNECT_SEND) &&
        !(DisReq->DisconnectType & AFD_DISCONNECT_RECV))
    {
        /* Perform a controlled disconnect */
        Flags = TDI_DISCONNECT_RELEASE;

        /* Closing the socket (not shutdown(SD_SEND)) with received data that nobody read resets the connection
           instead of ending it, as on Windows: the peer's operations fail with a reset at once */
        if ((DisReq->DisconnectType & AFD_DISCONNECT_CLOSE) &&
            !(FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) &&
            FCB->SharedData.State == SOCKET_STATE_CONNECTED &&
            FCB->ConnectCallInfo &&
            !FCB->TdiReceiveClosed &&
            AfdRecvUnread(FCB) != 0)
        {
            AfdMarkConnectionAborted(FCB, TRUE);
            Flags = TDI_DISCONNECT_ABORT;
        }
    }
    /* Receive direction or both */
    else
    {
        if (!(DisReq->DisconnectType & AFD_DISCONNECT_ABORT) &&
            !IsListEmpty(&FCB->PendingIrpList[FUNCTION_RECV]))
        {
            /* Receives are pending: Windows leaves them pending (they complete with data that
               arrives later, with the end or the reset of the connection, with a cancel or at
               the close), and the shutdown takes effect when none is left */
            FCB->ReceiveShutdown = TRUE;
            FCB->ShutdownBoth = (DisReq->DisconnectType & AFD_DISCONNECT_SEND) != 0;
        }
        else
        {
            /* Unread data at shutdown(SD_RECEIVE) of a live stream connection resets it, as on Windows */
            AbortConnection = !(DisReq->DisconnectType & AFD_DISCONNECT_ABORT) &&
                              !(FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS) &&
                              FCB->SharedData.State == SOCKET_STATE_CONNECTED &&
                              FCB->ConnectCallInfo &&
                              !FCB->TdiReceiveClosed &&
                              AfdRecvUnread(FCB) != 0;

            /* Mark that we can't issue another receive request */
            FCB->TdiReceiveClosed = TRUE;
            if (!(DisReq->DisconnectType & AFD_DISCONNECT_ABORT))
                FCB->LocalReceiveShutdown = TRUE;

            /* An abortive close of a stream socket aborts the receives that are pending (the
               cancel of the transport's receive below would complete them as cancelled) */
            if ((DisReq->DisconnectType & AFD_DISCONNECT_ABORT) &&
                !(FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS))
                AfdAbortPendingReceives(FCB);

            /* Try to cancel a pending TDI receive IRP if there was one in progress. Not the one of a
               stream socket that is not aborted: its cancel breaks the sends of the socket, and what
               it receives is discarded as the receive of a closed socket */
            if (FCB->ReceiveIrp.InFlightRequest &&
                ((DisReq->DisconnectType & AFD_DISCONNECT_ABORT) ||
                 (FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS)))
                IoCancelIrp(FCB->ReceiveIrp.InFlightRequest);

            /* Discard any pending data */
            FCB->Recv.Content = 0;
            FCB->Recv.BytesUsed = 0;
            AfdOobDiscardInline(FCB);

            /* Set a successful receive status to indicate a shutdown on overread */
            FCB->LastReceiveStatus = STATUS_SUCCESS;

            /* Clear the receive event */
            FCB->PollState &= ~AFD_EVENT_RECEIVE;

            if (AbortConnection)
                AfdMarkConnectionAborted(FCB, TRUE);
        }

        /* Receive direction only */
        if ((DisReq->DisconnectType & AFD_DISCONNECT_RECV) &&
            !(DisReq->DisconnectType & (AFD_DISCONNECT_SEND | AFD_DISCONNECT_ABORT)) &&
            !AbortConnection)
        {
            /* No need to tell the transport driver for receive direction only */
            return UnlockAndMaybeComplete( FCB, STATUS_SUCCESS, Irp, 0 );
        }
        else if (AbortConnection ||
                 (DisReq->DisconnectType & AFD_DISCONNECT_ABORT) ||
                 (FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS))
        {
            /* Perform an abortive disconnect */
            Flags = TDI_DISCONNECT_ABORT;
        }
        else
        {
            /* Both directions: the send direction still closes gracefully */
            Flags = TDI_DISCONNECT_RELEASE;
        }
    }

    if (!(FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS))
    {
        if (!FCB->ConnectCallInfo)
        {
            AFD_DbgPrint(MIN_TRACE,("Invalid parameter\n"));
            return UnlockAndMaybeComplete( FCB, STATUS_INVALID_PARAMETER,
                                           Irp, 0 );
        }

        if (FCB->DisconnectPending)
        {
            if (FCB->DisconnectIrp.InFlightRequest)
            {
                IoCancelIrp(FCB->DisconnectIrp.InFlightRequest);
                ASSERT(!FCB->DisconnectIrp.InFlightRequest);
            }
            else
            {
                while (!IsListEmpty(&FCB->PendingIrpList[FUNCTION_DISCONNECT]))
                {
                    CurrentEntry = RemoveHeadList(&FCB->PendingIrpList[FUNCTION_DISCONNECT]);
                    CurrentIrp = CONTAINING_RECORD(CurrentEntry, IRP, Tail.Overlay.ListEntry);
                    CurrentIrp->IoStatus.Status = STATUS_CANCELLED;
                    CurrentIrp->IoStatus.Information = 0;
                    UnlockRequest(CurrentIrp, IoGetCurrentIrpStackLocation(CurrentIrp));
                    AfdClearCancelRoutine(CurrentIrp);
                    IoCompleteRequest(CurrentIrp, IO_NETWORK_INCREMENT );
                }
            }
        }

        FCB->DisconnectFlags = Flags;
        FCB->DisconnectTimeout = DisReq->Timeout;
        FCB->DisconnectPending = TRUE;
        FCB->SendClosed = TRUE;
        FCB->PollState &= ~AFD_EVENT_SEND;
        /* a reset connection stays writable: the send fails at once */
        if (FCB->ConnectionAborted)
            FCB->PollState |= AFD_EVENT_SEND;

        /* A graceful shutdown while data is still waiting to be sent (the peer's window is closed, say) returns
         * at once, as on Windows: the end of the stream goes out after the data (RetryDisconnectCompletion,
         * when the transport has taken it all) and the request is not kept for it */
        if (!(FCB->DisconnectFlags & TDI_DISCONNECT_ABORT) &&
            (!IsListEmpty(&FCB->PendingIrpList[FUNCTION_SEND]) || FCB->SendIrp.InFlightRequest))
        {
            Status = STATUS_SUCCESS;
        }
        else
            Status = QueueUserModeIrp(FCB, Irp, FUNCTION_DISCONNECT);

        if (Status == STATUS_PENDING)
        {
            if ((IsListEmpty(&FCB->PendingIrpList[FUNCTION_SEND]) && !FCB->SendIrp.InFlightRequest) ||
                (FCB->DisconnectFlags & TDI_DISCONNECT_ABORT))
            {
                /* Go ahead and execute the disconnect because we're ready for it */
                Status = DoDisconnect(FCB);
            }

            if (Status != STATUS_PENDING)
                RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
        }

        if (Status == STATUS_PENDING)
        {
            SocketStateUnlock(FCB);

            return Status;
        }
    }
    else
    {
        if (!(Flags & TDI_DISCONNECT_RELEASE))
        {
            if (!FCB->RemoteAddress)
            {
                AFD_DbgPrint(MIN_TRACE,("Invalid parameter\n"));
                return UnlockAndMaybeComplete(FCB, STATUS_INVALID_PARAMETER, Irp, 0);
            }

            ExFreePoolWithTag(FCB->RemoteAddress, TAG_AFD_TRANSPORT_ADDRESS);

            FCB->RemoteAddress = NULL;
        }

        FCB->PollState &= ~AFD_EVENT_SEND;
        FCB->SendClosed = TRUE;
    }

    return UnlockAndMaybeComplete( FCB, Status, Irp, 0 );
}

NTSTATUS
AfdQueryFsDeviceInfo(PDEVICE_OBJECT DeviceObject, PFILE_FS_DEVICE_INFORMATION Buffer, PULONG Length)
{
    if (*Length >= sizeof(FILE_FS_DEVICE_INFORMATION))
    {
        Buffer->Characteristics = FILE_DEVICE_ALLOW_APPCONTAINER_TRAVERSAL;
        Buffer->DeviceType = FILE_DEVICE_NAMED_PIPE;

        *Length -= sizeof(FILE_FS_DEVICE_INFORMATION);

        return STATUS_SUCCESS;
    }
    else
    {
        ASSERT(*Length >= sizeof(FILE_FS_DEVICE_INFORMATION));
        return STATUS_INFO_LENGTH_MISMATCH;
    }
}

static NTSTATUS NTAPI
AfdQueryVolumeInformation(PDEVICE_OBJECT DeviceObject, PIRP Irp, PIO_STACK_LOCATION IrpSp)
{
    FS_INFORMATION_CLASS InfoClass;
    PVOID Buffer;
    ULONG Length;
    NTSTATUS Status = STATUS_INVALID_INFO_CLASS;

    Buffer = Irp->AssociatedIrp.SystemBuffer;
    Length = IrpSp->Parameters.QueryVolume.Length;
    InfoClass = IrpSp->Parameters.QueryVolume.FsInformationClass;

    switch (InfoClass)
    {
    case FileFsDeviceInformation:
        Status = AfdQueryFsDeviceInfo(DeviceObject, Buffer, &Length);
        break;
    default:
        break;
    }

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = IrpSp->Parameters.QueryVolume.Length - Length;
    IoCompleteRequest(Irp, IO_NETWORK_INCREMENT);

    return Status;
}

static DRIVER_DISPATCH AfdDispatch;
static NTSTATUS NTAPI
AfdDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = STATUS_NOT_IMPLEMENTED;
#if DBG
    PFILE_OBJECT FileObject = IrpSp->FileObject;
#endif

    AFD_DbgPrint(MID_TRACE,("AfdDispatch: %u\n", IrpSp->MajorFunction));
    if( IrpSp->MajorFunction != IRP_MJ_CREATE) {
        AFD_DbgPrint(MID_TRACE,("FO %p, IrpSp->FO %p\n",
                                FileObject, IrpSp->FileObject));
        ASSERT(FileObject == IrpSp->FileObject);
    }

    Irp->IoStatus.Information = 0;

    switch(IrpSp->MajorFunction)
    {
        /* opening and closing handles to the device */
    case IRP_MJ_CREATE:
        /* Mostly borrowed from the named pipe file system */
        return AfdCreateSocket(DeviceObject, Irp, IrpSp);

    case IRP_MJ_CLOSE:
        /* Ditto the borrowing */
        return AfdCloseSocket(DeviceObject, Irp, IrpSp);

    case IRP_MJ_CLEANUP:
        return AfdCleanupSocket(DeviceObject, Irp, IrpSp);

    /* write data */
    case IRP_MJ_WRITE:
        return AfdConnectedSocketWriteData( DeviceObject, Irp, IrpSp, TRUE );

    /* read data */
    case IRP_MJ_READ:
        return AfdConnectedSocketReadData( DeviceObject, Irp, IrpSp, TRUE );

    /* query volume info */
    case IRP_MJ_QUERY_VOLUME_INFORMATION:
        return AfdQueryVolumeInformation(DeviceObject, Irp, IrpSp);

    case IRP_MJ_DEVICE_CONTROL:
    {
        switch( IrpSp->Parameters.DeviceIoControl.IoControlCode ) {
        case IOCTL_AFD_BIND:
            return AfdBindSocket( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_CONNECT:
            return AfdStreamSocketConnect( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_SUPER_CONNECT:
            return AfdStreamSocketSuperConnect(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_START_LISTEN:
            return AfdListenSocket( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_RECV:
            return AfdConnectedSocketReadData( DeviceObject, Irp, IrpSp,
                                               FALSE );

        case IOCTL_AFD_SELECT:
            return AfdSelect( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_EVENT_SELECT:
            return AfdEventSelect( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_ENUM_NETWORK_EVENTS:
            return AfdEnumEvents( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_RECV_DATAGRAM:
            return AfdPacketSocketReadData( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_SEND:
            return AfdConnectedSocketWriteData( DeviceObject, Irp, IrpSp,
                                                FALSE );

        case IOCTL_AFD_SEND_DATAGRAM:
            return AfdPacketSocketWriteData( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_GET_INFO:
            return AfdGetInfo( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_SET_INFO:
            return AfdSetInfo( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_GET_CONTEXT_SIZE:
            return AfdGetContextSize( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_GET_CONTEXT:
            return AfdGetContext( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_SET_CONTEXT:
            return AfdSetContext( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_WAIT_FOR_LISTEN:
            return AfdWaitForListen( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_ADDRCHANGE_WAIT:
            return AfdAddrChangeWait( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_ADDRCHANGE_COMPLETE:
            return AfdAddrChangeComplete( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_TRANSMIT_HOLD:
            return AfdTransmitHold( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_TRANSMIT_COMPLETE:
            return AfdTransmitComplete( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_ACCEPT:
            return AfdAccept( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_SUPER_ACCEPT:
            return AfdSuperAccept( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_DISCONNECT:
            return AfdDisconnect( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_GET_SOCK_NAME:
            return AfdGetSockName( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_GET_PEER_NAME:
            return AfdGetPeerName( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_GET_CONNECT_DATA:
            return AfdGetConnectData(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_SET_CONNECT_DATA:
            return AfdSetConnectData(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_SET_DISCONNECT_DATA:
            return AfdSetDisconnectData(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_GET_DISCONNECT_DATA:
            return AfdGetDisconnectData(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_SET_CONNECT_DATA_SIZE:
            return AfdSetConnectDataSize(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_SET_DISCONNECT_DATA_SIZE:
            return AfdSetDisconnectDataSize(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_SET_CONNECT_OPTIONS:
            return AfdSetConnectOptions(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_SET_DISCONNECT_OPTIONS:
            return AfdSetDisconnectOptions(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_GET_CONNECT_OPTIONS:
            return AfdGetConnectOptions(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_GET_DISCONNECT_OPTIONS:
            return AfdGetDisconnectOptions(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_SET_CONNECT_OPTIONS_SIZE:
            return AfdSetConnectOptionsSize(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_SET_DISCONNECT_OPTIONS_SIZE:
            return AfdSetDisconnectOptionsSize(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_GET_TDI_HANDLES:
            return AfdGetTdiHandles(DeviceObject, Irp, IrpSp);

        case IOCTL_AFD_DEFER_ACCEPT:
            return AfdDeferAccept( DeviceObject, Irp, IrpSp );

        case IOCTL_AFD_GET_PENDING_CONNECT_DATA:
            DbgPrint("IOCTL_AFD_GET_PENDING_CONNECT_DATA is UNIMPLEMENTED!\n");
            break;

        case IOCTL_AFD_VALIDATE_GROUP:
            DbgPrint("IOCTL_AFD_VALIDATE_GROUP is UNIMPLEMENTED!\n");
            break;

        default:
            Status = STATUS_NOT_SUPPORTED;
            DbgPrint("Unknown IOCTL (0x%x)\n",
                     IrpSp->Parameters.DeviceIoControl.IoControlCode);
            break;
        }
        break;
    }

/* unsupported operations */
    default:
    {
        Status = STATUS_NOT_IMPLEMENTED;
        AFD_DbgPrint(MIN_TRACE,
                     ("Irp: Unknown Major code was %x\n",
                      IrpSp->MajorFunction));
        break;
    }
    }

    AFD_DbgPrint(MID_TRACE, ("Returning %x\n", Status));
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);

    return Status;
}

BOOLEAN CheckUnlockExtraBuffers(PAFD_FCB FCB, PIO_STACK_LOCATION IrpSp)
{
    if (FCB->Flags & AFD_ENDPOINT_CONNECTIONLESS)
    {
        if (IrpSp->MajorFunction == IRP_MJ_READ || IrpSp->MajorFunction == IRP_MJ_WRITE)
        {
            /* read()/write() call - no extra buffers */
            return FALSE;
        }
        else if (IrpSp->MajorFunction == IRP_MJ_DEVICE_CONTROL)
        {
            if (IrpSp->Parameters.DeviceIoControl.IoControlCode == IOCTL_AFD_RECV_DATAGRAM)
            {
                /* recvfrom() call - extra buffers */
                return TRUE;
            }
            else if (IrpSp->Parameters.DeviceIoControl.IoControlCode == IOCTL_AFD_RECV)
            {
                /* recv() call - no extra buffers */
                return FALSE;
            }
            else if (IrpSp->Parameters.DeviceIoControl.IoControlCode == IOCTL_AFD_SEND ||
                     IrpSp->Parameters.DeviceIoControl.IoControlCode == IOCTL_AFD_SEND_DATAGRAM)
            {
                /* send()/sendto() call - no extra buffers */
                return FALSE;
            }
            else
            {
                /* Unknown IOCTL */
                ASSERT(FALSE);
                return FALSE;
            }
        }
        else
        {
            /* Unknown IRP_MJ code */
            ASSERT(FALSE);
            return FALSE;
        }
    }
    else
    {
        /* Connection-oriented never has extra buffers */
        return FALSE;
    }
}

VOID
CleanupPendingIrp(PAFD_FCB FCB, PIRP Irp, PIO_STACK_LOCATION IrpSp, PAFD_ACTIVE_POLL Poll)
{
    PAFD_RECV_INFO RecvReq;
    PAFD_SEND_INFO SendReq;
    PAFD_POLL_INFO PollReq;

    if (IrpSp->MajorFunction == IRP_MJ_READ)
    {
        RecvReq = GetLockedData(Irp, IrpSp);
        UnlockBuffers(RecvReq->BufferArray, RecvReq->BufferCount, CheckUnlockExtraBuffers(FCB, IrpSp));
    }
    else if (IrpSp->MajorFunction == IRP_MJ_WRITE)
    {
        SendReq = GetLockedData(Irp, IrpSp);
        UnlockBuffers(SendReq->BufferArray, SendReq->BufferCount, CheckUnlockExtraBuffers(FCB, IrpSp));
    }
    else
    {
        ASSERT(IrpSp->MajorFunction == IRP_MJ_DEVICE_CONTROL);

        /* AFD_RECV_INFO_UDP starts like AFD_RECV_INFO */
        if (IrpSp->Parameters.DeviceIoControl.IoControlCode == IOCTL_AFD_RECV ||
            IrpSp->Parameters.DeviceIoControl.IoControlCode == IOCTL_AFD_RECV_DATAGRAM)
        {
            RecvReq = GetLockedData(Irp, IrpSp);
            UnlockBuffers(RecvReq->BufferArray, RecvReq->BufferCount, CheckUnlockExtraBuffers(FCB, IrpSp));
        }
        else if (IrpSp->Parameters.DeviceIoControl.IoControlCode == IOCTL_AFD_SEND ||
                 IrpSp->Parameters.DeviceIoControl.IoControlCode == IOCTL_AFD_SEND_DATAGRAM)
        {
            /* AFD_SEND_INFO_UDP starts like AFD_SEND_INFO */
            SendReq = GetLockedData(Irp, IrpSp);
            UnlockBuffers(SendReq->BufferArray, SendReq->BufferCount, CheckUnlockExtraBuffers(FCB, IrpSp));
        }
        else if (IrpSp->Parameters.DeviceIoControl.IoControlCode == IOCTL_AFD_SELECT)
        {
            ASSERT(Poll);

            PollReq = Irp->AssociatedIrp.SystemBuffer;
            ZeroEvents(PollReq->Handles, PollReq->HandleCount);
            SignalSocket(Poll, NULL, PollReq, STATUS_CANCELLED);
        }
    }
}

/* Irp is the only request on the connect and ConnectEx queues */
static
BOOLEAN
AfdIsOnlyConnectRequest(PAFD_FCB FCB, PIRP Irp)
{
    PLIST_ENTRY Connect = &FCB->PendingIrpList[FUNCTION_CONNECT];
    PLIST_ENTRY ConnectEx = &FCB->PendingIrpList[FUNCTION_CONNECTEX];
    PLIST_ENTRY Entry = &Irp->Tail.Overlay.ListEntry;

    if (Connect->Flink == Entry && Entry->Flink == Connect && IsListEmpty(ConnectEx))
        return TRUE;
    if (ConnectEx->Flink == Entry && Entry->Flink == ConnectEx && IsListEmpty(Connect))
        return TRUE;
    return FALSE;
}

static
BOOLEAN
AfdIsIrpQueued(PAFD_FCB FCB, PIRP Irp)
{
    PLIST_ENTRY CurrentEntry;
    ULONG Function;

    for (Function = 0; Function < MAX_FUNCTIONS; Function++)
    {
        for (CurrentEntry = FCB->PendingIrpList[Function].Flink;
             CurrentEntry != &FCB->PendingIrpList[Function];
             CurrentEntry = CurrentEntry->Flink)
        {
            if (CONTAINING_RECORD(CurrentEntry, IRP, Tail.Overlay.ListEntry) == Irp)
                return TRUE;
        }
    }

    return FALSE;
}

VOID
NTAPI
AfdCancelHandler(PDEVICE_OBJECT DeviceObject,
                 PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp;
    /* Completion does not take the cancel lock and moves the current stack location,
       so the socket comes from the IRP itself */
    PFILE_OBJECT FileObject = Irp->Tail.Overlay.OriginalFileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    ULONG Function, IoctlCode;
    PIRP CurrentIrp;
    PLIST_ENTRY CurrentEntry;
    PAFD_DEVICE_EXTENSION DeviceExt = DeviceObject->DeviceExtension;
    KIRQL OldIrql;
    PAFD_ACTIVE_POLL Poll;

    /* The IRP cannot complete while the cancel lock is held; keep the socket past that */
    ObReferenceObject(FileObject);
    IoReleaseCancelSpinLock(Irp->CancelIrql);

    if (!SocketAcquireStateLock(FCB))
    {
        ObDereferenceObject(FileObject);
        return;
    }

    KeAcquireSpinLock(&DeviceExt->Lock, &OldIrql);
    for (CurrentEntry = DeviceExt->Polls.Flink;
         CurrentEntry != &DeviceExt->Polls;
         CurrentEntry = CurrentEntry->Flink)
    {
        Poll = CONTAINING_RECORD(CurrentEntry, AFD_ACTIVE_POLL, ListEntry);
        /* A completed IRP may be reused for a new request at the same address */
        if (Poll->Irp == Irp && Irp->Cancel)
        {
            CleanupPendingIrp(FCB, Irp, IoGetCurrentIrpStackLocation(Irp), Poll);
            KeReleaseSpinLock(&DeviceExt->Lock, OldIrql);
            SocketStateUnlock(FCB);
            ObDereferenceObject(FileObject);
            return;
        }
    }
    KeReleaseSpinLock(&DeviceExt->Lock, OldIrql);

    /* Only a cancelled IRP still queued under the socket lock is ours */
    if (!AfdIsIrpQueued(FCB, Irp) || !Irp->Cancel)
    {
        SocketStateUnlock(FCB);
        ObDereferenceObject(FileObject);
        return;
    }
    IrpSp = IoGetCurrentIrpStackLocation(Irp);

    switch (IrpSp->MajorFunction)
    {
        case IRP_MJ_DEVICE_CONTROL:
            IoctlCode = IrpSp->Parameters.DeviceIoControl.IoControlCode;
            break;

        case IRP_MJ_READ:
            IoctlCode = IOCTL_AFD_RECV;
            break;

        case IRP_MJ_WRITE:
            IoctlCode = IOCTL_AFD_SEND;
            break;

        default:
            ASSERT(FALSE);
            SocketStateUnlock(FCB);
            ObDereferenceObject(FileObject);
            return;
    }

    switch (IoctlCode)
    {
        case IOCTL_AFD_RECV:
        case IOCTL_AFD_RECV_DATAGRAM:
            Function = FUNCTION_RECV;
            break;

        case IOCTL_AFD_SEND:
        case IOCTL_AFD_SEND_DATAGRAM:
            Function = FUNCTION_SEND;
            break;

        case IOCTL_AFD_CONNECT:
            Function = FUNCTION_CONNECT;
            break;

        case IOCTL_AFD_SUPER_CONNECT:
            Function = FUNCTION_CONNECTEX;
            break;

        case IOCTL_AFD_WAIT_FOR_LISTEN:
            Function = FUNCTION_PREACCEPT;
            break;

        case IOCTL_AFD_SUPER_ACCEPT:
            Function = FUNCTION_PREACCEPT;
            break;

        case IOCTL_AFD_DISCONNECT:
            Function = FUNCTION_DISCONNECT;
            break;

        case IOCTL_AFD_ADDRCHANGE_WAIT:
            Function = FUNCTION_ADDRCHANGE;
            break;

        default:
            ASSERT(FALSE);
            UnlockAndMaybeComplete(FCB, STATUS_CANCELLED, Irp, 0);
            ObDereferenceObject(FileObject);
            return;
    }

    CurrentEntry = FCB->PendingIrpList[Function].Flink;
    while (CurrentEntry != &FCB->PendingIrpList[Function])
    {
        CurrentIrp = CONTAINING_RECORD(CurrentEntry, IRP, Tail.Overlay.ListEntry);

        if (CurrentIrp == Irp)
        {
            /* The last connect request of a socket whose transport connect runs: stop the
               transport connect and leave this request queued. Its completion completes the
               request with the transport's result once the socket is bound or connected
               again, so the caller never sees a cancel while the socket still connects */
            if ((Function == FUNCTION_CONNECT || Function == FUNCTION_CONNECTEX) &&
                FCB->SharedData.State == SOCKET_STATE_CONNECTING &&
                FCB->ConnectIrp.InFlightRequest &&
                AfdIsOnlyConnectRequest(FCB, Irp))
            {
                IoCancelIrp(FCB->ConnectIrp.InFlightRequest);
                SocketStateUnlock(FCB);
                ObDereferenceObject(FileObject);
                return;
            }

            if (Function == FUNCTION_SEND)
            {
                AfdOrphanDatagramSend(FCB, Irp);
                AfdOrphanStreamSend(FCB, Irp);
            }
            RemoveEntryList(CurrentEntry);
            CleanupPendingIrp(FCB, Irp, IrpSp, NULL);
            /* The last receive that shutdown(SD_RECEIVE) kept pending */
            if (Function == FUNCTION_RECV)
                AfdCompleteReceiveShutdown(FCB);
            if (Function == FUNCTION_PREACCEPT)
            {
                /* Unlock the acceptor socket so that it can be reused */
                PFILE_OBJECT NewFileObject = (PFILE_OBJECT)Irp->Tail.Overlay.DriverContext[2];
                if (NewFileObject)
                {
                    PAFD_FCB FCB2 = NewFileObject->FsContext;
                    FCB2->SharedData.State = SOCKET_STATE_CREATED;

                    /* With the listener locked, never close the accept socket here */
                    ObDereferenceObjectDeferDelete(NewFileObject);
                    Irp->Tail.Overlay.DriverContext[2] = NULL;
                }

                if (Irp->Tail.Overlay.DriverContext[3])
                {
                    MmUnlockPages((PMDL)Irp->Tail.Overlay.DriverContext[3]);
                    IoFreeMdl((PMDL)Irp->Tail.Overlay.DriverContext[3]);
                    Irp->Tail.Overlay.DriverContext[3] = NULL;
                }
            }
            /* The cancel comes from the cleanup of a stream socket: the connection is gone */
            UnlockAndMaybeComplete(FCB,
                                   (Function == FUNCTION_RECV && FCB->AbortingReceives) ?
                                       STATUS_CONNECTION_ABORTED : STATUS_CANCELLED,
                                   Irp, 0);
            ObDereferenceObject(FileObject);
            return;
        }
        else
        {
            CurrentEntry = CurrentEntry->Flink;
        }
    }

    SocketStateUnlock(FCB);
    ObDereferenceObject(FileObject);

    DbgPrint("WARNING!!! IRP cancellation race could lead to a process hang! (Function: %u)\n", Function);
}

static DRIVER_UNLOAD AfdUnload;
static VOID NTAPI
AfdUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    AfdCloseHoldShutdown();
    AfdFreeCapture();
    if (AfdRawSD)
    {
        ExFreePoolWithTag(AfdRawSD, TAG_AFD_DATA_BUFFER);
        AfdRawSD = NULL;
    }
}

NTKERNELAPI
NTSTATUS
NTAPI
ObSetSecurityObjectByPointer(
    _In_ PVOID Object,
    _In_ SECURITY_INFORMATION SecurityInformation,
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor);

/* A SACL that holds one mandatory label: Low, no write up */
typedef struct _AFD_LABEL_SACL
{
    ACL Acl;
    struct
    {
        ACE_HEADER Header;
        ACCESS_MASK Mask;
        SID Sid;
    } Label;
} AFD_LABEL_SACL;

/*
 * Object opens apply the mandatory label of the device when the device itself
 * is opened; a device without one counts as Medium. Windows Server 2022
 * labels \Device\Afd Low, NO_WRITE_UP (measured, V15): Low processes open it
 * for read and write, Untrusted ones for read. Endpoint opens
 * (\Device\Afd\Endpoint, sockets) are not checked against it.
 */
static
VOID
AfdLabelDevice(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    static const AFD_LABEL_SACL Sacl =
    {
        { ACL_REVISION, 0, sizeof(AFD_LABEL_SACL), 1, 0 },
        {
            { SYSTEM_MANDATORY_LABEL_ACE_TYPE, 0, sizeof(((AFD_LABEL_SACL *)0)->Label) },
            SYSTEM_MANDATORY_LABEL_NO_WRITE_UP,
            { SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY}, {SECURITY_MANDATORY_LOW_RID} }
        }
    };
    SECURITY_DESCRIPTOR Sd;
    NTSTATUS Status;

    RtlCreateSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION);
    Status = RtlSetSaclSecurityDescriptor(&Sd, TRUE, (PACL)&Sacl, FALSE);
    if (NT_SUCCESS(Status))
        Status = ObSetSecurityObjectByPointer(DeviceObject, LABEL_SECURITY_INFORMATION, &Sd);
    if (!NT_SUCCESS(Status))
        AFD_DbgPrint(MIN_TRACE, ("the device label could not be set (0x%lx)\n", Status));
}

NTSTATUS NTAPI
DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT DeviceObject;
    UNICODE_STRING wstrDeviceName = RTL_CONSTANT_STRING(L"\\Device\\Afd");
    PAFD_DEVICE_EXTENSION DeviceExt;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(RegistryPath);
    /* register driver routines */
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AfdDispatch;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = AfdDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = AfdDispatch;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = AfdDispatch;
    DriverObject->MajorFunction[IRP_MJ_READ] = AfdDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = AfdDispatch;
    DriverObject->MajorFunction[IRP_MJ_QUERY_VOLUME_INFORMATION] = AfdDispatch;
    DriverObject->DriverUnload = AfdUnload;

    AfdCloseHoldInit();

    Status = IoCreateDevice(DriverObject,
                            sizeof(AFD_DEVICE_EXTENSION),
                            &wstrDeviceName,
                            FILE_DEVICE_NAMED_PIPE,
                            FILE_DEVICE_ALLOW_APPCONTAINER_TRAVERSAL,
                            FALSE,
                            &DeviceObject);

    /* failure */
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    AfdLabelDevice(DeviceObject);

    AfdInitCapture();

    /* Without it nobody but kernel mode gets a raw socket other than ICMP and ICMPv6 ones */
    if (!NT_SUCCESS(AfdCreateRawSD()))
        AFD_DbgPrint(MIN_TRACE,("No raw socket security descriptor\n"));

    /* Budget of the nonpaged receive windows: 1/128 of the RAM (32 MB of 4 GB), at least 4 MB, at most 64 MB */
    {
        SYSTEM_BASIC_INFORMATION Basic;
        ULONGLONG Budget = 0x2000000;

        if (NT_SUCCESS(ZwQuerySystemInformation(SystemBasicInformation, &Basic, sizeof(Basic), NULL)) &&
            Basic.PageSize != 0)
        {
            Budget = ((ULONGLONG)Basic.NumberOfPhysicalPages * Basic.PageSize) / 128;
            if (Budget < 0x400000) Budget = 0x400000;
            if (Budget > 0x4000000) Budget = 0x4000000;
        }
        AfdNonPagedWindowBudget = (ULONG)Budget;
    }

    DeviceExt =DeviceObject->DeviceExtension;
    KeInitializeSpinLock( &DeviceExt->Lock );
    InitializeListHead( &DeviceExt->Polls );

    AFD_DbgPrint(MID_TRACE,("Device created: object %p ext %p\n",
                            DeviceObject, DeviceExt));

    return Status;
}

/* EOF */
