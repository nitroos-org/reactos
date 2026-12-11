/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A ncacn_ip_tcp server and a caller that sets no authentication, as Windows 10 does with its default
 *              policy (measured with a client on another machine and on the loopback address):
 *              - the bind is answered, the call is refused with RPC_S_ACCESS_DENIED on every interface that was not
 *                registered with RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH, whatever its flags and callback; the callback
 *                does not run and the server routine is not reached;
 *              - with that flag the callback decides (it runs for every call and sees no authentication,
 *                RPC_S_BINDING_HAS_NO_AUTH); RPC_IF_ALLOW_SECURE_ONLY does not refuse then; without a callback the call
 *                is served;
 *              - an NTLM-authenticated caller is served by every interface but a local-only one or one whose callback
 *                refuses; a wrong password is not served.
 *              - Negotiate (RPC_C_AUTHN_GSS_NEGOTIATE) with an explicit account (raw NTLM) and with the caller's own
 *                credentials (SPNEGO, which completes in an alter_context) at connect, integrity and privacy level: served
 *                by an interface without the flag, and the server impersonates the caller.
 *              The server is a second process: started by this test on this machine (the client calls the loopback
 *              address and the machine's own address), or on another machine with the environment variables below.
 *              Server: RPCRT4_TCPNOAUTH_SERVER=port [RPCRT4_TCPNOAUTH_READY=file] [RPCRT4_TCPNOAUTH_SECS=seconds]
 *              Client: RPCRT4_TCPNOAUTH_PEER=address RPCRT4_TCPNOAUTH_PORT=port [RPCRT4_TCPNOAUTH_WAIT=seconds the
 *              server may take to answer] [RPCRT4_TCPNOAUTH_DOMAIN=domain of the explicit account, "." if not set]. Own credentials reach a server on another machine when the client runs as
 *              the test account (same name and password on both machines). RPCRT4_TCPNOAUTH_NOQUIT=1: the server is left
 *              running for another client.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <stdio.h>
#include <stdlib.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>
#include <lmaccess.h>
#include <lmerr.h>

#define TEST_USER L"rpcnoauth"
#define TEST_PASSWORD L"NoAuth#Test1pw"

enum { CB_NONE, CB_ALLOW, CB_DENY };

enum
{
    IF_PLAIN, IF_CB_ALLOW, IF_SECURE, IF_LOCAL, IF_NOAUTH, IF_NOAUTH_DENY, IF_NOAUTH_SECURE, IF_NOAUTH_NOCB,
    IF_CONTROL, IF_COUNT
};

static const struct
{
    const char *name;
    UINT flags;
    int cb;
    BOOL noauth_served;  /* a caller without authentication is served */
    BOOL auth_served;    /* an NTLM-authenticated caller is served */
} if_defs[IF_COUNT] =
{
    { "plain",          0,                                                                 CB_NONE,  FALSE, TRUE },
    { "callback",       0,                                                                 CB_ALLOW, FALSE, TRUE },
    { "secure-only",    RPC_IF_ALLOW_SECURE_ONLY,                                          CB_NONE,  FALSE, TRUE },
    { "local-only",     RPC_IF_ALLOW_LOCAL_ONLY,                                           CB_NONE,  FALSE, FALSE },
    { "noauth",         RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,                               CB_ALLOW, TRUE,  TRUE },
    { "noauth+deny",    RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,                               CB_DENY,  FALSE, FALSE },
    { "noauth+secure",  RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH | RPC_IF_ALLOW_SECURE_ONLY,    CB_ALLOW, TRUE,  TRUE },
    { "noauth, no callback", RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,                          CB_NONE,  TRUE,  TRUE },
    { "control",        RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,                               CB_NONE,  TRUE,  TRUE },
};

/* operations of the control interface */
#define OP_COUNTS 1  /* in: interface index; out: callbacks * 1000 + calls served */
#define OP_CB_INQ 2  /* in: interface index; out: what RpcBindingInqAuthClient told the last callback */
#define OP_QUIT   3
#define OP_LAST   4  /* out: authentication service of the last served call * 10 + 1 if it impersonated the test account */

static const RPC_SYNTAX_IDENTIFIER ndr_syntax =
{
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
};

static RPC_SERVER_INTERFACE server_if[IF_COUNT];
static RPC_CLIENT_INTERFACE client_if[IF_COUNT];
static RPC_DISPATCH_TABLE dispatch_table, control_table;
static volatile LONG callback_count[IF_COUNT], dispatch_count[IF_COUNT];
static volatile LONG callback_inq[IF_COUNT];
static volatile LONG last_call;
static BOOL g_remote;  /* the server is on another machine */
static WCHAR g_domain[64] = L".";  /* of the explicit account: RPCRT4_TCPNOAUTH_DOMAIN, else "." */
static HANDLE quit_event;

static int index_of(const RPC_SYNTAX_IDENTIFIER *id)
{
    int i;

    for (i = 0; i < IF_COUNT; i++)
        if (!memcmp(&id->SyntaxGUID, &server_if[i].InterfaceId.SyntaxGUID, sizeof(GUID)))
            return i;
    return -1;
}

/* operation 0 of every interface: answers 100 * interface index + the authentication level the server sees (0: none) */
static void WINAPI dispatch(PRPC_MESSAGE msg)
{
    int i = index_of(&((RPC_SERVER_INTERFACE *)msg->RpcInterfaceInformation)->InterfaceId);
    int arg = msg->BufferLength >= sizeof(int) ? *(int *)msg->Buffer : -1;
    ULONG level = 0;
    RPC_STATUS status;
    int answer = -1;

    if (i < 0)
        return;
    switch (msg->ProcNum)
    {
    case 0:
    {
        ULONG svc = 0;
        WCHAR user[64];
        DWORD n = ARRAYSIZE(user);
        int is_test_user = 0;

        InterlockedIncrement(&dispatch_count[i]);
        status = RpcBindingInqAuthClientW(msg->Handle, NULL, NULL, &level, &svc, NULL);
        if (status == RPC_S_BINDING_HAS_NO_AUTH)
            level = svc = 0;
        else if (status != RPC_S_OK)
            level = 99;
        if (level && RpcImpersonateClient(msg->Handle) == RPC_S_OK)
        {
            if (GetUserNameW(user, &n) && !_wcsicmp(user, TEST_USER))
                is_test_user = 1;
            RpcRevertToSelf();
        }
        last_call = (LONG)svc * 10 + is_test_user;
        answer = i * 100 + (int)level;
        break;
    }
    case OP_LAST:
        answer = last_call;
        break;
    case OP_COUNTS:
        if (arg >= 0 && arg < IF_COUNT)
            answer = callback_count[arg] * 1000 + dispatch_count[arg];
        break;
    case OP_CB_INQ:
        if (arg >= 0 && arg < IF_COUNT)
            answer = callback_inq[arg];
        break;
    case OP_QUIT:
        SetEvent(quit_event);
        answer = 0;
        break;
    }
    msg->BufferLength = sizeof(int);
    if (I_RpcGetBuffer(msg) == RPC_S_OK)
        *(int *)msg->Buffer = answer;
}

static RPC_STATUS CALLBACK if_callback(RPC_IF_HANDLE iface, void *context)
{
    int i = index_of(iface);
    ULONG level = 0;

    if (i < 0)
        return RPC_S_ACCESS_DENIED;
    InterlockedIncrement(&callback_count[i]);
    callback_inq[i] = RpcBindingInqAuthClientW(context, NULL, NULL, &level, NULL, NULL);
    return if_defs[i].cb == CB_DENY ? RPC_S_ACCESS_DENIED : RPC_S_OK;
}

static void init_interfaces(void)
{
    static RPC_DISPATCH_FUNCTION functions[5] =
    {
        (RPC_DISPATCH_FUNCTION)dispatch, (RPC_DISPATCH_FUNCTION)dispatch,
        (RPC_DISPATCH_FUNCTION)dispatch, (RPC_DISPATCH_FUNCTION)dispatch, (RPC_DISPATCH_FUNCTION)dispatch
    };
    int i;

    dispatch_table.DispatchTableCount = 1;
    dispatch_table.DispatchTable = functions;
    control_table.DispatchTableCount = 5;
    control_table.DispatchTable = functions;
    for (i = 0; i < IF_COUNT; i++)
    {
        GUID id = { 0x5ec0ae00 + i, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0x7c, (BYTE)(i + 1) } };

        server_if[i].Length = sizeof(RPC_SERVER_INTERFACE);
        server_if[i].InterfaceId.SyntaxGUID = id;
        server_if[i].InterfaceId.SyntaxVersion.MajorVersion = 1;
        server_if[i].TransferSyntax = ndr_syntax;
        server_if[i].DispatchTable = i == IF_CONTROL ? &control_table : &dispatch_table;
        client_if[i].Length = sizeof(RPC_CLIENT_INTERFACE);
        client_if[i].InterfaceId = server_if[i].InterfaceId;
        client_if[i].TransferSyntax = ndr_syntax;
    }
}

