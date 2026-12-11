/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A ncacn_ip_tcp server answers the bind a Windows client sends, over IPv6 and over IPv4.
 *              The three bind PDUs are the frames a Windows 10 client sent (captured on the wire): two
 *              presentation contexts (the interface, and the same interface with the bind-time feature
 *              negotiation transfer syntax), no authentication or an NTLM negotiate token at packet
 *              privacy / connect level (frag flags 0x03 and 0x07). The server must send a bind_ack for each.
 *              The server was silent when it could not accept an IPv6 client at all (the peer address
 *              buffer of the accept was an IPv4 sockaddr) and it never listened for IPv4 clients.
 */

#include <apitest.h>

#include <stdio.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdce.h>
#include <rpcdcep.h>

#define PKT_BIND_ACK 12
#define PKT_BIND_NAK 13

static const BYTE bind_plain[116] =
{
    0x05, 0x00, 0x0b, 0x03, 0x10, 0x00, 0x00, 0x00, 0x74, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00, 0xd0, 0x16, 0xd0, 0x16, 0x00, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x20, 0xad, 0xc0, 0x5e,
    0x21, 0x43, 0x34, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x11,
    0x01, 0x00, 0x00, 0x00, 0x04, 0x5d, 0x88, 0x8a, 0xeb, 0x1c, 0xc9, 0x11,
    0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60, 0x02, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x01, 0x00, 0x20, 0xad, 0xc0, 0x5e, 0x21, 0x43, 0x34, 0x12,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x11, 0x01, 0x00, 0x00, 0x00,
    0x2c, 0x1c, 0xb7, 0x6c, 0x12, 0x98, 0x40, 0x45, 0x03, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
};

static const BYTE bind_ntlm_connect[164] =
{
    0x05, 0x00, 0x0b, 0x03, 0x10, 0x00, 0x00, 0x00, 0xa4, 0x00, 0x28, 0x00,
    0x02, 0x00, 0x00, 0x00, 0xd0, 0x16, 0xd0, 0x16, 0x00, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x20, 0xad, 0xc0, 0x5e,
    0x21, 0x43, 0x34, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x11,
    0x01, 0x00, 0x00, 0x00, 0x04, 0x5d, 0x88, 0x8a, 0xeb, 0x1c, 0xc9, 0x11,
    0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60, 0x02, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x01, 0x00, 0x20, 0xad, 0xc0, 0x5e, 0x21, 0x43, 0x34, 0x12,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x11, 0x01, 0x00, 0x00, 0x00,
    0x2c, 0x1c, 0xb7, 0x6c, 0x12, 0x98, 0x40, 0x45, 0x03, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0a, 0x02, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x4e, 0x54, 0x4c, 0x4d, 0x53, 0x53, 0x50, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x07, 0x82, 0x08, 0xa2, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x0a, 0x00, 0x61, 0x4a, 0x00, 0x00, 0x00, 0x0f,
};

static const BYTE bind_ntlm_privacy[164] =
{
    0x05, 0x00, 0x0b, 0x07, 0x10, 0x00, 0x00, 0x00, 0xa4, 0x00, 0x28, 0x00,
    0x02, 0x00, 0x00, 0x00, 0xd0, 0x16, 0xd0, 0x16, 0x00, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x20, 0xad, 0xc0, 0x5e,
    0x21, 0x43, 0x34, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x11,
    0x01, 0x00, 0x00, 0x00, 0x04, 0x5d, 0x88, 0x8a, 0xeb, 0x1c, 0xc9, 0x11,
    0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60, 0x02, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x01, 0x00, 0x20, 0xad, 0xc0, 0x5e, 0x21, 0x43, 0x34, 0x12,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x11, 0x01, 0x00, 0x00, 0x00,
    0x2c, 0x1c, 0xb7, 0x6c, 0x12, 0x98, 0x40, 0x45, 0x03, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0a, 0x06, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x4e, 0x54, 0x4c, 0x4d, 0x53, 0x53, 0x50, 0x00,
    0x01, 0x00, 0x00, 0x00, 0xb7, 0x82, 0x08, 0xe2, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x0a, 0x00, 0x61, 0x4a, 0x00, 0x00, 0x00, 0x0f,
};

static RPC_SERVER_INTERFACE server_if;
static RPC_DISPATCH_TABLE dispatch_table;

static void WINAPI dispatch(PRPC_MESSAGE msg)
{
    msg->BufferLength = sizeof(int);
    if (I_RpcGetBuffer(msg) == RPC_S_OK)
        *(int *)msg->Buffer = 1;
}

