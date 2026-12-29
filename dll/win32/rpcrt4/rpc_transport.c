/*
 * RPC transport layer
 *
 * Copyright 2001 Ove Kåven, TransGaming Technologies
 * Copyright 2003 Mike Hearn
 * Copyright 2004 Filip Navara
 * Copyright 2006 Mike McCormack
 * Copyright 2006 Damjan Jovanovic
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 *
 */

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "ws2tcpip.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>

#include "windef.h"
#include "winbase.h"
#include "winnls.h"
#include "winerror.h"
#include "wininet.h"
#include "winternl.h"
#include "winioctl.h"
#ifdef __REACTOS__
#include "aclapi.h"
#endif

#include "rpc.h"
#include "rpcndr.h"

#include "wine/debug.h"
#include "wine/exception.h"

#include "rpc_binding.h"
#include "rpc_assoc.h"
#include "rpc_message.h"
#include "rpc_server.h"
#include "epm_towers.h"

#define DEFAULT_NCACN_HTTP_TIMEOUT (60 * 1000)
#ifdef __REACTOS__
/* How long an ncacn_np client waits in all for an instance of a pipe whose instances are all taken (Windows gives
 * up after about 40 s) */
#define NCACN_NP_BUSY_WAIT_MS (40 * 1000)
#endif

WINE_DEFAULT_DEBUG_CHANNEL(rpc);

#ifdef __REACTOS__ /* FIXME: Inspect */
static BOOL WINAPI CancelIoEx_(HANDLE handle, LPOVERLAPPED lpOverlapped)
{
     IO_STATUS_BLOCK    io_status;

    NtCancelIoFile(handle, &io_status);
    if (io_status.Status)
    {
        SetLastError( RtlNtStatusToDosError( io_status.Status ) );
        return FALSE;
    }
    return TRUE;
}
#define CancelIoEx CancelIoEx_
#endif

static RpcConnection *rpcrt4_spawn_connection(RpcConnection *old_connection);

/**** ncacn_np support ****/

typedef struct _RpcConnection_np
{
    RpcConnection common;
    HANDLE pipe;
    HANDLE listen_event;
    char *listen_pipe;
    IO_STATUS_BLOCK io_status;
    HANDLE event_cache;
    BOOL read_closed;
#ifdef __REACTOS__
    HANDLE read_closed_event;
    PSECURITY_DESCRIPTOR security_descriptor;   /* of the endpoint (the listener only), self-relative; NULL = default */
    HANDLE anchor;                              /* the listener only: the first instance of the endpoint's pipe, never
                                                   connected; the instances for the clients are made through it */
#endif
} RpcConnection_np;

static RpcConnection *rpcrt4_conn_np_alloc(void)
{
  RpcConnection_np *npc = calloc(1, sizeof(RpcConnection_np));
  return &npc->common;
}

static HANDLE get_np_event(RpcConnection_np *connection)
{
    HANDLE event = InterlockedExchangePointer(&connection->event_cache, NULL);
    return event ? event : CreateEventW(NULL, TRUE, FALSE, NULL);
}

static void release_np_event(RpcConnection_np *connection, HANDLE event)
{
    event = InterlockedExchangePointer(&connection->event_cache, event);
    if (event)
        CloseHandle(event);
}

#ifdef __REACTOS__
/* What a client of an RPC pipe needs: it reads and writes the pipe, nothing that changes it */
#define RPC_PIPE_CLIENT_ACCESS (FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_EA | FILE_WRITE_EA | \
                                FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE | READ_CONTROL)

/**
 * @brief
 * Creates a security descriptor for RPC4 pipe
 *
 * @param[out] SecDesc
 * A pointer to an allocated security descriptor.
 *
 * @return
 * ERROR_SUCCESS is returned if the function has
 * successfully created the security descriptor,
 * otherwise a Win32 error code is returned.
 *
 * @remarks
 * Everyone (aka World SID) and anonynous users
 * are given a subset of rights to access the pipe,
 * whereas admins are given full power.
 */
static DWORD
rpcrt4_create_pipe_security(PSECURITY_DESCRIPTOR *SecDesc)
{
    DWORD ErrCode;
    PACL Dacl;
    ULONG DaclSize, RelSDSize = 0;
    PSID EveryoneSid = NULL, AnonymousSid = NULL, AdminsSid = NULL, CreatorSid = NULL;
    PSECURITY_DESCRIPTOR AbsSD = NULL, RelSD = NULL;
    HANDLE Token = NULL;
    PTOKEN_USER UserInfo = NULL;
    DWORD UserInfoLength = 0;
    static SID_IDENTIFIER_AUTHORITY WorldAuthority = {SECURITY_WORLD_SID_AUTHORITY};
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    static SID_IDENTIFIER_AUTHORITY LabelAuthority = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    /* A label ACE: the layout of an access allowed ACE with a one sub-authority SID */
    struct
    {
        ACE_HEADER Header;
        ACCESS_MASK Mask;
        SID Sid;
    } Label;
    ULONG SaclBuffer[(sizeof(ACL) + sizeof(Label)) / sizeof(ULONG) + 1];

    if (!AllocateAndInitializeSid(&WorldAuthority,
                                  1,
                                  SECURITY_WORLD_RID,
                                  0, 0, 0, 0, 0, 0, 0,
                                  &EveryoneSid))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to allocate Everyone SID (error %lu)\n", ErrCode);
        return ErrCode;
    }

    if (!AllocateAndInitializeSid(&NtAuthority,
                                  1,
                                  SECURITY_ANONYMOUS_LOGON_RID,
                                  0, 0, 0, 0, 0, 0, 0,
                                  &AnonymousSid))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to allocate Anonymous SID (error %lu)\n", ErrCode);
        goto Quit;
    }

    if (!AllocateAndInitializeSid(&NtAuthority,
                                  2,
                                  SECURITY_BUILTIN_DOMAIN_RID,
                                  DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0,
                                  &AdminsSid))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to allocate Admins SID (error %lu)\n", ErrCode);
        goto Quit;
    }

    AbsSD = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(SECURITY_DESCRIPTOR));
    if (AbsSD == NULL)
    {
        ErrCode = ERROR_OUTOFMEMORY;
        ERR("rpcrt4_create_pipe_security(): Failed to allocate absolute SD\n");
        goto Quit;
    }

    if (!InitializeSecurityDescriptor(AbsSD, SECURITY_DESCRIPTOR_REVISION))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to create absolute SD (error %lu)\n", ErrCode);
        goto Quit;
    }

    /* The user of this process (the server) */
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        GetTokenInformation(Token, TokenUser, NULL, 0, &UserInfoLength);
        if (UserInfoLength != 0)
        {
            UserInfo = HeapAlloc(GetProcessHeap(), 0, UserInfoLength);
            if (UserInfo != NULL &&
                GetTokenInformation(Token, TokenUser, UserInfo, UserInfoLength, &UserInfoLength))
            {
                CreatorSid = UserInfo->User.Sid;
            }
        }
        CloseHandle(Token);
    }

    DaclSize = sizeof(ACL) +
               sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(EveryoneSid) +
               sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(AnonymousSid) +
               sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(AdminsSid) +
               ((CreatorSid != NULL) ? (sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(CreatorSid)) : 0);

    Dacl = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, DaclSize);
    if (Dacl == NULL)
    {
        ErrCode = ERROR_OUTOFMEMORY;
        ERR("rpcrt4_create_pipe_security(): Failed to allocate DACL\n");
        goto Quit;
    }

    if (!InitializeAcl(Dacl, DaclSize, ACL_REVISION))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to create DACL (error %lu)\n", ErrCode);
        goto Quit;
    }

    /* No FILE_APPEND_DATA (= FILE_CREATE_PIPE_INSTANCE): another user must not be able to create one more instance of
       the pipe, because the clients of the server would then connect to that instance (and the one who made it could
       impersonate them) */
    if (!AddAccessAllowedAce(Dacl,
                             ACL_REVISION,
                             RPC_PIPE_CLIENT_ACCESS,
                             EveryoneSid))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to set up ACE for Everyone SID (error %lu)\n", ErrCode);
        goto Quit;
    }

    if (!AddAccessAllowedAce(Dacl,
                             ACL_REVISION,
                             RPC_PIPE_CLIENT_ACCESS,
                             AnonymousSid))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to set up ACE for Anonymous SID (error %lu)\n", ErrCode);
        goto Quit;
    }

    if (!AddAccessAllowedAce(Dacl,
                             ACL_REVISION,
                             GENERIC_ALL,
                             AdminsSid))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to set up ACE for Admins SID (error %lu)\n", ErrCode);
        goto Quit;
    }

    /* The server that makes the pipe keeps full access (it creates the instances for the next clients), also when it
       does not run as an administrator (LocalService, NetworkService, a standard user's program) */
    if (CreatorSid != NULL &&
        !AddAccessAllowedAce(Dacl,
                             ACL_REVISION,
                             GENERIC_ALL,
                             CreatorSid))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to set up ACE for the creator (error %lu)\n", ErrCode);
        goto Quit;
    }

    if (!SetSecurityDescriptorDacl(AbsSD, TRUE, Dacl, FALSE))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to set DACL to absolute SD (error %lu)\n", ErrCode);
        goto Quit;
    }

    /*
     * A mandatory label at the Untrusted level: the DACL decides who may connect. Without a label the pipe is
     * Medium, and a client below Medium (the anonymous logon token is Untrusted, a sandboxed process Low) would be
     * refused the write rights a connection needs before the DACL is looked at. Measured on Windows Server 2022:
     * a client impersonating the anonymous token, and one lowered to Low, reach the service control manager over
     * its pipe (OpenSCManager is refused by the SCM itself, error 5; enumerating services works at Low).
     */
    Label.Header.AceType = SYSTEM_MANDATORY_LABEL_ACE_TYPE;
    Label.Header.AceFlags = 0;
    Label.Header.AceSize = sizeof(Label);
    Label.Mask = SYSTEM_MANDATORY_LABEL_NO_WRITE_UP;
    Label.Sid.Revision = SID_REVISION;
    Label.Sid.SubAuthorityCount = 1;
    Label.Sid.IdentifierAuthority = LabelAuthority;
    Label.Sid.SubAuthority[0] = SECURITY_MANDATORY_UNTRUSTED_RID;
    if (!InitializeAcl((PACL)SaclBuffer, sizeof(SaclBuffer), ACL_REVISION) ||
        !AddAce((PACL)SaclBuffer, ACL_REVISION, MAXDWORD, &Label, sizeof(Label)) ||
        !SetSecurityDescriptorSacl(AbsSD, TRUE, (PACL)SaclBuffer, FALSE))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to set the label (error %lu)\n", ErrCode);
        goto Quit;
    }

    /*
     * No owner: the pipe gets the server's own (its token's default owner). Naming the Administrators made
     * every server that is not an administrator (RpcSs and the other services of NetworkService and
     * LocalService, a user's own RPC server) fail to create its endpoint once the owner is checked
     * (ERROR_INVALID_OWNER, as on Windows for an owner the caller may not assign).
     */
    if (!SetSecurityDescriptorGroup(AbsSD, AdminsSid, FALSE))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to set SD group (error %lu)\n", ErrCode);
        goto Quit;
    }

    if (MakeSelfRelativeSD(AbsSD, NULL, &RelSDSize) ||
        (GetLastError() != ERROR_INSUFFICIENT_BUFFER))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): error %lu, expected ERROR_INSUFFICIENT_BUFFER\n", ErrCode);
        goto Quit;
    }

    RelSD = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, RelSDSize);
    if (RelSD == NULL)
    {
        ErrCode = ERROR_OUTOFMEMORY;
        ERR("rpcrt4_create_pipe_security(): Failed to allocate relative SD\n");
        goto Quit;
    }

    if (!MakeSelfRelativeSD(AbsSD, RelSD, &RelSDSize))
    {
        ErrCode = GetLastError();
        ERR("rpcrt4_create_pipe_security(): Failed to allocate relative SD (error %lu)\n", ErrCode);
        HeapFree(GetProcessHeap(), 0, RelSD);
        goto Quit;
    }

    *SecDesc = RelSD;
    ErrCode = ERROR_SUCCESS;

Quit:
    if (EveryoneSid != NULL)
        FreeSid(EveryoneSid);

    if (AnonymousSid != NULL)
        FreeSid(AnonymousSid);

    if (AdminsSid != NULL)
        FreeSid(AdminsSid);

    if (UserInfo != NULL)
        HeapFree(GetProcessHeap(), 0, UserInfo);

    if (Dacl != NULL)
        HeapFree(GetProcessHeap(), 0, Dacl);

    if (AbsSD != NULL)
        HeapFree(GetProcessHeap(), 0, AbsSD);

    return ErrCode;
}
#endif

#ifdef __REACTOS__
/* A copy (self-relative) of the descriptor the program gave RpcServerUseProtseqEp*; NULL is no descriptor */
static RPC_STATUS rpcrt4_copy_pipe_descriptor(const void *descriptor, PSECURITY_DESCRIPTOR *copy)
{
    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD revision, length = 0;

    *copy = NULL;
    if (!descriptor)
        return RPC_S_OK;
    if (!IsValidSecurityDescriptor((PSECURITY_DESCRIPTOR)descriptor))
        return RPC_S_INVALID_SECURITY_DESC;
    if (!GetSecurityDescriptorControl((PSECURITY_DESCRIPTOR)descriptor, &control, &revision))
        return RPC_S_INVALID_SECURITY_DESC;

    if (control & SE_SELF_RELATIVE)
    {
        length = GetSecurityDescriptorLength((PSECURITY_DESCRIPTOR)descriptor);
        *copy = malloc(length);
        if (!*copy)
            return RPC_S_OUT_OF_RESOURCES;
        memcpy(*copy, descriptor, length);
        return RPC_S_OK;
    }

    if (MakeSelfRelativeSD((PSECURITY_DESCRIPTOR)descriptor, NULL, &length) || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return RPC_S_INVALID_SECURITY_DESC;
    *copy = malloc(length);
    if (!*copy)
        return RPC_S_OUT_OF_RESOURCES;
    if (!MakeSelfRelativeSD((PSECURITY_DESCRIPTOR)descriptor, *copy, &length))
    {
        free(*copy);
        *copy = NULL;
        return RPC_S_INVALID_SECURITY_DESC;
    }
    return RPC_S_OK;
}
#endif

#ifdef __REACTOS__
/*
 * One more instance of the endpoint's pipe, for the next client: made relative to the anchor, a server end of the pipe,
 * with an empty name. The pipe file system makes it for the process that made the anchor (that process is the right;
 * a handle of the anchor in another process makes nothing) and does not ask the pipe's descriptor, which grants
 * FILE_CREATE_PIPE_INSTANCE only to the Administrators and the server's user (nobody else may serve this endpoint's
 * clients): a server whose restricting SIDs are not granted it (a sandbox) still serves more than one client. On failure INVALID_HANDLE_VALUE and the last error.
 */
static HANDLE rpcrt4_create_pipe_instance(HANDLE anchor)
{
    UNICODE_STRING name = { 0, 0, NULL };
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io_status;
    LARGE_INTEGER timeout;
    HANDLE pipe;
    NTSTATUS status;

    InitializeObjectAttributes(&attr, &name, 0, anchor, NULL);
    timeout.QuadPart = -5000 * 10000LL;
    status = NtCreateNamedPipeFile(&pipe, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &attr, &io_status,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF, 0,
                                   FILE_PIPE_TYPE_MESSAGE, FILE_PIPE_MESSAGE_MODE, FILE_PIPE_QUEUE_OPERATION,
                                   ~0u, RPC_MAX_PACKET_SIZE, RPC_MAX_PACKET_SIZE, &timeout);
    if (status != STATUS_SUCCESS)
    {
        SetLastError(RtlNtStatusToDosError(status));
        return INVALID_HANDLE_VALUE;
    }
    return pipe;
}
#endif

/* first: the first instance of the endpoint's pipe. It must be the first: when the name exists already, somebody
 * else made it before this server, and joining it would hand this server's clients to that process (and let it
 * impersonate them), whoever it is. */
static RPC_STATUS rpcrt4_conn_create_pipe(RpcConnection *conn, BOOL first)
{
    RpcConnection_np *connection = (RpcConnection_np *) conn;
#ifdef __REACTOS__
    DWORD ErrCode;
    SECURITY_ATTRIBUTES SecurityAttributes;
    PSECURITY_DESCRIPTOR PipeSecDesc = NULL;
    BOOL OwnDescriptor = FALSE;
    DWORD OpenMode;
#endif

    TRACE("listening on %s\n", connection->listen_pipe);

#ifdef __REACTOS__
    /* A later instance: through the anchor */
    if (!first && connection->anchor)
    {
        connection->pipe = rpcrt4_create_pipe_instance(connection->anchor);
        if (connection->pipe == INVALID_HANDLE_VALUE)
        {
            WARN("no further instance of %s: error %ld\n", connection->listen_pipe, GetLastError());
            return RPC_S_CANT_CREATE_ENDPOINT;
        }
        return RPC_S_OK;
    }

    /* The descriptor the program gave the endpoint, else the default one */
    if (connection->security_descriptor)
        PipeSecDesc = connection->security_descriptor;
    else
    {
        ErrCode = rpcrt4_create_pipe_security(&PipeSecDesc);
        if (ErrCode != ERROR_SUCCESS)
        {
            ERR("rpcrt4_conn_create_pipe(): Pipe security descriptor creation failed\n");
            return RPC_S_CANT_CREATE_ENDPOINT;
        }
        OwnDescriptor = TRUE;
    }

    SecurityAttributes.nLength = sizeof(SECURITY_ATTRIBUTES);
    SecurityAttributes.lpSecurityDescriptor = PipeSecDesc;
    SecurityAttributes.bInheritHandle = FALSE;

    OpenMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0);
    connection->pipe = CreateNamedPipeA(connection->listen_pipe, OpenMode,
                                        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE,
                                        PIPE_UNLIMITED_INSTANCES,
                                        RPC_MAX_PACKET_SIZE, RPC_MAX_PACKET_SIZE, 5000, &SecurityAttributes);
    if (connection->pipe == INVALID_HANDLE_VALUE && first && GetLastError() == ERROR_ACCESS_DENIED)
    {
        /*
         * The name exists (the error of a first instance that is not the first): whoever made it, this server does
         * not join it (Windows Server 2022: RPC_S_DUPLICATE_ENDPOINT for a pipe of an administrator, for a second
         * server in another process and for a second registration in the same process).
         */
        WARN("%s exists\n", connection->listen_pipe);
        if (OwnDescriptor)
            HeapFree(GetProcessHeap(), 0, PipeSecDesc);
        return RPC_S_DUPLICATE_ENDPOINT;
    }
    if (OwnDescriptor)
        HeapFree(GetProcessHeap(), 0, PipeSecDesc);
#else
    connection->pipe = CreateNamedPipeA(connection->listen_pipe, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                                        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE,
                                        PIPE_UNLIMITED_INSTANCES,
                                        RPC_MAX_PACKET_SIZE, RPC_MAX_PACKET_SIZE, 5000, NULL);
#endif
    if (connection->pipe == INVALID_HANDLE_VALUE)
    {
        WARN("CreateNamedPipe failed with error %ld\n", GetLastError());
        if (GetLastError() == ERROR_FILE_EXISTS)
        {
            return RPC_S_DUPLICATE_ENDPOINT;
        }
        else
        {
            return RPC_S_CANT_CREATE_ENDPOINT;
        }
    }

#ifdef __REACTOS__
    /*
     * The first instance is the anchor: disconnected, so that no client is put through to it, and kept while the
     * endpoint exists. The instance for the first client is made through it as the later ones are.
     */
    if (first)
    {
        DisconnectNamedPipe(connection->pipe);
        connection->anchor = connection->pipe;
        connection->pipe = rpcrt4_create_pipe_instance(connection->anchor);
        if (connection->pipe == INVALID_HANDLE_VALUE)
        {
            WARN("no instance of %s through its first: error %ld\n", connection->listen_pipe, GetLastError());
            CloseHandle(connection->anchor);
            connection->anchor = 0;
            return RPC_S_CANT_CREATE_ENDPOINT;
        }
    }
#endif

    return RPC_S_OK;
}

/* FIXED_IDENTITY: the pipe is opened with the logon of explicit credentials and must give the server that account
 * for its whole life, so its identity is captured once (static tracking; without a QOS at the impersonation level),
 * never taken again from the caller's later token as dynamic tracking would */
static RPC_STATUS rpcrt4_open_pipe(const RpcQualityOfService *QOS, LPCSTR pname, BOOL wait, BOOL fixed_identity,
                                   HANDLE *opened)
{
  HANDLE pipe;
  DWORD err, dwMode;
#ifdef __REACTOS__
  DWORD busy_since = 0, busy_waited;
  BOOL busy = FALSE;
#endif

  TRACE("connecting to %s\n", pname);

  while (TRUE) {
    DWORD dwFlags = 0;
    if (fixed_identity)
    {
        dwFlags = SECURITY_SQOS_PRESENT;
        switch (QOS ? QOS->qos->ImpersonationType : RPC_C_IMP_LEVEL_DEFAULT)
        {
            case RPC_C_IMP_LEVEL_ANONYMOUS:
                dwFlags |= SECURITY_ANONYMOUS;
                break;
            case RPC_C_IMP_LEVEL_IDENTIFY:
                dwFlags |= SECURITY_IDENTIFICATION;
                break;
            case RPC_C_IMP_LEVEL_DELEGATE:
                dwFlags |= SECURITY_DELEGATION;
                break;
            default:
                dwFlags |= SECURITY_IMPERSONATION;
                break;
        }
    }
    else if (QOS)
    {
        dwFlags = SECURITY_SQOS_PRESENT;
        switch (QOS->qos->ImpersonationType)
        {
            case RPC_C_IMP_LEVEL_DEFAULT:
                /* FIXME: what to do here? */
                break;
            case RPC_C_IMP_LEVEL_ANONYMOUS:
                dwFlags |= SECURITY_ANONYMOUS;
                break;
            case RPC_C_IMP_LEVEL_IDENTIFY:
                dwFlags |= SECURITY_IDENTIFICATION;
                break;
            case RPC_C_IMP_LEVEL_IMPERSONATE:
                dwFlags |= SECURITY_IMPERSONATION;
                break;
            case RPC_C_IMP_LEVEL_DELEGATE:
                dwFlags |= SECURITY_DELEGATION;
                break;
        }
        if (QOS->qos->IdentityTracking == RPC_C_QOS_IDENTITY_DYNAMIC)
            dwFlags |= SECURITY_CONTEXT_TRACKING;
    }
    pipe = CreateFileA(pname, GENERIC_READ|GENERIC_WRITE, 0, NULL,
                       OPEN_EXISTING, dwFlags | FILE_FLAG_OVERLAPPED, 0);
    if (pipe != INVALID_HANDLE_VALUE) break;
    err = GetLastError();
    if (err == ERROR_PIPE_BUSY) {
#ifdef __REACTOS__
      /*
       * ncacn_np: every instance of the pipe is taken. The client waits for a free instance for up to
       * NCACN_NP_BUSY_WAIT_MS in all, whatever the pipe's own default wait is, and takes an instance at once when one
       * is freed. Only then is the server too busy. A call or communication timeout on the binding does not shorten
       * the wait (measured on Windows, as the pipe default of 500 ms and of 20 s). ncalrpc waits once for the pipe's
       * default time, as before.
       */
      if (!wait) {
        if (!busy) {
          busy = TRUE;
          busy_since = GetTickCount();
        }
        busy_waited = GetTickCount() - busy_since;
        if (busy_waited < NCACN_NP_BUSY_WAIT_MS && WaitNamedPipeA(pname, NCACN_NP_BUSY_WAIT_MS - busy_waited)) {
          TRACE("retrying busy server\n");
          continue;
        }
        TRACE("connection failed, error=%lx\n", err);
        return RPC_S_SERVER_TOO_BUSY;
      }
#endif
      if (WaitNamedPipeA(pname, NMPWAIT_USE_DEFAULT_WAIT)) {
        TRACE("retrying busy server\n");
        continue;
      }
      TRACE("connection failed, error=%lx\n", err);
      return RPC_S_SERVER_TOO_BUSY;
#ifdef __REACTOS__
    } else if (err == ERROR_BAD_NETPATH) {
      TRACE("connection failed, error=%x\n", err);
      return RPC_S_SERVER_UNAVAILABLE;
    } else if (err == ERROR_ACCESS_DENIED || err == ERROR_BAD_IMPERSONATION_LEVEL || err == ERROR_CANT_OPEN_ANONYMOUS) {
      /*
       * The pipe exists and its descriptor refuses this client (its access list, or its label), or the thread
       * impersonates a token at the identification or anonymous level, with which no object can be opened. The server
       * may well be there, so the call fails with RPC_S_ACCESS_DENIED and not as if it were unavailable (measured on
       * Windows over ncacn_np for all of these, and over ncalrpc for the access list and both levels).
       * ncalrpc does not wait for an instance here: the wait returns at once while an instance listens, and the open
       * is refused again, for ever (the call spun until the server stopped).
       */
      WARN("connection refused, error=%lx\n", err);
      return RPC_S_ACCESS_DENIED;
    } else if (err == ERROR_INVALID_NAME && !wait) {
      /* No pipe has such a name, one below the name of a pipe for example (measured on Windows) */
      WARN("invalid endpoint %s\n", debugstr_a(pname));
      return RPC_S_INVALID_ENDPOINT_FORMAT;
#endif
    }
    /* ncalrpc waits for an endpoint that is just being made, and only for that: after any other error the wait can
     * succeed at once (it finds the pipe whose name the rest of this one follows) and the open fails again, for ever */
    if (!wait || err != ERROR_FILE_NOT_FOUND || !WaitNamedPipeA(pname, NMPWAIT_WAIT_FOREVER)) {
      err = GetLastError();
      WARN("connection failed, error=%lx\n", err);
      return RPC_S_SERVER_UNAVAILABLE;
    }
  }

  /* success */
  /* pipe is connected; change to message-read mode. */
  dwMode = PIPE_READMODE_MESSAGE;
  SetNamedPipeHandleState(pipe, &dwMode, NULL, NULL);
  *opened = pipe;

  return RPC_S_OK;
}

