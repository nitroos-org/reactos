/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The impersonation level a client allows is the level of the token its server gets.
 *              Measured on Windows 10.0.19045 (x64 and x86, admin and standard user), a binding with NTLM at the
 *              connect level and the QOS impersonation type:
 *              - ncacn_np: anonymous and identify give the server a token at SecurityIdentification, impersonate one
 *                at SecurityImpersonation of the caller's user;
 *              - ncalrpc: anonymous gives a token that cannot be opened (ERROR_CANT_OPEN_ANONYMOUS), identify one at
 *                SecurityIdentification, impersonate one at SecurityImpersonation of the caller's user;
 *              - ncacn_ip_tcp to 127.0.0.1: as ncacn_np;
 *              - delegate with the caller's own credentials: SecurityImpersonation over ncacn_np and ncacn_ip_tcp,
 *                SecurityDelegation over ncalrpc;
 *              - explicit credentials of another local account (admin only), ncacn_np and ncacn_ip_tcp, connect and
 *                privacy level: as with the caller's own, the token of that account;
 *              - the same over ncalrpc: anonymous gives ERROR_CANT_OPEN_ANONYMOUS, identify and impersonate that
 *                account at their level, in a token of a network logon (medium integrity, NETWORK and a logon SID, no
 *                INTERACTIVE); a wrong password fails RpcBindingSetAuthInfoEx with ERROR_ACCESS_DENIED (connect
 *                level), and the binding keeps its earlier QOS and credentials (the client's contract, not
 *                measured); the caller's thread token is the same after such a call (the client's contract, not
 *                measured); a caller that holds the loader lock gets an answer, not a wait for ever (the
 *                client's contract, not measured);
 *              - delegate with those explicit credentials, connect and privacy level: the call fails before the
 *                server routine, RPC_S_SEC_PKG_ERROR over ncacn_np and ncacn_ip_tcp, ERROR_ACCESS_DENIED over ncalrpc;
 *              - the default level, own and explicit credentials: over ncacn_np the binding reports the connect level
 *                and the server gets the credentials of the binding, over ncalrpc as at any level;
 *              - explicit credentials over ncalrpc that name no user but give a domain (and a password or not):
 *                RpcBindingSetAuthInfoEx fails with 14;
 *              - the level none with NTLM over ncalrpc: the binding has no authentication information and the server
 *                gets an anonymous client (ERROR_CANT_OPEN_ANONYMOUS, NT AUTHORITY\ANONYMOUS LOGON); with no service,
 *                and over ncacn_np, the caller;
 *              RpcImpersonateClient and RpcRevertToSelf outside a call fail with RPC_S_NO_CALL_ACTIVE.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <stdio.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>
#include <lmaccess.h>
#include <lmerr.h>

static const RPC_SYNTAX_IDENTIFIER ndr_syntax =
{
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
};

static RPC_SERVER_INTERFACE server_if;
static RPC_CLIENT_INTERFACE client_if;
static RPC_DISPATCH_TABLE dispatch_table;

#define NOT_SEEN 0xFFFFFFFFu

/* what the server routine saw in the last call */
static RPC_STATUS g_imp_status;
static DWORD g_token_error;     /* 0: OpenThreadToken worked after RpcImpersonateClient, else its error */
static DWORD g_level;           /* the impersonation level of that token */
static DWORD g_same_user;       /* its user is the expected user (g_want_user) */
static BYTE g_want_user[SECURITY_MAX_SID_SIZE];
static DWORD g_integrity;       /* its integrity level RID */
static DWORD g_groups;          /* GROUP_* of its groups */
static DWORD g_group_count;
static char g_source[TOKEN_SOURCE_LENGTH + 1];
static RPC_STATUS g_inq_status;  /* RpcBindingInqAuthClient of the call */
static ULONG g_inq_level;        /* the authentication level it gave */
static BOOL g_query_name;        /* if set, the server routine asks RpcServerInqCallAttributesW for the client name */
static RPC_STATUS g_name_status;
static WCHAR g_client_name[256];

#define GROUP_NETWORK       0x01
#define GROUP_INTERACTIVE   0x02
#define GROUP_LOGON_SID     0x04
#define GROUP_THIS_ORG      0x08
#define GROUP_LOCAL_ACCOUNT 0x10
#define GROUP_NTLM_AUTH     0x20

static void read_groups(HANDLE token)
{
    union
    {
        TOKEN_GROUPS groups;
        TOKEN_MANDATORY_LABEL label;
        BYTE b[4096];
    } info;
    DWORD size, i;

    g_integrity = NOT_SEEN;
    g_groups = 0;
    g_group_count = NOT_SEEN;
    g_source[0] = 0;
    if (GetTokenInformation(token, TokenIntegrityLevel, &info, sizeof(info), &size))
        g_integrity = *GetSidSubAuthority(info.label.Label.Sid, *GetSidSubAuthorityCount(info.label.Label.Sid) - 1);
    if (!GetTokenInformation(token, TokenGroups, &info, sizeof(info), &size))
        return;
    g_group_count = info.groups.GroupCount;
    for (i = 0; i < info.groups.GroupCount; i++)
    {
        PSID sid = info.groups.Groups[i].Sid;
        SID_IDENTIFIER_AUTHORITY *auth = GetSidIdentifierAuthority(sid);
        DWORD count = *GetSidSubAuthorityCount(sid);
        DWORD first = count ? *GetSidSubAuthority(sid, 0) : 0;

        if (auth->Value[5] != 5)    /* SECURITY_NT_AUTHORITY */
            continue;
        if (info.groups.Groups[i].Attributes & SE_GROUP_LOGON_ID)
            g_groups |= GROUP_LOGON_SID;
        else if (count == 1 && first == SECURITY_NETWORK_RID)
            g_groups |= GROUP_NETWORK;
        else if (count == 1 && first == SECURITY_INTERACTIVE_RID)
            g_groups |= GROUP_INTERACTIVE;
        else if (count == 1 && first == SECURITY_THIS_ORGANIZATION_RID)
            g_groups |= GROUP_THIS_ORG;
        else if (count == 1 && first == 113)    /* S-1-5-113, local account */
            g_groups |= GROUP_LOCAL_ACCOUNT;
        else if (count == 2 && first == 64 && *GetSidSubAuthority(sid, 1) == 10)   /* S-1-5-64-10, NTLM authentication */
            g_groups |= GROUP_NTLM_AUTH;
    }
}

static DWORD same_user(HANDLE token)
{
    BYTE b[256];
    DWORD size;

    if (!GetTokenInformation(token, TokenUser, b, sizeof(b), &size))
        return NOT_SEEN;
    return EqualSid((PSID)g_want_user, ((TOKEN_USER *)b)->User.Sid) ? 1 : 0;
}

static BOOL process_user(void)
{
    BYTE a[256];
    HANDLE process;
    DWORD size;
    BOOL ret = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &process))
        return FALSE;
    if (GetTokenInformation(process, TokenUser, a, sizeof(a), &size))
        ret = CopySid(sizeof(g_want_user), (PSID)g_want_user, ((TOKEN_USER *)a)->User.Sid);
    CloseHandle(process);
    return ret;
}

