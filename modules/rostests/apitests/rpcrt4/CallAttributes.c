/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     RpcServerInqCallAttributesA/W inside ncalrpc and ncacn_np calls
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The server is this process; the clients are this process and a child process. The values asserted are those measured
 * on Windows 10 19045 (rows R-47 to R-55, named at each check), the operation and interface of the call (documented),
 * and that the query leaves the thread's impersonation as it was (review row F1).
 */

#include <apitest.h>
#include <windows.h>
#include <rpc.h>
#include <stdio.h>
#include <lm.h>
#include <sddl.h>
#include <userenv.h>

#include "call_attributes_c.h"
#include "ca_shared.h"

static const GUID IID_call_attributes = {0x5ec0ac10, 0x4321, 0x1234, {0, 0, 0, 0, 0, 0, 0, 0x31}};

static void call(handle_t binding, int what, BOOL again)
{
    RpcTryExcept
    {
        if (again)
            ca_query_again(binding, what);
        else
            ca_query(binding, what);
    }
    RpcExcept(1)
    {
        ok(0, "call %d failed with 0x%lx\n", what, RpcExceptionCode());
    }
    RpcEndExcept
}

static handle_t bind_to(const char *string_binding)
{
    handle_t binding = NULL;
    RPC_STATUS status = RpcBindingFromStringBindingA((RPC_CSTR)string_binding, &binding);

    ok(status == RPC_S_OK, "binding %s: %ld\n", string_binding, status);
    return status == RPC_S_OK ? binding : NULL;
}

/* the child process: one call from another process (the server records its pid) */
static void child(const char *endpoint)
{
    char string_binding[64];
    handle_t binding;

    sprintf(string_binding, "ncalrpc:[%s]", endpoint);
    binding = bind_to(string_binding);
    if (!binding)
        return;
    call(binding, CA_CHILD_PID, FALSE);
    RpcBindingFree(&binding);
}

static void run_child(const char *endpoint, DWORD *pid)
{
    char cmd[MAX_PATH + 64], **argv;
    STARTUPINFOA si = {sizeof(si)};
    PROCESS_INFORMATION pi;

    winetest_get_mainargs(&argv);
    sprintf(cmd, "\"%s\" CallAttributes client %s", argv[0], endpoint);
    *pid = 0;
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcess failed: %lu\n", GetLastError());
        return;
    }
    *pid = pi.dwProcessId;
    winetest_wait_child_process(pi.hProcess);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
}

/* the server mode, run as another user by the cross-user cell: serve on ncalrpc ENDPOINT until ca_stop or 2 minutes */
static void server_mode(const char *endpoint)
{
    char np_endpoint[64];

    g_ca_stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    sprintf(np_endpoint, "\\pipe\\%s", endpoint);
    if (ca_server_start(endpoint, np_endpoint) != RPC_S_OK)
        return;
    WaitForSingleObject(g_ca_stop_event, 120000);
    /* the client's connection may still be open: do not wait for it */
    RpcMgmtStopServerListening(NULL);
    RpcServerUnregisterIf(NULL, NULL, FALSE);
}

/*
 * The cross-user cell (R-53: a standard-user server names an administrator client): a standard account made for the
 * cell runs this program as the server, this process (the test user) is the client. The account is deleted again,
 * and the profile, if one was made. Returns FALSE when the cell cannot be set up (then it is reported as not run).
 */