static RPC_STATUS rpcrt4_conn_open_pipe(RpcConnection *Connection, LPCSTR pname, BOOL wait, BOOL fixed_identity)
{
  RpcConnection_np *npc = (RpcConnection_np *) Connection;

  return rpcrt4_open_pipe(Connection->QOS, pname, wait, fixed_identity, &npc->pipe);
}

static char *ncalrpc_pipe_name(const char *endpoint)
{
  static const char prefix[] = "\\\\.\\pipe\\lrpc\\";
  char *pipe_name;

  /* protseq=ncalrpc: supposed to use NT LPC ports,
   * but we'll implement it with named pipes for now */
#ifdef __REACTOS__
  /* An endpoint that starts with a backslash (an endpoint made like a pipe name, as COM does) would put two in a row
   * after the prefix. Opening and creating the pipe take such a name as one backslash, WaitNamedPipe looks for the
   * name as written and does not find the pipe: a client that meets all instances busy would fail at once. */
  while (*endpoint == '\\')
    endpoint++;
#endif
  pipe_name = I_RpcAllocate(sizeof(prefix) + strlen(endpoint));
  strcat(strcpy(pipe_name, prefix), endpoint);
  return pipe_name;
}

static BOOL rpcrt4_open_thread_token(DWORD access, HANDLE *token);

/*
 * Work that needs another identity than the calling thread's, run by rpcrt4_run_on_worker. The job and its context
 * are one heap block with two references, the caller's and the worker's; the last one runs CLEANUP (for what the
 * context owns) and frees the block. The work reads and writes only that context, never the caller's stack nor an
 * object the caller may free, and the caller takes the results out of it only once the worker has ended. So a caller
 * that stops waiting (a failed wait), or that is ended while it waits (TerminateThread releases its stack at once),
 * leaves the worker nothing released to touch: the worker finishes alone and the last reference cleans up.
 */
struct rpcrt4_worker_job
{
  LONG refs;
  RPC_STATUS (*work)(void *context);
  void (*cleanup)(void *context);
  RPC_STATUS status;
  DWORD exception;    /* the code of an exception the work raised, or 0 */
  BOOL joined;        /* the caller saw the worker end: STATUS and EXCEPTION are final */
};

#define RPCRT4_WORKER_CONTEXT_OFFSET ((sizeof(struct rpcrt4_worker_job) + 15) & ~(size_t)15)

static void *rpcrt4_worker_context(struct rpcrt4_worker_job *job)
{
  return (char *)job + RPCRT4_WORKER_CONTEXT_OFFSET;
}

/* A job for WORK with a zeroed context of SIZE bytes, held by the caller (rpcrt4_worker_job_done); NULL if no memory */
static struct rpcrt4_worker_job *rpcrt4_worker_job_alloc(RPC_STATUS (*work)(void *context),
                                                         void (*cleanup)(void *context), size_t size)
{
  struct rpcrt4_worker_job *job = calloc(1, RPCRT4_WORKER_CONTEXT_OFFSET + size);

  if (!job) return NULL;
  job->refs = 1;
  job->work = work;
  job->cleanup = cleanup;
  job->status = ERROR_ACCESS_DENIED;
  return job;
}

static void rpcrt4_worker_job_release(struct rpcrt4_worker_job *job)
{
  if (InterlockedDecrement(&job->refs)) return;
  if (job->cleanup) job->cleanup(rpcrt4_worker_context(job));
  free(job);
}

/*
 * Drops the caller's reference to JOB. An exception the work raised is caught on the worker (uncaught there, it would
 * end the process) and fails the work with its code. Debug builds raise it again here, on the caller, once the job is
 * released, so it stops the caller as it did when the work ran on the caller's own thread.
 */
static void rpcrt4_worker_job_done(struct rpcrt4_worker_job *job)
{
  DWORD exception = job->joined ? job->exception : 0;

  rpcrt4_worker_job_release(job);
#if DBG
  if (exception) RaiseException(exception, 0, 0, NULL);
#endif
}

static DWORD CALLBACK rpcrt4_worker_main(void *arg)
{
  struct rpcrt4_worker_job *job = arg;

  /* A new thread has no thread token: it runs as the process, whatever its creator impersonated. Made sure of here,
   * so the work never starts from the caller's identity. */
  if (SetThreadToken(NULL, NULL))
  {
    __TRY
    {
      job->status = job->work(rpcrt4_worker_context(job));
    }
    __EXCEPT_ALL
    {
      job->exception = GetExceptionCode();
      job->status = job->exception;
      ERR("exception 0x%08lx in the work of a worker thread: the work fails\n", job->exception);
    }
    __ENDTRY
  }
  else
  {
    job->status = GetLastError();
    if (job->status == RPC_S_OK) job->status = ERROR_ACCESS_DENIED;
    ERR("the worker thread cannot drop a thread token: %lu\n", job->status);
  }
  /* the thread ends here: whatever it impersonated ends with it */
  rpcrt4_worker_job_release(job);
  return 0;
}

/*
 * Runs JOB's work on a thread of its own that starts as the process (no thread token) and ends when the work is done,
 * and waits for it; the results are in the job's context when this returns RPC_S_OK. The calling thread's token is
 * never read or changed, so there is nothing to put back. A worker that cannot be started fails the work; it is never
 * done on the calling thread instead.
 * A caller that holds the loader lock (an RPC call from DllMain, or while a DLL is unloaded) fails at once with
 * RPC_S_OUT_OF_RESOURCES: a new thread must take that lock before it runs, so the worker would never start and the
 * call would hang for ever. The wait has no timeout: the caller must hold no other lock the work could need. A wait
 * that fails fails the work; the worker then finishes alone and its results are dropped.
 */
static RPC_STATUS rpcrt4_run_on_worker(struct rpcrt4_worker_job *job)
{
  HANDLE thread;
  DWORD wait;

  if (RtlIsCriticalSectionLockedByThread(NtCurrentTeb()->Peb->LoaderLock))
  {
    ERR("the calling thread holds the loader lock: no worker thread can start, the work fails\n");
    return RPC_S_OUT_OF_RESOURCES;
  }
  InterlockedIncrement(&job->refs);
  thread = CreateThread(NULL, 0, rpcrt4_worker_main, job, 0, NULL);
  if (!thread)
  {
    RPC_STATUS status = GetLastError();

    InterlockedDecrement(&job->refs);
    ERR("the worker thread cannot be created: %lu\n", status);
    return status != RPC_S_OK ? status : RPC_S_OUT_OF_RESOURCES;
  }
  wait = WaitForSingleObject(thread, INFINITE);
  if (wait != WAIT_OBJECT_0)
  {
    ERR("waiting for the worker thread failed: %lu (%lu), the work fails\n", wait, GetLastError());
    CloseHandle(thread);
    return RPC_S_OUT_OF_RESOURCES;
  }
  CloseHandle(thread);
  job->joined = TRUE;
  return job->status;
}

/* Opening an ncalrpc pipe as the logon of a binding's explicit credentials: everything the work uses is the job's */
struct lrpc_open_as
{
  RpcQualityOfService *qos;   /* a reference, or NULL */
  HANDLE token;               /* a duplicate of the logon token */
  HANDLE pipe;                /* the pipe opened, until the caller takes it */
  char pname[1];
};

static RPC_STATUS rpcrt4_ncalrpc_open_as_work(void *arg)
{
  struct lrpc_open_as *open = arg;
  RPC_STATUS r;

  if (!ImpersonateLoggedOnUser(open->token))
  {
    r = GetLastError();
    WARN("ImpersonateLoggedOnUser failed: %lu\n", r);
    return r != RPC_S_OK ? r : ERROR_ACCESS_DENIED;
  }
  return rpcrt4_open_pipe(open->qos, open->pname, TRUE, TRUE, &open->pipe);
}

static void rpcrt4_ncalrpc_open_as_cleanup(void *arg)
{
  struct lrpc_open_as *open = arg;

  /* a pipe nobody took: the work failed after the open, or the caller is gone */
  if (open->pipe) CloseHandle(open->pipe);
  if (open->token) CloseHandle(open->token);
  if (open->qos) RpcQualityOfService_Release(open->qos);
}

/*
 * Opens the pipe of an ncalrpc connection as TOKEN, the logon of the binding's explicit credentials (see
 * set_lrpc_auth_info), so the pipe gives the server that account at the QOS impersonation level. The pipe is opened by
 * a worker thread that impersonates the logon (static tracking takes that identity once, at the open); the calling
 * thread's token is not touched. If the worker cannot run, the open fails.
 */
static RPC_STATUS rpcrt4_ncalrpc_open_as(RpcConnection *Connection, LPCSTR pname, HANDLE token)
{
  RpcConnection_np *npc = (RpcConnection_np *) Connection;
  size_t len = strlen(pname) + 1;
  struct rpcrt4_worker_job *job;
  struct lrpc_open_as *open;
  RPC_STATUS r;

  job = rpcrt4_worker_job_alloc(rpcrt4_ncalrpc_open_as_work, rpcrt4_ncalrpc_open_as_cleanup,
                                offsetof(struct lrpc_open_as, pname) + len);
  if (!job) return RPC_S_OUT_OF_MEMORY;
  open = rpcrt4_worker_context(job);
  memcpy(open->pname, pname, len);
  if (!DuplicateHandle(GetCurrentProcess(), token, GetCurrentProcess(), &open->token, 0, FALSE,
                       DUPLICATE_SAME_ACCESS))
  {
    r = GetLastError();
    open->token = NULL;
    WARN("the logon token cannot be duplicated: %lu\n", r);
    rpcrt4_worker_job_done(job);
    return r != RPC_S_OK ? r : ERROR_ACCESS_DENIED;
  }
  if (Connection->QOS)
  {
    RpcQualityOfService_AddRef(Connection->QOS);
    open->qos = Connection->QOS;
  }
  r = rpcrt4_run_on_worker(job);
  if (r == RPC_S_OK)
  {
    npc->pipe = open->pipe;
    open->pipe = NULL;
  }
  rpcrt4_worker_job_done(job);
  return r;
}

static RPC_STATUS rpcrt4_ncalrpc_open(RpcConnection* Connection)
{
  RpcConnection_np *npc = (RpcConnection_np *) Connection;
  RPC_STATUS r;
  LPSTR pname;

  /* already connected? */
  if (npc->pipe)
    return RPC_S_OK;

  pname = ncalrpc_pipe_name(Connection->Endpoint);
  if (Connection->AuthInfo && Connection->AuthInfo->lrpc_token)
    r = rpcrt4_ncalrpc_open_as(Connection, pname, Connection->AuthInfo->lrpc_token);
  else
    r = rpcrt4_conn_open_pipe(Connection, pname, TRUE, FALSE);
  I_RpcFree(pname);

  return r;
}

static RPC_STATUS rpcrt4_protseq_ncalrpc_open_endpoint(RpcServerProtseq* protseq, const char *endpoint, const void *descriptor)
{
  RPC_STATUS r;
  RpcConnection *Connection;
  char generated_endpoint[22];

  if (!endpoint)
  {
    static LONG lrpc_nameless_id;
    DWORD process_id = GetCurrentProcessId();
    ULONG id = InterlockedIncrement(&lrpc_nameless_id);
    snprintf(generated_endpoint, sizeof(generated_endpoint),
             "LRPC%08lx.%08lx", process_id, id);
    endpoint = generated_endpoint;
  }

  r = RPCRT4_CreateConnection(&Connection, TRUE, protseq->Protseq, NULL,
                              endpoint, NULL, NULL, NULL, NULL);
  if (r != RPC_S_OK)
      return r;

  ((RpcConnection_np*)Connection)->listen_pipe = ncalrpc_pipe_name(Connection->Endpoint);
#ifdef __REACTOS__
  r = rpcrt4_copy_pipe_descriptor(descriptor, &((RpcConnection_np*)Connection)->security_descriptor);
  if (r == RPC_S_OK)
      r = rpcrt4_conn_create_pipe(Connection, TRUE);
  if (r != RPC_S_OK)
  {
      /* No endpoint: nothing is listed to be listened on later (a later attempt would join the pipe of whoever has the name) */
      RPCRT4_ReleaseConnection(Connection);
      return r;
  }
#else
  r = rpcrt4_conn_create_pipe(Connection);
#endif

  EnterCriticalSection(&protseq->cs);
  list_add_head(&protseq->listeners, &Connection->protseq_entry);
  Connection->protseq = protseq;
  LeaveCriticalSection(&protseq->cs);

  return r;
}

#ifdef __REACTOS__
static char *ncacn_pipe_name(const char *server, const char *endpoint)
#else
static char *ncacn_pipe_name(const char *endpoint)
#endif
{
#ifdef __REACTOS__
  static const char prefix[] = "\\\\";
  static const char local[] = ".";
  char ComputerName[MAX_COMPUTERNAME_LENGTH + 1];
  DWORD bufLen = ARRAY_SIZE(ComputerName);
#else
  static const char prefix[] = "\\\\.";
#endif
  char *pipe_name;

#ifdef __REACTOS__
  if (server != NULL && *server != 0)
  {
    /* Trim any leading UNC server prefix. */
    if (server[0] == '\\' && server[1] == '\\')
      server += 2;

    /* If the server represents the local computer, use instead
     * the local prefix to avoid a round in UNC name resolution. */
    if (GetComputerNameA(ComputerName, &bufLen) &&
        (stricmp(ComputerName, server) == 0))
    {
      server = local;
    }
  }
  else
  {
    server = local;
  }
#endif

  /* protseq=ncacn_np: named pipes */
#ifdef __REACTOS__
  pipe_name = I_RpcAllocate(sizeof(prefix) + strlen(server) + strlen(endpoint));
  strcpy(pipe_name, prefix);
  strcat(pipe_name, server);
  strcat(pipe_name, endpoint);
#else
  pipe_name = I_RpcAllocate(sizeof(prefix) + strlen(endpoint));
  strcat(strcpy(pipe_name, prefix), endpoint);
#endif
  return pipe_name;
}

static RPC_STATUS rpcrt4_ncacn_np_open(RpcConnection* Connection)
{
  RpcConnection_np *npc = (RpcConnection_np *) Connection;
  RPC_STATUS r;
  LPSTR pname;

  /* already connected? */
  if (npc->pipe)
    return RPC_S_OK;

#ifdef __REACTOS__
  pname = ncacn_pipe_name(Connection->NetworkAddr, Connection->Endpoint);
#else
  pname = ncacn_pipe_name(Connection->Endpoint);
#endif
  r = rpcrt4_conn_open_pipe(Connection, pname, FALSE, FALSE);
  I_RpcFree(pname);

  return r;
}

static RPC_STATUS rpcrt4_protseq_ncacn_np_open_endpoint(RpcServerProtseq *protseq, const char *endpoint, const void *descriptor)
{
  RPC_STATUS r;
  RpcConnection *Connection;
  char generated_endpoint[26];

  if (!endpoint)
  {
    static LONG np_nameless_id;
    DWORD process_id = GetCurrentProcessId();
    ULONG id = InterlockedExchangeAdd(&np_nameless_id, 1 );
    snprintf(generated_endpoint, sizeof(generated_endpoint),
             "\\\\pipe\\\\%08lx.%03lx", process_id, id);
    endpoint = generated_endpoint;
  }

  r = RPCRT4_CreateConnection(&Connection, TRUE, protseq->Protseq, NULL,
                              endpoint, NULL, NULL, NULL, NULL);
  if (r != RPC_S_OK)
    return r;

#ifdef __REACTOS__
  ((RpcConnection_np*)Connection)->listen_pipe = ncacn_pipe_name(NULL, Connection->Endpoint);
#else
  ((RpcConnection_np*)Connection)->listen_pipe = ncacn_pipe_name(Connection->Endpoint);
#endif
#ifdef __REACTOS__
  r = rpcrt4_copy_pipe_descriptor(descriptor, &((RpcConnection_np*)Connection)->security_descriptor);
  if (r == RPC_S_OK)
      r = rpcrt4_conn_create_pipe(Connection, TRUE);
  if (r != RPC_S_OK)
  {
      /* No endpoint: nothing is listed to be listened on later (a later attempt would join the pipe of whoever has the name) */
      RPCRT4_ReleaseConnection(Connection);
      return r;
  }
#else
  r = rpcrt4_conn_create_pipe(Connection);
#endif

  EnterCriticalSection(&protseq->cs);
  list_add_head(&protseq->listeners, &Connection->protseq_entry);
  Connection->protseq = protseq;
  LeaveCriticalSection(&protseq->cs);

  return r;
}

static void rpcrt4_conn_np_handoff(RpcConnection_np *old_npc, RpcConnection_np *new_npc)
{
    /* because of the way named pipes work, we'll transfer the connected pipe
     * to the child, then reopen the server binding to continue listening */

    new_npc->pipe = old_npc->pipe;
    old_npc->pipe = 0;
    assert(!old_npc->listen_event);
#ifdef __REACTOS__
    /* without the event close_read cannot stop this connection's reads, so refuse it */
    new_npc->read_closed_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!new_npc->read_closed_event)
        new_npc->read_closed = TRUE;
#endif
}

static RPC_STATUS rpcrt4_ncacn_np_handoff(RpcConnection *old_conn, RpcConnection *new_conn)
{
  DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
  RPC_STATUS status;

  rpcrt4_conn_np_handoff((RpcConnection_np *)old_conn, (RpcConnection_np *)new_conn);
  status = rpcrt4_conn_create_pipe(old_conn, FALSE);

  /* Store the local computer name as the NetworkAddr for ncacn_np as long as
   * we don't support named pipes over the network. */
  new_conn->NetworkAddr = malloc(len);
  if (!GetComputerNameA(new_conn->NetworkAddr, &len))
  {
    ERR("Failed to retrieve the computer name, error %lu\n", GetLastError());
    return RPC_S_OUT_OF_RESOURCES;
  }

  return status;
}

static RPC_STATUS is_pipe_listening(const char *pipe_name)
{
  return WaitNamedPipeA(pipe_name, 1) ? RPC_S_OK : RPC_S_NOT_LISTENING;
}

static RPC_STATUS rpcrt4_ncacn_np_is_server_listening(const char *endpoint)
{
  char *pipe_name;
  RPC_STATUS status;

#ifdef __REACTOS__
  pipe_name = ncacn_pipe_name(NULL, endpoint);
#else
  pipe_name = ncacn_pipe_name(endpoint);
#endif
  status = is_pipe_listening(pipe_name);
  I_RpcFree(pipe_name);
  return status;
}

static RPC_STATUS rpcrt4_ncalrpc_np_is_server_listening(const char *endpoint)
{
  char *pipe_name;
  RPC_STATUS status;

  pipe_name = ncalrpc_pipe_name(endpoint);
  status = is_pipe_listening(pipe_name);
  I_RpcFree(pipe_name);
  return status;
}

static RPC_STATUS rpcrt4_ncalrpc_handoff(RpcConnection *old_conn, RpcConnection *new_conn)
{
  DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
  RPC_STATUS status;

  TRACE("%s\n", old_conn->Endpoint);

  rpcrt4_conn_np_handoff((RpcConnection_np *)old_conn, (RpcConnection_np *)new_conn);
  status = rpcrt4_conn_create_pipe(old_conn, FALSE);

  /* Store the local computer name as the NetworkAddr for ncalrpc. */
  new_conn->NetworkAddr = malloc(len);
  if (!GetComputerNameA(new_conn->NetworkAddr, &len))
  {
    ERR("Failed to retrieve the computer name, error %lu\n", GetLastError());
    return RPC_S_OUT_OF_RESOURCES;
  }

  return status;
}

static int rpcrt4_conn_np_read(RpcConnection *conn, void *buffer, unsigned int count)
{
    RpcConnection_np *connection = (RpcConnection_np *) conn;
    HANDLE event;
    NTSTATUS status;

#ifdef __REACTOS__
    conn->read_end_of_pipe = FALSE;
#endif
    event = get_np_event(connection);
    if (!event)
        return -1;

    if (connection->read_closed)
        status = STATUS_CANCELLED;
    else
        status = NtReadFile(connection->pipe, event, NULL, NULL, &connection->io_status, buffer, count, NULL, NULL);
    if (status == STATUS_PENDING)
    {
        /* check read_closed again before waiting to avoid a race */
        if (connection->read_closed)
        {
            IO_STATUS_BLOCK io_status;
#ifdef __REACTOS__ /* FIXME: We should also cancel I/O for other threads */
            NtCancelIoFile(connection->pipe, &io_status);
#else
            NtCancelIoFileEx(connection->pipe, &connection->io_status, &io_status);
#endif
        }
#ifdef __REACTOS__
        /* NtCancelIoFile only cancels I/O of the calling thread, so close_read
         * wakes the reading thread to cancel its own read */
        if (connection->read_closed_event)
        {
            HANDLE handles[2] = { event, connection->read_closed_event };
            if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0 + 1)
            {
                IO_STATUS_BLOCK io_status;
                NtCancelIoFile(connection->pipe, &io_status);
            }
        }
#endif
        WaitForSingleObject(event, INFINITE);
        status = connection->io_status.Status;
    }
    release_np_event(connection, event);
