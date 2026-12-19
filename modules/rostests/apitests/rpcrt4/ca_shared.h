/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What the CallAttributes test asks its server routine for, and what the routine saw
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

enum ca_what
{
    CA_V1,                  /* Version 1, no flags; guard bytes after the structure */
    CA_V1_IGNORED,          /* Version 1 with the Version 2 flags pid, locality and no-auth-required */
    CA_V1_ADDRESS,          /* Version 1 with the local address flag */
    CA_V2_PID,              /* Version 2: pid and locality, this process as the client */
    CA_CHILD_PID,           /* the same, from a child process */
    CA_V2_NOAUTH,           /* Version 2 with no-auth-required, an unauthenticated ncalrpc client */
    CA_W_NONAME,            /* W: client name, no buffer */
    CA_W_NAME,              /* W: client name with a buffer */
    CA_A_NONAME,            /* A: client name, no buffer */
    CA_A_NAME,              /* A: client name with a buffer */
    CA_V2_ADDRESS,          /* Version 2 with the local address flag */
    CA_VERSION_0,
    CA_VERSION_4,
    CA_BINDING,             /* the call's own binding handle instead of NULL */
    CA_IMPERSONATING,       /* the routine impersonates its client, then asks for the client name */
    CA_NOT_IMPERSONATING,   /* the routine does not impersonate, then asks for the client name */
    CA_V1_ANON,             /* Version 1 from a client that asked for the anonymous impersonation level */
    CA_W_NAME_ANON,         /* the client name of that client */
    CA_NP_NOAUTH,           /* ncacn_np, unauthenticated, no flags */
    CA_NP_NOAUTH_ALLOWED,   /* the same with no-auth-required */
    CA_NP_PID,              /* ncacn_np with the pid flag (and no-auth-required) */
    CA_SAVED_RESTRICTED,    /* the routine runs under a restricted copy of the process token, then asks for the name */
    CA_ANON_THREAD,         /* the routine impersonates the anonymous token (ImpersonateAnonymousToken), then asks */
    CA_ANON_LEVEL_THREAD,   /* the routine's thread token is at the anonymous impersonation level, then it asks */
    CA_COUNT
};

struct ca_result
{
    RPC_STATUS status;
    RPC_CALL_ATTRIBUTES_V3_W attr;  /* the structure as the call left it */
    BOOL guard_intact;              /* no byte after the structure of the version asked for was written */
    BOOL untouched;                 /* no byte of the structure was written */
    BOOL address_untouched;         /* CA_V2_ADDRESS: the caller's RPC_CALL_LOCAL_ADDRESS_V1 was not written */
    WCHAR wname[256];
    char aname[256];
    RPC_STATUS impersonate_status;
    BOOL token_before, token_after, same_user;
    TOKEN_TYPE type_before, type_after;
    DWORD error_after;
    BOOL restricted_after;          /* CA_SAVED_RESTRICTED: the thread token after the query is restricted */
    BOOL anonymous_after;           /* CA_ANON_THREAD: the thread token after the query is ANONYMOUS LOGON */
};

extern struct ca_result g_ca[CA_COUNT];
RPC_STATUS ca_server_start(const char *lrpc_endpoint, const char *np_endpoint);
void ca_server_stop(void);
extern HANDLE g_ca_stop_event;
