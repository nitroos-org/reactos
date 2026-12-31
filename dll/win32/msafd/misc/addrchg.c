/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS Ancillary Function Driver DLL
 * FILE:        dll/win32/msafd/misc/addrchg.c
 * PURPOSE:     SIO_ADDRESS_LIST_CHANGE, FD_ADDRESS_LIST_CHANGE and SIO_ADDRESS_LIST_QUERY
 */

/*
 * The change of the local address list comes from tcpip, the source NotifyAddrChange uses
 * (IOCTL_IP_ADDCHANGE_NOTIFY_REQUEST on \Device\Tcp). The requests of all sockets of the
 * process share one worker thread and one request in the driver:
 *
 *  - blocking socket, no OVERLAPPED: the call waits for the change;
 *  - non-blocking socket, no OVERLAPPED: the call fails with WSAEWOULDBLOCK and arms the
 *    socket. The next change signals the event of WSAEventSelect (or posts the message of
 *    WSAAsyncSelect) if FD_ADDRESS_LIST_CHANGE is selected at that time, and disarms the
 *    socket (the application issues the ioctl again);
 *  - OVERLAPPED: the call fails with WSA_IO_PENDING and the request completes on the change
 *    (event, completion routine or the completion port of the socket).
 *
 * Closing the socket completes its requests with STATUS_CANCELLED (a blocked call returns
 * WSAEINTR). All the state is under AddrChangeLock; a completion is made with the lock held,
 * with calls that cannot block, so a request is never completed for a socket that is gone.
 */

#include <msafd.h>
#include <tdiinfo.h>
#include <tcpioctl.h>

#ifndef IS_INTRESOURCE
#define IS_INTRESOURCE(x) ((((ULONG_PTR)(x)) >> 16) == 0)
#endif

/* The most requests one process keeps waiting */
#define MAX_ADDR_WAITERS 1024

typedef struct _ADDR_WAITER
{
    LIST_ENTRY Link;
    PSOCKET_INFORMATION Socket;
    SOCKET Handle;
    LPWSAOVERLAPPED Overlapped;                     /* the overlapped form */
    LPWSAOVERLAPPED_COMPLETION_ROUTINE Routine;
    HANDLE Thread;                                  /* the issuing thread, for the completion routine */
    HANDLE BlockEvent;                              /* the blocking form: signalled on completion */
    ULONG Families;                                 /* the changes it waits for: TCP_CHANGE_FAMILY_* of its socket */
    NTSTATUS Result;
    BOOLEAN Done;
    BOOLEAN AfdPending;                             /* the overlapped form waits in AFD, which completes it through the port */
    BOOLEAN Closing;                                /* the socket is being closed: AFD cancels the request itself */
} ADDR_WAITER, *PADDR_WAITER;

typedef struct _ADDR_APC
{
    LPWSAOVERLAPPED_COMPLETION_ROUTINE Routine;
    LPWSAOVERLAPPED Overlapped;
    DWORD Error;
} ADDR_APC, *PADDR_APC;

static CRITICAL_SECTION AddrChangeLock;
static LIST_ENTRY AddrWaiters;
static ULONG AddrWaiterCount;
static BOOLEAN AddrThreadRunning;   /* a worker exists and will look at the list again before it exits */
static BOOLEAN AddrRequestPending;  /* the worker's request is in the driver */
static HANDLE AddrTcpFile;          /* valid while AddrRequestPending */

VOID
MsafdAddrChangeInit(VOID)
{
    InitializeCriticalSection(&AddrChangeLock);
    InitializeListHead(&AddrWaiters);
}

VOID
MsafdAddrChangeExit(VOID)
{
    DeleteCriticalSection(&AddrChangeLock);
}

static
VOID
CALLBACK
AddrApc(ULONG_PTR Param)
{
    PADDR_APC Apc = (PADDR_APC)Param;

    Apc->Routine(Apc->Error, 0, Apc->Overlapped, 0);
    HeapFree(GlobalHeap, 0, Apc);
}

