/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What a bind agrees on: the fragment size the client receives, and the authentication level
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A client written by hand talks to the RPC server of this process over ncacn_np. The replies come in fragments that are
 * no larger than the size its bind names for receiving; a size below the 1432 bytes that every implementation must be
 * able to receive is refused, and so is an authentication level that does not exist.
 *
 * A server written by hand on a socket (127.0.0.1) answers a client of this runtime that asked for the level "call" with
 * replies signed at the level "packet". The documentation of the levels says that "call" is used as "packet" on the
 * connection-oriented protocols, so the call works.
 */

#define SECURITY_WIN32

#include <apitest.h>

#include <stdio.h>
#include <winsock2.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>
#include <sspi.h>

#define PKT_REQUEST     0
#define PKT_RESPONSE    2
#define PKT_BIND        11
#define PKT_BIND_ACK    12
#define PKT_BIND_NACK   13
#define PKT_AUTH3       16

#define FLAG_FIRST      1
#define FLAG_LAST       2

#define HEADER_SIZE     24      /* of a request and a response */
#define BIND_SIZE       72      /* a bind with one context element of one syntax, no verifier */
#define VERIFIER_SIZE   8       /* without the token */
#define REPLY_SIZE      12000
#define SMALL_REPLY     16
#define MAX_PDU         65536

static const RPC_SYNTAX_IDENTIFIER NdrSyntax =
{
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
};
static const RPC_SYNTAX_IDENTIFIER TestSyntax =
{
    { 0x5ec0ad44, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 1 } }, { 1, 0 }
};

static BYTE Pattern(ULONG Index)
{
    return (BYTE)(Index * 5 + 1);
}

static void WINAPI Dispatch(PRPC_MESSAGE Msg)
{
    ULONG i;

    Msg->BufferLength = REPLY_SIZE;
    if (I_RpcGetBuffer(Msg) != RPC_S_OK)
        return;
    for (i = 0; i < REPLY_SIZE; i++)
        ((BYTE *)Msg->Buffer)[i] = Pattern(i);
}

static void PutHeader(BYTE *Pdu, BYTE Type, USHORT Length, USHORT AuthLength, ULONG CallId)
{
    memset(Pdu, 0, HEADER_SIZE);
    Pdu[0] = 5;
    Pdu[2] = Type;
    Pdu[3] = FLAG_FIRST | FLAG_LAST;
    Pdu[4] = 0x10;
    *(USHORT *)(Pdu + 8) = Length;
    *(USHORT *)(Pdu + 10) = AuthLength;
    *(ULONG *)(Pdu + 12) = CallId;
}

static void PutVerifier(BYTE *Verifier, BYTE Level, ULONG ContextId)
{
    memset(Verifier, 0, VERIFIER_SIZE);
    Verifier[0] = RPC_C_AUTHN_WINNT;
    Verifier[1] = Level;
    *(ULONG *)(Verifier + 4) = ContextId;
}

/* The hand-written client */

static BOOL PipeRead(HANDLE Pipe, BYTE *Buffer, ULONG Length)
{
    ULONG Got = 0;
    DWORD Read;

    while (Got < Length)
    {
        if (!ReadFile(Pipe, Buffer + Got, Length - Got, &Read, NULL) && GetLastError() != ERROR_MORE_DATA)
            return FALSE;
        if (!Read)
            return FALSE;
        Got += Read;
    }
    return TRUE;
}

static BOOL PipeReadPdu(HANDLE Pipe, BYTE *Pdu)
{
    ULONG Length;

    if (!PipeRead(Pipe, Pdu, 16))
        return FALSE;
    Length = *(USHORT *)(Pdu + 8);
    return Length >= 16 && PipeRead(Pipe, Pdu + 16, Length - 16);
}

