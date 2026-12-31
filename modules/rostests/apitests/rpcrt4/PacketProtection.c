/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The authentication level agreed for a connection decides how each packet is checked, in both directions
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A server and a client of this process talk over ncacn_ip_tcp (127.0.0.1) and ncacn_np through a relay, also of this
 * process, which passes the packets on one by one. Unaltered, calls work at every level. When the relay changes the
 * level, the service or the context id in the verifier of a packet, or takes the verifier away, the call fails: an
 * altered request does not reach the server routine, an altered response is not returned to the caller, and a client
 * whose bind_ack lost its token sends no request. The next call, unaltered, works.
 */

#include <apitest.h>

#include <stdio.h>
#include <winsock2.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>

#define PKT_REQUEST     0
#define PKT_RESPONSE    2
#define PKT_FAULT       3
#define PKT_BIND        11
#define PKT_BIND_ACK    12
#define PKT_ALTER       14
#define PKT_AUTH3       16

#define FLAG_LAST       2

#define SMALL_SIZE      3
#define BIG_SIZE        12000

#define MAX_PDU         65536

/* what the relay does to the packets of one type */
enum action
{
    PASS,
    SET_LEVEL,          /* the level in the verifier */
    SET_SERVICE,        /* the authentication service in the verifier */
    CHANGE_CONTEXT,     /* the context id in the verifier */
    REMOVE_VERIFIER,    /* the packet ends before its verifier */
    REPLACE_BY_FAULT    /* a fault without a verifier comes instead */
};

typedef struct
{
    BYTE Type;          /* the packets that are altered */
    enum action Action;
    ULONG Value;
    LONG Skip;          /* fragments of this type that pass before */
} ALTERATION;

typedef struct
{
    SOCKET Socket;      /* INVALID_SOCKET: a pipe */
    HANDLE Pipe;
} CHANNEL;

typedef struct
{
    BOOL Tcp;
    char Endpoint[64];      /* of the relay: what the client connects to */
    SOCKET Listener;
    HANDLE Thread;
    volatile LONG Stop;
    ALTERATION Alter;
    volatile LONG Altered;  /* packets that were altered */
    volatile LONG Requests; /* request fragments the client sent */
} RELAY;

typedef struct
{
    RELAY *Relay;
    CHANNEL Client;
} RELAY_CONNECTION;

static const RPC_SYNTAX_IDENTIFIER NdrSyntax =
{
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
};
static const GUID InterfaceGuid = { 0x5ec0ad40, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 1 } };

static RPC_SERVER_INTERFACE ServerIf;
static RPC_CLIENT_INTERFACE ClientIf;
static RPC_DISPATCH_TABLE DispatchTable;
static char PipeEndpoint[64], TcpEndpoint[16];
static volatile LONG ServerCalls;
static ULONG NextRelay;

static void WINAPI Dispatch(PRPC_MESSAGE Msg)
{
    const BYTE *Data = Msg->Buffer;
    ULONG i, Sum = 0;

    InterlockedIncrement(&ServerCalls);
    for (i = 0; i < Msg->BufferLength; i++)
        Sum += Data[i];
    Msg->BufferLength = sizeof(ULONG);
    if (I_RpcGetBuffer(Msg) == RPC_S_OK)
        *(ULONG *)Msg->Buffer = Sum;
}

static BOOL ChannelRead(CHANNEL *Channel, BYTE *Buffer, ULONG Length)
{
    ULONG Got = 0;

    while (Got < Length)
    {
        DWORD Read = 0;

        if (Channel->Socket != INVALID_SOCKET)
        {
            int Ret = recv(Channel->Socket, (char *)Buffer + Got, Length - Got, 0);
            if (Ret <= 0)
                return FALSE;
            Read = Ret;
        }
        else if (!ReadFile(Channel->Pipe, Buffer + Got, Length - Got, &Read, NULL) || !Read)
            return FALSE;
        Got += Read;
    }
    return TRUE;
}