/* Lock held. Wakes the worker out of its wait in the driver, if it has no request to serve */
static
VOID
CancelDriverRequestIfIdle(VOID)
{
    IO_STATUS_BLOCK Iosb;

    if (!IsListEmpty(&AddrWaiters) || !AddrRequestPending)
        return;

    NtDeviceIoControlFile(AddrTcpFile, NULL, NULL, NULL, &Iosb,
                          IOCTL_IP_ADDCHANGE_CANCEL_REQUEST, NULL, 0, NULL, 0);
}

/* Lock held. A change the socket has not reported yet goes out if FD_ADDRESS_LIST_CHANGE is selected */
static
VOID
DeliverPendingLocked(PSOCKET_INFORMATION Socket)
{
    if (!Socket->AddrChangePending)
        return;

    if (Socket->EventObject && (Socket->NetworkEvents & FD_ADDRESS_LIST_CHANGE))
    {
        /* Stays pending for WSAEnumNetworkEvents */
        SetEvent(Socket->EventObject);
    }
    else if (Socket->SharedData->hWnd &&
             (Socket->SharedData->AsyncEvents & FD_ADDRESS_LIST_CHANGE) &&
             !(Socket->SharedData->AsyncDisabledEvents & FD_ADDRESS_LIST_CHANGE))
    {
        Socket->AddrChangePending = FALSE;
        (Upcalls.lpWPUPostMessage)(Socket->SharedData->hWnd,
                                   Socket->SharedData->wMsg,
                                   Socket->Handle,
                                   WSAMAKESELECTREPLY(FD_ADDRESS_LIST_CHANGE, 0));
    }
}

/* Lock held, the waiter is off the list. The overlapped form is freed */
static
VOID
CompleteWaiter(PADDR_WAITER Waiter, NTSTATUS Status)
{
    PSOCKET_INFORMATION Socket = Waiter->Socket;
    PADDR_APC Apc;

    if (Waiter->BlockEvent)
    {
        /* The caller owns the waiter and looks at it after it has taken the lock */
        Waiter->Result = Status;
        Waiter->Done = TRUE;
        SetEvent(Waiter->BlockEvent);
        return;
    }

    if (Waiter->AfdPending)
    {
        /* The request is in AFD: it completes with the status given, through the event and the completion port of the
         * socket. A closing socket needs nothing: the cleanup of the handle cancels the request. */
        if (!Waiter->Closing)
        {
            IO_STATUS_BLOCK Iosb;

            NtDeviceIoControlFile((HANDLE)Waiter->Handle, NULL, NULL, NULL, &Iosb,
                                  IOCTL_AFD_ADDRCHANGE_COMPLETE, &Status, sizeof(Status), NULL, 0);
        }
        HeapFree(GlobalHeap, 0, Waiter);
        return;
    }

    if (Waiter->Overlapped)
    {
        LPWSAOVERLAPPED Overlapped = Waiter->Overlapped;

        Overlapped->Internal = Status;
        Overlapped->InternalHigh = 0;

        if (Waiter->Routine)
        {
            /* The routine runs in the thread that issued the call, in an alertable wait */
            Apc = HeapAlloc(GlobalHeap, 0, sizeof(*Apc));
            if (Apc)
            {
                Apc->Routine = Waiter->Routine;
                Apc->Overlapped = Overlapped;
                Apc->Error = TranslateNtStatusError(Status);
                if (!QueueUserAPC(AddrApc, Waiter->Thread, (ULONG_PTR)Apc))
                    HeapFree(GlobalHeap, 0, Apc);
            }
        }
        else
        {
            if (Overlapped->hEvent)
                SetEvent(Overlapped->hEvent);
            /* The port of the socket, if it has one */
            if (!((ULONG_PTR)Overlapped->hEvent & 1))
                PostQueuedCompletionStatus((HANDLE)Waiter->Handle, 0, 0, Overlapped);
        }

        if (Waiter->Thread)
            CloseHandle(Waiter->Thread);
        HeapFree(GlobalHeap, 0, Waiter);
        return;
    }

    /* Armed: Windows keeps the change with the socket until FD_ADDRESS_LIST_CHANGE is selected and enumerated */
    if (NT_SUCCESS(Status))
    {
        Socket->AddrChangePending = TRUE;
        DeliverPendingLocked(Socket);
    }
    HeapFree(GlobalHeap, 0, Waiter);
}

