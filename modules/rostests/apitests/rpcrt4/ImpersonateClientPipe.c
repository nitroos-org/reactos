/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     RpcImpersonateClient over the transports that impersonate through the named pipe (ncalrpc and ncacn_np
 *              without an authentication service): when it reports RPC_S_OK the server thread holds the caller's token,
 *              RpcRevertToSelf takes it away again, and outside a call it reports an error and sets no token.
 *              The caller is told apart from the server by a privilege that is disabled in the process token and
 *              enabled in the token the calling thread impersonates.
 *              A server routine that impersonates and returns without reverting does not pass the caller's token on:
 *              the next call starts without a thread token (measured on Windows 10.0.19045, x64 and x86, admin and
 *              standard user, ncalrpc and ncacn_np, also when the next call ran on the same thread).
 *              A failing impersonation through the pipe has no trigger that a test can set up here; the transport
 *              reports any such failure as an error (RPC_S_NO_CONTEXT_AVAILABLE). Its exact status for a refusal by
 *              the kernel is not measured: the job limit that would cause one (JOB_OBJECT_SECURITY_NO_ADMIN) cannot be
 *              set on that Windows either (ERROR_NOT_SUPPORTED), so the status follows the documentation only.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <stdio.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>

static const RPC_SYNTAX_IDENTIFIER ndr_syntax =
{
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
};

static RPC_SERVER_INTERFACE server_if;
static RPC_CLIENT_INTERFACE client_if;
static RPC_DISPATCH_TABLE dispatch_table;

/* what the server routine saw in the last call */
typedef struct
{
    DWORD entry_token;          /* 1: the thread had a token when the routine began */
    RPC_STATUS imp_status;      /* RpcImpersonateClient */
    DWORD token_error;          /* 0: OpenThreadToken worked after RpcImpersonateClient, else its error */
    DWORD level;                /* the impersonation level of that token */
    DWORD same_user;            /* its user is the user of this process */
    DWORD marker_enabled;       /* the marker privilege is enabled in it */
    RPC_STATUS revert_status;   /* RpcRevertToSelf */
    DWORD after_revert_error;   /* 0: OpenThreadToken still worked after RpcRevertToSelf, else its error */
} SEEN;

static SEEN g_seen;
static LUID g_marker;           /* a privilege disabled in the process token */

static BOOL token_user(HANDLE token, BYTE *buf, DWORD size)
{
    return GetTokenInformation(token, TokenUser, buf, size, &size);
}

static DWORD privilege_enabled(HANDLE token, LUID luid)
{
    BYTE buf[2048];
    TOKEN_PRIVILEGES *p = (TOKEN_PRIVILEGES *)buf;
    DWORD size, i;

    if (!GetTokenInformation(token, TokenPrivileges, buf, sizeof(buf), &size))
        return 0;
    for (i = 0; i < p->PrivilegeCount; i++)
        if (p->Privileges[i].Luid.LowPart == luid.LowPart && p->Privileges[i].Luid.HighPart == luid.HighPart)
            return (p->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED) ? 1 : 0;
    return 0;
}

static void WINAPI dispatch(PRPC_MESSAGE msg)
{
    BYTE mine[256], theirs[256];
    HANDLE process = NULL, token = NULL;
    SECURITY_IMPERSONATION_LEVEL level;
    DWORD size;

    memset(&g_seen, 0xff, sizeof(g_seen));
    g_seen.entry_token = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token) ? 1 : 0;
    if (g_seen.entry_token)
        CloseHandle(token);
    g_seen.imp_status = RpcImpersonateClient(msg->Handle);
    if (msg->ProcNum == 2)
        RaiseException(0xE0000001, 0, 0, NULL);   /* the routine fails while it impersonates */
    if (msg->ProcNum == 1)
    {
        /* the routine returns while it impersonates */
        msg->BufferLength = sizeof(int);
        if (I_RpcGetBuffer(msg) == RPC_S_OK)
            *(int *)msg->Buffer = 1;
        return;
    }
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    {
        g_seen.token_error = 0;
        if (GetTokenInformation(token, TokenImpersonationLevel, &level, sizeof(level), &size))
            g_seen.level = level;
        g_seen.same_user = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &process) &&
                           token_user(process, mine, sizeof(mine)) && token_user(token, theirs, sizeof(theirs)) &&
                           EqualSid(((TOKEN_USER *)mine)->User.Sid, ((TOKEN_USER *)theirs)->User.Sid);
        g_seen.marker_enabled = privilege_enabled(token, g_marker);
        if (process)
            CloseHandle(process);
        CloseHandle(token);
    }
    else
    {
        g_seen.token_error = GetLastError();
    }
    g_seen.revert_status = RpcRevertToSelf();
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    {
        g_seen.after_revert_error = 0;
        CloseHandle(token);
        /* do not leave the token on a thread of the runtime */
        SetThreadToken(NULL, NULL);
    }
    else
    {
        g_seen.after_revert_error = GetLastError();
    }

    msg->BufferLength = sizeof(int);
    if (I_RpcGetBuffer(msg) == RPC_S_OK)
        *(int *)msg->Buffer = 1;
}

