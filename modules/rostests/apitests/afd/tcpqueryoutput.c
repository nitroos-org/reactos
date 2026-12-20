/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     IOCTL_TCP_QUERY_INFORMATION_EX: a UDP socket's rows are written whole (padding zero) and nothing past
 *              them; the query without an output buffer (the size query) gives the size of the answer and refuses an
 *              input it cannot read
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * Output buffers are filled with a pattern first. The owner-module row (IP_SPECIFIC_MODULE_ENTRY_ID) has padding
 * when its 64-bit fields are 8-byte aligned (160 bytes: 4 bytes after the process id, 4 after the flags); a 152-byte
 * row has none and only its size and fields are checked. The statuses are this driver's; Windows is not measured.
 * Nothing returned by the driver is printed beyond counts and pass/fail.
 */

#include "precomp.h"
#include <tdiinfo.h>

#define PATTERN     0xA5
#define ROW_ALIGNED 160     /* the owner-module row with 8-byte aligned 64-bit fields */
#define ROW_PACKED  152     /* the same row with 4-byte aligned ones */

typedef struct _TQ_UDP_ROW
{
    ULONG LocalAddr;
    ULONG LocalPort;
    ULONG OwningPid;
} TQ_UDP_ROW;

static BOOL AllAre(const UCHAR *Buffer, SIZE_T Length, UCHAR Value)
{
    SIZE_T i;

    for (i = 0; i < Length; i++)
        if (Buffer[i] != Value)
            return FALSE;
    return TRUE;
}