/* Lock held. The waiters of the families that changed (Changed 0: not known, every waiter) */
static
VOID
CompleteWaitersOf(NTSTATUS Status, ULONG Changed)
{
    PLIST_ENTRY Entry, Next;
    PADDR_WAITER Waiter;

    for (Entry = AddrWaiters.Flink; Entry != &AddrWaiters; Entry = Next)
    {
        Next = Entry->Flink;
        Waiter = CONTAINING_RECORD(Entry, ADDR_WAITER, Link);
        if (Changed && !(Waiter->Families & Changed))
            continue;
        RemoveEntryList(Entry);
        AddrWaiterCount--;
        CompleteWaiter(Waiter, Status);
    }
}

/* Lock held */
static
VOID
CompleteAllWaiters(NTSTATUS Status)
{
    CompleteWaitersOf(Status, 0);
}

/* One request of the worker in the driver: one per address family, so a waiter of the family that did not change
 * never has a moment without a request in the driver */
typedef struct _ADDR_REQUEST
{
    HANDLE Event;
    IO_STATUS_BLOCK Iosb;
    ULONG Families;     /* what the request waits for (TCP_CHANGE_FAMILY_*) */
    BOOLEAN Pending;
} ADDR_REQUEST;

static
DWORD
WINAPI
AddrChangeThread(PVOID Param)
{
    HMODULE Module = Param;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Tcp");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE File = NULL, Events[2], Pendings[2];
    ADDR_REQUEST Requests[2];
    NTSTATUS Status;
    ULONG i, Families, Count;
    BOOLEAN AnyPending;
    LONG Index;

    RtlZeroMemory(Requests, sizeof(Requests));
    Requests[0].Families = TCP_CHANGE_FAMILY_IPV4;
    Requests[1].Families = TCP_CHANGE_FAMILY_IPV6;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);

    /* An asynchronous handle: another thread can cancel the request on it */
    Status = NtOpenFile(&File, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &Attributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
    for (i = 0; i < 2 && NT_SUCCESS(Status); i++)
        Status = NtCreateEvent(&Requests[i].Event, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE);

    if (!NT_SUCCESS(Status))
    {
        EnterCriticalSection(&AddrChangeLock);
        CompleteAllWaiters(Status);
        AddrThreadRunning = FALSE;
        LeaveCriticalSection(&AddrChangeLock);
        goto done;
    }
    Events[0] = Requests[0].Event;
    Events[1] = Requests[1].Event;

    for (;;)
    {
        EnterCriticalSection(&AddrChangeLock);
        if (IsListEmpty(&AddrWaiters))
        {
            AnyPending = Requests[0].Pending || Requests[1].Pending;
            if (!AnyPending)
            {
                AddrThreadRunning = FALSE;
                LeaveCriticalSection(&AddrChangeLock);
                break;
            }
            /* nobody waits any more: take the requests out of the driver before the buffers go away */
            NtDeviceIoControlFile(File, NULL, NULL, NULL, &Iosb, IOCTL_IP_ADDCHANGE_CANCEL_REQUEST, NULL, 0, NULL, 0);
            LeaveCriticalSection(&AddrChangeLock);
            for (i = 0, Count = 0; i < 2; i++)
                if (Requests[i].Pending)
                    Pendings[Count++] = Requests[i].Event;
            NtWaitForMultipleObjects(Count, Pendings, WaitAll, FALSE, NULL);
            EnterCriticalSection(&AddrChangeLock);
            Requests[0].Pending = Requests[1].Pending = FALSE;
            AddrRequestPending = FALSE;
            AddrTcpFile = NULL;
            LeaveCriticalSection(&AddrChangeLock);
            continue;
        }
        LeaveCriticalSection(&AddrChangeLock);

        /* a request for each family: the driver completes the one of the family that changed, and only the waiters
         * of that family complete (an AF_INET socket does not wake for an IPv6 change, nor an AF_INET6 one for an
         * IPv4 change) */
        for (i = 0; i < 2; i++)
        {
            if (Requests[i].Pending)
                continue;
            Families = Requests[i].Families;
            Status = NtDeviceIoControlFile(File, Requests[i].Event, NULL, NULL, &Requests[i].Iosb,
                                           IOCTL_IP_ADDCHANGE_NOTIFY_REQUEST, &Families, sizeof(Families), NULL, 0);
            if (Status == STATUS_PENDING)
            {
                Requests[i].Pending = TRUE;
                continue;
            }

            /* The transport refuses the request (or, if it ever completed at once, a change): every waiter */
            EnterCriticalSection(&AddrChangeLock);
            CompleteWaitersOf(Status, 0);
            LeaveCriticalSection(&AddrChangeLock);
        }

        EnterCriticalSection(&AddrChangeLock);
        AnyPending = Requests[0].Pending || Requests[1].Pending;
        AddrTcpFile = File;
        AddrRequestPending = AnyPending;
        /* The last waiter may have left since the check above: cancel for it */
        CancelDriverRequestIfIdle();
        LeaveCriticalSection(&AddrChangeLock);
        if (!AnyPending)
            continue;

        Index = NtWaitForMultipleObjects(2, Events, WaitAny, FALSE, NULL);
        if (Index < 0 || Index > 1)
            continue;

        Status = Requests[Index].Iosb.Status;
        Requests[Index].Pending = FALSE;
        EnterCriticalSection(&AddrChangeLock);
        AddrRequestPending = Requests[0].Pending || Requests[1].Pending;
        if (!AddrRequestPending)
            AddrTcpFile = NULL;
        if (Status != STATUS_CANCELLED)
        {
            /* A change (the waiters of its family), or the transport refuses the request (every waiter) */
            CompleteWaitersOf(Status, NT_SUCCESS(Status) ? Requests[Index].Families : 0);
        }
        LeaveCriticalSection(&AddrChangeLock);
    }

done:
    for (i = 0; i < 2; i++)
        if (Requests[i].Event)
            NtClose(Requests[i].Event);
    if (File)
        NtClose(File);
    FreeLibraryAndExitThread(Module, 0);
    return 0;
}

