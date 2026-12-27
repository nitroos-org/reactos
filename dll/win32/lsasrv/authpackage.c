/*
 * PROJECT:     Local Security Authority Server DLL
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        dll/win32/lsasrv/authpackage.c
 * PURPOSE:     Authentication package management routines
 * COPYRIGHT:   Copyright 2013 Eric Kohl
 */

#include "lsasrv.h"

#include <ndk/sefuncs.h>
#include <ndk/umfuncs.h>
#include <dpapiros.h>

typedef enum _LSA_TOKEN_INFORMATION_TYPE
{
    LsaTokenInformationNull,
    LsaTokenInformationV1
} LSA_TOKEN_INFORMATION_TYPE, *PLSA_TOKEN_INFORMATION_TYPE;

typedef struct _LSA_TOKEN_INFORMATION_NULL
{
    LARGE_INTEGER ExpirationTime;
    PTOKEN_GROUPS Groups;
} LSA_TOKEN_INFORMATION_NULL, *PLSA_TOKEN_INFORMATION_NULL;

typedef struct _LSA_TOKEN_INFORMATION_V1
{
    LARGE_INTEGER ExpirationTime;
    TOKEN_USER User;
    PTOKEN_GROUPS Groups;
    TOKEN_PRIMARY_GROUP PrimaryGroup;
    PTOKEN_PRIVILEGES Privileges;
    TOKEN_OWNER Owner;
    TOKEN_DEFAULT_DACL DefaultDacl;
} LSA_TOKEN_INFORMATION_V1, *PLSA_TOKEN_INFORMATION_V1;

typedef PVOID PLSA_CLIENT_REQUEST;

typedef NTSTATUS (NTAPI *PLSA_CREATE_LOGON_SESSION)(PLUID);
typedef NTSTATUS (NTAPI *PLSA_DELETE_LOGON_SESSION)(PLUID);
typedef NTSTATUS (NTAPI *PLSA_ADD_CREDENTIAL)(PLUID, ULONG, PLSA_STRING, PLSA_STRING);
typedef NTSTATUS (NTAPI *PLSA_GET_CREDENTIALS)(PLUID, ULONG, PULONG, BOOLEAN, PLSA_STRING, PULONG, PLSA_STRING);
typedef NTSTATUS (NTAPI *PLSA_DELETE_CREDENTIAL)(PLUID, ULONG, PLSA_STRING);
typedef PVOID (NTAPI *PLSA_ALLOCATE_LSA_HEAP)(ULONG);
typedef VOID (NTAPI *PLSA_FREE_LSA_HEAP)(PVOID);
typedef NTSTATUS (NTAPI *PLSA_ALLOCATE_CLIENT_BUFFER)(PLSA_CLIENT_REQUEST, ULONG, PVOID*);
typedef NTSTATUS (NTAPI *PLSA_FREE_CLIENT_BUFFER)(PLSA_CLIENT_REQUEST, PVOID);
typedef NTSTATUS (NTAPI *PLSA_COPY_TO_CLIENT_BUFFER)(PLSA_CLIENT_REQUEST, ULONG,
 PVOID, PVOID);
typedef NTSTATUS (NTAPI *PLSA_COPY_FROM_CLIENT_BUFFER)(PLSA_CLIENT_REQUEST,
 ULONG, PVOID, PVOID);

typedef BOOLEAN (NTAPI *PLSA_IS_TRUSTED_CLIENT)(PLSA_CLIENT_REQUEST);
typedef NTSTATUS (NTAPI *PLSA_GET_CLIENT_LOGON_ID)(PLSA_CLIENT_REQUEST, PLUID);
typedef NTSTATUS (NTAPI *PLSA_OPEN_CLIENT_TOKEN)(PLSA_CLIENT_REQUEST, PHANDLE);
typedef NTSTATUS (NTAPI *PLSA_GET_CLIENT_PROCESS)(PLSA_CLIENT_REQUEST, PHANDLE);

typedef struct LSA_DISPATCH_TABLE
{
    PLSA_CREATE_LOGON_SESSION CreateLogonSession;
    PLSA_DELETE_LOGON_SESSION DeleteLogonSession;
    PLSA_ADD_CREDENTIAL AddCredential;
    PLSA_GET_CREDENTIALS GetCredentials;
    PLSA_DELETE_CREDENTIAL DeleteCredential;
    PLSA_ALLOCATE_LSA_HEAP AllocateLsaHeap;
    PLSA_FREE_LSA_HEAP FreeLsaHeap;
    PLSA_ALLOCATE_CLIENT_BUFFER AllocateClientBuffer;
    PLSA_FREE_CLIENT_BUFFER FreeClientBuffer;
    PLSA_COPY_TO_CLIENT_BUFFER CopyToClientBuffer;
    PLSA_COPY_FROM_CLIENT_BUFFER CopyFromClientBuffer;
    PLSA_IS_TRUSTED_CLIENT IsTrustedClient;
    PLSA_GET_CLIENT_LOGON_ID GetClientLogonId;
    PLSA_OPEN_CLIENT_TOKEN OpenClientToken;
    PLSA_GET_CLIENT_PROCESS GetClientProcess;
} LSA_DISPATCH_TABLE, *PLSA_DISPATCH_TABLE;


typedef NTSTATUS (NTAPI *PLSA_AP_INITIALIZE_PACKAGE)(ULONG, PLSA_DISPATCH_TABLE,
 PLSA_STRING, PLSA_STRING, PLSA_STRING *);
typedef NTSTATUS (NTAPI *PLSA_AP_CALL_PACKAGE_INTERNAL)(PLSA_CLIENT_REQUEST, PVOID, PVOID,
 ULONG, PVOID *, PULONG, PNTSTATUS);
typedef NTSTATUS (NTAPI *PLSA_AP_CALL_PACKAGE_PASSTHROUGH)(PLSA_CLIENT_REQUEST,
 PVOID, PVOID, ULONG, PVOID *, PULONG, PNTSTATUS);
typedef NTSTATUS (NTAPI *PLSA_AP_CALL_PACKAGE_UNTRUSTED)(PLSA_CLIENT_REQUEST,
 PVOID, PVOID, ULONG, PVOID *, PULONG, PNTSTATUS);
typedef VOID (NTAPI *PLSA_AP_LOGON_TERMINATED)(PLUID);
typedef NTSTATUS (NTAPI *PLSA_AP_LOGON_USER_EX2)(PLSA_CLIENT_REQUEST,
 SECURITY_LOGON_TYPE, PVOID, PVOID, ULONG, PVOID *, PULONG, PLUID, PNTSTATUS,
 PLSA_TOKEN_INFORMATION_TYPE, PVOID *, PUNICODE_STRING *, PUNICODE_STRING *,
 PUNICODE_STRING *, PVOID /*PSECPKG_PRIMARY_CRED*/, PVOID /*PSECPKG_SUPPLEMENTAL_CRED_ARRAY **/);
typedef NTSTATUS (NTAPI *PLSA_AP_LOGON_USER_EX)(PLSA_CLIENT_REQUEST,
 SECURITY_LOGON_TYPE, PVOID, PVOID, ULONG, PVOID *, PULONG, PLUID, PNTSTATUS,
 PLSA_TOKEN_INFORMATION_TYPE, PVOID *, PUNICODE_STRING *, PUNICODE_STRING *,
 PUNICODE_STRING *);

typedef NTSTATUS (NTAPI *PLSA_AP_LOGON_USER_INTERNAL)(PLSA_CLIENT_REQUEST, SECURITY_LOGON_TYPE,
 PVOID, PVOID, ULONG, PVOID *, PULONG, PLUID, PNTSTATUS, PLSA_TOKEN_INFORMATION_TYPE,
 PVOID *, PUNICODE_STRING *, PUNICODE_STRING *);

typedef struct _AUTH_PACKAGE
{
    LIST_ENTRY Entry;
    PSTRING Name;
    ULONG Id;
    PVOID ModuleHandle;

    PLSA_AP_INITIALIZE_PACKAGE LsaApInitializePackage;
    PLSA_AP_CALL_PACKAGE_INTERNAL LsaApCallPackage;
    PLSA_AP_CALL_PACKAGE_PASSTHROUGH LsaApCallPackagePassthrough;
    PLSA_AP_CALL_PACKAGE_UNTRUSTED LsaApCallPackageUntrusted;
    PLSA_AP_LOGON_TERMINATED LsaApLogonTerminated;
    PLSA_AP_LOGON_USER_EX2 LsaApLogonUserEx2;
    PLSA_AP_LOGON_USER_EX LsaApLogonUserEx;
    PLSA_AP_LOGON_USER_INTERNAL LsaApLogonUser;
} AUTH_PACKAGE, *PAUTH_PACKAGE;

VOID
NTAPI
LsaIFree_LSAPR_PRIVILEGE_SET(IN PLSAPR_PRIVILEGE_SET Ptr);

typedef wchar_t *PSAMPR_SERVER_NAME;
typedef void *SAMPR_HANDLE;

typedef struct _SAMPR_SID_INFORMATION
{
    PRPC_SID SidPointer;
} SAMPR_SID_INFORMATION, *PSAMPR_SID_INFORMATION;

typedef struct _SAMPR_PSID_ARRAY
{
    unsigned long Count;
    PSAMPR_SID_INFORMATION Sids;
} SAMPR_PSID_ARRAY, *PSAMPR_PSID_ARRAY;

NTSTATUS
NTAPI
SamIConnect(
    PSAMPR_SERVER_NAME ServerName,
    SAMPR_HANDLE *ServerHandle,
    ACCESS_MASK DesiredAccess,
    BOOLEAN Trusted);

VOID
NTAPI
SamIFree_SAMPR_ULONG_ARRAY(
    PSAMPR_ULONG_ARRAY Ptr);

NTSTATUS
__stdcall
SamrCloseHandle(
    SAMPR_HANDLE *SamHandle);

NTSTATUS
__stdcall
SamrOpenDomain(
    SAMPR_HANDLE ServerHandle,
    ACCESS_MASK DesiredAccess,
    PRPC_SID DomainId,
    SAMPR_HANDLE *DomainHandle);

NTSTATUS
__stdcall
SamrGetAliasMembership(
    SAMPR_HANDLE DomainHandle,
    PSAMPR_PSID_ARRAY SidArray,
    PSAMPR_ULONG_ARRAY Membership);


/* GLOBALS *****************************************************************/

static LIST_ENTRY PackageListHead;
static ULONG PackageId;
static LSA_DISPATCH_TABLE DispatchTable;

#define CONST_LUID(x1, x2) {x1, x2}
static const LUID SeChangeNotifyPrivilege = CONST_LUID(SE_CHANGE_NOTIFY_PRIVILEGE, 0);
static const LUID SeCreateGlobalPrivilege = CONST_LUID(SE_CREATE_GLOBAL_PRIVILEGE, 0);
static const LUID SeImpersonatePrivilege = CONST_LUID(SE_IMPERSONATE_PRIVILEGE, 0);


/* FUNCTIONS ***************************************************************/

