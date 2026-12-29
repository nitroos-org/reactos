/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     RPC_C_AUTHN_GSS_NEGOTIATE on connection-oriented RPC: with the caller's own credentials the exchange is
 *              SPNEGO in four legs (bind, bind_ack, alter_context, alter_context_resp) and calls work at every level
 *              over ncacn_np and ncacn_ip_tcp; with an explicit identity (raw NTLM) they work too. On the wire (the
 *              server's pipe and its TCP port), the server takes an alter_context only as the next leg of the exchange
 *              its bind began; a request before the exchange is complete is not served, and one after it is served as
 *              an authenticated call (over TCP an interface without RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH refuses
 *              callers without authentication).
 *              The server and the clients live in this process; the account is a local one made for the test.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <stdio.h>
#include <stdlib.h>
#include <winsock2.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>
#include <lmaccess.h>
#include <lmerr.h>
#define SECURITY_WIN32
#include <sspi.h>
#include <security.h>

#define TEST_PASSWORD L"Nego#Rpc1pw"
#define BIG_SIZE 12000
#define PDU_MAX 8192

#define PKT_REQUEST 0
#define PKT_RESPONSE 2
#define PKT_BIND 11
#define PKT_BIND_ACK 12
#define PKT_BIND_NACK 13
#define PKT_ALTER_CONTEXT 14
#define PKT_ALTER_CONTEXT_RESP 15

static const RPC_SYNTAX_IDENTIFIER ndr_syntax =
{
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
};

static RPC_SERVER_INTERFACE server_if, server_if2;
static RPC_CLIENT_INTERFACE client_if;
static RPC_DISPATCH_TABLE dispatch_table;
static WCHAR g_user[32];
static char pipe_endpoint[64], tcp_endpoint[16];
static BYTE g_request[BIG_SIZE];
static int g_expected_sum;

static struct
{
    volatile LONG calls;
    RPC_STATUS imp_status;
    WCHAR imp_user[64];
} seen;

static void WINAPI dispatch(PRPC_MESSAGE msg)
{
    const BYTE *data = msg->Buffer;
    ULONG len = msg->BufferLength, i, sum = 0;
    DWORD n;

    InterlockedIncrement(&seen.calls);
    seen.imp_user[0] = 0;
    seen.imp_status = RpcImpersonateClient(msg->Handle);
    if (seen.imp_status == RPC_S_OK)
    {
        n = ARRAYSIZE(seen.imp_user);
        GetUserNameW(seen.imp_user, &n);
        RpcRevertToSelf();
    }
    for (i = 0; i < len; i++)
        sum += data[i];
    msg->BufferLength = sizeof(int);
    if (I_RpcGetBuffer(msg) == RPC_S_OK)
        *(int *)msg->Buffer = (int)sum;
}

static void init_interface(void)
{
    static RPC_DISPATCH_FUNCTION function = (RPC_DISPATCH_FUNCTION)dispatch;
    GUID id = { 0x5ec0ad20, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 9 } };

    dispatch_table.DispatchTableCount = 1;
    dispatch_table.DispatchTable = &function;
    server_if.Length = sizeof(RPC_SERVER_INTERFACE);
    server_if.InterfaceId.SyntaxGUID = id;
    server_if.InterfaceId.SyntaxVersion.MajorVersion = 1;
    server_if.TransferSyntax = ndr_syntax;
    server_if.DispatchTable = &dispatch_table;
    client_if.Length = sizeof(RPC_CLIENT_INTERFACE);
    client_if.InterfaceId = server_if.InterfaceId;
    client_if.TransferSyntax = ndr_syntax;
    /* a second interface of the same server, which a connection bound to the first must not reach */
    server_if2 = server_if;
    server_if2.InterfaceId.SyntaxGUID.Data1 = 0x5ec0ad21;
}

static RPC_STATUS do_call(RPC_BINDING_HANDLE binding, const BYTE *request, ULONG request_len, int *result)
{
    RPC_MESSAGE msg;
    RPC_STATUS status;

    memset(&msg, 0, sizeof(msg));
    msg.Handle = binding;
    msg.RpcInterfaceInformation = &client_if;
    msg.ProcNum = 0;
    msg.DataRepresentation = 0x10;
    msg.BufferLength = request_len;
    *result = -1;
    status = I_RpcGetBuffer(&msg);
    if (status != RPC_S_OK)
        return status;
    memcpy(msg.Buffer, request, request_len);
    status = I_RpcSendReceive(&msg);
    if (status == RPC_S_OK && msg.BufferLength >= sizeof(int))
        *result = *(int *)msg.Buffer;
    /* a call that failed has taken the message: on Windows a free after it ends the process */
    if (status == RPC_S_OK)
        I_RpcFreeBuffer(&msg);
    return status;
}