/* Sends a bind and returns the type of the answer, -1 without one */
static int Bind(const char *Name, HANDLE *Pipe, USHORT MaxTransmit, USHORT MaxReceive, BYTE Level, const BYTE *Token,
                USHORT TokenLength, BYTE *Pdu)
{
    USHORT Length = BIND_SIZE + (TokenLength ? VERIFIER_SIZE + TokenLength : 0);
    DWORD Written;

    *Pipe = INVALID_HANDLE_VALUE;
    if (WaitNamedPipeA(Name, 5000))
        *Pipe = CreateFileA(Name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, SECURITY_SQOS_PRESENT, NULL);
    ok(*Pipe != INVALID_HANDLE_VALUE, "no pipe: %lu\n", GetLastError());
    if (*Pipe == INVALID_HANDLE_VALUE)
        return -1;

    memset(Pdu, 0, BIND_SIZE);
    PutHeader(Pdu, PKT_BIND, Length, TokenLength, 1);
    *(USHORT *)(Pdu + 16) = MaxTransmit;
    *(USHORT *)(Pdu + 18) = MaxReceive;
    Pdu[24] = 1;    /* one element */
    Pdu[30] = 1;    /* with one syntax */
    memcpy(Pdu + 32, &TestSyntax, sizeof(TestSyntax));
    memcpy(Pdu + 52, &NdrSyntax, sizeof(NdrSyntax));
    if (TokenLength)
    {
        PutVerifier(Pdu + BIND_SIZE, Level, 1);
        memcpy(Pdu + BIND_SIZE + VERIFIER_SIZE, Token, TokenLength);
    }
    if (!WriteFile(*Pipe, Pdu, Length, &Written, NULL) || !PipeReadPdu(*Pipe, Pdu))
        return -1;
    return Pdu[2];
}

static void SizeRow(const char *Name, USHORT MaxTransmit, USHORT MaxReceive, BOOL Accepted)
{
    BYTE *Pdu = HeapAlloc(GetProcessHeap(), 0, MAX_PDU);
    ULONG Fragments = 0, Largest = 0, Received = 0, i;
    BOOL Correct = TRUE, Last = FALSE;
    HANDLE Pipe;
    DWORD Written;
    int Type;

    Type = Bind(Name, &Pipe, MaxTransmit, MaxReceive, 0, NULL, 0, Pdu);
    ok(Type == (Accepted ? PKT_BIND_ACK : PKT_BIND_NACK), "sizes %u %u: answer %d to the bind\n", MaxTransmit, MaxReceive,
       Type);
    if (Type == PKT_BIND_ACK && Accepted)
    {
        PutHeader(Pdu, PKT_REQUEST, HEADER_SIZE, 0, 2);
        ok(WriteFile(Pipe, Pdu, HEADER_SIZE, &Written, NULL), "sizes %u %u: request: %lu\n", MaxTransmit, MaxReceive,
           GetLastError());
        while (!Last && Received < 2 * REPLY_SIZE && PipeReadPdu(Pipe, Pdu) && Pdu[2] == PKT_RESPONSE)
        {
            ULONG Length = *(USHORT *)(Pdu + 8);

            if (((Pdu[3] & FLAG_FIRST) != 0) != (Fragments == 0))
                Correct = FALSE;
            Last = (Pdu[3] & FLAG_LAST) != 0;
            Fragments++;
            Largest = max(Largest, Length);
            for (i = HEADER_SIZE; i < Length; i++)
                if (Pdu[i] != Pattern(Received++))
                    Correct = FALSE;
        }
        ok(Last && Correct && Received == REPLY_SIZE, "sizes %u %u: %lu bytes, last %d, correct %d\n", MaxTransmit,
           MaxReceive, Received, Last, Correct);
        ok(Fragments > 1 && Largest <= MaxReceive, "sizes %u %u: %lu fragments of up to %lu bytes\n", MaxTransmit,
           MaxReceive, Fragments, Largest);
    }
    if (Pipe != INVALID_HANDLE_VALUE)
        CloseHandle(Pipe);
    HeapFree(GetProcessHeap(), 0, Pdu);
}

