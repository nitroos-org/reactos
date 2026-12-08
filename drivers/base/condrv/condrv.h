/*
 * PROJECT:     NitroOS Console Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Internal definitions of \Device\ConDrv
 */

#ifndef _CONDRV_PCH_
#define _CONDRV_PCH_

#include <ntifs.h>
#include <pseh/pseh2.h>
#include <condrv/condrvio.h>

#define CD_TAG          'vDnC'
#define CD_MSG_TAG      'mDnC'

/* Limits on what one request may carry */
#define CD_MAX_BUFFERS      32                  /* input + output buffers of one user-defined request */
#define CD_MAX_STREAM       (64 * 1024 * 1024)  /* bytes in the input or the output stream of one request */
#define CD_MAX_SERVER_MSG   0x2000              /* bytes of the "server" extended attribute */

/*
 * Client buffers that waiting requests keep locked and mapped into system
 * space, all servers together. A request beyond it is refused, so clients
 * whose server does not read cannot use up system address space or memory.
 */
#ifdef _WIN64
#define CD_MAX_HELD_BYTES   (256 * 1024 * 1024)
#else
#define CD_MAX_HELD_BYTES   (96 * 1024 * 1024)
#endif

/* File kinds (FsContext->Kind); the values are the CD_NITRO_KIND_* ones */
#define CD_KIND_SERVER      CD_NITRO_KIND_SERVER
#define CD_KIND_REFERENCE   CD_NITRO_KIND_REFERENCE
#define CD_KIND_CONNECTION  CD_NITRO_KIND_CONNECTION
#define CD_KIND_INPUT       CD_NITRO_KIND_INPUT
#define CD_KIND_OUTPUT      CD_NITRO_KIND_OUTPUT
#define CD_KIND_OBJECT      CD_NITRO_KIND_OBJECT

typedef struct _CD_SERVER
{
    LIST_ENTRY GlobalLink;      /* in CdServerList, under CdGlobalLock */
    LONG RefCount;
    KSPIN_LOCK Lock;            /* everything below */
    LIST_ENTRY Queue;           /* messages not read by the server yet */
    LIST_ENTRY InFlight;        /* messages read by the server, not completed */
    LIST_ENTRY ReadIrps;        /* READ_IO requests waiting for a message */
    LIST_ENTRY Connections;     /* live connections */
    LONG Clients;               /* client files (reference, connection, input, output, object) */
    BOOLEAN HadClient;
    BOOLEAN Dead;
    BOOLEAN Server32;           /* the server is a 32-bit process */
    PKEVENT InputEvent;         /* referenced, may be NULL */
    HANDLE ProcessId;
} CD_SERVER, *PCD_SERVER;

typedef struct _CD_CONNECTION
{
    LIST_ENTRY ServerLink;      /* in Server->Connections while Live */
    LONG RefCount;
    PCD_SERVER Server;          /* referenced */
    PEPROCESS Process;          /* referenced */
    ULONG_PTR ProcessCookie;
    ULONG_PTR InputCookie;
    ULONG_PTR OutputCookie;
    BOOLEAN Live;
} CD_CONNECTION, *PCD_CONNECTION;

typedef struct _CD_FILE
{
    ULONG Kind;
    BOOLEAN CountsAsClient;
    PCD_SERVER Server;          /* referenced */
    PCD_CONNECTION Connection;  /* referenced: the connection itself, or the one an Input/Output was opened from */
    ULONG_PTR ObjectCookie;     /* CD_KIND_OBJECT */
} CD_FILE, *PCD_FILE;

typedef struct _CD_SEGMENT
{
    PUCHAR Va;                  /* system address (pool or a locked and mapped MDL) */
    ULONG Size;
    PMDL Mdl;                   /* owned, locked; NULL for pool */
} CD_SEGMENT, *PCD_SEGMENT;

#define CD_MSG_NEW      0
#define CD_MSG_QUEUED   1
#define CD_MSG_INFLIGHT 2
#define CD_MSG_DONE     3

typedef struct _CD_MESSAGE
{
    LIST_ENTRY Link;
    LONG RefCount;
    ULONG State;                /* CD_MSG_*, under Server->Lock */
    BOOLEAN CancelRef;          /* a cancel routine under way owns a reference (under Server->Lock) */
    PCD_SERVER Server;          /* referenced */
    CD_IO_DESCRIPTOR Descriptor;
    PIRP Irp;                   /* the client request, or NULL */
    PFILE_OBJECT CreateFileObject; /* IRP_MJ_CREATE: the file that gets CreateFile on success */
    PCD_FILE CreateFile;
    NTSTATUS Status;
    ULONG_PTR Information;
    ULONG HeldBytes;            /* counted against CD_MAX_HELD_BYTES until the message ends */
    ULONG InCount;
    ULONG OutCount;
    PCD_SEGMENT In;
    PCD_SEGMENT Out;
    PUCHAR Inline;              /* pool storage that follows the segments */
    CD_SEGMENT Segments[ANYSIZE_ARRAY];
} CD_MESSAGE, *PCD_MESSAGE;

/* condrv.c */
extern PDEVICE_OBJECT CdDeviceObject;
extern KSPIN_LOCK CdGlobalLock;
extern LIST_ENTRY CdServerList;

VOID CdReferenceServer(_In_ PCD_SERVER Server);
VOID CdDereferenceServer(_In_ PCD_SERVER Server);
VOID CdReferenceConnection(_In_ PCD_CONNECTION Connection);
VOID CdDereferenceConnection(_In_ PCD_CONNECTION Connection);
VOID CdFreeFile(_In_ PCD_FILE File);
VOID CdDropClient(_In_ PCD_SERVER Server);

/* message.c */
VOID CdInitializeMessages(VOID);
PCD_MESSAGE CdAllocateMessage(_In_ PCD_SERVER Server, _In_ ULONG Function,
                              _In_ ULONG InCount, _In_ ULONG OutCount, _In_ ULONG InlineSize);
VOID CdReleaseMessage(_In_ PCD_MESSAGE Message);
BOOLEAN CdHoldBytes(_In_ ULONG Bytes);
VOID CdReleaseBytes(_In_ ULONG Bytes);
NTSTATUS CdLockUserBuffer(_In_ PCD_SEGMENT Segment, _In_ PVOID Buffer, _In_ ULONG Size,
                          _In_ KPROCESSOR_MODE Mode, _In_ LOCK_OPERATION Operation);
NTSTATUS CdSubmitMessage(_In_ PCD_MESSAGE Message, _In_opt_ PCD_FILE File, _In_ BOOLEAN StampCaller);
VOID CdShutdownServer(_In_ PCD_SERVER Server);
VOID CdCancelFileMessages(_In_ PCD_SERVER Server, _In_ PFILE_OBJECT FileObject);
VOID CdFailReadIrpsIfIdle(_In_ PCD_SERVER Server);
NTSTATUS CdServerReadIo(_In_ PCD_SERVER Server, _In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS CdServerCompleteIo(_In_ PCD_SERVER Server, _In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS CdServerTransfer(_In_ PCD_SERVER Server, _In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack, _In_ BOOLEAN ToServer);
PCD_CONNECTION CdFindCallerConnectionLocked(_In_ PCD_SERVER Server);

#endif /* _CONDRV_PCH_ */