#ifdef __REACTOS__
    conn->read_end_of_pipe = status == STATUS_PIPE_BROKEN || status == STATUS_END_OF_FILE ||
                             status == STATUS_PIPE_DISCONNECTED;
#endif
    return status && status != STATUS_BUFFER_OVERFLOW ? -1 : connection->io_status.Information;
}

static int rpcrt4_conn_np_write(RpcConnection *conn, const void *buffer, unsigned int count)
{
    RpcConnection_np *connection = (RpcConnection_np *) conn;
    IO_STATUS_BLOCK io_status;
    HANDLE event;
    NTSTATUS status;

    event = get_np_event(connection);
    if (!event)
        return -1;

    status = NtWriteFile(connection->pipe, event, NULL, NULL, &io_status, buffer, count, NULL, NULL);
    if (status == STATUS_PENDING)
    {
        WaitForSingleObject(event, INFINITE);
        status = io_status.Status;
    }
    release_np_event(connection, event);
    if (status)
        return -1;

    assert(io_status.Information == count);
    return count;
}

static int rpcrt4_conn_np_close(RpcConnection *conn)
{
    RpcConnection_np *connection = (RpcConnection_np *) conn;
    if (connection->pipe)
    {
        FlushFileBuffers(connection->pipe);
        CloseHandle(connection->pipe);
        connection->pipe = 0;
    }
    if (connection->listen_event)
    {
        CloseHandle(connection->listen_event);
        connection->listen_event = 0;
    }
    if (connection->event_cache)
    {
        CloseHandle(connection->event_cache);
        connection->event_cache = 0;
    }
#ifdef __REACTOS__
    if (connection->read_closed_event)
    {
        CloseHandle(connection->read_closed_event);
        connection->read_closed_event = 0;
    }
    if (connection->security_descriptor)
    {
        free(connection->security_descriptor);
        connection->security_descriptor = NULL;
    }
    if (connection->anchor)
    {
        CloseHandle(connection->anchor);
        connection->anchor = 0;
    }
#endif
    return 0;
}

static void rpcrt4_conn_np_close_read(RpcConnection *conn)
{
    RpcConnection_np *connection = (RpcConnection_np*)conn;
    IO_STATUS_BLOCK io_status;

    connection->read_closed = TRUE;
#ifdef __REACTOS__ /* FIXME: We should also cancel I/O for other threads */
    NtCancelIoFile(connection->pipe, &io_status);
    if (connection->read_closed_event)
        SetEvent(connection->read_closed_event);
#else
    NtCancelIoFileEx(connection->pipe, &connection->io_status, &io_status);
#endif
}

static void rpcrt4_conn_np_cancel_call(RpcConnection *conn)
{
    RpcConnection_np *connection = (RpcConnection_np *)conn;
    CancelIoEx(connection->pipe, NULL);
}

static int rpcrt4_conn_np_wait_for_incoming_data(RpcConnection *conn)
{
    return rpcrt4_conn_np_read(conn, NULL, 0);
}

/* An idle client connection has nothing to read: a broken pipe, or data nobody asked for, means the server side is gone
 * or confused, and the connection is not handed out again. */
static BOOL rpcrt4_conn_np_is_idle_alive(RpcConnection *conn)
{
    RpcConnection_np *connection = (RpcConnection_np *)conn;
    DWORD avail = 0;

    if (connection->read_closed) return FALSE;
    return PeekNamedPipe(connection->pipe, NULL, 0, NULL, &avail, NULL) && !avail;
}

static size_t rpcrt4_ncacn_np_get_top_of_tower(unsigned char *tower_data,
                                               const char *networkaddr,
                                               const char *endpoint)
{
    twr_empty_floor_t *smb_floor;
    twr_empty_floor_t *nb_floor;
    size_t size;
    size_t networkaddr_size;
    size_t endpoint_size;

    TRACE("(%p, %s, %s)\n", tower_data, networkaddr, endpoint);

    networkaddr_size = networkaddr ? strlen(networkaddr) + 1 : 1;
    endpoint_size = endpoint ? strlen(endpoint) + 1 : 1;
    size = sizeof(*smb_floor) + endpoint_size + sizeof(*nb_floor) + networkaddr_size;

    if (!tower_data)
        return size;

    smb_floor = (twr_empty_floor_t *)tower_data;

    tower_data += sizeof(*smb_floor);

    smb_floor->count_lhs = sizeof(smb_floor->protid);
    smb_floor->protid = EPM_PROTOCOL_SMB;
    smb_floor->count_rhs = endpoint_size;

    if (endpoint)
        memcpy(tower_data, endpoint, endpoint_size);
    else
        tower_data[0] = 0;
    tower_data += endpoint_size;

    nb_floor = (twr_empty_floor_t *)tower_data;

    tower_data += sizeof(*nb_floor);

    nb_floor->count_lhs = sizeof(nb_floor->protid);
    nb_floor->protid = EPM_PROTOCOL_NETBIOS;
    nb_floor->count_rhs = networkaddr_size;

    if (networkaddr)
        memcpy(tower_data, networkaddr, networkaddr_size);
    else
        tower_data[0] = 0;

    return size;
}

static RPC_STATUS rpcrt4_ncacn_np_parse_top_of_tower(const unsigned char *tower_data,
                                                     size_t tower_size,
                                                     char **networkaddr,
                                                     char **endpoint)
{
    const twr_empty_floor_t *smb_floor = (const twr_empty_floor_t *)tower_data;
    const twr_empty_floor_t *nb_floor;

    TRACE("(%p, %d, %p, %p)\n", tower_data, (int)tower_size, networkaddr, endpoint);

    if (tower_size < sizeof(*smb_floor))
        return EPT_S_NOT_REGISTERED;

    tower_data += sizeof(*smb_floor);
    tower_size -= sizeof(*smb_floor);

    if ((smb_floor->count_lhs != sizeof(smb_floor->protid)) ||
        (smb_floor->protid != EPM_PROTOCOL_SMB) ||
        (smb_floor->count_rhs < 1) ||
        (smb_floor->count_rhs > tower_size) ||
        (tower_data[smb_floor->count_rhs - 1] != '\0'))
        return EPT_S_NOT_REGISTERED;

    if (endpoint)
    {
        *endpoint = I_RpcAllocate(smb_floor->count_rhs);
        if (!*endpoint)
            return RPC_S_OUT_OF_RESOURCES;
        memcpy(*endpoint, tower_data, smb_floor->count_rhs);
    }
    tower_data += smb_floor->count_rhs;
    tower_size -= smb_floor->count_rhs;

    if (tower_size < sizeof(*nb_floor))
        goto refused;

    nb_floor = (const twr_empty_floor_t *)tower_data;

    tower_data += sizeof(*nb_floor);
    tower_size -= sizeof(*nb_floor);

    if ((nb_floor->count_lhs != sizeof(nb_floor->protid)) ||
        (nb_floor->protid != EPM_PROTOCOL_NETBIOS) ||
        (nb_floor->count_rhs < 1) ||
        (nb_floor->count_rhs > tower_size) ||
        (tower_data[nb_floor->count_rhs - 1] != '\0'))
        goto refused;

    if (networkaddr)
    {
        *networkaddr = I_RpcAllocate(nb_floor->count_rhs);
        if (!*networkaddr)
        {
            if (endpoint)
            {
                I_RpcFree(*endpoint);
                *endpoint = NULL;
            }
            return RPC_S_OUT_OF_RESOURCES;
        }
        memcpy(*networkaddr, tower_data, nb_floor->count_rhs);
    }

    return RPC_S_OK;

refused:
    if (endpoint)
    {
        I_RpcFree(*endpoint);
        *endpoint = NULL;
    }
    return EPT_S_NOT_REGISTERED;
}

/* Is the client end of the server's pipe still open? */
static BOOL rpcrt4_conn_np_client_connected(RpcConnection_np *npc)
{
    FILE_PIPE_LOCAL_INFORMATION info;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    status = NtQueryInformationFile(npc->pipe, &io, &info, sizeof(info), FilePipeLocalInformation);
    if (status)
    {
        WARN("the pipe state cannot be read: %#lx\n", status);
        return FALSE;
    }
    return info.NamedPipeState == FILE_PIPE_CONNECTED_STATE;
}

static RPC_STATUS rpcrt4_conn_np_impersonate_client(RpcConnection *conn)
{
    RpcConnection_np *npc = (RpcConnection_np *)conn;
    BOOL ret;

    TRACE("(%p)\n", conn);

    if (conn->AuthInfo && SecIsValidHandle(&conn->ctx))
        return RPCRT4_default_impersonate_client(conn);

    ret = ImpersonateNamedPipeClient(npc->pipe);
    if (!ret)
    {
        /* Any failure means the thread did not get the client's token, so
         * the caller must not be told it is impersonating. */
        WARN("ImpersonateNamedPipeClient failed with error %lu\n", GetLastError());
        return RPC_S_NO_CONTEXT_AVAILABLE;
    }

    /* The pipe keeps the client's context after the client has closed its end; a client that has gone cannot be
     * impersonated any more: as on Windows (10.0.19045), RPC_S_NO_CONTEXT_AVAILABLE and no token on the thread.
     * Checked after the impersonation, so a client that goes in between is not missed. If the token cannot be
     * cleared, the thread is left on the anonymous token rather than on the gone client's one */
    if (!rpcrt4_conn_np_client_connected(npc))
    {
        WARN("the client of the pipe has gone\n");
        if (!SetThreadToken(NULL, NULL) && !SetThreadToken(NULL, NULL))
        {
            ERR("could not clear the thread token: %lu\n", GetLastError());
            if (!ImpersonateAnonymousToken(GetCurrentThread()))
                ERR("the thread could not be left anonymous either: %lu\n", GetLastError());
        }
        return RPC_S_NO_CONTEXT_AVAILABLE;
    }
    return RPC_S_OK;
}

static RPC_STATUS rpcrt4_conn_np_revert_to_self(RpcConnection *conn)
{
    BOOL ret;

    TRACE("(%p)\n", conn);

    if (conn->AuthInfo && SecIsValidHandle(&conn->ctx))
        return RPCRT4_default_revert_to_self(conn);

    ret = RevertToSelf();
    if (!ret)
    {
        WARN("RevertToSelf failed with error %lu\n", GetLastError());
        return RPC_S_NO_CONTEXT_AVAILABLE;
    }
    return RPC_S_OK;
}

typedef struct _RpcServerProtseq_np
{
    RpcServerProtseq common;
    HANDLE mgr_event;
#ifdef __REACTOS__
    BOOL retry;     /* the last wait array lacked a listener whose next pipe instance could not be made: look again soon */
#endif
} RpcServerProtseq_np;

static RpcServerProtseq *rpcrt4_protseq_np_alloc(void)
{
    RpcServerProtseq_np *ps = calloc(1, sizeof(*ps));
    if (ps)
        ps->mgr_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    return &ps->common;
}

static void rpcrt4_protseq_np_signal_state_changed(RpcServerProtseq *protseq)
{
    RpcServerProtseq_np *npps = CONTAINING_RECORD(protseq, RpcServerProtseq_np, common);
    SetEvent(npps->mgr_event);
}

static void *rpcrt4_protseq_np_get_wait_array(RpcServerProtseq *protseq, void *prev_array, unsigned int *count)
{
    HANDLE *objs = prev_array;
    RpcConnection_np *conn;
    RpcServerProtseq_np *npps = CONTAINING_RECORD(protseq, RpcServerProtseq_np, common);

    EnterCriticalSection(&protseq->cs);

#ifdef __REACTOS__
    npps->retry = FALSE;
#endif
    /* open and count connections */
    *count = 1;
    LIST_FOR_EACH_ENTRY(conn, &protseq->listeners, RpcConnection_np, common.protseq_entry)
    {
        if (!conn->pipe && rpcrt4_conn_create_pipe(&conn->common, FALSE) != RPC_S_OK)
        {
#ifdef __REACTOS__
            /* nothing else wakes the wait for this endpoint: the wait ends by itself to make the instance again */
            npps->retry = TRUE;
#endif
            continue;
        }
        if (!conn->listen_event)
        {
            NTSTATUS status;
            HANDLE event;

            event = get_np_event(conn);
            if (!event)
                continue;

            status = NtFsControlFile(conn->pipe, event, NULL, NULL, &conn->io_status, FSCTL_PIPE_LISTEN, NULL, 0, NULL, 0);
            switch (status)
            {
            case STATUS_SUCCESS:
            case STATUS_PIPE_CONNECTED:
                conn->io_status.Status = status;
                SetEvent(event);
                break;
            case STATUS_PENDING:
                break;
            default:
#ifdef __REACTOS__
                /* A client that opened the new instance and closed it again before the listen leaves the instance
                 * closing (STATUS_PIPE_CLOSING): disconnect it and listen again, as a pipe server does after
                 * ConnectNamedPipe fails with ERROR_NO_DATA. Without that the endpoint takes no client any more */
                if (status == STATUS_PIPE_CLOSING || status == STATUS_PIPE_BROKEN)
                {
                    IO_STATUS_BLOCK disconnect_io;

                    NtFsControlFile(conn->pipe, NULL, NULL, NULL, &disconnect_io, FSCTL_PIPE_DISCONNECT, NULL, 0, NULL, 0);
                    status = NtFsControlFile(conn->pipe, event, NULL, NULL, &conn->io_status, FSCTL_PIPE_LISTEN, NULL, 0, NULL, 0);
                    if (status == STATUS_PENDING)
                        break;
                    if (status == STATUS_SUCCESS || status == STATUS_PIPE_CONNECTED)
                    {
                        conn->io_status.Status = status;
                        SetEvent(event);
                        break;
                    }
                }
#endif
                ERR("pipe listen error %lx\n", status);
#ifdef __REACTOS__
                /* Any other failure: the instance is done with; the next round makes another */
                release_np_event(conn, event);
                CloseHandle(conn->pipe);
                conn->pipe = NULL;
                npps->retry = TRUE;
#endif
                continue;
            }

            conn->listen_event = event;
        }
        (*count)++;
    }

    /* make array of connections */
    objs = realloc(objs, *count * sizeof(HANDLE));
    if (!objs)
    {
        ERR("couldn't allocate objs\n");
        LeaveCriticalSection(&protseq->cs);
        return NULL;
    }

    objs[0] = npps->mgr_event;
    *count = 1;
    LIST_FOR_EACH_ENTRY(conn, &protseq->listeners, RpcConnection_np, common.protseq_entry)
    {
        if (conn->listen_event)
            objs[(*count)++] = conn->listen_event;
    }
    LeaveCriticalSection(&protseq->cs);
    return objs;
}

static void rpcrt4_protseq_np_free_wait_array(RpcServerProtseq *protseq, void *array)
{
    free(array);
}

static int rpcrt4_protseq_np_wait_for_new_connection(RpcServerProtseq *protseq, unsigned int count, void *wait_array)
{
    HANDLE b_handle;
    HANDLE *objs = wait_array;
    DWORD res;
    RpcConnection *cconn = NULL;
    RpcConnection_np *conn;
#ifdef __REACTOS__
    RpcServerProtseq_np *npps = CONTAINING_RECORD(protseq, RpcServerProtseq_np, common);
#endif

    if (!objs)
        return -1;

    do
    {
        /* an alertable wait isn't strictly necessary, but due to our
         * overlapped I/O implementation in Wine we need to free some memory
         * by the file user APC being called, even if no completion routine was
         * specified at the time of starting the async operation */
#ifdef __REACTOS__
        res = WaitForMultipleObjectsEx(count, objs, FALSE, npps->retry ? 1000 : INFINITE, TRUE);
#else
        res = WaitForMultipleObjectsEx(count, objs, FALSE, INFINITE, TRUE);
#endif
    } while (res == WAIT_IO_COMPLETION);

#ifdef __REACTOS__
    /* An endpoint without its next instance: the caller makes the wait array again (a positive result is not a state change) */
    if (res == WAIT_TIMEOUT)
        return 1;
#endif

    if (res == WAIT_OBJECT_0)
        return 0;
    else if (res == WAIT_FAILED)
    {
        ERR("wait failed with error %ld\n", GetLastError());
        return -1;
    }
    else
    {
        b_handle = objs[res - WAIT_OBJECT_0];
        /* find which connection got a RPC */
        EnterCriticalSection(&protseq->cs);
        LIST_FOR_EACH_ENTRY(conn, &protseq->listeners, RpcConnection_np, common.protseq_entry)
        {
            if (b_handle == conn->listen_event)
            {
                release_np_event(conn, conn->listen_event);
                conn->listen_event = NULL;
                if (conn->io_status.Status == STATUS_SUCCESS || conn->io_status.Status == STATUS_PIPE_CONNECTED)
                    cconn = rpcrt4_spawn_connection(&conn->common);
                else
                    ERR("listen failed %lx\n", conn->io_status.Status);
#ifdef __REACTOS__
                if (!cconn)
                {
                    /* A listen that ended without a client, or a client no connection could be made for: this instance
                     * is done with, the next round makes another. Not the end of the server */
                    CloseHandle(conn->pipe);
                    conn->pipe = NULL;
                    LeaveCriticalSection(&protseq->cs);
                    return 1;
                }
#endif
                break;
            }
        }
        LeaveCriticalSection(&protseq->cs);
        if (!cconn)
        {
            ERR("failed to locate connection for handle %p\n", b_handle);
            return -1;
        }
        RPCRT4_new_client(cconn);
        return 1;
    }
}

static size_t rpcrt4_ncalrpc_get_top_of_tower(unsigned char *tower_data,
                                              const char *networkaddr,
                                              const char *endpoint)
{
    twr_empty_floor_t *pipe_floor;
    size_t size;
    size_t endpoint_size;

    TRACE("(%p, %s, %s)\n", tower_data, networkaddr, endpoint);

    endpoint_size = strlen(endpoint) + 1;
    size = sizeof(*pipe_floor) + endpoint_size;

    if (!tower_data)
        return size;

    pipe_floor = (twr_empty_floor_t *)tower_data;

    tower_data += sizeof(*pipe_floor);

    pipe_floor->count_lhs = sizeof(pipe_floor->protid);
    pipe_floor->protid = EPM_PROTOCOL_PIPE;
    pipe_floor->count_rhs = endpoint_size;

    memcpy(tower_data, endpoint, endpoint_size);

    return size;
}

static RPC_STATUS rpcrt4_ncalrpc_parse_top_of_tower(const unsigned char *tower_data,
                                                    size_t tower_size,
                                                    char **networkaddr,
                                                    char **endpoint)
{
    const twr_empty_floor_t *pipe_floor = (const twr_empty_floor_t *)tower_data;

    TRACE("(%p, %d, %p, %p)\n", tower_data, (int)tower_size, networkaddr, endpoint);

    if (tower_size < sizeof(*pipe_floor))
        return EPT_S_NOT_REGISTERED;

    tower_data += sizeof(*pipe_floor);
    tower_size -= sizeof(*pipe_floor);

    if ((pipe_floor->count_lhs != sizeof(pipe_floor->protid)) ||
        (pipe_floor->protid != EPM_PROTOCOL_PIPE) ||
        (pipe_floor->count_rhs < 1) ||
        (pipe_floor->count_rhs > tower_size) ||
        (tower_data[pipe_floor->count_rhs - 1] != '\0'))
        return EPT_S_NOT_REGISTERED;

    if (networkaddr)
        *networkaddr = NULL;

    if (endpoint)
    {
        *endpoint = I_RpcAllocate(pipe_floor->count_rhs);
        if (!*endpoint)
            return RPC_S_OUT_OF_RESOURCES;
        memcpy(*endpoint, tower_data, pipe_floor->count_rhs);
    }

    return RPC_S_OK;
}

static BOOL rpcrt4_ncalrpc_is_authorized(RpcConnection *conn)
{
    return FALSE;
}

static RPC_STATUS rpcrt4_ncalrpc_authorize(RpcConnection *conn, BOOL first_time,
                                           unsigned char *in_buffer,
                                           unsigned int in_size,
                                           unsigned char *out_buffer,
                                           unsigned int *out_size)
{
    /* since this protocol is local to the machine there is no need to
     * authenticate the caller */
    *out_size = 0;
    return RPC_S_OK;
}

static RPC_STATUS rpcrt4_ncalrpc_secure_packet(RpcConnection *conn,
    enum secure_packet_direction dir,
    RpcPktHdr *hdr, unsigned int hdr_size,
    unsigned char *stub_data, unsigned int stub_data_size,
    RpcAuthVerifier *auth_hdr,
    unsigned char *auth_value, unsigned int auth_value_size)
{
    /* since this protocol is local to the machine there is no need to secure
     * the packet */
    return RPC_S_OK;
}

static RPC_STATUS rpcrt4_ncalrpc_inquire_auth_client(
    RpcConnection *conn, RPC_AUTHZ_HANDLE *privs, RPC_WSTR *server_princ_name,
    ULONG *authn_level, ULONG *authn_svc, ULONG *authz_svc, ULONG flags)
{
    TRACE("(%p, %p, %p, %p, %p, %p, 0x%lx)\n", conn, privs,
          server_princ_name, authn_level, authn_svc, authz_svc, flags);

    if (privs)
    {
        FIXME("privs not implemented\n");
        *privs = NULL;
    }
    if (server_princ_name)
    {
        FIXME("server_princ_name not implemented\n");
        *server_princ_name = NULL;
    }
    if (authn_level) *authn_level = RPC_C_AUTHN_LEVEL_PKT_PRIVACY;
    if (authn_svc) *authn_svc = RPC_C_AUTHN_WINNT;
    if (authz_svc)
    {
        FIXME("authorization service not implemented\n");
        *authz_svc = RPC_C_AUTHZ_NONE;
    }
    if (flags)
        FIXME("flags 0x%lx not implemented\n", flags);

    return RPC_S_OK;
}

static RPC_STATUS rpcrt4_ncalrpc_inquire_client_pid(RpcConnection *conn, ULONG *pid)
{
    RpcConnection_np *connection = (RpcConnection_np *)conn;

    return GetNamedPipeClientProcessId(connection->pipe, pid) ? RPC_S_OK : RPC_S_INVALID_BINDING;
}

WINBASEAPI BOOL WINAPI GetNamedPipeClientComputerNameW(HANDLE, LPWSTR, ULONG);

/*
 * Whether the client end of the server's pipe CONN (ncalrpc or ncacn_np) was opened on this machine, and then the id
 * of the process that opened it. A pipe has a client computer name only when the client end was opened on behalf of
 * another machine; for a client opened here that call fails with ERROR_PIPE_LOCAL. Everything else is "not known to
 * be local", with no process id. The id is the process that OPENED the client end: it identifies nothing once that
 * process has exited, and a handle passed to another process keeps the opener's id.
 *
 * "Local" rests on npfs answering STATUS_NOT_FOUND to the computer name query only when the client end has no session
 * record (kernel32 turns any STATUS_NOT_FOUND into ERROR_PIPE_LOCAL). The same status is also given when the end has
 * no client process id, when it is the listening or the disconnected end, and for an attribute npfs does not know.
 * None of those can occur on the server's call path: the pipe is connected, so the client end was opened and has its
 * process id, and the attribute name is the one this build's npfs implements. Any other failure, in particular a
 * disconnected pipe (ERROR_PIPE_NOT_CONNECTED) or an invalid handle, is "not local".
 */