/* reads one whole PDU; FALSE on timeout or a closed connection */
static BOOL read_pdu(SOCKET s, BYTE *buf, int cap, int *len)
{
    int got = 0, frag;

    *len = 0;
    while (got < 16)
    {
        int r = recv(s, (char *)buf + got, 16 - got, 0);
        if (r <= 0)
            return FALSE;
        got += r;
    }
    frag = buf[8] | (buf[9] << 8);
    if (frag < 16 || frag > cap)
        return FALSE;
    while (got < frag)
    {
        int r = recv(s, (char *)buf + got, frag - got, 0);
        if (r <= 0)
            return FALSE;
        got += r;
    }
    *len = got;
    return TRUE;
}

/* a request without a stub: context 0, the operation number given */
static void make_request(BYTE *pdu, DWORD call_id, WORD opnum)
{
    memset(pdu, 0, 24);
    pdu[0] = 5;
    pdu[2] = 0; /* request */
    pdu[3] = 3; /* first and last fragment */
    pdu[4] = 0x10; /* little endian, ASCII, IEEE */
    pdu[8] = 24; /* frag_len */
    *(DWORD *)(pdu + 12) = call_id;
    *(WORD *)(pdu + 22) = opnum;
}

static void test_bind(int family, const char *name, USHORT port, const BYTE *bind_pdu, int bind_len, const char *row,
                      BOOL expect_auth)
{
    SOCKET s;
    struct sockaddr_storage ss;
    int sslen;
    DWORD timeout = 8000;
    BYTE ack[1024];
    int len = 0, i, pos, results;
    BOOL got;

    memset(&ss, 0, sizeof(ss));
    if (family == AF_INET6)
    {
        struct sockaddr_in6 *a = (struct sockaddr_in6 *)&ss;
        a->sin6_family = AF_INET6;
        a->sin6_port = htons(port);
        a->sin6_addr.s6_addr[15] = 1;
        sslen = sizeof(*a);
    }
    else
    {
        struct sockaddr_in *a = (struct sockaddr_in *)&ss;
        a->sin_family = AF_INET;
        a->sin_port = htons(port);
        a->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sslen = sizeof(*a);
    }

    s = socket(family, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
    {
        skip("%s %s: no socket (%d)\n", name, row, WSAGetLastError());
        return;
    }
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    if (connect(s, (struct sockaddr *)&ss, sslen))
    {
        ok(family == AF_INET6 && (WSAGetLastError() == WSAEADDRNOTAVAIL || WSAGetLastError() == WSAEAFNOSUPPORT),
           "%s %s: connect failed: %d\n", name, row, WSAGetLastError());
        closesocket(s);
        return;
    }
    ok(send(s, (const char *)bind_pdu, bind_len, 0) == bind_len, "%s %s: send failed: %d\n", name, row, WSAGetLastError());

    got = read_pdu(s, ack, sizeof(ack), &len);
    ok(got, "%s %s: no answer to the bind (error %d)\n", name, row, WSAGetLastError());
    if (got)
    {
        int frag = ack[8] | (ack[9] << 8), auth_len = ack[10] | (ack[11] << 8);
        int sec_len = ack[24] | (ack[25] << 8);

        ok(ack[0] == 5 && ack[2] == PKT_BIND_ACK, "%s %s: PDU type %u, expected bind_ack\n", name, row, ack[2]);
        ok(frag == len, "%s %s: frag_len %d, read %d\n", name, row, frag, len);
        ok(!memcmp(ack + 12, bind_pdu + 12, 4), "%s %s: call id %lu, the bind had %lu\n", name, row,
           *(DWORD *)(ack + 12), *(DWORD *)(bind_pdu + 12));
        if (expect_auth)
        {
            ok(auth_len > 0, "%s %s: no authentication token in the bind_ack\n", name, row);
            if (auth_len > 0 && frag >= auth_len + 8)
                ok(ack[frag - auth_len - 8] == RPC_C_AUTHN_WINNT, "%s %s: auth type %u\n", name, row,
                   ack[frag - auth_len - 8]);
        }
        else
            ok(auth_len == 0, "%s %s: auth_len %d, expected none\n", name, row, auth_len);
        pos = 26 + sec_len;
        pos = (pos + 3) & ~3;
        results = pos < len ? ack[pos] : -1;
        ok(results == 2, "%s %s: %d results, expected 2 (one per presentation context)\n", name, row, results);
        if (results == 2)
        {
            /* context 0 (the interface with NDR) is accepted; what the second (bind-time feature negotiation)
             * gets is not asserted: it is not a transfer syntax this server implements */
            i = ack[pos + 4] | (ack[pos + 5] << 8);
            ok(i == 0, "%s %s: context 0 result %d, expected acceptance\n", name, row, i);
        }

        if (!expect_auth)
        {
            BYTE req[24], rsp[1024];
            int rlen;

            /* a call on the accepted context: the response (and the fault of an operation the interface does not
             * have) carry the call id of the request */
            make_request(req, 7, 0);
            ok(send(s, (const char *)req, sizeof(req), 0) == sizeof(req), "%s %s: request not sent\n", name, row);
            got = read_pdu(s, rsp, sizeof(rsp), &rlen);
            ok(got, "%s %s: no answer to the request (error %d)\n", name, row, WSAGetLastError());
            if (got)
            {
                ok(rsp[2] == 2, "%s %s: PDU type %u, expected a response\n", name, row, rsp[2]);
                ok(*(DWORD *)(rsp + 12) == 7, "%s %s: response call id %lu, expected 7\n", name, row, *(DWORD *)(rsp + 12));
            }
            make_request(req, 8, 5);
            ok(send(s, (const char *)req, sizeof(req), 0) == sizeof(req), "%s %s: request not sent\n", name, row);
            got = read_pdu(s, rsp, sizeof(rsp), &rlen);
            ok(got, "%s %s: no answer to the call of an unknown operation (error %d)\n", name, row, WSAGetLastError());
            if (got)
            {
                ok(rsp[2] == 3, "%s %s: PDU type %u, expected a fault\n", name, row, rsp[2]);
                ok(*(DWORD *)(rsp + 12) == 8, "%s %s: fault call id %lu, expected 8\n", name, row, *(DWORD *)(rsp + 12));
            }
        }
    }
    closesocket(s);
}

START_TEST(TcpBindWire)
{
    static RPC_DISPATCH_FUNCTION function = (RPC_DISPATCH_FUNCTION)dispatch;
    static const RPC_SYNTAX_IDENTIFIER ndr_syntax =
        { { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 } };
    RPC_STATUS status;
    WSADATA wsa;
    char endpoint[16];
    USHORT port = 48000 + GetCurrentProcessId() % 1000;
    int fam;

    WSAStartup(MAKEWORD(2, 2), &wsa);
    dispatch_table.DispatchTableCount = 1;
    dispatch_table.DispatchTable = &function;
    server_if.Length = sizeof(server_if);
    /* the interface the captured binds name: 5ec0ad20-4321-1234-0000-000000000011 v1.0 */
    server_if.InterfaceId.SyntaxGUID.Data1 = 0x5ec0ad20;
    server_if.InterfaceId.SyntaxGUID.Data2 = 0x4321;
    server_if.InterfaceId.SyntaxGUID.Data3 = 0x1234;
    server_if.InterfaceId.SyntaxGUID.Data4[7] = 0x11;
    server_if.InterfaceId.SyntaxVersion.MajorVersion = 1;
    server_if.TransferSyntax = ndr_syntax;
    server_if.DispatchTable = &dispatch_table;

    sprintf(endpoint, "%u", port);
    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_ip_tcp", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)endpoint, NULL);
    if (status != RPC_S_OK)
    {
        skip("ncacn_ip_tcp is not available (%ld)\n", (long)status);
        return;
    }
    status = RpcServerRegisterAuthInfoA(NULL, RPC_C_AUTHN_WINNT, NULL, NULL);
    ok(status == RPC_S_OK, "RpcServerRegisterAuthInfo: %ld\n", (long)status);
    /* the calls below are made without authentication: over TCP only an interface registered with
     * RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH serves them (as on Windows 10) */
    status = RpcServerRegisterIf2((RPC_IF_HANDLE)&server_if, NULL, NULL, RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,
                                  RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1, NULL);
    ok(status == RPC_S_OK, "RpcServerRegisterIf2: %ld\n", (long)status);
    status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok(status == RPC_S_OK, "RpcServerListen: %ld\n", (long)status);

    for (fam = 0; fam < 2; fam++)
    {
        int f = fam ? AF_INET : AF_INET6;
        const char *name = fam ? "IPv4" : "IPv6";

        test_bind(f, name, port, bind_plain, sizeof(bind_plain), "plain bind, flags 0x03", FALSE);
        test_bind(f, name, port, bind_ntlm_connect, sizeof(bind_ntlm_connect), "NTLM bind, flags 0x03", TRUE);
        test_bind(f, name, port, bind_ntlm_privacy, sizeof(bind_ntlm_privacy), "NTLM bind, flags 0x07", TRUE);
    }

    RpcMgmtStopServerListening(NULL);
    RpcServerUnregisterIf((RPC_IF_HANDLE)&server_if, NULL, FALSE);
    WSACleanup();
}