static
NTSTATUS
NTAPI
LsapAddAuthPackage(IN PWSTR ValueName,
                   IN ULONG ValueType,
                   IN PVOID ValueData,
                   IN ULONG ValueLength,
                   IN PVOID Context,
                   IN PVOID EntryContext)
{
    PAUTH_PACKAGE Package = NULL;
    UNICODE_STRING PackageName;
    STRING ProcName;
    PULONG Id;
    NTSTATUS Status = STATUS_SUCCESS;

    TRACE("LsapAddAuthPackage()\n");

    PackageName.Length = (USHORT)ValueLength - sizeof(WCHAR);
    PackageName.MaximumLength = (USHORT)ValueLength;
    PackageName.Buffer = ValueData;

    Id = (PULONG)Context;

    Package = RtlAllocateHeap(RtlGetProcessHeap(),
                                  HEAP_ZERO_MEMORY,
                                  sizeof(AUTH_PACKAGE));
    if (Package == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = LdrLoadDll(NULL,
                        NULL,
                        &PackageName,
                        &Package->ModuleHandle);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LdrLoadDll failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    RtlInitAnsiString(&ProcName, "LsaApInitializePackage");
    Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                    &ProcName,
                                    0,
                                    (PVOID *)&Package->LsaApInitializePackage);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LdrGetProcedureAddress() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    RtlInitAnsiString(&ProcName, "LsaApCallPackage");
    Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                    &ProcName,
                                    0,
                                    (PVOID *)&Package->LsaApCallPackage);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LdrGetProcedureAddress() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    RtlInitAnsiString(&ProcName, "LsaApCallPackagePassthrough");
    Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                    &ProcName,
                                    0,
                                    (PVOID *)&Package->LsaApCallPackagePassthrough);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LdrGetProcedureAddress() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    RtlInitAnsiString(&ProcName, "LsaApCallPackageUntrusted");
    Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                    &ProcName,
                                    0,
                                    (PVOID *)&Package->LsaApCallPackageUntrusted);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LdrGetProcedureAddress() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    RtlInitAnsiString(&ProcName, "LsaApLogonTerminated");
    Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                    &ProcName,
                                    0,
                                    (PVOID *)&Package->LsaApLogonTerminated);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LdrGetProcedureAddress() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    RtlInitAnsiString(&ProcName, "LsaApLogonUserEx2");
    Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                    &ProcName,
                                    0,
                                    (PVOID *)&Package->LsaApLogonUserEx2);
    if (!NT_SUCCESS(Status))
    {
        RtlInitAnsiString(&ProcName, "LsaApLogonUserEx");
        Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                        &ProcName,
                                        0,
                                        (PVOID *)&Package->LsaApLogonUserEx);
        if (!NT_SUCCESS(Status))
        {
            RtlInitAnsiString(&ProcName, "LsaApLogonUser");
            Status = LdrGetProcedureAddress(Package->ModuleHandle,
                                            &ProcName,
                                            0,
                                            (PVOID *)&Package->LsaApLogonUser);
            if (!NT_SUCCESS(Status))
            {
                TRACE("LdrGetProcedureAddress() failed (Status 0x%08lx)\n", Status);
                goto done;
            }
        }
    }

    /* Initialize the current package */
    Status = Package->LsaApInitializePackage(*Id,
                                             &DispatchTable,
                                             NULL,
                                             NULL,
                                             &Package->Name);
    if (!NT_SUCCESS(Status))
    {
        TRACE("Package->LsaApInitializePackage() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    TRACE("Package Name: %s\n", Package->Name->Buffer);

    Package->Id = *Id;
    (*Id)++;

    InsertTailList(&PackageListHead, &Package->Entry);

done:
    if (!NT_SUCCESS(Status))
    {
        if (Package != NULL)
        {
            if (Package->ModuleHandle != NULL)
                LdrUnloadDll(Package->ModuleHandle);

            if (Package->Name != NULL)
            {
                if (Package->Name->Buffer != NULL)
                    RtlFreeHeap(RtlGetProcessHeap(), 0, Package->Name->Buffer);

                RtlFreeHeap(RtlGetProcessHeap(), 0, Package->Name);
            }

            RtlFreeHeap(RtlGetProcessHeap(), 0, Package);
        }
    }

    return Status;
}


static
PAUTH_PACKAGE
LsapGetAuthenticationPackage(IN ULONG PackageId)
{
    PLIST_ENTRY ListEntry;
    PAUTH_PACKAGE Package;

    ListEntry = PackageListHead.Flink;
    while (ListEntry != &PackageListHead)
    {
        Package = CONTAINING_RECORD(ListEntry, AUTH_PACKAGE, Entry);

        if (Package->Id == PackageId)
        {
            return Package;
        }

        ListEntry = ListEntry->Flink;
    }

    return NULL;
}


PVOID
NTAPI
LsapAllocateHeap(IN ULONG Length)
{
    return RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
}


PVOID
NTAPI
LsapAllocateHeapZero(IN ULONG Length)
{
    return RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
}


VOID
NTAPI
LsapFreeHeap(IN PVOID Base)
{
    RtlFreeHeap(RtlGetProcessHeap(), 0, Base);
}


/* Does the client of this request hold SeTcbPrivilege (judged when it connected)? */
static
BOOLEAN
NTAPI
LsapIsTrustedClientRequest(IN PLSA_CLIENT_REQUEST ClientRequest)
{
    PLSAP_LOGON_CONTEXT LogonContext = (PLSAP_LOGON_CONTEXT)ClientRequest;

    return (LogonContext != NULL && LogonContext->TrustedCaller) ? TRUE : FALSE;
}


/*
 * The token of the client of the request: the one its thread impersonates, else that of its process.
 * Only a thread that impersonates nobody (STATUS_NO_TOKEN) is judged by its process. Any other failure fails the
 * request: a thread that impersonates at the anonymous level (STATUS_CANT_OPEN_ANONYMOUS) or whose token the LSA
 * cannot open must never be taken for its process, whose identity may be a very different one.
 */
static
NTSTATUS
NTAPI
LsapOpenClientTokenRequest(
    IN PLSA_CLIENT_REQUEST ClientRequest,
    OUT PHANDLE TokenHandle)
{
    PLSAP_LOGON_CONTEXT LogonContext = (PLSAP_LOGON_CONTEXT)ClientRequest;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE ThreadHandle = NULL;
    HANDLE Token = NULL;
    NTSTATUS Status;

    if (LogonContext == NULL || TokenHandle == NULL)
        return STATUS_INVALID_PARAMETER;
    *TokenHandle = NULL;

    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    Status = NtOpenThread(&ThreadHandle,
                          THREAD_QUERY_INFORMATION,
                          &ObjectAttributes,
                          &LogonContext->RequestClientId);
    if (!NT_SUCCESS(Status))
    {
        /* the calling thread waits for this reply: it exists, so it is not ours to guess its identity */
        TRACE("NtOpenThread() failed (Status 0x%08lx)\n", Status);
        return Status;
    }

    Status = NtOpenThreadTokenEx(ThreadHandle,
                                 TOKEN_QUERY | TOKEN_DUPLICATE,
                                 TRUE,
                                 0,
                                 &Token);
    NtClose(ThreadHandle);
    if (!NT_SUCCESS(Status))
    {
        if (Status != STATUS_NO_TOKEN)
        {
            TRACE("NtOpenThreadTokenEx() failed (Status 0x%08lx)\n", Status);
            return Status;
        }
        Token = NULL;
    }

    if (Token == NULL)
    {
        Status = NtOpenProcessToken(LogonContext->ClientProcessHandle,
                                    TOKEN_QUERY | TOKEN_DUPLICATE,
                                    &Token);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    *TokenHandle = Token;
    return STATUS_SUCCESS;
}


/* The logon session of the client of the request: of the token its thread impersonates, else of its process */
static
NTSTATUS
NTAPI
LsapGetClientLogonIdRequest(
    IN PLSA_CLIENT_REQUEST ClientRequest,
    OUT PLUID LogonId)
{
    TOKEN_STATISTICS Statistics;
    HANDLE TokenHandle = NULL;
    ULONG Size;
    NTSTATUS Status;

    Status = LsapOpenClientTokenRequest(ClientRequest, &TokenHandle);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtQueryInformationToken(TokenHandle,
                                     TokenStatistics,
                                     &Statistics,
                                     sizeof(Statistics),
                                     &Size);
    if (NT_SUCCESS(Status))
        *LogonId = Statistics.AuthenticationId;

    NtClose(TokenHandle);
    return Status;
}


/* The process of the client of the request (the handle stays the LSA's) */
static
NTSTATUS
NTAPI
LsapGetClientProcessRequest(
    IN PLSA_CLIENT_REQUEST ClientRequest,
    OUT PHANDLE ProcessHandle)
{
    PLSAP_LOGON_CONTEXT LogonContext = (PLSAP_LOGON_CONTEXT)ClientRequest;

    if (LogonContext == NULL || ProcessHandle == NULL)
        return STATUS_INVALID_PARAMETER;

    *ProcessHandle = LogonContext->ClientProcessHandle;
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
LsapAllocateClientBuffer(IN PLSA_CLIENT_REQUEST ClientRequest,
                         IN ULONG LengthRequired,
                         OUT PVOID *ClientBaseAddress)
{
    PLSAP_LOGON_CONTEXT LogonContext;
    SIZE_T Length;

    *ClientBaseAddress = NULL;

    LogonContext = (PLSAP_LOGON_CONTEXT)ClientRequest;

    Length = LengthRequired;
    return NtAllocateVirtualMemory(LogonContext->ClientProcessHandle,
                                   ClientBaseAddress,
                                   0,
                                   &Length,
                                   MEM_COMMIT,
                                   PAGE_READWRITE);
}


static
NTSTATUS
NTAPI
LsapFreeClientBuffer(IN PLSA_CLIENT_REQUEST ClientRequest,
                     IN PVOID ClientBaseAddress)
{
    PLSAP_LOGON_CONTEXT LogonContext;
    SIZE_T Length;

    if (ClientBaseAddress == NULL)
        return STATUS_SUCCESS;

    LogonContext = (PLSAP_LOGON_CONTEXT)ClientRequest;

    Length = 0;
    return NtFreeVirtualMemory(LogonContext->ClientProcessHandle,
                               &ClientBaseAddress,
                               &Length,
                               MEM_RELEASE);
}


static
NTSTATUS
NTAPI
LsapCopyToClientBuffer(IN PLSA_CLIENT_REQUEST ClientRequest,
                       IN ULONG Length,
                       IN PVOID ClientBaseAddress,
                       IN PVOID BufferToCopy)
{
    PLSAP_LOGON_CONTEXT LogonContext;

    LogonContext = (PLSAP_LOGON_CONTEXT)ClientRequest;

    return NtWriteVirtualMemory(LogonContext->ClientProcessHandle,
                                ClientBaseAddress,
                                BufferToCopy,
                                Length,
                                NULL);
}


static
NTSTATUS
NTAPI
LsapCopyFromClientBuffer(IN PLSA_CLIENT_REQUEST ClientRequest,
                         IN ULONG Length,
                         IN PVOID BufferToCopy,
                         IN PVOID ClientBaseAddress)
{
    PLSAP_LOGON_CONTEXT LogonContext;

    LogonContext = (PLSAP_LOGON_CONTEXT)ClientRequest;

    return NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                               ClientBaseAddress,
                               BufferToCopy,
                               Length,
                               NULL);
}


NTSTATUS
LsapInitAuthPackages(VOID)
{
    RTL_QUERY_REGISTRY_TABLE AuthPackageTable[] = {
    {LsapAddAuthPackage, 0, L"Authentication Packages", NULL, REG_NONE, NULL, 0},
    {NULL, 0, NULL, NULL, REG_NONE, NULL, 0}};

    NTSTATUS Status;

    InitializeListHead(&PackageListHead);
    PackageId = 0;

    /* Initialize the dispatch table */
    DispatchTable.CreateLogonSession = &LsapCreateLogonSession;
    DispatchTable.DeleteLogonSession = &LsapDeleteLogonSession;
    DispatchTable.AddCredential = &LsapAddCredential;
    DispatchTable.GetCredentials = &LsapGetCredentials;
    DispatchTable.DeleteCredential = &LsapDeleteCredential;
    DispatchTable.AllocateLsaHeap = &LsapAllocateHeapZero;
    DispatchTable.FreeLsaHeap = &LsapFreeHeap;
    DispatchTable.AllocateClientBuffer = &LsapAllocateClientBuffer;
    DispatchTable.FreeClientBuffer = &LsapFreeClientBuffer;
    DispatchTable.CopyToClientBuffer = &LsapCopyToClientBuffer;
    DispatchTable.CopyFromClientBuffer = &LsapCopyFromClientBuffer;
    DispatchTable.IsTrustedClient = &LsapIsTrustedClientRequest;
    DispatchTable.GetClientLogonId = &LsapGetClientLogonIdRequest;
    DispatchTable.OpenClientToken = &LsapOpenClientTokenRequest;
    DispatchTable.GetClientProcess = &LsapGetClientProcessRequest;

    /* Add registered authentication packages */
    Status = RtlQueryRegistryValues(RTL_REGISTRY_CONTROL,
                                    L"Lsa",
                                    AuthPackageTable,
                                    &PackageId,
                                    NULL);

    return Status;
}


NTSTATUS
LsapLookupAuthenticationPackage(PLSA_API_MSG RequestMsg,
                                PLSAP_LOGON_CONTEXT LogonContext)
{
    PLIST_ENTRY ListEntry;
    PAUTH_PACKAGE Package;
    ULONG PackageNameLength;
    PCHAR PackageName;

    TRACE("(%p %p)\n", RequestMsg, LogonContext);

    PackageNameLength = RequestMsg->LookupAuthenticationPackage.Request.PackageNameLength;
    PackageName = RequestMsg->LookupAuthenticationPackage.Request.PackageName;

    TRACE("PackageName: %s\n", PackageName);

    ListEntry = PackageListHead.Flink;
    while (ListEntry != &PackageListHead)
    {
        Package = CONTAINING_RECORD(ListEntry, AUTH_PACKAGE, Entry);

        if ((PackageNameLength == Package->Name->Length) &&
            (_strnicmp(PackageName, Package->Name->Buffer, Package->Name->Length) == 0))
        {
            RequestMsg->LookupAuthenticationPackage.Reply.Package = Package->Id;
            return STATUS_SUCCESS;
        }

        ListEntry = ListEntry->Flink;
    }

    return STATUS_NO_SUCH_PACKAGE;
}


VOID
LsapTerminateLogon(
    _In_ PLUID LogonId)
{
    PLIST_ENTRY ListEntry;
    PAUTH_PACKAGE Package;

    ListEntry = PackageListHead.Flink;
    while (ListEntry != &PackageListHead)
    {
        Package = CONTAINING_RECORD(ListEntry, AUTH_PACKAGE, Entry);

        Package->LsaApLogonTerminated(LogonId);

        ListEntry = ListEntry->Flink;
    }
}


/* The largest submit buffer / authentication information a caller may state (Windows Server 2022: 1048576 bytes are
 * taken, one more is STATUS_INVALID_PARAMETER, for LsaCallAuthenticationPackage and for LsaLogonUser alike) */
#define LSAP_MAX_SUBMIT_LENGTH 0x100000

/* The messages of the data protection API of the MSV1_0 package (dpapiros.h) */
static
BOOLEAN
LsapIsDataProtectionMessage(
    _In_ PAUTH_PACKAGE Package,
    _In_ ULONG MessageType)
{
    static const STRING Msv1_0Name = RTL_CONSTANT_STRING("MICROSOFT_AUTHENTICATION_PACKAGE_V1_0");

    return (MessageType == MsV1_0RosDpapiProtect || MessageType == MsV1_0RosDpapiUnprotect) &&
           Package->Name != NULL && RtlEqualString(Package->Name, &Msv1_0Name, TRUE);
}

/*
 * Does this LsaCallAuthenticationPackage request look like a data protection request? Only a hint for where the
 * request is served: the message type is read from the caller's memory here and read again (with the whole buffer)
 * when the request is served, and only a data protection message is served there (LsapCallDataProtectionPackage).
 */
BOOLEAN
LsapIsDataProtectionCall(PLSA_API_MSG RequestMsg,
                         PLSAP_LOGON_CONTEXT LogonContext)
{
    PAUTH_PACKAGE Package;
    ULONG MessageType = 0;

    if (RequestMsg->CallAuthenticationPackage.Request.SubmitBufferLength < sizeof(ULONG) ||
        RequestMsg->CallAuthenticationPackage.Request.SubmitBufferLength > LSAP_MAX_SUBMIT_LENGTH)
        return FALSE;

    Package = LsapGetAuthenticationPackage(RequestMsg->CallAuthenticationPackage.Request.AuthenticationPackage);
    if (Package == NULL)
        return FALSE;

    if (!NT_SUCCESS(NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                                        RequestMsg->CallAuthenticationPackage.Request.ProtocolSubmitBuffer,
                                        &MessageType,
                                        sizeof(MessageType),
                                        NULL)))
        return FALSE;

    return LsapIsDataProtectionMessage(Package, MessageType);
}

static
NTSTATUS
LsapCallPackage(PLSA_API_MSG RequestMsg,
                PLSAP_LOGON_CONTEXT LogonContext,
                BOOLEAN DataProtectionOnly);

NTSTATUS
LsapCallAuthenticationPackage(PLSA_API_MSG RequestMsg,
                              PLSAP_LOGON_CONTEXT LogonContext)
{
    return LsapCallPackage(RequestMsg, LogonContext, FALSE);
}

/* A request served apart from the authentication port's thread: only a data protection message of MSV1_0 is served
 * (judged by the copy of the buffer the package gets), anything else is refused */
NTSTATUS
LsapCallDataProtectionPackage(PLSA_API_MSG RequestMsg,
                              PLSAP_LOGON_CONTEXT LogonContext)
{
    return LsapCallPackage(RequestMsg, LogonContext, TRUE);
}

static
NTSTATUS
LsapCallPackage(PLSA_API_MSG RequestMsg,
                PLSAP_LOGON_CONTEXT LogonContext,
                BOOLEAN DataProtectionOnly)
{
    PAUTH_PACKAGE Package;
    PVOID LocalBuffer = NULL;
    ULONG PackageId;
    NTSTATUS Status;
    /* The reply overlays the request (the package writes the reply fields): read the request once */
    PVOID ClientSubmitBuffer;
    ULONG SubmitBufferLength;

    TRACE("(%p %p)\n", RequestMsg, LogonContext);

    LogonContext->RequestClientId = RequestMsg->h.ClientId;

    PackageId = RequestMsg->CallAuthenticationPackage.Request.AuthenticationPackage;
    ClientSubmitBuffer = RequestMsg->CallAuthenticationPackage.Request.ProtocolSubmitBuffer;
    SubmitBufferLength = RequestMsg->CallAuthenticationPackage.Request.SubmitBufferLength;

    if (SubmitBufferLength > LSAP_MAX_SUBMIT_LENGTH)
    {
        TRACE("The submit buffer is too long (%lu)\n", SubmitBufferLength);
        return STATUS_INVALID_PARAMETER;
    }

    /* Get the right authentication package */
    Package = LsapGetAuthenticationPackage(PackageId);
    if (Package == NULL)
    {
        TRACE("LsapGetAuthenticationPackage() failed to find a package\n");
        return STATUS_NO_SUCH_PACKAGE;
    }

    if (SubmitBufferLength > 0)
    {
        LocalBuffer = RtlAllocateHeap(RtlGetProcessHeap(),
                                      HEAP_ZERO_MEMORY,
                                      SubmitBufferLength);
        if (LocalBuffer == NULL)
        {
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Status = NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                                     ClientSubmitBuffer,
                                     LocalBuffer,
                                     SubmitBufferLength,
                                     NULL);
        if (!NT_SUCCESS(Status))
        {
            TRACE("NtReadVirtualMemory() failed (Status 0x%08lx)\n", Status);
            RtlSecureZeroMemory(LocalBuffer, SubmitBufferLength);
            RtlFreeHeap(RtlGetProcessHeap(), 0, LocalBuffer);
            return Status;
        }
    }

    /* The caller may have changed its buffer since the request was routed here: the message the package gets decides */
    if (DataProtectionOnly &&
        (SubmitBufferLength < sizeof(ULONG) || !LsapIsDataProtectionMessage(Package, *(PULONG)LocalBuffer)))
    {
        if (LocalBuffer != NULL)
        {
            RtlSecureZeroMemory(LocalBuffer, SubmitBufferLength);
            RtlFreeHeap(RtlGetProcessHeap(), 0, LocalBuffer);
        }
        return STATUS_INVALID_PARAMETER;
    }

    if (LogonContext->TrustedCaller)
        Status = Package->LsaApCallPackage((PLSA_CLIENT_REQUEST)LogonContext,
                                           LocalBuffer,
                                           ClientSubmitBuffer,
                                           SubmitBufferLength,
                                           &RequestMsg->CallAuthenticationPackage.Reply.ProtocolReturnBuffer,
                                           &RequestMsg->CallAuthenticationPackage.Reply.ReturnBufferLength,
                                           &RequestMsg->CallAuthenticationPackage.Reply.ProtocolStatus);
    else
        Status = Package->LsaApCallPackageUntrusted((PLSA_CLIENT_REQUEST)LogonContext,
                                                    LocalBuffer,
                                                    ClientSubmitBuffer,
                                                    SubmitBufferLength,
                                                    &RequestMsg->CallAuthenticationPackage.Reply.ProtocolReturnBuffer,
                                                    &RequestMsg->CallAuthenticationPackage.Reply.ReturnBufferLength,
                                                    &RequestMsg->CallAuthenticationPackage.Reply.ProtocolStatus);
    if (!NT_SUCCESS(Status))
    {
        TRACE("Package->LsaApCallPackage() failed (Status 0x%08lx)\n", Status);
    }

    /* The submit buffer can hold passwords (MsV1_0ChangePassword: the old and the new one) */
    if (LocalBuffer != NULL)
    {
        RtlSecureZeroMemory(LocalBuffer, SubmitBufferLength);
        RtlFreeHeap(RtlGetProcessHeap(), 0, LocalBuffer);
    }

    return Status;
}


/* LocalGroups of one LsaLogonUser request (a token has room for far fewer groups anyway) */
#define LSAP_MAX_LOCAL_GROUPS 1024

static
NTSTATUS
LsapCopyLocalGroups(
    IN PLSAP_LOGON_CONTEXT LogonContext,
    IN PTOKEN_GROUPS ClientGroups,
    IN ULONG ClientGroupsCount,
    OUT PTOKEN_GROUPS *TokenGroups)
{
    ULONG LocalGroupsLength = 0;
    PTOKEN_GROUPS LocalGroups = NULL;
    ULONG SidHeaderLength = 0;
    PSID SidHeader = NULL;
    PSID SrcSid, DstSid;
    ULONG SidLength;
    ULONG AllocatedSids = 0;
    ULONG i;
    NTSTATUS Status;

    /* The count comes from the request message: bound it before it sizes anything (a huge one
     * wrapped the length below, and the copy loop wrote past the buffer) */
    if (ClientGroupsCount == 0 || ClientGroupsCount > LSAP_MAX_LOCAL_GROUPS)
        return STATUS_INVALID_PARAMETER;

    LocalGroupsLength = sizeof(TOKEN_GROUPS) +
                        (ClientGroupsCount - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);
    LocalGroups = RtlAllocateHeap(RtlGetProcessHeap(),
                                  HEAP_ZERO_MEMORY,
                                  LocalGroupsLength);
    if (LocalGroups == NULL)
    {
        TRACE("RtlAllocateHeap() failed\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                                 ClientGroups,
                                 LocalGroups,
                                 LocalGroupsLength,
                                 NULL);
    if (!NT_SUCCESS(Status))
        goto done;

    /* GroupCount came with the caller's memory: every later loop (the token, the frees) uses it, so it must
     * be the count of entries copied here, not the caller's word for it */
    LocalGroups->GroupCount = ClientGroupsCount;

    SidHeaderLength  = RtlLengthRequiredSid(0);
    SidHeader = RtlAllocateHeap(RtlGetProcessHeap(),
                                HEAP_ZERO_MEMORY,
                                SidHeaderLength);
    if (SidHeader == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }

    for (i = 0; i < ClientGroupsCount; i++)
    {
        SrcSid = LocalGroups->Groups[i].Sid;

        Status = NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                                     SrcSid,
                                     SidHeader,
                                     SidHeaderLength,
                                     NULL);
        if (!NT_SUCCESS(Status))
            goto done;

        SidLength = RtlLengthSid(SidHeader);
        TRACE("Sid %lu: Length %lu\n", i, SidLength);

        DstSid = RtlAllocateHeap(RtlGetProcessHeap(),
                                 HEAP_ZERO_MEMORY,
                                 SidLength);
        if (DstSid == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto done;
        }

        Status = NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                                     SrcSid,
                                     DstSid,
                                     SidLength,
                                     NULL);
        /* The caller's memory may have changed since the header was read: the copy is used (and its sub
         * authorities read and written) by its own SubAuthorityCount, which must still fit the buffer */
        if (NT_SUCCESS(Status) &&
            (!RtlValidSid(DstSid) || RtlLengthSid(DstSid) != SidLength))
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        if (!NT_SUCCESS(Status))
        {
            RtlFreeHeap(RtlGetProcessHeap(), 0, DstSid);
            goto done;
        }

        LocalGroups->Groups[i].Sid = DstSid;
        AllocatedSids++;
    }

    *TokenGroups = LocalGroups;

done:
    if (SidHeader != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, SidHeader);

    if (!NT_SUCCESS(Status))
    {
        if (LocalGroups != NULL)
        {
            for (i = 0; i < AllocatedSids; i++)
                RtlFreeHeap(RtlGetProcessHeap(), 0, LocalGroups->Groups[i].Sid);

            RtlFreeHeap(RtlGetProcessHeap(), 0, LocalGroups);
        }
    }

    return Status;
}