/* Lock held */
static
BOOL
InsertWaiter(PADDR_WAITER Waiter)
{
    HMODULE Module;
    HANDLE Thread;

    if (AddrWaiterCount >= MAX_ADDR_WAITERS)
        return FALSE;

    if (!AddrThreadRunning)
    {
        /* The worker runs msafd's code: keep the DLL mapped until it is gone */
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                (LPCWSTR)AddrChangeThread, &Module))
            return FALSE;

        Thread = CreateThread(NULL, 0, AddrChangeThread, Module, 0, NULL);
        if (!Thread)
        {
            FreeLibrary(Module);
            return FALSE;
        }
        CloseHandle(Thread);
        AddrThreadRunning = TRUE;
    }

    InsertTailList(&AddrWaiters, &Waiter->Link);
    AddrWaiterCount++;
    return TRUE;
}

INT
MsafdAddressListChange(
    _In_ PSOCKET_INFORMATION Socket,
    _In_ DWORD cbInBuffer,
    _In_ DWORD cbOutBuffer,
    _In_opt_ LPWSAOVERLAPPED lpOverlapped,
    _In_opt_ LPWSAOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine)
{
    PADDR_WAITER Waiter, Other;
    PLIST_ENTRY Entry;
    INT Errno;

    /* The request takes no data */
    if (cbInBuffer != 0 || cbOutBuffer != 0)
        return WSAEINVAL;

    /* A new request starts over: a change kept for an earlier one is not reported to the selection
     * again (.NET repeats the ioctl and WSAEventSelect after each event, without enumerating) */
    EnterCriticalSection(&AddrChangeLock);
    Socket->AddrChangePending = FALSE;
    LeaveCriticalSection(&AddrChangeLock);

    Waiter = HeapAlloc(GlobalHeap, HEAP_ZERO_MEMORY, sizeof(*Waiter));
    if (!Waiter)
        return WSAENOBUFS;

    Waiter->Socket = Socket;
    Waiter->Handle = Socket->Handle;
    Waiter->Families = (Socket->SharedData->AddressFamily == AF_INET6) ? TCP_CHANGE_FAMILY_IPV6 : TCP_CHANGE_FAMILY_IPV4;

    if (lpOverlapped)
    {
        Waiter->Overlapped = lpOverlapped;
        Waiter->Routine = lpCompletionRoutine;
        if (lpCompletionRoutine)
            MsafdStayLoaded(); /* the routine is called from an APC of ours */
        if (lpCompletionRoutine &&
            !DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
                             &Waiter->Thread, THREAD_SET_CONTEXT, FALSE, 0))
        {
            HeapFree(GlobalHeap, 0, Waiter);
            return WSAENOBUFS;
        }

        /* No routine on a socket that has overlapped I/O: the request waits in AFD, which completes it the way it completes
         * every overlapped request (the event, the completion port of the socket) */
        Waiter->AfdPending = !lpCompletionRoutine && !(Socket->SharedData->CreateFlags & SO_SYNCHRONOUS_NONALERT);

        EnterCriticalSection(&AddrChangeLock);
        lpOverlapped->Internal = STATUS_PENDING;
        lpOverlapped->InternalHigh = 0;
        if (!InsertWaiter(Waiter))
        {
            LeaveCriticalSection(&AddrChangeLock);
            if (Waiter->Thread)
                CloseHandle(Waiter->Thread);
            HeapFree(GlobalHeap, 0, Waiter);
            return WSAENOBUFS;
        }
        if (Waiter->AfdPending)
        {
            /* With the lock held: a change that is reported meanwhile finds the request in AFD */
            NTSTATUS Status = NtDeviceIoControlFile((HANDLE)Socket->Handle,
                                                    lpOverlapped->hEvent,
                                                    NULL,
                                                    ((ULONG_PTR)lpOverlapped->hEvent & 1) ? NULL : lpOverlapped,
                                                    (PIO_STATUS_BLOCK)&lpOverlapped->Internal,
                                                    IOCTL_AFD_ADDRCHANGE_WAIT,
                                                    NULL, 0, NULL, 0);
            if (Status != STATUS_PENDING)
            {
                RemoveEntryList(&Waiter->Link);
                AddrWaiterCount--;
                CancelDriverRequestIfIdle();
                LeaveCriticalSection(&AddrChangeLock);
                HeapFree(GlobalHeap, 0, Waiter);
                return NT_SUCCESS(Status) ? WSAEINVAL : TranslateNtStatusError(Status);
            }
        }
        LeaveCriticalSection(&AddrChangeLock);
        return WSA_IO_PENDING;
    }

    if (Socket->SharedData->NonBlocking)
    {
        /* One arming per socket is enough */
        EnterCriticalSection(&AddrChangeLock);
        for (Entry = AddrWaiters.Flink; Entry != &AddrWaiters; Entry = Entry->Flink)
        {
            Other = CONTAINING_RECORD(Entry, ADDR_WAITER, Link);
            if (Other->Socket == Socket && !Other->Overlapped && !Other->BlockEvent)
                break;
        }
        if (Entry != &AddrWaiters)
        {
            LeaveCriticalSection(&AddrChangeLock);
            HeapFree(GlobalHeap, 0, Waiter);
            return WSAEWOULDBLOCK;
        }
        if (!InsertWaiter(Waiter))
        {
            LeaveCriticalSection(&AddrChangeLock);
            HeapFree(GlobalHeap, 0, Waiter);
            return WSAENOBUFS;
        }
        LeaveCriticalSection(&AddrChangeLock);
        return WSAEWOULDBLOCK;
    }

    /* Blocking: the waiter lives on this thread's stack of the call; the worker or a close completes it */
    Waiter->BlockEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!Waiter->BlockEvent)
    {
        HeapFree(GlobalHeap, 0, Waiter);
        return WSAENOBUFS;
    }

    EnterCriticalSection(&AddrChangeLock);
    if (!InsertWaiter(Waiter))
    {
        LeaveCriticalSection(&AddrChangeLock);
        CloseHandle(Waiter->BlockEvent);
        HeapFree(GlobalHeap, 0, Waiter);
        return WSAENOBUFS;
    }
    LeaveCriticalSection(&AddrChangeLock);

    WaitForSingleObject(Waiter->BlockEvent, INFINITE);

    /* The completion signalled with the lock held: once it is ours, the waiter is nobody else's */
    EnterCriticalSection(&AddrChangeLock);
    LeaveCriticalSection(&AddrChangeLock);

    if (Waiter->Result == STATUS_CANCELLED)
        Errno = WSAEINTR;
    else if (NT_SUCCESS(Waiter->Result))
        Errno = NO_ERROR;
    else
        Errno = TranslateNtStatusError(Waiter->Result);

    CloseHandle(Waiter->BlockEvent);
    HeapFree(GlobalHeap, 0, Waiter);
    return Errno;
}