static void LevelRow(const char *Name, BYTE Level, BOOL Accepted)
{
    BYTE *Pdu = HeapAlloc(GetProcessHeap(), 0, MAX_PDU), Token[2048];
    SecBuffer Buffer = { sizeof(Token), SECBUFFER_TOKEN, Token };
    SecBufferDesc Desc = { SECBUFFER_VERSION, 1, &Buffer };
    CredHandle Cred;
    CtxtHandle Context;
    TimeStamp Expiry;
    SECURITY_STATUS Status;
    ULONG Attributes;
    HANDLE Pipe;
    int Type;

    Status = AcquireCredentialsHandleA(NULL, (LPSTR)"NTLM", SECPKG_CRED_OUTBOUND, NULL, NULL, NULL, NULL, &Cred, &Expiry);
    ok_eq_hex(Status, SEC_E_OK);
    if (Status == SEC_E_OK)
    {
        Status = InitializeSecurityContextA(&Cred, NULL, NULL, ISC_REQ_CONNECTION | ISC_REQ_USE_DCE_STYLE, 0,
                                            SECURITY_NETWORK_DREP, NULL, 0, &Context, &Desc, &Attributes, &Expiry);
        ok_eq_hex(Status, SEC_I_CONTINUE_NEEDED);
        if (Status == SEC_I_CONTINUE_NEEDED)
        {
            Type = Bind(Name, &Pipe, 5840, 5840, Level, Token, (USHORT)Buffer.cbBuffer, Pdu);
            ok(Type == (Accepted ? PKT_BIND_ACK : PKT_BIND_NACK), "level %u: answer %d to the bind\n", Level, Type);
            if (Pipe != INVALID_HANDLE_VALUE)
                CloseHandle(Pipe);
            DeleteSecurityContext(&Context);
        }
        FreeCredentialsHandle(&Cred);
    }
    HeapFree(GetProcessHeap(), 0, Pdu);
}

/* The hand-written server */

typedef struct
{
    SOCKET Listener;
    BYTE Level;             /* of the replies */
    BYTE Asked;             /* by the bind */
    BOOL Verified, Replied;
    SECURITY_STATUS Status;
} SIGNING_SERVER;

static BOOL SocketReadPdu(SOCKET Socket, BYTE *Pdu)
{
    ULONG Got = 0, Length = 16;

    while (Got < Length)
    {
        int Ret = recv(Socket, (char *)Pdu + Got, Length - Got, 0);

        if (Ret <= 0)
            return FALSE;
        Got += Ret;
        if (Got == 16)
            Length = max(*(USHORT *)(Pdu + 8), 16);
    }
    return TRUE;
}

/* The parts of a request or response with a verifier, as the security package gets them */
static void DescribePdu(BYTE *Pdu, SecBuffer Buffers[4], SecBufferDesc *Desc)
{
    ULONG Length = *(USHORT *)(Pdu + 8), AuthLength = *(USHORT *)(Pdu + 10);

    Buffers[0].BufferType = SECBUFFER_DATA | SECBUFFER_READONLY_WITH_CHECKSUM;
    Buffers[0].pvBuffer = Pdu;
    Buffers[0].cbBuffer = HEADER_SIZE;
    Buffers[1].BufferType = SECBUFFER_DATA;
    Buffers[1].pvBuffer = Pdu + HEADER_SIZE;
    Buffers[1].cbBuffer = Length - AuthLength - VERIFIER_SIZE - HEADER_SIZE;
    Buffers[2].BufferType = SECBUFFER_DATA | SECBUFFER_READONLY_WITH_CHECKSUM;
    Buffers[2].pvBuffer = Pdu + Length - AuthLength - VERIFIER_SIZE;
    Buffers[2].cbBuffer = VERIFIER_SIZE;
    Buffers[3].BufferType = SECBUFFER_TOKEN;
    Buffers[3].pvBuffer = Pdu + Length - AuthLength;
    Buffers[3].cbBuffer = AuthLength;
    Desc->ulVersion = SECBUFFER_VERSION;
    Desc->cBuffers = 4;
    Desc->pBuffers = Buffers;
}

static SECURITY_STATUS Accept(CredHandle *Cred, CtxtHandle *Context, BOOL First, BYTE *Pdu, BYTE *Token, ULONG *TokenLength)
{
    ULONG AuthLength = *(USHORT *)(Pdu + 10), Attributes;
    SecBuffer In = { AuthLength, SECBUFFER_TOKEN, Pdu + *(USHORT *)(Pdu + 8) - AuthLength };
    SecBuffer Out = { *TokenLength, SECBUFFER_TOKEN, Token };
    SecBufferDesc InDesc = { SECBUFFER_VERSION, 1, &In }, OutDesc = { SECBUFFER_VERSION, 1, &Out };
    TimeStamp Expiry;
    SECURITY_STATUS Status;

    Status = AcceptSecurityContext(Cred, First ? NULL : Context, &InDesc, ASC_REQ_CONNECTION | ASC_REQ_USE_DCE_STYLE,
                                   SECURITY_NETWORK_DREP, Context, &OutDesc, &Attributes, &Expiry);
    *TokenLength = Out.cbBuffer;
    return Status;
}