static void init_interface(void)
{
    static RPC_DISPATCH_FUNCTION functions[3] =
        { (RPC_DISPATCH_FUNCTION)dispatch, (RPC_DISPATCH_FUNCTION)dispatch, (RPC_DISPATCH_FUNCTION)dispatch };
    GUID id = { 0x5ec0af00, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 1 } };

    dispatch_table.DispatchTableCount = 3;
    dispatch_table.DispatchTable = functions;
    server_if.Length = sizeof(RPC_SERVER_INTERFACE);
    server_if.InterfaceId.SyntaxGUID = id;
    server_if.InterfaceId.SyntaxVersion.MajorVersion = 1;
    server_if.TransferSyntax = ndr_syntax;
    server_if.DispatchTable = &dispatch_table;
    client_if.Length = sizeof(RPC_CLIENT_INTERFACE);
    client_if.InterfaceId = server_if.InterfaceId;
    client_if.TransferSyntax = ndr_syntax;
}

/* op 0: the routine records what it sees and reverts; 1: it impersonates and returns; 2: it impersonates and raises */
static RPC_STATUS do_call_op(const char *protseq, const char *endpoint, unsigned op)
{
    RPC_CSTR string = NULL;
    RPC_BINDING_HANDLE binding = NULL;
    RPC_MESSAGE msg;
    RPC_STATUS status;

    status = RpcStringBindingComposeA(NULL, (RPC_CSTR)protseq, NULL, (RPC_CSTR)endpoint, NULL, &string);
    if (status != RPC_S_OK)
        return status;
    status = RpcBindingFromStringBindingA(string, &binding);
    RpcStringFreeA(&string);
    if (status != RPC_S_OK)
        return status;

    memset(&msg, 0, sizeof(msg));
    msg.Handle = binding;
    msg.RpcInterfaceInformation = &client_if;
    msg.ProcNum = op;
    msg.DataRepresentation = 0x10;
    msg.BufferLength = 4;
    status = I_RpcGetBuffer(&msg);
    if (status == RPC_S_OK)
    {
        memset(msg.Buffer, 0, 4);
        status = I_RpcSendReceive(&msg);
        /* a call that failed has taken the message: on Windows a free after it ends the process */
        if (status == RPC_S_OK)
            I_RpcFreeBuffer(&msg);
    }
    RpcBindingFree(&binding);
    return status;
}

static RPC_STATUS do_call(const char *protseq, const char *endpoint)
{
    return do_call_op(protseq, endpoint, 0);
}

/* the first privilege of the process token that is disabled */
static BOOL find_marker(void)
{
    BYTE buf[2048];
    TOKEN_PRIVILEGES *p = (TOKEN_PRIVILEGES *)buf;
    HANDLE token;
    DWORD size, i;
    BOOL found = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return FALSE;
    if (GetTokenInformation(token, TokenPrivileges, buf, sizeof(buf), &size))
    {
        for (i = 0; i < p->PrivilegeCount && !found; i++)
        {
            if (!(p->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED))
            {
                g_marker = p->Privileges[i].Luid;
                found = TRUE;
            }
        }
    }
    CloseHandle(token);
    return found;
}

/* an impersonation copy of the process token with the marker enabled */
static HANDLE marked_token(void)
{
    TOKEN_PRIVILEGES tp;
    HANDLE process = NULL, token = NULL;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process))
        return NULL;
    if (DuplicateTokenEx(process, TOKEN_IMPERSONATE | TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES, NULL,
                         SecurityImpersonation, TokenImpersonation, &token))
    {
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = g_marker;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        if (!AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL) || GetLastError() != ERROR_SUCCESS)
        {
            CloseHandle(token);
            token = NULL;
        }
    }
    CloseHandle(process);
    return token;
}