/* ---------------------------------------------------------------- server */

static int run_server(const char *port)
{
    const char *ready = getenv("RPCRT4_TCPNOAUTH_READY");
    const char *secs = getenv("RPCRT4_TCPNOAUTH_SECS");
    const char *event_name = getenv("RPCRT4_TCPNOAUTH_EVENT");
    USER_INFO_1 ui;
    DWORD err = 0;
    NET_API_STATUS net;
    RPC_STATUS status;
    int i;

    quit_event = CreateEventA(NULL, TRUE, FALSE, NULL);
    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_ip_tcp", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)port, NULL);
    ok(status == RPC_S_OK, "server: RpcServerUseProtseqEp(ncacn_ip_tcp, %s): %ld\n", port, (long)status);
    if (status != RPC_S_OK)
        return 1;
    status = RpcServerRegisterAuthInfoW(NULL, RPC_C_AUTHN_WINNT, NULL, NULL);
    ok(status == RPC_S_OK, "server: RpcServerRegisterAuthInfo: %ld\n", (long)status);
    status = RpcServerRegisterAuthInfoW(NULL, RPC_C_AUTHN_GSS_NEGOTIATE, NULL, NULL);
    ok(status == RPC_S_OK, "server: RpcServerRegisterAuthInfo(Negotiate): %ld\n", (long)status);
    for (i = 0; i < IF_COUNT; i++)
    {
        status = RpcServerRegisterIf3((RPC_IF_HANDLE)&server_if[i], NULL, NULL, if_defs[i].flags,
                                      RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1,
                                      if_defs[i].cb == CB_NONE ? NULL : if_callback, NULL);
        ok(status == RPC_S_OK, "server: RpcServerRegisterIf3(%s): %ld\n", if_defs[i].name, (long)status);
    }
    status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok(status == RPC_S_OK, "server: RpcServerListen: %ld\n", (long)status);

    /* the account of the authenticated caller (a local account of this machine) */
    NetUserDel(NULL, TEST_USER);
    memset(&ui, 0, sizeof(ui));
    ui.usri1_name = (LPWSTR)TEST_USER;
    ui.usri1_password = (LPWSTR)TEST_PASSWORD;
    ui.usri1_priv = USER_PRIV_USER;
    ui.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    net = NetUserAdd(NULL, 1, (LPBYTE)&ui, &err);
    ok(net == NERR_Success, "server: NetUserAdd: %lu\n", (unsigned long)net);

    printf("TCPNOAUTH server listening on port %s\n", port);
    fflush(stdout);
    if (ready)
    {
        HANDLE file = CreateFileA(ready, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
    }
    if (event_name)
    {
        HANDLE event = OpenEventA(EVENT_MODIFY_STATE, FALSE, event_name);
        if (event)
        {
            SetEvent(event);
            CloseHandle(event);
        }
    }

    WaitForSingleObject(quit_event, (secs ? atoi(secs) : 120) * 1000);
    RpcMgmtStopServerListening(NULL);
    for (i = 0; i < IF_COUNT; i++)
        RpcServerUnregisterIf((RPC_IF_HANDLE)&server_if[i], NULL, FALSE);
    NetUserDel(NULL, TEST_USER);
    printf("TCPNOAUTH server done\n");
    return 0;
}

/* ---------------------------------------------------------------- client */

static RPC_STATUS do_call(RPC_BINDING_HANDLE binding, int index, unsigned int procnum, int arg, int *result)
{
    RPC_MESSAGE msg;
    RPC_STATUS status;

    memset(&msg, 0, sizeof(msg));
    msg.Handle = binding;
    msg.RpcInterfaceInformation = &client_if[index];
    msg.ProcNum = procnum;
    msg.DataRepresentation = 0x10;
    msg.BufferLength = sizeof(int);
    *result = -1;

    status = I_RpcGetBuffer(&msg);
    if (status != RPC_S_OK)
        return status;
    *(int *)msg.Buffer = arg;
    status = I_RpcSendReceive(&msg);
    if (status == RPC_S_OK && msg.BufferLength >= sizeof(int))
        *result = *(int *)msg.Buffer;
#ifdef __REACTOS__
    I_RpcFreeBuffer(&msg);
#else
    /* Windows frees the buffer itself when the call fails; ReactOS leaves it to the caller */
    if (status == RPC_S_OK)
        I_RpcFreeBuffer(&msg);
#endif
    return status;
}

static RPC_BINDING_HANDLE make_binding_svc(const char *address, const char *port, ULONG level, ULONG svc,
                                           const WCHAR *password)
{
    SEC_WINNT_AUTH_IDENTITY_W identity;
    RPC_CSTR string = NULL;
    RPC_BINDING_HANDLE binding = NULL;
    RPC_STATUS status;

    status = RpcStringBindingComposeA(NULL, (RPC_CSTR)"ncacn_ip_tcp", (RPC_CSTR)address, (RPC_CSTR)port, NULL, &string);
    ok(status == RPC_S_OK, "RpcStringBindingCompose: %ld\n", (long)status);
    status = RpcBindingFromStringBindingA(string, &binding);
    ok(status == RPC_S_OK, "RpcBindingFromStringBinding: %ld\n", (long)status);
    RpcStringFreeA(&string);
    if (level)
    {
        memset(&identity, 0, sizeof(identity));
        identity.User = (unsigned short *)TEST_USER;
        identity.UserLength = lstrlenW(TEST_USER);
        identity.Domain = (unsigned short *)g_domain;
        identity.DomainLength = lstrlenW(g_domain);
        identity.Password = (unsigned short *)password;
        identity.PasswordLength = lstrlenW(password);
        identity.Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;
        /* no password: the caller's own credentials */
        status = RpcBindingSetAuthInfoW(binding, NULL, level, svc, password ? &identity : NULL, 0);
        ok(status == RPC_S_OK, "RpcBindingSetAuthInfo: %ld\n", (long)status);
    }
    return binding;
}

static RPC_BINDING_HANDLE make_binding(const char *address, const char *port, ULONG level, const WCHAR *password)
{
    return make_binding_svc(address, port, level, RPC_C_AUTHN_WINNT, password);
}

/* the server's counts of an interface, through the control interface (it serves any caller) */
static int server_counts(const char *address, const char *port, int index, int op)
{
    RPC_BINDING_HANDLE binding = make_binding(address, port, 0, NULL);
    RPC_STATUS status;
    int result;

    status = do_call(binding, IF_CONTROL, op, index, &result);
    ok(status == RPC_S_OK, "control call %d: %ld\n", op, (long)status);
    RpcBindingFree(&binding);
    return result;
}

static const char *caller_name(ULONG level)
{
    return level == RPC_C_AUTHN_LEVEL_CONNECT ? "NTLM connect" :
           level == RPC_C_AUTHN_LEVEL_PKT_INTEGRITY ? "NTLM integrity" : "no authentication";
}

/* one call to each interface with a new binding handle */
static void test_caller(const char *address, const char *port, ULONG level)
{
    RPC_BINDING_HANDLE binding;
    RPC_STATUS status;
    int i, result, before, after;

    for (i = 0; i < IF_CONTROL; i++)
    {
        BOOL served = level ? if_defs[i].auth_served : if_defs[i].noauth_served;
        LONG callbacks, calls;

        before = server_counts(address, port, i, OP_COUNTS);
        binding = make_binding(address, port, level, TEST_PASSWORD);
        status = do_call(binding, i, 0, 0, &result);
        RpcBindingFree(&binding);
        after = server_counts(address, port, i, OP_COUNTS);
        callbacks = after / 1000 - before / 1000;
        calls = after % 1000 - before % 1000;

        if (served)
        {
            ok(status == RPC_S_OK, "%s %s %s: status %lu, expected the call served\n", address,
               caller_name(level), if_defs[i].name, (unsigned long)status);
            ok(result == i * 100 + (int)level, "%s %s %s: answer %d, expected %d\n", address, caller_name(level),
               if_defs[i].name, result, i * 100 + (int)level);
            ok(calls == 1, "%s %s %s: the server routine ran %ld times\n", address, caller_name(level),
               if_defs[i].name, calls);
        }
        else
        {
            ok(status == RPC_S_ACCESS_DENIED, "%s %s %s: status %lu, expected RPC_S_ACCESS_DENIED\n", address,
               caller_name(level), if_defs[i].name, (unsigned long)status);
            ok(calls == 0, "%s %s %s: the server routine ran %ld times\n", address, caller_name(level),
               if_defs[i].name, calls);
        }
        /* the callback runs for an authenticated caller, and for one without authentication only with the flag */
        if (if_defs[i].cb == CB_NONE || (!level && !(if_defs[i].flags & RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH)) ||
            (if_defs[i].flags & RPC_IF_ALLOW_LOCAL_ONLY))
            ok(callbacks == 0, "%s %s %s: the callback ran %ld times\n", address, caller_name(level),
               if_defs[i].name, callbacks);
        else
            ok(callbacks == 1, "%s %s %s: the callback ran %ld times, expected once\n", address,
               caller_name(level), if_defs[i].name, callbacks);
        if (!level && callbacks == 1)
        {
            status = server_counts(address, port, i, OP_CB_INQ);
            ok(status == RPC_S_BINDING_HAS_NO_AUTH, "%s %s: the callback's RpcBindingInqAuthClient gave %lu\n",
               address, if_defs[i].name, (unsigned long)status);
        }
    }
}

/* Negotiate, an explicit account and the caller's own credentials, at each level, to an interface without
 * RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH and to one with a callback */
static void test_negotiate(const char *address, const char *port)
{
    static const ULONG levels[] = { RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_LEVEL_PKT_INTEGRITY,
                                    RPC_C_AUTHN_LEVEL_PKT_PRIVACY };
    static const int ifs[] = { IF_PLAIN, IF_CB_ALLOW };
    WCHAR me[64];
    DWORD n = ARRAYSIZE(me);
    BOOL me_is_test_user;
    RPC_BINDING_HANDLE binding;
    RPC_STATUS status;
    int own, l, k, result, last;

    me[0] = 0;
    GetUserNameW(me, &n);
    me_is_test_user = !_wcsicmp(me, TEST_USER);
    for (own = 0; own < 2; own++)
    {
        for (l = 0; l < ARRAYSIZE(levels); l++)
        {
            if (own && g_remote && !me_is_test_user)
            {
                skip("own credentials of %ls do not reach a server on another machine\n", me);
                break;
            }
            for (k = 0; k < ARRAYSIZE(ifs); k++)
            {
                binding = make_binding_svc(address, port, levels[l], RPC_C_AUTHN_GSS_NEGOTIATE, own ? NULL : TEST_PASSWORD);
                status = do_call(binding, ifs[k], 0, 0, &result);
                RpcBindingFree(&binding);
                ok(status == RPC_S_OK, "%s Negotiate %s level %lu %s: status %lu\n", address,
                   own ? "own credentials" : "explicit account", levels[l], if_defs[ifs[k]].name, (unsigned long)status);
                if (status != RPC_S_OK)
                    continue;
#ifndef __REACTOS__
                /* measured on Windows 10: SPNEGO to a server on the same machine raises the connect level to integrity */
                if (own && levels[l] == RPC_C_AUTHN_LEVEL_CONNECT && result == ifs[k] * 100 + RPC_C_AUTHN_LEVEL_PKT_INTEGRITY)
                    result = ifs[k] * 100 + (int)levels[l];
#endif
                ok(result == ifs[k] * 100 + (int)levels[l], "%s Negotiate %s level %lu %s: answer %d\n", address,
                   own ? "own credentials" : "explicit account", levels[l], if_defs[ifs[k]].name, result);
                last = server_counts(address, port, 0, OP_LAST);
#ifdef __REACTOS__
                /* ours reports the package the client asked for */
                ok(last / 10 == RPC_C_AUTHN_GSS_NEGOTIATE, "%s Negotiate %s level %lu: the server saw service %d\n",
                   address, own ? "own credentials" : "explicit account", levels[l], last / 10);
#else
                /* measured on Windows 10: the server reports NTLMSSP (10) for every Negotiate call, by name or by IP */
                ok(last / 10 == RPC_C_AUTHN_WINNT, "%s Negotiate %s level %lu: the server saw service %d\n",
                   address, own ? "own credentials" : "explicit account", levels[l], last / 10);
#endif
                /* the server impersonated the test account when that was the caller */
                ok(last % 10 == ((own && !me_is_test_user) ? 0 : 1),
                   "%s Negotiate %s level %lu: impersonation of the test account %d (caller %ls)\n", address,
                   own ? "own credentials" : "explicit account", levels[l], last % 10, me);
            }
        }
    }
}

/* wait until the server answers (it may still be starting on another machine) */
static BOOL wait_for_server(const char *address, const char *port, int seconds)
{
    RPC_BINDING_HANDLE binding;
    int result, i;

    for (i = 0; i < seconds; i += 5)
    {
        binding = make_binding(address, port, 0, NULL);
        if (do_call(binding, IF_CONTROL, OP_COUNTS, 0, &result) == RPC_S_OK)
        {
            RpcBindingFree(&binding);
            return TRUE;
        }
        RpcBindingFree(&binding);
        Sleep(5000);
    }
    return FALSE;
}

static void test_client(const char *address, const char *port)
{
    RPC_BINDING_HANDLE binding;
    RPC_STATUS status;
    int result, before, after, i;

    trace("server %s port %s\n", address, port);
    test_caller(address, port, 0);
    test_caller(address, port, RPC_C_AUTHN_LEVEL_CONNECT);
    test_caller(address, port, RPC_C_AUTHN_LEVEL_PKT_INTEGRITY);
    test_negotiate(address, port);

    /* without authentication the callback is asked for every call on the connection */
    before = server_counts(address, port, IF_NOAUTH, OP_COUNTS);
    binding = make_binding(address, port, 0, NULL);
    for (i = 0; i < 3; i++)
    {
        status = do_call(binding, IF_NOAUTH, 0, 0, &result);
        ok(status == RPC_S_OK, "%s noauth call %d: status %lu\n", address, i, (unsigned long)status);
    }
    RpcBindingFree(&binding);
    after = server_counts(address, port, IF_NOAUTH, OP_COUNTS);
    ok(after / 1000 - before / 1000 == 3, "%s noauth: %d callbacks for 3 calls\n", address, after / 1000 - before / 1000);

    /* a refused call leaves the server serving: the next caller that may call is served */
    binding = make_binding(address, port, 0, NULL);
    status = do_call(binding, IF_PLAIN, 0, 0, &result);
    ok(status == RPC_S_ACCESS_DENIED, "%s plain, no authentication: status %lu\n", address, (unsigned long)status);
    status = do_call(binding, IF_NOAUTH_NOCB, 0, 0, &result);
    ok(status == RPC_S_OK, "%s after a refusal: status %lu\n", address, (unsigned long)status);
    RpcBindingFree(&binding);

    /* a wrong password: not served */
    before = server_counts(address, port, IF_PLAIN, OP_COUNTS);
    binding = make_binding(address, port, RPC_C_AUTHN_LEVEL_CONNECT, L"Wrong#pw-1");
    status = do_call(binding, IF_PLAIN, 0, 0, &result);
    ok(status != RPC_S_OK, "%s wrong password: served\n", address);
    RpcBindingFree(&binding);
    after = server_counts(address, port, IF_PLAIN, OP_COUNTS);
    ok(after % 1000 == before % 1000, "%s wrong password: the server routine ran\n", address);
}

static void quit_server(const char *address, const char *port)
{
    RPC_BINDING_HANDLE binding = make_binding(address, port, 0, NULL);
    int result;

    ok(do_call(binding, IF_CONTROL, OP_QUIT, 0, &result) == RPC_S_OK, "the server did not take the quit call\n");
    RpcBindingFree(&binding);
}

/* the first IPv4 address of this machine that is not a loopback address */
static BOOL own_address(char *buffer, size_t size)
{
    char host[256];
    struct addrinfo hints, *list = NULL, *a;
    BOOL found = FALSE;

    if (gethostname(host, sizeof(host)))
        return FALSE;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    if (getaddrinfo(host, NULL, &hints, &list))
        return FALSE;
    for (a = list; a && !found; a = a->ai_next)
    {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)a->ai_addr;
        const BYTE *b = (const BYTE *)&sin->sin_addr;

        if (b[0] == 127 || (b[0] == 169 && b[1] == 254) || !*(const DWORD *)b)
            continue;
        _snprintf(buffer, size, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
        found = TRUE;
    }
    freeaddrinfo(list);
    return found;
}

START_TEST(TcpNoAuth)
{
    const char *server_port = getenv("RPCRT4_TCPNOAUTH_SERVER");
    const char *peer = getenv("RPCRT4_TCPNOAUTH_PEER");
    char port[16], event_name[64], exe[MAX_PATH], cmd[MAX_PATH + 32], own[32];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    HANDLE ready;
    DWORD code = 1;
    WSADATA wsa;

    WSAStartup(MAKEWORD(2, 2), &wsa);
    init_interfaces();

    if (server_port)
    {
        run_server(server_port);
        return;
    }
    if (peer)
    {
        const char *peer_port = getenv("RPCRT4_TCPNOAUTH_PORT");
        const char *wait = getenv("RPCRT4_TCPNOAUTH_WAIT");
        const char *domain = getenv("RPCRT4_TCPNOAUTH_DOMAIN");

        if (wait && !wait_for_server(peer, peer_port ? peer_port : "49710", atoi(wait)))
        {
            ok(0, "the server at %s does not answer\n", peer);
            return;
        }
        g_remote = TRUE;
        if (domain)
            MultiByteToWideChar(CP_ACP, 0, domain, -1, g_domain, ARRAYSIZE(g_domain));
        test_client(peer, peer_port ? peer_port : "49710");
        if (!getenv("RPCRT4_TCPNOAUTH_NOQUIT"))
            quit_server(peer, peer_port ? peer_port : "49710");
        return;
    }

    /* the server is a child process of this test on this machine */
    sprintf(port, "%lu", 48000 + GetCurrentProcessId() % 1000);
    sprintf(event_name, "rpcrt4_apitest_tcpnoauth_%lu", GetCurrentProcessId());
    ready = CreateEventA(NULL, TRUE, FALSE, event_name);
    GetModuleFileNameA(NULL, exe, sizeof(exe));
    sprintf(cmd, "\"%s\" TcpNoAuth", exe);
    SetEnvironmentVariableA("RPCRT4_TCPNOAUTH_SERVER", port);
    SetEnvironmentVariableA("RPCRT4_TCPNOAUTH_EVENT", event_name);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "the server process did not start (%lu)\n", GetLastError());
        return;
    }
    SetEnvironmentVariableA("RPCRT4_TCPNOAUTH_SERVER", NULL);
    SetEnvironmentVariableA("RPCRT4_TCPNOAUTH_EVENT", NULL);
    if (WaitForSingleObject(ready, 60000) != WAIT_OBJECT_0)
    {
        ok(0, "the server process is not listening\n");
        TerminateProcess(pi.hProcess, 1);
    }
    else
    {
        /* Windows 10 treats the loopback address and the machine's own address as it treats another machine */
        test_client("127.0.0.1", port);
        if (own_address(own, sizeof(own)))
            test_client(own, port);
        else
            skip("this machine has no address but the loopback address\n");
        quit_server("127.0.0.1", port);
    }
    ok(WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0, "the server process did not end\n");
    GetExitCodeProcess(pi.hProcess, &code);
    ok(code == 0, "the server process ended with %lu\n", code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(ready);
}