static DWORD WINAPI SigningServerThread(PVOID Param)
{
    SIGNING_SERVER *Server = Param;
    BYTE *Pdu = HeapAlloc(GetProcessHeap(), 0, MAX_PDU), Answer[4096], *Verifier;
    ULONG TokenLength, ContextId, CallId;
    BOOL HaveCred = FALSE, HaveContext = FALSE;
    DWORD Timeout = 10000;
    SecPkgContext_Sizes Sizes;
    SecBuffer Buffers[4];
    SecBufferDesc Desc;
    CredHandle Cred;
    CtxtHandle Context;
    TimeStamp Expiry;
    SOCKET Socket;

    Socket = accept(Server->Listener, NULL, NULL);
    if (Socket == INVALID_SOCKET)
        goto done;
    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));
    Server->Status = AcquireCredentialsHandleA(NULL, (LPSTR)"NTLM", SECPKG_CRED_INBOUND, NULL, NULL, NULL, NULL, &Cred,
                                               &Expiry);
    if (Server->Status != SEC_E_OK)
        goto done;
    HaveCred = TRUE;

    /* the bind and its answer: no secondary address, one accepted result, the token */
    if (!SocketReadPdu(Socket, Pdu) || Pdu[2] != PKT_BIND || !*(USHORT *)(Pdu + 10))
        goto done;
    Verifier = Pdu + *(USHORT *)(Pdu + 8) - *(USHORT *)(Pdu + 10) - VERIFIER_SIZE;
    Server->Asked = Verifier[1];
    ContextId = *(ULONG *)(Verifier + 4);
    TokenLength = sizeof(Answer) - 56 - VERIFIER_SIZE;
    Server->Status = Accept(&Cred, &Context, TRUE, Pdu, Answer + 56 + VERIFIER_SIZE, &TokenLength);
    if (Server->Status != SEC_I_CONTINUE_NEEDED)
        goto done;
    HaveContext = TRUE;
    memset(Answer, 0, 56);
    PutHeader(Answer, PKT_BIND_ACK, (USHORT)(56 + VERIFIER_SIZE + TokenLength), (USHORT)TokenLength, *(ULONG *)(Pdu + 12));
    *(USHORT *)(Answer + 16) = 5840;
    *(USHORT *)(Answer + 18) = 5840;
    *(ULONG *)(Answer + 20) = 1;
    Answer[28] = 1;
    memcpy(Answer + 36, &NdrSyntax, sizeof(NdrSyntax));
    PutVerifier(Answer + 56, Server->Level, ContextId);
    send(Socket, (const char *)Answer, *(USHORT *)(Answer + 8), 0);

    /* the last leg of the exchange */
    if (!SocketReadPdu(Socket, Pdu) || Pdu[2] != PKT_AUTH3)
        goto done;
    TokenLength = sizeof(Answer);
    Server->Status = Accept(&Cred, &Context, FALSE, Pdu, Answer, &TokenLength);
    if (Server->Status != SEC_E_OK)
        goto done;
    Server->Status = QueryContextAttributesA(&Context, SECPKG_ATTR_SIZES, &Sizes);
    if (Server->Status != SEC_E_OK)
        goto done;

    /* a signed request and its signed answer */
    if (!SocketReadPdu(Socket, Pdu) || Pdu[2] != PKT_REQUEST || !*(USHORT *)(Pdu + 10))
        goto done;
    CallId = *(ULONG *)(Pdu + 12);
    DescribePdu(Pdu, Buffers, &Desc);
    Server->Status = VerifySignature(&Context, &Desc, 0, NULL);
    if (Server->Status != SEC_E_OK)
        goto done;
    Server->Verified = TRUE;

    memset(Answer, 0, sizeof(Answer));
    PutHeader(Answer, PKT_RESPONSE, (USHORT)(HEADER_SIZE + SMALL_REPLY + VERIFIER_SIZE + Sizes.cbMaxSignature),
              (USHORT)Sizes.cbMaxSignature, CallId);
    *(ULONG *)(Answer + 16) = SMALL_REPLY;
    *(ULONG *)(Answer + HEADER_SIZE) = 0x12345678;
    PutVerifier(Answer + HEADER_SIZE + SMALL_REPLY, Server->Level, ContextId);
    DescribePdu(Answer, Buffers, &Desc);
    Server->Status = MakeSignature(&Context, 0, &Desc, 0);
    if (Server->Status != SEC_E_OK)
        goto done;
    Server->Replied = send(Socket, (const char *)Answer, *(USHORT *)(Answer + 8), 0) == *(USHORT *)(Answer + 8);
    /* until the client goes; it may also keep the connection for a next call */
    Timeout = 500;
    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));
    SocketReadPdu(Socket, Pdu);

