/*
 * PROJECT:     Local Security Authority Server DLL
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        dll/win32/lsasrv/authport.c
 * PURPOSE:     LsaAuthenticationPort server routines
 * COPYRIGHT:   Copyright 2009 Eric Kohl
 */

#include "lsasrv.h"

#include <ndk/lpcfuncs.h>

static LIST_ENTRY LsapLogonContextList;

static HANDLE PortThreadHandle = NULL;
static HANDLE AuthPortHandle = NULL;

/*
 * The port context of a connection is an identifier, not the pointer to its LSAP_LOGON_CONTEXT: a
 * message queued for a connection can arrive after its context was freed (LPC_PORT_CLOSED after
 * LsaDeregisterLogonProcess) and the block can already belong to another connection.
 */
static ULONG_PTR LsapNextLogonContextId = 1;


/* FUNCTIONS ***************************************************************/

static
PLSAP_LOGON_CONTEXT
LsapFindLogonContext(
    _In_ PVOID PortContext)
{
    PLIST_ENTRY ListEntry;
    PLSAP_LOGON_CONTEXT Context;

    if (PortContext == NULL)
        return NULL;

    for (ListEntry = LsapLogonContextList.Flink;
         ListEntry != &LsapLogonContextList;
         ListEntry = ListEntry->Flink)
    {
        Context = CONTAINING_RECORD(ListEntry, LSAP_LOGON_CONTEXT, Entry);
        if (Context->ContextId == (ULONG_PTR)PortContext)
            return Context;
    }

    return NULL;
}


/* Releases a connection: its handles and its context. */
static VOID
LsapDestroyLogonContext(PLSAP_LOGON_CONTEXT LogonContext)
{
    RemoveEntryList(&LogonContext->Entry);

    if (LogonContext->ClientProcessHandle != NULL)
        NtClose(LogonContext->ClientProcessHandle);
    if (LogonContext->ConnectionHandle != NULL)
        NtClose(LogonContext->ConnectionHandle);

    RtlFreeHeap(RtlGetProcessHeap(), 0, LogonContext);
}


static NTSTATUS
LsapDeregisterLogonProcess(PLSA_API_MSG RequestMsg,
                           PLSAP_LOGON_CONTEXT LogonContext)
{
    TRACE("LsapDeregisterLogonProcess(%p %p)\n", RequestMsg, LogonContext);

    LsapDestroyLogonContext(LogonContext);

    return STATUS_SUCCESS;
}


/* Does the token hold SeTcbPrivilege (enabled or not)? */
static
BOOL
LsapTokenHoldsTcb(
    _In_ HANDLE TokenHandle)
{
    LUID TcbPrivilege = {SE_TCB_PRIVILEGE, 0};
    PTOKEN_PRIVILEGES Privileges = NULL;
    ULONG Size, i;
    BOOL Holds = FALSE;
    NTSTATUS Status;

    Status = NtQueryInformationToken(TokenHandle,
                                     TokenPrivileges,
                                     NULL,
                                     0,
                                     &Size);
    if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_TOO_SMALL)
        return FALSE;

    Privileges = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
    if (Privileges == NULL)
        return FALSE;

    Status = NtQueryInformationToken(TokenHandle,
                                     TokenPrivileges,
                                     Privileges,
                                     Size,
                                     &Size);
    if (NT_SUCCESS(Status))
    {
        for (i = 0; i < Privileges->PrivilegeCount; i++)
        {
            if (RtlEqualLuid(&Privileges->Privileges[i].Luid, &TcbPrivilege))
            {
                Holds = TRUE;
                break;
            }
        }
    }

    RtlFreeHeap(RtlGetProcessHeap(), 0, Privileges);

    return Holds;
}


/* Does the token of the client process hold SeTcbPrivilege? */
static
BOOL
LsapProcessHoldsTcb(
    _In_ HANDLE ProcessHandle)
{
    HANDLE TokenHandle;
    BOOL Holds;
    NTSTATUS Status;

    Status = NtOpenProcessToken(ProcessHandle,
                                TOKEN_QUERY,
                                &TokenHandle);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Holds = LsapTokenHoldsTcb(TokenHandle);
    NtClose(TokenHandle);

    return Holds;
}