static void test_transport(const char *protseq, const char *endpoint, HANDLE marked)
{
    RPC_STATUS status;

    /* the caller acts with the process token */
    status = do_call(protseq, endpoint);
    ok(status == RPC_S_OK, "%s plain: call status %ld\n", protseq, status);
    if (status == RPC_S_OK)
    {
        ok(g_seen.imp_status == RPC_S_OK, "%s plain: RpcImpersonateClient %ld\n", protseq, g_seen.imp_status);
        ok(g_seen.token_error == 0, "%s plain: no thread token after RpcImpersonateClient (%lu)\n", protseq,
           g_seen.token_error);
        ok(g_seen.level == SecurityImpersonation, "%s plain: level %lu\n", protseq, g_seen.level);
        ok(g_seen.same_user == 1, "%s plain: the token is not of the caller's user\n", protseq);
        ok(g_seen.marker_enabled == 0, "%s plain: the marker is enabled\n", protseq);
        ok(g_seen.revert_status == RPC_S_OK, "%s plain: RpcRevertToSelf %ld\n", protseq, g_seen.revert_status);
        ok(g_seen.after_revert_error == ERROR_NO_TOKEN, "%s plain: after RpcRevertToSelf %lu\n", protseq,
           g_seen.after_revert_error);
    }

    /* the caller impersonates a token of its own: the server gets that one */
    if (!marked)
        return;
    if (!SetThreadToken(NULL, marked))
    {
        ok(0, "%s marked: SetThreadToken failed: %lu\n", protseq, GetLastError());
        return;
    }
    status = do_call(protseq, endpoint);
    RevertToSelf();
    ok(status == RPC_S_OK, "%s marked: call status %ld\n", protseq, status);
    if (status == RPC_S_OK)
    {
        ok(g_seen.imp_status == RPC_S_OK, "%s marked: RpcImpersonateClient %ld\n", protseq, g_seen.imp_status);
        ok(g_seen.token_error == 0, "%s marked: no thread token after RpcImpersonateClient (%lu)\n", protseq,
           g_seen.token_error);
        ok(g_seen.same_user == 1, "%s marked: the token is not of the caller's user\n", protseq);
        ok(g_seen.marker_enabled == 1, "%s marked: the server does not hold the caller's token\n", protseq);
        ok(g_seen.after_revert_error == ERROR_NO_TOKEN, "%s marked: after RpcRevertToSelf %lu\n", protseq,
           g_seen.after_revert_error);
    }
}

/* A routine that keeps the caller's token when it returns: the next call starts without a thread token */
static void test_left_token(const char *protseq, const char *endpoint)
{
    RPC_STATUS status;
    int i;

    for (i = 0; i < 4; i++)
    {
        status = do_call_op(protseq, endpoint, 1);
        ok(status == RPC_S_OK, "%s left %d: call status %ld\n", protseq, i, status);
        status = do_call(protseq, endpoint);
        ok(status == RPC_S_OK, "%s next %d: call status %ld\n", protseq, i, status);
        if (status == RPC_S_OK)
            ok(g_seen.entry_token == 0, "%s next %d: the call started with a thread token\n", protseq, i);
    }

    /* The same after a routine that raised while it impersonated (Windows: not measured) */
    status = do_call_op(protseq, endpoint, 2);
    trace("%s raised: call status %ld\n", protseq, status);
    status = do_call(protseq, endpoint);
    ok(status == RPC_S_OK, "%s after raise: call status %ld\n", protseq, status);
    if (status == RPC_S_OK)
        trace("%s after raise: entry token %lu\n", protseq, g_seen.entry_token);
}

START_TEST(ImpersonateClientPipe)
{
    char lrpc_endpoint[64], pipe_endpoint[64];
    HANDLE token, marked = NULL;
    RPC_STATUS status;

    /* outside a call: an error, and the thread gets no token */
    status = RpcImpersonateClient(NULL);
    ok(status != RPC_S_OK, "RpcImpersonateClient outside a call: %ld\n", status);
    ok(!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token) && GetLastError() == ERROR_NO_TOKEN,
       "a thread token after RpcImpersonateClient outside a call\n");
    if (status == RPC_S_OK)
        RevertToSelf();

    sprintf(lrpc_endpoint, "rpcrt4_impclient_%lu", GetCurrentProcessId());
    sprintf(pipe_endpoint, "\\pipe\\rpcrt4_impclient_%lu", GetCurrentProcessId());
    init_interface();
    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)lrpc_endpoint, NULL);
    ok(status == RPC_S_OK, "ncalrpc endpoint: %ld\n", status);
    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)pipe_endpoint, NULL);
    ok(status == RPC_S_OK, "ncacn_np endpoint: %ld\n", status);
    status = RpcServerRegisterIf2((RPC_IF_HANDLE)&server_if, NULL, NULL, RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,
                                  RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1, NULL);
    ok(status == RPC_S_OK, "RpcServerRegisterIf2: %ld\n", status);
    status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok(status == RPC_S_OK, "RpcServerListen: %ld\n", status);
    if (status != RPC_S_OK)
        return;

    if (find_marker())
    {
        marked = marked_token();
        ok(marked != NULL, "no marked token: %lu\n", GetLastError());
    }
    else
    {
        skip("the process token has no disabled privilege\n");
    }

    test_transport("ncalrpc", lrpc_endpoint, marked);
    test_transport("ncacn_np", pipe_endpoint, marked);
    test_left_token("ncalrpc", lrpc_endpoint);
    test_left_token("ncacn_np", pipe_endpoint);

    if (marked)
        CloseHandle(marked);
    RpcServerUnregisterIf((RPC_IF_HANDLE)&server_if, NULL, FALSE);
}