static RPC_BINDING_HANDLE make_binding(const char *protseq, const char *address, const char *endpoint)
{
    RPC_CSTR string = NULL;
    RPC_BINDING_HANDLE binding = NULL;
    RPC_STATUS status;

    status = RpcStringBindingComposeA(NULL, (RPC_CSTR)protseq, (RPC_CSTR)address, (RPC_CSTR)endpoint, NULL, &string);
    ok_eq_hex(status, RPC_S_OK);
    status = RpcBindingFromStringBindingA(string, &binding);
    ok_eq_hex(status, RPC_S_OK);
    RpcStringFreeA(&string);
    return binding;
}

/* calls at each level, the identity is NULL (the caller's own credentials: SPNEGO) or a local account (raw NTLM) */
static void test_calls(const char *name, const char *protseq, const char *address, const char *endpoint,
                       SEC_WINNT_AUTH_IDENTITY_W *identity)
{
    static const ULONG levels[] = { RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_LEVEL_PKT_INTEGRITY,
                                    RPC_C_AUTHN_LEVEL_PKT_PRIVACY };
    RPC_BINDING_HANDLE binding;
    RPC_STATUS status;
    WCHAR me[64];
    DWORD n = ARRAYSIZE(me);
    BYTE tiny[3] = { 1, 2, 3 };
    const WCHAR *expect;
    int result;
    ULONG i;

    GetUserNameW(me, &n);
    expect = identity ? g_user : me;
    for (i = 0; i < ARRAYSIZE(levels); i++)
    {
        binding = make_binding(protseq, address, endpoint);
        status = RpcBindingSetAuthInfoW(binding, NULL, levels[i], RPC_C_AUTHN_GSS_NEGOTIATE, identity, 0);
        ok(status == RPC_S_OK, "%s %s level %lu: RpcBindingSetAuthInfo %lu\n", name, identity ? "identity" : "own",
           levels[i], (unsigned long)status);
        seen.calls = 0;
        status = do_call(binding, tiny, sizeof(tiny), &result);
        ok(status == RPC_S_OK, "%s %s level %lu: call status %lu\n", name, identity ? "identity" : "own", levels[i],
           (unsigned long)status);
        if (status == RPC_S_OK)
        {
            ok_eq_int(result, 6);
            ok_eq_long(seen.calls, 1);
            ok_eq_hex(seen.imp_status, RPC_S_OK);
            ok(!_wcsicmp(seen.imp_user, expect), "%s level %lu: the server impersonated '%ls' instead of '%ls'\n", name,
               levels[i], seen.imp_user, expect);
            /* a request that spans fragments, on the same connection */
            status = do_call(binding, g_request, sizeof(g_request), &result);
            ok(status == RPC_S_OK, "%s level %lu: big call status %lu\n", name, levels[i], (unsigned long)status);
            ok_eq_int(result, g_expected_sum);
            ok_eq_long(seen.calls, 2);
        }
        RpcBindingFree(&binding);
    }
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* the wire: a client of its own on the server's pipe that makes the tokens with SSPI */

static void put_le16(BYTE *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put_le32(BYTE *p, unsigned v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static unsigned get_le16(const BYTE *p) { return p[0] | (p[1] << 8); }

/* bind or alter_context: one presentation context of the interface (or of another one), NDR; then the verifier and
 * the token when there is one */
static ULONG build_pdu(BYTE *p, BYTE ptype, const GUID *if_id, BYTE auth_type, BYTE auth_level, ULONG context_id,
                       const BYTE *tok, ULONG tok_len)
{
    ULONG pos = 16;

    memset(p, 0, 16 + 12 + 44);
    put_le16(p + pos, 4280); put_le16(p + pos + 2, 4280); put_le32(p + pos + 4, 0);
    p[pos + 8] = 1;
    pos += 12;
    put_le16(p + pos, 0); p[pos + 2] = 1;
    pos += 4;
    memcpy(p + pos, if_id, 16); put_le16(p + pos + 16, 1); put_le16(p + pos + 18, 0); pos += 20;
    memcpy(p + pos, &ndr_syntax.SyntaxGUID, 16); put_le16(p + pos + 16, 2); put_le16(p + pos + 18, 0); pos += 20;
    if (tok)
    {
        p[pos] = auth_type; p[pos + 1] = auth_level; p[pos + 2] = 0; p[pos + 3] = 0;
        put_le32(p + pos + 4, context_id);
        memcpy(p + pos + 8, tok, tok_len);
        pos += 8 + tok_len;
    }
    p[0] = 5; p[1] = 0; p[2] = ptype; p[3] = 3;
    p[4] = 0x10; p[5] = p[6] = p[7] = 0;
    put_le16(p + 8, pos);
    put_le16(p + 10, tok ? tok_len : 0);
    put_le32(p + 12, 1);
    return pos;
}

/* the wire client's connection: the server's pipe or its TCP port */
struct chan
{
    HANDLE pipe;
    SOCKET sock;
};

/* the pipe is in message mode: a PDU is one message each way. I/O that does not finish in 5 seconds is cancelled. */
static BOOL pipe_io(HANDLE pipe, BOOL write, BYTE *p, ULONG len, ULONG *done)
{
    OVERLAPPED ov;
    BOOL r;

    memset(&ov, 0, sizeof(ov));
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    *done = 0;
    r = write ? WriteFile(pipe, p, len, NULL, &ov) : ReadFile(pipe, p, len, NULL, &ov);
    if (!r && GetLastError() == ERROR_IO_PENDING)
    {
        if (WaitForSingleObject(ov.hEvent, 5000) != WAIT_OBJECT_0)
            CancelIo(pipe);
        r = GetOverlappedResult(pipe, &ov, done, TRUE);
    }
    else if (r)
        r = GetOverlappedResult(pipe, &ov, done, TRUE);
    CloseHandle(ov.hEvent);
    return r;
}

/* TCP: exactly len bytes (the socket has a 5 second receive timeout) */
static BOOL sock_recv_all(SOCKET s, BYTE *p, ULONG len)
{
    int r;

    while (len)
    {
        r = recv(s, (char *)p, len, 0);
        if (r <= 0)
            return FALSE;
        p += r;
        len -= r;
    }
    return TRUE;
}

/* one PDU; its type, or -1 when the server closed the connection or said nothing */
static int recv_pdu(struct chan *ch, BYTE *p, ULONG *len)
{
    ULONG got;

    if (ch->sock != INVALID_SOCKET)
    {
        if (!sock_recv_all(ch->sock, p, 16) || get_le16(p + 8) < 16 || get_le16(p + 8) > PDU_MAX ||
            !sock_recv_all(ch->sock, p + 16, get_le16(p + 8) - 16))
            return -1;
        *len = get_le16(p + 8);
        return p[2];
    }
    if (!pipe_io(ch->pipe, FALSE, p, PDU_MAX, &got) || got < 16 || get_le16(p + 8) != got)
        return -1;
    *len = got;
    return p[2];
}

static BOOL send_pdu(struct chan *ch, BYTE *p, ULONG len)
{
    ULONG done;

    if (ch->sock != INVALID_SOCKET)
        return send(ch->sock, (const char *)p, len, 0) == (int)len;
    return pipe_io(ch->pipe, TRUE, p, len, &done) && done == len;
}

/* a request for operation 0 with the data 1, 2, 3 (the server answers their sum, 6), no verifier (connect level) */
static ULONG build_request(BYTE *p, ULONG call_id)
{
    memset(p, 0, 27);
    p[0] = 5; p[1] = 0; p[2] = PKT_REQUEST; p[3] = 3;
    p[4] = 0x10;
    put_le16(p + 8, 27);
    put_le32(p + 12, call_id);
    put_le32(p + 16, 3);
    p[24] = 1; p[25] = 2; p[26] = 3;
    return 27;
}

/* the token of a received PDU */
static const BYTE *pdu_token(const BYTE *p, ULONG len, ULONG *tok_len)
{
    ULONG auth_len = get_le16(p + 10);

    if (!auth_len || len < 16 + 8 + auth_len) return NULL;
    *tok_len = auth_len;
    return p + len - auth_len;
}

static SECURITY_STATUS isc(CredHandle *cred, CtxtHandle *ctx, BOOL first, const BYTE *in, ULONG in_len, BYTE *out,
                           ULONG *out_len)
{
    SecBuffer ib, ob;
    SecBufferDesc id, od;
    ULONG attr;
    TimeStamp ts;
    SECURITY_STATUS st;

    ib.BufferType = SECBUFFER_TOKEN; ib.pvBuffer = (void *)in; ib.cbBuffer = in_len;
    ob.BufferType = SECBUFFER_TOKEN; ob.pvBuffer = out; ob.cbBuffer = *out_len;
    id.ulVersion = od.ulVersion = SECBUFFER_VERSION;
    id.cBuffers = od.cBuffers = 1;
    id.pBuffers = &ib; od.pBuffers = &ob;
    st = InitializeSecurityContextW(cred, first ? NULL : ctx, NULL,
                                    ISC_REQ_CONNECTION | ISC_REQ_USE_DCE_STYLE | ISC_REQ_MUTUAL_AUTH, 0,
                                    SECURITY_NETWORK_DREP, first ? NULL : &id, 0, ctx, &od, &attr, &ts);
    *out_len = (st == SEC_E_OK || st == SEC_I_CONTINUE_NEEDED) ? ob.cbBuffer : 0;
    return st;
}

enum wire_case
{
    W_GOOD,         /* the leg as rpcrt4 sends it: an alter_context_resp that completes the client; then a second one */
    W_NO_BIND,      /* an alter_context as the first PDU of the connection */
    W_NO_AUTH,      /* an alter_context without a verifier after the bind */
    W_CONTEXT_ID,   /* another auth_context_id than the bind's */
    W_LEVEL,        /* another level */
    W_SERVICE,      /* another service (NTLM instead of Negotiate) */
    W_OTHER_IF,     /* a presentation context of an interface the connection is not bound to */
    W_SECOND_IF,    /* a presentation context of another interface this server has registered */
    W_UNAUTH_BIND,  /* an alter_context with a token on a connection bound without authentication */
    W_REJECTED_BIND, /* the bind (with a token) named an interface the server does not have: nothing is bound */
    W_ELEMENTS,     /* more presentation contexts than the data holds */
    W_NO_ELEMENTS,  /* no presentation context at all */
    W_SYNTAXES,     /* a presentation context with more transfer syntaxes than the data holds */
    W_NTLM_LEG,     /* raw NTLM (explicit credentials): its last token sent in an alter_context, which needs no reply */
    W_MID_REQUEST,  /* a request after the bind_ack, before the alter_context that completes the exchange */
    W_DONE_REQUEST, /* a request after the fourth leg: an authenticated call */
    W_KERBEROS_BIND, /* a bind naming Kerberos, which the server did not register, with a Negotiate token */
};

static SEC_WINNT_AUTH_IDENTITY_W *g_identity;

static void wire(enum wire_case c, const char *row, BOOL tcp)
{
    static const GUID other_if = { 0x5ec0ad2f, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 9 } };
    BYTE *pdu = malloc(PDU_MAX), *tok = malloc(PDU_MAX), *tok2 = malloc(PDU_MAX);
    ULONG pdu_len, tok_len, tok2_len, in_len, len;
    const BYTE *in;
    CredHandle cred;
    CtxtHandle ctx;
    BOOL have_cred = FALSE, have_ctx = FALSE;
    SECURITY_STATUS st;
    TimeStamp ts;
    struct chan ch = { INVALID_HANDLE_VALUE, INVALID_SOCKET };
    DWORD mode = PIPE_READMODE_MESSAGE;
    char path[96], name[160];
    int type;
    LONG calls_before = seen.calls;

    sprintf(name, "%s %s", tcp ? "ncacn_ip_tcp" : "ncacn_np", row);

    st = AcquireCredentialsHandleW(NULL, (SEC_WCHAR *)L"Negotiate", SECPKG_CRED_OUTBOUND, NULL,
                                   c == W_NTLM_LEG ? g_identity : NULL, NULL, NULL, &cred, &ts);
    ok(st == SEC_E_OK, "%s: AcquireCredentialsHandle 0x%08lx\n", name, (unsigned long)st);
    if (st != SEC_E_OK) goto done;
    have_cred = TRUE;

    if (tcp)
    {
        struct sockaddr_in sin;
        DWORD timeout = 5000;

        ch.sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        memset(&sin, 0, sizeof(sin));
        sin.sin_family = AF_INET;
        sin.sin_port = htons((u_short)atoi(tcp_endpoint));
        sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ok(ch.sock != INVALID_SOCKET && !connect(ch.sock, (struct sockaddr *)&sin, sizeof(sin)),
           "%s: cannot connect to the server's port (%d)\n", name, WSAGetLastError());
        if (ch.sock == INVALID_SOCKET) goto done;
        setsockopt(ch.sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    }
    else
    {
        sprintf(path, "\\\\.%s", pipe_endpoint);
        ch.pipe = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        ok(ch.pipe != INVALID_HANDLE_VALUE, "%s: cannot open the server's pipe (%lu)\n", name, GetLastError());
        if (ch.pipe == INVALID_HANDLE_VALUE) goto done;
        SetNamedPipeHandleState(ch.pipe, &mode, NULL, NULL);
    }

    /* the client's first token */
    tok_len = PDU_MAX / 2;
    st = isc(&cred, &ctx, TRUE, NULL, 0, tok, &tok_len);
    ok(st == SEC_I_CONTINUE_NEEDED && tok_len, "%s: first ISC 0x%08lx\n", name, (unsigned long)st);
    if (st != SEC_I_CONTINUE_NEEDED) goto done;
    have_ctx = TRUE;

    if (c == W_NO_BIND)
    {
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if.InterfaceId.SyntaxGUID, RPC_C_AUTHN_GSS_NEGOTIATE,
                            RPC_C_AUTHN_LEVEL_CONNECT, 0, tok, tok_len);
        send_pdu(&ch, pdu, pdu_len);
        type = recv_pdu(&ch, pdu, &len);
        ok(type == PKT_BIND_NACK, "%s: no bind_nak (type %d)\n", name, type);
        if (type == PKT_BIND_NACK)
        {
            /* reason 4, one version (5.0), zeros up to 24 bytes */
            static const BYTE body[8] = { 4, 0, 1, 5, 0, 0, 0, 0 };

            ok(len == 16 + sizeof(body), "%s: bind_nak of %lu bytes\n", name, len);
            ok(len >= 16 + sizeof(body) && !memcmp(pdu + 16, body, sizeof(body)), "%s: wrong bind_nak body\n", name);
        }
        goto done;
    }

    if (c == W_UNAUTH_BIND)
    {
        /* the bind has no verifier: the connection is bound, nothing is being authenticated */
        pdu_len = build_pdu(pdu, PKT_BIND, &server_if.InterfaceId.SyntaxGUID, 0, 0, 0, NULL, 0);
        ok(send_pdu(&ch, pdu, pdu_len), "%s: send of the bind failed\n", name);
        type = recv_pdu(&ch, pdu, &len);
        ok(type == PKT_BIND_ACK, "%s: no bind_ack (type %d)\n", name, type);
        if (type != PKT_BIND_ACK) goto done;
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if.InterfaceId.SyntaxGUID, RPC_C_AUTHN_GSS_NEGOTIATE,
                            RPC_C_AUTHN_LEVEL_CONNECT, 0, tok, tok_len);
        send_pdu(&ch, pdu, pdu_len);
        type = recv_pdu(&ch, pdu, &len);
        ok(type != PKT_ALTER_CONTEXT_RESP && type != PKT_BIND_ACK, "%s: answered with PDU type %d\n", name, type);
        goto done;
    }

    pdu_len = build_pdu(pdu, PKT_BIND, c == W_REJECTED_BIND ? &other_if : &server_if.InterfaceId.SyntaxGUID,
                        c == W_KERBEROS_BIND ? RPC_C_AUTHN_GSS_KERBEROS : RPC_C_AUTHN_GSS_NEGOTIATE,
                        RPC_C_AUTHN_LEVEL_CONNECT, 0, tok, tok_len);
    ok(send_pdu(&ch, pdu, pdu_len), "%s: send of the bind failed\n", name);
    type = recv_pdu(&ch, pdu, &len);
    if (c == W_KERBEROS_BIND)
    {
        /* the server registered Negotiate and NTLM only: a bind naming Kerberos is refused, even with a token that
         * Negotiate would take (only NTLMSSP, the service a Negotiate client names when it goes to NTLM, is taken by
         * Negotiate when no package is registered for it) */
        ok(type != PKT_BIND_ACK, "%s: a bind naming a service the server did not register was accepted\n", name);
        goto done;
    }
    ok(type == PKT_BIND_ACK, "%s: no bind_ack (type %d)\n", name, type);
    if (type != PKT_BIND_ACK) goto done;
    in = pdu_token(pdu, len, &in_len);
    ok(in != NULL, "%s: bind_ack without a token\n", name);
    if (!in) goto done;

    tok_len = PDU_MAX / 2;
    st = isc(&cred, &ctx, FALSE, in, in_len, tok, &tok_len);
    if (c == W_NTLM_LEG)
    {
        /* raw NTLM ends with this token (auth3 on the wire); sent as an alter_context it completes the server's
           exchange, which then has nothing to answer: no alter_context_resp */
        ok(st == SEC_E_OK && tok_len, "%s: ISC on the bind_ack 0x%08lx %lu\n", name, (unsigned long)st, tok_len);
        if (st != SEC_E_OK || !tok_len) goto done;
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if.InterfaceId.SyntaxGUID, RPC_C_AUTHN_GSS_NEGOTIATE,
                            RPC_C_AUTHN_LEVEL_CONNECT, 0, tok, tok_len);
        send_pdu(&ch, pdu, pdu_len);
        type = recv_pdu(&ch, pdu, &len);
        ok(type != PKT_ALTER_CONTEXT_RESP, "%s: the alter_context was answered\n", name);
        goto done;
    }

    /* the third token: SPNEGO has a fourth after it */
    ok(st == SEC_I_CONTINUE_NEEDED && tok_len, "%s: ISC on the bind_ack 0x%08lx %lu (the exchange is not SPNEGO)\n",
       name, (unsigned long)st, tok_len);
    if (st != SEC_I_CONTINUE_NEEDED || !tok_len) goto done;

    if (c == W_MID_REQUEST)
    {
        /* the server has not seen the third token: the caller is not authenticated yet, nor is it a caller without
         * authentication; the request is not served (a fault or the end of the connection) */
        pdu_len = build_request(pdu, 2);
        send_pdu(&ch, pdu, pdu_len);
        type = recv_pdu(&ch, pdu, &len);
        ok(type != PKT_RESPONSE, "%s: a request before the end of the exchange was answered\n", name);
        if (type == 3 && len >= 28)
            ok(*(DWORD *)(pdu + 24) == RPC_S_ACCESS_DENIED, "%s: fault status %lu\n", name, *(DWORD *)(pdu + 24));
        ok(seen.calls == calls_before, "%s: the server routine ran\n", name);
        goto done;
    }

    switch (c)
    {
    case W_SECOND_IF:
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if2.InterfaceId.SyntaxGUID, RPC_C_AUTHN_GSS_NEGOTIATE,
                            RPC_C_AUTHN_LEVEL_CONNECT, 0, tok, tok_len);
        break;
    case W_ELEMENTS:
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if.InterfaceId.SyntaxGUID, RPC_C_AUTHN_GSS_NEGOTIATE,
                            RPC_C_AUTHN_LEVEL_CONNECT, 0, tok, tok_len);
        pdu[16 + 8] = 3;    /* num_elements: one is there */
        break;
    case W_NO_ELEMENTS:
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if.InterfaceId.SyntaxGUID, RPC_C_AUTHN_GSS_NEGOTIATE,
                            RPC_C_AUTHN_LEVEL_CONNECT, 0, tok, tok_len);
        pdu[16 + 8] = 0;    /* num_elements: the one that is there is not counted */
        break;
    case W_SYNTAXES:
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if.InterfaceId.SyntaxGUID, RPC_C_AUTHN_GSS_NEGOTIATE,
                            RPC_C_AUTHN_LEVEL_CONNECT, 0, tok, tok_len);
        pdu[16 + 12 + 2] = 200;   /* num_syntaxes of the context: one is there */
        break;
    case W_NO_AUTH:
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if.InterfaceId.SyntaxGUID, 0, 0, 0, NULL, 0);
        break;
    case W_CONTEXT_ID:
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if.InterfaceId.SyntaxGUID, RPC_C_AUTHN_GSS_NEGOTIATE,
                            RPC_C_AUTHN_LEVEL_CONNECT, 1, tok, tok_len);
        break;
    case W_LEVEL:
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if.InterfaceId.SyntaxGUID, RPC_C_AUTHN_GSS_NEGOTIATE,
                            RPC_C_AUTHN_LEVEL_PKT_PRIVACY, 0, tok, tok_len);
        break;
    case W_SERVICE:
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if.InterfaceId.SyntaxGUID, RPC_C_AUTHN_WINNT,
                            RPC_C_AUTHN_LEVEL_CONNECT, 0, tok, tok_len);
        break;
    case W_OTHER_IF:
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &other_if, RPC_C_AUTHN_GSS_NEGOTIATE, RPC_C_AUTHN_LEVEL_CONNECT, 0,
                            tok, tok_len);
        break;
    default:
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if.InterfaceId.SyntaxGUID, RPC_C_AUTHN_GSS_NEGOTIATE,
                            RPC_C_AUTHN_LEVEL_CONNECT, 0, tok, tok_len);
        /* a call id other than the bind's: the answer carries the call id of the alter_context, as a bind_ack does
           the bind's (a client matches the two) */
        if (c == W_GOOD)
            put_le32(pdu + 12, 7);
        break;
    }
    ok(send_pdu(&ch, pdu, pdu_len), "%s: send of the alter_context failed\n", name);
    type = recv_pdu(&ch, pdu, &len);
    if (c == W_GOOD && type == PKT_ALTER_CONTEXT_RESP)
        ok(len >= 16 && *(DWORD *)(pdu + 12) == 7, "%s: alter_context_resp with call id %lu, expected 7\n", name,
           len >= 16 ? *(DWORD *)(pdu + 12) : 0);

    if (c == W_NO_AUTH || c == W_CONTEXT_ID || c == W_LEVEL || c == W_SERVICE || c == W_ELEMENTS || c == W_SYNTAXES ||
        c == W_REJECTED_BIND ||
        c == W_NO_ELEMENTS)
    {
        ok(type != PKT_ALTER_CONTEXT_RESP, "%s: the alter_context was answered\n", name);
        goto done;
    }

    ok(type == PKT_ALTER_CONTEXT_RESP, "%s: no alter_context_resp (type %d)\n", name, type);
    if (type != PKT_ALTER_CONTEXT_RESP) goto done;
    {
        /* secondary address, padding to 4, one result */
        ULONG addr_len = (2 + get_le16(pdu + 24) + 3) & ~3;
        ULONG res = 24 + addr_len;

        ok(len >= res + 4 + 24 && pdu[res] == 1, "%s: results (len %lu)\n", name, len);
        if (len >= res + 4 + 24)
        {
            if (c == W_OTHER_IF || c == W_SECOND_IF)
                ok(get_le16(pdu + res + 4) != 0, "%s: a context of another interface was accepted\n", name);
            else
                ok(get_le16(pdu + res + 4) == 0, "%s: result %u\n", name, get_le16(pdu + res + 4));
        }
    }
    in = pdu_token(pdu, len, &in_len);
    ok(in != NULL, "%s: alter_context_resp without a token\n", name);
    if (!in) goto done;
    tok2_len = PDU_MAX / 2;
    st = isc(&cred, &ctx, FALSE, in, in_len, tok2, &tok2_len);
    ok(st == SEC_E_OK && !tok2_len, "%s: the server's last token: ISC 0x%08lx %lu\n", name, (unsigned long)st, tok2_len);

    if (c == W_DONE_REQUEST && st == SEC_E_OK)
    {
        /* the exchange is complete: a call at connect level is served as an authenticated one, also over TCP by an
         * interface without RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH */
        pdu_len = build_request(pdu, 2);
        ok(send_pdu(&ch, pdu, pdu_len), "%s: send of the request failed\n", name);
        type = recv_pdu(&ch, pdu, &len);
        ok(type == PKT_RESPONSE, "%s: no response to the request (type %d)\n", name, type);
        if (type == PKT_RESPONSE)
            ok(len >= 28 && *(int *)(pdu + 24) == 6, "%s: answer %d\n", name, len >= 28 ? *(int *)(pdu + 24) : -1);
        if (type == 3 && len >= 28)
            trace("%s: fault status %lu\n", name, *(DWORD *)(pdu + 24));
        ok(seen.calls == calls_before + 1, "%s: the server routine ran %ld times\n", name, seen.calls - calls_before);
        ok_eq_hex(seen.imp_status, RPC_S_OK);
    }

    if (c == W_GOOD)
    {
        /* the exchange is complete: another alter_context with a token is not a leg of it */
        pdu_len = build_pdu(pdu, PKT_ALTER_CONTEXT, &server_if.InterfaceId.SyntaxGUID, RPC_C_AUTHN_GSS_NEGOTIATE,
                            RPC_C_AUTHN_LEVEL_CONNECT, 0, tok, tok_len);
        send_pdu(&ch, pdu, pdu_len);
        type = recv_pdu(&ch, pdu, &len);
        ok(type != PKT_ALTER_CONTEXT_RESP, "%s: an alter_context after the exchange was answered\n", name);
    }