static
BOOL
LsapIsTrustedClient(
    _In_ HANDLE ProcessHandle,
    _In_ PCLIENT_ID ClientId)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE ThreadHandle = NULL;
    HANDLE TokenHandle = NULL;
    BOOL Trusted = FALSE;
    NTSTATUS Status;

    /*
     * A thread that impersonates is judged by the token it impersonates. Only a thread that impersonates nobody
     * (STATUS_NO_TOKEN) is judged by its process; if the token of the thread cannot be opened for any other reason
     * (an anonymous level token, a token the LSA may not open), the caller is not trusted: its process may hold
     * privileges that the impersonated identity does not.
     */
    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    Status = NtOpenThread(&ThreadHandle,
                          THREAD_QUERY_INFORMATION,
                          &ObjectAttributes,
                          ClientId);
    if (!NT_SUCCESS(Status))
        goto done;

    Status = NtOpenThreadTokenEx(ThreadHandle,
                                 TOKEN_QUERY,
                                 TRUE,
                                 0,
                                 &TokenHandle);
    if (!NT_SUCCESS(Status))
    {
        if (Status != STATUS_NO_TOKEN)
            goto done;
        TokenHandle = NULL;
    }

    if (TokenHandle == NULL)
    {
        Status = NtOpenProcessToken(ProcessHandle,
                                    TOKEN_QUERY,
                                    &TokenHandle);
        if (!NT_SUCCESS(Status))
            goto done;
    }

    Trusted = LsapTokenHoldsTcb(TokenHandle);

done:
    if (TokenHandle != NULL)
        NtClose(TokenHandle);

    if (ThreadHandle != NULL)
        NtClose(ThreadHandle);

    return Trusted;
}