/* The socket is going away: complete what waits for it */
VOID
MsafdAddrChangeSocketClosing(
    _In_ PSOCKET_INFORMATION Socket)
{
    PLIST_ENTRY Entry, Next;
    PADDR_WAITER Waiter;

    EnterCriticalSection(&AddrChangeLock);
    for (Entry = AddrWaiters.Flink; Entry != &AddrWaiters; Entry = Next)
    {
        Next = Entry->Flink;
        Waiter = CONTAINING_RECORD(Entry, ADDR_WAITER, Link);
        if (Waiter->Socket != Socket)
            continue;

        RemoveEntryList(&Waiter->Link);
        AddrWaiterCount--;
        Waiter->Closing = TRUE;
        CompleteWaiter(Waiter, STATUS_CANCELLED);
    }
    CancelDriverRequestIfIdle();
    LeaveCriticalSection(&AddrChangeLock);
}

/* WSPEventSelect, WSPAsyncSelect: the selection changed */
VOID
MsafdAddrChangeSelectionChanged(
    _In_ PSOCKET_INFORMATION Socket)
{
    EnterCriticalSection(&AddrChangeLock);
    DeliverPendingLocked(Socket);
    LeaveCriticalSection(&AddrChangeLock);
}

/* WSPEnumNetworkEvents: FD_ADDRESS_LIST_CHANGE is reported once per change */
BOOLEAN
MsafdAddrChangeTakePending(
    _In_ PSOCKET_INFORMATION Socket)
{
    BOOLEAN Pending;

    EnterCriticalSection(&AddrChangeLock);
    Pending = Socket->AddrChangePending;
    Socket->AddrChangePending = FALSE;
    LeaveCriticalSection(&AddrChangeLock);
    return Pending;
}