static BOOL cross_user_cell(const WCHAR *expected)
{
    WCHAR account[32], password[64], exe[MAX_PATH], cmd[MAX_PATH + 96], name[128];
    char endpoint[48], string_binding[80];
    USER_INFO_1 info;
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi;
    BYTE sid[SECURITY_MAX_SID_SIZE];
    WCHAR domain[64], *sid_string = NULL;
    DWORD sid_size = sizeof(sid), domain_len = ARRAYSIZE(domain), err;
    SID_NAME_USE use;
    handle_t binding;
    NET_API_STATUS net;
    int status = -1, i;
    DWORD start;
    BOOL called = FALSE, have_sid;

    _snwprintf(account, ARRAYSIZE(account), L"rpcca%lu", GetCurrentProcessId());
    _snwprintf(password, ARRAYSIZE(password), L"Ca#%08lx!%08lxZz", GetTickCount(), GetCurrentProcessId() * 2654435761u);
    memset(&info, 0, sizeof(info));
    info.usri1_name = account;
    info.usri1_password = password;
    info.usri1_priv = USER_PRIV_USER;
    info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    net = NetUserAdd(NULL, 1, (BYTE *)&info, NULL);
    if (net != NERR_Success)
    {
        trace("cross-user cell not run: NetUserAdd %lu\n", net);
        return FALSE;
    }
    have_sid = LookupAccountNameW(NULL, account, sid, &sid_size, domain, &domain_len, &use);

    GetModuleFileNameW(NULL, exe, ARRAYSIZE(exe));
    sprintf(endpoint, "rpcca-xu-%lu", GetCurrentProcessId());
    _snwprintf(cmd, ARRAYSIZE(cmd), L"\"%s\" CallAttributes server %S", exe, endpoint);
    if (!CreateProcessWithLogonW(account, L".", password, 0, exe, cmd, 0, NULL, NULL, &si, &pi))
    {
        err = GetLastError();
        trace("cross-user cell not run: CreateProcessWithLogonW %lu\n", err);
        NetUserDel(NULL, account);
        return FALSE;
    }

    sprintf(string_binding, "ncalrpc:[%s]", endpoint);
    binding = bind_to(string_binding);
    for (i = 0; binding && i < 60 && !called; i++)
    {
        RpcTryExcept
        {
            ca_query_name(binding, &status, name);
            called = TRUE;
        }
        RpcExcept(1)
        {
            Sleep(500);
        }
        RpcEndExcept
    }
    if (called)
    {
        trace("cross-user: server account %ls, status %d, client name %ls\n", account, status, name);
        /* R-53: the server of a less privileged user gets the client's name */
        ok(status == RPC_S_OK, "cross-user: status %d\n", status);
        ok(!_wcsicmp(name, expected), "cross-user: client name %ls, expected %ls\n", name, expected);
        RpcTryExcept
        {
            ca_stop(binding);
        }
        RpcExcept(1)
        {
        }
        RpcEndExcept
    }
    else
        ok(0, "cross-user: the server of %ls never answered\n", account);
    if (binding) RpcBindingFree(&binding);

    start = GetTickCount();
    if (WaitForSingleObject(pi.hProcess, 30000) != WAIT_OBJECT_0)
    {
        trace("cross-user: the server did not exit, terminated\n");
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 10000);
    }
    trace("cross-user: %d call attempts, server exit after %lu ms\n", i, GetTickCount() - start);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    /* leave no account behind (and no profile, if one was made) */
    net = NetUserDel(NULL, account);
    ok(net == NERR_Success, "NetUserDel %lu\n", net);
    if (have_sid && ConvertSidToStringSidW(sid, &sid_string))
    {
        DeleteProfileW(sid_string, NULL, NULL);
        LocalFree(sid_string);
    }
    return TRUE;
}