RPC_STATUS rpcrt4_conn_np_client_locality(RpcConnection *conn, BOOL *local, ULONG *pid)
{
    RpcConnection_np *npc = (RpcConnection_np *)conn;
    WCHAR name[17];

    *local = FALSE;
    *pid = 0;
    if (GetNamedPipeClientComputerNameW(npc->pipe, name, sizeof(name)) || GetLastError() != ERROR_PIPE_LOCAL)
        return RPC_S_OK;
    *local = TRUE;
    if (!GetNamedPipeClientProcessId(npc->pipe, pid)) *pid = 0;
    return RPC_S_OK;
}

/*
 * Opens the calling thread's token. The access check runs first under the thread's own token (the identity it is
 * running as), then, if that is refused, under the process's token: a server less privileged than its client can then
 * still open the client's token, and an identification-level token, which cannot be used for the check, is still
 * opened. A thread without a token (ERROR_NO_TOKEN) and an anonymous one (ERROR_CANT_OPEN_ANONYMOUS) are reported as
 * such; nothing else is opened in their place.
 */
static BOOL rpcrt4_open_thread_token(DWORD access, HANDLE *token)
{
    DWORD error;

    if (OpenThreadToken(GetCurrentThread(), access, FALSE, token)) return TRUE;
    error = GetLastError();
    if (error == ERROR_NO_TOKEN || error == ERROR_CANT_OPEN_ANONYMOUS) return FALSE;
    return OpenThreadToken(GetCurrentThread(), access, TRUE, token);
}

/* The query of rpcrt4_conn_np_client_principal, run on a worker thread: everything it uses is the job's */
struct np_client_name
{
    HANDLE pipe;    /* a duplicate of the server's pipe handle */
    WCHAR name[256], domain[256];
};

static void rpcrt4_np_client_name_cleanup(void *arg)
{
    struct np_client_name *query = arg;

    if (query->pipe) CloseHandle(query->pipe);
}

static RPC_STATUS rpcrt4_np_client_name_work(void *arg)
{
    static SID_IDENTIFIER_AUTHORITY nt_authority = {SECURITY_NT_AUTHORITY};
    struct np_client_name *query = arg;
    DWORD name_len = ARRAY_SIZE(query->name), domain_len = ARRAY_SIZE(query->domain), size, error = ERROR_SUCCESS;
    SID_NAME_USE use;
    HANDLE token;
    PSID sid = NULL;
    union
    {
        TOKEN_USER user;
        BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } info;
    BYTE sid_buffer[SECURITY_MAX_SID_SIZE];

    if (!ImpersonateNamedPipeClient(query->pipe))
    {
        error = GetLastError();
        WARN("ImpersonateNamedPipeClient failed with error %lu\n", error);
        return error != ERROR_SUCCESS ? error : RPC_S_NO_CONTEXT_AVAILABLE;
    }
    if (rpcrt4_open_thread_token(TOKEN_QUERY, &token))
    {
        if (GetTokenInformation(token, TokenUser, &info, sizeof(info), &size) &&
            CopySid(sizeof(sid_buffer), sid_buffer, info.user.User.Sid))
            sid = sid_buffer;
        else
            error = GetLastError();
        CloseHandle(token);
    }
    else if (GetLastError() == ERROR_CANT_OPEN_ANONYMOUS)
    {
        /* the client opened the pipe at the anonymous impersonation level */
        if (InitializeSid(sid_buffer, &nt_authority, 1))
        {
            *GetSidSubAuthority(sid_buffer, 0) = SECURITY_ANONYMOUS_LOGON_RID;
            sid = sid_buffer;
        }
        else
            error = GetLastError();
    }
    else
        error = GetLastError();

    /* the account is looked up under the process's own identity (the worker started with no thread token) */
    if (!SetThreadToken(NULL, NULL))
    {
        error = GetLastError();
        ERR("SetThreadToken failed with %lu\n", error);
        sid = NULL;
    }
    else if (sid && !LookupAccountSidW(NULL, sid, query->name, &name_len, query->domain, &domain_len, &use))
    {
        error = GetLastError();
        WARN("LookupAccountSidW failed with %lu\n", error);
        sid = NULL;
    }
    if (!sid) return error != ERROR_SUCCESS ? error : RPC_S_NO_CONTEXT_AVAILABLE;
    return RPC_S_OK;
}

/*
 * The user at the client end of the server's ncalrpc pipe CONN, "DOMAIN\user" (*PRINCIPAL, malloc'd), read from the
 * token the pipe gives its server. A client that opened the pipe at the anonymous impersonation level is ANONYMOUS
 * LOGON. The query runs on a worker thread (rpcrt4_run_on_worker): the calling thread's token, whatever it is (none,
 * the client's, another one), is not touched, so a server routine that impersonates its client still does so after
 * the query. The account name is looked up under the process's own identity, not under the client's token, which may
 * be an identification-level one. Fails (and *PRINCIPAL is NULL) when the client cannot be impersonated, its token not
 * read, its SID not mapped to a name (ERROR_NONE_MAPPED), or the worker cannot run.
 */
RPC_STATUS rpcrt4_conn_np_client_principal(RpcConnection *conn, WCHAR **principal)
{
    struct rpcrt4_worker_job *job;
    struct np_client_name *query;
    RPC_STATUS status;

    *principal = NULL;
    job = rpcrt4_worker_job_alloc(rpcrt4_np_client_name_work, rpcrt4_np_client_name_cleanup, sizeof(*query));
    if (!job) return RPC_S_OUT_OF_MEMORY;
    query = rpcrt4_worker_context(job);
    /* the same pipe for the impersonation; the worker does not use the connection, which the caller may free */
    if (!DuplicateHandle(GetCurrentProcess(), ((RpcConnection_np *)conn)->pipe, GetCurrentProcess(), &query->pipe, 0,
                         FALSE, DUPLICATE_SAME_ACCESS))
    {
        status = GetLastError();
        query->pipe = NULL;
        WARN("the pipe handle cannot be duplicated: %lu\n", status);
        rpcrt4_worker_job_done(job);
        return status != RPC_S_OK ? status : RPC_S_NO_CONTEXT_AVAILABLE;
    }
    status = rpcrt4_run_on_worker(job);
    if (status == RPC_S_OK)
    {
        *principal = malloc((lstrlenW(query->domain) + 1 + lstrlenW(query->name) + 1) * sizeof(WCHAR));
        if (*principal)
        {
            lstrcpyW(*principal, query->domain);
            lstrcatW(*principal, L"\\");
            lstrcatW(*principal, query->name);
        }
        else
            status = RPC_S_OUT_OF_MEMORY;
    }
    rpcrt4_worker_job_done(job);
    return status;
}

/**** ncacn_ip_tcp support ****/

static size_t rpcrt4_ip_tcp_get_top_of_tower(unsigned char *tower_data,
                                             const char *networkaddr,
                                             unsigned char tcp_protid,
                                             const char *endpoint)
{
    twr_tcp_floor_t *tcp_floor;
    twr_ipv4_floor_t *ipv4_floor;
    struct addrinfo *ai;
    struct addrinfo hints;
    int ret;
    size_t size = sizeof(*tcp_floor) + sizeof(*ipv4_floor);

    TRACE("(%p, %s, %s)\n", tower_data, networkaddr, endpoint);

    if (!tower_data)
        return size;

    tcp_floor = (twr_tcp_floor_t *)tower_data;
    tower_data += sizeof(*tcp_floor);

    ipv4_floor = (twr_ipv4_floor_t *)tower_data;

    tcp_floor->count_lhs = sizeof(tcp_floor->protid);
    tcp_floor->protid = tcp_protid;
    tcp_floor->count_rhs = sizeof(tcp_floor->port);

    ipv4_floor->count_lhs = sizeof(ipv4_floor->protid);
    ipv4_floor->protid = EPM_PROTOCOL_IP;
    ipv4_floor->count_rhs = sizeof(ipv4_floor->ipv4addr);

    hints.ai_flags          = AI_NUMERICHOST;
    /* FIXME: only support IPv4 at the moment. how is IPv6 represented by the EPM? */
    hints.ai_family         = PF_INET;
    hints.ai_socktype       = SOCK_STREAM;
    hints.ai_protocol       = IPPROTO_TCP;
    hints.ai_addrlen        = 0;
    hints.ai_addr           = NULL;
    hints.ai_canonname      = NULL;
    hints.ai_next           = NULL;

#ifdef __REACTOS__
    static BOOL wsa_inited;
    if (!wsa_inited)
    {
        WSADATA wsadata;
        WSAStartup(MAKEWORD(2, 2), &wsadata);
        /* Note: WSAStartup can be called more than once so we don't bother with
         * making accesses to wsa_inited thread-safe */
        wsa_inited = TRUE;
    }
#endif

    ret = getaddrinfo(networkaddr, endpoint, &hints, &ai);
    if (ret)
    {
        ret = getaddrinfo("0.0.0.0", endpoint, &hints, &ai);
        if (ret)
        {
            ERR("getaddrinfo failed, error %u\n", WSAGetLastError());
            return 0;
        }
    }

    if (ai->ai_family == PF_INET)
    {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)ai->ai_addr;
        tcp_floor->port = sin->sin_port;
        ipv4_floor->ipv4addr = sin->sin_addr.s_addr;
    }
    else
    {
        ERR("unexpected protocol family %d\n", ai->ai_family);
        freeaddrinfo(ai);
        return 0;
    }

    freeaddrinfo(ai);

    return size;
}

static RPC_STATUS rpcrt4_ip_tcp_parse_top_of_tower(const unsigned char *tower_data,
                                                   size_t tower_size,
                                                   char **networkaddr,
                                                   unsigned char tcp_protid,
                                                   char **endpoint)
{
    const twr_tcp_floor_t *tcp_floor = (const twr_tcp_floor_t *)tower_data;
    const twr_ipv4_floor_t *ipv4_floor;
    struct in_addr in_addr;

    TRACE("(%p, %d, %p, %p)\n", tower_data, (int)tower_size, networkaddr, endpoint);

    if (tower_size < sizeof(*tcp_floor))
        return EPT_S_NOT_REGISTERED;

    tower_data += sizeof(*tcp_floor);
    tower_size -= sizeof(*tcp_floor);

    if (tower_size < sizeof(*ipv4_floor))
        return EPT_S_NOT_REGISTERED;

    ipv4_floor = (const twr_ipv4_floor_t *)tower_data;

    if ((tcp_floor->count_lhs != sizeof(tcp_floor->protid)) ||
        (tcp_floor->protid != tcp_protid) ||
        (tcp_floor->count_rhs != sizeof(tcp_floor->port)) ||
        (ipv4_floor->count_lhs != sizeof(ipv4_floor->protid)) ||
        (ipv4_floor->protid != EPM_PROTOCOL_IP) ||
        (ipv4_floor->count_rhs != sizeof(ipv4_floor->ipv4addr)))
        return EPT_S_NOT_REGISTERED;

    if (endpoint)
    {
        *endpoint = I_RpcAllocate(6 /* sizeof("65535") + 1 */);
        if (!*endpoint)
            return RPC_S_OUT_OF_RESOURCES;
        sprintf(*endpoint, "%u", ntohs(tcp_floor->port));
    }

    if (networkaddr)
    {
        *networkaddr = I_RpcAllocate(INET_ADDRSTRLEN);
        if (!*networkaddr)
        {
            if (endpoint)
            {
                I_RpcFree(*endpoint);
                *endpoint = NULL;
            }
            return RPC_S_OUT_OF_RESOURCES;
        }
        in_addr.s_addr = ipv4_floor->ipv4addr;
        if (!inet_ntop(AF_INET, &in_addr, *networkaddr, INET_ADDRSTRLEN))
        {
            ERR("inet_ntop: %u\n", WSAGetLastError());
            I_RpcFree(*networkaddr);
            *networkaddr = NULL;
            if (endpoint)
            {
                I_RpcFree(*endpoint);
                *endpoint = NULL;
            }
            return EPT_S_NOT_REGISTERED;
        }
    }

    return RPC_S_OK;
}

typedef struct _RpcConnection_tcp
{
  RpcConnection common;
  int sock;
  HANDLE sock_event;
  HANDLE cancel_event;
  BOOL peer_local; /* server side: the client's address is a loopback address or one of this host's */
} RpcConnection_tcp;

static BOOL rpcrt4_sock_wait_init(RpcConnection_tcp *tcpc)
{
  static BOOL wsa_inited;
  if (!wsa_inited)
  {
    WSADATA wsadata;
    WSAStartup(MAKEWORD(2, 2), &wsadata);
    /* Note: WSAStartup can be called more than once so we don't bother with
     * making accesses to wsa_inited thread-safe */
    wsa_inited = TRUE;
  }
  tcpc->sock_event = CreateEventW(NULL, FALSE, FALSE, NULL);
  tcpc->cancel_event = CreateEventW(NULL, FALSE, FALSE, NULL);
  if (!tcpc->sock_event || !tcpc->cancel_event)
  {
    ERR("event creation failed\n");
    if (tcpc->sock_event) CloseHandle(tcpc->sock_event);
    if (tcpc->cancel_event) CloseHandle(tcpc->cancel_event);
    return FALSE;
  }
  return TRUE;
}

static BOOL rpcrt4_sock_wait_for_recv(RpcConnection_tcp *tcpc)
{
  HANDLE wait_handles[2];
  DWORD res;
  if (WSAEventSelect(tcpc->sock, tcpc->sock_event, FD_READ | FD_CLOSE) == SOCKET_ERROR)
  {
    ERR("WSAEventSelect() failed with error %d\n", WSAGetLastError());
    return FALSE;
  }
  wait_handles[0] = tcpc->sock_event;
  wait_handles[1] = tcpc->cancel_event;
  res = WaitForMultipleObjects(2, wait_handles, FALSE, INFINITE);
  switch (res)
  {
  case WAIT_OBJECT_0:
    return TRUE;
  case WAIT_OBJECT_0 + 1:
    return FALSE;
  default:
    ERR("WaitForMultipleObjects() failed with error %ld\n", GetLastError());
    return FALSE;
  }
}

static BOOL rpcrt4_sock_wait_for_send(RpcConnection_tcp *tcpc)
{
  DWORD res;
  if (WSAEventSelect(tcpc->sock, tcpc->sock_event, FD_WRITE | FD_CLOSE) == SOCKET_ERROR)
  {
    ERR("WSAEventSelect() failed with error %d\n", WSAGetLastError());
    return FALSE;
  }
  res = WaitForSingleObject(tcpc->sock_event, INFINITE);
  switch (res)
  {
  case WAIT_OBJECT_0:
    return TRUE;
  default:
    ERR("WaitForMultipleObjects() failed with error %ld\n", GetLastError());
    return FALSE;
  }
}

static RpcConnection *rpcrt4_conn_tcp_alloc(void)
{
  RpcConnection_tcp *tcpc;
  tcpc = calloc(1, sizeof(RpcConnection_tcp));
  if (tcpc == NULL)
    return NULL;
  tcpc->sock = -1;
  if (!rpcrt4_sock_wait_init(tcpc))
  {
    free(tcpc);
    return NULL;
  }
  return &tcpc->common;
}

static RPC_STATUS rpcrt4_ncacn_ip_tcp_open(RpcConnection* Connection)
{
  RpcConnection_tcp *tcpc = (RpcConnection_tcp *) Connection;
  int sock;
  int ret;
  struct addrinfo *ai;
  struct addrinfo *ai_cur;
  struct addrinfo hints;

  TRACE("(%s, %s)\n", Connection->NetworkAddr, Connection->Endpoint);

  if (tcpc->sock != -1)
    return RPC_S_OK;

  hints.ai_flags          = 0;
  hints.ai_family         = PF_UNSPEC;
  hints.ai_socktype       = SOCK_STREAM;
  hints.ai_protocol       = IPPROTO_TCP;
  hints.ai_addrlen        = 0;
  hints.ai_addr           = NULL;
  hints.ai_canonname      = NULL;
  hints.ai_next           = NULL;

  ret = getaddrinfo(Connection->NetworkAddr, Connection->Endpoint, &hints, &ai);
  if (ret)
  {
    ERR("getaddrinfo for %s:%s failed, error %u\n", Connection->NetworkAddr,
            Connection->Endpoint, WSAGetLastError());
    return RPC_S_SERVER_UNAVAILABLE;
  }

  for (ai_cur = ai; ai_cur; ai_cur = ai_cur->ai_next)
  {
    int val;
    u_long nonblocking;

    if (ai_cur->ai_family != AF_INET && ai_cur->ai_family != AF_INET6)
    {
      TRACE("skipping non-IP/IPv6 address family\n");
      continue;
    }

    if (TRACE_ON(rpc))
    {
      char host[256];
      char service[256];
      getnameinfo(ai_cur->ai_addr, ai_cur->ai_addrlen,
        host, sizeof(host), service, sizeof(service),
        NI_NUMERICHOST | NI_NUMERICSERV);
      TRACE("trying %s:%s\n", host, service);
    }

    sock = socket(ai_cur->ai_family, ai_cur->ai_socktype, ai_cur->ai_protocol);
    if (sock == -1)
    {
      WARN("socket() failed: %u\n", WSAGetLastError());
      continue;
    }

    if (0>connect(sock, ai_cur->ai_addr, ai_cur->ai_addrlen))
    {
      WARN("connect() failed: %u\n", WSAGetLastError());
      closesocket(sock);
      continue;
    }

    /* RPC depends on having minimal latency so disable the Nagle algorithm */
    val = 1;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (char *)&val, sizeof(val));
    nonblocking = 1;
    ioctlsocket(sock, FIONBIO, &nonblocking);

    tcpc->sock = sock;

    freeaddrinfo(ai);
    TRACE("connected\n");
    return RPC_S_OK;
  }

  freeaddrinfo(ai);
  ERR("couldn't connect to %s:%s\n", Connection->NetworkAddr, Connection->Endpoint);
  return RPC_S_SERVER_UNAVAILABLE;
}

static RPC_STATUS rpcrt4_protseq_ncacn_ip_tcp_open_endpoint(RpcServerProtseq *protseq, const char *endpoint, const void *descriptor)
{
    RPC_STATUS status = RPC_S_CANT_CREATE_ENDPOINT;
    int sock;
    int ret;
    struct addrinfo *ai;
    struct addrinfo *ai_cur;
    struct addrinfo hints;
    unsigned int listeners = 0;
    BOOL in_use = FALSE;
    char port_service[NI_MAXSERV] = "";

    TRACE("(%p, %s)\n", protseq, endpoint);

    hints.ai_flags          = AI_PASSIVE /* for non-localhost addresses */;
    hints.ai_family         = PF_UNSPEC;
    hints.ai_socktype       = SOCK_STREAM;
    hints.ai_protocol       = IPPROTO_TCP;
    hints.ai_addrlen        = 0;
    hints.ai_addr           = NULL;
    hints.ai_canonname      = NULL;
    hints.ai_next           = NULL;

    ret = getaddrinfo(NULL, endpoint ? endpoint : "0", &hints, &ai);
    if (ret)
    {
        ERR("getaddrinfo for port %s failed, error %u\n", endpoint, WSAGetLastError());
        if ((ret == EAI_SERVICE) || (ret == EAI_NONAME))
            return RPC_S_INVALID_ENDPOINT_FORMAT;
        return RPC_S_CANT_CREATE_ENDPOINT;
    }

    for (ai_cur = ai; ai_cur; ai_cur = ai_cur->ai_next)
    {
        RpcConnection_tcp *tcpc;
        RPC_STATUS create_status;
        struct sockaddr_storage sa;
        socklen_t sa_len;
        char service[NI_MAXSERV];
        u_long nonblocking;

        if (ai_cur->ai_family != AF_INET && ai_cur->ai_family != AF_INET6)
        {
            TRACE("skipping non-IP/IPv6 address family\n");
            continue;
        }

        if (TRACE_ON(rpc))
        {
            char host[256];
            getnameinfo(ai_cur->ai_addr, ai_cur->ai_addrlen,
                        host, sizeof(host), service, sizeof(service),
                        NI_NUMERICHOST | NI_NUMERICSERV);
            TRACE("trying %s:%s\n", host, service);
        }

        sock = socket(ai_cur->ai_family, ai_cur->ai_socktype, ai_cur->ai_protocol);
        if (sock == -1)
        {
            WARN("socket() failed: %u\n", WSAGetLastError());
            if (!listeners)
                status = RPC_S_CANT_CREATE_ENDPOINT;
            continue;
        }

        /* an IPv6 socket serves only IPv6 clients (as on Windows): the IPv4 address of the list gets its own
         * listener, so that the two do not need a dual-stack socket */
        if (ai_cur->ai_family == AF_INET6)
        {
            DWORD v6only = 1;
            if (setsockopt(sock, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&v6only, sizeof(v6only)) == SOCKET_ERROR)
            {
                /* a dual-stack socket would take the IPv4 clients of the port too: leave this address out */
                WARN("IPV6_V6ONLY failed: %u\n", WSAGetLastError());
                closesocket(sock);
                if (!listeners)
                    status = RPC_S_CANT_CREATE_ENDPOINT;
                continue;
            }
        }

        /* a dynamic port is chosen once: the next listeners use it */
        if (listeners && port_service[0])
        {
            USHORT port = htons((USHORT)atoi(port_service));
            if (ai_cur->ai_family == AF_INET6)
                ((struct sockaddr_in6 *)ai_cur->ai_addr)->sin6_port = port;
            else
                ((struct sockaddr_in *)ai_cur->ai_addr)->sin_port = port;
        }

        ret = bind(sock, ai_cur->ai_addr, ai_cur->ai_addrlen);
        if (ret < 0)
        {
            int err = WSAGetLastError();

            WARN("bind failed: %u\n", err);
            closesocket(sock);
            if (err == WSAEADDRINUSE && endpoint)
                in_use = TRUE;
            if (!listeners)
            {
              if (err == WSAEADDRINUSE)
                status = RPC_S_DUPLICATE_ENDPOINT;
              else
                status = RPC_S_CANT_CREATE_ENDPOINT;
            }
            continue;
        }

        sa_len = sizeof(sa);
        if (getsockname(sock, (struct sockaddr *)&sa, &sa_len))
        {
            WARN("getsockname() failed: %u\n", WSAGetLastError());
            closesocket(sock);
            status = RPC_S_CANT_CREATE_ENDPOINT;
            continue;
        }

        ret = getnameinfo((struct sockaddr *)&sa, sa_len,
                          NULL, 0, service, sizeof(service),
                          NI_NUMERICSERV);
        if (ret)
        {
            WARN("getnameinfo failed, error %u\n", WSAGetLastError());
            closesocket(sock);
            status = RPC_S_CANT_CREATE_ENDPOINT;
            continue;
        }

        create_status = RPCRT4_CreateConnection((RpcConnection **)&tcpc, TRUE,
                                                protseq->Protseq, NULL,
                                                service, NULL, NULL, NULL, NULL);
        if (create_status != RPC_S_OK)
        {
            closesocket(sock);
            status = create_status;
            continue;
        }

        tcpc->sock = sock;
        ret = listen(sock, protseq->MaxCalls);
        if (ret < 0)
        {
            WARN("listen failed: %u\n", WSAGetLastError());
            RPCRT4_ReleaseConnection(&tcpc->common);
            status = RPC_S_OUT_OF_RESOURCES;
            continue;
        }
        /* need a non-blocking socket, otherwise accept() has a potential
         * race-condition (poll() says it is readable, connection drops,
         * and accept() blocks until the next connection comes...)
         */
        nonblocking = 1;
        ret = ioctlsocket(sock, FIONBIO, &nonblocking);
        if (ret < 0)
        {
            WARN("couldn't make socket non-blocking, error %d\n", ret);
            RPCRT4_ReleaseConnection(&tcpc->common);
            status = RPC_S_OUT_OF_RESOURCES;
            continue;
        }

        EnterCriticalSection(&protseq->cs);
        list_add_tail(&protseq->listeners, &tcpc->common.protseq_entry);
        tcpc->common.protseq = protseq;
        LeaveCriticalSection(&protseq->cs);

        if (!listeners)
            strcpy(port_service, service);
        listeners++;
        TRACE("listening on %s\n", endpoint);
    }

    freeaddrinfo(ai);
    if (listeners && in_use)
    {
        /* another socket holds the port the caller named for one address family: it would get the clients of that
         * family. Such an endpoint listens on every address or on none */
        RpcConnection *conn, *next;

        WARN("port %s is in use for one address family, the endpoint is not made\n", endpoint);
        EnterCriticalSection(&protseq->cs);
        LIST_FOR_EACH_ENTRY_SAFE(conn, next, &protseq->listeners, RpcConnection, protseq_entry)
        {
            if (conn->Endpoint && !strcmp(conn->Endpoint, port_service))
            {
                list_remove(&conn->protseq_entry);
                list_init(&conn->protseq_entry);
                conn->protseq = NULL;
                RPCRT4_ReleaseConnection(conn);
            }
        }
        LeaveCriticalSection(&protseq->cs);
        return RPC_S_DUPLICATE_ENDPOINT;
    }
    if (listeners)
        return RPC_S_OK;
    ERR("couldn't listen on port %s\n", endpoint);
    return status;
}