static void WINAPI dispatch(PRPC_MESSAGE msg)
{
    HANDLE token;
    SECURITY_IMPERSONATION_LEVEL level;
    DWORD size;

    g_token_error = NOT_SEEN;
    g_level = NOT_SEEN;
    g_same_user = NOT_SEEN;
    g_integrity = NOT_SEEN;
    g_groups = 0;
    g_group_count = NOT_SEEN;
    g_source[0] = 0;
    g_inq_level = NOT_SEEN;
    g_inq_status = RpcBindingInqAuthClientA(msg->Handle, NULL, NULL, &g_inq_level, NULL, NULL);
    g_name_status = NOT_SEEN;
    g_client_name[0] = 0;
    if (g_query_name)
    {
        RPC_CALL_ATTRIBUTES_V2_W attr;

        memset(&attr, 0, sizeof(attr));
        attr.Version = 2;
        attr.Flags = RPC_QUERY_CLIENT_PRINCIPAL_NAME;
        attr.ClientPrincipalName = (unsigned short *)g_client_name;
        attr.ClientPrincipalNameBufferLength = sizeof(g_client_name);
        g_name_status = RpcServerInqCallAttributesW(msg->Handle, &attr);
    }
    g_imp_status = RpcImpersonateClient(msg->Handle);
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    {
        g_token_error = 0;
        if (GetTokenInformation(token, TokenImpersonationLevel, &level, sizeof(level), &size))
            g_level = level;
        g_same_user = same_user(token);
        read_groups(token);
        CloseHandle(token);
        if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY_SOURCE, TRUE, &token))
        {
            TOKEN_SOURCE source;

            if (GetTokenInformation(token, TokenSource, &source, sizeof(source), &size))
            {
                memcpy(g_source, source.SourceName, TOKEN_SOURCE_LENGTH);
                g_source[TOKEN_SOURCE_LENGTH] = 0;
            }
            CloseHandle(token);
        }
    }
    else
    {
        g_token_error = GetLastError();
    }
    RpcRevertToSelf();
    SetThreadToken(NULL, NULL);

    msg->BufferLength = sizeof(int);
    if (I_RpcGetBuffer(msg) == RPC_S_OK)
        *(int *)msg->Buffer = 1;
}

static void init_interface(void)
{
    static RPC_DISPATCH_FUNCTION function = (RPC_DISPATCH_FUNCTION)dispatch;
    GUID id = { 0x5ec0af20, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 1 } };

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
}

/* the credentials (NULL: the caller's own), the authentication level and the service of the next calls */
static SEC_WINNT_AUTH_IDENTITY_A *g_identity;
static ULONG g_authn_level = RPC_C_AUTHN_LEVEL_CONNECT;
static ULONG g_authn_svc = RPC_C_AUTHN_WINNT;

/* if set, call_with makes the call itself (after RpcBindingSetAuthInfoEx) impersonating the anonymous token, and
 * g_anonymous_after tells whether the thread still impersonated ANONYMOUS LOGON afterwards */
static BOOL g_call_anonymous;
static BOOL g_anonymous_after;

/* if set, call_with makes the call itself (after RpcBindingSetAuthInfoEx) impersonating the caller at the
 * identification level, and g_identify_result tells whether that token was the thread's token after the call
 * unchanged (1), changed (0), or could not be checked (-1) */
static BOOL g_call_identify;
static int g_identify_result;

/* if set, call_with makes the call itself (after RpcBindingSetAuthInfoEx) holding the loader lock */
static BOOL g_call_loader_lock;
static NTSTATUS (NTAPI *pLdrLockLoaderLock)(ULONG flags, ULONG *disposition, ULONG_PTR *cookie);
static NTSTATUS (NTAPI *pLdrUnlockLoaderLock)(ULONG flags, ULONG_PTR cookie);

static BOOL thread_token_stats(TOKEN_STATISTICS *stats, DWORD *error);

/* RpcBindingInqAuthInfo for the binding of the last call_with after its set, and the level it gave (NOT_SEEN: it
 * failed) */
static RPC_STATUS g_client_status;
static ULONG g_client_level;

/* a call through a new binding with g_authn_svc (NTLM unless a row sets another) and the given QOS impersonation
 * type */
