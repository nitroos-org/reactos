/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The server side of the CallAttributes test (in a file of its own: the server and client headers of one
 *              interface cannot be included together)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <rpc.h>
#include <string.h>

#include "call_attributes_s.h"
#include "ca_shared.h"

#define GUARD 64

/* what the server routine saw, read by the test after the call */
struct ca_result g_ca[CA_COUNT];
HANDLE g_ca_stop_event;

/* the structure, followed by GUARD bytes that must stay as they were */
static union
{
    RPC_CALL_ATTRIBUTES_V3_W w;
    RPC_CALL_ATTRIBUTES_V3_A a;
    BYTE bytes[sizeof(RPC_CALL_ATTRIBUTES_V3_W) + GUARD];
} buf;
static BYTE before[sizeof(buf)];
static RPC_CALL_LOCAL_ADDRESS_V1 local_address;
static BYTE local_address_buffer[64];

static size_t structure_size(unsigned int version)
{
    switch (version)
    {
    case 1: return sizeof(RPC_CALL_ATTRIBUTES_V1_W);
    case 2: return sizeof(RPC_CALL_ATTRIBUTES_V2_W);
    default: return sizeof(RPC_CALL_ATTRIBUTES_V3_W);
    }
}

static BOOL all_bytes(const BYTE *p, size_t n, BYTE value)
{
    while (n--) if (*p++ != value) return FALSE;
    return TRUE;
}

/* the user SID and type of the thread's token; FALSE when the thread has none */
static BOOL thread_token(BYTE *sid, DWORD sid_size, TOKEN_TYPE *type, DWORD *error)
{
    union { TOKEN_USER user; BYTE b[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]; } info;
    HANDLE token;
    DWORD size;
    BOOL ret;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    {
        *error = GetLastError();
        return FALSE;
    }
    ret = GetTokenInformation(token, TokenUser, &info, sizeof(info), &size) &&
          CopySid(sid_size, sid, info.user.User.Sid) &&
          GetTokenInformation(token, TokenType, type, sizeof(*type), &size);
    *error = ret ? 0 : GetLastError();
    CloseHandle(token);
    return ret;
}

/* impersonates a copy of the process token at the anonymous impersonation level */
static RPC_STATUS impersonate_anonymous_level(void)
{
    HANDLE process, anonymous = NULL;
    DWORD error = 0;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE, &process)) return GetLastError();
    if (!DuplicateToken(process, SecurityAnonymous, &anonymous)) error = GetLastError();
    if (!error && !SetThreadToken(NULL, anonymous)) error = GetLastError();
    if (anonymous) CloseHandle(anonymous);
    CloseHandle(process);
    return error;
}

/* impersonates a restricted copy of the process token (restricting SID: Everyone) */
static RPC_STATUS impersonate_restricted(void)
{
    static SID_IDENTIFIER_AUTHORITY world = {SECURITY_WORLD_SID_AUTHORITY};
    SID_AND_ATTRIBUTES restrict_to;
    HANDLE process, restricted = NULL, impersonation = NULL;
    PSID everyone = NULL;
    DWORD error = 0;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process)) return GetLastError();
    if (!AllocateAndInitializeSid(&world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &everyone)) error = GetLastError();
    restrict_to.Sid = everyone;
    restrict_to.Attributes = 0;
    if (!error && !CreateRestrictedToken(process, 0, 0, NULL, 0, NULL, 1, &restrict_to, &restricted)) error = GetLastError();
    if (!error && !DuplicateToken(restricted, SecurityImpersonation, &impersonation)) error = GetLastError();
    if (!error && !SetThreadToken(NULL, impersonation)) error = GetLastError();
    if (impersonation) CloseHandle(impersonation);
    if (restricted) CloseHandle(restricted);
    if (everyone) FreeSid(everyone);
    CloseHandle(process);
    return error;
}