static NTSTATUS TqIoctl(HANDLE File, PVOID In, ULONG InLen, PVOID Out, ULONG OutLen, PULONG_PTR Information)
{
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE Event;

    Status = NtCreateEvent(&Event, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;
    Iosb.Status = STATUS_PENDING;
    Iosb.Information = 0;
    Status = NtDeviceIoControlFile(File, Event, NULL, NULL, &Iosb, IOCTL_TCP_QUERY_INFORMATION_EX, In, InLen, Out,
                                   OutLen);
    if (Status == STATUS_PENDING)
    {
        NtWaitForSingleObject(Event, FALSE, NULL);
        Status = Iosb.Status;
    }
    if (Information)
        *Information = Iosb.Information;
    NtClose(Event);
    return Status;
}

static void TqRequest(TCP_REQUEST_QUERY_INFORMATION_EX *Req, ULONG Entity, ULONG Instance, ULONG Class, ULONG Id)
{
    RtlZeroMemory(Req, sizeof(*Req));
    Req->ID.toi_entity.tei_entity = Entity;
    Req->ID.toi_entity.tei_instance = Instance;
    Req->ID.toi_class = Class;
    Req->ID.toi_type = INFO_TYPE_PROVIDER;
    Req->ID.toi_id = Id;
}

static NTSTATUS TqQuery(HANDLE Tcp, ULONG Entity, ULONG Instance, ULONG Class, ULONG Id, PVOID Out, ULONG OutLen,
                        PULONG_PTR Returned)
{
    TCP_REQUEST_QUERY_INFORMATION_EX Req;

    TqRequest(&Req, Entity, Instance, Class, Id);
    return TqIoctl(Tcp, &Req, sizeof(Req), Out, OutLen, Returned);
}

static NTSTATUS TqOpenTcp(PHANDLE Handle)
{
    UNICODE_STRING Us;
    OBJECT_ATTRIBUTES Oa;
    IO_STATUS_BLOCK Iosb;

    RtlInitUnicodeString(&Us, L"\\Device\\Tcp");
    InitializeObjectAttributes(&Oa, &Us, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtCreateFile(Handle, FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, &Oa, &Iosb, NULL, 0,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, 0, NULL, 0);
}

/* The CL_TL entity of this process's UDP socket on PORT (network order), or MAXULONG */
static ULONG TqFindEntity(HANDLE Tcp, USHORT Port)
{
    TDIEntityID *List;
    ULONG_PTR Returned = 0;
    ULONG Count, i, Instance = MAXULONG;
    TQ_UDP_ROW Row;
    NTSTATUS Status;

    List = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096 * sizeof(TDIEntityID));
    if (!List)
        return MAXULONG;
    Status = TqQuery(Tcp, GENERIC_ENTITY, 0, INFO_CLASS_GENERIC, ENTITY_LIST_ID, List, 4096 * sizeof(TDIEntityID),
                     &Returned);
    if (NT_SUCCESS(Status) && Returned <= 4096 * sizeof(TDIEntityID))
    {
        Count = (ULONG)(Returned / sizeof(TDIEntityID));
        for (i = 0; i < Count; i++)
        {
            if (List[i].tei_entity != CL_TL_ENTITY)
                continue;
            RtlZeroMemory(&Row, sizeof(Row));
            Returned = 0;
            Status = TqQuery(Tcp, CL_TL_ENTITY, List[i].tei_instance, INFO_CLASS_PROTOCOL, IP_MIB_ADDRTABLE_ENTRY_ID,
                             &Row, sizeof(Row), &Returned);
            if (!NT_SUCCESS(Status) || Returned < sizeof(Row))
                continue;
            if (((USHORT)Row.LocalPort == Port || (USHORT)Row.LocalPort == ntohs(Port)) &&
                Row.OwningPid == GetCurrentProcessId())
            {
                Instance = List[i].tei_instance;
                break;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, List);
    return Instance;
}

/* The owner-module row: its size, its fields, zero padding, nothing written past it; the owner-pid row likewise */
static void TestRows(HANDLE Tcp, ULONG Instance, USHORT Port)
{
    UCHAR Buffer[256];
    ULONG_PTR Returned;
    TQ_UDP_ROW *Row = (TQ_UDP_ROW *)Buffer;
    NTSTATUS Status;
    ULONG Pass;

    for (Pass = 0; Pass < 8; Pass++)
    {
        memset(Buffer, PATTERN, sizeof(Buffer));
        Returned = 0;
        Status = TqQuery(Tcp, CL_TL_ENTITY, Instance, INFO_CLASS_PROTOCOL, IP_SPECIFIC_MODULE_ENTRY_ID, Buffer,
                         sizeof(Buffer), &Returned);
        ok(Status == STATUS_SUCCESS, "owner-module row: 0x%lx\n", Status);
        if (!NT_SUCCESS(Status))
            return;
        ok(Returned == ROW_ALIGNED || Returned == ROW_PACKED, "owner-module row: %Iu bytes\n", Returned);
        if (Returned != ROW_ALIGNED && Returned != ROW_PACKED)
            return;
        ok(((USHORT)Row->LocalPort == Port || (USHORT)Row->LocalPort == ntohs(Port)) &&
           Row->OwningPid == GetCurrentProcessId(), "owner-module row: not this socket's\n");
        if (Returned == ROW_ALIGNED)
        {
            ok(AllAre(Buffer + 12, 4, 0), "owner-module row: padding after the process id not zero\n");
            ok(AllAre(Buffer + 28, 4, 0), "owner-module row: padding after the flags not zero\n");
        }
        ok(AllAre(Buffer + Returned, sizeof(Buffer) - Returned, PATTERN), "owner-module row: written past the row\n");
    }

    memset(Buffer, PATTERN, sizeof(Buffer));
    Returned = 0;
    Status = TqQuery(Tcp, CL_TL_ENTITY, Instance, INFO_CLASS_PROTOCOL, IP_MIB_ADDRTABLE_ENTRY_ID, Buffer,
                     sizeof(Buffer), &Returned);
    ok(Status == STATUS_SUCCESS, "owner-pid row: 0x%lx\n", Status);
    ok(Returned == sizeof(TQ_UDP_ROW), "owner-pid row: %Iu bytes\n", Returned);
    ok(AllAre(Buffer + sizeof(TQ_UDP_ROW), sizeof(Buffer) - sizeof(TQ_UDP_ROW), PATTERN),
       "owner-pid row: written past the row\n");
}

/* The size query (no output buffer) gives the size of the answer; a short output buffer is not written */
static void TestSizeQuery(HANDLE Tcp, ULONG Instance)
{
    TCP_REQUEST_QUERY_INFORMATION_EX Req, *Gone;
    UCHAR Buffer[256];
    ULONG_PTR Full = 0, Returned;
    NTSTATUS Status;

    memset(Buffer, PATTERN, sizeof(Buffer));
    Status = TqQuery(Tcp, CL_TL_ENTITY, Instance, INFO_CLASS_PROTOCOL, IP_SPECIFIC_MODULE_ENTRY_ID, Buffer,
                     sizeof(Buffer), &Full);
    if (!NT_SUCCESS(Status) || Full == 0 || Full > sizeof(Buffer))
    {
        skip("no owner-module row (0x%lx)\n", Status);
        return;
    }

    TqRequest(&Req, CL_TL_ENTITY, Instance, INFO_CLASS_PROTOCOL, IP_SPECIFIC_MODULE_ENTRY_ID);
    Returned = 0;
    Status = TqIoctl(Tcp, &Req, sizeof(Req), NULL, 0, &Returned);
    ok(Status == STATUS_SUCCESS, "size query: 0x%lx\n", Status);
    ok(Returned == Full, "size query: %Iu, expected %Iu\n", Returned, Full);

    /* twice more: the input is read each time */
    Returned = 0;
    Status = TqIoctl(Tcp, &Req, sizeof(Req), NULL, 0, &Returned);
    ok(Status == STATUS_SUCCESS && Returned == Full, "size query again: 0x%lx, %Iu\n", Status, Returned);

    memset(Buffer, PATTERN, sizeof(Buffer));
    Status = TqIoctl(Tcp, &Req, sizeof(Req), Buffer, (ULONG)Full - 1, &Returned);
    ok(Status == STATUS_SUCCESS, "short output buffer: 0x%lx\n", Status);
    ok(AllAre(Buffer, sizeof(Buffer), PATTERN), "short output buffer: written\n");

    /* an input that is not there: refused, both with and without an output buffer */
    Gone = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (Gone)
    {
        VirtualFree(Gone, 0, MEM_RELEASE);
        Status = TqIoctl(Tcp, Gone, sizeof(Req), NULL, 0, &Returned);
        ok(!NT_SUCCESS(Status), "size query with an input that is not there: 0x%lx\n", Status);
        memset(Buffer, PATTERN, sizeof(Buffer));
        Status = TqIoctl(Tcp, Gone, sizeof(Req), Buffer, sizeof(Buffer), &Returned);
        ok(!NT_SUCCESS(Status), "query with an input that is not there: 0x%lx\n", Status);
        ok(AllAre(Buffer, sizeof(Buffer), PATTERN), "query with an input that is not there: written\n");
    }

    /* the request still works afterwards */
    memset(Buffer, PATTERN, sizeof(Buffer));
    Status = TqQuery(Tcp, CL_TL_ENTITY, Instance, INFO_CLASS_PROTOCOL, IP_SPECIFIC_MODULE_ENTRY_ID, Buffer,
                     sizeof(Buffer), &Returned);
    ok(Status == STATUS_SUCCESS && Returned == Full, "query afterwards: 0x%lx, %Iu\n", Status, Returned);
}

START_TEST(tcpqueryoutput)
{
    struct sockaddr_in A;
    int Len = sizeof(A);
    WSADATA Wsa;
    HANDLE Tcp;
    SOCKET S;
    ULONG Instance;

    if (WSAStartup(MAKEWORD(2, 2), &Wsa) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }
    S = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(S != INVALID_SOCKET, "socket: %d\n", WSAGetLastError());
    if (S == INVALID_SOCKET)
        goto Done;
    RtlZeroMemory(&A, sizeof(A));
    A.sin_family = AF_INET;
    A.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(S, (struct sockaddr *)&A, sizeof(A)) != 0 || getsockname(S, (struct sockaddr *)&A, &Len) != 0)
    {
        ok(0, "bind/getsockname: %d\n", WSAGetLastError());
        closesocket(S);
        goto Done;
    }
    if (!NT_SUCCESS(TqOpenTcp(&Tcp)))
    {
        ok(0, "open \\Device\\Tcp failed\n");
        closesocket(S);
        goto Done;
    }
    Instance = TqFindEntity(Tcp, A.sin_port);
    ok(Instance != MAXULONG, "the socket's entity was not found\n");
    if (Instance != MAXULONG)
    {
        TestRows(Tcp, Instance, A.sin_port);
        TestSizeQuery(Tcp, Instance);
    }
    NtClose(Tcp);
    closesocket(S);
Done:
    WSACleanup();
}