static RPC_STATUS call_with(const char *protseq, const char *endpoint, ULONG imp_type)
{
    RPC_CSTR string = NULL;
    RPC_BINDING_HANDLE binding = NULL;
    RPC_SECURITY_QOS qos;
    RPC_MESSAGE msg;
    RPC_STATUS status;
    HANDLE token = NULL;
    TOKEN_STATISTICS identify_before;
    DWORD identify_error;
    ULONG_PTR cookie = 0;
    const char *address = strcmp(protseq, "ncacn_ip_tcp") ? NULL : "127.0.0.1";

    status = RpcStringBindingComposeA(NULL, (RPC_CSTR)protseq, (RPC_CSTR)address, (RPC_CSTR)endpoint, NULL, &string);
    if (status != RPC_S_OK)
        return status;
    status = RpcBindingFromStringBindingA(string, &binding);
    RpcStringFreeA(&string);
    if (status != RPC_S_OK)
        return status;

    memset(&qos, 0, sizeof(qos));
    qos.Version = RPC_C_SECURITY_QOS_VERSION;
    qos.Capabilities = RPC_C_QOS_CAPABILITIES_DEFAULT;
    qos.IdentityTracking = RPC_C_QOS_IDENTITY_STATIC;
    qos.ImpersonationType = imp_type;
    status = RpcBindingSetAuthInfoExA(binding, NULL, g_authn_level, g_authn_svc, g_identity, 0, &qos);
    ok(status == RPC_S_OK, "%s %lu: RpcBindingSetAuthInfoEx %ld\n", protseq, imp_type, status);
    g_client_level = NOT_SEEN;
    g_client_status = RpcBindingInqAuthInfoA(binding, NULL, &g_client_level, NULL, NULL, NULL);
    if (g_client_status != RPC_S_OK)
        g_client_level = NOT_SEEN;
    if (g_call_anonymous && !ImpersonateAnonymousToken(GetCurrentThread()))
    {
        status = GetLastError();
        skip("ImpersonateAnonymousToken failed (%ld)\n", status);
        RpcBindingFree(&binding);
        return status;
    }
    if (g_call_identify)
    {
        if (!ImpersonateSelf(SecurityIdentification) || !thread_token_stats(&identify_before, &identify_error))
        {
            status = GetLastError();
            skip("no identification-level thread token (%ld)\n", status);
            RevertToSelf();
            RpcBindingFree(&binding);
            return status;
        }
    }
    if (g_call_loader_lock && pLdrLockLoaderLock(0, NULL, &cookie) != 0)
    {
        skip("LdrLockLoaderLock failed\n");
        RpcBindingFree(&binding);
        return RPC_S_INTERNAL_ERROR;
    }

    memset(&msg, 0, sizeof(msg));
    msg.Handle = binding;
    msg.RpcInterfaceInformation = &client_if;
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
    if (g_call_loader_lock)
        pLdrUnlockLoaderLock(0, cookie);
    if (g_call_anonymous)
    {
        /* the thread still impersonates ANONYMOUS LOGON */
        g_anonymous_after = FALSE;
        if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
        {
            union
            {
                TOKEN_USER user;
                BYTE b[256];
            } info;
            DWORD size;

            if (GetTokenInformation(token, TokenUser, &info, sizeof(info), &size))
                g_anonymous_after = IsWellKnownSid(info.user.User.Sid, WinAnonymousSid);
            CloseHandle(token);
        }
        RevertToSelf();
    }
    if (g_call_identify)
    {
        TOKEN_STATISTICS after;

        g_identify_result = -1;
        if (thread_token_stats(&after, &identify_error))
            g_identify_result = !memcmp(&identify_before.AuthenticationId, &after.AuthenticationId, sizeof(LUID)) &&
                                !memcmp(&identify_before.ModifiedId, &after.ModifiedId, sizeof(LUID)) &&
                                after.ImpersonationLevel == SecurityIdentification;
        RevertToSelf();
    }
    RpcBindingFree(&binding);
    return status;
}

static void test_level(const char *protseq, const char *endpoint, ULONG imp_type, const char *name,
                       DWORD want_error, DWORD want_level, BOOL want_user)
{
    RPC_STATUS status;

    g_imp_status = -1;
    status = call_with(protseq, endpoint, imp_type);
    ok(status == RPC_S_OK, "%s %s: call status %ld\n", protseq, name, status);
    if (status != RPC_S_OK)
        return;
    ok(g_imp_status == RPC_S_OK, "%s %s: RpcImpersonateClient %ld\n", protseq, name, g_imp_status);
    ok(g_token_error == want_error, "%s %s: OpenThreadToken error %lu\n", protseq, name, g_token_error);
    if (want_error == 0)
        ok(g_level == want_level, "%s %s: level %lu, expected %lu\n", protseq, name, g_level, want_level);
    if (want_user)
        ok(g_same_user == 1, "%s %s: the token is not of the caller's user\n", protseq, name);
}

/* a call that fails with WANT before it reaches the server routine */
static void test_refused(const char *protseq, const char *endpoint, ULONG imp_type, const char *name,
                         RPC_STATUS want)
{
    RPC_STATUS status;

    g_imp_status = -1;
    status = call_with(protseq, endpoint, imp_type);
    ok(status == want, "%s %s level %lu: call status %ld, expected %ld\n", protseq, name, g_authn_level, status, want);
    ok(g_imp_status == -1, "%s %s level %lu: the server routine was reached\n", protseq, name, g_authn_level);
}

#define OTHER_PASSWORD "Rpc#Level1pw"