/*
 * The IPv6 addresses of the host for SIO_ADDRESS_LIST_QUERY of an IPv6 socket: the preferred ones of the stack's
 * IPv6 table (IP_IPV6_TABLE_ENTRY_ID, the private query iphlpapi uses), other than ::1, link-local ones with their
 * interface as scope id (VERIFY ON ORACLE: Windows' order and whether it lists link-local addresses). None while
 * the stack has no IPv6.
 */
#define MSAFD_MAX_IPV6_ADDRESSES 64

static
DWORD
MsafdQueryIpv6Addresses(
    _Out_writes_(Max) PSOCKADDR_IN6 Out,
    _In_ DWORD Max)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Tcp");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    TCP_REQUEST_QUERY_INFORMATION_EX Request;
    PTCP_IPV6_TABLE_HEADER Header;
    PTCP_IPV6_ADDRESS_ROW Rows;
    HANDLE File;
    NTSTATUS Status;
    DWORD Count = 0, i, Size = 0x10000;

    Header = HeapAlloc(GlobalHeap, 0, Size);
    if (!Header)
        return 0;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&File, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &Attributes, &Iosb, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&Request, sizeof(Request));
        Request.ID.toi_class = INFO_CLASS_PROTOCOL;
        Request.ID.toi_type = INFO_TYPE_PROVIDER;
        Request.ID.toi_id = IP_IPV6_TABLE_ENTRY_ID;
        Request.ID.toi_entity.tei_entity = CL_NL_ENTITY;
        Request.ID.toi_entity.tei_instance = 0;
        Iosb.Information = 0;
        Status = NtDeviceIoControlFile(File, NULL, NULL, NULL, &Iosb, IOCTL_TCP_QUERY_INFORMATION_EX,
                                       &Request, sizeof(Request), Header, Size);
        if (Status == STATUS_PENDING)
        {
            NtWaitForSingleObject(File, FALSE, NULL);
            Status = Iosb.Status;
        }
        NtClose(File);

        if (NT_SUCCESS(Status) && Iosb.Information >= sizeof(*Header) && Header->Enabled &&
            Header->InterfaceCount <= Size / sizeof(TCP_IPV6_INTERFACE_ROW) &&
            Header->AddressCount <= Size / sizeof(TCP_IPV6_ADDRESS_ROW) &&
            sizeof(*Header) + Header->InterfaceCount * sizeof(TCP_IPV6_INTERFACE_ROW) +
                Header->AddressCount * sizeof(TCP_IPV6_ADDRESS_ROW) <= Iosb.Information)
        {
            Rows = (PTCP_IPV6_ADDRESS_ROW)((PUCHAR)(Header + 1) +
                                           Header->InterfaceCount * sizeof(TCP_IPV6_INTERFACE_ROW));
            for (i = 0; i < Header->AddressCount && Count < Max; i++)
            {
                static const UCHAR Loopback[16] = { 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,1 };
                PUCHAR A = Rows[i].Address;

                /* 4: NL_DAD_STATE IpDadStatePreferred */
                if (Rows[i].DadState != 4 || !memcmp(A, Loopback, 16))
                    continue;
                RtlZeroMemory(&Out[Count], sizeof(Out[Count]));
                Out[Count].sin6_family = AF_INET6;
                RtlCopyMemory(&Out[Count].sin6_addr, A, 16);
                if (A[0] == 0xFE && (A[1] & 0xC0) == 0x80)
                    Out[Count].sin6_scope_id = Rows[i].IfIndex;
                Count++;
            }
        }
    }

    HeapFree(GlobalHeap, 0, Header);
    return Count;
}

