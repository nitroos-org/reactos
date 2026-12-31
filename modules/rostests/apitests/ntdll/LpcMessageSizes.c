/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LPC messages of 0, 1 and 4 bytes, a middle size and the maximum size over a port: connection
 *              request with connection data, datagrams, request/reply and reply-wait-receive. The
 *              server receives each message into a buffer that holds exactly that message and ends
 *              at the end of the accessible memory.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <process.h>

#define PORT_PAGE 0x1000
#define MAX_TOTAL 256
#define MAX_DATA  (MAX_TOTAL - sizeof(PORT_MESSAGE))
#define MID_DATA  100
#define CONN_SIG  0x5a17c0de

typedef struct _CONN_INFO
{
    ULONG Signature;
    UCHAR Bytes[12];
} CONN_INFO;

typedef struct _FULL_MESSAGE
{
    PORT_MESSAGE Header;
    UCHAR Data[MAX_DATA];
} FULL_MESSAGE;

static UNICODE_STRING PortName = RTL_CONSTANT_STRING(L"\\NtdllApitestLpcMessageSizesPort");
static const ULONG Sizes[] = { 0, 1, 4, MID_DATA, (ULONG)MAX_DATA };
#define SIZE_COUNT RTL_NUMBER_OF(Sizes)
#define LAST_SIZE  (SIZE_COUNT - 1)
static HANDLE ServerReady;

static UCHAR Pattern(ULONG Kind, ULONG Index)
{
    return (UCHAR)(Kind * 37 + Index * 3 + 1);
}