static RPC_STATUS rpcrt4_conn_tcp_handoff(RpcConnection *old_conn, RpcConnection *new_conn)
{
  int ret;
  struct sockaddr_storage address;
  socklen_t addrsize;
  RpcConnection_tcp *server = (RpcConnection_tcp*) old_conn;
  RpcConnection_tcp *client = (RpcConnection_tcp*) new_conn;
  u_long nonblocking;

  /* the peer of an IPv6 listener is a sockaddr_in6: a buffer of the IPv4 size makes accept() fail and leaves the
   * connection waiting in the listen queue for ever */
  addrsize = sizeof(address);
  ret = accept(server->sock, (struct sockaddr*) &address, &addrsize);
  if (ret < 0)
  {
    ERR("Failed to accept a TCP connection: error %d\n", WSAGetLastError());
    return RPC_S_OUT_OF_RESOURCES;
  }

  nonblocking = 1;
  ioctlsocket(ret, FIONBIO, &nonblocking);
  client->sock = ret;

  client->common.NetworkAddr = malloc(INET6_ADDRSTRLEN);
  ret = getnameinfo((struct sockaddr*)&address, addrsize, client->common.NetworkAddr, INET6_ADDRSTRLEN, NULL, 0, NI_NUMERICHOST);
  if (ret != 0)
  {
    ERR("Failed to retrieve the IP address, error %d\n", ret);
    return RPC_S_OUT_OF_RESOURCES;
  }

  /* the client is local when it comes from 127.0.0.0/8 or ::1, or from the address it connected to (our own) */
  client->peer_local = FALSE;
  if (address.ss_family == AF_INET)
  {
    struct sockaddr_in *peer = (struct sockaddr_in *)&address;
    struct sockaddr_in self;
    socklen_t selfsize = sizeof(self);

    if ((ntohl(peer->sin_addr.s_addr) >> 24) == 127)
      client->peer_local = TRUE;
    else if (!getsockname(client->sock, (struct sockaddr *)&self, &selfsize) && self.sin_family == AF_INET &&
             self.sin_addr.s_addr == peer->sin_addr.s_addr)
      client->peer_local = TRUE;
  }
  else if (address.ss_family == AF_INET6)
  {
    struct sockaddr_in6 *peer = (struct sockaddr_in6 *)&address;
    struct sockaddr_in6 self;
    socklen_t selfsize = sizeof(self);

    if (IN6_IS_ADDR_LOOPBACK(&peer->sin6_addr))
      client->peer_local = TRUE;
    else if (!getsockname(client->sock, (struct sockaddr *)&self, &selfsize) && self.sin6_family == AF_INET6 &&
             !memcmp(&self.sin6_addr, &peer->sin6_addr, sizeof(peer->sin6_addr)))
      client->peer_local = TRUE;
  }

  TRACE("Accepted a new TCP connection from %s (local %d)\n", client->common.NetworkAddr, client->peer_local);
  return RPC_S_OK;
}

static int rpcrt4_conn_tcp_read(RpcConnection *Connection,
                                void *buffer, unsigned int count)
{
  RpcConnection_tcp *tcpc = (RpcConnection_tcp *) Connection;
  int bytes_read = 0;
  while (bytes_read != count)
  {
    int r = recv(tcpc->sock, (char *)buffer + bytes_read, count - bytes_read, 0);
    if (!r)
      return -1;
    else if (r > 0)
      bytes_read += r;
    else if (WSAGetLastError() == WSAEINTR)
      continue;
    else if (WSAGetLastError() != WSAEWOULDBLOCK)
    {
      WARN("recv() failed: %u\n", WSAGetLastError());
      return -1;
    }
    else
    {
      if (!rpcrt4_sock_wait_for_recv(tcpc))
        return -1;
    }
  }
  TRACE("%d %p %u -> %d\n", tcpc->sock, buffer, count, bytes_read);
  return bytes_read;
}

static int rpcrt4_conn_tcp_write(RpcConnection *Connection,
                                 const void *buffer, unsigned int count)
{
  RpcConnection_tcp *tcpc = (RpcConnection_tcp *) Connection;
  int bytes_written = 0;
  while (bytes_written != count)
  {
    int r = send(tcpc->sock, (const char *)buffer + bytes_written, count - bytes_written, 0);
    if (r >= 0)
      bytes_written += r;
    else if (WSAGetLastError() == WSAEINTR)
      continue;
    else if (WSAGetLastError() != WSAEWOULDBLOCK)
      return -1;
    else
    {
      if (!rpcrt4_sock_wait_for_send(tcpc))
        return -1;
    }
  }
  TRACE("%d %p %u -> %d\n", tcpc->sock, buffer, count, bytes_written);
  return bytes_written;
}

static int rpcrt4_conn_tcp_close(RpcConnection *conn)
{
    RpcConnection_tcp *connection = (RpcConnection_tcp *) conn;

    TRACE("%d\n", connection->sock);

    if (connection->sock != -1)
        closesocket(connection->sock);
    connection->sock = -1;
    CloseHandle(connection->sock_event);
    CloseHandle(connection->cancel_event);
    return 0;
}

static void rpcrt4_conn_tcp_close_read(RpcConnection *conn)
{
    RpcConnection_tcp *connection = (RpcConnection_tcp *) conn;
    shutdown(connection->sock, SD_RECEIVE);
}

static void rpcrt4_conn_tcp_cancel_call(RpcConnection *conn)
{
    RpcConnection_tcp *connection = (RpcConnection_tcp *) conn;

    TRACE("%p\n", connection);

    SetEvent(connection->cancel_event);
}

/* The socket is non-blocking: an idle connection has nothing to read. End of stream, an error, or data nobody asked
 * for mean the server side is gone or confused. */
static BOOL rpcrt4_conn_tcp_is_idle_alive(RpcConnection *conn)
{
    RpcConnection_tcp *connection = (RpcConnection_tcp *)conn;
    char byte;
    int ret;

    if (connection->sock == -1) return FALSE;
    ret = recv(connection->sock, &byte, 1, MSG_PEEK);
    return ret == -1 && WSAGetLastError() == WSAEWOULDBLOCK;
}

static RPC_STATUS rpcrt4_conn_tcp_is_server_listening(const char *endpoint)
{
    FIXME("\n");
    return RPC_S_ACCESS_DENIED;
}

static int rpcrt4_conn_tcp_wait_for_incoming_data(RpcConnection *Connection)
{
    RpcConnection_tcp *tcpc = (RpcConnection_tcp *) Connection;

    TRACE("%p\n", Connection);

    if (!rpcrt4_sock_wait_for_recv(tcpc))
        return -1;
    return 0;
}

static size_t rpcrt4_ncacn_ip_tcp_get_top_of_tower(unsigned char *tower_data,
                                                   const char *networkaddr,
                                                   const char *endpoint)
{
    return rpcrt4_ip_tcp_get_top_of_tower(tower_data, networkaddr,
                                          EPM_PROTOCOL_TCP, endpoint);
}

typedef struct _RpcServerProtseq_sock
{
    RpcServerProtseq common;
    HANDLE mgr_event;
} RpcServerProtseq_sock;

static RpcServerProtseq *rpcrt4_protseq_sock_alloc(void)
{
    RpcServerProtseq_sock *ps = calloc(1, sizeof(*ps));
    if (ps)
    {
        static BOOL wsa_inited;
        if (!wsa_inited)
        {
            WSADATA wsadata;
            WSAStartup(MAKEWORD(2, 2), &wsadata);
            /* Note: WSAStartup can be called more than once so we don't bother with
             * making accesses to wsa_inited thread-safe */
            wsa_inited = TRUE;
        }
        ps->mgr_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    }
    return &ps->common;
}

static void rpcrt4_protseq_sock_signal_state_changed(RpcServerProtseq *protseq)
{
    RpcServerProtseq_sock *sockps = CONTAINING_RECORD(protseq, RpcServerProtseq_sock, common);
    SetEvent(sockps->mgr_event);
}

static void *rpcrt4_protseq_sock_get_wait_array(RpcServerProtseq *protseq, void *prev_array, unsigned int *count)
{
    HANDLE *objs = prev_array;
    RpcConnection_tcp *conn;
    RpcServerProtseq_sock *sockps = CONTAINING_RECORD(protseq, RpcServerProtseq_sock, common);

    EnterCriticalSection(&protseq->cs);

    /* open and count connections */
    *count = 1;
    LIST_FOR_EACH_ENTRY(conn, &protseq->listeners, RpcConnection_tcp, common.protseq_entry)
    {
        if (conn->sock != -1)
            (*count)++;
    }

    /* make array of connections */
    objs = realloc(objs, *count * sizeof(HANDLE));
    if (!objs)
    {
        ERR("couldn't allocate objs\n");
        LeaveCriticalSection(&protseq->cs);
        return NULL;
    }

    objs[0] = sockps->mgr_event;
    *count = 1;
    LIST_FOR_EACH_ENTRY(conn, &protseq->listeners, RpcConnection_tcp, common.protseq_entry)
    {
        if (conn->sock != -1)
        {
            int res = WSAEventSelect(conn->sock, conn->sock_event, FD_ACCEPT);
            if (res == SOCKET_ERROR)
                ERR("WSAEventSelect() failed with error %d\n", WSAGetLastError());
            else
            {
                objs[*count] = conn->sock_event;
                (*count)++;
            }
        }
    }
    LeaveCriticalSection(&protseq->cs);
    return objs;
}

static void rpcrt4_protseq_sock_free_wait_array(RpcServerProtseq *protseq, void *array)
{
    free(array);
}

static int rpcrt4_protseq_sock_wait_for_new_connection(RpcServerProtseq *protseq, unsigned int count, void *wait_array)
{
    HANDLE b_handle;
    HANDLE *objs = wait_array;
    DWORD res;
    RpcConnection *cconn = NULL;
    RpcConnection_tcp *conn;
#ifdef __REACTOS__
    BOOL located = FALSE;
#endif

    if (!objs)
        return -1;

    do
    {
        /* an alertable wait isn't strictly necessary, but due to our
         * overlapped I/O implementation in Wine we need to free some memory
         * by the file user APC being called, even if no completion routine was
         * specified at the time of starting the async operation */
        res = WaitForMultipleObjectsEx(count, objs, FALSE, INFINITE, TRUE);
    } while (res == WAIT_IO_COMPLETION);

    if (res == WAIT_OBJECT_0)
        return 0;
    if (res == WAIT_FAILED)
    {
        ERR("wait failed with error %ld\n", GetLastError());
        return -1;
    }

    b_handle = objs[res - WAIT_OBJECT_0];

    /* find which connection got a RPC */
    EnterCriticalSection(&protseq->cs);
    LIST_FOR_EACH_ENTRY(conn, &protseq->listeners, RpcConnection_tcp, common.protseq_entry)
    {
        if (b_handle == conn->sock_event)
        {
#ifdef __REACTOS__
            located = TRUE;
#endif
            cconn = rpcrt4_spawn_connection(&conn->common);
            break;
        }
    }
    LeaveCriticalSection(&protseq->cs);
#ifdef __REACTOS__
    if (located && !cconn)
    {
        /* No connection could be made: the listener goes on. The client is still in the listen queue and signals the
         * event again as soon as it is selected, so pause before the next round */
        WARN("no connection for a new client\n");
        Sleep(100);
        return 1;
    }
#endif
    if (!cconn)
    {
        ERR("failed to locate connection for handle %p\n", b_handle);
        return -1;
    }

    RPCRT4_new_client(cconn);
    return 1;
}

static RPC_STATUS rpcrt4_ncacn_ip_tcp_parse_top_of_tower(const unsigned char *tower_data,
                                                         size_t tower_size,
                                                         char **networkaddr,
                                                         char **endpoint)
{
    return rpcrt4_ip_tcp_parse_top_of_tower(tower_data, tower_size,
                                            networkaddr, EPM_PROTOCOL_TCP,
                                            endpoint);
}

/**** ncacn_http support ****/

/* 60 seconds is the period native uses */
#define HTTP_IDLE_TIME 60000

/* reference counted to avoid a race between a cancelled call's connection
 * being destroyed and the asynchronous InternetReadFileEx call being
 * completed */
typedef struct _RpcHttpAsyncData
{
    LONG refs;
    HANDLE completion_event;
    WORD async_result;
    INTERNET_BUFFERSW inet_buffers;
    CRITICAL_SECTION cs;
} RpcHttpAsyncData;

static ULONG RpcHttpAsyncData_AddRef(RpcHttpAsyncData *data)
{
    return InterlockedIncrement(&data->refs);
}

static ULONG RpcHttpAsyncData_Release(RpcHttpAsyncData *data)
{
    ULONG refs = InterlockedDecrement(&data->refs);
    if (!refs)
    {
        TRACE("destroying async data %p\n", data);
        CloseHandle(data->completion_event);
        free(data->inet_buffers.lpvBuffer);
        data->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection(&data->cs);
        free(data);
    }
    return refs;
}

static void prepare_async_request(RpcHttpAsyncData *async_data)
{
    ResetEvent(async_data->completion_event);
    RpcHttpAsyncData_AddRef(async_data);
}

static RPC_STATUS wait_async_request(RpcHttpAsyncData *async_data, BOOL call_ret, HANDLE cancel_event)
{
    HANDLE handles[2] = { async_data->completion_event, cancel_event };
    DWORD res;

    if(call_ret) {
        RpcHttpAsyncData_Release(async_data);
        return RPC_S_OK;
    }

    if(GetLastError() != ERROR_IO_PENDING) {
        RpcHttpAsyncData_Release(async_data);
        ERR("Request failed with error %ld\n", GetLastError());
        return RPC_S_SERVER_UNAVAILABLE;
    }

    res = WaitForMultipleObjects(2, handles, FALSE, DEFAULT_NCACN_HTTP_TIMEOUT);
    if(res != WAIT_OBJECT_0) {
        TRACE("Cancelled\n");
        return RPC_S_CALL_CANCELLED;
    }

    if(async_data->async_result) {
        ERR("Async request failed with error %d\n", async_data->async_result);
        return RPC_S_SERVER_UNAVAILABLE;
    }

    return RPC_S_OK;
}

struct authinfo
{
    DWORD        scheme;
    CredHandle   cred;
    CtxtHandle   ctx;
    TimeStamp    exp;
    ULONG        attr;
    ULONG        max_token;
    char        *data;
    unsigned int data_len;
    BOOL         finished; /* finished authenticating */
};

typedef struct _RpcConnection_http
{
    RpcConnection common;
    HINTERNET app_info;
    HINTERNET session;
    HINTERNET in_request;
    HINTERNET out_request;
    WCHAR *servername;
    HANDLE timer_cancelled;
    HANDLE cancel_event;
    DWORD last_sent_time;
    ULONG bytes_received;
    ULONG flow_control_mark; /* send a control packet to the server when this many bytes received */
    ULONG flow_control_increment; /* number of bytes to increment flow_control_mark by */
    UUID connection_uuid;
    UUID in_pipe_uuid;
    UUID out_pipe_uuid;
    RpcHttpAsyncData *async_data;
} RpcConnection_http;

static RpcConnection *rpcrt4_ncacn_http_alloc(void)
{
    RpcConnection_http *httpc;
    httpc = calloc(1, sizeof(*httpc));
    if (!httpc) return NULL;
    httpc->async_data = calloc(1, sizeof(RpcHttpAsyncData));
    if (!httpc->async_data)
    {
        free(httpc);
        return NULL;
    }
    TRACE("async data = %p\n", httpc->async_data);
    httpc->cancel_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    httpc->async_data->refs = 1;
    httpc->async_data->inet_buffers.dwStructSize = sizeof(INTERNET_BUFFERSW);
    InitializeCriticalSectionEx(&httpc->async_data->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO);
    httpc->async_data->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": RpcHttpAsyncData.cs");
    return &httpc->common;
}

typedef struct _HttpTimerThreadData
{
    PVOID timer_param;
    DWORD *last_sent_time;
    HANDLE timer_cancelled;
} HttpTimerThreadData;

static VOID rpcrt4_http_keep_connection_active_timer_proc(PVOID param, BOOLEAN dummy)
{
    HINTERNET in_request = param;
    RpcPktHdr *idle_pkt;

    idle_pkt = RPCRT4_BuildHttpHeader(NDR_LOCAL_DATA_REPRESENTATION, 0x0001,
                                      0, 0);
    if (idle_pkt)
    {
        DWORD bytes_written;
        InternetWriteFile(in_request, idle_pkt, idle_pkt->common.frag_len, &bytes_written);
        free(idle_pkt);
    }
}

static inline DWORD rpcrt4_http_timer_calc_timeout(DWORD *last_sent_time)
{
    DWORD cur_time = GetTickCount();
    DWORD cached_last_sent_time = *last_sent_time;
    return HTTP_IDLE_TIME - (cur_time - cached_last_sent_time > HTTP_IDLE_TIME ? 0 : cur_time - cached_last_sent_time);
}

static DWORD CALLBACK rpcrt4_http_timer_thread(PVOID param)
{
    HttpTimerThreadData *data_in = param;
    HttpTimerThreadData data;
    DWORD timeout;

    SetThreadDescription(GetCurrentThread(), L"wine_rpcrt4_http_timer");

    data = *data_in;
    free(data_in);

    for (timeout = HTTP_IDLE_TIME;
         WaitForSingleObject(data.timer_cancelled, timeout) == WAIT_TIMEOUT;
         timeout = rpcrt4_http_timer_calc_timeout(data.last_sent_time))
    {
        /* are we too soon after last send? */
        if (GetTickCount() - *data.last_sent_time < HTTP_IDLE_TIME)
            continue;
        rpcrt4_http_keep_connection_active_timer_proc(data.timer_param, TRUE);
    }

    CloseHandle(data.timer_cancelled);
    return 0;
}

static VOID WINAPI rpcrt4_http_internet_callback(
     HINTERNET hInternet,
     DWORD_PTR dwContext,
     DWORD dwInternetStatus,
     LPVOID lpvStatusInformation,
     DWORD dwStatusInformationLength)
{
    RpcHttpAsyncData *async_data = (RpcHttpAsyncData *)dwContext;

    switch (dwInternetStatus)
    {
    case INTERNET_STATUS_REQUEST_COMPLETE:
        TRACE("INTERNET_STATUS_REQUEST_COMPLETED\n");
        if (async_data)
        {
            INTERNET_ASYNC_RESULT *async_result = lpvStatusInformation;

            async_data->async_result = async_result->dwResult ? ERROR_SUCCESS : async_result->dwError;
            SetEvent(async_data->completion_event);
            RpcHttpAsyncData_Release(async_data);
        }
        break;
    }
}

static RPC_STATUS rpcrt4_http_check_response(HINTERNET hor)
{
    BOOL ret;
    DWORD status_code;
    DWORD size;
    DWORD index;
    WCHAR buf[32];
    WCHAR *status_text = buf;
    TRACE("\n");

    index = 0;
    size = sizeof(status_code);
    ret = HttpQueryInfoW(hor, HTTP_QUERY_STATUS_CODE|HTTP_QUERY_FLAG_NUMBER, &status_code, &size, &index);
    if (!ret)
        return GetLastError();
    if (status_code == HTTP_STATUS_OK)
        return RPC_S_OK;
    index = 0;
    size = sizeof(buf);
    ret = HttpQueryInfoW(hor, HTTP_QUERY_STATUS_TEXT, status_text, &size, &index);
    if (!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER)
    {
        status_text = malloc(size);
        ret = HttpQueryInfoW(hor, HTTP_QUERY_STATUS_TEXT, status_text, &size, &index);
    }

    ERR("server returned: %ld %s\n", status_code, ret ? debugstr_w(status_text) : "<status text unavailable>");
    if(status_text != buf) free(status_text);

    if (status_code == HTTP_STATUS_DENIED)
        return ERROR_ACCESS_DENIED;
    return RPC_S_SERVER_UNAVAILABLE;
}