static BOOL ChannelWrite(CHANNEL *Channel, const BYTE *Buffer, ULONG Length)
{
    DWORD Written;

    if (Channel->Socket != INVALID_SOCKET)
        return send(Channel->Socket, (const char *)Buffer, Length, 0) == (int)Length;
    return WriteFile(Channel->Pipe, Buffer, Length, &Written, NULL) && Written == Length;
}

static void ChannelClose(CHANNEL *Channel, BOOL ServerEnd)
{
    if (Channel->Socket != INVALID_SOCKET)
        closesocket(Channel->Socket);
    else if (Channel->Pipe != INVALID_HANDLE_VALUE)
    {
        if (ServerEnd)
        {
            FlushFileBuffers(Channel->Pipe);
            DisconnectNamedPipe(Channel->Pipe);
        }
        CloseHandle(Channel->Pipe);
    }
}

static BOOL ReadPdu(CHANNEL *Channel, BYTE *Pdu)
{
    ULONG Length;

    if (!ChannelRead(Channel, Pdu, 16))
        return FALSE;
    Length = *(USHORT *)(Pdu + 8);
    return Length >= 16 && ChannelRead(Channel, Pdu + 16, Length - 16);
}

static void AlterPdu(RELAY *Relay, BYTE *Pdu)
{
    USHORT FragLength = *(USHORT *)(Pdu + 8), AuthLength = *(USHORT *)(Pdu + 10);
    BYTE *Verifier = Pdu + FragLength - AuthLength - 8;

    if (Relay->Alter.Action == PASS || Pdu[2] != Relay->Alter.Type)
        return;
    if (Relay->Alter.Action == REPLACE_BY_FAULT)
    {
        ULONG CallId = *(ULONG *)(Pdu + 12);

        memset(Pdu, 0, 32);
        Pdu[0] = 5;
        Pdu[2] = PKT_FAULT;
        Pdu[3] = 3; /* first and last fragment */
        Pdu[4] = 0x10;
        *(USHORT *)(Pdu + 8) = 32;
        *(ULONG *)(Pdu + 12) = CallId;
        *(ULONG *)(Pdu + 24) = Relay->Alter.Value;
        InterlockedIncrement(&Relay->Altered);
        return;
    }
    if (!AuthLength || InterlockedDecrement(&Relay->Alter.Skip) >= 0)
        return;
    switch (Relay->Alter.Action)
    {
        case SET_SERVICE:
            Verifier[0] = (BYTE)Relay->Alter.Value;
            break;
        case SET_LEVEL:
            Verifier[1] = (BYTE)Relay->Alter.Value;
            break;
        case CHANGE_CONTEXT:
            *(ULONG *)(Verifier + 4) += 1;
            break;
        case REMOVE_VERIFIER:
            *(USHORT *)(Pdu + 8) = FragLength - AuthLength - 8;
            *(USHORT *)(Pdu + 10) = 0;
            break;
        default:
            return;
    }
    InterlockedIncrement(&Relay->Altered);
}

static BOOL PassPdu(RELAY *Relay, BYTE *Pdu, CHANNEL *To)
{
    AlterPdu(Relay, Pdu);
    return ChannelWrite(To, Pdu, *(USHORT *)(Pdu + 8));
}