static void query(handle_t binding, int what)
{
    struct ca_result *r = &g_ca[what];
    BOOL ansi = FALSE, use_binding = FALSE;
    BYTE sid_before[SECURITY_MAX_SID_SIZE], sid_after[SECURITY_MAX_SID_SIZE];
    TOKEN_TYPE type;
    DWORD error;

    if (what < 0 || what >= CA_COUNT) return;
    memset(r, 0, sizeof(*r));
    memset(&buf, 0xa5, sizeof(buf));
    buf.w.Flags = 0;
    switch (what)
    {
    case CA_V1:
    case CA_V1_ANON:
        buf.w.Version = 1;
        break;
    case CA_V1_IGNORED:
        buf.w.Version = 1;
        buf.w.Flags = RPC_QUERY_CLIENT_PID | RPC_QUERY_IS_CLIENT_LOCAL | RPC_QUERY_NO_AUTH_REQUIRED;
        break;
    case CA_V1_ADDRESS:
        buf.w.Version = 1;
        buf.w.Flags = RPC_QUERY_CALL_LOCAL_ADDRESS;
        break;
    case CA_V2_PID:
    case CA_CHILD_PID:
        buf.w.Version = 2;
        buf.w.Flags = RPC_QUERY_CLIENT_PID | RPC_QUERY_IS_CLIENT_LOCAL;
        break;
    case CA_V2_NOAUTH:
        buf.w.Version = 2;
        buf.w.Flags = RPC_QUERY_NO_AUTH_REQUIRED | RPC_QUERY_IS_CLIENT_LOCAL;
        break;
    case CA_W_NONAME:
    case CA_A_NONAME:
        ansi = what == CA_A_NONAME;
        buf.w.Version = 2;
        buf.w.Flags = RPC_QUERY_CLIENT_PRINCIPAL_NAME;
        buf.w.ClientPrincipalName = NULL;
        buf.w.ClientPrincipalNameBufferLength = 0;
        break;
    case CA_W_NAME:
    case CA_A_NAME:
    case CA_W_NAME_ANON:
    case CA_IMPERSONATING:
    case CA_NOT_IMPERSONATING:
    case CA_SAVED_RESTRICTED:
    case CA_ANON_THREAD:
    case CA_ANON_LEVEL_THREAD:
        ansi = what == CA_A_NAME;
        buf.w.Version = 2;
        buf.w.Flags = RPC_QUERY_CLIENT_PRINCIPAL_NAME;
        buf.w.ClientPrincipalName = ansi ? (unsigned short *)r->aname : (unsigned short *)r->wname;
        buf.w.ClientPrincipalNameBufferLength = ansi ? sizeof(r->aname) : sizeof(r->wname);
        break;
    case CA_V2_ADDRESS:
        buf.w.Version = 2;
        buf.w.Flags = RPC_QUERY_CALL_LOCAL_ADDRESS;
        memset(&local_address, 0xa5, sizeof(local_address));
        memset(local_address_buffer, 0xa5, sizeof(local_address_buffer));
        local_address.Version = 1;
        local_address.Buffer = local_address_buffer;
        local_address.BufferSize = sizeof(local_address_buffer);
        buf.w.CallLocalAddress = &local_address;
        break;
    case CA_VERSION_0:
        buf.w.Version = 0;
        break;
    case CA_VERSION_4:
        buf.w.Version = 4;
        break;
    case CA_BINDING:
        buf.w.Version = 2;
        use_binding = TRUE;
        break;
    case CA_NP_NOAUTH:
        buf.w.Version = 2;
        break;
    case CA_NP_NOAUTH_ALLOWED:
        buf.w.Version = 2;
        buf.w.Flags = RPC_QUERY_NO_AUTH_REQUIRED | RPC_QUERY_IS_CLIENT_LOCAL;
        break;
    case CA_NP_PID:
        buf.w.Version = 2;
        buf.w.Flags = RPC_QUERY_CLIENT_PID | RPC_QUERY_NO_AUTH_REQUIRED;
        break;
    }
    memcpy(before, &buf, sizeof(buf));

    if (what == CA_IMPERSONATING)
    {
        r->impersonate_status = RpcImpersonateClient(binding);
        r->token_before = thread_token(sid_before, sizeof(sid_before), &type, &error);
        r->type_before = type;
    }
    else if (what == CA_SAVED_RESTRICTED)
    {
        /* a thread token that is not the pipe client's: a restricted copy of the process token */
        r->impersonate_status = impersonate_restricted();
        r->token_before = thread_token(sid_before, sizeof(sid_before), &type, &error);
        r->type_before = type;
    }
    else if (what == CA_ANON_THREAD)
    {
        r->impersonate_status = ImpersonateAnonymousToken(GetCurrentThread()) ? RPC_S_OK : GetLastError();
    }
    else if (what == CA_ANON_LEVEL_THREAD)
    {
        r->impersonate_status = impersonate_anonymous_level();
    }

    r->status = ansi ? RpcServerInqCallAttributesA(use_binding ? binding : NULL, &buf.a)
                     : RpcServerInqCallAttributesW(use_binding ? binding : NULL, &buf.w);

    if (what == CA_IMPERSONATING || what == CA_NOT_IMPERSONATING)
    {
        r->token_after = thread_token(sid_after, sizeof(sid_after), &type, &error);
        r->type_after = type;
        r->error_after = error;
        r->same_user = r->token_before && r->token_after && EqualSid(sid_before, sid_after);
        if (what == CA_IMPERSONATING) RpcRevertToSelf();
    }
    else if (what == CA_SAVED_RESTRICTED)
    {
        HANDLE token;

        r->token_after = thread_token(sid_after, sizeof(sid_after), &type, &error);
        r->type_after = type;
        r->error_after = error;
        r->same_user = r->token_before && r->token_after && EqualSid(sid_before, sid_after);
        if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
        {
            r->restricted_after = IsTokenRestricted(token);
            CloseHandle(token);
        }
        SetThreadToken(NULL, NULL);
    }
    else if (what == CA_ANON_THREAD)
    {
        static SID_IDENTIFIER_AUTHORITY nt = {SECURITY_NT_AUTHORITY};
        BYTE anonymous[SECURITY_MAX_SID_SIZE];

        /* still ANONYMOUS LOGON after the query */
        r->token_after = thread_token(sid_after, sizeof(sid_after), &type, &error);
        r->error_after = error;
        InitializeSid(anonymous, &nt, 1);
        *GetSidSubAuthority(anonymous, 0) = SECURITY_ANONYMOUS_LOGON_RID;
        r->anonymous_after = r->token_after && EqualSid(sid_after, anonymous);
        RevertToSelf();
    }
    else if (what == CA_ANON_LEVEL_THREAD)
    {
        HANDLE token;

        /* still a token at the anonymous level: it cannot be opened */
        r->token_after = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token);
        r->error_after = r->token_after ? 0 : GetLastError();
        if (r->token_after) CloseHandle(token);
        RevertToSelf();
    }

    memcpy(&r->attr, &buf.w, sizeof(r->attr));
    r->guard_intact = all_bytes(buf.bytes + structure_size(buf.w.Version ? buf.w.Version : 1),
                                sizeof(buf) - structure_size(buf.w.Version ? buf.w.Version : 1), 0xa5);
    r->untouched = !memcmp(before, &buf, sizeof(buf));
    if (what == CA_V2_ADDRESS)
        r->address_untouched = local_address.Version == 1 && local_address.Buffer == local_address_buffer &&
                               local_address.BufferSize == sizeof(local_address_buffer) &&
                               all_bytes((BYTE *)&local_address.AddressFormat, sizeof(local_address.AddressFormat),
                                         0xa5) &&
                               all_bytes(local_address_buffer, sizeof(local_address_buffer), 0xa5);
}