#define ok_status(what, expected) \
    ok(g_ca[what].status == (expected), #what ": status %ld, expected %ld\n", g_ca[what].status, (RPC_STATUS)(expected))

#define ok_ncalrpc_auth(what) \
    ok(g_ca[what].attr.AuthenticationLevel == RPC_C_AUTHN_LEVEL_PKT_PRIVACY && \
       g_ca[what].attr.AuthenticationService == RPC_C_AUTHN_WINNT && g_ca[what].attr.NullSession == FALSE, \
       #what ": level %lu service %lu NullSession %d\n", g_ca[what].attr.AuthenticationLevel, \
       g_ca[what].attr.AuthenticationService, g_ca[what].attr.NullSession)

START_TEST(CallAttributes)
{
    char lrpc_endpoint[32], np_endpoint[40], string_binding[64], **argv;
    char user_a[128], computer_a[MAX_COMPUTERNAME_LENGTH + 1], expected_a[300];
    WCHAR user[128], computer[MAX_COMPUTERNAME_LENGTH + 1], expected[300];
    DWORD length, child_pid = 0;
    handle_t binding = NULL, anonymous = NULL, np = NULL;
    RPC_SECURITY_QOS qos;
    RPC_CALL_ATTRIBUTES_V2_W outside;
    RPC_STATUS status;

    if (winetest_get_mainargs(&argv) >= 4 && !strcmp(argv[2], "client"))
    {
        child(argv[3]);
        return;
    }
    if (winetest_get_mainargs(&argv) >= 4 && !strcmp(argv[2], "server"))
    {
        server_mode(argv[3]);
        return;
    }

    /* outside a call there is nothing to ask about */
    memset(&outside, 0, sizeof(outside));
    outside.Version = 2;
    status = RpcServerInqCallAttributesW(NULL, &outside);
    ok(status != RPC_S_OK, "outside a call: %ld\n", status);

    sprintf(lrpc_endpoint, "rpcca-%lu", GetCurrentProcessId());
    sprintf(np_endpoint, "\\pipe\\rpcca-%lu", GetCurrentProcessId());
    status = ca_server_start(lrpc_endpoint, np_endpoint);
    ok(status == RPC_S_OK, "server start: %ld\n", status);
    if (status != RPC_S_OK)
        return;

    /* an ncalrpc client without authentication */
    sprintf(string_binding, "ncalrpc:[%s]", lrpc_endpoint);
    binding = bind_to(string_binding);
    if (!binding)
        goto out;
    call(binding, CA_V1, FALSE);
    call(binding, CA_V1_IGNORED, FALSE);
    call(binding, CA_V1_ADDRESS, FALSE);
    call(binding, CA_V2_PID, TRUE);
    call(binding, CA_V2_NOAUTH, FALSE);
    call(binding, CA_W_NONAME, FALSE);
    call(binding, CA_W_NAME, FALSE);
    call(binding, CA_A_NONAME, FALSE);
    call(binding, CA_A_NAME, FALSE);
    call(binding, CA_V2_ADDRESS, FALSE);
    call(binding, CA_VERSION_0, FALSE);
    call(binding, CA_VERSION_4, FALSE);
    call(binding, CA_BINDING, FALSE);
    call(binding, CA_IMPERSONATING, FALSE);
    call(binding, CA_NOT_IMPERSONATING, FALSE);
    call(binding, CA_SAVED_RESTRICTED, FALSE);
    call(binding, CA_ANON_THREAD, FALSE);
    call(binding, CA_ANON_LEVEL_THREAD, FALSE);
    run_child(lrpc_endpoint, &child_pid);

    /* an ncalrpc client that asks for the anonymous impersonation level */
    anonymous = bind_to(string_binding);
    if (anonymous)
    {
        memset(&qos, 0, sizeof(qos));
        qos.Version = RPC_C_SECURITY_QOS_VERSION;
        qos.Capabilities = RPC_C_QOS_CAPABILITIES_DEFAULT;
        qos.IdentityTracking = RPC_C_QOS_IDENTITY_STATIC;
        qos.ImpersonationType = RPC_C_IMP_LEVEL_ANONYMOUS;
        status = RpcBindingSetAuthInfoExA(anonymous, NULL, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_WINNT, NULL, 0, &qos);
        ok(status == RPC_S_OK, "anonymous binding: %ld\n", status);
        call(anonymous, CA_V1_ANON, FALSE);
        call(anonymous, CA_W_NAME_ANON, FALSE);
    }

    /* an ncacn_np client without authentication */
    /* a backslash in a string binding is escaped */
    sprintf(string_binding, "ncacn_np:[\\\\pipe\\\\rpcca-%lu]", GetCurrentProcessId());
    np = bind_to(string_binding);
    if (np)
    {
        call(np, CA_NP_NOAUTH, FALSE);
        call(np, CA_NP_NOAUTH_ALLOWED, FALSE);
        call(np, CA_NP_PID, FALSE);
    }

    /* R-48, R-50: Version 1 on ncalrpc: PKT_PRIVACY, WINNT, not a null session; nothing after the structure written */
    ok_status(CA_V1, RPC_S_OK);
    ok_ncalrpc_auth(CA_V1);
    ok(g_ca[CA_V1].guard_intact, "CA_V1: a byte after the V1 structure was written\n");

    /* R-49, R-50: the pid, locality and no-auth-required flags with Version 1: accepted, only V1 fields written */
    ok_status(CA_V1_IGNORED, RPC_S_OK);
    ok(g_ca[CA_V1_IGNORED].guard_intact, "CA_V1_IGNORED: a byte after the V1 structure was written\n");

    /* R-50: the local address with Version 1 on ncalrpc: RPC_S_CANNOT_SUPPORT, nothing written */
    ok_status(CA_V1_ADDRESS, RPC_S_CANNOT_SUPPORT);
    ok(g_ca[CA_V1_ADDRESS].untouched, "CA_V1_ADDRESS: the structure was written\n");

    /* R-54: Version 2 on ncalrpc: local, the client's pid; R-55: the operation of the call; documented: its interface */
    ok_status(CA_V2_PID, RPC_S_OK);
    ok_ncalrpc_auth(CA_V2_PID);
    ok(g_ca[CA_V2_PID].attr.ClientPID == ULongToHandle(GetCurrentProcessId()), "ClientPID %p, expected %lu\n",
       g_ca[CA_V2_PID].attr.ClientPID, GetCurrentProcessId());
    ok(g_ca[CA_V2_PID].attr.IsClientLocal == rcclLocal, "IsClientLocal %d\n", g_ca[CA_V2_PID].attr.IsClientLocal);
    ok(g_ca[CA_V2_PID].attr.ProtocolSequence == RPC_PROTSEQ_LRPC, "ProtocolSequence %lu\n",
       g_ca[CA_V2_PID].attr.ProtocolSequence);
    ok(g_ca[CA_V2_PID].attr.OpNum == 1, "OpNum %u, expected 1\n", g_ca[CA_V2_PID].attr.OpNum);
    ok(IsEqualGUID(&g_ca[CA_V2_PID].attr.InterfaceUuid, &IID_call_attributes), "InterfaceUuid is not the interface's\n");
    ok(g_ca[CA_V2_PID].guard_intact, "CA_V2_PID: a byte after the V2 structure was written\n");

    /* R-54: a client in another process: its pid */
    ok_status(CA_CHILD_PID, RPC_S_OK);
    ok(child_pid && g_ca[CA_CHILD_PID].attr.ClientPID == ULongToHandle(child_pid), "child ClientPID %p, expected %lu\n",
       g_ca[CA_CHILD_PID].attr.ClientPID, child_pid);
    ok(g_ca[CA_CHILD_PID].attr.IsClientLocal == rcclLocal, "child IsClientLocal %d\n",
       g_ca[CA_CHILD_PID].attr.IsClientLocal);

    /* R-48: an unauthenticated ncalrpc client, with no-auth-required: the same answer */
    ok_status(CA_V2_NOAUTH, RPC_S_OK);
    ok_ncalrpc_auth(CA_V2_NOAUTH);
    ok(g_ca[CA_V2_NOAUTH].attr.IsClientLocal == rcclLocal, "IsClientLocal %d\n", g_ca[CA_V2_NOAUTH].attr.IsClientLocal);

    /* R-53: the client name is COMPUTER\user; R-47: without a buffer ERROR_MORE_DATA, the length needed (bytes with the
     * terminator, W twice A) and the other fields filled */
    length = ARRAYSIZE(user);
    ok(GetUserNameW(user, &length), "GetUserNameW failed: %lu\n", GetLastError());
    length = ARRAYSIZE(computer);
    ok(GetComputerNameW(computer, &length), "GetComputerNameW failed: %lu\n", GetLastError());
    _snwprintf(expected, ARRAYSIZE(expected), L"%s\\%s", computer, user);
    length = ARRAYSIZE(user_a);
    ok(GetUserNameA(user_a, &length), "GetUserNameA failed: %lu\n", GetLastError());
    length = ARRAYSIZE(computer_a);
    ok(GetComputerNameA(computer_a, &length), "GetComputerNameA failed: %lu\n", GetLastError());
    sprintf(expected_a, "%s\\%s", computer_a, user_a);

    ok_status(CA_W_NONAME, ERROR_MORE_DATA);
    ok(g_ca[CA_W_NONAME].attr.ClientPrincipalNameBufferLength == (wcslen(expected) + 1) * sizeof(WCHAR),
       "W length needed %lu, expected %Iu\n", g_ca[CA_W_NONAME].attr.ClientPrincipalNameBufferLength,
       (wcslen(expected) + 1) * sizeof(WCHAR));
    ok_ncalrpc_auth(CA_W_NONAME);
    ok_status(CA_W_NAME, RPC_S_OK);
    ok(!_wcsicmp(g_ca[CA_W_NAME].wname, expected), "W client name %ls, expected %ls\n", g_ca[CA_W_NAME].wname, expected);
    ok(g_ca[CA_W_NAME].attr.ClientPrincipalNameBufferLength == (wcslen(expected) + 1) * sizeof(WCHAR),
       "W length %lu\n", g_ca[CA_W_NAME].attr.ClientPrincipalNameBufferLength);

    ok_status(CA_A_NONAME, ERROR_MORE_DATA);
    ok(g_ca[CA_A_NONAME].attr.ClientPrincipalNameBufferLength == strlen(expected_a) + 1,
       "A length needed %lu, expected %Iu\n", g_ca[CA_A_NONAME].attr.ClientPrincipalNameBufferLength,
       strlen(expected_a) + 1);
    ok_status(CA_A_NAME, RPC_S_OK);
    ok(!_stricmp(g_ca[CA_A_NAME].aname, expected_a), "A client name %s, expected %s\n", g_ca[CA_A_NAME].aname,
       expected_a);
    ok(g_ca[CA_A_NAME].attr.ClientPrincipalNameBufferLength == strlen(expected_a) + 1, "A length %lu\n",
       g_ca[CA_A_NAME].attr.ClientPrincipalNameBufferLength);

    /* R-51: the local address on ncalrpc: RPC_S_CANNOT_SUPPORT, the caller's address structure not written, the
     * other fields filled */
    ok_status(CA_V2_ADDRESS, RPC_S_CANNOT_SUPPORT);
    ok(g_ca[CA_V2_ADDRESS].address_untouched, "the local address structure was written\n");
    ok_ncalrpc_auth(CA_V2_ADDRESS);
    ok(g_ca[CA_V2_ADDRESS].attr.ProtocolSequence == RPC_PROTSEQ_LRPC, "ProtocolSequence %lu\n",
       g_ca[CA_V2_ADDRESS].attr.ProtocolSequence);

    /* R-50: Version 0 and 4: ERROR_INVALID_PARAMETER, nothing written */
    ok_status(CA_VERSION_0, ERROR_INVALID_PARAMETER);
    ok(g_ca[CA_VERSION_0].untouched, "Version 0: the structure was written\n");
    ok_status(CA_VERSION_4, ERROR_INVALID_PARAMETER);
    ok(g_ca[CA_VERSION_4].untouched, "Version 4: the structure was written\n");

    /* R-55: the call's own binding handle */
    ok_status(CA_BINDING, RPC_S_OK);

    /* review F1: a routine that impersonates its client still does so after asking for the client name */
    ok(g_ca[CA_IMPERSONATING].impersonate_status == RPC_S_OK, "RpcImpersonateClient: %ld\n",
       g_ca[CA_IMPERSONATING].impersonate_status);
    ok(g_ca[CA_IMPERSONATING].token_before, "no thread token while impersonating\n");
    ok_status(CA_IMPERSONATING, RPC_S_OK);
    ok(g_ca[CA_IMPERSONATING].token_after, "the thread token is gone after the query: %lu\n",
       g_ca[CA_IMPERSONATING].error_after);
    ok(g_ca[CA_IMPERSONATING].type_after == TokenImpersonation, "token type %d after the query\n",
       g_ca[CA_IMPERSONATING].type_after);
    ok(g_ca[CA_IMPERSONATING].same_user, "the thread token's user changed in the query\n");
    /* ... and one that does not impersonate does not after it either */
    ok_status(CA_NOT_IMPERSONATING, RPC_S_OK);
    ok(!g_ca[CA_NOT_IMPERSONATING].token_after && g_ca[CA_NOT_IMPERSONATING].error_after == ERROR_NO_TOKEN,
       "a thread token after the query (%d, %lu)\n", g_ca[CA_NOT_IMPERSONATING].token_after,
       g_ca[CA_NOT_IMPERSONATING].error_after);

    /* review G3: a saved thread token that is not the pipe client's (a restricted copy of the process token) is the
     * thread token again after the query */
    ok(g_ca[CA_SAVED_RESTRICTED].impersonate_status == RPC_S_OK, "restricted impersonation: %ld\n",
       g_ca[CA_SAVED_RESTRICTED].impersonate_status);
    ok_status(CA_SAVED_RESTRICTED, RPC_S_OK);
    ok(!_wcsicmp(g_ca[CA_SAVED_RESTRICTED].wname, expected), "restricted: client name %ls\n",
       g_ca[CA_SAVED_RESTRICTED].wname);
    ok(g_ca[CA_SAVED_RESTRICTED].token_after && g_ca[CA_SAVED_RESTRICTED].restricted_after,
       "the restricted thread token is not back after the query (%d, %d, %lu)\n", g_ca[CA_SAVED_RESTRICTED].token_after,
       g_ca[CA_SAVED_RESTRICTED].restricted_after, g_ca[CA_SAVED_RESTRICTED].error_after);
    /* review G3: a routine that impersonates the anonymous token is still ANONYMOUS LOGON after the query (that token
     * can be opened here, so it is saved and put back; the status is reported, not asserted) */
    ok(g_ca[CA_ANON_THREAD].impersonate_status == RPC_S_OK, "ImpersonateAnonymousToken: %ld\n",
       g_ca[CA_ANON_THREAD].impersonate_status);
    trace("anonymous thread: status %ld, name %ls\n", g_ca[CA_ANON_THREAD].status, g_ca[CA_ANON_THREAD].wname);
    ok(g_ca[CA_ANON_THREAD].anonymous_after, "anonymous thread after the query: token %d, error %lu\n",
       g_ca[CA_ANON_THREAD].token_after, g_ca[CA_ANON_THREAD].error_after);
    /* a thread token at the anonymous level is left as it was by the query (the query does not use the
     * calling thread's token; whether it succeeds then is not measured on Windows: traced) */
    ok(g_ca[CA_ANON_LEVEL_THREAD].impersonate_status == RPC_S_OK, "anonymous-level token: %ld\n",
       g_ca[CA_ANON_LEVEL_THREAD].impersonate_status);
    trace("anonymous-level thread: status %ld, name %ls\n", g_ca[CA_ANON_LEVEL_THREAD].status,
          g_ca[CA_ANON_LEVEL_THREAD].status == RPC_S_OK ? g_ca[CA_ANON_LEVEL_THREAD].wname : L"-");
    ok(!g_ca[CA_ANON_LEVEL_THREAD].token_after && g_ca[CA_ANON_LEVEL_THREAD].error_after == ERROR_CANT_OPEN_ANONYMOUS,
       "anonymous-level thread after the query: %d %lu\n", g_ca[CA_ANON_LEVEL_THREAD].token_after,
       g_ca[CA_ANON_LEVEL_THREAD].error_after);

    /* R-48: a client at the anonymous impersonation level: still PKT_PRIVACY, WINNT, not a null session;
     * R-53: named NT AUTHORITY\ANONYMOUS LOGON */
    if (anonymous)
    {
        ok_status(CA_V1_ANON, RPC_S_OK);
        ok_ncalrpc_auth(CA_V1_ANON);
        ok_status(CA_W_NAME_ANON, RPC_S_OK);
        ok(!_wcsicmp(g_ca[CA_W_NAME_ANON].wname, L"NT AUTHORITY\\ANONYMOUS LOGON"), "anonymous client name %ls\n",
           g_ca[CA_W_NAME_ANON].wname);
    }

    /* R-54: an unauthenticated ncacn_np call: RPC_S_BINDING_HAS_NO_AUTH; with no-auth-required level NONE, service
     * NONE, not a null session; the pid flag: RPC_S_CANNOT_SUPPORT and nothing written */
    if (np)
    {
        ok_status(CA_NP_NOAUTH, RPC_S_BINDING_HAS_NO_AUTH);
        ok_status(CA_NP_NOAUTH_ALLOWED, RPC_S_OK);
        ok(g_ca[CA_NP_NOAUTH_ALLOWED].attr.AuthenticationLevel == RPC_C_AUTHN_LEVEL_NONE &&
           g_ca[CA_NP_NOAUTH_ALLOWED].attr.AuthenticationService == RPC_C_AUTHN_NONE &&
           g_ca[CA_NP_NOAUTH_ALLOWED].attr.NullSession == FALSE, "np: level %lu service %lu NullSession %d\n",
           g_ca[CA_NP_NOAUTH_ALLOWED].attr.AuthenticationLevel, g_ca[CA_NP_NOAUTH_ALLOWED].attr.AuthenticationService,
           g_ca[CA_NP_NOAUTH_ALLOWED].attr.NullSession);
        /* measured on Windows for an authenticated np call only (1, local); reported here, not asserted */
        trace("np unauthenticated IsClientLocal %d\n", g_ca[CA_NP_NOAUTH_ALLOWED].attr.IsClientLocal);
        ok_status(CA_NP_PID, RPC_S_CANNOT_SUPPORT);
        ok(g_ca[CA_NP_PID].untouched, "CA_NP_PID: the structure was written\n");
    }

    if (!cross_user_cell(expected))
        skip("the cross-user cell was not run\n");

    if (np) RpcBindingFree(&np);
    if (anonymous) RpcBindingFree(&anonymous);
    RpcBindingFree(&binding);
out:
    ca_server_stop();
}