static RPC_STATUS rpcrt4_http_internet_connect(RpcConnection_http *httpc)
{
    LPWSTR proxy = NULL;
    LPWSTR user = NULL;
    LPWSTR password = NULL;
    LPWSTR servername = NULL;
    const WCHAR *option;
    INTERNET_PORT port;

    if (httpc->common.QOS &&
        (httpc->common.QOS->qos->AdditionalSecurityInfoType == RPC_C_AUTHN_INFO_TYPE_HTTP))
    {
        const RPC_HTTP_TRANSPORT_CREDENTIALS_W *http_cred = httpc->common.QOS->qos->u.HttpCredentials;
        if (http_cred->TransportCredentials)
        {
            WCHAR *p;
            const SEC_WINNT_AUTH_IDENTITY_W *cred = http_cred->TransportCredentials;
            ULONG len = cred->DomainLength + 1 + cred->UserLength;
            user = malloc((len + 1) * sizeof(WCHAR));
            if (!user)
                return RPC_S_OUT_OF_RESOURCES;
            p = user;
            if (cred->DomainLength)
            {
                memcpy(p, cred->Domain, cred->DomainLength * sizeof(WCHAR));
                p += cred->DomainLength;
                *p = '\\';
                p++;
            }
            memcpy(p, cred->User, cred->UserLength * sizeof(WCHAR));
            p[cred->UserLength] = 0;

            password = RPCRT4_strndupW(cred->Password, cred->PasswordLength);
        }
    }

    for (option = httpc->common.NetworkOptions; option;
         option = (wcschr(option, ',') ? wcschr(option, ',')+1 : NULL))
    {
        if (!_wcsnicmp(option, L"RpcProxy=", ARRAY_SIZE(L"RpcProxy=")-1))
        {
            const WCHAR *value_start = option + ARRAY_SIZE(L"RpcProxy=")-1;
            const WCHAR *value_end;
            const WCHAR *p;

            value_end = wcschr(option, ',');
            if (!value_end)
                value_end = value_start + lstrlenW(value_start);
            for (p = value_start; p < value_end; p++)
                if (*p == ':')
                {
                    port = wcstol(p+1, NULL, 10);
                    value_end = p;
                    break;
                }
            TRACE("RpcProxy value is %s\n", debugstr_wn(value_start, value_end-value_start));
            servername = RPCRT4_strndupW(value_start, value_end-value_start);
        }
        else if (!_wcsnicmp(option, L"HttpProxy=", ARRAY_SIZE(L"HttpProxy=")-1))
        {
            const WCHAR *value_start = option + ARRAY_SIZE(L"HttpProxy=")-1;
            const WCHAR *value_end;

            value_end = wcschr(option, ',');
            if (!value_end)
                value_end = value_start + lstrlenW(value_start);
            TRACE("HttpProxy value is %s\n", debugstr_wn(value_start, value_end-value_start));
            proxy = RPCRT4_strndupW(value_start, value_end-value_start);
        }
        else
            FIXME("unhandled option %s\n", debugstr_w(option));
    }

    httpc->app_info = InternetOpenW(L"MSRPC", proxy ? INTERNET_OPEN_TYPE_PROXY : INTERNET_OPEN_TYPE_PRECONFIG,
                                    NULL, NULL, INTERNET_FLAG_ASYNC);
    if (!httpc->app_info)
    {
        RPCRT4_FreeSecret(password);
        free(user);
        free(proxy);
        free(servername);
        ERR("InternetOpenW failed with error %ld\n", GetLastError());
        return RPC_S_SERVER_UNAVAILABLE;
    }
    InternetSetStatusCallbackW(httpc->app_info, rpcrt4_http_internet_callback);

    /* if no RpcProxy option specified, set the HTTP server address to the
     * RPC server address */
    if (!servername)
    {
        servername = malloc((strlen(httpc->common.NetworkAddr) + 1) * sizeof(WCHAR));
        if (!servername)
        {
            RPCRT4_FreeSecret(password);
            free(user);
            free(proxy);
            return RPC_S_OUT_OF_RESOURCES;
        }
        MultiByteToWideChar(CP_ACP, 0, httpc->common.NetworkAddr, -1, servername, strlen(httpc->common.NetworkAddr) + 1);
    }

    port = (httpc->common.QOS &&
            (httpc->common.QOS->qos->AdditionalSecurityInfoType == RPC_C_AUTHN_INFO_TYPE_HTTP) &&
            (httpc->common.QOS->qos->u.HttpCredentials->Flags & RPC_C_HTTP_FLAG_USE_SSL)) ?
            INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT;

    httpc->session = InternetConnectW(httpc->app_info, servername, port, user, password,
                                      INTERNET_SERVICE_HTTP, 0, 0);

    RPCRT4_FreeSecret(password);
    free(user);
    free(proxy);

    if (!httpc->session)
    {
        ERR("InternetConnectW failed with error %ld\n", GetLastError());
        free(servername);
        return RPC_S_SERVER_UNAVAILABLE;
    }
    httpc->servername = servername;
    return RPC_S_OK;
}

static int rpcrt4_http_async_read(HINTERNET req, RpcHttpAsyncData *async_data, HANDLE cancel_event,
                                  void *buffer, unsigned int count)
{
    char *buf = buffer;
    BOOL ret;
    unsigned int bytes_left = count;
    RPC_STATUS status = RPC_S_OK;

    async_data->inet_buffers.lpvBuffer = malloc(count);

    while (bytes_left)
    {
        async_data->inet_buffers.dwBufferLength = bytes_left;
        prepare_async_request(async_data);
        ret = InternetReadFileExW(req, &async_data->inet_buffers, IRF_ASYNC, 0);
        status = wait_async_request(async_data, ret, cancel_event);
        if (status != RPC_S_OK)
        {
            if (status == RPC_S_CALL_CANCELLED)
                TRACE("call cancelled\n");
            break;
        }

        if (!async_data->inet_buffers.dwBufferLength)
            break;
        memcpy(buf, async_data->inet_buffers.lpvBuffer,
               async_data->inet_buffers.dwBufferLength);

        bytes_left -= async_data->inet_buffers.dwBufferLength;
        buf += async_data->inet_buffers.dwBufferLength;
    }

    free(async_data->inet_buffers.lpvBuffer);
    async_data->inet_buffers.lpvBuffer = NULL;

    TRACE("%p %p %u -> %lu, %u bytes missing\n", req, buffer, count, status, bytes_left);
    /* the end of the server's data before the last byte is a failure: the rest of the buffer was not written */
    return status == RPC_S_OK && !bytes_left ? count : -1;
}

static RPC_STATUS send_echo_request(HINTERNET req, RpcHttpAsyncData *async_data, HANDLE cancel_event)
{
    BYTE buf[20];
    BOOL ret;
    RPC_STATUS status;

    TRACE("sending echo request to server\n");

    prepare_async_request(async_data);
    ret = HttpSendRequestW(req, NULL, 0, NULL, 0);
    status = wait_async_request(async_data, ret, cancel_event);
    if (status != RPC_S_OK) return status;

    status = rpcrt4_http_check_response(req);
    if (status != RPC_S_OK) return status;

    rpcrt4_http_async_read(req, async_data, cancel_event, buf, sizeof(buf));
    /* FIXME: do something with retrieved data */

    return RPC_S_OK;
}

static RPC_STATUS insert_content_length_header(HINTERNET request, DWORD len)
{
    WCHAR header[ARRAY_SIZE(L"Content-Length: %u\r\n") + 10];

    swprintf(header, L"Content-Length: %u\r\n", len);
    if ((HttpAddRequestHeadersW(request, header, -1, HTTP_ADDREQ_FLAG_REPLACE | HTTP_ADDREQ_FLAG_ADD))) return RPC_S_OK;
    return RPC_S_SERVER_UNAVAILABLE;
}

/* prepare the in pipe for use by RPC packets */
static RPC_STATUS rpcrt4_http_prepare_in_pipe(HINTERNET in_request, RpcHttpAsyncData *async_data, HANDLE cancel_event,
                                              const UUID *connection_uuid, const UUID *in_pipe_uuid,
                                              const UUID *association_uuid, BOOL authorized)
{
    BOOL ret;
    RPC_STATUS status;
    RpcPktHdr *hdr;
    INTERNET_BUFFERSW buffers_in;
    DWORD bytes_written;

    if (!authorized)
    {
        /* ask wininet to authorize, if necessary */
        status = send_echo_request(in_request, async_data, cancel_event);
        if (status != RPC_S_OK) return status;
    }
    memset(&buffers_in, 0, sizeof(buffers_in));
    buffers_in.dwStructSize = sizeof(buffers_in);
    /* FIXME: get this from the registry */
    buffers_in.dwBufferTotal = 1024 * 1024 * 1024; /* 1Gb */
    status = insert_content_length_header(in_request, buffers_in.dwBufferTotal);
    if (status != RPC_S_OK) return status;

    prepare_async_request(async_data);
    ret = HttpSendRequestExW(in_request, &buffers_in, NULL, 0, 0);
    status = wait_async_request(async_data, ret, cancel_event);
    if (status != RPC_S_OK) return status;

    TRACE("sending HTTP connect header to server\n");
    hdr = RPCRT4_BuildHttpConnectHeader(FALSE, connection_uuid, in_pipe_uuid, association_uuid);
    if (!hdr) return RPC_S_OUT_OF_RESOURCES;
    ret = InternetWriteFile(in_request, hdr, hdr->common.frag_len, &bytes_written);
    free(hdr);
    if (!ret)
    {
        ERR("InternetWriteFile failed with error %ld\n", GetLastError());
        return RPC_S_SERVER_UNAVAILABLE;
    }

    return RPC_S_OK;
}

static RPC_STATUS rpcrt4_http_read_http_packet(HINTERNET request, RpcHttpAsyncData *async_data,
                                               HANDLE cancel_event, RpcPktHdr *hdr, BYTE **data)
{
    unsigned short data_len;
    unsigned int size;

    if (rpcrt4_http_async_read(request, async_data, cancel_event, hdr, sizeof(hdr->common)) < 0)
        return RPC_S_SERVER_UNAVAILABLE;
    if (hdr->common.ptype != PKT_HTTP || hdr->common.frag_len < sizeof(hdr->http))
    {
        ERR("wrong packet type received %d or wrong frag_len %d\n",
            hdr->common.ptype, hdr->common.frag_len);
        return RPC_S_PROTOCOL_ERROR;
    }

    size = sizeof(hdr->http) - sizeof(hdr->common);
    if (rpcrt4_http_async_read(request, async_data, cancel_event, &hdr->common + 1, size) < 0)
        return RPC_S_SERVER_UNAVAILABLE;

    data_len = hdr->common.frag_len - sizeof(hdr->http);
    if (data_len)
    {
        *data = malloc(data_len);
        if (!*data)
            return RPC_S_OUT_OF_RESOURCES;
        if (rpcrt4_http_async_read(request, async_data, cancel_event, *data, data_len) < 0)
        {
            free(*data);
            return RPC_S_SERVER_UNAVAILABLE;
        }
    }
    else
        *data = NULL;

    if (!RPCRT4_IsValidHttpPacket(hdr, *data, data_len))
    {
        ERR("invalid http packet\n");
        free(*data);
        return RPC_S_PROTOCOL_ERROR;
    }

    return RPC_S_OK;
}

/* prepare the out pipe for use by RPC packets */
static RPC_STATUS rpcrt4_http_prepare_out_pipe(HINTERNET out_request, RpcHttpAsyncData *async_data,
                                               HANDLE cancel_event, const UUID *connection_uuid,
                                               const UUID *out_pipe_uuid, ULONG *flow_control_increment,
                                               BOOL authorized)
{
    BOOL ret;
    RPC_STATUS status;
    RpcPktHdr *hdr;
    BYTE *data_from_server;
    RpcPktHdr pkt_from_server;
    ULONG field1, field3;
    BYTE buf[20];

    if (!authorized)
    {
        /* ask wininet to authorize, if necessary */
        status = send_echo_request(out_request, async_data, cancel_event);
        if (status != RPC_S_OK) return status;
    }
    else
        rpcrt4_http_async_read(out_request, async_data, cancel_event, buf, sizeof(buf));

    hdr = RPCRT4_BuildHttpConnectHeader(TRUE, connection_uuid, out_pipe_uuid, NULL);
    if (!hdr) return RPC_S_OUT_OF_RESOURCES;

    status = insert_content_length_header(out_request, hdr->common.frag_len);
    if (status != RPC_S_OK)
    {
        free(hdr);
        return status;
    }

    TRACE("sending HTTP connect header to server\n");
    prepare_async_request(async_data);
    ret = HttpSendRequestW(out_request, NULL, 0, hdr, hdr->common.frag_len);
    status = wait_async_request(async_data, ret, cancel_event);
    free(hdr);
    if (status != RPC_S_OK) return status;

    status = rpcrt4_http_check_response(out_request);
    if (status != RPC_S_OK) return status;

    status = rpcrt4_http_read_http_packet(out_request, async_data, cancel_event,
                                          &pkt_from_server, &data_from_server);
    if (status != RPC_S_OK) return status;
    status = RPCRT4_ParseHttpPrepareHeader1(&pkt_from_server, data_from_server,
                                            &field1);
    free(data_from_server);
    if (status != RPC_S_OK) return status;
    TRACE("received (%ld) from first prepare header\n", field1);

    for (;;)
    {
        status = rpcrt4_http_read_http_packet(out_request, async_data, cancel_event,
                                              &pkt_from_server, &data_from_server);
        if (status != RPC_S_OK) return status;
        if (pkt_from_server.http.flags != 0x0001) break;

        TRACE("http idle packet, waiting for real packet\n");
        free(data_from_server);
        if (pkt_from_server.http.num_data_items != 0)
        {
            ERR("HTTP idle packet should have no data items instead of %d\n",
                pkt_from_server.http.num_data_items);
            return RPC_S_PROTOCOL_ERROR;
        }
    }
    status = RPCRT4_ParseHttpPrepareHeader2(&pkt_from_server, data_from_server,
                                            &field1, flow_control_increment,
                                            &field3);
    free(data_from_server);
    if (status != RPC_S_OK) return status;
    TRACE("received (0x%08lx 0x%08lx %ld) from second prepare header\n", field1, *flow_control_increment, field3);

    return RPC_S_OK;
}

static UINT encode_base64(const char *bin, unsigned int len, WCHAR *base64)
{
    static const char enc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    UINT i = 0, x;

    while (len > 0)
    {
        /* first 6 bits, all from bin[0] */
        base64[i++] = enc[(bin[0] & 0xfc) >> 2];
        x = (bin[0] & 3) << 4;

        /* next 6 bits, 2 from bin[0] and 4 from bin[1] */
        if (len == 1)
        {
            base64[i++] = enc[x];
            base64[i++] = '=';
            base64[i++] = '=';
            break;
        }
        base64[i++] = enc[x | ((bin[1] & 0xf0) >> 4)];
        x = (bin[1] & 0x0f) << 2;

        /* next 6 bits 4 from bin[1] and 2 from bin[2] */
        if (len == 2)
        {
            base64[i++] = enc[x];
            base64[i++] = '=';
            break;
        }
        base64[i++] = enc[x | ((bin[2] & 0xc0) >> 6)];

        /* last 6 bits, all from bin [2] */
        base64[i++] = enc[bin[2] & 0x3f];
        bin += 3;
        len -= 3;
    }
    base64[i] = 0;
    return i;
}

static inline char decode_char( WCHAR c )
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return 64;
}

static unsigned int decode_base64( const WCHAR *base64, unsigned int len, char *buf )
{
    unsigned int i = 0;
    char c0, c1, c2, c3;
    const WCHAR *p = base64;

    /* whole groups of four only: what follows looks at all four characters of the last one */
    if (!len || len % 4) return 0;

    while (len > 4)
    {
        if ((c0 = decode_char( p[0] )) > 63) return 0;
        if ((c1 = decode_char( p[1] )) > 63) return 0;
        if ((c2 = decode_char( p[2] )) > 63) return 0;
        if ((c3 = decode_char( p[3] )) > 63) return 0;

        if (buf)
        {
            buf[i + 0] = (c0 << 2) | (c1 >> 4);
            buf[i + 1] = (c1 << 4) | (c2 >> 2);
            buf[i + 2] = (c2 << 6) |  c3;
        }
        len -= 4;
        i += 3;
        p += 4;
    }
    if (p[2] == '=')
    {
        if ((c0 = decode_char( p[0] )) > 63) return 0;
        if ((c1 = decode_char( p[1] )) > 63) return 0;

        if (buf) buf[i] = (c0 << 2) | (c1 >> 4);
        i++;
    }
    else if (p[3] == '=')
    {
        if ((c0 = decode_char( p[0] )) > 63) return 0;
        if ((c1 = decode_char( p[1] )) > 63) return 0;
        if ((c2 = decode_char( p[2] )) > 63) return 0;

        if (buf)
        {
            buf[i + 0] = (c0 << 2) | (c1 >> 4);
            buf[i + 1] = (c1 << 4) | (c2 >> 2);
        }
        i += 2;
    }
    else
    {
        if ((c0 = decode_char( p[0] )) > 63) return 0;
        if ((c1 = decode_char( p[1] )) > 63) return 0;
        if ((c2 = decode_char( p[2] )) > 63) return 0;
        if ((c3 = decode_char( p[3] )) > 63) return 0;

        if (buf)
        {
            buf[i + 0] = (c0 << 2) | (c1 >> 4);
            buf[i + 1] = (c1 << 4) | (c2 >> 2);
            buf[i + 2] = (c2 << 6) |  c3;
        }
        i += 3;
    }
    return i;
}

static struct authinfo *alloc_authinfo(void)
{
    struct authinfo *ret;

    if (!(ret = malloc(sizeof(*ret)))) return NULL;

    SecInvalidateHandle(&ret->cred);
    SecInvalidateHandle(&ret->ctx);
    memset(&ret->exp, 0, sizeof(ret->exp));
    ret->scheme    = 0;
    ret->attr      = 0;
    ret->max_token = 0;
    ret->data      = NULL;
    ret->data_len  = 0;
    ret->finished  = FALSE;
    return ret;
}

static void destroy_authinfo(struct authinfo *info)
{
    if (!info) return;

    if (SecIsValidHandle(&info->ctx))
        DeleteSecurityContext(&info->ctx);
    if (SecIsValidHandle(&info->cred))
        FreeCredentialsHandle(&info->cred);

    RPCRT4_FreeSecret(info->data); /* the password, with the scheme basic */
    free(info);
}

static const struct
{
    const WCHAR *str;
    unsigned int len;
    DWORD        scheme;
}
auth_schemes[] =
{
    { L"Basic",     ARRAY_SIZE(L"Basic") - 1,     RPC_C_HTTP_AUTHN_SCHEME_BASIC },
    { L"NTLM",      ARRAY_SIZE(L"NTLM") - 1,      RPC_C_HTTP_AUTHN_SCHEME_NTLM },
    { L"Passport",  ARRAY_SIZE(L"Passport") - 1,  RPC_C_HTTP_AUTHN_SCHEME_PASSPORT },
    { L"Digest",    ARRAY_SIZE(L"Digest") - 1,    RPC_C_HTTP_AUTHN_SCHEME_DIGEST },
    { L"Negotiate", ARRAY_SIZE(L"Negotiate") - 1, RPC_C_HTTP_AUTHN_SCHEME_NEGOTIATE }
};

static DWORD auth_scheme_from_header( const WCHAR *header )
{
    unsigned int i;
    for (i = 0; i < ARRAY_SIZE(auth_schemes); i++)
    {
        if (!_wcsnicmp( header, auth_schemes[i].str, auth_schemes[i].len ) &&
            (header[auth_schemes[i].len] == ' ' || !header[auth_schemes[i].len])) return auth_schemes[i].scheme;
    }
    return 0;
}

static BOOL get_authvalue(HINTERNET request, DWORD scheme, WCHAR *buffer, DWORD buflen)
{
    DWORD len, index = 0;
    for (;;)
    {
        len = buflen;
        if (!HttpQueryInfoW(request, HTTP_QUERY_WWW_AUTHENTICATE, buffer, &len, &index)) return FALSE;
        if (auth_scheme_from_header(buffer) == scheme) break;
    }
    return TRUE;
}

static RPC_STATUS do_authorization(HINTERNET request, SEC_WCHAR *servername,
                                   const RPC_HTTP_TRANSPORT_CREDENTIALS_W *creds, struct authinfo **auth_ptr)
{
    struct authinfo *info = *auth_ptr;
    SEC_WINNT_AUTH_IDENTITY_W *id = creds->TransportCredentials;
    RPC_STATUS status = RPC_S_SERVER_UNAVAILABLE;

    if ((!info && !(info = alloc_authinfo()))) return RPC_S_SERVER_UNAVAILABLE;

    switch (creds->AuthnSchemes[0])
    {
    case RPC_C_HTTP_AUTHN_SCHEME_BASIC:
    {
        int userlen = WideCharToMultiByte(CP_UTF8, 0, id->User, id->UserLength, NULL, 0, NULL, NULL);
        int passlen = WideCharToMultiByte(CP_UTF8, 0, id->Password, id->PasswordLength, NULL, 0, NULL, NULL);

        info->data_len = userlen + passlen + 1;
        if (!(info->data = malloc(info->data_len)))
        {
            status = RPC_S_OUT_OF_MEMORY;
            break;
        }
        WideCharToMultiByte(CP_UTF8, 0, id->User, id->UserLength, info->data, userlen, NULL, NULL);
        info->data[userlen] = ':';
        WideCharToMultiByte(CP_UTF8, 0, id->Password, id->PasswordLength, info->data + userlen + 1, passlen, NULL, NULL);

        info->scheme   = RPC_C_HTTP_AUTHN_SCHEME_BASIC;
        info->finished = TRUE;
        status = RPC_S_OK;
        break;
    }
    case RPC_C_HTTP_AUTHN_SCHEME_NTLM:
    case RPC_C_HTTP_AUTHN_SCHEME_NEGOTIATE:
    {

        static SEC_WCHAR ntlmW[] = L"NTLM", negotiateW[] = L"Negotiate";
        SECURITY_STATUS ret;
        SecBufferDesc out_desc, in_desc;
        SecBuffer out, in;
        ULONG flags = ISC_REQ_CONNECTION|ISC_REQ_USE_DCE_STYLE|ISC_REQ_MUTUAL_AUTH|ISC_REQ_DELEGATE;
        SEC_WCHAR *scheme;
        int scheme_len;
        const WCHAR *p;
        WCHAR auth_value[2048];
        DWORD size = sizeof(auth_value);
        BOOL first = FALSE;

        if (creds->AuthnSchemes[0] == RPC_C_HTTP_AUTHN_SCHEME_NTLM) scheme = ntlmW;
        else scheme = negotiateW;
        scheme_len = lstrlenW( scheme );

        if (!*auth_ptr)
        {
            TimeStamp exp;
            SecPkgInfoW *pkg_info;

            ret = AcquireCredentialsHandleW(NULL, scheme, SECPKG_CRED_OUTBOUND, NULL, id, NULL, NULL, &info->cred, &exp);
            if (ret != SEC_E_OK) break;

            ret = QuerySecurityPackageInfoW(scheme, &pkg_info);
            if (ret != SEC_E_OK) break;

            info->max_token = pkg_info->cbMaxToken;
            FreeContextBuffer(pkg_info);
            first = TRUE;
        }
        else
        {
            if (info->finished || !get_authvalue(request, creds->AuthnSchemes[0], auth_value, size)) break;
            if (auth_scheme_from_header(auth_value) != info->scheme)
            {
                ERR("authentication scheme changed\n");
                break;
            }
        }
        in.BufferType = SECBUFFER_TOKEN;
        in.cbBuffer   = 0;
        in.pvBuffer   = NULL;

        in_desc.ulVersion = 0;
        in_desc.cBuffers  = 1;
        in_desc.pBuffers  = &in;

        p = auth_value + scheme_len;
        if (!first && *p == ' ')
        {
            int len = lstrlenW(++p);
            /* the token comes from the server: one that is not valid base64 has the length 0, and is not decoded */
            if (!(in.cbBuffer = decode_base64(p, len, NULL)))
            {
                WARN("the server's token cannot be decoded\n");
                break;
            }
            if (!(in.pvBuffer = malloc(in.cbBuffer))) break;
            decode_base64(p, len, in.pvBuffer);
        }
        out.BufferType = SECBUFFER_TOKEN;
        out.cbBuffer   = info->max_token;
        if (!(out.pvBuffer = malloc(out.cbBuffer)))
        {
            free(in.pvBuffer);
            break;
        }
        out_desc.ulVersion = 0;
        out_desc.cBuffers  = 1;
        out_desc.pBuffers  = &out;

        ret = InitializeSecurityContextW(first ? &info->cred : NULL, first ? NULL : &info->ctx,
                                         first ? servername : NULL, flags, 0, SECURITY_NETWORK_DREP,
                                         in.pvBuffer ? &in_desc : NULL, 0, &info->ctx, &out_desc,
                                         &info->attr, &info->exp);
        free(in.pvBuffer);
        if (ret == SEC_E_OK)
        {
            free(info->data);
            info->data     = out.pvBuffer;
            info->data_len = out.cbBuffer;
            info->finished = TRUE;
            TRACE("sending last auth packet\n");
            status = RPC_S_OK;
        }
        else if (ret == SEC_I_CONTINUE_NEEDED)
        {
            free(info->data);
            info->data     = out.pvBuffer;
            info->data_len = out.cbBuffer;
            TRACE("sending next auth packet\n");
            status = RPC_S_OK;
        }
        else
        {
            ERR("InitializeSecurityContextW failed with error 0x%08lx\n", ret);
            free(out.pvBuffer);
            break;
        }
        info->scheme = creds->AuthnSchemes[0];
        break;
    }
    default:
        FIXME("scheme %lu not supported\n", creds->AuthnSchemes[0]);
        break;
    }

    if (status != RPC_S_OK)
    {
        destroy_authinfo(info);
        *auth_ptr = NULL;
        return status;
    }
    *auth_ptr = info;
    return RPC_S_OK;
}