int __cdecl s_ca_query(handle_t binding, int what)
{
    query(binding, what);
    return 0;
}

int __cdecl s_ca_query_again(handle_t binding, int what)
{
    query(binding, what);
    return 0;
}

int __cdecl s_ca_query_name(handle_t binding, int *status, unsigned short name[128])
{
    RPC_CALL_ATTRIBUTES_V2_W attr;

    memset(&attr, 0, sizeof(attr));
    memset(name, 0, 128 * sizeof(name[0]));
    attr.Version = 2;
    attr.Flags = RPC_QUERY_CLIENT_PRINCIPAL_NAME;
    attr.ClientPrincipalName = name;
    attr.ClientPrincipalNameBufferLength = 128 * sizeof(name[0]);
    *status = RpcServerInqCallAttributesW(NULL, &attr);
    return 0;
}

void __cdecl s_ca_stop(handle_t binding)
{
    if (g_ca_stop_event) SetEvent(g_ca_stop_event);
}

RPC_STATUS ca_server_start(const char *lrpc_endpoint, const char *np_endpoint)
{
    RPC_STATUS status;

    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)lrpc_endpoint, NULL);
    if (status != RPC_S_OK && status != RPC_S_DUPLICATE_ENDPOINT)
        return status;
    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)np_endpoint, NULL);
    if (status != RPC_S_OK && status != RPC_S_DUPLICATE_ENDPOINT)
        return status;
    status = RpcServerRegisterIf(s_call_attributes_v1_0_s_ifspec, NULL, NULL);
    if (status != RPC_S_OK)
        return status;
    status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    if (status == RPC_S_ALREADY_LISTENING)
        status = RPC_S_OK;
    return status;
}

void ca_server_stop(void)
{
    RpcServerUnregisterIf(s_call_attributes_v1_0_s_ifspec, NULL, TRUE);
}