done:
    if (HaveContext)
        DeleteSecurityContext(&Context);
    if (HaveCred)
        FreeCredentialsHandle(&Cred);
    if (Socket != INVALID_SOCKET)
        closesocket(Socket);
    HeapFree(GetProcessHeap(), 0, Pdu);
    return 0;
}

static void ReplyLevelRow(ULONG Level, BYTE ReplyLevel, BOOL Accepted)
{
    static RPC_CLIENT_INTERFACE ClientIf;
    SIGNING_SERVER Server;
    struct sockaddr_in Address;
    int Length = sizeof(Address);
    char String[64];
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_MESSAGE Msg;
    RPC_STATUS Status;
    HANDLE Thread;
    ULONG Answer = 0;

    memset(&Server, 0, sizeof(Server));
    Server.Level = ReplyLevel;
    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Server.Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (bind(Server.Listener, (struct sockaddr *)&Address, sizeof(Address)) || listen(Server.Listener, 1) ||
        getsockname(Server.Listener, (struct sockaddr *)&Address, &Length))
    {
        ok(0, "no socket for the server (%d)\n", WSAGetLastError());
        closesocket(Server.Listener);
        return;
    }
    Thread = CreateThread(NULL, 0, SigningServerThread, &Server, 0, NULL);

    ClientIf.Length = sizeof(ClientIf);
    ClientIf.InterfaceId = TestSyntax;
    ClientIf.TransferSyntax = NdrSyntax;
    sprintf(String, "ncacn_ip_tcp:127.0.0.1[%u]", ntohs(Address.sin_port));
    Status = RpcBindingFromStringBindingA((RPC_CSTR)String, &Binding);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcBindingSetAuthInfoA(Binding, NULL, Level, RPC_C_AUTHN_WINNT, NULL, 0);
    ok_eq_hex(Status, RPC_S_OK);

    memset(&Msg, 0, sizeof(Msg));
    Msg.Handle = Binding;
    Msg.RpcInterfaceInformation = &ClientIf;
    Msg.DataRepresentation = 0x10;
    Msg.BufferLength = 16;
    Status = I_RpcGetBuffer(&Msg);
    if (Status == RPC_S_OK)
    {
        memset(Msg.Buffer, 0, 16);
        Status = I_RpcSendReceive(&Msg);
        if (Status == RPC_S_OK)
        {
            if (Msg.BufferLength >= sizeof(ULONG))
                Answer = *(ULONG *)Msg.Buffer;
            I_RpcFreeBuffer(&Msg);
        }
    }
    RpcBindingFree(&Binding);
    ok(WaitForSingleObject(Thread, 30000) == WAIT_OBJECT_0, "the server did not end\n");
    CloseHandle(Thread);
    closesocket(Server.Listener);

    trace("level %lu, replies at %u: asked %u, server status 0x%lx, call status %ld\n", Level, ReplyLevel, Server.Asked,
          Server.Status, (long)Status);
    if (Accepted)
    {
        ok(Server.Verified && Server.Replied, "level %lu, replies at %u: verified %d replied %d status 0x%lx\n", Level,
           ReplyLevel, Server.Verified, Server.Replied, Server.Status);
        ok(Status == RPC_S_OK && Answer == 0x12345678, "level %lu, replies at %u: status %ld, answer 0x%lx\n", Level,
           ReplyLevel, (long)Status, Answer);
    }
    else
        ok(Status != RPC_S_OK, "level %lu, replies at %u: the call succeeded\n", Level, ReplyLevel);
}