static NTSTATUS
LsapCheckLogonProcess(PLSA_API_MSG RequestMsg,
                      PLSAP_LOGON_CONTEXT *LogonContext)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE ProcessHandle = NULL;
    PLSAP_LOGON_CONTEXT Context = NULL;
    NTSTATUS Status;

    TRACE("LsapCheckLogonProcess(%p)\n", RequestMsg);

    TRACE("Client ID: %p %p\n", RequestMsg->h.ClientId.UniqueProcess, RequestMsg->h.ClientId.UniqueThread);

    InitializeObjectAttributes(&ObjectAttributes,
                               NULL,
                               0,
                               NULL,
                               NULL);

    Status = NtOpenProcess(&ProcessHandle,
                           PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION,
                           &ObjectAttributes,
                           &RequestMsg->h.ClientId);
    if (!NT_SUCCESS(Status))
    {
        TRACE("NtOpenProcess() failed (Status %lx)\n", Status);
        return Status;
    }

    /* Allocate the logon context */
    Context = RtlAllocateHeap(RtlGetProcessHeap(),
                              HEAP_ZERO_MEMORY,
                              sizeof(LSAP_LOGON_CONTEXT));
    if (Context == NULL)
    {
        NtClose(ProcessHandle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    TRACE("New LogonContext: %p\n", Context);

    Context->ClientProcessHandle = ProcessHandle;
    Context->ContextId = LsapNextLogonContextId++;

    switch (RequestMsg->ConnectInfo.TrustedCaller)
    {
        case NO:
            Context->TrustedCaller = FALSE;
            break;

        /* The client cannot vouch for itself: a claim to be trusted is checked like CHECK */
        case YES:
        case CHECK:
        default:
            Context->TrustedCaller = LsapIsTrustedClient(ProcessHandle, &RequestMsg->h.ClientId);

            /*
             * LsaRegisterLogonProcess is for callers that hold SeTcbPrivilege. A caller whose identity does
             * not hold it, in a process that does not hold it either, is refused: the connection fails with
             * STATUS_PORT_CONNECTION_REFUSED (as on Windows 10, where a process without the privilege is
             * refused whatever its thread impersonates). Such a caller uses LsaConnectUntrusted.
             * A thread of a process that holds the privilege but impersonates an identity that does not is
             * still accepted as an untrusted client.
             */
            if (!Context->TrustedCaller && !LsapProcessHoldsTcb(ProcessHandle))
            {
                TRACE("Logon process refused: the client does not hold SeTcbPrivilege\n");
                NtClose(ProcessHandle);
                RtlFreeHeap(RtlGetProcessHeap(), 0, Context);
                return STATUS_PORT_CONNECTION_REFUSED;
            }
            break;
    }

    TRACE("TrustedCaller: %u\n", Context->TrustedCaller);

    *LogonContext = Context;

    return STATUS_SUCCESS;
}


static NTSTATUS
LsapHandlePortConnection(PLSA_API_MSG RequestMsg)
{
    PLSAP_LOGON_CONTEXT LogonContext = NULL;
    HANDLE ConnectionHandle = NULL;
    BOOLEAN Accept;
    REMOTE_PORT_VIEW RemotePortView;
    NTSTATUS Status = STATUS_SUCCESS;

    TRACE("LsapHandlePortConnection(%p)\n", RequestMsg);

    TRACE("Logon Process Name: %s\n", RequestMsg->ConnectInfo.LogonProcessNameBuffer);

    if (RequestMsg->ConnectInfo.CreateContext != FALSE)
    {
        Status = LsapCheckLogonProcess(RequestMsg,
                                       &LogonContext);

        RequestMsg->ConnectInfo.OperationalMode = 0x43218765;

        RequestMsg->ConnectInfo.Status = Status;
    }
    else
    {
        /* A connection without a logon context (secur32 opens one per process for the logon session and
         * policy notification requests) still has a communication port handle here: it needs an entry too,
         * or the handle is never closed. It has no client process handle, which the requests of a logon
         * process need */
        LogonContext = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(LSAP_LOGON_CONTEXT));
        if (LogonContext == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;
        else
            LogonContext->ContextId = LsapNextLogonContextId++;
    }

    if (NT_SUCCESS(Status))
    {
        Accept = TRUE;
    }
    else
    {
        Accept = FALSE;
    }

    RemotePortView.Length = sizeof(REMOTE_PORT_VIEW);
    Status = NtAcceptConnectPort(&ConnectionHandle,
                                 (LogonContext != NULL) ? (PVOID)LogonContext->ContextId : NULL,
                                 &RequestMsg->h,
                                 Accept,
                                 NULL,
                                 &RemotePortView);
    if (!NT_SUCCESS(Status))
    {
        ERR("NtAcceptConnectPort failed (Status 0x%lx)\n", Status);

        /* The connection never existed, release what the check opened */
        if (LogonContext != NULL)
        {
            if (LogonContext->ClientProcessHandle != NULL)
                NtClose(LogonContext->ClientProcessHandle);
            RtlFreeHeap(RtlGetProcessHeap(), 0, LogonContext);
        }
        return Status;
    }

    /* A rejected connection has no handle and no use for the context */
    if (Accept == FALSE && LogonContext != NULL)
    {
        if (LogonContext->ClientProcessHandle != NULL)
            NtClose(LogonContext->ClientProcessHandle);
        RtlFreeHeap(RtlGetProcessHeap(), 0, LogonContext);
        LogonContext = NULL;
    }

    if (Accept != FALSE)
    {
        if (LogonContext != NULL)
        {
            LogonContext->ConnectionHandle = ConnectionHandle;

            InsertHeadList(&LsapLogonContextList,
                           &LogonContext->Entry);
        }

        Status = NtCompleteConnectPort(ConnectionHandle);
        if (!NT_SUCCESS(Status))
        {
            ERR("NtCompleteConnectPort failed (Status 0x%lx)\n", Status);
            return Status;
        }
    }

    return Status;
}


NTSTATUS WINAPI
AuthPortThreadRoutine(PVOID Param)
{
    PLSAP_LOGON_CONTEXT LogonContext;
    PVOID PortContext = NULL;
    PLSA_API_MSG ReplyMsg = NULL;
    LSA_API_MSG RequestMsg;
    ULONG FailureCount = 0;
    NTSTATUS Status;

    TRACE("AuthPortThreadRoutine() called\n");

    Status = STATUS_SUCCESS;

    for (;;)
    {
        TRACE("Reply: %p\n", ReplyMsg);
        Status = NtReplyWaitReceivePort(AuthPortHandle,
                                        &PortContext,
                                        (PPORT_MESSAGE)ReplyMsg,
                                        (PPORT_MESSAGE)&RequestMsg);
        if (!NT_SUCCESS(Status))
        {
            /*
             * This thread is the only server of the port and must not end: lsass does not survive it, and
             * no logon would be served. Failures here come from clients that end while they are served:
             * a reply that cannot be delivered (its client thread or process is gone; the call fails before
             * it receives) is dropped, and a receive that finds the request withdrawn by its dying client
             * (STATUS_UNSUCCESSFUL) is retried. A failure that persists is retried after a short pause.
             */
            if (ReplyMsg != NULL)
                ERR("The reply to a client could not be sent (Status 0x%lx), it is dropped\n", Status);
            else
                ERR("NtReplyWaitReceivePort() failed (Status 0x%lx)\n", Status);

            ReplyMsg = NULL;
            if (++FailureCount > 16)
            {
                LARGE_INTEGER Delay;
                Delay.QuadPart = -10 * 1000 * 10; /* 10 ms */
                NtDelayExecution(FALSE, &Delay);
            }
            continue;
        }
        FailureCount = 0;

        /* The message buffer is reused: what the caller did not send must not be read as its request (it was the
         * previous caller's message or its reply) */
        if ((ULONG)sizeof(PORT_MESSAGE) + RequestMsg.h.u1.s1.DataLength < sizeof(RequestMsg))
        {
            RtlZeroMemory((PUCHAR)&RequestMsg + sizeof(PORT_MESSAGE) + RequestMsg.h.u1.s1.DataLength,
                          sizeof(RequestMsg) - sizeof(PORT_MESSAGE) - RequestMsg.h.u1.s1.DataLength);
        }

        /* A connection that is gone (or has no context) is not found */
        LogonContext = (RequestMsg.h.u2.s2.Type == LPC_CONNECTION_REQUEST) ?
                       NULL : LsapFindLogonContext(PortContext);

        TRACE("Received message\n");

        switch (RequestMsg.h.u2.s2.Type)
        {
            case LPC_CONNECTION_REQUEST:
                TRACE("Port connection request\n");
                Status = LsapHandlePortConnection(&RequestMsg);
                ReplyMsg = NULL;
                break;

            case LPC_PORT_CLOSED:
                TRACE("Port closed\n");
                /* The client went away without LsaDeregisterLogonProcess */
                if (LogonContext != NULL)
                    LsapDestroyLogonContext(LogonContext);
                ReplyMsg = NULL;
                break;

            case LPC_CLIENT_DIED:
                TRACE("Client died\n");
                if (LogonContext != NULL)
                    LsapDestroyLogonContext(LogonContext);
                ReplyMsg = NULL;
                break;

            default:
                TRACE("Received request (ApiNumber: %lu)\n", RequestMsg.ApiNumber);

                /* These requests need the logon context of the connection (a connection made without one has
                 * an entry without a client process) */
                if ((LogonContext == NULL || LogonContext->ClientProcessHandle == NULL) &&
                    (RequestMsg.ApiNumber == LSASS_REQUEST_CALL_AUTHENTICATION_PACKAGE ||
                     RequestMsg.ApiNumber == LSASS_REQUEST_LOGON_USER ||
                     RequestMsg.ApiNumber == LSASS_REQUEST_LOOKUP_AUTHENTICATION_PACKAGE ||
                     RequestMsg.ApiNumber == LSASS_REQUEST_DEREGISTER_LOGON_PROCESS))
                {
                    RequestMsg.Status = STATUS_INVALID_HANDLE;
                    ReplyMsg = &RequestMsg;
                    break;
                }

                switch (RequestMsg.ApiNumber)
                {
                    case LSASS_REQUEST_CALL_AUTHENTICATION_PACKAGE:
                        RequestMsg.Status = LsapCallAuthenticationPackage(&RequestMsg,
                                                                          LogonContext);
                        ReplyMsg = &RequestMsg;
                        break;

                    case LSASS_REQUEST_DEREGISTER_LOGON_PROCESS:

                        ReplyMsg = &RequestMsg;
                        RequestMsg.Status = STATUS_SUCCESS;
                        NtReplyPort(AuthPortHandle,
                                    &ReplyMsg->h);

                        LsapDeregisterLogonProcess(&RequestMsg,
                                                   LogonContext);

                        ReplyMsg = NULL;
                        break;

                    case LSASS_REQUEST_LOGON_USER:
                        RequestMsg.Status = LsapLogonUser(&RequestMsg,
                                                          LogonContext);
                        ReplyMsg = &RequestMsg;
                        break;

                    case LSASS_REQUEST_LOOKUP_AUTHENTICATION_PACKAGE:
                        RequestMsg.Status = LsapLookupAuthenticationPackage(&RequestMsg,
                                                                            LogonContext);
                        ReplyMsg = &RequestMsg;
                        break;

                    case LSASS_REQUEST_ENUM_LOGON_SESSIONS:
                        RequestMsg.Status = LsapEnumLogonSessions(&RequestMsg);
                        ReplyMsg = &RequestMsg;
                        break;

                    case LSASS_REQUEST_GET_LOGON_SESSION_DATA:
                        RequestMsg.Status = LsapGetLogonSessionData(&RequestMsg);
                        ReplyMsg = &RequestMsg;
                        break;

                    case LSASS_REQUEST_POLICY_CHANGE_NOTIFY:
                        RequestMsg.Status = LsapRegisterNotification(&RequestMsg);
                        ReplyMsg = &RequestMsg;
                        break;

                    default:
                        RequestMsg.Status = STATUS_INVALID_SYSTEM_SERVICE;
                        ReplyMsg = &RequestMsg;
                        break;
                }

                break;
        }
    }

    return STATUS_SUCCESS;
}


typedef struct _LSAP_AUTH_PORT_SD
{
    SECURITY_DESCRIPTOR Sd;     /* the DACL follows */
} LSAP_AUTH_PORT_SD, *PLSAP_AUTH_PORT_SD;

static
NTSTATUS
LsapCreateAuthPortSd(
    _Out_ PLSAP_AUTH_PORT_SD *PortSd)
{
    PLSAP_AUTH_PORT_SD Sd;
    PACL Dacl;
    ULONG Length;
    NTSTATUS Status;

    Length = sizeof(ACL) + 3 * sizeof(ACCESS_ALLOWED_ACE) +
             RtlLengthSid(LsapLocalSystemSid) +
             RtlLengthSid(LsapAdministratorsSid) +
             RtlLengthSid(LsapWorldSid);

    Sd = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(SECURITY_DESCRIPTOR) + Length);
    if (Sd == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Dacl = (PACL)((PUCHAR)Sd + sizeof(SECURITY_DESCRIPTOR));

    Status = RtlCreateSecurityDescriptor(&Sd->Sd, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlCreateAcl(Dacl, Length, ACL_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, PORT_ALL_ACCESS, LsapLocalSystemSid);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, PORT_ALL_ACCESS, LsapAdministratorsSid);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, PORT_CONNECT | SYNCHRONIZE, LsapWorldSid);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(&Sd->Sd, TRUE, Dacl, FALSE);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Sd);
        return Status;
    }

    *PortSd = Sd;
    return STATUS_SUCCESS;
}