static BOOL ConnectServer(RELAY *Relay, CHANNEL *Server)
{
    char Name[128];

    Server->Socket = INVALID_SOCKET;
    Server->Pipe = INVALID_HANDLE_VALUE;
    if (Relay->Tcp)
    {
        struct sockaddr_in Address;

        memset(&Address, 0, sizeof(Address));
        Address.sin_family = AF_INET;
        Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        Address.sin_port = htons((u_short)atoi(TcpEndpoint));
        Server->Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        return Server->Socket != INVALID_SOCKET && !connect(Server->Socket, (struct sockaddr *)&Address, sizeof(Address));
    }
    sprintf(Name, "\\\\.%s", PipeEndpoint);
    if (!WaitNamedPipeA(Name, 5000))
        return FALSE;
    Server->Pipe = CreateFileA(Name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    return Server->Pipe != INVALID_HANDLE_VALUE;
}

/* One packet at a time: what the client sends goes on to the server; a bind, an alter_context and the last fragment of a
 * request have an answer, which goes back. */
static DWORD WINAPI RelayConnectionThread(PVOID Param)
{
    RELAY_CONNECTION *Connection = Param;
    RELAY *Relay = Connection->Relay;
    CHANNEL Server;
    BYTE *Pdu = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MAX_PDU);

    if (ConnectServer(Relay, &Server) && Pdu)
    {
        while (ReadPdu(&Connection->Client, Pdu))
        {
            BYTE Type = Pdu[2];
            BOOL Last = (Pdu[3] & FLAG_LAST) != 0;

            if (Type == PKT_REQUEST)
                InterlockedIncrement(&Relay->Requests);
            if (!PassPdu(Relay, Pdu, &Server))
                break;
            if (Type != PKT_BIND && Type != PKT_ALTER && !(Type == PKT_REQUEST && Last))
                continue;
            do
            {
                if (!ReadPdu(&Server, Pdu))
                    goto done;
                Last = (Pdu[3] & FLAG_LAST) != 0;
                if (!PassPdu(Relay, Pdu, &Connection->Client))
                    goto done;
            } while (!Last);
        }
    }
done:
    ChannelClose(&Server, FALSE);
    ChannelClose(&Connection->Client, TRUE);
    HeapFree(GetProcessHeap(), 0, Pdu);
    HeapFree(GetProcessHeap(), 0, Connection);
    return 0;
}

static void StartConnection(RELAY *Relay, SOCKET Socket, HANDLE Pipe)
{
    RELAY_CONNECTION *Connection = HeapAlloc(GetProcessHeap(), 0, sizeof(*Connection));

    Connection->Relay = Relay;
    Connection->Client.Socket = Socket;
    Connection->Client.Pipe = Pipe;
    CloseHandle(CreateThread(NULL, 0, RelayConnectionThread, Connection, 0, NULL));
}

static HANDLE CreateRelayPipe(RELAY *Relay)
{
    char Name[128];

    sprintf(Name, "\\\\.%s", Relay->Endpoint);
    return CreateNamedPipeA(Name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_BYTE | PIPE_WAIT,
                            PIPE_UNLIMITED_INSTANCES, 8192, 8192, 0, NULL);
}

static DWORD WINAPI RelayTcpThread(PVOID Param)
{
    RELAY *Relay = Param;
    SOCKET Socket;

    while ((Socket = accept(Relay->Listener, NULL, NULL)) != INVALID_SOCKET)
        StartConnection(Relay, Socket, INVALID_HANDLE_VALUE);
    return 0;
}

static HANDLE FirstPipe;

static DWORD WINAPI RelayPipeThread(PVOID Param)
{
    RELAY *Relay = Param;
    HANDLE Pipe = FirstPipe, Next;

    while (Pipe != INVALID_HANDLE_VALUE)
    {
        if (!ConnectNamedPipe(Pipe, NULL) && GetLastError() != ERROR_PIPE_CONNECTED)
            break;
        if (Relay->Stop)
            break;
        /* the next client finds a free instance at once */
        Next = CreateRelayPipe(Relay);
        StartConnection(Relay, INVALID_SOCKET, Pipe);
        Pipe = Next;
    }
    if (Pipe != INVALID_HANDLE_VALUE)
        CloseHandle(Pipe);
    return 0;
}

/* A relay for one row: an endpoint of its own, so that no idle connection of another row is used again. The memory of a
 * relay stays until the process ends: an idle connection may still use it. */
static RELAY *StartRelay(BOOL Tcp)
{
    RELAY *Relay = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Relay));

    Relay->Tcp = Tcp;
    Relay->Listener = INVALID_SOCKET;
    if (Tcp)
    {
        struct sockaddr_in Address;
        int Length = sizeof(Address);

        memset(&Address, 0, sizeof(Address));
        Address.sin_family = AF_INET;
        Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        Relay->Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (bind(Relay->Listener, (struct sockaddr *)&Address, sizeof(Address)) || listen(Relay->Listener, 5) ||
            getsockname(Relay->Listener, (struct sockaddr *)&Address, &Length))
        {
            ok(0, "no socket for the relay (%d)\n", WSAGetLastError());
            return NULL;
        }
        sprintf(Relay->Endpoint, "%u", ntohs(Address.sin_port));
        Relay->Thread = CreateThread(NULL, 0, RelayTcpThread, Relay, 0, NULL);
    }
    else
    {
        sprintf(Relay->Endpoint, "\\pipe\\rpcrt4_relay_%lu_%lu", GetCurrentProcessId(), ++NextRelay);
        FirstPipe = CreateRelayPipe(Relay);
        if (FirstPipe == INVALID_HANDLE_VALUE)
        {
            ok(0, "no pipe for the relay (%lu)\n", GetLastError());
            return NULL;
        }
        Relay->Thread = CreateThread(NULL, 0, RelayPipeThread, Relay, 0, NULL);
    }
    return Relay;
}