/* A buffer of Size bytes that ends where the accessible memory ends */
static PVOID EdgeBuffer(ULONG Size, PVOID *Region)
{
    PUCHAR Base = VirtualAlloc(NULL, 2 * PORT_PAGE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD Old;

    *Region = Base;
    if (!Base)
        return NULL;
    VirtualProtect(Base + PORT_PAGE, PORT_PAGE, PAGE_NOACCESS, &Old);
    return Base + PORT_PAGE - ALIGN_UP_BY(Size, sizeof(ULONG));
}

static PCSTR Name(PCSTR Kind, ULONG Index, PCHAR Buffer, SIZE_T BufferSize)
{
    _snprintf(Buffer, BufferSize - 1, "%s of %lu bytes", Kind, Sizes[Index]);
    Buffer[BufferSize - 1] = ANSI_NULL;
    return Buffer;
}

static ULONG ExactSize(ULONG DataLength)
{
    return sizeof(PORT_MESSAGE) + DataLength;
}

static void CheckData(PCSTR What, PORT_MESSAGE *Msg, ULONG Kind, ULONG Expected)
{
    PUCHAR Data = (PUCHAR)(Msg + 1);
    ULONG i;

    ok(Msg->u1.s1.DataLength == Expected, "%s: DataLength %u, expected %lu\n", What,
       Msg->u1.s1.DataLength, Expected);
    for (i = 0; i < Expected && i < Msg->u1.s1.DataLength; i++)
    {
        if (Data[i] != Pattern(Kind, i))
        {
            ok(0, "%s: byte %lu is %02x, expected %02x\n", What, i, Data[i], Pattern(Kind, i));
            break;
        }
    }
}

static UINT CALLBACK ServerThread(PVOID Parameter)
{
    HANDLE ServerPort = Parameter, Port = NULL;
    NTSTATUS Status;
    PVOID Region, Region2;
    PORT_MESSAGE *In, *Next;
    FULL_MESSAGE Reply;
    CONN_INFO *Info;
    ULONG i;
    PCSTR What;
    CHAR NameBuffer[40];

    /* Connection request with connection data */
    In = EdgeBuffer(ExactSize(sizeof(CONN_INFO)), &Region);
    ok(In != NULL, "no buffer\n");
    if (!In)
        return 0;
    SetEvent(ServerReady);
    Status = NtListenPort(ServerPort, In);
    ok_hex(Status, STATUS_SUCCESS);
    ok(In->u2.s2.Type == LPC_CONNECTION_REQUEST, "Type = %x\n", In->u2.s2.Type);
    ok(In->u1.s1.DataLength == sizeof(CONN_INFO), "DataLength = %u\n", In->u1.s1.DataLength);
    Info = (CONN_INFO *)(In + 1);
    ok(Info->Signature == CONN_SIG, "Signature = %lx\n", Info->Signature);
    for (i = 0; i < sizeof(Info->Bytes); i++)
        ok(Info->Bytes[i] == Pattern(9, i), "connection byte %lu is %02x\n", i, Info->Bytes[i]);

    Status = NtAcceptConnectPort(&Port, NULL, In, TRUE, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    VirtualFree(Region, 0, MEM_RELEASE);
    if (!NT_SUCCESS(Status))
        return 0;
    Status = NtCompleteConnectPort(Port);
    ok_hex(Status, STATUS_SUCCESS);

    /* Datagrams of every size */
    for (i = 0; i < SIZE_COUNT; i++)
    {
        In = EdgeBuffer(ExactSize(Sizes[i]), &Region);
        ok(In != NULL, "no buffer\n");
        if (!In)
            return 0;
        Status = NtReplyWaitReceivePort(Port, NULL, NULL, In);
        ok_hex(Status, STATUS_SUCCESS);
        ok(In->u2.s2.Type == LPC_DATAGRAM, "Type = %x\n", In->u2.s2.Type);
        What = Name("datagram", i, NameBuffer, sizeof(NameBuffer));
        CheckData(What, In, 1 + i, Sizes[i]);
        VirtualFree(Region, 0, MEM_RELEASE);
    }

    /* Requests answered with reply-wait-receive, the last one with a plain reply */
    In = EdgeBuffer(ExactSize(Sizes[0]), &Region);
    if (!In)
        return 0;
    Status = NtReplyWaitReceivePort(Port, NULL, NULL, In);
    ok_hex(Status, STATUS_SUCCESS);
    for (i = 0; i < SIZE_COUNT; i++)
    {
        ULONG j;

        What = Name("request", i, NameBuffer, sizeof(NameBuffer));
        ok(In->u2.s2.Type == LPC_REQUEST, "Type = %x\n", In->u2.s2.Type);
        CheckData(What, In, 11 + i, Sizes[i]);

        RtlZeroMemory(&Reply, sizeof(Reply));
        Reply.Header = *In;
        Reply.Header.u1.s1.DataLength = (CSHORT)Sizes[i];
        Reply.Header.u1.s1.TotalLength = (CSHORT)ExactSize(Sizes[i]);
        for (j = 0; j < Sizes[i]; j++)
            Reply.Data[j] = Pattern(21 + i, j);

        if (i < LAST_SIZE)
        {
            Next = EdgeBuffer(ExactSize(Sizes[i + 1]), &Region2);
            if (!Next)
                return 0;
            Status = NtReplyWaitReceivePort(Port, NULL, &Reply.Header, Next);
            ok_hex(Status, STATUS_SUCCESS);
            VirtualFree(Region, 0, MEM_RELEASE);
            Region = Region2;
            In = Next;
        }
        else
        {
            Status = NtReplyPort(Port, &Reply.Header);
            ok_hex(Status, STATUS_SUCCESS);
            VirtualFree(Region, 0, MEM_RELEASE);
        }
    }

    NtClose(Port);
    return 0;
}

static UINT CALLBACK ClientThread(PVOID Parameter)
{
    HANDLE Port;
    NTSTATUS Status;
    SECURITY_QUALITY_OF_SERVICE Qos;
    CONN_INFO Info;
    ULONG InfoLength = sizeof(Info), i, j;
    FULL_MESSAGE Request, Reply;
    PCSTR What;
    CHAR NameBuffer[40];

    WaitForSingleObject(ServerReady, 10000);

    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityIdentification;
    Qos.EffectiveOnly = TRUE;
    Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;

    Info.Signature = CONN_SIG;
    for (i = 0; i < sizeof(Info.Bytes); i++)
        Info.Bytes[i] = Pattern(9, i);
    Status = NtConnectPort(&Port, &PortName, &Qos, NULL, NULL, NULL, &Info, &InfoLength);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return 0;

    for (i = 0; i < SIZE_COUNT; i++)
    {
        RtlZeroMemory(&Request, sizeof(Request));
        Request.Header.u1.s1.DataLength = (CSHORT)Sizes[i];
        Request.Header.u1.s1.TotalLength = (CSHORT)ExactSize(Sizes[i]);
        for (j = 0; j < Sizes[i]; j++)
            Request.Data[j] = Pattern(1 + i, j);
        Status = NtRequestPort(Port, &Request.Header);
        ok_hex(Status, STATUS_SUCCESS);
    }

    for (i = 0; i < SIZE_COUNT; i++)
    {
        What = Name("reply", i, NameBuffer, sizeof(NameBuffer));
        RtlZeroMemory(&Request, sizeof(Request));
        RtlZeroMemory(&Reply, sizeof(Reply));
        Request.Header.u1.s1.DataLength = (CSHORT)Sizes[i];
        Request.Header.u1.s1.TotalLength = (CSHORT)ExactSize(Sizes[i]);
        for (j = 0; j < Sizes[i]; j++)
            Request.Data[j] = Pattern(11 + i, j);
        Status = NtRequestWaitReplyPort(Port, &Request.Header, &Reply.Header);
        ok_hex(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            ok(Reply.Header.u2.s2.Type == LPC_REPLY, "%s: Type = %x\n", What, Reply.Header.u2.s2.Type);
            CheckData(What, &Reply.Header, 21 + i, Sizes[i]);
        }
    }

    NtClose(Port);
    return 0;
}

START_TEST(LpcMessageSizes)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE ServerPort, Threads[2];
    UINT ServerId, ClientId;
    BOOL bIsWow64 = FALSE;

    IsWow64Process(GetCurrentProcess(), &bIsWow64);
    if (bIsWow64)
    {
        skip("LPC message layout differs on WOW64\n");
        return;
    }

    ServerReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    InitializeObjectAttributes(&ObjectAttributes, &PortName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreatePort(&ServerPort, &ObjectAttributes, sizeof(CONN_INFO), MAX_TOTAL, 16 * MAX_TOTAL);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        skip("no port\n");
        return;
    }

    Threads[0] = (HANDLE)_beginthreadex(NULL, 0, ServerThread, ServerPort, 0, &ServerId);
    Threads[1] = (HANDLE)_beginthreadex(NULL, 0, ClientThread, NULL, 0, &ClientId);
    ok(Threads[0] && Threads[1], "threads\n");
    if (Threads[0] && Threads[1])
    {
        DWORD Wait = WaitForMultipleObjects(2, Threads, TRUE, 30000);
        ok(Wait == WAIT_OBJECT_0, "wait returned %lu\n", Wait);
    }
    CloseHandle(Threads[0]);
    CloseHandle(Threads[1]);
    NtClose(ServerPort);
    CloseHandle(ServerReady);
}