static RPC_STATUS insert_authorization_header(HINTERNET request, ULONG scheme, char *data, int data_len)
{
    static const WCHAR authW[] = {'A','u','t','h','o','r','i','z','a','t','i','o','n',':',' '};
    static const WCHAR basicW[] = {'B','a','s','i','c',' '};
    static const WCHAR negotiateW[] = {'N','e','g','o','t','i','a','t','e',' '};
    static const WCHAR ntlmW[] = {'N','T','L','M',' '};
    int scheme_len, auth_len = ARRAY_SIZE(authW), len = ((data_len + 2) / 3) * 4;
    const WCHAR *scheme_str;
    WCHAR *header, *ptr;
    RPC_STATUS status = RPC_S_SERVER_UNAVAILABLE;

    switch (scheme)
    {
    case RPC_C_HTTP_AUTHN_SCHEME_BASIC:
        scheme_str = basicW;
        scheme_len = ARRAY_SIZE(basicW);
        break;
    case RPC_C_HTTP_AUTHN_SCHEME_NEGOTIATE:
        scheme_str = negotiateW;
        scheme_len = ARRAY_SIZE(negotiateW);
        break;
    case RPC_C_HTTP_AUTHN_SCHEME_NTLM:
        scheme_str = ntlmW;
        scheme_len = ARRAY_SIZE(ntlmW);
        break;
    default:
        ERR("unknown scheme %lu\n", scheme);
        return RPC_S_SERVER_UNAVAILABLE;
    }
    if ((header = malloc((auth_len + scheme_len + len + 3 /* CR, LF and the null */) * sizeof(WCHAR))))
    {
        memcpy(header, authW, auth_len * sizeof(WCHAR));
        ptr = header + auth_len;
        memcpy(ptr, scheme_str, scheme_len * sizeof(WCHAR));
        ptr += scheme_len;
        len = encode_base64(data, data_len, ptr);
        ptr[len++] = '\r';
        ptr[len++] = '\n';
        ptr[len] = 0;
        if (HttpAddRequestHeadersW(request, header, -1, HTTP_ADDREQ_FLAG_ADD|HTTP_ADDREQ_FLAG_REPLACE))
            status = RPC_S_OK;
        RPCRT4_FreeSecret(header); /* the password, with the scheme basic */
    }
    return status;
}

static void drain_content(HINTERNET request, RpcHttpAsyncData *async_data, HANDLE cancel_event)
{
    DWORD count, len = 0, size = sizeof(len);
    char buf[2048];

    HttpQueryInfoW(request, HTTP_QUERY_FLAG_NUMBER|HTTP_QUERY_CONTENT_LENGTH, &len, &size, NULL);
    if (!len) return;
    for (;;)
    {
        count = min(sizeof(buf), len);
        if (rpcrt4_http_async_read(request, async_data, cancel_event, buf, count) <= 0) return;
        len -= count;
    }
}

static RPC_STATUS authorize_request(RpcConnection_http *httpc, HINTERNET request)
{
    struct authinfo *info = NULL;
    RPC_STATUS status;
    BOOL ret;

    for (;;)
    {
        status = do_authorization(request, httpc->servername, httpc->common.QOS->qos->u.HttpCredentials, &info);
        if (status != RPC_S_OK) break;

        status = insert_authorization_header(request, info->scheme, info->data, info->data_len);
        if (status != RPC_S_OK) break;

        prepare_async_request(httpc->async_data);
        ret = HttpSendRequestW(request, NULL, 0, NULL, 0);
        status = wait_async_request(httpc->async_data, ret, httpc->cancel_event);
        if (status != RPC_S_OK || info->finished) break;

        status = rpcrt4_http_check_response(request);
        if (status != RPC_S_OK && status != ERROR_ACCESS_DENIED) break;
        drain_content(request, httpc->async_data, httpc->cancel_event);
    }

    /* there is no authinfo when do_authorization failed */
    if (info && info->scheme != RPC_C_HTTP_AUTHN_SCHEME_BASIC)
        HttpAddRequestHeadersW(request, L"Authorization:\r\n", -1, HTTP_ADDREQ_FLAG_REPLACE | HTTP_ADDREQ_FLAG_ADD);

    destroy_authinfo(info);
    return status;
}

static BOOL has_credentials(RpcConnection_http *httpc)
{
    RPC_HTTP_TRANSPORT_CREDENTIALS_W *creds;
    SEC_WINNT_AUTH_IDENTITY_W *id;

    if (!httpc->common.QOS || httpc->common.QOS->qos->AdditionalSecurityInfoType != RPC_C_AUTHN_INFO_TYPE_HTTP)
        return FALSE;

    creds = httpc->common.QOS->qos->u.HttpCredentials;
    if (creds->AuthenticationTarget != RPC_C_HTTP_AUTHN_TARGET_SERVER || !creds->NumberOfAuthnSchemes)
        return FALSE;

    id = creds->TransportCredentials;
    if (!id || !id->User || !id->Password) return FALSE;

    return TRUE;
}

static BOOL is_secure(RpcConnection_http *httpc)
{
    return httpc->common.QOS &&
           (httpc->common.QOS->qos->AdditionalSecurityInfoType == RPC_C_AUTHN_INFO_TYPE_HTTP) &&
           (httpc->common.QOS->qos->u.HttpCredentials->Flags & RPC_C_HTTP_FLAG_USE_SSL);
}

static RPC_STATUS set_auth_cookie(RpcConnection_http *httpc, const WCHAR *value)
{
    static WCHAR httpW[] = L"http";
    static WCHAR httpsW[] = L"https";
    URL_COMPONENTSW uc;
    DWORD len;
    WCHAR *url;
    BOOL ret;

    if (!value) return RPC_S_OK;

    uc.dwStructSize     = sizeof(uc);
    uc.lpszScheme       = is_secure(httpc) ? httpsW : httpW;
    uc.dwSchemeLength   = 0;
    uc.lpszHostName     = httpc->servername;
    uc.dwHostNameLength = 0;
    uc.nPort            = 0;
    uc.lpszUserName     = NULL;
    uc.dwUserNameLength = 0;
    uc.lpszPassword     = NULL;
    uc.dwPasswordLength = 0;
    uc.lpszUrlPath      = NULL;
    uc.dwUrlPathLength  = 0;
    uc.lpszExtraInfo    = NULL;
    uc.dwExtraInfoLength = 0;

    if (!InternetCreateUrlW(&uc, 0, NULL, &len) && (GetLastError() != ERROR_INSUFFICIENT_BUFFER))
        return RPC_S_SERVER_UNAVAILABLE;

    if (!(url = malloc(len))) return RPC_S_OUT_OF_MEMORY;

    len = len / sizeof(WCHAR) - 1;
    if (!InternetCreateUrlW(&uc, 0, url, &len))
    {
        free(url);
        return RPC_S_SERVER_UNAVAILABLE;
    }

    ret = InternetSetCookieW(url, NULL, value);
    free(url);
    if (!ret) return RPC_S_SERVER_UNAVAILABLE;

    return RPC_S_OK;
}

static RPC_STATUS rpcrt4_ncacn_http_open(RpcConnection* Connection)
{
    RpcConnection_http *httpc = (RpcConnection_http *)Connection;
    static const WCHAR wszRpcProxyPrefix[] = L"/rpc/rpcproxy.dll?";
    LPCWSTR wszAcceptTypes[] = { L"application/rpc", NULL };
    DWORD flags;
    WCHAR *url;
    RPC_STATUS status;
    BOOL secure, credentials;
    HttpTimerThreadData *timer_data;
    HANDLE thread;

    TRACE("(%s, %s)\n", Connection->NetworkAddr, Connection->Endpoint);

    if (Connection->server)
    {
        ERR("ncacn_http servers not supported yet\n");
        return RPC_S_SERVER_UNAVAILABLE;
    }

    if (httpc->in_request)
        return RPC_S_OK;

    httpc->async_data->completion_event = CreateEventW(NULL, FALSE, FALSE, NULL);

    if ((status = UuidCreate(&httpc->connection_uuid))) return status;
    if ((status = UuidCreate(&httpc->in_pipe_uuid))) return status;
    if ((status = UuidCreate(&httpc->out_pipe_uuid))) return status;

    status = rpcrt4_http_internet_connect(httpc);
    if (status != RPC_S_OK)
        return status;

    url = malloc(sizeof(wszRpcProxyPrefix) +
                 (strlen(Connection->NetworkAddr) + 1 + strlen(Connection->Endpoint)) * sizeof(WCHAR));
    if (!url)
        return RPC_S_OUT_OF_MEMORY;
    memcpy(url, wszRpcProxyPrefix, sizeof(wszRpcProxyPrefix));
    MultiByteToWideChar(CP_ACP, 0, Connection->NetworkAddr, -1, url+ARRAY_SIZE(wszRpcProxyPrefix)-1,
                        strlen(Connection->NetworkAddr)+1);
    lstrcatW(url, L":");
    MultiByteToWideChar(CP_ACP, 0, Connection->Endpoint, -1, url+lstrlenW(url), strlen(Connection->Endpoint)+1);

    secure = is_secure(httpc);
    credentials = has_credentials(httpc);

    flags = INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_PRAGMA_NOCACHE | INTERNET_FLAG_NO_CACHE_WRITE |
            INTERNET_FLAG_NO_AUTO_REDIRECT;
    if (secure) flags |= INTERNET_FLAG_SECURE;
    if (credentials) flags |= INTERNET_FLAG_NO_AUTH;

    status = set_auth_cookie(httpc, Connection->CookieAuth);
    if (status != RPC_S_OK)
    {
        free(url);
        return status;
    }
    httpc->in_request = HttpOpenRequestW(httpc->session, L"RPC_IN_DATA", url, NULL, NULL, wszAcceptTypes,
                                         flags, (DWORD_PTR)httpc->async_data);
    if (!httpc->in_request)
    {
        ERR("HttpOpenRequestW failed with error %ld\n", GetLastError());
        free(url);
        return RPC_S_SERVER_UNAVAILABLE;
    }

    if (credentials)
    {
        status = authorize_request(httpc, httpc->in_request);
        if (status != RPC_S_OK)
        {
            free(url);
            return status;
        }
        status = rpcrt4_http_check_response(httpc->in_request);
        if (status != RPC_S_OK)
        {
            free(url);
            return status;
        }
        drain_content(httpc->in_request, httpc->async_data, httpc->cancel_event);
    }

    httpc->out_request = HttpOpenRequestW(httpc->session, L"RPC_OUT_DATA", url, NULL, NULL, wszAcceptTypes,
                                          flags, (DWORD_PTR)httpc->async_data);
    free(url);
    if (!httpc->out_request)
    {
        ERR("HttpOpenRequestW failed with error %ld\n", GetLastError());
        return RPC_S_SERVER_UNAVAILABLE;
    }

    if (credentials)
    {
        status = authorize_request(httpc, httpc->out_request);
        if (status != RPC_S_OK)
            return status;
    }

    status = rpcrt4_http_prepare_in_pipe(httpc->in_request, httpc->async_data, httpc->cancel_event,
                                         &httpc->connection_uuid, &httpc->in_pipe_uuid,
                                         &Connection->assoc->http_uuid, credentials);
    if (status != RPC_S_OK)
        return status;

    status = rpcrt4_http_prepare_out_pipe(httpc->out_request, httpc->async_data, httpc->cancel_event,
                                          &httpc->connection_uuid, &httpc->out_pipe_uuid,
                                          &httpc->flow_control_increment, credentials);
    if (status != RPC_S_OK)
        return status;

    httpc->flow_control_mark = httpc->flow_control_increment / 2;
    httpc->last_sent_time = GetTickCount();
    httpc->timer_cancelled = CreateEventW(NULL, FALSE, FALSE, NULL);

    timer_data = malloc(sizeof(*timer_data));
    if (!timer_data)
        return ERROR_OUTOFMEMORY;
    timer_data->timer_param = httpc->in_request;
    timer_data->last_sent_time = &httpc->last_sent_time;
    timer_data->timer_cancelled = httpc->timer_cancelled;
    /* FIXME: should use CreateTimerQueueTimer when implemented */
    thread = CreateThread(NULL, 0, rpcrt4_http_timer_thread, timer_data, 0, NULL);
    if (!thread)
    {
        free(timer_data);
        return GetLastError();
    }
    CloseHandle(thread);

    return RPC_S_OK;
}

static RPC_STATUS rpcrt4_ncacn_http_handoff(RpcConnection *old_conn, RpcConnection *new_conn)
{
    assert(0);
    return RPC_S_SERVER_UNAVAILABLE;
}

static int rpcrt4_ncacn_http_read(RpcConnection *Connection,
                                void *buffer, unsigned int count)
{
  RpcConnection_http *httpc = (RpcConnection_http *) Connection;
  return rpcrt4_http_async_read(httpc->out_request, httpc->async_data, httpc->cancel_event, buffer, count);
}

static RPC_STATUS rpcrt4_ncacn_http_receive_fragment(RpcConnection *Connection, RpcPktHdr **Header, void **Payload)
{
  RpcConnection_http *httpc = (RpcConnection_http *) Connection;
  RPC_STATUS status;
  DWORD hdr_length;
  LONG dwRead;
  RpcPktCommonHdr common_hdr;

  *Header = NULL;

  TRACE("(%p, %p, %p)\n", Connection, Header, Payload);

again:
  /* read packet common header */
  dwRead = rpcrt4_ncacn_http_read(Connection, &common_hdr, sizeof(common_hdr));
  if (dwRead != sizeof(common_hdr)) {
    WARN("Short read of header, %ld bytes\n", dwRead);
    status = RPC_S_PROTOCOL_ERROR;
    goto fail;
  }
  if (!memcmp(&common_hdr, "HTTP/1.1", sizeof("HTTP/1.1")) ||
      !memcmp(&common_hdr, "HTTP/1.0", sizeof("HTTP/1.0")))
  {
    FIXME("server returned %s\n", debugstr_a((const char *)&common_hdr));
    status = RPC_S_PROTOCOL_ERROR;
    goto fail;
  }

  status = RPCRT4_ValidateCommonHeader(&common_hdr);
  if (status != RPC_S_OK) goto fail;

  hdr_length = RPCRT4_GetHeaderSize((RpcPktHdr*)&common_hdr);
  if (hdr_length == 0) {
    WARN("header length == 0\n");
    status = RPC_S_PROTOCOL_ERROR;
    goto fail;
  }

  *Header = malloc(hdr_length);
  if (!*Header)
  {
    status = RPC_S_OUT_OF_RESOURCES;
    goto fail;
  }
  memcpy(*Header, &common_hdr, sizeof(common_hdr));

  /* read the rest of packet header */
  dwRead = rpcrt4_ncacn_http_read(Connection, &(*Header)->common + 1, hdr_length - sizeof(common_hdr));
  if (dwRead != hdr_length - sizeof(common_hdr)) {
    WARN("bad header length, %ld bytes, hdr_length %ld\n", dwRead, hdr_length);
    status = RPC_S_PROTOCOL_ERROR;
    goto fail;
  }

  if (common_hdr.frag_len - hdr_length)
  {
    *Payload = malloc(common_hdr.frag_len - hdr_length);
    if (!*Payload)
    {
      status = RPC_S_OUT_OF_RESOURCES;
      goto fail;
    }

    dwRead = rpcrt4_ncacn_http_read(Connection, *Payload, common_hdr.frag_len - hdr_length);
    if (dwRead != common_hdr.frag_len - hdr_length)
    {
      WARN("bad data length, %ld/%ld\n", dwRead, common_hdr.frag_len - hdr_length);
      status = RPC_S_PROTOCOL_ERROR;
      goto fail;
    }
  }
  else
    *Payload = NULL;

  if ((*Header)->common.ptype == PKT_HTTP)
  {
    if (!RPCRT4_IsValidHttpPacket(*Header, *Payload, common_hdr.frag_len - hdr_length))
    {
      ERR("invalid http packet of length %d bytes\n", (*Header)->common.frag_len);
      status = RPC_S_PROTOCOL_ERROR;
      goto fail;
    }
    if ((*Header)->http.flags == 0x0001)
    {
      TRACE("http idle packet, waiting for real packet\n");
      if ((*Header)->http.num_data_items != 0)
      {
        ERR("HTTP idle packet should have no data items instead of %d\n", (*Header)->http.num_data_items);
        status = RPC_S_PROTOCOL_ERROR;
        goto fail;
      }
    }
    else if ((*Header)->http.flags == 0x0002)
    {
      ULONG bytes_transmitted;
      ULONG flow_control_increment;
      UUID pipe_uuid;
      status = RPCRT4_ParseHttpFlowControlHeader(*Header, *Payload,
                                                 Connection->server,
                                                 &bytes_transmitted,
                                                 &flow_control_increment,
                                                 &pipe_uuid);
      if (status != RPC_S_OK)
        goto fail;
      TRACE("received http flow control header (0x%lx, 0x%lx, %s)\n",
            bytes_transmitted, flow_control_increment, debugstr_guid(&pipe_uuid));
      /* FIXME: do something with parsed data */
    }
    else
    {
      FIXME("unrecognised http packet with flags 0x%04x\n", (*Header)->http.flags);
      status = RPC_S_PROTOCOL_ERROR;
      goto fail;
    }
    free(*Header);
    *Header = NULL;
    free(*Payload);
    *Payload = NULL;
    goto again;
  }

  /* success */
  status = RPC_S_OK;

  httpc->bytes_received += common_hdr.frag_len;

  TRACE("httpc->bytes_received = 0x%lx\n", httpc->bytes_received);

  if (httpc->bytes_received > httpc->flow_control_mark)
  {
    RpcPktHdr *hdr = RPCRT4_BuildHttpFlowControlHeader(httpc->common.server,
                                                       httpc->bytes_received,
                                                       httpc->flow_control_increment,
                                                       &httpc->out_pipe_uuid);
    if (hdr)
    {
      DWORD bytes_written;
      BOOL ret2;
      TRACE("sending flow control packet at 0x%lx\n", httpc->bytes_received);
      ret2 = InternetWriteFile(httpc->in_request, hdr, hdr->common.frag_len, &bytes_written);
      free(hdr);
      if (ret2)
        httpc->flow_control_mark = httpc->bytes_received + httpc->flow_control_increment / 2;
    }
  }

fail:
  if (status != RPC_S_OK) {
    free(*Header);
    *Header = NULL;
    free(*Payload);
    *Payload = NULL;
  }
  return status;
}

static int rpcrt4_ncacn_http_write(RpcConnection *Connection,
                                 const void *buffer, unsigned int count)
{
  RpcConnection_http *httpc = (RpcConnection_http *) Connection;
  DWORD bytes_written;
  BOOL ret;

  httpc->last_sent_time = ~0U; /* disable idle packet sending */
  ret = InternetWriteFile(httpc->in_request, buffer, count, &bytes_written);
  httpc->last_sent_time = GetTickCount();
  TRACE("%p %p %u -> %s\n", httpc->in_request, buffer, count, ret ? "TRUE" : "FALSE");
  return ret ? bytes_written : -1;
}

static int rpcrt4_ncacn_http_close(RpcConnection *Connection)
{
  RpcConnection_http *httpc = (RpcConnection_http *) Connection;

  TRACE("\n");

  SetEvent(httpc->timer_cancelled);
  if (httpc->in_request)
    InternetCloseHandle(httpc->in_request);
  httpc->in_request = NULL;
  if (httpc->out_request)
    InternetCloseHandle(httpc->out_request);
  httpc->out_request = NULL;
  if (httpc->app_info)
    InternetCloseHandle(httpc->app_info);
  httpc->app_info = NULL;
  if (httpc->session)
    InternetCloseHandle(httpc->session);
  httpc->session = NULL;
  RpcHttpAsyncData_Release(httpc->async_data);
  if (httpc->cancel_event)
    CloseHandle(httpc->cancel_event);
  free(httpc->servername);
  httpc->servername = NULL;

  return 0;
}

static void rpcrt4_ncacn_http_close_read(RpcConnection *conn)
{
    rpcrt4_ncacn_http_close(conn); /* FIXME */
}

static void rpcrt4_ncacn_http_cancel_call(RpcConnection *Connection)
{
  RpcConnection_http *httpc = (RpcConnection_http *) Connection;

  SetEvent(httpc->cancel_event);
}

static RPC_STATUS rpcrt4_ncacn_http_is_server_listening(const char *endpoint)
{
    FIXME("\n");
    return RPC_S_ACCESS_DENIED;
}

static int rpcrt4_ncacn_http_wait_for_incoming_data(RpcConnection *Connection)
{
  RpcConnection_http *httpc = (RpcConnection_http *) Connection;
  BOOL ret;
  RPC_STATUS status;

  prepare_async_request(httpc->async_data);
  ret = InternetQueryDataAvailable(httpc->out_request,
    &httpc->async_data->inet_buffers.dwBufferLength, IRF_ASYNC, 0);
  status = wait_async_request(httpc->async_data, ret, httpc->cancel_event);
  return status == RPC_S_OK ? 0 : -1;
}

static size_t rpcrt4_ncacn_http_get_top_of_tower(unsigned char *tower_data,
                                                 const char *networkaddr,
                                                 const char *endpoint)
{
    return rpcrt4_ip_tcp_get_top_of_tower(tower_data, networkaddr,
                                          EPM_PROTOCOL_HTTP, endpoint);
}

static RPC_STATUS rpcrt4_ncacn_http_parse_top_of_tower(const unsigned char *tower_data,
                                                       size_t tower_size,
                                                       char **networkaddr,
                                                       char **endpoint)
{
    return rpcrt4_ip_tcp_parse_top_of_tower(tower_data, tower_size,
                                            networkaddr, EPM_PROTOCOL_HTTP,
                                            endpoint);
}