static void StopRelay(RELAY *Relay)
{
    Relay->Stop = TRUE;
    if (Relay->Tcp)
        closesocket(Relay->Listener);
    else
    {
        char Name[128];
        HANDLE Pipe;

        sprintf(Name, "\\\\.%s", Relay->Endpoint);
        Pipe = CreateFileA(Name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (Pipe != INVALID_HANDLE_VALUE)
            CloseHandle(Pipe);
    }
    ok(WaitForSingleObject(Relay->Thread, 10000) == WAIT_OBJECT_0, "the relay did not stop\n");
    CloseHandle(Relay->Thread);
}

static RPC_BINDING_HANDLE MakeBinding(RELAY *Relay, ULONG Level, ULONG Service)
{
    RPC_CSTR String = NULL;
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_STATUS Status;

    Status = RpcStringBindingComposeA(NULL, (RPC_CSTR)(Relay->Tcp ? "ncacn_ip_tcp" : "ncacn_np"),
                                      (RPC_CSTR)(Relay->Tcp ? "127.0.0.1" : NULL), (RPC_CSTR)Relay->Endpoint, NULL,
                                      &String);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcBindingFromStringBindingA(String, &Binding);
    ok_eq_hex(Status, RPC_S_OK);
    RpcStringFreeA(&String);
    Status = RpcBindingSetAuthInfoW(Binding, NULL, Level, Service, NULL, 0);
    ok_eq_hex(Status, RPC_S_OK);
    return Binding;
}

static RPC_STATUS Call(RPC_BINDING_HANDLE Binding, ULONG Length, BOOL *Correct)
{
    RPC_MESSAGE Msg;
    RPC_STATUS Status;
    ULONG i, Sum = 0;

    memset(&Msg, 0, sizeof(Msg));
    Msg.Handle = Binding;
    Msg.RpcInterfaceInformation = &ClientIf;
    Msg.DataRepresentation = 0x10;
    Msg.BufferLength = Length;
    *Correct = FALSE;

    Status = I_RpcGetBuffer(&Msg);
    if (Status != RPC_S_OK)
        return Status;
    for (i = 0; i < Length; i++)
        Sum += ((BYTE *)Msg.Buffer)[i] = (BYTE)(i * 7 + 3);
    Status = I_RpcSendReceive(&Msg);
    /* a call that failed has taken the message */
    if (Status == RPC_S_OK)
    {
        *Correct = Msg.BufferLength >= sizeof(ULONG) && *(ULONG *)Msg.Buffer == Sum;
        I_RpcFreeBuffer(&Msg);
    }
    return Status;
}

/* calls that nobody alters work at every level */
static void TestUnaltered(BOOL Tcp, ULONG Service)
{
    ULONG Level;

    for (Level = RPC_C_AUTHN_LEVEL_CONNECT; Level <= RPC_C_AUTHN_LEVEL_PKT_PRIVACY; Level++)
    {
        RELAY *Relay = StartRelay(Tcp);
        RPC_BINDING_HANDLE Binding;
        RPC_STATUS Status;
        BOOL Correct;

        if (!Relay)
            return;
        Binding = MakeBinding(Relay, Level, Service);
        ServerCalls = 0;
        Status = Call(Binding, SMALL_SIZE, &Correct);
        ok(Status == RPC_S_OK && Correct, "tcp %d service %lu level %lu: status %ld correct %d\n", Tcp, Service, Level,
           (long)Status, Correct);
        Status = Call(Binding, BIG_SIZE, &Correct);
        ok(Status == RPC_S_OK && Correct, "tcp %d service %lu level %lu: large call status %ld correct %d\n", Tcp, Service,
           Level, (long)Status, Correct);
        ok_eq_long(ServerCalls, 2L);
        ok(Relay->Requests >= 4, "tcp %d level %lu: %ld request fragments\n", Tcp, Level, Relay->Requests);
        RpcBindingFree(&Binding);
        StopRelay(Relay);
    }
}

static void TestAltered(BOOL Tcp, ULONG Level, ULONG Length, const ALTERATION *Alter)
{
    RELAY *Relay = StartRelay(Tcp);
    RPC_BINDING_HANDLE Binding;
    RPC_STATUS Status;
    BOOL Correct;

    if (!Relay)
        return;
    Binding = MakeBinding(Relay, Level, RPC_C_AUTHN_WINNT);
    Relay->Alter = *Alter;
    ServerCalls = 0;

    Status = Call(Binding, Length, &Correct);
    ok(Relay->Altered > 0, "tcp %d level %lu length %lu type %u action %d: no packet was altered\n", Tcp, Level, Length,
       Alter->Type, Alter->Action);
    ok(Status != RPC_S_OK, "tcp %d level %lu length %lu type %u action %d value %lu: the call succeeded\n", Tcp, Level,
       Length, Alter->Type, Alter->Action, Alter->Value);
    trace("tcp %d level %lu length %lu type %u action %d value %lu: status %ld\n", Tcp, Level, Length, Alter->Type,
          Alter->Action, Alter->Value, (long)Status);
    /* only the answer was altered: the routine ran; everything else is refused before it */
    if (Alter->Type == PKT_RESPONSE)
        ok_eq_long(ServerCalls, 1L);
    else
        ok_eq_long(ServerCalls, 0L);
    if (Alter->Type == PKT_BIND_ACK)
        ok_eq_long(Relay->Requests, 0L);

    /* the binding is still good, and so is the server */
    Relay->Alter.Action = PASS;
    Status = Call(Binding, Length, &Correct);
    ok(Status == RPC_S_OK && Correct, "tcp %d level %lu type %u action %d: the next call: status %ld correct %d\n", Tcp,
       Level, Alter->Type, Alter->Action, (long)Status, Correct);

    RpcBindingFree(&Binding);
    StopRelay(Relay);
}

static void TestAlterations(BOOL Tcp)
{
    static const ULONG Levels[] = { RPC_C_AUTHN_LEVEL_PKT, RPC_C_AUTHN_LEVEL_PKT_INTEGRITY, RPC_C_AUTHN_LEVEL_PKT_PRIVACY };
    static const BYTE Types[] = { PKT_REQUEST, PKT_RESPONSE };
    ALTERATION Alter;
    ULONG i, t, Value;

    for (i = 0; i < ARRAYSIZE(Levels); i++)
    {
        for (t = 0; t < ARRAYSIZE(Types); t++)
        {
            memset(&Alter, 0, sizeof(Alter));
            Alter.Type = Types[t];

            /* every other level, higher and lower ones, and values that are none */
            Alter.Action = SET_LEVEL;
            for (Value = 0; Value <= RPC_C_AUTHN_LEVEL_PKT_PRIVACY + 1; Value++)
            {
                if (Value == Levels[i])
                    continue;
                Alter.Value = Value;
                TestAltered(Tcp, Levels[i], SMALL_SIZE, &Alter);
            }

            Alter.Action = REMOVE_VERIFIER;
            Alter.Value = 0;
            TestAltered(Tcp, Levels[i], SMALL_SIZE, &Alter);

            Alter.Action = CHANGE_CONTEXT;
            TestAltered(Tcp, Levels[i], SMALL_SIZE, &Alter);

            Alter.Action = SET_SERVICE;
            Alter.Value = RPC_C_AUTHN_GSS_NEGOTIATE;
            TestAltered(Tcp, Levels[i], SMALL_SIZE, &Alter);
        }

        /* a later fragment is checked as the first one is */
        memset(&Alter, 0, sizeof(Alter));
        Alter.Type = PKT_REQUEST;
        Alter.Skip = 1;
        Alter.Action = SET_LEVEL;
        Alter.Value = RPC_C_AUTHN_LEVEL_NONE;
        TestAltered(Tcp, Levels[i], BIG_SIZE, &Alter);

        /* the exchange: a bind_ack or an auth3 of another level, a bind_ack that has lost the token of the server */
        memset(&Alter, 0, sizeof(Alter));
        Alter.Type = PKT_BIND_ACK;
        Alter.Action = SET_LEVEL;
        Alter.Value = RPC_C_AUTHN_LEVEL_CONNECT;
        TestAltered(Tcp, Levels[i], SMALL_SIZE, &Alter);
        Alter.Action = REMOVE_VERIFIER;
        TestAltered(Tcp, Levels[i], SMALL_SIZE, &Alter);
        Alter.Type = PKT_AUTH3;
        Alter.Action = SET_LEVEL;
        TestAltered(Tcp, Levels[i], SMALL_SIZE, &Alter);

        /* a fault that nobody signed ends the call, and never as a success, whatever status it has */
        memset(&Alter, 0, sizeof(Alter));
        Alter.Type = PKT_RESPONSE;
        Alter.Action = REPLACE_BY_FAULT;
        Alter.Value = 0;
        TestAltered(Tcp, Levels[i], SMALL_SIZE, &Alter);
        Alter.Value = ERROR_ACCESS_DENIED;
        TestAltered(Tcp, Levels[i], SMALL_SIZE, &Alter);
        Alter.Value = RPC_S_SERVER_TOO_BUSY;
        TestAltered(Tcp, Levels[i], SMALL_SIZE, &Alter);
    }
}

START_TEST(PacketProtection)
{
    static RPC_DISPATCH_FUNCTION Function = (RPC_DISPATCH_FUNCTION)Dispatch;
    DWORD Pid = GetCurrentProcessId();
    RPC_STATUS Status;
    WSADATA Wsa;
    ULONG i;

    if (WSAStartup(MAKEWORD(2, 2), &Wsa))
    {
        skip("no sockets\n");
        return;
    }
    DispatchTable.DispatchTableCount = 1;
    DispatchTable.DispatchTable = &Function;
    ServerIf.Length = sizeof(ServerIf);
    ServerIf.InterfaceId.SyntaxGUID = InterfaceGuid;
    ServerIf.InterfaceId.SyntaxVersion.MajorVersion = 1;
    ServerIf.TransferSyntax = NdrSyntax;
    ServerIf.DispatchTable = &DispatchTable;
    ClientIf.Length = sizeof(ClientIf);
    ClientIf.InterfaceId = ServerIf.InterfaceId;
    ClientIf.TransferSyntax = NdrSyntax;

    sprintf(PipeEndpoint, "\\pipe\\rpcrt4_protection_%lu", Pid);
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)PipeEndpoint, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    for (i = 0; i < 10; i++)
    {
        sprintf(TcpEndpoint, "%lu", 46000 + (Pid + i * 101) % 1000);
        Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_ip_tcp", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)TcpEndpoint,
                                        NULL);
        if (Status == RPC_S_OK)
            break;
    }
    ok_eq_hex(Status, RPC_S_OK);

    Status = RpcServerRegisterAuthInfoW(NULL, RPC_C_AUTHN_WINNT, NULL, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerRegisterAuthInfoW(NULL, RPC_C_AUTHN_GSS_NEGOTIATE, NULL, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerRegisterIf3((RPC_IF_HANDLE)&ServerIf, NULL, NULL, 0, RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1, NULL,
                                  NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok_eq_hex(Status, RPC_S_OK);

    for (i = 0; i < 2; i++)
    {
        TestUnaltered(i, RPC_C_AUTHN_WINNT);
        TestUnaltered(i, RPC_C_AUTHN_GSS_NEGOTIATE);
        TestAlterations(i);
    }

    RpcMgmtStopServerListening(NULL);
    RpcServerUnregisterIf((RPC_IF_HANDLE)&ServerIf, NULL, FALSE);
    WSACleanup();
}