/*
 * SIO_ADDRESS_LIST_QUERY: the IPv4 addresses of the host, other than the loopback, as a
 * SOCKET_ADDRESS_LIST (an IPv6 socket: the IPv6 ones, MsafdQueryIpv6Addresses). The SOCKADDRs
 * follow the array of SOCKET_ADDRESS in the same buffer.
 */
INT
MsafdQueryAddressList(
    _In_ PSOCKET_INFORMATION Socket,
    _Out_writes_bytes_opt_(cbOutBuffer) LPVOID lpvOutBuffer,
    _In_ DWORD cbOutBuffer,
    _Out_ LPDWORD pcbRet)
{
    INTERFACE_INFO *Info = NULL;
    DWORD InfoSize = 16 * sizeof(INTERFACE_INFO), Returned = 0, Count = 0, Needed, i;
    BOOL Completion;
    PSOCKET_ADDRESS_LIST List;
    PSOCKADDR_IN Sockaddr;
    INT Errno = NO_ERROR;

    *pcbRet = 0;

    if (Socket->SharedData->AddressFamily == AF_INET)
    {
        /* The interface list of the helper DLL; it does not say how much room it needs */
        for (;;)
        {
            Info = HeapAlloc(GlobalHeap, 0, InfoSize);
            if (!Info)
                return WSAENOBUFS;

            Returned = 0;
            Completion = FALSE;
            Errno = Socket->HelperData->WSHIoctl(Socket->HelperContext, Socket->Handle,
                                                 Socket->TdiAddressHandle, Socket->TdiConnectionHandle,
                                                 SIO_GET_INTERFACE_LIST, NULL, 0, Info, InfoSize,
                                                 &Returned, NULL, NULL, &Completion);
            if (Errno != WSAEFAULT || InfoSize >= 1024 * sizeof(INTERFACE_INFO))
                break;

            HeapFree(GlobalHeap, 0, Info);
            Info = NULL;
            InfoSize *= 2;
        }

        if (Errno != NO_ERROR)
        {
            HeapFree(GlobalHeap, 0, Info);
            return Errno == WSAEFAULT ? WSAENOBUFS : Errno;
        }

        Returned /= sizeof(INTERFACE_INFO);
        for (i = 0; i < Returned; i++)
        {
            ULONG Address = Info[i].iiAddress.AddressIn.sin_addr.s_addr;

            if (Address != 0 && (Address & 0xFF) != 127)
                Count++;
        }
    }

    if (Socket->SharedData->AddressFamily == AF_INET6)
    {
        SOCKADDR_IN6 Six[MSAFD_MAX_IPV6_ADDRESSES];
        PSOCKADDR_IN6 Out6;

        Count = MsafdQueryIpv6Addresses(Six, RTL_NUMBER_OF(Six));
        Needed = FIELD_OFFSET(SOCKET_ADDRESS_LIST, Address) + Count * (sizeof(SOCKET_ADDRESS) + sizeof(SOCKADDR_IN6));
        *pcbRet = Needed;
        if (IS_INTRESOURCE(lpvOutBuffer))
            return WSAEFAULT;
        if (cbOutBuffer < sizeof(INT))
        {
            *pcbRet = 0;
            return WSAEINVAL;
        }
        if (cbOutBuffer < Needed)
            return WSAEFAULT;

        List = lpvOutBuffer;
        Out6 = (PSOCKADDR_IN6)((PUCHAR)List + FIELD_OFFSET(SOCKET_ADDRESS_LIST, Address) +
                               Count * sizeof(SOCKET_ADDRESS));
        List->iAddressCount = Count;
        for (i = 0; i < Count; i++)
        {
            Out6[i] = Six[i];
            List->Address[i].lpSockaddr = (LPSOCKADDR)&Out6[i];
            List->Address[i].iSockaddrLength = sizeof(SOCKADDR_IN6);
        }
        return NO_ERROR;
    }

    Needed = FIELD_OFFSET(SOCKET_ADDRESS_LIST, Address) +
             Count * (sizeof(SOCKET_ADDRESS) + sizeof(SOCKADDR_IN));
    *pcbRet = Needed;

    if (IS_INTRESOURCE(lpvOutBuffer))
    {
        Errno = WSAEFAULT;
    }
    else if (cbOutBuffer < sizeof(INT))
    {
        Errno = WSAEINVAL;
        *pcbRet = 0;
    }
    else if (cbOutBuffer < Needed)
    {
        Errno = WSAEFAULT;
    }
    else
    {
        List = lpvOutBuffer;
        Sockaddr = (PSOCKADDR_IN)((PUCHAR)List + FIELD_OFFSET(SOCKET_ADDRESS_LIST, Address) +
                                  Count * sizeof(SOCKET_ADDRESS));
        List->iAddressCount = Count;
        Count = 0;
        for (i = 0; Info && i < Returned; i++)
        {
            ULONG Address = Info[i].iiAddress.AddressIn.sin_addr.s_addr;

            if (Address == 0 || (Address & 0xFF) == 127)
                continue;

            RtlZeroMemory(Sockaddr, sizeof(*Sockaddr));
            Sockaddr->sin_family = AF_INET;
            Sockaddr->sin_addr.s_addr = Address;
            List->Address[Count].lpSockaddr = (LPSOCKADDR)Sockaddr;
            List->Address[Count].iSockaddrLength = sizeof(*Sockaddr);
            Sockaddr++;
            Count++;
        }
        Errno = NO_ERROR;
    }

    if (Info)
        HeapFree(GlobalHeap, 0, Info);
    return Errno;
}