/*
 * The LocalGroups of a caller without SeTcbPrivilege (an untrusted connection). Windows refuses every
 * LocalGroups list there (measured on Windows Server 2022: STATUS_ACCESS_DENIED for Administrators, a
 * service SID, LOCAL alone, a logon SID alone), and its LSA makes the logon SID itself. Our advapi32
 * LogonUserExExW makes the logon SID and passes it with LOCAL as LocalGroups, also for callers without
 * the privilege (LogonUser works for them on Windows), so exactly those two are accepted here:
 *  - LOCAL (S-1-2-0), attributes within mandatory/enabled/enabled by default;
 *  - one logon SID (SE_GROUP_LOGON_ID, S-1-5-5-x-y), same attributes plus SE_GROUP_LOGON_ID; its value is
 *    replaced by a new one made here, so that a caller cannot name the logon SID of another session (its
 *    window station, desktop, the processes of a service with a service SID admit that SID).
 * Anything else: STATUS_ACCESS_DENIED, as on Windows.
 */
static
NTSTATUS
LsapCheckUntrustedLocalGroups(
    _Inout_ PTOKEN_GROUPS LocalGroups)
{
    static const SID_IDENTIFIER_AUTHORITY LocalAuthority = {SECURITY_LOCAL_SID_AUTHORITY};
    static const SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    const ULONG Plain = SE_GROUP_MANDATORY | SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT;
    BOOLEAN HaveLocal = FALSE, HaveLogon = FALSE;
    PISID Sid;
    LUID Luid;
    ULONG i;
    NTSTATUS Status;

    for (i = 0; i < LocalGroups->GroupCount; i++)
    {
        Sid = (PISID)LocalGroups->Groups[i].Sid;
        if (Sid == NULL)
            return STATUS_ACCESS_DENIED;

        if (!HaveLocal &&
            Sid->SubAuthorityCount == 1 &&
            RtlEqualMemory(&Sid->IdentifierAuthority, &LocalAuthority, sizeof(LocalAuthority)) &&
            Sid->SubAuthority[0] == SECURITY_LOCAL_RID &&
            (LocalGroups->Groups[i].Attributes & ~Plain) == 0)
        {
            HaveLocal = TRUE;
            continue;
        }

        if (!HaveLogon &&
            (LocalGroups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID &&
            (LocalGroups->Groups[i].Attributes & ~(Plain | SE_GROUP_LOGON_ID)) == 0 &&
            Sid->SubAuthorityCount == SECURITY_LOGON_IDS_RID_COUNT &&
            RtlEqualMemory(&Sid->IdentifierAuthority, &NtAuthority, sizeof(NtAuthority)) &&
            Sid->SubAuthority[0] == SECURITY_LOGON_IDS_RID)
        {
            Status = NtAllocateLocallyUniqueId(&Luid);
            if (!NT_SUCCESS(Status))
                return Status;
            Sid->SubAuthority[1] = (ULONG)Luid.HighPart;
            Sid->SubAuthority[2] = Luid.LowPart;
            HaveLogon = TRUE;
            continue;
        }

        return STATUS_ACCESS_DENIED;
    }

    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapAddLocalGroups(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    IN PTOKEN_GROUPS LocalGroups)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PTOKEN_GROUPS Groups;
    ULONG Length;
    ULONG i;
    ULONG j;

    if (LocalGroups == NULL || LocalGroups->GroupCount == 0)
        return STATUS_SUCCESS;

    if (TokenInformationType == LsaTokenInformationV1)
    {
        TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

        if (TokenInfo1->Groups != NULL)
        {
            Length = sizeof(TOKEN_GROUPS) +
                     (LocalGroups->GroupCount + TokenInfo1->Groups->GroupCount - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);

            Groups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
            if (Groups == NULL)
            {
                ERR("Group buffer allocation failed!\n");
                return STATUS_INSUFFICIENT_RESOURCES;
            }

            Groups->GroupCount = LocalGroups->GroupCount + TokenInfo1->Groups->GroupCount;

            for (i = 0; i < TokenInfo1->Groups->GroupCount; i++)
            {
                Groups->Groups[i].Sid = TokenInfo1->Groups->Groups[i].Sid;
                Groups->Groups[i].Attributes = TokenInfo1->Groups->Groups[i].Attributes;
            }

            for (j = 0; j < LocalGroups->GroupCount; i++, j++)
            {
                Groups->Groups[i].Sid = LocalGroups->Groups[j].Sid;
                Groups->Groups[i].Attributes = LocalGroups->Groups[j].Attributes;
                LocalGroups->Groups[j].Sid = NULL;
            }

            RtlFreeHeap(RtlGetProcessHeap(), 0, TokenInfo1->Groups);

            TokenInfo1->Groups = Groups;
        }
        else
        {
            Length = sizeof(TOKEN_GROUPS) +
                     (LocalGroups->GroupCount - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);

            Groups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
            if (Groups == NULL)
            {
                ERR("Group buffer allocation failed!\n");
                return STATUS_INSUFFICIENT_RESOURCES;
            }

            Groups->GroupCount = LocalGroups->GroupCount;

            for (i = 0; i < LocalGroups->GroupCount; i++)
            {
                Groups->Groups[i].Sid = LocalGroups->Groups[i].Sid;
                Groups->Groups[i].Attributes = LocalGroups->Groups[i].Attributes;
            }

            TokenInfo1->Groups = Groups;
        }
    }
    else
    {
        FIXME("TokenInformationType %d is not supported!\n", TokenInformationType);
        return STATUS_NOT_IMPLEMENTED;
    }

    return STATUS_SUCCESS;
}

/*
 * The logon SID of a logon whose caller gave none (Windows Server 2022, measured: an S4U network logon of a local
 * user with no LocalGroups, through a trusted and an untrusted connection, gets a logon SID S-1-5-5-0-<n> of its own
 * with the attributes 0xc0000007; a logon SID the caller gives in LocalGroups is kept instead, so no second one
 * is added). A new LUID: not the logon session's id, so that the SID of one logon cannot be derived from another's.
 */
static
NTSTATUS
LsapAddLogonSid(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PTOKEN_GROUPS Groups;
    PSID LogonSid = NULL, Sid;
    ULONG Count, i, Length;
    LUID Luid;
    NTSTATUS Status;

    if (TokenInformationType != LsaTokenInformationV1)
        return STATUS_SUCCESS;

    TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;
    Count = (TokenInfo1->Groups != NULL) ? TokenInfo1->Groups->GroupCount : 0;
    for (i = 0; i < Count; i++)
    {
        if ((TokenInfo1->Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
            return STATUS_SUCCESS;
    }

    Status = NtAllocateLocallyUniqueId(&Luid);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = RtlAllocateAndInitializeSid(&NtAuthority, SECURITY_LOGON_IDS_RID_COUNT, SECURITY_LOGON_IDS_RID,
                                         (ULONG)Luid.HighPart, Luid.LowPart, 0, 0, 0, 0, 0, &LogonSid);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The SIDs of the token information live in the process heap, as those of the other groups */
    Length = RtlLengthSid(LogonSid);
    Sid = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
    Groups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY,
                             FIELD_OFFSET(TOKEN_GROUPS, Groups[Count + 1]));
    if (Sid == NULL || Groups == NULL)
    {
        if (Sid != NULL)
            RtlFreeHeap(RtlGetProcessHeap(), 0, Sid);
        if (Groups != NULL)
            RtlFreeHeap(RtlGetProcessHeap(), 0, Groups);
        RtlFreeSid(LogonSid);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopySid(Length, Sid, LogonSid);
    RtlFreeSid(LogonSid);

    for (i = 0; i < Count; i++)
        Groups->Groups[i] = TokenInfo1->Groups->Groups[i];
    Groups->Groups[Count].Sid = Sid;
    Groups->Groups[Count].Attributes = SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED |
                                       SE_GROUP_LOGON_ID;
    Groups->GroupCount = Count + 1;
    if (TokenInfo1->Groups != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, TokenInfo1->Groups);
    TokenInfo1->Groups = Groups;
    return STATUS_SUCCESS;
}

static
NTSTATUS
LsapAddDefaultGroups(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    IN SECURITY_LOGON_TYPE LogonType)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PTOKEN_GROUPS Groups;
    ULONG i, Length;
    PSID SrcSid;

    if (TokenInformationType == LsaTokenInformationV1)
    {
        TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

        if (TokenInfo1->Groups != NULL)
        {
            Length = sizeof(TOKEN_GROUPS) +
                     (TokenInfo1->Groups->GroupCount + 2 - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);

            Groups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
            if (Groups == NULL)
            {
                ERR("Group buffer allocation failed!\n");
                return STATUS_INSUFFICIENT_RESOURCES;
            }

            Groups->GroupCount = TokenInfo1->Groups->GroupCount;

            for (i = 0; i < TokenInfo1->Groups->GroupCount; i++)
            {
                Groups->Groups[i].Sid = TokenInfo1->Groups->Groups[i].Sid;
                Groups->Groups[i].Attributes = TokenInfo1->Groups->Groups[i].Attributes;
            }

            RtlFreeHeap(RtlGetProcessHeap(), 0, TokenInfo1->Groups);

            TokenInfo1->Groups = Groups;

        }
        else
        {
            Length = sizeof(TOKEN_GROUPS) +
                     (2 - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);

            Groups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
            if (Groups == NULL)
            {
                ERR("Group buffer allocation failed!\n");
                return STATUS_INSUFFICIENT_RESOURCES;
            }

            TokenInfo1->Groups = Groups;
        }

        /* Append the World SID (aka Everyone) */
        Length = RtlLengthSid(LsapWorldSid);
        Groups->Groups[Groups->GroupCount].Sid = RtlAllocateHeap(RtlGetProcessHeap(),
                                                                 HEAP_ZERO_MEMORY,
                                                                 Length);
        if (Groups->Groups[Groups->GroupCount].Sid == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlCopyMemory(Groups->Groups[Groups->GroupCount].Sid,
                      LsapWorldSid,
                      Length);

        Groups->Groups[Groups->GroupCount].Attributes =
            SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;

        Groups->GroupCount++;

        /* Append the logon type SID */
        switch (LogonType)
        {
            case Interactive:
            case Unlock:
                SrcSid = LsapInteractiveSid;
                break;

            case Network:
            case NetworkCleartext:
                SrcSid = LsapNetworkSid;
                break;

            case Batch:
                SrcSid = LsapBatchSid;
                break;

            case Service:
                SrcSid = LsapServiceSid;
                break;

            default:
                FIXME("LogonType %d is not supported!\n", LogonType);
                return STATUS_NOT_IMPLEMENTED;
        }

        Length = RtlLengthSid(SrcSid);
        Groups->Groups[Groups->GroupCount].Sid = RtlAllocateHeap(RtlGetProcessHeap(),
                                                                 HEAP_ZERO_MEMORY,
                                                                 Length);
        if (Groups->Groups[Groups->GroupCount].Sid == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlCopyMemory(Groups->Groups[Groups->GroupCount].Sid,
                      SrcSid,
                      Length);

        Groups->Groups[Groups->GroupCount].Attributes =
            SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;

        Groups->GroupCount++;
    }
    else
    {
        FIXME("TokenInformationType %d is not supported!\n", TokenInformationType);
        return STATUS_NOT_IMPLEMENTED;
    }

    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapAppendSidToGroups(
    IN PTOKEN_GROUPS *TokenGroups,
    IN PSID DomainSid,
    IN ULONG RelativeId)
{
    PTOKEN_GROUPS Groups;
    PSID Sid;
    ULONG Length;
    ULONG i;

    Sid = LsapAppendRidToSid(DomainSid, RelativeId);
    if (Sid == NULL)
    {
        ERR("Group SID creation failed!\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (*TokenGroups == NULL)
    {
        Length = sizeof(TOKEN_GROUPS) +
                 (1 - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);

        Groups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
        if (Groups == NULL)
        {
            ERR("Group buffer allocation failed!\n");
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Groups->GroupCount = 1;

        Groups->Groups[0].Sid = Sid;
        Groups->Groups[0].Attributes =
            SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;

        *TokenGroups = Groups;
    }
    else
    {
        for (i = 0; i < (*TokenGroups)->GroupCount; i++)
        {
            if (RtlEqualSid((*TokenGroups)->Groups[i].Sid, Sid))
            {
                RtlFreeHeap(RtlGetProcessHeap(), 0, Sid);
                return STATUS_SUCCESS;
            }
        }

        Length = sizeof(TOKEN_GROUPS) +
                 ((*TokenGroups)->GroupCount + 1 - ANYSIZE_ARRAY) * sizeof(SID_AND_ATTRIBUTES);

        Groups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
        if (Groups == NULL)
        {
            ERR("Group buffer allocation failed!\n");
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Groups->GroupCount = (*TokenGroups)->GroupCount;

        for (i = 0; i < (*TokenGroups)->GroupCount; i++)
        {
            Groups->Groups[i].Sid = (*TokenGroups)->Groups[i].Sid;
            Groups->Groups[i].Attributes = (*TokenGroups)->Groups[i].Attributes;
        }

        Groups->Groups[Groups->GroupCount].Sid = Sid;
        Groups->Groups[Groups->GroupCount].Attributes =
            SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;

        Groups->GroupCount++;

        RtlFreeHeap(RtlGetProcessHeap(), 0, *TokenGroups);

        *TokenGroups = Groups;
    }

    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapAddSamGroups(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    SAMPR_HANDLE ServerHandle = NULL;
    SAMPR_HANDLE BuiltinDomainHandle = NULL;
    SAMPR_HANDLE AccountDomainHandle = NULL;
    SAMPR_PSID_ARRAY SidArray;
    SAMPR_ULONG_ARRAY BuiltinMembership;
    SAMPR_ULONG_ARRAY AccountMembership;
    ULONG i;
    NTSTATUS Status = STATUS_SUCCESS;

    if (TokenInformationType != LsaTokenInformationV1)
        return STATUS_SUCCESS;

    TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

    SidArray.Count = TokenInfo1->Groups->GroupCount + 1;
    SidArray.Sids = RtlAllocateHeap(RtlGetProcessHeap(),
                                    HEAP_ZERO_MEMORY,
                                    (TokenInfo1->Groups->GroupCount + 1) * sizeof(PRPC_SID));
    if (SidArray.Sids == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    SidArray.Sids[0].SidPointer = TokenInfo1->User.User.Sid;
    for (i = 0; i < TokenInfo1->Groups->GroupCount; i++)
        SidArray.Sids[i + 1].SidPointer = TokenInfo1->Groups->Groups[i].Sid;

    BuiltinMembership.Element = NULL;
    AccountMembership.Element = NULL;

    Status = SamIConnect(NULL,
                         &ServerHandle,
                         SAM_SERVER_CONNECT | SAM_SERVER_LOOKUP_DOMAIN,
                         FALSE);
    if (!NT_SUCCESS(Status))
    {
        TRACE("SamIConnect failed (Status %08lx)\n", Status);
        goto done;
    }

    Status = SamrOpenDomain(ServerHandle,
                            DOMAIN_GET_ALIAS_MEMBERSHIP,
                            BuiltinDomainSid,
                            &BuiltinDomainHandle);
    if (!NT_SUCCESS(Status))
    {
        TRACE("SamrOpenDomain failed (Status %08lx)\n", Status);
        goto done;
    }

    Status = SamrOpenDomain(ServerHandle,
                            DOMAIN_GET_ALIAS_MEMBERSHIP,
                            AccountDomainSid,
                            &AccountDomainHandle);
    if (!NT_SUCCESS(Status))
    {
        TRACE("SamrOpenDomain failed (Status %08lx)\n", Status);
        goto done;
    }

    Status = SamrGetAliasMembership(BuiltinDomainHandle,
                                    &SidArray,
                                    &BuiltinMembership);
    if (!NT_SUCCESS(Status))
    {
        TRACE("SamrGetAliasMembership failed (Status %08lx)\n", Status);
        goto done;
    }

    Status = SamrGetAliasMembership(AccountDomainHandle,
                                    &SidArray,
                                    &AccountMembership);
    if (!NT_SUCCESS(Status))
    {
        TRACE("SamrGetAliasMembership failed (Status %08lx)\n", Status);
        goto done;
    }

    TRACE("Builtin Memberships: %lu\n", BuiltinMembership.Count);
    for (i = 0; i < BuiltinMembership.Count; i++)
    {
        TRACE("RID %lu: %lu (0x%lx)\n", i, BuiltinMembership.Element[i], BuiltinMembership.Element[i]);
        Status = LsapAppendSidToGroups(&TokenInfo1->Groups,
                                       BuiltinDomainSid,
                                       BuiltinMembership.Element[i]);
        if (!NT_SUCCESS(Status))
        {
            TRACE("LsapAppendSidToGroups failed (Status %08lx)\n", Status);
            goto done;
        }
    }

    TRACE("Account Memberships: %lu\n", AccountMembership.Count);
    for (i = 0; i < AccountMembership.Count; i++)
    {
        TRACE("RID %lu: %lu (0x%lx)\n", i, AccountMembership.Element[i], AccountMembership.Element[i]);
        Status = LsapAppendSidToGroups(&TokenInfo1->Groups,
                                       AccountDomainSid,
                                       AccountMembership.Element[i]);
        if (!NT_SUCCESS(Status))
        {
            TRACE("LsapAppendSidToGroups failed (Status %08lx)\n", Status);
            goto done;
        }
    }

done:
    RtlFreeHeap(RtlGetProcessHeap(), 0, SidArray.Sids);

    if (AccountMembership.Element != NULL)
        SamIFree_SAMPR_ULONG_ARRAY(&AccountMembership);

    if (BuiltinMembership.Element != NULL)
        SamIFree_SAMPR_ULONG_ARRAY(&BuiltinMembership);

    if (AccountDomainHandle != NULL)
        SamrCloseHandle(&AccountDomainHandle);

    if (BuiltinDomainHandle != NULL)
        SamrCloseHandle(&BuiltinDomainHandle);

    if (ServerHandle != NULL)
        SamrCloseHandle(&ServerHandle);

//    return Status;

    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapSetTokenOwner(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PSID_AND_ATTRIBUTES OwnerSid = NULL;
    ULONG i, Length;

    if (TokenInformationType == LsaTokenInformationV1)
    {
        TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

        if (TokenInfo1->Owner.Owner != NULL)
            return STATUS_SUCCESS;

        OwnerSid = &TokenInfo1->User.User;
        for (i = 0; i < TokenInfo1->Groups->GroupCount; i++)
        {
            if (EqualSid(TokenInfo1->Groups->Groups[i].Sid, LsapAdministratorsSid))
            {
                OwnerSid = &TokenInfo1->Groups->Groups[i];
                break;
            }
        }

        Length = RtlLengthSid(OwnerSid->Sid);
        TokenInfo1->Owner.Owner = DispatchTable.AllocateLsaHeap(Length);
        if (TokenInfo1->Owner.Owner == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlCopyMemory(TokenInfo1->Owner.Owner,
                      OwnerSid->Sid,
                      Length);
        OwnerSid->Attributes |= SE_GROUP_OWNER;
    }

    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapAddTokenDefaultDacl(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    PACL Dacl = NULL;
    PSID LogonSid = NULL;
    ULONG Length, i;

    if (TokenInformationType == LsaTokenInformationV1)
    {
        TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

        if (TokenInfo1->DefaultDacl.DefaultDacl != NULL)
            return STATUS_SUCCESS;

        /*
         * The logon SID of the token, if it has one. The default DACL lets it read and
         * execute (Windows: owner, SYSTEM and the logon SID). Objects made with this
         * default DACL, the token object itself too, are then open to the processes of
         * the logon session also when they run with restricting SIDs that include the
         * logon SID, as the sandboxes of web browsers do.
         */
        if (TokenInfo1->Groups != NULL)
        {
            for (i = 0; i < TokenInfo1->Groups->GroupCount; i++)
            {
                if ((TokenInfo1->Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
                {
                    LogonSid = TokenInfo1->Groups->Groups[i].Sid;
                    break;
                }
            }
        }

        Length = sizeof(ACL) +
                 (2 * sizeof(ACCESS_ALLOWED_ACE)) +
                 RtlLengthSid(TokenInfo1->Owner.Owner) +
                 RtlLengthSid(LsapLocalSystemSid);
        if (LogonSid != NULL)
            Length += sizeof(ACCESS_ALLOWED_ACE) + RtlLengthSid(LogonSid);

        Dacl = DispatchTable.AllocateLsaHeap(Length);
        if (Dacl == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlCreateAcl(Dacl, Length, ACL_REVISION);

        RtlAddAccessAllowedAce(Dacl,
                               ACL_REVISION,
                               GENERIC_ALL,
                               TokenInfo1->Owner.Owner);

        /* SID: S-1-5-18 */
        RtlAddAccessAllowedAce(Dacl,
                               ACL_REVISION,
                               GENERIC_ALL,
                               LsapLocalSystemSid);

        if (LogonSid != NULL)
        {
            RtlAddAccessAllowedAce(Dacl,
                                   ACL_REVISION,
                                   GENERIC_READ | GENERIC_EXECUTE,
                                   LogonSid);
        }

        TokenInfo1->DefaultDacl.DefaultDacl = Dacl;
    }

    return STATUS_SUCCESS;
}


static
NTSTATUS
LsapAddPrivilegeToTokenPrivileges(PTOKEN_PRIVILEGES *TokenPrivileges,
                                  PLSAPR_LUID_AND_ATTRIBUTES Privilege)
{
    PTOKEN_PRIVILEGES LocalPrivileges;
    ULONG Length, TokenPrivilegeCount, i;
    NTSTATUS Status = STATUS_SUCCESS;

    if (*TokenPrivileges == NULL)
    {
        Length = sizeof(TOKEN_PRIVILEGES) +
                 (1 - ANYSIZE_ARRAY) * sizeof(LUID_AND_ATTRIBUTES);
        LocalPrivileges = RtlAllocateHeap(RtlGetProcessHeap(),
                                          0,
                                          Length);
        if (LocalPrivileges == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        LocalPrivileges->PrivilegeCount = 1;
        LocalPrivileges->Privileges[0].Luid = Privilege->Luid;
        LocalPrivileges->Privileges[0].Attributes = Privilege->Attributes;
    }
    else
    {
        TokenPrivilegeCount = (*TokenPrivileges)->PrivilegeCount;

        for (i = 0; i < TokenPrivilegeCount; i++)
        {
            if (RtlEqualLuid(&(*TokenPrivileges)->Privileges[i].Luid, &Privilege->Luid))
                return STATUS_SUCCESS;
        }

        Length = sizeof(TOKEN_PRIVILEGES) +
                 (TokenPrivilegeCount + 1 - ANYSIZE_ARRAY) * sizeof(LUID_AND_ATTRIBUTES);
        LocalPrivileges = RtlAllocateHeap(RtlGetProcessHeap(),
                                          0,
                                          Length);
        if (LocalPrivileges == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        LocalPrivileges->PrivilegeCount = TokenPrivilegeCount + 1;
        for (i = 0; i < TokenPrivilegeCount; i++)
        {
            LocalPrivileges->Privileges[i].Luid = (*TokenPrivileges)->Privileges[i].Luid;
            LocalPrivileges->Privileges[i].Attributes = (*TokenPrivileges)->Privileges[i].Attributes;
        }

        LocalPrivileges->Privileges[TokenPrivilegeCount].Luid = Privilege->Luid;
        LocalPrivileges->Privileges[TokenPrivilegeCount].Attributes = Privilege->Attributes;

        RtlFreeHeap(RtlGetProcessHeap(), 0, *TokenPrivileges);
    }

    *TokenPrivileges = LocalPrivileges;

    return Status;
}

static
NTSTATUS
LsapSetPrivileges(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    LSAPR_HANDLE PolicyHandle = NULL;
    LSAPR_HANDLE AccountHandle = NULL;
    PLSAPR_PRIVILEGE_SET Privileges = NULL;
    ULONG i, j;
    NTSTATUS Status;

    if (TokenInformationType == LsaTokenInformationV1)
    {
        TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

        /* The logon runs inside lsass for the logon request, not as an RPC client of the policy: use a trusted handle */
        Status = LsaIOpenPolicyTrusted(&PolicyHandle);
        if (!NT_SUCCESS(Status))
            return Status;

        /* The rights of the groups of the token, and the ones granted to the user itself */
        for (i = 0; i <= TokenInfo1->Groups->GroupCount; i++)
        {
            Status = LsarOpenAccount(PolicyHandle,
                                     (i < TokenInfo1->Groups->GroupCount) ?
                                         TokenInfo1->Groups->Groups[i].Sid :
                                         TokenInfo1->User.User.Sid,
                                     ACCOUNT_VIEW,
                                     &AccountHandle);
            if (!NT_SUCCESS(Status))
                continue;

            Status = LsarEnumeratePrivilegesAccount(AccountHandle,
                                                    &Privileges);
            if (NT_SUCCESS(Status))
            {
                for (j = 0; j < Privileges->PrivilegeCount; j++)
                {
                    Status = LsapAddPrivilegeToTokenPrivileges(&TokenInfo1->Privileges,
                                                               &(Privileges->Privilege[j]));
                    if (!NT_SUCCESS(Status))
                    {
                        /* We failed, clean everything and return */
                        LsaIFree_LSAPR_PRIVILEGE_SET(Privileges);
                        LsarClose(&AccountHandle);
                        LsarClose(&PolicyHandle);

                        return Status;
                    }
                }

                LsaIFree_LSAPR_PRIVILEGE_SET(Privileges);
                Privileges = NULL;
            }

            LsarClose(&AccountHandle);
        }

        LsarClose(&PolicyHandle);

        if (TokenInfo1->Privileges != NULL)
        {
            for (i = 0; i < TokenInfo1->Privileges->PrivilegeCount; i++)
            {
                if (RtlEqualLuid(&TokenInfo1->Privileges->Privileges[i].Luid, &SeChangeNotifyPrivilege) ||
                    RtlEqualLuid(&TokenInfo1->Privileges->Privileges[i].Luid, &SeCreateGlobalPrivilege) ||
                    RtlEqualLuid(&TokenInfo1->Privileges->Privileges[i].Luid, &SeImpersonatePrivilege))
                {
                    TokenInfo1->Privileges->Privileges[i].Attributes |= SE_PRIVILEGE_ENABLED | SE_PRIVILEGE_ENABLED_BY_DEFAULT;
                }
            }
        }
    }

    return STATUS_SUCCESS;
}


/*
 * The account right that allows a logon of this type and the one that denies it, as
 * documented for LogonUser / the Windows user rights: "Access this computer from the network",
 * "Allow log on locally", "Log on as a batch job", "Log on as a service" and the "Deny ..."
 * rights; a deny right of any of the token's SIDs wins over a grant.
 * Returns FALSE for a logon type that no right guards (NewCredentials makes no new logon).
 */
static
BOOLEAN
LsapGetLogonRightsOfType(
    IN SECURITY_LOGON_TYPE LogonType,
    OUT PULONG AllowRight,
    OUT PULONG DenyRight)
{
    switch (LogonType)
    {
        case Interactive:
        case Unlock:
        case CachedInteractive:
            *AllowRight = SECURITY_ACCESS_INTERACTIVE_LOGON;
            *DenyRight = SECURITY_ACCESS_DENY_INTERACTIVE_LOGON;
            return TRUE;

        case Network:
        case NetworkCleartext:
            *AllowRight = SECURITY_ACCESS_NETWORK_LOGON;
            *DenyRight = SECURITY_ACCESS_DENY_NETWORK_LOGON;
            return TRUE;

        case Batch:
            *AllowRight = SECURITY_ACCESS_BATCH_LOGON;
            *DenyRight = SECURITY_ACCESS_DENY_BATCH_LOGON;
            return TRUE;

        case Service:
            *AllowRight = SECURITY_ACCESS_SERVICE_LOGON;
            *DenyRight = SECURITY_ACCESS_DENY_SERVICE_LOGON;
            return TRUE;

        case RemoteInteractive:
            *AllowRight = SECURITY_ACCESS_REMOTE_INTERACTIVE_LOGON;
            *DenyRight = SECURITY_ACCESS_DENY_REMOTE_INTERACTIVE_LOGON;
            return TRUE;

        default:
            return FALSE;
    }
}


/*
 * LocalSystem, LocalService, NetworkService and the virtual accounts of NT SERVICE are the
 * accounts the service controller starts services under without a stored password; they need
 * no account right for the service logon (the rights database has no entry for them).
 */
static
BOOLEAN
LsapIsImplicitServiceAccount(
    IN PSID Sid)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};

    if (!RtlEqualMemory(RtlIdentifierAuthoritySid(Sid), &NtAuthority, sizeof(NtAuthority)))
        return FALSE;

    if (*RtlSubAuthorityCountSid(Sid) == 1)
    {
        ULONG Rid = *RtlSubAuthoritySid(Sid, 0);

        return (Rid == SECURITY_LOCAL_SYSTEM_RID ||
                Rid == SECURITY_LOCAL_SERVICE_RID ||
                Rid == SECURITY_NETWORK_SERVICE_RID);
    }

    /* S-1-5-80-...: NT SERVICE */
    return (*RtlSubAuthorityCountSid(Sid) >= 2 && *RtlSubAuthoritySid(Sid, 0) == 80);
}


/* The status of a logon refused because the rights database could not be read: an internal error, or the lack of memory */
static
NTSTATUS
LsapLogonRightsFailure(
    IN NTSTATUS Status)
{
    if (Status == STATUS_INSUFFICIENT_RESOURCES || Status == STATUS_NO_MEMORY)
        return Status;

    return STATUS_INTERNAL_ERROR;
}


/*
 * Checks the logon rights of the user and of the groups of the token for the logon type.
 * Returns STATUS_LOGON_TYPE_NOT_GRANTED (ERROR_LOGON_TYPE_NOT_GRANTED, 1385) when the type is
 * denied or no SID of the token holds the right.
 */
static
NTSTATUS
LsapCheckLogonRights(
    IN PVOID TokenInformation,
    IN LSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    IN SECURITY_LOGON_TYPE LogonType)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1;
    LSAPR_HANDLE PolicyHandle = NULL;
    LSAPR_HANDLE AccountHandle = NULL;
    ACCESS_MASK SystemAccess;
    ULONG AllowRight, DenyRight, i;
    BOOLEAN Allowed = FALSE;
    NTSTATUS Status;

    /* A logon without a user (anonymous) has no account: no right to check */
    if (TokenInformationType != LsaTokenInformationV1)
        return STATUS_SUCCESS;

    if (!LsapGetLogonRightsOfType(LogonType, &AllowRight, &DenyRight))
        return STATUS_SUCCESS;

    TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

    if (LogonType == Service && LsapIsImplicitServiceAccount(TokenInfo1->User.User.Sid))
        return STATUS_SUCCESS;

    /* The check runs inside lsass for the logon request, not for an RPC client of the policy: a trusted handle (an
       LsarOpenPolicy here would check the access of an RPC client that does not exist and refuse every logon) */
    Status = LsaIOpenPolicyTrusted(&PolicyHandle);
    if (!NT_SUCCESS(Status))
        return LsapLogonRightsFailure(Status);

    /* The user itself and every group of the token */
    for (i = 0; i <= TokenInfo1->Groups->GroupCount; i++)
    {
        Status = LsarOpenAccount(PolicyHandle,
                                 (i < TokenInfo1->Groups->GroupCount) ?
                                     TokenInfo1->Groups->Groups[i].Sid :
                                     TokenInfo1->User.User.Sid,
                                 ACCOUNT_VIEW,
                                 &AccountHandle);
        if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
            continue; /* no account object: no rights */
        if (!NT_SUCCESS(Status))
        {
            /* Fail closed: this SID may be the one that holds a Deny right */
            ERR("LsapCheckLogonRights: the account of a SID of the token cannot be opened (Status 0x%08lx), logon refused\n", Status);
            LsarClose(&PolicyHandle);
            return LsapLogonRightsFailure(Status);
        }

        SystemAccess = 0;
        Status = LsarGetSystemAccessAccount(AccountHandle, &SystemAccess);
        LsarClose(&AccountHandle);
        if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
            continue; /* an account with privileges only: no logon rights */
        if (!NT_SUCCESS(Status))
        {
            ERR("LsapCheckLogonRights: the rights of an account cannot be read (Status 0x%08lx), logon refused\n", Status);
            LsarClose(&PolicyHandle);
            return LsapLogonRightsFailure(Status);
        }

        if (SystemAccess & DenyRight)
        {
            LsarClose(&PolicyHandle);
            return STATUS_LOGON_TYPE_NOT_GRANTED;
        }

        if (SystemAccess & AllowRight)
            Allowed = TRUE;
    }

    LsarClose(&PolicyHandle);

    return Allowed ? STATUS_SUCCESS : STATUS_LOGON_TYPE_NOT_GRANTED;
}


#define FIXUP_POINTER(Pointer, Offset) ((PVOID)((ULONG_PTR)(Pointer) + (Offset)))

/* Queries a variable size class of a token; the buffer is allocated from the process heap */
static
NTSTATUS
LsapQueryTokenBuffer(
    IN HANDLE TokenHandle,
    IN TOKEN_INFORMATION_CLASS InformationClass,
    OUT PVOID *Buffer)
{
    ULONG Length = 256, ReturnLength;
    PVOID Data;
    NTSTATUS Status;

    for (;;)
    {
        Data = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
        if (Data == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        Status = NtQueryInformationToken(TokenHandle, InformationClass, Data, Length, &ReturnLength);
        if (NT_SUCCESS(Status))
        {
            *Buffer = Data;
            return STATUS_SUCCESS;
        }

        RtlFreeHeap(RtlGetProcessHeap(), 0, Data);
        if (Status != STATUS_BUFFER_TOO_SMALL || ReturnLength <= Length)
            return Status;
        Length = ReturnLength;
    }
}


/*
 * A new token has the session of the process that creates it, this one (session 0). A logon token belongs to the
 * session of the process that asked for the logon (measured on Windows for an interactive logon: a caller in session 1
 * gets a token of session 1, a caller in session 0 one of session 0). A token its thread impersonates does not count,
 * also when that is of another session (measured on Windows 10.0.19045 for INTERACTIVE, NETWORK and NEW_CREDENTIALS).
 */
static
NTSTATUS
LsapSetTokenSession(
    _In_ PLSAP_LOGON_CONTEXT LogonContext,
    _In_ HANDLE TokenHandle)
{
    PROCESS_SESSION_INFORMATION SessionInfo;
    NTSTATUS Status;

    Status = NtQueryInformationProcess(LogonContext->ClientProcessHandle,
                                       ProcessSessionInformation,
                                       &SessionInfo,
                                       sizeof(SessionInfo),
                                       NULL);
    if (!NT_SUCCESS(Status) || SessionInfo.SessionId == NtCurrentPeb()->SessionId)
        return Status;

    return NtSetInformationToken(TokenHandle,
                                 TokenSessionId,
                                 &SessionInfo.SessionId,
                                 sizeof(SessionInfo.SessionId));
}


/*
 * A LOGON32_LOGON_NEW_CREDENTIALS logon (NewCredentials): a new logon session that carries the
 * credentials given for other network connections, and a primary token that is a copy of the token
 * of the calling process. The credentials are not checked (documented behaviour of LogonUser).
 * The token is built from the caller's own token (user, groups, privileges, owner, primary group,
 * default DACL), so the caller gets nothing it does not have already. Its session is that of the
 * calling process, as for every other logon type. A restricted or AppContainer token cannot be
 * copied that way and is refused.
 */
static
NTSTATUS
LsapNewCredentialsLogon(
    IN PLSA_API_MSG RequestMsg,
    IN PLSAP_LOGON_CONTEXT LogonContext,
    IN PVOID LocalAuthInfo,
    IN ULONG AuthInfoLength,
    IN PVOID ClientAuthInfo,
    IN TOKEN_SOURCE SourceContext)
{
    PMSV1_0_INTERACTIVE_LOGON LogonInfo = (PMSV1_0_INTERACTIVE_LOGON)LocalAuthInfo;
    UNICODE_STRING UserName, DomainName;
    ULONG_PTR Offset = (ULONG_PTR)LocalAuthInfo - (ULONG_PTR)ClientAuthInfo;
    HANDLE SourceToken = NULL, NewToken = NULL;
    PTOKEN_USER User = NULL;
    PTOKEN_GROUPS Groups = NULL;
    PTOKEN_PRIVILEGES Privileges = NULL;
    PTOKEN_OWNER Owner = NULL;
    PTOKEN_PRIMARY_GROUP PrimaryGroup = NULL;
    PTOKEN_DEFAULT_DACL DefaultDacl = NULL;
    PTOKEN_GROUPS Restricted = NULL, NewGroups = NULL;
    PSID NewLogonSid = NULL, NewConsoleSid = NULL;
    PSECURITY_DESCRIPTOR TokenSd = NULL;
    ULONG TokenSdSize, IsAppContainer = 0, ReturnLength;
    TOKEN_STATISTICS SourceStatistics;
    TOKEN_ORIGIN SourceOrigin;
    UNICODE_STRING SessionUserName = {0, 0, NULL}, SessionDomainName = {0, 0, NULL};
    OBJECT_ATTRIBUTES ObjectAttributes;
    SECURITY_QUALITY_OF_SERVICE Qos;
    LARGE_INTEGER ExpirationTime;
    LUID LogonId = {0, 0};
    HANDLE ClientToken = NULL;
    BOOLEAN SessionCreated = FALSE;
    NTSTATUS Status;

    if (AuthInfoLength < sizeof(MSV1_0_INTERACTIVE_LOGON) ||
        (LogonInfo->MessageType != MsV1_0InteractiveLogon &&
         LogonInfo->MessageType != MsV1_0WorkstationUnlockLogon))
        return STATUS_BAD_VALIDATION_CLASS;

    /* Names inside the request buffer (the pointers are the caller's) */
    UserName = LogonInfo->UserName;
    DomainName = LogonInfo->LogonDomainName;
    if (UserName.Length == 0 || UserName.Length > UserName.MaximumLength ||
        DomainName.Length > DomainName.MaximumLength)
        return STATUS_INVALID_PARAMETER;
    UserName.Buffer = FIXUP_POINTER(UserName.Buffer, Offset);
    DomainName.Buffer = (DomainName.Length != 0) ? FIXUP_POINTER(DomainName.Buffer, Offset) : NULL;
    if ((ULONG_PTR)UserName.Buffer < (ULONG_PTR)LocalAuthInfo ||
        (ULONG_PTR)UserName.Buffer + UserName.Length > (ULONG_PTR)LocalAuthInfo + AuthInfoLength ||
        (DomainName.Length != 0 &&
         ((ULONG_PTR)DomainName.Buffer < (ULONG_PTR)LocalAuthInfo ||
          (ULONG_PTR)DomainName.Buffer + DomainName.Length > (ULONG_PTR)LocalAuthInfo + AuthInfoLength)))
        return STATUS_INVALID_PARAMETER;
    UserName.MaximumLength = UserName.Length;
    DomainName.MaximumLength = DomainName.Length;

    /*
     * The token that is cloned is the effective token of the calling thread: the one it impersonates, else the one of
     * its process (measured on Windows Server 2022: a thread that impersonates a user gets that user's token back, its
     * groups, privileges, integrity level and elevation type; documented: "clone its current token", LogonUser,
     * LOGON32_LOGON_NEW_CREDENTIALS). A thread token below the impersonation level cannot be cloned.
     */
    Status = LsapOpenClientTokenRequest((PLSA_CLIENT_REQUEST)LogonContext, &SourceToken);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtQueryInformationToken(SourceToken, TokenStatistics, &SourceStatistics, sizeof(SourceStatistics), &ReturnLength);
    if (!NT_SUCCESS(Status))
        goto done;
    if (SourceStatistics.TokenType == TokenImpersonation && SourceStatistics.ImpersonationLevel < SecurityImpersonation)
    {
        Status = STATUS_BAD_IMPERSONATION_LEVEL;
        goto done;
    }

    /* A restricted or AppContainer token would lose its restrictions in a copy made like this */
    Status = LsapQueryTokenBuffer(SourceToken, TokenRestrictedSids, (PVOID*)&Restricted);
    if (!NT_SUCCESS(Status))
        goto done;
    if (Restricted->GroupCount != 0)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto done;
    }
    if (NT_SUCCESS(NtQueryInformationToken(SourceToken, TokenIsAppContainer, &IsAppContainer,
                                           sizeof(IsAppContainer), &ReturnLength)) && IsAppContainer)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto done;
    }

    Status = LsapQueryTokenBuffer(SourceToken, TokenUser, (PVOID*)&User);
    if (!NT_SUCCESS(Status)) goto done;
    Status = LsapQueryTokenBuffer(SourceToken, TokenGroups, (PVOID*)&Groups);
    if (!NT_SUCCESS(Status)) goto done;
    Status = LsapQueryTokenBuffer(SourceToken, TokenPrivileges, (PVOID*)&Privileges);
    if (!NT_SUCCESS(Status)) goto done;
    Status = LsapQueryTokenBuffer(SourceToken, TokenOwner, (PVOID*)&Owner);
    if (!NT_SUCCESS(Status)) goto done;
    Status = LsapQueryTokenBuffer(SourceToken, TokenPrimaryGroup, (PVOID*)&PrimaryGroup);
    if (!NT_SUCCESS(Status)) goto done;
    Status = LsapQueryTokenBuffer(SourceToken, TokenDefaultDacl, (PVOID*)&DefaultDacl);
    if (!NT_SUCCESS(Status)) goto done;

    /* The new logon session */
    Status = NtAllocateLocallyUniqueId(&LogonId);
    if (!NT_SUCCESS(Status)) goto done;
    Status = LsapCreateLogonSession(&LogonId);
    if (!NT_SUCCESS(Status)) goto done;
    SessionCreated = TRUE;

    /* The session records the user of the token it carries (the caller's), not the name the credentials are for
     * (measured on Windows Server 2022: LsaGetLogonSessionData of the new session shows the caller's user name,
     * domain and SID, logon type 9). A source session without a name keeps the name of the credentials. */
    Status = LsapCopyLogonSessionNames(&SourceStatistics.AuthenticationId, &SessionUserName, &SessionDomainName);
    if (NT_SUCCESS(Status))
    {
        Status = LsapSetLogonSessionData(&LogonId, NewCredentials, &SessionUserName, &SessionDomainName, User->User.Sid);
    }
    else
    {
        Status = LsapSetLogonSessionData(&LogonId, NewCredentials, &UserName, &DomainName, User->User.Sid);
    }
    if (!NT_SUCCESS(Status)) goto done;

    Status = LsapCreateTokenSd(User, &TokenSd, &TokenSdSize);
    if (!NT_SUCCESS(Status))
        TokenSd = NULL;

    Qos.Length = sizeof(SECURITY_QUALITY_OF_SERVICE);
    Qos.ImpersonationLevel = SecurityImpersonation;
    Qos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    Qos.EffectiveOnly = FALSE;

    ObjectAttributes.Length = sizeof(OBJECT_ATTRIBUTES);
    ObjectAttributes.RootDirectory = NULL;
    ObjectAttributes.ObjectName = NULL;
    ObjectAttributes.Attributes = 0;
    ObjectAttributes.SecurityDescriptor = TokenSd;
    ObjectAttributes.SecurityQualityOfService = &Qos;

    ExpirationTime.QuadPart = 0x7FFFFFFFFFFFFFFFLL;

    /*
     * The groups (Windows Server 2022, measured): the caller's, except the groups of the way the caller logged on
     * (NETWORK, BATCH, SERVICE, INTERACTIVE, CONSOLE LOGON and the authentication authority groups S-1-5-64-x), then
     * INTERACTIVE and CONSOLE LOGON, and the logon SID of the new session besides the caller's own logon SID.
     */
    {
        SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
        SID_IDENTIFIER_AUTHORITY LocalAuthority = {SECURITY_LOCAL_SID_AUTHORITY};
        PSID ConsoleSid = NULL;
        ULONG i, n = 0;

        NewGroups = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY,
                                    sizeof(TOKEN_GROUPS) + (Groups->GroupCount + 3) * sizeof(SID_AND_ATTRIBUTES));
        if (NewGroups == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto done;
        }
        Status = RtlAllocateAndInitializeSid(&NtAuthority, SECURITY_LOGON_IDS_RID_COUNT, SECURITY_LOGON_IDS_RID,
                                             LogonId.HighPart, LogonId.LowPart, 0, 0, 0, 0, 0, &NewLogonSid);
        if (!NT_SUCCESS(Status))
            goto done;
        Status = RtlAllocateAndInitializeSid(&LocalAuthority, 1, 1 /* S-1-2-1: CONSOLE LOGON */, 0, 0, 0, 0, 0, 0, 0, &ConsoleSid);
        if (!NT_SUCCESS(Status))
            goto done;
        NewConsoleSid = ConsoleSid;

        for (i = 0; i < Groups->GroupCount; i++)
        {
            PSID Sid = Groups->Groups[i].Sid;
            PSID_IDENTIFIER_AUTHORITY Auth = RtlIdentifierAuthoritySid(Sid);

            if (!memcmp(Auth, &NtAuthority, sizeof(NtAuthority)))
            {
                ULONG Count = *RtlSubAuthorityCountSid(Sid), First = *RtlSubAuthoritySid(Sid, 0);

                if ((Count == 1 && (First == SECURITY_NETWORK_RID || First == SECURITY_BATCH_RID ||
                                    First == SECURITY_SERVICE_RID || First == SECURITY_INTERACTIVE_RID)) ||
                    (Count >= 1 && First == 64 /* S-1-5-64-x: authentication authority */))
                    continue;
            }
            else if (RtlEqualSid(Sid, ConsoleSid))
                continue;

            NewGroups->Groups[n++] = Groups->Groups[i];
        }

        NewGroups->Groups[n].Sid = LsapInteractiveSid;
        NewGroups->Groups[n++].Attributes = SE_GROUP_MANDATORY | SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT;
        NewGroups->Groups[n].Sid = ConsoleSid;
        NewGroups->Groups[n++].Attributes = SE_GROUP_MANDATORY | SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT;
        NewGroups->Groups[n].Sid = NewLogonSid;
        NewGroups->Groups[n++].Attributes = SE_GROUP_MANDATORY | SE_GROUP_ENABLED |
                                            SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_LOGON_ID;
        NewGroups->GroupCount = n;
    }

    Status = NtCreateToken(&NewToken,
                           TOKEN_ALL_ACCESS,
                           &ObjectAttributes,
                           TokenPrimary,
                           &LogonId,
                           &ExpirationTime,
                           User,
                           NewGroups,
                           Privileges,
                           Owner,
                           PrimaryGroup,
                           DefaultDacl,
                           &SourceContext);
    if (TokenSd != NULL)
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, TokenSd);
        TokenSd = NULL;
    }
    if (!NT_SUCCESS(Status))
    {
        ERR("NtCreateToken failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    Status = LsapSetTokenSession(LogonContext, NewToken);
    if (!NT_SUCCESS(Status))
    {
        ERR("No token in the session of the caller (Status 0x%08lx)\n", Status);
        goto done;
    }

    /* The origin of the new token is the logon session of the token it was cloned from (measured) */
    SourceOrigin.OriginatingLogonSession = SourceStatistics.AuthenticationId;
    NtSetInformationToken(NewToken, TokenOrigin, &SourceOrigin, sizeof(SourceOrigin));

    Status = NtDuplicateObject(NtCurrentProcess(),
                               NewToken,
                               LogonContext->ClientProcessHandle,
                               &ClientToken,
                               0,
                               0,
                               DUPLICATE_SAME_ACCESS | DUPLICATE_SAME_ATTRIBUTES | DUPLICATE_CLOSE_SOURCE);
    NewToken = NULL;
    if (!NT_SUCCESS(Status))
        goto done;

    /* The reply overlays the request: written last */
    RequestMsg->LogonUser.Reply.ProfileBuffer = NULL;
    RequestMsg->LogonUser.Reply.ProfileBufferLength = 0;
    RequestMsg->LogonUser.Reply.LogonId = LogonId;
    RequestMsg->LogonUser.Reply.Token = ClientToken;
    RequestMsg->LogonUser.Reply.SubStatus = STATUS_SUCCESS;
    RtlZeroMemory(&RequestMsg->LogonUser.Reply.Quotas, sizeof(RequestMsg->LogonUser.Reply.Quotas));

done:
    /* The token goes first: a logon session is not deleted while a token refers to it */
    if (NewToken != NULL) NtClose(NewToken);
    if (!NT_SUCCESS(Status) && SessionCreated)
        LsapDeleteLogonSession(&LogonId);
    if (SourceToken != NULL) NtClose(SourceToken);
    if (User) RtlFreeHeap(RtlGetProcessHeap(), 0, User);
    if (Groups) RtlFreeHeap(RtlGetProcessHeap(), 0, Groups);
    if (Privileges) RtlFreeHeap(RtlGetProcessHeap(), 0, Privileges);
    if (Owner) RtlFreeHeap(RtlGetProcessHeap(), 0, Owner);
    if (PrimaryGroup) RtlFreeHeap(RtlGetProcessHeap(), 0, PrimaryGroup);
    if (DefaultDacl) RtlFreeHeap(RtlGetProcessHeap(), 0, DefaultDacl);
    if (Restricted) RtlFreeHeap(RtlGetProcessHeap(), 0, Restricted);
    if (TokenSd) RtlFreeHeap(RtlGetProcessHeap(), 0, TokenSd);
    if (SessionUserName.Buffer) RtlFreeHeap(RtlGetProcessHeap(), 0, SessionUserName.Buffer);
    if (SessionDomainName.Buffer) RtlFreeHeap(RtlGetProcessHeap(), 0, SessionDomainName.Buffer);
    if (NewGroups) RtlFreeHeap(RtlGetProcessHeap(), 0, NewGroups);
    if (NewLogonSid) RtlFreeSid(NewLogonSid);
    if (NewConsoleSid) RtlFreeSid(NewConsoleSid);

    return Status;
}


/*
 * Writes the whole reply of an LsaLogonUser request. The reply overlays the request: every field the caller
 * gets back is set here, none is left holding bytes of the request (LogonId NULL: zero; failures pass
 * NULL / 0 for everything but the substatus).
 */
static
VOID
LsapSetLogonUserReply(
    _Inout_ PLSA_API_MSG RequestMsg,
    _In_opt_ PVOID ProfileBuffer,
    _In_ ULONG ProfileBufferLength,
    _In_opt_ PLUID LogonId,
    _In_opt_ HANDLE Token,
    _In_ NTSTATUS SubStatus)
{
    RequestMsg->LogonUser.Reply.ProfileBuffer = ProfileBuffer;
    RequestMsg->LogonUser.Reply.ProfileBufferLength = ProfileBufferLength;
    if (LogonId != NULL)
        RequestMsg->LogonUser.Reply.LogonId = *LogonId;
    else
        RtlZeroMemory(&RequestMsg->LogonUser.Reply.LogonId, sizeof(LUID));
    RequestMsg->LogonUser.Reply.Token = Token;
    RtlZeroMemory(&RequestMsg->LogonUser.Reply.Quotas, sizeof(RequestMsg->LogonUser.Reply.Quotas));
    RequestMsg->LogonUser.Reply.SubStatus = SubStatus;
}


NTSTATUS
LsapLogonUser(PLSA_API_MSG RequestMsg,
              PLSAP_LOGON_CONTEXT LogonContext)
{
    PAUTH_PACKAGE Package;
    OBJECT_ATTRIBUTES ObjectAttributes;
    SECURITY_QUALITY_OF_SERVICE Qos;
    LSA_TOKEN_INFORMATION_TYPE TokenInformationType = LsaTokenInformationNull;
    PVOID TokenInformation = NULL;
    PLSA_TOKEN_INFORMATION_NULL TokenInfo0 = NULL;
    PLSA_TOKEN_INFORMATION_V1 TokenInfo1 = NULL;
    PUNICODE_STRING AccountName = NULL;
    PUNICODE_STRING AuthenticatingAuthority = NULL;
    PUNICODE_STRING MachineName = NULL;
    PVOID LocalAuthInfo = NULL;
    PTOKEN_GROUPS LocalGroups = NULL;
    HANDLE TokenHandle = NULL;
    ULONG i;
    ULONG PackageId;
    SECURITY_LOGON_TYPE LogonType;
    NTSTATUS Status;

    PUNICODE_STRING UserName = NULL;
    PUNICODE_STRING LogonDomainName = NULL;
    BOOLEAN IsS4ULogon = FALSE;
//    UNICODE_STRING LogonServer;

    /* The reply overlays the request (LogonId lies over LogonType and its neighbours): the fields of the
     * request are read once, here, and the package writes into these, never into the message. The reply
     * is written from them at the end (LsapSetLogonUserReply) */
    PVOID ClientAuthInfo;
    ULONG AuthInfoLength;
    PTOKEN_GROUPS ClientLocalGroups;
    ULONG LocalGroupsCount;
    TOKEN_SOURCE SourceContext;
    PVOID ProfileBuffer = NULL;
    ULONG ProfileBufferLength = 0;
    LUID LogonId = {0, 0};
    NTSTATUS SubStatus = STATUS_SUCCESS;
    HANDLE ClientToken = NULL;
    /* TRUE once the package has logged the user on: from then on the logon session of LogonId is this
     * request's own, and a failure ends it. Before, the package has cleaned up its own failure */
    BOOLEAN PackageLoggedOn = FALSE;


    TRACE("LsapLogonUser(%p %p)\n", RequestMsg, LogonContext);

    /* the thread of the caller (a logon with new credentials clones its effective token) */
    LogonContext->RequestClientId = RequestMsg->h.ClientId;

    PackageId = RequestMsg->LogonUser.Request.AuthenticationPackage;
    LogonType = RequestMsg->LogonUser.Request.LogonType;
    ClientAuthInfo = RequestMsg->LogonUser.Request.AuthenticationInformation;
    AuthInfoLength = RequestMsg->LogonUser.Request.AuthenticationInformationLength;
    ClientLocalGroups = RequestMsg->LogonUser.Request.LocalGroups;
    LocalGroupsCount = RequestMsg->LogonUser.Request.LocalGroupsCount;
    SourceContext = RequestMsg->LogonUser.Request.SourceContext;

    if (AuthInfoLength > LSAP_MAX_SUBMIT_LENGTH)
    {
        ERR("The authentication information is too long (%lu)\n", AuthInfoLength);
        Status = STATUS_INVALID_PARAMETER;
        goto done;
    }

    /* Get the right authentication package */
    Package = LsapGetAuthenticationPackage(PackageId);
    if (Package == NULL)
    {
        ERR("LsapGetAuthenticationPackage() failed to find a package\n");
        Status = STATUS_NO_SUCH_PACKAGE;
        goto done;
    }

    if (AuthInfoLength > 0)
    {
        /* Allocate the local authentication info buffer */
        LocalAuthInfo = RtlAllocateHeap(RtlGetProcessHeap(),
                                        HEAP_ZERO_MEMORY,
                                        AuthInfoLength);
        if (LocalAuthInfo == NULL)
        {
            ERR("RtlAllocateHeap() failed\n");
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto done;
        }

        /* Read the authentication info from the callers address space */
        Status = NtReadVirtualMemory(LogonContext->ClientProcessHandle,
                                     ClientAuthInfo,
                                     LocalAuthInfo,
                                     AuthInfoLength,
                                     NULL);
        if (!NT_SUCCESS(Status))
        {
            ERR("NtReadVirtualMemory() failed (Status 0x%08lx)\n", Status);
            goto done;
        }
    }

    /* Is it an S4U logon of the MSV1_0 package (a logon without credentials)? */
    if (LocalAuthInfo != NULL &&
        AuthInfoLength >= sizeof(ULONG) &&
        *(PULONG)LocalAuthInfo == MsV1_0S4ULogon &&
        Package->Name != NULL &&
        Package->Name->Length == sizeof(MSV1_0_PACKAGE_NAME) - sizeof(CHAR) &&
        _strnicmp(Package->Name->Buffer, MSV1_0_PACKAGE_NAME, Package->Name->Length) == 0)
    {
        IsS4ULogon = TRUE;
    }

    /* A logon with new credentials makes no new account logon: no package, no logon rights (an S4U request with
     * this type is the package's to refuse) */
    if (LogonType == NewCredentials && !IsS4ULogon)
    {
        if (LocalAuthInfo == NULL)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto done;
        }

        Status = LsapNewCredentialsLogon(RequestMsg,
                                         LogonContext,
                                         LocalAuthInfo,
                                         AuthInfoLength,
                                         ClientAuthInfo,
                                         SourceContext);
        /* The request holds the plain password, which this logon does not use: never leave it in freed memory */
        RtlSecureZeroMemory(LocalAuthInfo, AuthInfoLength);
        RtlFreeHeap(RtlGetProcessHeap(), 0, LocalAuthInfo);
        /* it wrote the reply on success; a failure leaves nothing of the request in it */
        if (!NT_SUCCESS(Status))
            LsapSetLogonUserReply(RequestMsg, NULL, 0, &LogonId, NULL, STATUS_SUCCESS);
        return Status;
    }

    if (LocalGroupsCount > 0)
    {
        Status = LsapCopyLocalGroups(LogonContext,
                                     ClientLocalGroups,
                                     LocalGroupsCount,
                                     &LocalGroups);
        if (!NT_SUCCESS(Status))
        {
            ERR("LsapCopyLocalGroups failed (Status 0x%08lx)\n", Status);
            goto done;
        }

        TRACE("GroupCount: %lu\n", LocalGroups->GroupCount);

        /* Groups of the caller's choice go into the token only for a caller that holds SeTcbPrivilege:
         * anybody else could log on with their own password and add Administrators, a service SID or
         * the logon SID of another session (see LsapCheckUntrustedLocalGroups) */
        if (!LogonContext->TrustedCaller)
        {
            Status = LsapCheckUntrustedLocalGroups(LocalGroups);
            if (!NT_SUCCESS(Status))
            {
                /* Nothing was logged on yet: done: deletes no logon session */
                ERR("LsapLogonUser: LocalGroups refused for a caller without SeTcbPrivilege\n");
                goto done;
            }
        }
    }

    if (Package->LsaApLogonUserEx2 != NULL)
    {
        Status = Package->LsaApLogonUserEx2((PLSA_CLIENT_REQUEST)LogonContext,
                                            LogonType,
                                            LocalAuthInfo,
                                            ClientAuthInfo,
                                            AuthInfoLength,
                                            &ProfileBuffer,
                                            &ProfileBufferLength,
                                            &LogonId,
                                            &SubStatus,
                                            &TokenInformationType,
                                            &TokenInformation,
                                            &AccountName,
                                            &AuthenticatingAuthority,
                                            &MachineName,
                                            NULL,  /* FIXME: PSECPKG_PRIMARY_CRED PrimaryCredentials */
                                            NULL); /* FIXME: PSECPKG_SUPPLEMENTAL_CRED_ARRAY *SupplementalCredentials */
    }
    else if (Package->LsaApLogonUserEx != NULL)
    {
        Status = Package->LsaApLogonUserEx((PLSA_CLIENT_REQUEST)LogonContext,
                                           LogonType,
                                           LocalAuthInfo,
                                           ClientAuthInfo,
                                           AuthInfoLength,
                                           &ProfileBuffer,
                                           &ProfileBufferLength,
                                           &LogonId,
                                           &SubStatus,
                                           &TokenInformationType,
                                           &TokenInformation,
                                           &AccountName,
                                           &AuthenticatingAuthority,
                                           &MachineName);
    }
    else
    {
        Status = Package->LsaApLogonUser((PLSA_CLIENT_REQUEST)LogonContext,
                                         LogonType,
                                         LocalAuthInfo,
                                         ClientAuthInfo,
                                         AuthInfoLength,
                                         &ProfileBuffer,
                                         &ProfileBufferLength,
                                         &LogonId,
                                         &SubStatus,
                                         &TokenInformationType,
                                         &TokenInformation,
                                         &AccountName,
                                         &AuthenticatingAuthority);
    }

    if (!NT_SUCCESS(Status))
    {
        ERR("LsaApLogonUser/Ex/2 failed (Status 0x%08lx)\n", Status);
        goto done;
    }
    PackageLoggedOn = TRUE;

    if (LocalGroups != NULL && LocalGroups->GroupCount > 0)
    {
        /* Add local groups to the token information */
        Status = LsapAddLocalGroups(TokenInformation,
                                    TokenInformationType,
                                    LocalGroups);
        if (!NT_SUCCESS(Status))
        {
            ERR("LsapAddLocalGroupsToTokenInfo() failed (Status 0x%08lx)\n", Status);
            goto done;
        }
    }

    /* A logon the caller gave no logon SID for gets one (before the default DACL, which names it) */
    Status = LsapAddLogonSid(TokenInformation, TokenInformationType);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapAddLogonSid() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    Status = LsapAddDefaultGroups(TokenInformation,
                                  TokenInformationType,
                                  LogonType);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapAddDefaultGroups() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    Status = LsapAddSamGroups(TokenInformation,
                              TokenInformationType);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapAddSamGroups() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    /* The groups are complete: the logon rights of the user and its groups decide whether this type of logon is granted */
    Status = LsapCheckLogonRights(TokenInformation,
                                  TokenInformationType,
                                  LogonType);
    if (!NT_SUCCESS(Status))
    {
        WARN("LsapCheckLogonRights() refused the logon type %lu (Status 0x%08lx)\n", LogonType, Status);
        goto done;
    }

    Status = LsapSetTokenOwner(TokenInformation,
                               TokenInformationType);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapSetTokenOwner() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    Status = LsapAddTokenDefaultDacl(TokenInformation,
                                     TokenInformationType);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapAddTokenDefaultDacl() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    Status = LsapSetPrivileges(TokenInformation,
                               TokenInformationType);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapSetPrivileges() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    if (TokenInformationType == LsaTokenInformationNull)
    {
        TOKEN_USER TokenUser;
        TOKEN_PRIMARY_GROUP TokenPrimaryGroup;
        TOKEN_GROUPS NoGroups = {0};
        TOKEN_PRIVILEGES NoPrivileges = {0};

        TokenInfo0 = (PLSA_TOKEN_INFORMATION_NULL)TokenInformation;

        TokenUser.User.Sid = LsapWorldSid;
        TokenUser.User.Attributes = 0;
        TokenPrimaryGroup.PrimaryGroup = LsapWorldSid;

        Qos.Length = sizeof(SECURITY_QUALITY_OF_SERVICE);
        Qos.ImpersonationLevel = SecurityImpersonation;
        Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
        Qos.EffectiveOnly = TRUE;

        ObjectAttributes.Length = sizeof(OBJECT_ATTRIBUTES);
        ObjectAttributes.RootDirectory = NULL;
        ObjectAttributes.ObjectName = NULL;
        ObjectAttributes.Attributes = 0;
        ObjectAttributes.SecurityDescriptor = NULL;
        ObjectAttributes.SecurityQualityOfService = &Qos;

        /* Create the logon token */
        Status = NtCreateToken(&TokenHandle,
                               TOKEN_ALL_ACCESS,
                               &ObjectAttributes,
                               TokenImpersonation,
                               &LogonId,
                               &TokenInfo0->ExpirationTime,
                               &TokenUser,
                               &NoGroups,
                               &NoPrivileges,
                               NULL,
                               &TokenPrimaryGroup,
                               NULL,
                               &SourceContext);
    }
    else if (TokenInformationType == LsaTokenInformationV1)
    {
        TOKEN_PRIVILEGES NoPrivileges = {0};
        PSECURITY_DESCRIPTOR TokenSd;
        ULONG TokenSdSize;

        TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

        /* Set up a security descriptor for token object itself */
        Status = LsapCreateTokenSd(&TokenInfo1->User, &TokenSd, &TokenSdSize);
        if (!NT_SUCCESS(Status))
        {
            TokenSd = NULL;
        }

        Qos.Length = sizeof(SECURITY_QUALITY_OF_SERVICE);
        /* A caller without SeTcbPrivilege gets only an identification token of an S4U logon. The identity of the
         * caller counts, also over an untrusted connection: a caller that holds the privilege gets an
         * impersonation token (measured on Windows Server 2022 for a SYSTEM process over LsaConnectUntrusted) */
        Qos.ImpersonationLevel = (IsS4ULogon && !LogonContext->TrustedCaller &&
                                  !LsapIsRequestClientTrusted(LogonContext)) ?
                                 SecurityIdentification : SecurityImpersonation;
        Qos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
        Qos.EffectiveOnly = FALSE;

        ObjectAttributes.Length = sizeof(OBJECT_ATTRIBUTES);
        ObjectAttributes.RootDirectory = NULL;
        ObjectAttributes.ObjectName = NULL;
        ObjectAttributes.Attributes = 0;
        ObjectAttributes.SecurityDescriptor = TokenSd;
        ObjectAttributes.SecurityQualityOfService = &Qos;

        /* Create the logon token */
        Status = NtCreateToken(&TokenHandle,
                               TOKEN_ALL_ACCESS,
                               &ObjectAttributes,
                               (LogonType == Network || LogonType == NetworkCleartext) ? TokenImpersonation : TokenPrimary,
                               &LogonId,
                               &TokenInfo1->ExpirationTime,
                               &TokenInfo1->User,
                               TokenInfo1->Groups,
                               TokenInfo1->Privileges ? TokenInfo1->Privileges : &NoPrivileges,
                               &TokenInfo1->Owner,
                               &TokenInfo1->PrimaryGroup,
                               &TokenInfo1->DefaultDacl,
                               &SourceContext);

        /* Free the allocated security descriptor */
        RtlFreeHeap(RtlGetProcessHeap(), 0, TokenSd);

        if (!NT_SUCCESS(Status))
        {
            ERR("NtCreateToken failed (Status 0x%08lx)\n", Status);
            goto done;
        }

        /* The origin of the token of a service logon is the logon session of the caller, the service controller
           (Windows Server 2022, measured for LocalService and NetworkService: 0:3e7). Other logon types are not
           measured: they keep the origin they have. */
        if (LogonType == Service)
        {
            HANDLE CallerToken;
            TOKEN_STATISTICS CallerStatistics;
            TOKEN_ORIGIN CallerOrigin;
            ULONG CallerLength;

            if (NT_SUCCESS(NtOpenProcessToken(LogonContext->ClientProcessHandle, TOKEN_QUERY, &CallerToken)))
            {
                if (NT_SUCCESS(NtQueryInformationToken(CallerToken, TokenStatistics, &CallerStatistics,
                                                       sizeof(CallerStatistics), &CallerLength)))
                {
                    CallerOrigin.OriginatingLogonSession = CallerStatistics.AuthenticationId;
                    NtSetInformationToken(TokenHandle, TokenOrigin, &CallerOrigin, sizeof(CallerOrigin));
                }
                NtClose(CallerToken);
            }
        }
    }
    else
    {
        FIXME("TokenInformationType %d is not supported!\n", TokenInformationType);
        Status = STATUS_NOT_IMPLEMENTED;
        goto done;
    }

    if (NT_SUCCESS(Status))
        Status = LsapSetTokenSession(LogonContext, TokenHandle);
    if (!NT_SUCCESS(Status))
    {
        ERR("No logon token in the session of the caller (Status 0x%08lx)\n", Status);
        goto done;
    }

    if (LogonType == Interactive ||
        LogonType == Unlock ||
        LogonType == Batch ||
        LogonType == Service ||
        LogonType == NetworkCleartext)
    {
        UserName = &((PMSV1_0_INTERACTIVE_LOGON)LocalAuthInfo)->UserName;
        LogonDomainName = &((PMSV1_0_INTERACTIVE_LOGON)LocalAuthInfo)->LogonDomainName;
    }
    else if (AccountName != NULL && AuthenticatingAuthority != NULL)
    {
        /* The names the package authenticated (a network or S4U logon) */
        UserName = AccountName;
        LogonDomainName = AuthenticatingAuthority;
    }
    else
    {
        FIXME("LogonType %lu is not supported yet!\n", LogonType);
    }

    /* the user of a token of type "null" is Everyone (TokenInfo1 is NULL then) */
    Status = LsapSetLogonSessionData(&LogonId,
                                     LogonType,
                                     UserName,
                                     LogonDomainName,
                                     (TokenInfo1 != NULL) ? TokenInfo1->User.User.Sid : LsapWorldSid);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsapSetLogonSessionData failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    /*
     * Duplicate the token handle into the client process.
     * This must be the last step because we cannot
     * close the duplicated token handle in case something fails.
     */
    Status = NtDuplicateObject(NtCurrentProcess(),
                               TokenHandle,
                               LogonContext->ClientProcessHandle,
                               &ClientToken,
                               0,
                               0,
                               DUPLICATE_SAME_ACCESS | DUPLICATE_SAME_ATTRIBUTES | DUPLICATE_CLOSE_SOURCE);
    /* DUPLICATE_CLOSE_SOURCE closed our handle, also when the duplication failed: closing it again below
     * would close whatever handle another thread of this process has got under that value since */
    TokenHandle = NULL;
    if (!NT_SUCCESS(Status))
    {
        ERR("NtDuplicateObject failed (Status 0x%08lx)\n", Status);
        ClientToken = NULL;
        goto done;
    }

done:
    /* A token that did not reach the client goes first: while it is open, the kernel keeps its logon session */
    if (TokenHandle != NULL)
        NtClose(TokenHandle);

    if (!NT_SUCCESS(Status))
    {
        /* End the logon session only if this request's package logon made it; a package that fails has
         * cleaned up its own logon, and before it no LogonId exists */
        if (PackageLoggedOn)
        {
            /* Notify the authentification package of the failure */
            Package->LsaApLogonTerminated(&LogonId);

            /* Delete the logon session */
            LsapDeleteLogonSession(&LogonId);
        }

        /* Release the profile buffer (in the client's memory, where the package put it) */
        if (ProfileBuffer != NULL)
            LsapFreeClientBuffer((PLSA_CLIENT_REQUEST)LogonContext, ProfileBuffer);

        LsapSetLogonUserReply(RequestMsg, NULL, 0, NULL, NULL, SubStatus);
    }
    else
    {
        LsapSetLogonUserReply(RequestMsg, ProfileBuffer, ProfileBufferLength, &LogonId, ClientToken, SubStatus);
    }

    /* Free the local groups */
    if (LocalGroups != NULL)
    {
        for (i = 0; i < LocalGroups->GroupCount; i++)
        {
            if (LocalGroups->Groups[i].Sid != NULL)
                RtlFreeHeap(RtlGetProcessHeap(), 0, LocalGroups->Groups[i].Sid);
        }

        RtlFreeHeap(RtlGetProcessHeap(), 0, LocalGroups);
    }

    /* Free the local authentication info buffer (it can hold the plain password: the package erases the
     * one it used, not the one of a request it refused before it decoded it) */
    if (LocalAuthInfo != NULL)
    {
        RtlSecureZeroMemory(LocalAuthInfo, AuthInfoLength);
        RtlFreeHeap(RtlGetProcessHeap(), 0, LocalAuthInfo);
    }

    /* Free the token information */
    if (TokenInformation != NULL)
    {
        if (TokenInformationType == LsaTokenInformationNull)
        {
            TokenInfo0 = (PLSA_TOKEN_INFORMATION_NULL)TokenInformation;

            if (TokenInfo0 != NULL)
            {
                if (TokenInfo0->Groups != NULL)
                {
                    for (i = 0; i < TokenInfo0->Groups->GroupCount; i++)
                    {
                        if (TokenInfo0->Groups->Groups[i].Sid != NULL)
                            LsapFreeHeap(TokenInfo0->Groups->Groups[i].Sid);
                    }

                    LsapFreeHeap(TokenInfo0->Groups);
                }

                LsapFreeHeap(TokenInfo0);
            }
        }
        else if (TokenInformationType == LsaTokenInformationV1)
        {
            TokenInfo1 = (PLSA_TOKEN_INFORMATION_V1)TokenInformation;

            if (TokenInfo1 != NULL)
            {
                if (TokenInfo1->User.User.Sid != NULL)
                    LsapFreeHeap(TokenInfo1->User.User.Sid);

                if (TokenInfo1->Groups != NULL)
                {
                    for (i = 0; i < TokenInfo1->Groups->GroupCount; i++)
                    {
                        if (TokenInfo1->Groups->Groups[i].Sid != NULL)
                            LsapFreeHeap(TokenInfo1->Groups->Groups[i].Sid);
                    }

                    LsapFreeHeap(TokenInfo1->Groups);
                }

                if (TokenInfo1->PrimaryGroup.PrimaryGroup != NULL)
                    LsapFreeHeap(TokenInfo1->PrimaryGroup.PrimaryGroup);

                if (TokenInfo1->Privileges != NULL)
                    LsapFreeHeap(TokenInfo1->Privileges);

                if (TokenInfo1->Owner.Owner != NULL)
                    LsapFreeHeap(TokenInfo1->Owner.Owner);

                if (TokenInfo1->DefaultDacl.DefaultDacl != NULL)
                    LsapFreeHeap(TokenInfo1->DefaultDacl.DefaultDacl);

                LsapFreeHeap(TokenInfo1);
            }
        }
        else
        {
            FIXME("TokenInformationType %d is not supported!\n", TokenInformationType);
        }
    }

    /* Free the account name */
    if (AccountName != NULL)
    {
        if (AccountName->Buffer != NULL)
            LsapFreeHeap(AccountName->Buffer);

        LsapFreeHeap(AccountName);
    }

    /* Free the authentication authority */
    if (AuthenticatingAuthority != NULL)
    {
        if (AuthenticatingAuthority->Buffer != NULL)
            LsapFreeHeap(AuthenticatingAuthority->Buffer);

        LsapFreeHeap(AuthenticatingAuthority);
    }

    /* Free the machine name */
    if (MachineName != NULL)
    {
        if (MachineName->Buffer != NULL)
            LsapFreeHeap(MachineName->Buffer);

        LsapFreeHeap(MachineName);
    }

    TRACE("LsapLogonUser done (Status 0x%08lx)\n", Status);

    return Status;
}

/* EOF */