static const struct connection_ops conn_protseq_list[] = {
  { "ncacn_np",
    { EPM_PROTOCOL_NCACN, EPM_PROTOCOL_SMB },
    rpcrt4_conn_np_alloc,
    rpcrt4_ncacn_np_open,
    rpcrt4_ncacn_np_handoff,
    rpcrt4_conn_np_read,
    rpcrt4_conn_np_write,
    rpcrt4_conn_np_close,
    rpcrt4_conn_np_close_read,
    rpcrt4_conn_np_cancel_call,
    rpcrt4_ncacn_np_is_server_listening,
    rpcrt4_conn_np_wait_for_incoming_data,
    rpcrt4_ncacn_np_get_top_of_tower,
    rpcrt4_ncacn_np_parse_top_of_tower,
    NULL,
    RPCRT4_default_is_authorized,
    RPCRT4_default_authorize,
    RPCRT4_default_secure_packet,
    rpcrt4_conn_np_impersonate_client,
    rpcrt4_conn_np_revert_to_self,
    RPCRT4_default_inquire_auth_client,
#ifdef __REACTOS__
    /* The process at the client end, as the pipe recorded it when it was opened (a local caller) */
    rpcrt4_ncalrpc_inquire_client_pid,
#else
    NULL,
#endif
    rpcrt4_conn_np_is_idle_alive
  },
  { "ncalrpc",
    { EPM_PROTOCOL_NCALRPC, EPM_PROTOCOL_PIPE },
    rpcrt4_conn_np_alloc,
    rpcrt4_ncalrpc_open,
    rpcrt4_ncalrpc_handoff,
    rpcrt4_conn_np_read,
    rpcrt4_conn_np_write,
    rpcrt4_conn_np_close,
    rpcrt4_conn_np_close_read,
    rpcrt4_conn_np_cancel_call,
    rpcrt4_ncalrpc_np_is_server_listening,
    rpcrt4_conn_np_wait_for_incoming_data,
    rpcrt4_ncalrpc_get_top_of_tower,
    rpcrt4_ncalrpc_parse_top_of_tower,
    NULL,
    rpcrt4_ncalrpc_is_authorized,
    rpcrt4_ncalrpc_authorize,
    rpcrt4_ncalrpc_secure_packet,
    rpcrt4_conn_np_impersonate_client,
    rpcrt4_conn_np_revert_to_self,
    rpcrt4_ncalrpc_inquire_auth_client,
    rpcrt4_ncalrpc_inquire_client_pid,
    rpcrt4_conn_np_is_idle_alive
  },
  { "ncacn_ip_tcp",
    { EPM_PROTOCOL_NCACN, EPM_PROTOCOL_TCP },
    rpcrt4_conn_tcp_alloc,
    rpcrt4_ncacn_ip_tcp_open,
    rpcrt4_conn_tcp_handoff,
    rpcrt4_conn_tcp_read,
    rpcrt4_conn_tcp_write,
    rpcrt4_conn_tcp_close,
    rpcrt4_conn_tcp_close_read,
    rpcrt4_conn_tcp_cancel_call,
    rpcrt4_conn_tcp_is_server_listening,
    rpcrt4_conn_tcp_wait_for_incoming_data,
    rpcrt4_ncacn_ip_tcp_get_top_of_tower,
    rpcrt4_ncacn_ip_tcp_parse_top_of_tower,
    NULL,
    RPCRT4_default_is_authorized,
    RPCRT4_default_authorize,
    RPCRT4_default_secure_packet,
    RPCRT4_default_impersonate_client,
    RPCRT4_default_revert_to_self,
    RPCRT4_default_inquire_auth_client,
    NULL,
    rpcrt4_conn_tcp_is_idle_alive
  },
  { "ncacn_http",
    { EPM_PROTOCOL_NCACN, EPM_PROTOCOL_HTTP },
    rpcrt4_ncacn_http_alloc,
    rpcrt4_ncacn_http_open,
    rpcrt4_ncacn_http_handoff,
    rpcrt4_ncacn_http_read,
    rpcrt4_ncacn_http_write,
    rpcrt4_ncacn_http_close,
    rpcrt4_ncacn_http_close_read,
    rpcrt4_ncacn_http_cancel_call,
    rpcrt4_ncacn_http_is_server_listening,
    rpcrt4_ncacn_http_wait_for_incoming_data,
    rpcrt4_ncacn_http_get_top_of_tower,
    rpcrt4_ncacn_http_parse_top_of_tower,
    rpcrt4_ncacn_http_receive_fragment,
    RPCRT4_default_is_authorized,
    RPCRT4_default_authorize,
    RPCRT4_default_secure_packet,
    RPCRT4_default_impersonate_client,
    RPCRT4_default_revert_to_self,
    RPCRT4_default_inquire_auth_client,
    NULL
  },
};


static const struct protseq_ops protseq_list[] =
{
    {
        "ncacn_np",
        rpcrt4_protseq_np_alloc,
        rpcrt4_protseq_np_signal_state_changed,
        rpcrt4_protseq_np_get_wait_array,
        rpcrt4_protseq_np_free_wait_array,
        rpcrt4_protseq_np_wait_for_new_connection,
        rpcrt4_protseq_ncacn_np_open_endpoint,
    },
    {
        "ncalrpc",
        rpcrt4_protseq_np_alloc,
        rpcrt4_protseq_np_signal_state_changed,
        rpcrt4_protseq_np_get_wait_array,
        rpcrt4_protseq_np_free_wait_array,
        rpcrt4_protseq_np_wait_for_new_connection,
        rpcrt4_protseq_ncalrpc_open_endpoint,
    },
    {
        "ncacn_ip_tcp",
        rpcrt4_protseq_sock_alloc,
        rpcrt4_protseq_sock_signal_state_changed,
        rpcrt4_protseq_sock_get_wait_array,
        rpcrt4_protseq_sock_free_wait_array,
        rpcrt4_protseq_sock_wait_for_new_connection,
        rpcrt4_protseq_ncacn_ip_tcp_open_endpoint,
    },
};

const struct protseq_ops *rpcrt4_get_protseq_ops(const char *protseq)
{
  unsigned int i;
  for(i = 0; i < ARRAY_SIZE(protseq_list); i++)
    if (!strcmp(protseq_list[i].name, protseq))
      return &protseq_list[i];
  return NULL;
}

static const struct connection_ops *rpcrt4_get_conn_protseq_ops(const char *protseq)
{
    unsigned int i;
    for(i = 0; i < ARRAY_SIZE(conn_protseq_list); i++)
        if (!strcmp(conn_protseq_list[i].name, protseq))
            return &conn_protseq_list[i];
    return NULL;
}

/**** interface to rest of code ****/

RPC_STATUS RPCRT4_OpenClientConnection(RpcConnection* Connection)
{
  TRACE("(Connection == ^%p)\n", Connection);

  assert(!Connection->server);
  return Connection->ops->open_connection_client(Connection);
}

RPC_STATUS RPCRT4_CloseConnection(RpcConnection* Connection)
{
  TRACE("(Connection == ^%p)\n", Connection);
  if (SecIsValidHandle(&Connection->ctx))
  {
    DeleteSecurityContext(&Connection->ctx);
    SecInvalidateHandle(&Connection->ctx);
  }
  rpcrt4_conn_close(Connection);
  return RPC_S_OK;
}

RPC_STATUS RPCRT4_CreateConnection(RpcConnection** Connection, BOOL server,
    LPCSTR Protseq, LPCSTR NetworkAddr, LPCSTR Endpoint,
    LPCWSTR NetworkOptions, RpcAuthInfo* AuthInfo, RpcQualityOfService *QOS, LPCWSTR CookieAuth)
{
  static LONG next_id;
  const struct connection_ops *ops;
  RpcConnection* NewConnection;

  ops = rpcrt4_get_conn_protseq_ops(Protseq);
  if (!ops)
  {
    FIXME("not supported for protseq %s\n", Protseq);
    return RPC_S_PROTSEQ_NOT_SUPPORTED;
  }

  NewConnection = ops->alloc();
  if (!NewConnection)
  {
    WARN("no connection object for protseq %s\n", Protseq);
    return RPC_S_OUT_OF_MEMORY;
  }
  NewConnection->ref = 1;
  NewConnection->server = server;
  NewConnection->ops = ops;
  NewConnection->NetworkAddr = strdup(NetworkAddr);
  NewConnection->Endpoint = strdup(Endpoint);
  NewConnection->NetworkOptions = wcsdup(NetworkOptions);
  NewConnection->CookieAuth = wcsdup(CookieAuth);
  NewConnection->MaxTransmissionSize = RPC_MAX_PACKET_SIZE;
  NewConnection->NextCallId = 1;

  SecInvalidateHandle(&NewConnection->ctx);
  if (AuthInfo) RpcAuthInfo_AddRef(AuthInfo);
  NewConnection->AuthInfo = AuthInfo;
  NewConnection->auth_context_id = InterlockedIncrement( &next_id );
  if (QOS) RpcQualityOfService_AddRef(QOS);
  NewConnection->QOS = QOS;

  list_init(&NewConnection->conn_pool_entry);
  list_init(&NewConnection->protseq_entry);

  TRACE("connection: %p\n", NewConnection);
  *Connection = NewConnection;

  return RPC_S_OK;
}

static RpcConnection *rpcrt4_spawn_connection(RpcConnection *old_connection)
{
    RpcConnection *connection;
    RPC_STATUS err;

    err = RPCRT4_CreateConnection(&connection, old_connection->server, rpcrt4_conn_get_name(old_connection),
                                  old_connection->NetworkAddr, old_connection->Endpoint, NULL,
                                  old_connection->AuthInfo, old_connection->QOS, old_connection->CookieAuth);
    if (err != RPC_S_OK)
        return NULL;

    rpcrt4_conn_handoff(old_connection, connection);
    connection->com_endpoint = old_connection->com_endpoint;
    if (old_connection->protseq)
    {
        EnterCriticalSection(&old_connection->protseq->cs);
        connection->protseq = old_connection->protseq;
        list_add_tail(&old_connection->protseq->connections, &connection->protseq_entry);
        LeaveCriticalSection(&old_connection->protseq->cs);
    }
    return connection;
}

void rpcrt4_conn_release_and_wait(RpcConnection *connection)
{
    HANDLE event = NULL;

    if (connection->ref > 1)
        event = connection->wait_release = CreateEventW(NULL, TRUE, FALSE, NULL);

    RPCRT4_ReleaseConnection(connection);

    if(event)
    {
        WaitForSingleObject(event, INFINITE);
        CloseHandle(event);
    }
}

/* TRUE if the client of a server connection counts as local for RPC_IF_ALLOW_LOCAL_ONLY. ncalrpc is local by
 * definition. A named pipe has no other clients here (there is no file server to carry a pipe over the network; if
 * one is added, ask the pipe for the client's computer name instead). A TCP client never is, as on Windows 10
 * (measured: a client on the loopback address or the machine's own address is refused too); every transport not
 * listed is remote. */
BOOL RPCRT4_IsLocalClient(RpcConnection *conn)
{
    if (!conn || !conn->ops || !conn->ops->name) return FALSE;
    return !strcmp(conn->ops->name, "ncalrpc") || !strcmp(conn->ops->name, "ncacn_np");
}

#ifdef __REACTOS__
/*
 * Whether the holder of Token would be let into an endpoint that has the default descriptor (the one rpcrt4 gives an
 * endpoint when the program gives none): the same descriptor and the same access check as the open of its pipe. The
 * descriptor is made once; the owner is the group (an access check needs one, and it adds nothing to the rights asked).
 * Fails closed: every error is "no".
 */
BOOL RPCRT4_DefaultEndpointAdmits(HANDLE Token)
{
    static PSECURITY_DESCRIPTOR volatile Checked;
    static const GENERIC_MAPPING Mapping =
        { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
    PSECURITY_DESCRIPTOR Descriptor = Checked;
    PRIVILEGE_SET Privileges;
    DWORD PrivilegesLength = sizeof(Privileges), Granted = 0;
    BOOL Status = FALSE;

    if (!Descriptor)
    {
        PSECURITY_DESCRIPTOR Relative = NULL, Absolute;
        PACL Dacl = NULL, Sacl = NULL;
        PSID Group = NULL;
        BOOL Present, Defaulted, Done;

        if (rpcrt4_create_pipe_security(&Relative) != ERROR_SUCCESS)
            return FALSE;
        Absolute = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(SECURITY_DESCRIPTOR));
        Done = Absolute != NULL &&
               InitializeSecurityDescriptor(Absolute, SECURITY_DESCRIPTOR_REVISION) &&
               GetSecurityDescriptorGroup(Relative, &Group, &Defaulted) && Group &&
               GetSecurityDescriptorDacl(Relative, &Present, &Dacl, &Defaulted) && Present && Dacl &&
               SetSecurityDescriptorOwner(Absolute, Group, FALSE) &&
               SetSecurityDescriptorGroup(Absolute, Group, FALSE) &&
               SetSecurityDescriptorDacl(Absolute, TRUE, Dacl, FALSE);
        if (Done && GetSecurityDescriptorSacl(Relative, &Present, &Sacl, &Defaulted) && Present && Sacl)
            Done = SetSecurityDescriptorSacl(Absolute, TRUE, Sacl, FALSE);
        if (!Done)
        {
            HeapFree(GetProcessHeap(), 0, Absolute);
            HeapFree(GetProcessHeap(), 0, Relative);
            return FALSE;
        }
        /* Absolute points into Relative: both live as long as the process */
        Descriptor = InterlockedCompareExchangePointer((void * volatile *)&Checked, Absolute, NULL);
        if (Descriptor)
        {
            HeapFree(GetProcessHeap(), 0, Absolute);
            HeapFree(GetProcessHeap(), 0, Relative);
        }
        else
            Descriptor = Absolute;
    }

    if (!AccessCheck(Descriptor, Token, RPC_PIPE_CLIENT_ACCESS, (PGENERIC_MAPPING)&Mapping, &Privileges,
                     &PrivilegesLength, &Granted, &Status))
        return FALSE;
    return Status;
}
#endif

RpcConnection *RPCRT4_GrabConnection(RpcConnection *connection)
{
    LONG ref = InterlockedIncrement(&connection->ref);
    TRACE("%p ref=%lu\n", connection, ref);
    return connection;
}

void RPCRT4_ReleaseConnection(RpcConnection *connection)
{
    LONG ref;

    /* protseq stores a list of active connections, but does not own references to them.
     * It may need to grab a connection from the list, which could lead to a race if
     * connection is being released, but not yet removed from the list. We handle that
     * by synchronizing on CS here. */
    if (connection->protseq)
    {
        EnterCriticalSection(&connection->protseq->cs);
        ref = InterlockedDecrement(&connection->ref);
        if (!ref)
            list_remove(&connection->protseq_entry);
        LeaveCriticalSection(&connection->protseq->cs);
    }
    else
    {
        ref = InterlockedDecrement(&connection->ref);
    }

    TRACE("%p ref=%lu\n", connection, ref);

    if (!ref)
    {
        RPCRT4_CloseConnection(connection);
        free(connection->Endpoint);
        free(connection->NetworkAddr);
        free(connection->NetworkOptions);
        free(connection->CookieAuth);
        free(connection->client_principal);
        if (connection->AuthInfo) RpcAuthInfo_Release(connection->AuthInfo);
        if (connection->QOS) RpcQualityOfService_Release(connection->QOS);

        /* server-only */
        while (connection->if_cb_cache)
        {
            struct rpc_if_cb_result *r = connection->if_cb_cache;
            connection->if_cb_cache = r->next;
            free(r);
        }
        if (connection->server_binding) RPCRT4_ReleaseBinding(connection->server_binding);
        else if (connection->assoc) RpcAssoc_ConnectionReleased(connection->assoc);

        if (connection->wait_release) SetEvent(connection->wait_release);

        free(connection);
    }
}

RPC_STATUS RPCRT4_IsServerListening(const char *protseq, const char *endpoint)
{
  const struct connection_ops *ops;

  ops = rpcrt4_get_conn_protseq_ops(protseq);
  if (!ops)
  {
    FIXME("not supported for protseq %s\n", protseq);
    return RPC_S_INVALID_BINDING;
  }

  return ops->is_server_listening(endpoint);
}

RPC_STATUS RpcTransport_GetTopOfTower(unsigned char *tower_data,
                                      size_t *tower_size,
                                      const char *protseq,
                                      const char *networkaddr,
                                      const char *endpoint)
{
    twr_empty_floor_t *protocol_floor;
    const struct connection_ops *protseq_ops = rpcrt4_get_conn_protseq_ops(protseq);

    *tower_size = 0;

    if (!protseq_ops)
        return RPC_S_INVALID_RPC_PROTSEQ;

    if (!tower_data)
    {
        *tower_size = sizeof(*protocol_floor);
        *tower_size += protseq_ops->get_top_of_tower(NULL, networkaddr, endpoint);
        return RPC_S_OK;
    }

    protocol_floor = (twr_empty_floor_t *)tower_data;
    protocol_floor->count_lhs = sizeof(protocol_floor->protid);
    protocol_floor->protid = protseq_ops->epm_protocols[0];
    protocol_floor->count_rhs = 0;

    tower_data += sizeof(*protocol_floor);

    *tower_size = protseq_ops->get_top_of_tower(tower_data, networkaddr, endpoint);
    if (!*tower_size)
        return EPT_S_NOT_REGISTERED;

    *tower_size += sizeof(*protocol_floor);

    return RPC_S_OK;
}

RPC_STATUS RpcTransport_ParseTopOfTower(const unsigned char *tower_data,
                                        size_t tower_size,
                                        char **protseq,
                                        char **networkaddr,
                                        char **endpoint)
{
    const twr_empty_floor_t *protocol_floor;
    const twr_empty_floor_t *floor4;
    const struct connection_ops *protseq_ops = NULL;
    RPC_STATUS status;
    unsigned int i;

    if (tower_size < sizeof(*protocol_floor))
        return EPT_S_NOT_REGISTERED;

    protocol_floor = (const twr_empty_floor_t *)tower_data;
    tower_data += sizeof(*protocol_floor);
    tower_size -= sizeof(*protocol_floor);
    if ((protocol_floor->count_lhs != sizeof(protocol_floor->protid)) ||
        (protocol_floor->count_rhs > tower_size))
        return EPT_S_NOT_REGISTERED;
    tower_data += protocol_floor->count_rhs;
    tower_size -= protocol_floor->count_rhs;

    floor4 = (const twr_empty_floor_t *)tower_data;
    if ((tower_size < sizeof(*floor4)) ||
        (floor4->count_lhs != sizeof(floor4->protid)))
        return EPT_S_NOT_REGISTERED;

    for(i = 0; i < ARRAY_SIZE(conn_protseq_list); i++)
        if ((protocol_floor->protid == conn_protseq_list[i].epm_protocols[0]) &&
            (floor4->protid == conn_protseq_list[i].epm_protocols[1]))
        {
            protseq_ops = &conn_protseq_list[i];
            break;
        }

    if (!protseq_ops)
        return EPT_S_NOT_REGISTERED;

    status = protseq_ops->parse_top_of_tower(tower_data, tower_size, networkaddr, endpoint);

    if ((status == RPC_S_OK) && protseq)
    {
        *protseq = I_RpcAllocate(strlen(protseq_ops->name) + 1);
        strcpy(*protseq, protseq_ops->name);
    }

    return status;
}

/***********************************************************************
 *             RpcNetworkIsProtseqValidW (RPCRT4.@)
 *
 * Checks if the given protocol sequence is known by the RPC system.
 * If it is, returns RPC_S_OK, otherwise RPC_S_PROTSEQ_NOT_SUPPORTED.
 *
 */
RPC_STATUS WINAPI RpcNetworkIsProtseqValidW(RPC_WSTR protseq)
{
  char ps[0x10];

  WideCharToMultiByte(CP_ACP, 0, protseq, -1,
                      ps, sizeof ps, NULL, NULL);
  if (rpcrt4_get_conn_protseq_ops(ps))
    return RPC_S_OK;

  FIXME("Unknown protseq %s\n", debugstr_w(protseq));

  return RPC_S_INVALID_RPC_PROTSEQ;
}

/***********************************************************************
 *             RpcNetworkIsProtseqValidA (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcNetworkIsProtseqValidA(RPC_CSTR protseq)
{
  UNICODE_STRING protseqW;

  if (RtlCreateUnicodeStringFromAsciiz(&protseqW, (char*)protseq))
  {
    RPC_STATUS ret = RpcNetworkIsProtseqValidW(protseqW.Buffer);
    RtlFreeUnicodeString(&protseqW);
    return ret;
  }
  return RPC_S_OUT_OF_MEMORY;
}

/***********************************************************************
 *             RpcProtseqVectorFreeA (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcProtseqVectorFreeA(RPC_PROTSEQ_VECTORA **protseqs)
{
  TRACE("(%p)\n", protseqs);

  if (*protseqs)
  {
    unsigned int i;
    for (i = 0; i < (*protseqs)->Count; i++)
      free((*protseqs)->Protseq[i]);
    free(*protseqs);
    *protseqs = NULL;
  }
  return RPC_S_OK;
}

/***********************************************************************
 *             RpcProtseqVectorFreeW (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcProtseqVectorFreeW(RPC_PROTSEQ_VECTORW **protseqs)
{
  TRACE("(%p)\n", protseqs);

  if (*protseqs)
  {
    unsigned int i;
    for (i = 0; i < (*protseqs)->Count; i++)
      free((*protseqs)->Protseq[i]);
    free(*protseqs);
    *protseqs = NULL;
  }
  return RPC_S_OK;
}

/***********************************************************************
 *             RpcNetworkInqProtseqsW (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcNetworkInqProtseqsW( RPC_PROTSEQ_VECTORW** protseqs )
{
  RPC_PROTSEQ_VECTORW *pvector;
  unsigned int i;
  RPC_STATUS status = RPC_S_OUT_OF_MEMORY;

  TRACE("(%p)\n", protseqs);

  *protseqs = malloc(sizeof(RPC_PROTSEQ_VECTORW) + sizeof(unsigned short*) * ARRAY_SIZE(protseq_list));
  if (!*protseqs)
    goto end;
  pvector = *protseqs;
  pvector->Count = 0;
  for (i = 0; i < ARRAY_SIZE(protseq_list); i++)
  {
    pvector->Protseq[i] = malloc((strlen(protseq_list[i].name) + 1) * sizeof(unsigned short));
    if (pvector->Protseq[i] == NULL)
      goto end;
    MultiByteToWideChar(CP_ACP, 0, (CHAR*)protseq_list[i].name, -1,
      (WCHAR*)pvector->Protseq[i], strlen(protseq_list[i].name) + 1);
    pvector->Count++;
  }
  status = RPC_S_OK;

end:
  if (status != RPC_S_OK)
    RpcProtseqVectorFreeW(protseqs);
  return status;
}

/***********************************************************************
 *             RpcNetworkInqProtseqsA (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcNetworkInqProtseqsA(RPC_PROTSEQ_VECTORA** protseqs)
{
  RPC_PROTSEQ_VECTORA *pvector;
  unsigned int i;
  RPC_STATUS status = RPC_S_OUT_OF_MEMORY;

  TRACE("(%p)\n", protseqs);

  *protseqs = malloc(sizeof(RPC_PROTSEQ_VECTORW) + sizeof(unsigned char*) * ARRAY_SIZE(protseq_list));
  if (!*protseqs)
    goto end;
  pvector = *protseqs;
  pvector->Count = 0;
  for (i = 0; i < ARRAY_SIZE(protseq_list); i++)
  {
    pvector->Protseq[i] = malloc(strlen(protseq_list[i].name) + 1);
    if (pvector->Protseq[i] == NULL)
      goto end;
    strcpy((char*)pvector->Protseq[i], protseq_list[i].name);
    pvector->Count++;
  }
  status = RPC_S_OK;

end:
  if (status != RPC_S_OK)
    RpcProtseqVectorFreeA(protseqs);
  return status;
}