NTSTATUS
StartAuthenticationPort(VOID)
{
    PLSAP_AUTH_PORT_SD PortSd;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING PortName;
    DWORD ThreadId;
    UNICODE_STRING EventName;
    HANDLE EventHandle;
    NTSTATUS Status;

    TRACE("StartAuthenticationPort()\n");

    /* Initialize the logon context list */
    InitializeListHead(&LsapLogonContextList);

    RtlInitUnicodeString(&PortName,
                         L"\\LsaAuthenticationPort");

    /*
     * Anybody may connect (LsaConnectUntrusted needs no privilege, a service
     * account or a standard user included); what a caller may do is decided
     * per call, and by the trusted-caller check at the connection.
     * Without a descriptor the port took the default DACL of the lsass token
     * (SYSTEM and the Administrators) and NtConnectPort failed with
     * STATUS_ACCESS_DENIED for everybody else.
     */
    Status = LsapCreateAuthPortSd(&PortSd);
    if (!NT_SUCCESS(Status))
    {
        WARN("LsapCreateAuthPortSd() failed (Status %lx)\n", Status);
        return Status;
    }

    InitializeObjectAttributes(&ObjectAttributes,
                               &PortName,
                               0,
                               NULL,
                               &PortSd->Sd);

    Status = NtCreatePort(&AuthPortHandle,
                          &ObjectAttributes,
                          sizeof(LSA_CONNECTION_INFO),
                          sizeof(LSA_API_MSG),
                          sizeof(LSA_API_MSG) * 32);
    RtlFreeHeap(RtlGetProcessHeap(), 0, PortSd);
    if (!NT_SUCCESS(Status))
    {
        WARN("NtCreatePort() failed (Status %lx)\n", Status);
        return Status;
    }

    RtlInitUnicodeString(&EventName,
                         L"\\SECURITY\\LSA_AUTHENTICATION_INITIALIZED");
    InitializeObjectAttributes(&ObjectAttributes,
                               &EventName,
                               OBJ_CASE_INSENSITIVE | OBJ_PERMANENT,
                               NULL,
                               NULL);
    Status = NtOpenEvent(&EventHandle,
                         EVENT_MODIFY_STATE,
                         &ObjectAttributes);
    if (!NT_SUCCESS(Status))
    {
        TRACE("NtOpenEvent failed (Status 0x%08lx)\n", Status);

        Status = NtCreateEvent(&EventHandle,
                               EVENT_MODIFY_STATE,
                               &ObjectAttributes,
                               NotificationEvent,
                               FALSE);
        if (!NT_SUCCESS(Status))
        {
            WARN("NtCreateEvent failed (Status 0x%08lx)\n", Status);
            return Status;
        }
    }

    Status = NtSetEvent(EventHandle, NULL);
    NtClose(EventHandle);
    if (!NT_SUCCESS(Status))
    {
        WARN("NtSetEvent failed (Status 0x%08lx)\n", Status);
        return Status;
    }

    PortThreadHandle = CreateThread(NULL,
                                    0x1000,
                                    (LPTHREAD_START_ROUTINE)AuthPortThreadRoutine,
                                    NULL,
                                    0,
                                    &ThreadId);


    return STATUS_SUCCESS;
}

/* EOF */