/* the NTLM rows over ncacn_np and ncacn_ip_tcp, with the credentials and the level set now */
static void test_network_levels(const char *pipe_endpoint, const char *tcp_endpoint, BOOL have_tcp)
{
    test_level("ncacn_np", pipe_endpoint, RPC_C_IMP_LEVEL_ANONYMOUS, "anonymous", 0, SecurityIdentification, TRUE);
    test_level("ncacn_np", pipe_endpoint, RPC_C_IMP_LEVEL_IDENTIFY, "identify", 0, SecurityIdentification, TRUE);
    test_level("ncacn_np", pipe_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE, "impersonate", 0, SecurityImpersonation, TRUE);
    if (!have_tcp)
        return;
    test_level("ncacn_ip_tcp", tcp_endpoint, RPC_C_IMP_LEVEL_ANONYMOUS, "anonymous", 0, SecurityIdentification, TRUE);
    test_level("ncacn_ip_tcp", tcp_endpoint, RPC_C_IMP_LEVEL_IDENTIFY, "identify", 0, SecurityIdentification, TRUE);
    test_level("ncacn_ip_tcp", tcp_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE, "impersonate", 0, SecurityImpersonation,
               TRUE);
}

/* delegation with explicit credentials, with the level set now */
static void test_delegate_refused(const char *lrpc_endpoint, const char *pipe_endpoint, const char *tcp_endpoint,
                                  BOOL have_tcp)
{
    test_refused("ncacn_np", pipe_endpoint, RPC_C_IMP_LEVEL_DELEGATE, "delegate", RPC_S_SEC_PKG_ERROR);
    if (have_tcp)
        test_refused("ncacn_ip_tcp", tcp_endpoint, RPC_C_IMP_LEVEL_DELEGATE, "delegate", RPC_S_SEC_PKG_ERROR);
    test_refused("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_DELEGATE, "delegate", ERROR_ACCESS_DENIED);
}

/* the token of the last call is one of a network logon of the account (measured: medium integrity, NETWORK and a logon
 * SID, no INTERACTIVE; also THIS_ORG, LOCAL_ACCOUNT and NTLM_AUTH, 10 groups, source "Advapi": traced only) */
static void test_network_token(const char *name)
{
    ok(g_integrity == SECURITY_MANDATORY_MEDIUM_RID, "ncalrpc %s level %lu: integrity 0x%lx\n", name, g_authn_level,
       g_integrity);
    ok(g_groups & GROUP_NETWORK, "ncalrpc %s level %lu: no NETWORK group (0x%lx)\n", name, g_authn_level, g_groups);
    ok(!(g_groups & GROUP_INTERACTIVE), "ncalrpc %s level %lu: INTERACTIVE group\n", name, g_authn_level);
    ok(g_groups & GROUP_LOGON_SID, "ncalrpc %s level %lu: no logon SID (0x%lx)\n", name, g_authn_level, g_groups);
    trace("ncalrpc %s level %lu: THIS_ORG %u, LOCAL_ACCOUNT %u, NTLM_AUTH %u, %lu groups, source '%s' "
          "(Windows: 1, 1, 1, 10, 'Advapi')\n", name, g_authn_level, !!(g_groups & GROUP_THIS_ORG),
          !!(g_groups & GROUP_LOCAL_ACCOUNT), !!(g_groups & GROUP_NTLM_AUTH), g_group_count, g_source);
}

/* ncalrpc with explicit credentials, with the level set now: the server gets that account at the QOS level */
static void test_lrpc_explicit(const char *lrpc_endpoint)
{
    test_level("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_ANONYMOUS, "explicit anonymous", ERROR_CANT_OPEN_ANONYMOUS, 0,
               FALSE);
    test_level("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IDENTIFY, "explicit identify", 0, SecurityIdentification, TRUE);
    test_network_token("explicit identify");
    test_level("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE, "explicit impersonate", 0, SecurityImpersonation,
               TRUE);
    test_network_token("explicit impersonate");
}

/* a wrong password over ncalrpc: RpcBindingSetAuthInfoEx fails with ERROR_ACCESS_DENIED (measured at the connect
 * level; one failed logon of the account). The binding was set before to the caller's own credentials with the QOS
 * identify; the failed set asks for impersonate. A call made anyway still runs with the earlier QOS and credentials:
 * the server gets the caller at the identification level (the client's contract, not a Windows measurement). */
static void test_lrpc_wrong_password(const char *lrpc_endpoint, const SEC_WINNT_AUTH_IDENTITY_A *right)
{
    SEC_WINNT_AUTH_IDENTITY_A id = *right;
    RPC_CSTR string = NULL;
    RPC_BINDING_HANDLE binding = NULL;
    RPC_SECURITY_QOS qos;
    RPC_MESSAGE msg;
    RPC_STATUS status;

    id.Password = (unsigned char *)"Wrong#Level1pw";
    id.PasswordLength = (unsigned long)strlen((const char *)id.Password);
    status = RpcStringBindingComposeA(NULL, (RPC_CSTR)"ncalrpc", NULL, (RPC_CSTR)lrpc_endpoint, NULL, &string);
    ok(status == RPC_S_OK, "RpcStringBindingCompose %ld\n", status);
    if (status != RPC_S_OK)
        return;
    status = RpcBindingFromStringBindingA(string, &binding);
    RpcStringFreeA(&string);
    ok(status == RPC_S_OK, "RpcBindingFromStringBinding %ld\n", status);
    if (status != RPC_S_OK)
        return;
    memset(&qos, 0, sizeof(qos));
    qos.Version = RPC_C_SECURITY_QOS_VERSION;
    qos.Capabilities = RPC_C_QOS_CAPABILITIES_DEFAULT;
    qos.IdentityTracking = RPC_C_QOS_IDENTITY_STATIC;
    qos.ImpersonationType = RPC_C_IMP_LEVEL_IDENTIFY;
    status = RpcBindingSetAuthInfoExA(binding, NULL, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_WINNT, NULL, 0, &qos);
    ok(status == RPC_S_OK, "ncalrpc own credentials, identify: RpcBindingSetAuthInfoEx %ld\n", status);
    qos.ImpersonationType = RPC_C_IMP_LEVEL_IMPERSONATE;
    status = RpcBindingSetAuthInfoExA(binding, NULL, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_WINNT, &id, 0, &qos);
    ok(status == ERROR_ACCESS_DENIED, "ncalrpc wrong password: RpcBindingSetAuthInfoEx %ld\n", status);

    g_imp_status = -1;
    memset(&msg, 0, sizeof(msg));
    msg.Handle = binding;
    msg.RpcInterfaceInformation = &client_if;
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
    ok(status == RPC_S_OK, "ncalrpc after the failed set: call status %ld\n", status);
    if (status == RPC_S_OK)
    {
        ok(g_token_error == 0, "ncalrpc after the failed set: OpenThreadToken error %lu\n", g_token_error);
        ok(g_level == SecurityIdentification, "ncalrpc after the failed set: level %lu, expected the earlier QOS's %u\n",
           g_level, SecurityIdentification);
        ok(g_same_user == 0, "ncalrpc after the failed set: the server got the account of the failed credentials\n");
    }
    RpcBindingFree(&binding);
}

/* The statistics of the calling thread's token; FALSE and *ERROR if it cannot be opened */
static BOOL thread_token_stats(TOKEN_STATISTICS *stats, DWORD *error)
{
    HANDLE token;
    DWORD size;
    BOOL ret;

    *error = 0;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    {
        *error = GetLastError();
        return FALSE;
    }
    ret = GetTokenInformation(token, TokenStatistics, stats, sizeof(*stats), &size);
    if (!ret) *error = GetLastError();
    CloseHandle(token);
    return ret;
}

/* A call with explicit credentials leaves the caller's thread token as it was: none, its own impersonation, the
 * anonymous token. This is the contract of the client (its connection is opened as the account of the credentials),
 * not a Windows measurement. */
static void test_lrpc_caller_token(const char *lrpc_endpoint)
{
    TOKEN_STATISTICS before, after;
    RPC_STATUS status;
    DWORD error;

    status = call_with("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE);
    ok(status == RPC_S_OK, "ncalrpc explicit, no thread token: call status %ld\n", status);
    ok(!thread_token_stats(&after, &error) && error == ERROR_NO_TOKEN,
       "ncalrpc explicit: the caller's thread has a token after the call (%lu)\n", error);

    if (!ImpersonateSelf(SecurityImpersonation))
    {
        skip("ImpersonateSelf failed (%lu)\n", GetLastError());
        return;
    }
    ok(thread_token_stats(&before, &error), "thread token %lu\n", error);
    status = call_with("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE);
    ok(status == RPC_S_OK, "ncalrpc explicit, impersonating self: call status %ld\n", status);
    if (status == RPC_S_OK)
        ok(g_same_user == 1, "ncalrpc explicit, impersonating self: the server did not get the account\n");
    ok(thread_token_stats(&after, &error), "ncalrpc explicit: the caller's token is gone after the call (%lu)\n",
       error);
    ok(!memcmp(&before.AuthenticationId, &after.AuthenticationId, sizeof(LUID)) &&
       !memcmp(&before.ModifiedId, &after.ModifiedId, sizeof(LUID)) &&
       before.ImpersonationLevel == after.ImpersonationLevel,
       "ncalrpc explicit: the caller's thread token changed in the call\n");
    RevertToSelf();

    /* the credentials are taken first; only the call is made impersonating the caller itself at the identification
     * level, a token with which no object can be opened: the connection is still opened as the account, and the
     * caller's token is the same after the call */
    g_identify_result = -1;
    g_call_identify = TRUE;
    status = call_with("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE);
    g_call_identify = FALSE;
    ok(status == RPC_S_OK, "ncalrpc explicit, caller at identification: call status %ld\n", status);
    if (status == RPC_S_OK)
    {
        ok(g_same_user == 1, "ncalrpc explicit, caller at identification: the server did not get the account\n");
        ok(g_level == SecurityImpersonation, "ncalrpc explicit, caller at identification: level %lu\n", g_level);
    }
    ok(g_identify_result == 1, "ncalrpc explicit, caller at identification: the caller's thread token changed in the "
       "call (%d)\n", g_identify_result);

    /* the credentials are taken first; only the call is made impersonating the anonymous token */
    g_anonymous_after = FALSE;
    g_call_anonymous = TRUE;
    status = call_with("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE);
    g_call_anonymous = FALSE;
    trace("ncalrpc explicit, anonymous caller: call status %ld\n", status);
    ok(g_anonymous_after, "ncalrpc explicit: the caller's thread does not impersonate ANONYMOUS LOGON after the call\n");
}

/* A caller that holds the loader lock (as DllMain does) and opens a new ncalrpc connection with explicit credentials:
 * the open runs on a worker thread, which cannot start while the caller holds that lock. The call must return, not
 * wait for ever; this rpcrt4 fails it with RPC_S_OUT_OF_RESOURCES (the client's contract; Windows not measured: its
 * status is traced). The call goes to an endpoint of its own, so no earlier connection can be reused. */
static void test_lrpc_loader_lock(void)
{
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    char lrpc_endpoint[64];
    RPC_STATUS status;

    pLdrLockLoaderLock = (void *)GetProcAddress(ntdll, "LdrLockLoaderLock");
    pLdrUnlockLoaderLock = (void *)GetProcAddress(ntdll, "LdrUnlockLoaderLock");
    if (!pLdrLockLoaderLock || !pLdrUnlockLoaderLock)
    {
        skip("no LdrLockLoaderLock\n");
        return;
    }
    sprintf(lrpc_endpoint, "rpcrt4_implevel_ll_%lu", GetCurrentProcessId());
    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)lrpc_endpoint, NULL);
    ok(status == RPC_S_OK, "ncalrpc endpoint for the loader lock row: %ld\n", status);
    if (status != RPC_S_OK)
        return;
    g_call_loader_lock = TRUE;
    status = call_with("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE);
    g_call_loader_lock = FALSE;
    trace("ncalrpc explicit, the caller holds the loader lock: call status %ld\n", status);
    ok(status == RPC_S_OK || status == RPC_S_OUT_OF_RESOURCES,
       "ncalrpc explicit, the caller holds the loader lock: call status %ld\n", status);

    /* the endpoint works once the lock is released */
    status = call_with("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE);
    ok(status == RPC_S_OK, "ncalrpc explicit, after the loader lock: call status %ld\n", status);
    if (status == RPC_S_OK)
        ok(g_same_user == 1, "ncalrpc explicit, after the loader lock: the server did not get the account\n");
}

/* The default level, with the credentials set now (WHO names them), measured on Windows 10.0.19045 with NTLM and the
 * QOS impersonate, x64 and x86: over ncacn_np the binding reports the connect level and the server gets the
 * credentials of the binding (with explicit ones at the connect level; with the caller's own Windows reports packet
 * integrity to the server: traced); over ncalrpc the server gets them at packet privacy (the binding reports packet
 * privacy too on Windows: traced). Taking the default as the level none gave the server the caller, not the account
 * of explicit credentials. */
static void test_default_level(const char *lrpc_endpoint, const char *pipe_endpoint, const char *who)
{
    ULONG saved = g_authn_level;

    g_authn_level = RPC_C_AUTHN_LEVEL_DEFAULT;
    test_level("ncacn_np", pipe_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE, who, 0, SecurityImpersonation, TRUE);
    ok(g_client_level == RPC_C_AUTHN_LEVEL_CONNECT, "ncacn_np %s: the binding reports level %lu\n", who,
       g_client_level);
    ok(g_inq_status == RPC_S_OK, "ncacn_np %s: RpcBindingInqAuthClient %ld\n", who, g_inq_status);
    if (g_identity)
        ok(g_inq_level == RPC_C_AUTHN_LEVEL_CONNECT, "ncacn_np %s: the server reports level %lu\n", who, g_inq_level);
    else
        trace("ncacn_np %s: the server reports level %lu (Windows: 5)\n", who, g_inq_level);

    test_level("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE, who, 0, SecurityImpersonation, TRUE);
    ok(g_inq_status == RPC_S_OK, "ncalrpc %s: RpcBindingInqAuthClient %ld\n", who, g_inq_status);
    ok(g_inq_level == RPC_C_AUTHN_LEVEL_PKT_PRIVACY, "ncalrpc %s: the server reports level %lu\n", who, g_inq_level);
    ok(g_client_level == RPC_C_AUTHN_LEVEL_PKT_PRIVACY, "ncalrpc %s: the binding reports level %lu\n", who,
       g_client_level);
    if (g_identity)
        test_network_token(who);
    g_authn_level = saved;
}

/* The level none, measured on Windows 10.0.19045 (x64 and x86, the caller's own credentials, the QOS impersonate):
 * - ncalrpc with NTLM: the binding reports no authentication information; the server reports packet privacy and gets
 *   an anonymous client: its token cannot be opened (ERROR_CANT_OPEN_ANONYMOUS), and it is named
 *   NT AUTHORITY\ANONYMOUS LOGON (by RpcBindingInqAuthClient; the name of RpcServerInqCallAttributes is the one of an
 *   anonymous-level QOS);
 * - ncalrpc with no service, at the level none and at the default level: the server gets the caller at the
 *   impersonation level (Windows reports that binding as authenticated at packet privacy with NTLM: traced);
 * - ncacn_np with NTLM: no authentication; the server gets the caller at the impersonation level. */
static void test_level_none(const char *lrpc_endpoint, const char *pipe_endpoint)
{
    ULONG saved_level = g_authn_level, saved_svc = g_authn_svc;

    g_authn_level = RPC_C_AUTHN_LEVEL_NONE;
    g_query_name = TRUE;
    test_level("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE, "level none, NTLM", ERROR_CANT_OPEN_ANONYMOUS, 0,
               FALSE);
    ok(g_client_status == RPC_S_BINDING_HAS_NO_AUTH, "ncalrpc level none, NTLM: RpcBindingInqAuthInfo %ld\n",
       g_client_status);
    ok(g_inq_status == RPC_S_OK && g_inq_level == RPC_C_AUTHN_LEVEL_PKT_PRIVACY,
       "ncalrpc level none, NTLM: RpcBindingInqAuthClient %ld, level %lu\n", g_inq_status, g_inq_level);
    ok(g_name_status == RPC_S_OK && !_wcsicmp(g_client_name, L"NT AUTHORITY\\ANONYMOUS LOGON"),
       "ncalrpc level none, NTLM: client name %ld %ls\n", g_name_status, g_client_name);
    g_query_name = FALSE;

    test_level("ncacn_np", pipe_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE, "level none, NTLM", 0, SecurityImpersonation,
               TRUE);
    ok(g_client_status == RPC_S_BINDING_HAS_NO_AUTH, "ncacn_np level none, NTLM: RpcBindingInqAuthInfo %ld\n",
       g_client_status);
    ok(g_inq_status == RPC_S_BINDING_HAS_NO_AUTH, "ncacn_np level none, NTLM: RpcBindingInqAuthClient %ld\n",
       g_inq_status);

    g_authn_svc = RPC_C_AUTHN_NONE;
    test_level("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE, "level none, no service", 0,
               SecurityImpersonation, TRUE);
    trace("ncalrpc level none, no service: the binding %ld, level %lu (Windows: 0, 6)\n", g_client_status,
          g_client_level);
    g_authn_level = RPC_C_AUTHN_LEVEL_DEFAULT;
    test_level("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE, "default level, no service", 0,
               SecurityImpersonation, TRUE);
    trace("ncalrpc default level, no service: the binding %ld, level %lu (Windows: 0, 6)\n", g_client_status,
          g_client_level);

    g_authn_level = saved_level;
    g_authn_svc = saved_svc;
}

/* RpcBindingSetAuthInfoEx over ncalrpc at the connect level with ID and the QOS impersonate; no call */
static RPC_STATUS lrpc_set_only(const char *lrpc_endpoint, SEC_WINNT_AUTH_IDENTITY_A *id)
{
    RPC_CSTR string = NULL;
    RPC_BINDING_HANDLE binding = NULL;
    RPC_SECURITY_QOS qos;
    RPC_STATUS status;

    status = RpcStringBindingComposeA(NULL, (RPC_CSTR)"ncalrpc", NULL, (RPC_CSTR)lrpc_endpoint, NULL, &string);
    if (status != RPC_S_OK)
        return status;
    status = RpcBindingFromStringBindingA(string, &binding);
    RpcStringFreeA(&string);
    if (status != RPC_S_OK)
        return status;
    memset(&qos, 0, sizeof(qos));
    qos.Version = RPC_C_SECURITY_QOS_VERSION;
    qos.Capabilities = RPC_C_QOS_CAPABILITIES_DEFAULT;
    qos.IdentityTracking = RPC_C_QOS_IDENTITY_STATIC;
    qos.ImpersonationType = RPC_C_IMP_LEVEL_IMPERSONATE;
    status = RpcBindingSetAuthInfoExA(binding, NULL, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_WINNT, id, 0, &qos);
    RpcBindingFree(&binding);
    return status;
}

/* explicit credentials over ncalrpc that name no user (measured on Windows 10.0.19045, connect level): an empty user
 * with a password and a domain, no user with a domain only; RpcBindingSetAuthInfoEx fails with 14 */
static void test_lrpc_without_user(const char *lrpc_endpoint, const SEC_WINNT_AUTH_IDENTITY_A *right)
{
    SEC_WINNT_AUTH_IDENTITY_A id = *right;
    RPC_STATUS status;

    id.User = (unsigned char *)"";
    id.UserLength = 0;
    status = lrpc_set_only(lrpc_endpoint, &id);
    ok(status == 14, "ncalrpc empty user with a password: RpcBindingSetAuthInfoEx %ld, expected 14\n", status);

    memset(&id, 0, sizeof(id));
    id.Domain = right->Domain;
    id.DomainLength = right->DomainLength;
    id.Flags = SEC_WINNT_AUTH_IDENTITY_ANSI;
    status = lrpc_set_only(lrpc_endpoint, &id);
    ok(status == 14, "ncalrpc no user, a domain: RpcBindingSetAuthInfoEx %ld, expected 14\n", status);
}

/* explicit credentials of an account of this test (needs an administrator) */
static void test_explicit(const char *lrpc_endpoint, const char *pipe_endpoint, const char *tcp_endpoint,
                          BOOL have_tcp)
{
    char user[32], computer[MAX_COMPUTERNAME_LENGTH + 1], dom[256];
    WCHAR userw[32];
    DWORD len = sizeof(computer), err, sid_len = sizeof(g_want_user), dom_len = sizeof(dom);
    SEC_WINNT_AUTH_IDENTITY_A id;
    SID_NAME_USE use;
    USER_INFO_1 ui;

    GetComputerNameA(computer, &len);
    sprintf(user, "rpclevel%lu", GetCurrentProcessId() % 100000);
    MultiByteToWideChar(CP_ACP, 0, user, -1, userw, ARRAYSIZE(userw));
    memset(&ui, 0, sizeof(ui));
    ui.usri1_name = userw;
    ui.usri1_password = (LPWSTR)L"" OTHER_PASSWORD;
    ui.usri1_priv = USER_PRIV_USER;
    ui.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    if (NetUserAdd(NULL, 1, (LPBYTE)&ui, &err) != NERR_Success)
    {
        skip("NetUserAdd failed: no explicit credentials rows\n");
        return;
    }
    if (LookupAccountNameA(NULL, user, (PSID)g_want_user, &sid_len, dom, &dom_len, &use))
    {
        memset(&id, 0, sizeof(id));
        id.User = (unsigned char *)user;
        id.UserLength = (unsigned long)strlen(user);
        id.Domain = (unsigned char *)computer;
        id.DomainLength = (unsigned long)strlen(computer);
        id.Password = (unsigned char *)OTHER_PASSWORD;
        id.PasswordLength = (unsigned long)strlen(OTHER_PASSWORD);
        id.Flags = SEC_WINNT_AUTH_IDENTITY_ANSI;
        g_identity = &id;
        g_authn_level = RPC_C_AUTHN_LEVEL_CONNECT;
        test_network_levels(pipe_endpoint, tcp_endpoint, have_tcp);
        test_lrpc_explicit(lrpc_endpoint);
        test_delegate_refused(lrpc_endpoint, pipe_endpoint, tcp_endpoint, have_tcp);
        test_lrpc_wrong_password(lrpc_endpoint, &id);
        test_lrpc_caller_token(lrpc_endpoint);
        test_lrpc_loader_lock();
        test_default_level(lrpc_endpoint, pipe_endpoint, "explicit, default level");
        test_lrpc_without_user(lrpc_endpoint, &id);
        g_authn_level = RPC_C_AUTHN_LEVEL_PKT_PRIVACY;
        test_network_levels(pipe_endpoint, tcp_endpoint, have_tcp);
        test_lrpc_explicit(lrpc_endpoint);
        test_delegate_refused(lrpc_endpoint, pipe_endpoint, tcp_endpoint, have_tcp);
        g_identity = NULL;
        g_authn_level = RPC_C_AUTHN_LEVEL_CONNECT;
    }
    else
        ok(0, "LookupAccountName failed (%lu)\n", GetLastError());
    NetUserDel(NULL, userw);
    process_user();
}

START_TEST(ImpersonateClientLevel)
{
    char lrpc_endpoint[64], pipe_endpoint[64], tcp_endpoint[16];
    HANDLE token;
    RPC_STATUS status;
    BOOL have_tcp;

    if (!process_user())
    {
        skip("no process user (%lu)\n", GetLastError());
        return;
    }

    /* outside a call */
    status = RpcImpersonateClient(NULL);
    ok(status == RPC_S_NO_CALL_ACTIVE, "RpcImpersonateClient outside a call: %ld\n", status);
    ok(!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token) && GetLastError() == ERROR_NO_TOKEN,
       "a thread token after RpcImpersonateClient outside a call\n");
    if (status == RPC_S_OK)
        RevertToSelf();
    status = RpcRevertToSelf();
    ok(status == RPC_S_NO_CALL_ACTIVE, "RpcRevertToSelf outside a call: %ld\n", status);

    sprintf(lrpc_endpoint, "rpcrt4_implevel_%lu", GetCurrentProcessId());
    sprintf(pipe_endpoint, "\\pipe\\rpcrt4_implevel_%lu", GetCurrentProcessId());
    init_interface();
    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)lrpc_endpoint, NULL);
    ok(status == RPC_S_OK, "ncalrpc endpoint: %ld\n", status);
    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)pipe_endpoint, NULL);
    ok(status == RPC_S_OK, "ncacn_np endpoint: %ld\n", status);
    sprintf(tcp_endpoint, "%lu", 50000 + GetCurrentProcessId() % 10000);
    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_ip_tcp", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)tcp_endpoint,
                                    NULL);
    have_tcp = status == RPC_S_OK;
    if (!have_tcp)
        skip("ncacn_ip_tcp is not available (%ld)\n", status);
    status = RpcServerRegisterAuthInfoA(NULL, RPC_C_AUTHN_WINNT, NULL, NULL);
    ok(status == RPC_S_OK, "RpcServerRegisterAuthInfo: %ld\n", status);
    status = RpcServerRegisterIf2((RPC_IF_HANDLE)&server_if, NULL, NULL, RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,
                                  RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1, NULL);
    ok(status == RPC_S_OK, "RpcServerRegisterIf2: %ld\n", status);
    status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok(status == RPC_S_OK, "RpcServerListen: %ld\n", status);
    if (status != RPC_S_OK)
        return;

    test_level("ncacn_np", pipe_endpoint, RPC_C_IMP_LEVEL_ANONYMOUS, "anonymous", 0, SecurityIdentification, FALSE);
    test_level("ncacn_np", pipe_endpoint, RPC_C_IMP_LEVEL_IDENTIFY, "identify", 0, SecurityIdentification, FALSE);
    test_level("ncacn_np", pipe_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE, "impersonate", 0, SecurityImpersonation, TRUE);
    test_level("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_ANONYMOUS, "anonymous", ERROR_CANT_OPEN_ANONYMOUS, 0, FALSE);
    test_level("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IDENTIFY, "identify", 0, SecurityIdentification, FALSE);
    test_level("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE, "impersonate", 0, SecurityImpersonation, TRUE);
    if (have_tcp)
    {
        test_level("ncacn_ip_tcp", tcp_endpoint, RPC_C_IMP_LEVEL_ANONYMOUS, "anonymous", 0, SecurityIdentification,
                   TRUE);
        test_level("ncacn_ip_tcp", tcp_endpoint, RPC_C_IMP_LEVEL_IDENTIFY, "identify", 0, SecurityIdentification, TRUE);
        test_level("ncacn_ip_tcp", tcp_endpoint, RPC_C_IMP_LEVEL_IMPERSONATE, "impersonate", 0, SecurityImpersonation,
                   TRUE);
        test_level("ncacn_ip_tcp", tcp_endpoint, RPC_C_IMP_LEVEL_DELEGATE, "delegate", 0, SecurityImpersonation, TRUE);
    }
    /* delegation with the caller's own credentials is taken: NTLM gives impersonation, ncalrpc delegation */
    test_level("ncacn_np", pipe_endpoint, RPC_C_IMP_LEVEL_DELEGATE, "delegate", 0, SecurityImpersonation, TRUE);
    test_level("ncalrpc", lrpc_endpoint, RPC_C_IMP_LEVEL_DELEGATE, "delegate", 0, SecurityDelegation, TRUE);
    test_default_level(lrpc_endpoint, pipe_endpoint, "own, default level");
    test_level_none(lrpc_endpoint, pipe_endpoint);
    test_explicit(lrpc_endpoint, pipe_endpoint, tcp_endpoint, have_tcp);

    RpcServerUnregisterIf((RPC_IF_HANDLE)&server_if, NULL, FALSE);
}