START_TEST(BindAgreement)
{
    static RPC_DISPATCH_FUNCTION Function = (RPC_DISPATCH_FUNCTION)Dispatch;
    static RPC_DISPATCH_TABLE Table = { 1, &Function };
    static RPC_SERVER_INTERFACE ServerIf;
    char Endpoint[64], Name[96];
    RPC_STATUS Status;
    WSADATA Wsa;
    ULONG Level;

    ServerIf.Length = sizeof(ServerIf);
    ServerIf.InterfaceId = TestSyntax;
    ServerIf.TransferSyntax = NdrSyntax;
    ServerIf.DispatchTable = &Table;
    sprintf(Endpoint, "\\pipe\\rpcrt4_bind_agreement_%lu", GetCurrentProcessId());
    sprintf(Name, "\\\\.%s", Endpoint);
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Endpoint, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    if (Status != RPC_S_OK)
        return;
    Status = RpcServerRegisterAuthInfoA(NULL, RPC_C_AUTHN_WINNT, NULL, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerRegisterIf(&ServerIf, NULL, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok_eq_hex(Status, RPC_S_OK);

    /* the size the client sends says nothing about the replies */
    SizeRow(Name, 5840, 1432, TRUE);
    SizeRow(Name, 65535, 1432, TRUE);
    SizeRow(Name, 5840, 4280, TRUE);
    SizeRow(Name, 4280, 5840, TRUE);
    SizeRow(Name, 5840, 5840, TRUE);
    SizeRow(Name, 5840, 65535, TRUE);
    SizeRow(Name, 5840, 1431, FALSE);
    SizeRow(Name, 5840, 24, FALSE);
    SizeRow(Name, 5840, 0, FALSE);

    for (Level = RPC_C_AUTHN_LEVEL_CONNECT; Level <= RPC_C_AUTHN_LEVEL_PKT_PRIVACY; Level++)
        LevelRow(Name, (BYTE)Level, TRUE);
    LevelRow(Name, RPC_C_AUTHN_LEVEL_PKT_PRIVACY + 1, FALSE);
    LevelRow(Name, 16, FALSE);
    LevelRow(Name, 255, FALSE);
    /* and the server goes on */
    LevelRow(Name, RPC_C_AUTHN_LEVEL_PKT_PRIVACY, TRUE);

    RpcMgmtStopServerListening(NULL);
    RpcServerUnregisterIf(&ServerIf, NULL, FALSE);

    if (WSAStartup(MAKEWORD(2, 2), &Wsa))
    {
        skip("no sockets\n");
        return;
    }
    ReplyLevelRow(RPC_C_AUTHN_LEVEL_CALL, RPC_C_AUTHN_LEVEL_CALL, TRUE);
    ReplyLevelRow(RPC_C_AUTHN_LEVEL_CALL, RPC_C_AUTHN_LEVEL_PKT, TRUE);
    ReplyLevelRow(RPC_C_AUTHN_LEVEL_PKT, RPC_C_AUTHN_LEVEL_PKT, TRUE);
    ReplyLevelRow(RPC_C_AUTHN_LEVEL_PKT_INTEGRITY, RPC_C_AUTHN_LEVEL_PKT_INTEGRITY, TRUE);
    /* nothing else is taken for the level that was asked for */
    ReplyLevelRow(RPC_C_AUTHN_LEVEL_CALL, RPC_C_AUTHN_LEVEL_CONNECT, FALSE);
    ReplyLevelRow(RPC_C_AUTHN_LEVEL_PKT, RPC_C_AUTHN_LEVEL_CALL, FALSE);
    ReplyLevelRow(RPC_C_AUTHN_LEVEL_PKT_INTEGRITY, RPC_C_AUTHN_LEVEL_PKT, FALSE);
    WSACleanup();
}