done:
    if (ch.pipe != INVALID_HANDLE_VALUE) CloseHandle(ch.pipe);
    if (ch.sock != INVALID_SOCKET) closesocket(ch.sock);
    if (have_ctx) DeleteSecurityContext(&ctx);
    if (have_cred) FreeCredentialsHandle(&cred);
    free(pdu);
    free(tok);
    free(tok2);
}

static BOOL create_user(void)
{
    USER_INFO_1 ui;
    DWORD err;
    NET_API_STATUS st;

    _snwprintf(g_user, ARRAYSIZE(g_user), L"rpcnego%lu", GetCurrentProcessId() % 100000);
    memset(&ui, 0, sizeof(ui));
    ui.usri1_name = g_user;
    ui.usri1_password = (LPWSTR)TEST_PASSWORD;
    ui.usri1_priv = USER_PRIV_USER;
    ui.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    st = NetUserAdd(NULL, 1, (LPBYTE)&ui, &err);
    if (st != NERR_Success)
    {
        skip("NetUserAdd failed (%lu)\n", (unsigned long)st);
        return FALSE;
    }
    return TRUE;
}

START_TEST(negotiate_auth)
{
    SEC_WINNT_AUTH_IDENTITY_W identity;
    RPC_STATUS status;
    DWORD pid = GetCurrentProcessId();
    WSADATA wsa;
    BOOL have_tcp;
    int i, t;

    for (i = 0; i < BIG_SIZE; i++)
    {
        g_request[i] = (BYTE)(i * 5 + 1);
        g_expected_sum += g_request[i];
    }
    if (!create_user())
        return;

    init_interface();
    sprintf(pipe_endpoint, "\\pipe\\rpcrt4_nego_np_%lu", pid);
    sprintf(tcp_endpoint, "%lu", 49000 + pid % 1000);
    WSAStartup(MAKEWORD(2, 2), &wsa);

    memset(&identity, 0, sizeof(identity));
    identity.User = (unsigned short *)g_user;
    identity.UserLength = lstrlenW(g_user);
    identity.Domain = (unsigned short *)L".";
    identity.DomainLength = 1;
    identity.Password = (unsigned short *)TEST_PASSWORD;
    identity.PasswordLength = lstrlenW(TEST_PASSWORD);
    identity.Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;

    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)pipe_endpoint, NULL);
    ok_eq_hex(status, RPC_S_OK);
    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_ip_tcp", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)tcp_endpoint, NULL);
    have_tcp = status == RPC_S_OK;
    if (!have_tcp)
        skip("ncacn_ip_tcp is not available (%ld)\n", (long)status);
    status = RpcServerRegisterAuthInfoW(NULL, RPC_C_AUTHN_GSS_NEGOTIATE, NULL, NULL);
    ok_eq_hex(status, RPC_S_OK);
    status = RpcServerRegisterAuthInfoW(NULL, RPC_C_AUTHN_WINNT, NULL, NULL);
    ok_eq_hex(status, RPC_S_OK);
    status = RpcServerRegisterIf3((RPC_IF_HANDLE)&server_if, NULL, NULL, 0, RPC_C_LISTEN_MAX_CALLS_DEFAULT,
                                  (UINT)-1, NULL, NULL);
    ok_eq_hex(status, RPC_S_OK);
    status = RpcServerRegisterIf3((RPC_IF_HANDLE)&server_if2, NULL, NULL, 0, RPC_C_LISTEN_MAX_CALLS_DEFAULT,
                                  (UINT)-1, NULL, NULL);
    ok_eq_hex(status, RPC_S_OK);
    status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok_eq_hex(status, RPC_S_OK);

    test_calls("ncacn_np", "ncacn_np", NULL, pipe_endpoint, NULL);
    test_calls("ncacn_np", "ncacn_np", NULL, pipe_endpoint, &identity);
    /* the interface has no RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH: over TCP only authenticated callers are served */
    if (have_tcp)
    {
        test_calls("ncacn_ip_tcp", "ncacn_ip_tcp", "127.0.0.1", tcp_endpoint, NULL);
        test_calls("ncacn_ip_tcp", "ncacn_ip_tcp", "127.0.0.1", tcp_endpoint, &identity);
    }
    g_identity = &identity;
    for (t = 0; t < (have_tcp ? 2 : 1); t++)
    {
        wire(W_GOOD, "the fourth leg", t);
        wire(W_NO_BIND, "alter_context before a bind", t);
        wire(W_NO_AUTH, "alter_context without a verifier", t);
        wire(W_CONTEXT_ID, "alter_context of another context id", t);
        wire(W_LEVEL, "alter_context of another level", t);
        wire(W_SERVICE, "alter_context of another service", t);
        wire(W_OTHER_IF, "alter_context of another interface", t);
        wire(W_SECOND_IF, "alter_context of another registered interface", t);
        wire(W_UNAUTH_BIND, "alter_context on a connection bound without authentication", t);
        wire(W_REJECTED_BIND, "alter_context after a bind to an interface the server does not have", t);
        wire(W_ELEMENTS, "alter_context with more presentation contexts than its data", t);
        wire(W_SYNTAXES, "alter_context with more transfer syntaxes than its data", t);
        wire(W_NO_ELEMENTS, "alter_context without a presentation context", t);
        wire(W_NTLM_LEG, "the last raw NTLM token in an alter_context", t);
        wire(W_KERBEROS_BIND, "a bind naming a service the server did not register", t);
        wire(W_MID_REQUEST, "a request before the end of the exchange", t);
        wire(W_DONE_REQUEST, "a request after the fourth leg", t);
    }

    RpcMgmtStopServerListening(NULL);
    RpcServerUnregisterIf((RPC_IF_HANDLE)&server_if2, NULL, FALSE);
    RpcServerUnregisterIf((RPC_IF_HANDLE)&server_if, NULL, FALSE);
    NetUserDel(NULL, g_user);
}
