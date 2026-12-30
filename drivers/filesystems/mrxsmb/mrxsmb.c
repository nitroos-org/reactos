/*
 * PROJECT:     NitroOS SMB mini-redirector
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Mini-redirector on rdbss: every operation that needs the server is an
 *              upcall to the user-mode SMB engine (upcall.c, smbupcall.h)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka
 */

/*
 * Shape (measured on Windows 10 22H2 and Server 2022, see the SMB-00 evidence):
 * the provider registers with MUP by device object as \Device\LanmanRedirector,
 * which MUP makes a link to \Device\Mup\;LanmanRedirector. A drive letter of a
 * logon session is a link to \Device\LanmanRedirector\;X:<logon id>\server\share;
 * UNC names come through \??\UNC -> \Device\Mup. Opens through MUP report
 * \Device\Mup\server\share\... as their name.
 *
 * Everything the engine returns is checked here before rdbss or a caller sees it:
 * sizes against what was asked, structures of returned information, statuses.
 */

#include "mrxsmb.h"

#define NDEBUG
#include <debug.h>

#define SMB_CLOSE_TIMEOUT_SECONDS 30

PRDBSS_DEVICE_OBJECT SmbRdrDevice;
static MINIRDR_DISPATCH SmbDispatch;
static HANDLE SmbMupHandle;
static PFILE_OBJECT SmbRdrDeviceFileObject;     /* a device FCB open, for translated prefix claims */
static BOOLEAN SmbLogonCallbackRegistered;

typedef NTSTATUS (NTAPI *PFN_REGISTER_UNC_PROVIDER_EX)(PHANDLE, PUNICODE_STRING, PDEVICE_OBJECT, ULONG);

#define SmbVNetRoot(V) ((PSMB_VNETROOT)((PMRX_V_NET_ROOT)(V))->Context)
#define SmbSrvOpen(S) ((PSMB_SRVOPEN)((PMRX_SRV_OPEN)(S))->Context)

/* Helpers ******************************************************************/

static
PEPROCESS
SmbRequesterProcess(PRX_CONTEXT RxContext)
{
    if (RxContext->CurrentIrp != NULL && RxContext->CurrentIrp->Tail.Overlay.Thread != NULL)
        return IoThreadToProcess(RxContext->CurrentIrp->Tail.Overlay.Thread);
    return IoGetCurrentProcess();
}

/* The engine's own opens of a share would wait for the engine: refuse them */
static
BOOLEAN
SmbIsRecursion(PRX_CONTEXT RxContext)
{
    return SmbIsEngineProcess(SmbRequesterProcess(RxContext));
}

/* "\dir\file" -> "dir\file" */
static
VOID
SmbStripLeadingSeparator(PUNICODE_STRING Name)
{
    if (Name->Length >= sizeof(WCHAR) && Name->Buffer[0] == OBJ_NAME_PATH_SEPARATOR)
    {
        Name->Buffer++;
        Name->Length -= sizeof(WCHAR);
        Name->MaximumLength = Name->Length;
    }
}

static
NTSTATUS
SmbSendAndCheck(PSMB_REQUEST Request, ULONG Timeout)
{
    NTSTATUS Status = SmbSendRequest(Request, Timeout);

    if (!NT_SUCCESS(Status))
        return Status;
    return SmbReplyStatus(Request, 0, NULL, NULL);
}

/* Explicit credentials of a tree connect (smbconn.h): nonpaged copies, wiped by SmbWipeCredentials */
typedef struct _SMB_CREDENTIALS
{
    UNICODE_STRING User;
    UNICODE_STRING Domain;
    UNICODE_STRING Password;
} SMB_CREDENTIALS, *PSMB_CREDENTIALS;

static
VOID
SmbWipeCredentials(PSMB_CREDENTIALS Creds)
{
    UNICODE_STRING *s[3] = { &Creds->User, &Creds->Domain, &Creds->Password };
    ULONG i;

    for (i = 0; i < 3; i++)
    {
        if (s[i]->Buffer != NULL)
        {
            RtlSecureZeroMemory(s[i]->Buffer, s[i]->MaximumLength);
            ExFreePoolWithTag(s[i]->Buffer, TAG_SMB_MISC);
        }
        RtlInitEmptyUnicodeString(s[i], NULL, 0);
    }
}

/* Tree connect (again, after an engine restart) for a virtual net root. Creds: the explicit
 * credentials of a new tree connect (NULL for reconnects and UNC opens) */
static
NTSTATUS
SmbConnect(PMRX_V_NET_ROOT VNetRoot, PSMB_VNETROOT Ext, PIRP Irp, PSMB_CREDENTIALS Creds)
{
    PMRX_NET_ROOT NetRoot = VNetRoot->pNetRoot;
    PMRX_SRV_CALL SrvCall = NetRoot->pSrvCall;
    UNICODE_STRING Server, Share;
    PSMBUP_CONNECT_REQUEST Fixed;
    PSMBUP_CONNECT_REPLY Reply;
    PSMB_REQUEST Request;
    LUID LogonId = VNetRoot->LogonId;
    ULONG Cursor = 0, Variable;
    NTSTATUS Status;

    PAGED_CODE();

    /* \server */
    Server = *SrvCall->pSrvCallName;
    SmbStripLeadingSeparator(&Server);

    /* \server\share, or \share */
    Share = *NetRoot->pNetRootName;
    if (Share.Length > SrvCall->pSrvCallName->Length &&
        RtlPrefixUnicodeString(SrvCall->pSrvCallName, &Share, TRUE) &&
        Share.Buffer[SrvCall->pSrvCallName->Length / sizeof(WCHAR)] == OBJ_NAME_PATH_SEPARATOR)
    {
        Share.Buffer += SrvCall->pSrvCallName->Length / sizeof(WCHAR);
        Share.Length -= SrvCall->pSrvCallName->Length;
    }
    SmbStripLeadingSeparator(&Share);

    if (Server.Length == 0 || Share.Length == 0)
        return STATUS_BAD_NETWORK_PATH;
    if (!Ext->ClientContextValid)
        return STATUS_NO_TOKEN;

    /* No engine yet: the starter (Workstation service) starts one */
    Status = SmbEnsureEngine(Irp);
    if (!NT_SUCCESS(Status))
        return Status;

    Variable = Server.Length + Share.Length;
    if (Creds != NULL)
        Variable += Creds->User.Length + Creds->Domain.Length + Creds->Password.Length;
    Status = SmbAllocateRequestForIrp(SmbUpConnect, Variable, &LogonId, Irp, &Request);
    if (!NT_SUCCESS(Status))
        return Status;

    Fixed = SmbRequestFixed(Request);
    Status = SmbRequestPutBytes(Request, &Cursor, Server.Buffer, Server.Length, &Fixed->Server);
    if (NT_SUCCESS(Status))
        Status = SmbRequestPutBytes(Request, &Cursor, Share.Buffer, Share.Length, &Fixed->Share);
    if (NT_SUCCESS(Status) && Creds != NULL)
    {
        Fixed->Flags |= SMBUP_CONNECT_EXPLICIT_CREDENTIALS;
        Status = SmbRequestPutBytes(Request, &Cursor, Creds->User.Buffer, Creds->User.Length, &Fixed->UserName);
        if (NT_SUCCESS(Status))
            Status = SmbRequestPutBytes(Request, &Cursor, Creds->Domain.Buffer, Creds->Domain.Length, &Fixed->Domain);
        if (NT_SUCCESS(Status))
            Status = SmbRequestPutBytes(Request, &Cursor, Creds->Password.Buffer, Creds->Password.Length, &Fixed->Password);
    }
    else if (NT_SUCCESS(Status) && Ext->Explicit)
    {
        /* A reconnect of an explicit-credential connection never becomes single sign-on */
        Fixed->Flags |= SMBUP_CONNECT_REQUIRE_EXPLICIT;
    }
    if (!NT_SUCCESS(Status))
    {
        SmbReleaseRequest(Request);
        return Status;
    }
    if (Ext->IsUse)
        Fixed->Flags |= SMBUP_CONNECT_USE;

    /* The engine gets a handle to the reduced copy of the user's token when it takes the request */
    if (Ext->EngineToken == NULL)
    {
        SmbReleaseRequest(Request);
        return STATUS_NO_TOKEN;
    }
    Request->Token = Ext->EngineToken;
    ObReferenceObject(Request->Token);
    Request->Irp = Irp;

    Status = SmbSendAndCheck(Request, 0);
    if (NT_SUCCESS(Status))
    {
        Reply = (PSMBUP_CONNECT_REPLY)(Request->Reply + 1);
        if (Reply->ConnectionId == 0 || Reply->ShareType != 1)
        {
            Status = (Reply->ShareType != 1) ? STATUS_BAD_DEVICE_TYPE : STATUS_INVALID_NETWORK_RESPONSE;
        }
        else
        {
            Ext->ConnectionId = Reply->ConnectionId;
            Ext->Generation = Request->Generation;
            Ext->MaxReadSize = min(max(Reply->MaxReadSize, 4096), SMBUP_MAX_IO);
            Ext->MaxWriteSize = min(max(Reply->MaxWriteSize, 4096), SMBUP_MAX_IO);
            /* Once explicit (given, or those of another connection to the server), always explicit */
            if (Reply->Flags & SMBUP_CONNECT_REPLY_EXPLICIT)
                Ext->Explicit = TRUE;
        }
    }

    DPRINT1("mrxsmb: connect %wZ\\%wZ logon %lx:%lx: %lx\n", &Server, &Share, LogonId.HighPart, LogonId.LowPart, Status);
    SmbReleaseRequest(Request);
    return Status;
}

/* The connection of a virtual net root, reconnecting once after an engine restart */
static
NTSTATUS
SmbGetConnection(PMRX_V_NET_ROOT VNetRoot, PULONGLONG ConnectionId, PIRP Irp)
{
    PSMB_VNETROOT Ext = SmbVNetRoot(VNetRoot);
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    ExAcquireFastMutex(&Ext->ConnectLock);
    if (Ext->Deleted)
    {
        /* net use /delete ended it: the files it orphaned do not bring it back */
        Ext->ConnectionId = 0;
        Status = STATUS_NETWORK_NAME_DELETED;
    }
    else if (Ext->ConnectionId == 0 || Ext->Generation != SmbCurrentGeneration())
    {
        Ext->ConnectionId = 0;
        Status = SmbConnect(VNetRoot, Ext, Irp, NULL);
    }
    *ConnectionId = Ext->ConnectionId;
    ExReleaseFastMutex(&Ext->ConnectLock);

    return Status;
}

/* The engine's handle of an open; a handle from before an engine restart is gone */
static
NTSTATUS
SmbGetHandle(PMRX_SRV_OPEN SrvOpen, PSMB_SRVOPEN *Out)
{
    PSMB_SRVOPEN Ext;

    if (SrvOpen == NULL || SrvOpen->Context == NULL)
        return STATUS_INVALID_HANDLE;
    Ext = SmbSrvOpen(SrvOpen);
    if (!Ext->Open)
        return STATUS_INVALID_HANDLE;
    if (Ext->Generation != SmbCurrentGeneration())
        return STATUS_CONNECTION_DISCONNECTED;
    *Out = Ext;
    return STATUS_SUCCESS;
}

static
NTSTATUS
SmbAllocateHandleRequest(PRX_CONTEXT RxContext, USHORT Opcode, ULONG VariableSize, PSMB_SRVOPEN *Handle, PSMB_REQUEST *Request)
{
    NTSTATUS Status;
    PMRX_V_NET_ROOT VNetRoot;

    Status = SmbGetHandle(RxContext->pRelevantSrvOpen, Handle);
    if (!NT_SUCCESS(Status))
        return Status;
    VNetRoot = RxContext->pRelevantSrvOpen->pVNetRoot;
    Status = SmbAllocateRequestForIrp(Opcode, VariableSize, &VNetRoot->LogonId, RxContext->CurrentIrp, Request);
    if (NT_SUCCESS(Status))
        (*Request)->Irp = RxContext->CurrentIrp;
    return Status;
}

/* Structure checks of returned information ********************************/

/*
 * Whether a string from the server can be one name: a separator or a zero character would
 * let a caller that adds the name to a path of its own end up at another place.
 */
static
BOOLEAN
SmbCheckNameCharacters(const UCHAR *Name, ULONG Length)
{
    ULONG i;

    for (i = 0; i < Length; i += sizeof(WCHAR))
    {
        WCHAR Char = *(const WCHAR UNALIGNED *)(Name + i);

        if (Char == UNICODE_NULL || Char == L'\\' || Char == L'/')
            return FALSE;
    }
    return TRUE;
}

/*
 * A chain of variable-size entries (directory or stream information), each with a name.
 * A last entry whose NextEntryOffset points exactly at the end of the data (a server that
 * pads the last entry) is accepted and its NextEntryOffset set to 0, so that a caller
 * walking the chain stops there.
 */
static
BOOLEAN
SmbCheckEntryChain(PUCHAR Data, ULONG Length, ULONG FixedSize, ULONG NameLengthOffset, ULONG ShortNameOffset)
{
    ULONG Offset = 0, Next, NameLength;

    if (Length == 0)
        return TRUE;
    if (Data == NULL)
        return FALSE;

    for (;;)
    {
        if (Length - Offset < FixedSize)
            return FALSE;
        Next = *(ULONG UNALIGNED *)(Data + Offset);
        NameLength = *(ULONG UNALIGNED *)(Data + Offset + NameLengthOffset);
        if (NameLength == 0 || NameLength > Length - Offset - FixedSize || (NameLength & 1))
            return FALSE;
        if (!SmbCheckNameCharacters(Data + Offset + FixedSize, NameLength))
            return FALSE;
        if (ShortNameOffset != 0)
        {
            UCHAR ShortLength = Data[Offset + ShortNameOffset];

            if (ShortLength > 12 * sizeof(WCHAR) || (ShortLength & 1))
                return FALSE;
            /* ShortName is the next WCHAR after the length */
            if (!SmbCheckNameCharacters(Data + Offset + ShortNameOffset + sizeof(WCHAR), ShortLength))
                return FALSE;
        }
        if (Next == 0)
            return TRUE;
        if (Next < FixedSize + NameLength || (Next % sizeof(LONGLONG)) != 0 || Next > Length - Offset)
            return FALSE;
        if (Next == Length - Offset)
        {
            *(ULONG UNALIGNED *)(Data + Offset) = 0;
            return TRUE;
        }
        Offset += Next;
    }
}

static
BOOLEAN
SmbCheckDirectoryData(FILE_INFORMATION_CLASS Class, PUCHAR Data, ULONG Length)
{
    switch (Class)
    {
        case FileDirectoryInformation:
            return SmbCheckEntryChain(Data, Length, FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName),
                                      FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileNameLength), 0);
        case FileFullDirectoryInformation:
            return SmbCheckEntryChain(Data, Length, FIELD_OFFSET(FILE_FULL_DIR_INFORMATION, FileName),
                                      FIELD_OFFSET(FILE_FULL_DIR_INFORMATION, FileNameLength), 0);
        case FileBothDirectoryInformation:
            return SmbCheckEntryChain(Data, Length, FIELD_OFFSET(FILE_BOTH_DIR_INFORMATION, FileName),
                                      FIELD_OFFSET(FILE_BOTH_DIR_INFORMATION, FileNameLength),
                                      FIELD_OFFSET(FILE_BOTH_DIR_INFORMATION, ShortNameLength));
        case FileNamesInformation:
            return SmbCheckEntryChain(Data, Length, FIELD_OFFSET(FILE_NAMES_INFORMATION, FileName),
                                      FIELD_OFFSET(FILE_NAMES_INFORMATION, FileNameLength), 0);
        case FileIdBothDirectoryInformation:
            return SmbCheckEntryChain(Data, Length, FIELD_OFFSET(FILE_ID_BOTH_DIR_INFORMATION, FileName),
                                      FIELD_OFFSET(FILE_ID_BOTH_DIR_INFORMATION, FileNameLength),
                                      FIELD_OFFSET(FILE_ID_BOTH_DIR_INFORMATION, ShortNameLength));
        case FileIdFullDirectoryInformation:
            return SmbCheckEntryChain(Data, Length, FIELD_OFFSET(FILE_ID_FULL_DIR_INFORMATION, FileName),
                                      FIELD_OFFSET(FILE_ID_FULL_DIR_INFORMATION, FileNameLength), 0);
        default:
            return FALSE;
    }
}

/* Fixed size of a file information class we pass to the engine; 0 = variable, ~0 = not passed */
static
ULONG
SmbFileInfoSize(FILE_INFORMATION_CLASS Class)
{
    switch (Class)
    {
        case FileBasicInformation: return sizeof(FILE_BASIC_INFORMATION);
        case FileStandardInformation: return sizeof(FILE_STANDARD_INFORMATION);
        case FileInternalInformation: return sizeof(FILE_INTERNAL_INFORMATION);
        case FileEaInformation: return sizeof(FILE_EA_INFORMATION);
        case FileNetworkOpenInformation: return sizeof(FILE_NETWORK_OPEN_INFORMATION);
        case FileAttributeTagInformation: return sizeof(FILE_ATTRIBUTE_TAG_INFORMATION);
        case FileStreamInformation: return 0;
        default: return MAXULONG;
    }
}

static
BOOLEAN
SmbCheckVolumeData(FS_INFORMATION_CLASS Class, PUCHAR Data, ULONG Length)
{
    switch (Class)
    {
        case FileFsVolumeInformation:
        {
            PFILE_FS_VOLUME_INFORMATION Info = (PFILE_FS_VOLUME_INFORMATION)Data;

            return Length >= FIELD_OFFSET(FILE_FS_VOLUME_INFORMATION, VolumeLabel) &&
                   Info->VolumeLabelLength <= Length - FIELD_OFFSET(FILE_FS_VOLUME_INFORMATION, VolumeLabel) &&
                   !(Info->VolumeLabelLength & 1);
        }
        case FileFsSizeInformation:
            return Length == sizeof(FILE_FS_SIZE_INFORMATION);
        case FileFsFullSizeInformation:
            return Length == sizeof(FILE_FS_FULL_SIZE_INFORMATION);
        case FileFsAttributeInformation:
        {
            PFILE_FS_ATTRIBUTE_INFORMATION Info = (PFILE_FS_ATTRIBUTE_INFORMATION)Data;

            return Length >= FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName) &&
                   Info->FileSystemNameLength <= Length - FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName) &&
                   !(Info->FileSystemNameLength & 1);
        }
        default:
            return FALSE;
    }
}

/* Name resolution ***********************************************************/

static
VOID
NTAPI
SmbCreateSrvCallWorker(PVOID Context)
{
    PMRX_SRVCALL_CALLBACK_CONTEXT CallbackContext = Context;
    PMRX_SRVCALLDOWN_STRUCTURE Calldown = CallbackContext->SrvCalldownStructure;
    PMRX_SRV_CALL SrvCall = Calldown->SrvCall;

    /* Nothing to connect yet: the engine connects per (server, share, logon) */
    if (SrvCall->pSrvCallName == NULL || SrvCall->pSrvCallName->Length < 2 * sizeof(WCHAR) ||
        SrvCall->pSrvCallName->Length > 512 * sizeof(WCHAR))
    {
        CallbackContext->Status = STATUS_BAD_NETWORK_PATH;
    }
    else
    {
        CallbackContext->Status = STATUS_SUCCESS;
    }
    CallbackContext->RecommunicateContext = NULL;
    Calldown->CallBack(CallbackContext);
}

static
NTSTATUS
NTAPI
SmbCreateSrvCall(PMRX_SRV_CALL SrvCall, PMRX_SRVCALL_CALLBACK_CONTEXT CallbackContext)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(SrvCall);

    if (IoGetCurrentProcess() == RxGetRDBSSProcess())
    {
        SmbCreateSrvCallWorker(CallbackContext);
    }
    else
    {
        Status = RxDispatchToWorkerThread(SmbRdrDevice, DelayedWorkQueue, SmbCreateSrvCallWorker, CallbackContext);
        if (!NT_SUCCESS(Status))
        {
            CallbackContext->Status = Status;
            CallbackContext->SrvCalldownStructure->CallBack(CallbackContext);
        }
    }

    /* rdbss waits for the callback */
    return STATUS_PENDING;
}

static
NTSTATUS
NTAPI
SmbSrvCallWinnerNotify(PMRX_SRV_CALL SrvCall, BOOLEAN ThisMinirdrIsTheWinner, PVOID RecommunicateContext)
{
    UNREFERENCED_PARAMETER(ThisMinirdrIsTheWinner);
    UNREFERENCED_PARAMETER(RecommunicateContext);
    SrvCall->Context = NULL;
    return STATUS_SUCCESS;
}

#ifndef SE_GROUP_USE_FOR_DENY_ONLY
#define SE_GROUP_USE_FOR_DENY_ONLY 0x00000010
#endif
#ifndef SE_GROUP_INTEGRITY
#define SE_GROUP_INTEGRITY 0x00000020
#endif
#ifndef DISABLE_MAX_PRIVILEGE
#define DISABLE_MAX_PRIVILEGE 0x1
#endif

/* ntoskrnl export (NDK) */
NTSTATUS
NTAPI
ObSetSecurityObjectByPointer(
    _In_ PVOID Object,
    _In_ SECURITY_INFORMATION SecurityInformation,
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor);

/* Groups that stay enabled in the engine's copy: broad groups every local user has, which
 * the LSA port (Everyone: connect) and system-wide readable objects grant */
static
BOOLEAN
SmbKeepGroupEnabled(PSID Sid)
{
    static SID_IDENTIFIER_AUTHORITY LocalAuthority = {SECURITY_LOCAL_SID_AUTHORITY};
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    PISID s = Sid;

    if (RtlEqualSid(Sid, SeExports->SeWorldSid) ||
        RtlEqualSid(Sid, SeExports->SeLocalSid) ||
        RtlEqualSid(Sid, SeExports->SeAuthenticatedUsersSid) ||
        RtlEqualSid(Sid, SeExports->SeInteractiveSid) ||
        RtlEqualSid(Sid, SeExports->SeAliasUsersSid))
        return TRUE;
    /* CONSOLE LOGON (S-1-2-1), This Organization (S-1-5-15) */
    if (s->SubAuthorityCount == 1 &&
        ((!memcmp(&s->IdentifierAuthority, &LocalAuthority, sizeof(LocalAuthority)) && s->SubAuthority[0] == 1) ||
         (!memcmp(&s->IdentifierAuthority, &NtAuthority, sizeof(NtAuthority)) &&
          s->SubAuthority[0] == SECURITY_THIS_ORGANIZATION_RID)))
        return TRUE;
    return FALSE;
}

/*
 * The token the engine receives for a CONNECT: a filtered copy of the caller's (static,
 * impersonation-level) token. Same user, same logon session (AuthenticationId), so that the
 * engine's single sign-on works: the LSA computes the NTLM response from the logon session of the
 * impersonating thread and needs nothing else of the token. Every privilege is removed but
 * SeChangeNotifyPrivilege, and the user SID, the logon SID, Administrators and every other
 * group but the broad ones of SmbKeepGroupEnabled are deny-only: impersonating it, the engine
 * cannot open what the user, the user's logon session (window station, desktop) or the user's
 * groups were granted, and cannot open the token again with the user's rights.
 */
static
NTSTATUS
SmbCreateEngineToken(PACCESS_TOKEN ClientToken, PACCESS_TOKEN *EngineToken)
{
    PTOKEN_USER User = NULL;
    PTOKEN_GROUPS Groups = NULL, Disable = NULL;
    ULONG i, Count;
    NTSTATUS Status;

    PAGED_CODE();

    *EngineToken = NULL;
    Status = SeQueryInformationToken(ClientToken, TokenUser, (PVOID *)&User);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = SeQueryInformationToken(ClientToken, TokenGroups, (PVOID *)&Groups);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Count = Groups->GroupCount + 1;
    Disable = ExAllocatePoolZero(PagedPool,
                                 FIELD_OFFSET(TOKEN_GROUPS, Groups) + Count * sizeof(SID_AND_ATTRIBUTES),
                                 TAG_SMB_MISC);
    if (Disable == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    Disable->Groups[Disable->GroupCount++].Sid = User->User.Sid;
    for (i = 0; i < Groups->GroupCount; i++)
    {
        if ((Groups->Groups[i].Attributes & SE_GROUP_INTEGRITY) ||
            (Groups->Groups[i].Attributes & SE_GROUP_USE_FOR_DENY_ONLY) ||
            SmbKeepGroupEnabled(Groups->Groups[i].Sid))
            continue;
        Disable->Groups[Disable->GroupCount++].Sid = Groups->Groups[i].Sid;
    }

    Status = SeFilterToken(ClientToken, DISABLE_MAX_PRIVILEGE, Disable, NULL, NULL, EngineToken);
    if (!NT_SUCCESS(Status))
    {
        *EngineToken = NULL;
        goto Quit;
    }

    /* Who may open the copy: SYSTEM, and the engine (query and impersonate only). The engine's SSPI
     * backend opens its thread token again (OpenAsSelf) to keep it for single sign-on; with the user
     * SID deny-only the default descriptor (the user's) no longer admits that open. */
    {
        static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
        static const ULONG EngineRids[6] = {SECURITY_SERVICE_ID_BASE_RID, 589501614, 767465580, 2714278881,
                                            1358990225, 2449632110};   /* NT SERVICE\smbengine, see upcall.c */
        ULONG SidBuffer[2 + 6], AclBuffer[64];
        PSID EngineSid = (PSID)SidBuffer;
        PACL Acl = (PACL)AclBuffer;
        SECURITY_DESCRIPTOR Sd;

        RtlInitializeSid(EngineSid, &NtAuthority, 6);
        for (i = 0; i < 6; i++)
            *RtlSubAuthoritySid(EngineSid, i) = EngineRids[i];
        Status = RtlCreateAcl(Acl, sizeof(AclBuffer), ACL_REVISION);
        if (NT_SUCCESS(Status))
            Status = RtlAddAccessAllowedAce(Acl, ACL_REVISION, TOKEN_ALL_ACCESS, SeExports->SeLocalSystemSid);
        if (NT_SUCCESS(Status))
            Status = RtlAddAccessAllowedAce(Acl, ACL_REVISION, TOKEN_QUERY | TOKEN_IMPERSONATE, EngineSid);
        if (NT_SUCCESS(Status))
            Status = RtlCreateSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION);
        if (NT_SUCCESS(Status))
            Status = RtlSetDaclSecurityDescriptor(&Sd, TRUE, Acl, FALSE);
        if (NT_SUCCESS(Status))
            Status = ObSetSecurityObjectByPointer(*EngineToken, DACL_SECURITY_INFORMATION, &Sd);
        if (!NT_SUCCESS(Status))
        {
            ObDereferenceObject(*EngineToken);
            *EngineToken = NULL;
        }
    }

Quit:
    if (Disable != NULL)
        ExFreePoolWithTag(Disable, TAG_SMB_MISC);
    if (Groups != NULL)
        ExFreePool(Groups);
    if (User != NULL)
        ExFreePool(User);
    return Status;
}

/* Connection list (smbconn.h) ***********************************************/

static FAST_MUTEX SmbConnLock;
static LIST_ENTRY SmbConnList;
static ULONGLONG SmbConnNextId;

static
NTSTATUS
SmbCopyString(PUNICODE_STRING Out, PCWCH Buffer, ULONG Bytes, POOL_TYPE Pool)
{
    RtlInitEmptyUnicodeString(Out, NULL, 0);
    if (Bytes == 0)
        return STATUS_SUCCESS;
    if (Bytes > MAXUSHORT - sizeof(WCHAR))
        return STATUS_NAME_TOO_LONG;
    Out->Buffer = ExAllocatePoolZero(Pool, Bytes + sizeof(WCHAR), TAG_SMB_MISC);
    if (Out->Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(Out->Buffer, Buffer, Bytes);
    Out->Length = (USHORT)Bytes;
    Out->MaximumLength = (USHORT)(Bytes + sizeof(WCHAR));
    return STATUS_SUCCESS;
}

/*
 * The name of a new virtual net root: "\;X:<logon id>\server\share[\path]" (drive letter),
 * "\;:<session>\server\share[\path]" (rdbss's UNC form) or "\server\share[\path]". The logon id
 * of a drive-letter name must be the caller's (rdbss would otherwise build a connection of this
 * caller under another logon session's name). Sets Ext->Local and Ext->Remote ("\\server\...").
 */
static
NTSTATUS
SmbParseVNetRootName(PMRX_V_NET_ROOT VNetRoot, PSMB_VNETROOT Ext)
{
    PUNICODE_STRING Prefix = &((PV_NET_ROOT)VNetRoot)->PrefixEntry.Prefix;
    ULONG Chars = Prefix->Length / sizeof(WCHAR), i, Rest = 0;
    PWCH p = Prefix->Buffer;
    NTSTATUS Status;

    PAGED_CODE();

    Ext->Local = 0;
    Ext->Probe = FALSE;
    if (p == NULL || Chars < 2 || p[0] != OBJ_NAME_PATH_SEPARATOR)
        return STATUS_OBJECT_NAME_INVALID;

    if (p[1] == L';')
    {
        for (i = 2; i < Chars && p[i] != OBJ_NAME_PATH_SEPARATOR; i++)
            ;
        if (i == Chars)
            return STATUS_OBJECT_NAME_INVALID;
        Rest = i;
        if (i >= 4 && p[3] == L':' && ((p[2] >= L'A' && p[2] <= L'Z') || (p[2] >= L'a' && p[2] <= L'z') || p[2] == L'#'))
        {
            ULONGLONG Id = 0, Mine;
            ULONG Digits = i - 4, d;

            if (Digits != 16)
                return STATUS_ACCESS_DENIED;
            for (d = 4; d < i; d++)
            {
                WCHAR c = p[d];

                Id <<= 4;
                if (c >= L'0' && c <= L'9') Id |= c - L'0';
                else if (c >= L'a' && c <= L'f') Id |= c - L'a' + 10;
                else if (c >= L'A' && c <= L'F') Id |= c - L'A' + 10;
                else return STATUS_ACCESS_DENIED;
            }
            Mine = ((ULONGLONG)(ULONG)VNetRoot->LogonId.HighPart << 32) | VNetRoot->LogonId.LowPart;
            if (Id != Mine)
            {
                DPRINT1("mrxsmb: drive name of another logon session refused\n");
                return STATUS_ACCESS_DENIED;
            }
            if (p[2] == L'#')
                Ext->Probe = TRUE;      /* no drive: the answer to a credential check, never kept */
            else
                Ext->Local = (p[2] >= L'a') ? (WCHAR)(p[2] - L'a' + L'A') : p[2];
        }
        else if (p[2] != L':')
        {
            return STATUS_OBJECT_NAME_INVALID;
        }
    }

    /* "\" + "\server\share..." */
    Ext->Remote.MaximumLength = (USHORT)((Chars - Rest + 2) * sizeof(WCHAR));
    Ext->Remote.Buffer = ExAllocatePoolZero(PagedPool, Ext->Remote.MaximumLength, TAG_SMB_MISC);
    if (Ext->Remote.Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Ext->Remote.Buffer[0] = OBJ_NAME_PATH_SEPARATOR;
    RtlCopyMemory(Ext->Remote.Buffer + 1, p + Rest, (Chars - Rest) * sizeof(WCHAR));
    Ext->Remote.Length = (USHORT)((Chars - Rest + 1) * sizeof(WCHAR));
    Status = STATUS_SUCCESS;
    return Status;
}

/* One EA value of a validated buffer, as a nonpaged copy; Found = it was there. The IRP's buffer
 * is left as it is: rdbss constructs the virtual net root a second time after
 * STATUS_NETWORK_CREDENTIAL_CONFLICT (RxCreateTreeConnect) and needs the values again; the I/O
 * manager frees that kernel copy when the create returns. */
static
NTSTATUS
SmbTakeEaString(PFILE_FULL_EA_INFORMATION Ea, ULONG EaLength, PCSTR Name, ULONG MaxChars,
                PUNICODE_STRING Out, PBOOLEAN Found)
{
    PFILE_FULL_EA_INFORMATION e = Ea;
    ULONG NameLength = (ULONG)strlen(Name);
    NTSTATUS Status;

    *Found = FALSE;
    RtlInitEmptyUnicodeString(Out, NULL, 0);
    for (;;)
    {
        if (e->EaNameLength == NameLength && RtlEqualMemory(e->EaName, Name, NameLength))
        {
            PUCHAR Value = (PUCHAR)e->EaName + e->EaNameLength + 1;

            if (*Found || (e->EaValueLength & 1) || e->EaValueLength > MaxChars * sizeof(WCHAR))
                return STATUS_INVALID_PARAMETER;
            *Found = TRUE;
            Status = SmbCopyString(Out, (PCWCH)Value, e->EaValueLength, NonPagedPool);
            if (!NT_SUCCESS(Status))
                return Status;
        }
        if (e->NextEntryOffset == 0)
            break;
        e = (PFILE_FULL_EA_INFORMATION)((PUCHAR)e + e->NextEntryOffset);
    }
    UNREFERENCED_PARAMETER(EaLength);
    return STATUS_SUCCESS;
}

/*
 * A tree connect (net use, a mapped drive): an IRP_MJ_CREATE with FILE_CREATE_TREE_CONNECTION.
 * Not RxContext->Create.ThisIsATreeConnectOpen alone: rdbss sets it for MUP's prefix claims too
 * (RxPrefixClaim), which are plain UNC opens.
 */
static
BOOLEAN
SmbIsTreeConnect(PRX_CONTEXT RxContext)
{
    PIO_STACK_LOCATION Stack = RxContext->CurrentIrpSp;

    return RxContext->Create.ThisIsATreeConnectOpen && RxContext->CurrentIrp != NULL && Stack != NULL &&
           Stack->MajorFunction == IRP_MJ_CREATE &&
           BooleanFlagOn(Stack->Parameters.Create.Options, FILE_CREATE_TREE_CONNECTION);
}

/* The explicit credentials of a tree connect, from the create's EA buffer (smbconn.h).
 * *Explicit = FALSE: none given (single sign-on). */
static
NTSTATUS
SmbCaptureCredentials(PRX_CONTEXT RxContext, PSMB_CREDENTIALS Creds, PBOOLEAN Explicit)
{
    PFILE_FULL_EA_INFORMATION Ea = RxContext->Create.EaBuffer;
    ULONG EaLength = RxContext->Create.EaLength, ErrorOffset;
    BOOLEAN HasUser, HasDomain, HasPassword;
    NTSTATUS Status;

    PAGED_CODE();

    *Explicit = FALSE;
    RtlZeroMemory(Creds, sizeof(*Creds));
    if (!SmbIsTreeConnect(RxContext) || Ea == NULL || EaLength == 0)
        return STATUS_SUCCESS;

    /* The I/O manager checks a user-mode caller's buffer; a kernel-mode one is checked here */
    Status = IoCheckEaBufferValidity(Ea, EaLength, &ErrorOffset);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = SmbTakeEaString(Ea, EaLength, SMBCONN_EA_USERNAME, SMBCONN_MAX_USER_CHARS, &Creds->User, &HasUser);
    if (NT_SUCCESS(Status))
        Status = SmbTakeEaString(Ea, EaLength, SMBCONN_EA_DOMAIN, SMBCONN_MAX_DOMAIN_CHARS, &Creds->Domain, &HasDomain);
    if (NT_SUCCESS(Status))
        Status = SmbTakeEaString(Ea, EaLength, SMBCONN_EA_PASSWORD, SMBCONN_MAX_PASSWORD_CHARS, &Creds->Password, &HasPassword);
    if (!NT_SUCCESS(Status))
    {
        SmbWipeCredentials(Creds);
        return Status;
    }
    if (!HasUser && !HasDomain && !HasPassword)
        return STATUS_SUCCESS;
    /* A password or domain without a user name is not an identity */
    if (Creds->User.Length == 0)
    {
        SmbWipeCredentials(Creds);
        return STATUS_INVALID_PARAMETER;
    }
    *Explicit = TRUE;
    return STATUS_SUCCESS;
}

static
VOID
SmbListVNetRoot(PMRX_V_NET_ROOT VNetRoot, PSMB_VNETROOT Ext)
{
    ExAcquireFastMutex(&SmbConnLock);
    Ext->VNetRoot = VNetRoot;
    Ext->UseId = ++SmbConnNextId;
    InsertTailList(&SmbConnList, &Ext->UseLink);
    Ext->Listed = TRUE;
    ExReleaseFastMutex(&SmbConnLock);
}

static VOID SmbDisconnectNow(PMRX_V_NET_ROOT VNetRoot);

/*
 * A failed tree connect that says something about the name itself, the same for every caller (not a
 * disk share, a name that cannot be one). Every other failure belongs to the caller's own connection:
 * the engine connects per (logon session, server, share), so what one logon session gets (its
 * credentials refused, the identity it holds for the server, its own connection limit or back-off,
 * a cancelled or timed-out wait, a server or share that answers this user only) says nothing about
 * the share for another one.
 */
static
BOOLEAN
SmbIsNameFailure(NTSTATUS Status)
{
    return Status == STATUS_BAD_DEVICE_TYPE || Status == STATUS_OBJECT_NAME_INVALID;
}

static
NTSTATUS
NTAPI
SmbCreateVNetRoot(PMRX_CREATENETROOT_CONTEXT Context)
{
    PRX_CONTEXT RxContext = Context->RxContext;
    PMRX_V_NET_ROOT VNetRoot = (PMRX_V_NET_ROOT)Context->pVNetRoot;
    PMRX_NET_ROOT NetRoot = VNetRoot->pNetRoot;
    PSMB_VNETROOT Ext = SmbVNetRoot(VNetRoot);
    SECURITY_QUALITY_OF_SERVICE Qos;
    PIO_SECURITY_CONTEXT SecurityContext;
    SMB_CREDENTIALS Creds;
    BOOLEAN Explicit = FALSE;
    NTSTATUS Status;

    PAGED_CODE();

    ExInitializeFastMutex(&Ext->ConnectLock);
    RtlZeroMemory(&Creds, sizeof(Creds));

    /* Credentials first: whatever happens below, their copies in the IRP are wiped */
    Status = SmbCaptureCredentials(RxContext, &Creds, &Explicit);
    if (!NT_SUCCESS(Status))
        goto Done;

    Status = SmbParseVNetRootName(VNetRoot, Ext);
    if (!NT_SUCCESS(Status))
        goto Done;
    Ext->IsUse = SmbIsTreeConnect(RxContext) && !Ext->Probe;
    if (Ext->Probe && (!Explicit || !SmbIsTreeConnect(RxContext)))
    {
        /* A credential check is a tree connect with credentials, nothing else */
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }

    if (NetRoot->Type != NET_ROOT_DISK && NetRoot->Type != NET_ROOT_WILD)
    {
        /* M1: disk shares only (no IPC$ pipes, no printers) */
        Status = STATUS_BAD_DEVICE_TYPE;
        goto Done;
    }

    if (SmbIsRecursion(RxContext))
    {
        Status = STATUS_POSSIBLE_DEADLOCK;
        goto Done;
    }

    SecurityContext = RxContext->Create.NtCreateParameters.SecurityContext;
    if (SecurityContext == NULL || SecurityContext->AccessState == NULL)
    {
        Status = STATUS_ACCESS_DENIED;
        goto Done;
    }

    /* The user who connects: a static copy of the token, at impersonation level, so
     * that the engine can act as this user (and only as this user) for the connection.
     * The engine that uses it is on this machine (ServerIsRemote FALSE): a service that
     * impersonates its caller at impersonation level (the Workstation service in NetUseAdd)
     * connects as that caller; delegation level is not needed for that, as on Windows,
     * where the logon session's own credentials authenticate the connection */
    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityImpersonation;
    Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
    Qos.EffectiveOnly = FALSE;
    Status = SeCreateClientSecurityFromSubjectContext(&SecurityContext->AccessState->SubjectSecurityContext,
                                                      &Qos,
                                                      FALSE,
                                                      &Ext->ClientContext);
    if (!NT_SUCCESS(Status))
        goto Done;
    Ext->ClientContextValid = TRUE;

    if (SeTokenImpersonationLevel(Ext->ClientContext.ClientToken) < SecurityImpersonation &&
        SeTokenType(Ext->ClientContext.ClientToken) == TokenImpersonation)
    {
        Status = STATUS_BAD_IMPERSONATION_LEVEL;
        goto Done;
    }

    Status = SmbCreateEngineToken(Ext->ClientContext.ClientToken, &Ext->EngineToken);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("mrxsmb: no engine token (0x%08lx)\n", Status);
        Ext->EngineToken = NULL;
        goto Done;
    }

    /* The routine registered with SeRegisterLogonSessionTerminatedRoutine is called only for logon
     * sessions marked for it: without this the engine never heard of a logoff */
    if (!NT_SUCCESS(SeMarkLogonSessionForTerminationNotification(&VNetRoot->LogonId)))
        DPRINT1("mrxsmb: logon %lx:%lx not marked for its termination notice\n",
                VNetRoot->LogonId.HighPart, VNetRoot->LogonId.LowPart);

    /* "DOMAIN\user" (or "user") for the connection list; not a secret */
    if (Explicit)
    {
        Ext->User.MaximumLength = Creds.Domain.Length + Creds.User.Length + 2 * sizeof(WCHAR);
        Ext->User.Buffer = ExAllocatePoolZero(PagedPool, Ext->User.MaximumLength, TAG_SMB_MISC);
        if (Ext->User.Buffer == NULL)
        {
            Ext->User.MaximumLength = 0;
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Done;
        }
        if (Creds.Domain.Length != 0)
        {
            RtlAppendUnicodeStringToString(&Ext->User, &Creds.Domain);
            RtlAppendUnicodeToString(&Ext->User, L"\\");
        }
        RtlAppendUnicodeStringToString(&Ext->User, &Creds.User);
    }

    ExAcquireFastMutex(&Ext->ConnectLock);
    Status = SmbConnect(VNetRoot, Ext, RxContext->CurrentIrp, Explicit ? &Creds : NULL);
    ExReleaseFastMutex(&Ext->ConnectLock);

    if (Ext->Probe && NT_SUCCESS(Status))
    {
        /* The credentials fit the identity held for the server (or there is none): let go of the
         * binding at once and answer with a status that is no success, so that rdbss keeps nothing */
        SmbDisconnectNow(VNetRoot);
        Status = SMBCONN_STATUS_PROBE_OK;
    }
    else if (NT_SUCCESS(Status))
    {
        NetRoot->MRxNetRootState = MRX_NET_ROOT_STATE_GOOD;
        NetRoot->DeviceType = FILE_DEVICE_DISK;
        SmbListVNetRoot(VNetRoot, Ext);
    }

Done:
    SmbWipeCredentials(&Creds);
    Context->VirtualNetRootStatus = Status;
    if (!NT_SUCCESS(Status) && !SmbIsNameFailure(Status))
    {
        /* This logon session's connection to the share is what failed. Saying the net root failed
         * would make rdbss mark it bad for everyone who uses it (other connections to the share, and
         * every later connect to it, of every logon session) until it is scavenged */
        NetRoot->MRxNetRootState = MRX_NET_ROOT_STATE_GOOD;
        NetRoot->DeviceType = FILE_DEVICE_DISK;
        Context->NetRootStatus = STATUS_SUCCESS;
    }
    else
    {
        Context->NetRootStatus = Status;
    }
    Context->Callback(Context);

    /* rdbss expects STATUS_PENDING, the result is in the context */
    return STATUS_PENDING;
}

static
VOID
NTAPI
SmbExtractNetRootName(PUNICODE_STRING FilePathName, PMRX_SRV_CALL SrvCall, PUNICODE_STRING NetRootName, PUNICODE_STRING RestOfName)
{
    PWCH Start, End, Limit;

    Limit = (PWCH)((PUCHAR)FilePathName->Buffer + FilePathName->Length);
    Start = FilePathName->Buffer + min(SrvCall->pSrvCallName->Length, FilePathName->Length) / sizeof(WCHAR);

    /* \share up to the next separator */
    for (End = Start; End < Limit; End++)
    {
        if (*End == OBJ_NAME_PATH_SEPARATOR && End != Start)
            break;
    }

    NetRootName->Buffer = Start;
    NetRootName->Length = NetRootName->MaximumLength = (USHORT)((PUCHAR)End - (PUCHAR)Start);
    if (RestOfName != NULL)
    {
        RestOfName->Buffer = End;
        RestOfName->Length = RestOfName->MaximumLength = (USHORT)((PUCHAR)Limit - (PUCHAR)End);
    }
}

static
NTSTATUS
NTAPI
SmbFinalizeSrvCall(PMRX_SRV_CALL SrvCall, BOOLEAN Force)
{
    UNREFERENCED_PARAMETER(SrvCall);
    UNREFERENCED_PARAMETER(Force);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbFinalizeNetRoot(PMRX_NET_ROOT NetRoot, PBOOLEAN Force)
{
    UNREFERENCED_PARAMETER(NetRoot);
    UNREFERENCED_PARAMETER(Force);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbFinalizeVNetRoot(PMRX_V_NET_ROOT VNetRoot, PBOOLEAN Force)
{
    PSMB_VNETROOT Ext = SmbVNetRoot(VNetRoot);
    PSMBUP_DISCONNECT_REQUEST Fixed;
    PSMB_REQUEST Request;

    UNREFERENCED_PARAMETER(Force);
    PAGED_CODE();

    if (Ext == NULL)
        return STATUS_SUCCESS;

    /* Off the connection list before the memory goes (rdbss holds the prefix table lock here) */
    if (Ext->Listed)
    {
        ExAcquireFastMutex(&SmbConnLock);
        RemoveEntryList(&Ext->UseLink);
        Ext->Listed = FALSE;
        ExReleaseFastMutex(&SmbConnLock);
    }
    if (Ext->Remote.Buffer != NULL)
    {
        ExFreePoolWithTag(Ext->Remote.Buffer, TAG_SMB_MISC);
        RtlInitEmptyUnicodeString(&Ext->Remote, NULL, 0);
    }
    if (Ext->User.Buffer != NULL)
    {
        ExFreePoolWithTag(Ext->User.Buffer, TAG_SMB_MISC);
        RtlInitEmptyUnicodeString(&Ext->User, NULL, 0);
    }

    if (Ext->ConnectionId != 0 && Ext->Generation == SmbCurrentGeneration() &&
        NT_SUCCESS(SmbAllocateRequest(SmbUpDisconnect, 0, &VNetRoot->LogonId, &Request)))
    {
        Fixed = SmbRequestFixed(Request);
        Fixed->ConnectionId = Ext->ConnectionId;
        Fixed->Flags = Ext->IsUse ? SMBUP_DISCONNECT_USE : 0;
        SmbSendAndCheck(Request, SMB_CLOSE_TIMEOUT_SECONDS);
        SmbReleaseRequest(Request);
    }
    Ext->ConnectionId = 0;

    if (Ext->EngineToken != NULL)
    {
        ObDereferenceObject(Ext->EngineToken);
        Ext->EngineToken = NULL;
    }
    if (Ext->ClientContextValid)
    {
        SeDeleteClientSecurity(&Ext->ClientContext);
        Ext->ClientContextValid = FALSE;
    }
    return STATUS_SUCCESS;
}

/* Opens *********************************************************************/

/* Create options a client may ask of the server (the rest is for local file systems) */
#define SMB_CREATE_OPTIONS_MASK (FILE_DIRECTORY_FILE | FILE_WRITE_THROUGH | FILE_SEQUENTIAL_ONLY | \
    FILE_NO_INTERMEDIATE_BUFFERING | FILE_NON_DIRECTORY_FILE | FILE_NO_EA_KNOWLEDGE | \
    FILE_RANDOM_ACCESS | FILE_DELETE_ON_CLOSE | FILE_OPEN_FOR_BACKUP_INTENT | \
    FILE_OPEN_REPARSE_POINT | FILE_OPEN_NO_RECALL)

static
VOID
SmbCloseRemote(PMRX_V_NET_ROOT VNetRoot, ULONGLONG ConnectionId, ULONGLONG FileId)
{
    PSMBUP_HANDLE_REQUEST Fixed;
    PSMB_REQUEST Request;

    if (!NT_SUCCESS(SmbAllocateRequest(SmbUpClose, 0, &VNetRoot->LogonId, &Request)))
        return;
    Fixed = SmbRequestFixed(Request);
    Fixed->ConnectionId = ConnectionId;
    Fixed->FileId = FileId;
    SmbSendAndCheck(Request, SMB_CLOSE_TIMEOUT_SECONDS);
    SmbReleaseRequest(Request);
}

static
NTSTATUS
NTAPI
SmbCreate(PRX_CONTEXT RxContext)
{
    PNT_CREATE_PARAMETERS Params = &RxContext->Create.NtCreateParameters;
    PMRX_SRV_OPEN SrvOpen = RxContext->pRelevantSrvOpen;
    PMRX_FCB Fcb = RxContext->pFcb;
    PMRX_V_NET_ROOT VNetRoot = SrvOpen->pVNetRoot;
    PSMB_SRVOPEN OpenExt = SmbSrvOpen(SrvOpen);
    PSMBUP_CREATE_REQUEST Fixed;
    PSMBUP_CREATE_REPLY Reply;
    PSMB_REQUEST Request;
    UNICODE_STRING Path;
    ULONGLONG ConnectionId;
    FCB_INIT_PACKET InitPacket;
    ULONG NumberOfLinks = 1, Cursor = 0;
    BOOLEAN Directory;
    NTSTATUS Status;

    PAGED_CODE();

    if (SmbIsRecursion(RxContext))
        return STATUS_POSSIBLE_DEADLOCK;
    if (Params->CreateOptions & FILE_OPEN_BY_FILE_ID)
        return STATUS_NOT_SUPPORTED;

    Path = *SrvOpen->pAlreadyPrefixedName;
    SmbStripLeadingSeparator(&Path);
    if (Path.Length > SMBUP_MAX_NAME_BYTES)
        return STATUS_OBJECT_NAME_INVALID;

    Status = SmbGetConnection(VNetRoot, &ConnectionId, RxContext->CurrentIrp);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = SmbAllocateRequestForIrp(SmbUpCreate, Path.Length, &VNetRoot->LogonId, RxContext->CurrentIrp, &Request);
    if (!NT_SUCCESS(Status))
        return Status;
    Request->Irp = RxContext->CurrentIrp;

    Fixed = SmbRequestFixed(Request);
    Fixed->ConnectionId = ConnectionId;
    Fixed->DesiredAccess = Params->DesiredAccess;
    Fixed->FileAttributes = Params->FileAttributes & FILE_ATTRIBUTE_VALID_SET_FLAGS;
    Fixed->ShareAccess = Params->ShareAccess & FILE_SHARE_VALID_FLAGS;
    Fixed->CreateDisposition = Params->Disposition;
    Fixed->CreateOptions = Params->CreateOptions & SMB_CREATE_OPTIONS_MASK;
    Status = SmbRequestPutBytes(Request, &Cursor, Path.Buffer, Path.Length, &Fixed->Path);
    if (NT_SUCCESS(Status))
        Status = SmbSendAndCheck(Request, 0);
    if (!NT_SUCCESS(Status))
    {
        SmbReleaseRequest(Request);
        return Status;
    }

    Reply = (PSMBUP_CREATE_REPLY)(Request->Reply + 1);
    Directory = BooleanFlagOn(Reply->Attributes.FileAttributes, FILE_ATTRIBUTE_DIRECTORY);
    if (Reply->FileId == 0 || Reply->CreateAction > FILE_DOES_NOT_EXIST ||
        Reply->Attributes.EndOfFile < 0 || Reply->Attributes.AllocationSize < 0)
    {
        Status = STATUS_INVALID_NETWORK_RESPONSE;
    }
    else if ((Params->CreateOptions & FILE_DIRECTORY_FILE) && !Directory)
    {
        Status = STATUS_NOT_A_DIRECTORY;
    }
    else if ((Params->CreateOptions & FILE_NON_DIRECTORY_FILE) && Directory)
    {
        Status = STATUS_FILE_IS_A_DIRECTORY;
    }
    if (!NT_SUCCESS(Status))
    {
        /* The engine's handle is ours to close */
        if (Reply->FileId != 0)
            SmbCloseRemote(VNetRoot, ConnectionId, Reply->FileId);
        SmbReleaseRequest(Request);
        return Status;
    }

    OpenExt->FileId = Reply->FileId;
    OpenExt->ConnectionId = ConnectionId;
    OpenExt->Generation = Request->Generation;
    OpenExt->Open = TRUE;

    if (!RxIsFcbAcquiredExclusive(Fcb))
    {
        ASSERT(!RxIsFcbAcquiredShared(Fcb));
        RxAcquireExclusiveFcbResourceInMRx(Fcb);
    }

    RxContext->pFobx = RxCreateNetFobx(RxContext, SrvOpen);
    if (RxContext->pFobx == NULL)
    {
        SmbCloseRemote(VNetRoot, ConnectionId, Reply->FileId);
        OpenExt->Open = FALSE;
        SmbReleaseRequest(Request);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (Fcb->OpenCount == 0)
    {
        RxFormInitPacket(InitPacket,
                         &Reply->Attributes.FileAttributes,
                         &NumberOfLinks,
                         (PLARGE_INTEGER)&Reply->Attributes.CreationTime,
                         (PLARGE_INTEGER)&Reply->Attributes.LastAccessTime,
                         (PLARGE_INTEGER)&Reply->Attributes.LastWriteTime,
                         (PLARGE_INTEGER)&Reply->Attributes.ChangeTime,
                         (PLARGE_INTEGER)&Reply->Attributes.AllocationSize,
                         (PLARGE_INTEGER)&Reply->Attributes.EndOfFile,
                         (PLARGE_INTEGER)&Reply->Attributes.EndOfFile);
        RxFinishFcbInitialization(Fcb, RDBSS_STORAGE_NTC(Directory ? FileTypeDirectory : FileTypeFile), &InitPacket);
    }

    /* M1: no local caching; every read and write goes to the server. rdbss turns the
     * buffering state of a file opened without sharing to full caching whatever the
     * mini-redirector asks, so also tell its read and write paths not to use the cache
     * of this open (its cached paths need Cc callbacks rdbss does not implement) */
    SrvOpen->BufferingFlags = FCB_STATE_DISABLE_LOCAL_BUFFERING;
    SrvOpen->Flags |= SRVOPEN_FLAG_DONTUSE_READ_CACHING | SRVOPEN_FLAG_DONTUSE_WRITE_CACHING;

    RxContext->Create.ReturnedCreateInformation = Reply->CreateAction;
    SmbReleaseRequest(Request);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbCollapseOpen(PRX_CONTEXT RxContext)
{
    UNREFERENCED_PARAMETER(RxContext);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static
NTSTATUS
NTAPI
SmbShouldTryToCollapseThisOpen(PRX_CONTEXT RxContext)
{
    UNREFERENCED_PARAMETER(RxContext);
    /* Every open is its own open on the server */
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static
NTSTATUS
NTAPI
SmbCloseSrvOpen(PRX_CONTEXT RxContext)
{
    PMRX_SRV_OPEN SrvOpen = RxContext->pRelevantSrvOpen;
    PSMB_SRVOPEN Ext = SmbSrvOpen(SrvOpen);

    PAGED_CODE();

    if (Ext->Open && Ext->Generation == SmbCurrentGeneration())
        SmbCloseRemote(SrvOpen->pVNetRoot, Ext->ConnectionId, Ext->FileId);
    Ext->Open = FALSE;

    /* A close does not fail */
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbFlush(PRX_CONTEXT RxContext)
{
    PSMBUP_HANDLE_REQUEST Fixed;
    PSMB_SRVOPEN Handle;
    PSMB_REQUEST Request;
    NTSTATUS Status;

    PAGED_CODE();

    Status = SmbAllocateHandleRequest(RxContext, SmbUpFlush, 0, &Handle, &Request);
    if (!NT_SUCCESS(Status))
        return Status;
    Fixed = SmbRequestFixed(Request);
    Fixed->ConnectionId = Handle->ConnectionId;
    Fixed->FileId = Handle->FileId;
    Status = SmbSendAndCheck(Request, 0);
    SmbReleaseRequest(Request);
    return Status;
}

/* I/O **********************************************************************/

static
NTSTATUS
NTAPI
SmbRead(PRX_CONTEXT RxContext)
{
    PLOWIO_CONTEXT LowIo = &RxContext->LowIoContext;
    ULONG Count = LowIo->ParamsFor.ReadWrite.ByteCount, Done = 0, Chunk, DataLength;
    LONGLONG Offset = LowIo->ParamsFor.ReadWrite.ByteOffset;
    PSMBUP_IO_REQUEST Fixed;
    PSMB_SRVOPEN Handle;
    PSMB_REQUEST Request;
    PUCHAR Buffer;
    PVOID Data;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    RxContext->IoStatusBlock.Information = 0;
    if (LowIo->ParamsFor.ReadWrite.Buffer == NULL)
        return STATUS_INVALID_USER_BUFFER;
    Buffer = MmGetSystemAddressForMdlSafe(LowIo->ParamsFor.ReadWrite.Buffer, NormalPagePriority);
    if (Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (Done < Count)
    {
        /* A large read is many requests: stop between them when the caller gave up */
        if (SmbIrpCancelled(RxContext->CurrentIrp))
        {
            Status = STATUS_CANCELLED;
            break;
        }
        Status = SmbAllocateHandleRequest(RxContext, SmbUpRead, 0, &Handle, &Request);
        if (!NT_SUCCESS(Status))
            break;

        Chunk = min(Count - Done, SmbVNetRoot(RxContext->pRelevantSrvOpen->pVNetRoot)->MaxReadSize);
        if (Chunk == 0)
            Chunk = min(Count - Done, SMBUP_MAX_IO);
        Status = SmbReserveReplyBytes(Request, Chunk);
        if (!NT_SUCCESS(Status))
        {
            SmbReleaseRequest(Request);
            break;
        }
        Fixed = SmbRequestFixed(Request);
        Fixed->ConnectionId = Handle->ConnectionId;
        Fixed->FileId = Handle->FileId;
        Fixed->Offset = Offset + Done;
        Fixed->Length = Chunk;
        if (BooleanFlagOn(LowIo->ParamsFor.ReadWrite.Flags, LOWIO_READWRITEFLAG_PAGING_IO))
            Request->Message->Flags |= SMBUP_FLAG_PAGING_IO;

        Status = SmbSendRequest(Request, 0);
        if (NT_SUCCESS(Status))
            Status = SmbReplyStatus(Request, Chunk, &Data, &DataLength);
        if (NT_SUCCESS(Status) && DataLength != 0)
            RtlCopyMemory(Buffer + Done, Data, DataLength);
        SmbReleaseRequest(Request);

        if (!NT_SUCCESS(Status))
            break;
        Done += DataLength;
        if (DataLength < Chunk)
            break;
    }

    /* A short read is a success; a read that starts at the end is STATUS_END_OF_FILE */
    if (Done != 0 && (NT_SUCCESS(Status) || Status == STATUS_END_OF_FILE))
        Status = STATUS_SUCCESS;
    else if (Done == 0 && NT_SUCCESS(Status) && Count != 0)
        Status = STATUS_END_OF_FILE;

    RxContext->IoStatusBlock.Information = Done;
    return Status;
}

static
NTSTATUS
NTAPI
SmbWrite(PRX_CONTEXT RxContext)
{
    PLOWIO_CONTEXT LowIo = &RxContext->LowIoContext;
    ULONG Count = LowIo->ParamsFor.ReadWrite.ByteCount, Done = 0, Chunk, Written, Cursor;
    LONGLONG Offset = LowIo->ParamsFor.ReadWrite.ByteOffset;
    PSMBUP_IO_REQUEST Fixed;
    PSMB_SRVOPEN Handle;
    PSMB_REQUEST Request;
    SMBUP_STRING DataString;
    PUCHAR Buffer;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    RxContext->IoStatusBlock.Information = 0;
    if (LowIo->ParamsFor.ReadWrite.Buffer == NULL)
        return STATUS_INVALID_USER_BUFFER;
    Buffer = MmGetSystemAddressForMdlSafe(LowIo->ParamsFor.ReadWrite.Buffer, NormalPagePriority);
    if (Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (Done < Count)
    {
        if (SmbIrpCancelled(RxContext->CurrentIrp))
        {
            Status = STATUS_CANCELLED;
            break;
        }
        Chunk = min(Count - Done, SmbVNetRoot(RxContext->pRelevantSrvOpen->pVNetRoot)->MaxWriteSize);
        if (Chunk == 0)
            Chunk = min(Count - Done, SMBUP_MAX_IO);

        Status = SmbAllocateHandleRequest(RxContext, SmbUpWrite, Chunk, &Handle, &Request);
        if (!NT_SUCCESS(Status))
            break;

        Fixed = SmbRequestFixed(Request);
        Fixed->ConnectionId = Handle->ConnectionId;
        Fixed->FileId = Handle->FileId;
        Fixed->Offset = Offset + Done;
        Fixed->Length = Chunk;
        if (BooleanFlagOn(LowIo->ParamsFor.ReadWrite.Flags, LOWIO_READWRITEFLAG_PAGING_IO))
            Request->Message->Flags |= SMBUP_FLAG_PAGING_IO;
        Cursor = 0;
        Status = SmbRequestPutBytes(Request, &Cursor, Buffer + Done, Chunk, &DataString);
        Fixed->DataOffset = DataString.Offset;

        if (NT_SUCCESS(Status))
            Status = SmbSendRequest(Request, 0);
        if (NT_SUCCESS(Status))
            Status = SmbReplyStatus(Request, Chunk, NULL, NULL);
        if (NT_SUCCESS(Status))
        {
            /* The count the engine reports, at most what we sent */
            PSMBUP_DATA_REPLY Reply = (PSMBUP_DATA_REPLY)(Request->Reply + 1);

            Written = Reply->Length;
            if (Written > Chunk)
                Status = STATUS_INVALID_NETWORK_RESPONSE;
        }
        SmbReleaseRequest(Request);

        if (!NT_SUCCESS(Status))
            break;
        Done += Written;
        if (Written < Chunk)
            break;
    }

    if (Done != 0 && !NT_SUCCESS(Status) && Status != STATUS_CONNECTION_DISCONNECTED && Status != STATUS_IO_TIMEOUT &&
        Status != STATUS_CANCELLED)
        Status = STATUS_SUCCESS;

    RxContext->IoStatusBlock.Information = Done;
    return Status;
}

static
ULONG
NTAPI
SmbExtendFile(PRX_CONTEXT RxContext, PLARGE_INTEGER NewFileSize, PLARGE_INTEGER NewAllocationSize)
{
    UNREFERENCED_PARAMETER(RxContext);

    /* The server extends the file with the write; allocation follows the size */
    NewAllocationSize->QuadPart = NewFileSize->QuadPart;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbLowIoUnsupported(PRX_CONTEXT RxContext)
{
    UNREFERENCED_PARAMETER(RxContext);
    return STATUS_NOT_SUPPORTED;
}

/* Information **************************************************************/

static
NTSTATUS
NTAPI
SmbQueryDirectory(PRX_CONTEXT RxContext)
{
    FILE_INFORMATION_CLASS Class = RxContext->Info.FileInformationClass;
    PUNICODE_STRING Pattern = &RxContext->pFobx->UnicodeQueryTemplate;
    LONG Remaining = RxContext->Info.LengthRemaining;
    PSMBUP_DIRECTORY_REQUEST Fixed;
    PSMB_SRVOPEN Handle;
    PSMB_REQUEST Request;
    ULONG Cursor = 0, DataLength, OutputLength;
    PVOID Data;
    NTSTATUS Status;

    PAGED_CODE();

    if (RxContext->Info.Buffer == NULL || Remaining <= 0)
        return STATUS_INVALID_USER_BUFFER;
    if (!SmbCheckDirectoryData(Class, NULL, 0))
        return STATUS_INVALID_INFO_CLASS;
    if (Pattern->Length > SMBUP_MAX_NAME_BYTES)
        return STATUS_OBJECT_NAME_INVALID;

    OutputLength = min((ULONG)Remaining, SMBUP_MAX_INFO);
    Status = SmbAllocateHandleRequest(RxContext, SmbUpQueryDirectory, Pattern->Length, &Handle, &Request);
    if (!NT_SUCCESS(Status))
        return Status;

    Fixed = SmbRequestFixed(Request);
    Fixed->ConnectionId = Handle->ConnectionId;
    Fixed->FileId = Handle->FileId;
    Fixed->InformationClass = Class;
    Fixed->OutputLength = OutputLength;
    Fixed->FileIndex = RxContext->QueryDirectory.FileIndex;
    if (RxContext->QueryDirectory.RestartScan || RxContext->QueryDirectory.InitialQuery)
        Fixed->Flags |= SMBUP_DIR_RESTART_SCANS;
    if (RxContext->QueryDirectory.ReturnSingleEntry)
        Fixed->Flags |= SMBUP_DIR_RETURN_SINGLE_ENTRY;
    if (RxContext->QueryDirectory.IndexSpecified)
        Fixed->Flags |= SMBUP_DIR_INDEX_SPECIFIED;
    Status = SmbRequestPutBytes(Request, &Cursor, Pattern->Buffer, Pattern->Length, &Fixed->Pattern);

    if (NT_SUCCESS(Status))
        Status = SmbReserveReplyBytes(Request, OutputLength);
    if (NT_SUCCESS(Status))
        Status = SmbSendRequest(Request, 0);
    if (NT_SUCCESS(Status))
        Status = SmbReplyStatus(Request, OutputLength, &Data, &DataLength);
    if (NT_SUCCESS(Status) && Status != STATUS_NO_MORE_FILES)
    {
        if (Status == STATUS_BUFFER_OVERFLOW || DataLength == 0 ||
            !SmbCheckDirectoryData(Class, Data, DataLength))
        {
            DPRINT1("mrxsmb: directory data refused: class %lu, status %lx, %lu bytes (%08lx %08lx .. %08lx %08lx)\n",
                    (ULONG)Class, Status, DataLength,
                    DataLength >= 8 ? ((PULONG)Data)[0] : 0, DataLength >= 8 ? ((PULONG)Data)[1] : 0,
                    DataLength >= 72 ? ((PULONG)Data)[15] : 0, DataLength >= 72 ? ((PULONG)Data)[17] : 0);
            Status = STATUS_INVALID_NETWORK_RESPONSE;
        }
        else
        {
            /* One entry when one was asked for, whatever the engine sent: callers rely on it
             * (kernel32's FindFirstFile asserts that the entry it gets is the last one) */
            if (RxContext->QueryDirectory.ReturnSingleEntry && *(ULONG UNALIGNED *)Data != 0)
            {
                DataLength = *(ULONG UNALIGNED *)Data;
                *(ULONG UNALIGNED *)Data = 0;
            }
            RtlCopyMemory(RxContext->Info.Buffer, Data, DataLength);
            RxContext->Info.LengthRemaining -= DataLength;
        }
    }
    SmbReleaseRequest(Request);
    return Status;
}

static
NTSTATUS
NTAPI
SmbQueryVolumeInfo(PRX_CONTEXT RxContext)
{
    FS_INFORMATION_CLASS Class = RxContext->Info.FsInformationClass;
    LONG Remaining = RxContext->Info.LengthRemaining;
    PSMBUP_QUERY_REQUEST Fixed;
    PSMB_SRVOPEN Handle;
    PSMB_REQUEST Request;
    ULONG DataLength, Copy, OutputLength;
    PVOID Data;
    NTSTATUS Status;

    PAGED_CODE();

    if (RxContext->Info.Buffer == NULL || Remaining < 0)
        return STATUS_INVALID_USER_BUFFER;

    if (Class == FileFsDeviceInformation)
    {
        PFILE_FS_DEVICE_INFORMATION Info = RxContext->Info.Buffer;

        /* Measured on Windows: a share is a remote disk */
        if (Remaining < (LONG)sizeof(*Info))
            return STATUS_BUFFER_TOO_SMALL;
        Info->DeviceType = FILE_DEVICE_DISK;
        Info->Characteristics = FILE_REMOTE_DEVICE;
        RxContext->Info.LengthRemaining -= sizeof(*Info);
        return STATUS_SUCCESS;
    }

    if (Class != FileFsVolumeInformation && Class != FileFsSizeInformation &&
        Class != FileFsFullSizeInformation && Class != FileFsAttributeInformation)
    {
        return STATUS_NOT_SUPPORTED;
    }

    /* Ask for at least the fixed part, so the server's answer can be checked */
    OutputLength = min(max((ULONG)Remaining, 64), SMBUP_MAX_INFO);
    Status = SmbAllocateHandleRequest(RxContext, SmbUpQueryVolume, 0, &Handle, &Request);
    if (!NT_SUCCESS(Status))
        return Status;

    Fixed = SmbRequestFixed(Request);
    Fixed->ConnectionId = Handle->ConnectionId;
    Fixed->FileId = Handle->FileId;
    Fixed->InformationClass = Class;
    Fixed->OutputLength = OutputLength;

    Status = SmbSendRequest(Request, 0);
    if (NT_SUCCESS(Status))
        Status = SmbReplyStatus(Request, OutputLength, &Data, &DataLength);
    if (NT_SUCCESS(Status))
    {
        if (Status == STATUS_BUFFER_OVERFLOW ? DataLength == 0 : !SmbCheckVolumeData(Class, Data, DataLength))
        {
            Status = STATUS_INVALID_NETWORK_RESPONSE;
        }
        else
        {
            Copy = min(DataLength, (ULONG)Remaining);
            RtlCopyMemory(RxContext->Info.Buffer, Data, Copy);
            RxContext->Info.LengthRemaining -= Copy;
            if (Copy < DataLength)
                Status = STATUS_BUFFER_OVERFLOW;
        }
    }
    SmbReleaseRequest(Request);
    return Status;
}

static
NTSTATUS
NTAPI
SmbQueryFileInfo(PRX_CONTEXT RxContext)
{
    FILE_INFORMATION_CLASS Class = RxContext->Info.FileInformationClass;
    LONG Remaining = RxContext->Info.LengthRemaining;
    ULONG Size = SmbFileInfoSize(Class), DataLength, Copy, OutputLength;
    PSMBUP_QUERY_REQUEST Fixed;
    PSMB_SRVOPEN Handle;
    PSMB_REQUEST Request;
    PVOID Data;
    NTSTATUS Status;

    PAGED_CODE();

    if (RxContext->Info.Buffer == NULL || Remaining < 0)
        return STATUS_INVALID_USER_BUFFER;
    if (Size == MAXULONG)
        return STATUS_NOT_SUPPORTED;

    OutputLength = Size ? Size : min((ULONG)Remaining, SMBUP_MAX_INFO);
    if (OutputLength == 0)
        return STATUS_BUFFER_OVERFLOW;

    Status = SmbAllocateHandleRequest(RxContext, SmbUpQueryInfo, 0, &Handle, &Request);
    if (!NT_SUCCESS(Status))
        return Status;

    Fixed = SmbRequestFixed(Request);
    Fixed->ConnectionId = Handle->ConnectionId;
    Fixed->FileId = Handle->FileId;
    Fixed->InformationClass = Class;
    Fixed->OutputLength = OutputLength;

    Status = SmbSendRequest(Request, 0);
    if (NT_SUCCESS(Status))
        Status = SmbReplyStatus(Request, OutputLength, &Data, &DataLength);
    if (NT_SUCCESS(Status))
    {
        BOOLEAN Valid;

        if (Size != 0)
            Valid = (Status == STATUS_SUCCESS && DataLength == Size);
        else
            Valid = DataLength != 0 &&
                    (Status == STATUS_BUFFER_OVERFLOW ||
                     SmbCheckEntryChain(Data, DataLength, FIELD_OFFSET(FILE_STREAM_INFORMATION, StreamName),
                                        FIELD_OFFSET(FILE_STREAM_INFORMATION, StreamNameLength), 0));
        if (!Valid)
        {
            Status = STATUS_INVALID_NETWORK_RESPONSE;
        }
        else
        {
            Copy = min(DataLength, (ULONG)Remaining);
            RtlCopyMemory(RxContext->Info.Buffer, Data, Copy);
            RxContext->Info.LengthRemaining -= Copy;
            if (Copy < DataLength)
                Status = STATUS_BUFFER_OVERFLOW;
        }
    }
    SmbReleaseRequest(Request);
    return Status;
}

/* Target of a rename, relative to the share root, from what rdbss hands us */
static
NTSTATUS
SmbRenameTarget(PRX_CONTEXT RxContext, PFILE_RENAME_INFORMATION Info, ULONG InfoLength, PUNICODE_STRING Target, PWCHAR *Allocated)
{
    PMRX_NET_ROOT NetRoot = RxContext->pFcb->pNetRoot;
    UNICODE_STRING Name, Parent;
    USHORT i;

    *Allocated = NULL;
    if (InfoLength < FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) ||
        Info->FileNameLength > InfoLength - FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) ||
        Info->FileNameLength == 0 || (Info->FileNameLength & 1) || Info->FileNameLength > SMBUP_MAX_NAME_BYTES)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Name.Buffer = Info->FileName;
    Name.Length = Name.MaximumLength = (USHORT)Info->FileNameLength;

    if (Name.Buffer[0] != OBJ_NAME_PATH_SEPARATOR)
    {
        /* A name in the same directory */
        for (i = 0; i < Name.Length / sizeof(WCHAR); i++)
        {
            if (Name.Buffer[i] == OBJ_NAME_PATH_SEPARATOR)
                return STATUS_OBJECT_NAME_INVALID;
        }
        Parent = *RxContext->pRelevantSrvOpen->pAlreadyPrefixedName;
        SmbStripLeadingSeparator(&Parent);
        while (Parent.Length != 0 && Parent.Buffer[Parent.Length / sizeof(WCHAR) - 1] != OBJ_NAME_PATH_SEPARATOR)
            Parent.Length -= sizeof(WCHAR);

        /* Both are up to 64 KiB: their sum must still be a name (Target->Length is a USHORT) */
        if ((ULONG)Parent.Length + Name.Length > SMBUP_MAX_NAME_BYTES)
            return STATUS_OBJECT_NAME_INVALID;

        *Allocated = ExAllocatePoolWithTag(PagedPool, Parent.Length + Name.Length, TAG_SMB_MISC);
        if (*Allocated == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;
        RtlCopyMemory(*Allocated, Parent.Buffer, Parent.Length);
        RtlCopyMemory((PUCHAR)*Allocated + Parent.Length, Name.Buffer, Name.Length);
        Target->Buffer = *Allocated;
        Target->Length = Target->MaximumLength = Parent.Length + Name.Length;
        return STATUS_SUCCESS;
    }

    /* A path: skip a \;X:<id> component, then the net root (\server\share) */
    if (Name.Length >= 2 * sizeof(WCHAR) && Name.Buffer[1] == L';')
    {
        for (i = 1; i < Name.Length / sizeof(WCHAR) && Name.Buffer[i] != OBJ_NAME_PATH_SEPARATOR; i++);
        Name.Buffer += i;
        Name.Length -= i * sizeof(WCHAR);
    }
    if (Name.Length > NetRoot->pNetRootName->Length &&
        RtlPrefixUnicodeString(NetRoot->pNetRootName, &Name, TRUE) &&
        Name.Buffer[NetRoot->pNetRootName->Length / sizeof(WCHAR)] == OBJ_NAME_PATH_SEPARATOR)
    {
        Name.Buffer += NetRoot->pNetRootName->Length / sizeof(WCHAR);
        Name.Length -= NetRoot->pNetRootName->Length;
    }
    SmbStripLeadingSeparator(&Name);
    if (Name.Length == 0)
        return STATUS_OBJECT_NAME_INVALID;

    *Target = Name;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbSetFileInfo(PRX_CONTEXT RxContext)
{
    FILE_INFORMATION_CLASS Class = RxContext->Info.FileInformationClass;
    ULONG Length = (ULONG)max(RxContext->Info.Length, 0), Size, Cursor = 0;
    PSMB_SRVOPEN Handle;
    PSMB_REQUEST Request;
    NTSTATUS Status;

    PAGED_CODE();

    if (RxContext->Info.Buffer == NULL)
        return STATUS_INVALID_USER_BUFFER;

    if (Class == FileRenameInformation)
    {
        PSMBUP_RENAME_REQUEST Fixed;
        UNICODE_STRING Target;
        PWCHAR Allocated;

        Status = SmbRenameTarget(RxContext, RxContext->Info.Buffer, Length, &Target, &Allocated);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = SmbAllocateHandleRequest(RxContext, SmbUpRename, Target.Length, &Handle, &Request);
        if (NT_SUCCESS(Status))
        {
            Fixed = SmbRequestFixed(Request);
            Fixed->ConnectionId = Handle->ConnectionId;
            Fixed->FileId = Handle->FileId;
            Fixed->ReplaceIfExists = ((PFILE_RENAME_INFORMATION)RxContext->Info.Buffer)->ReplaceIfExists ||
                                     RxContext->Info.ReplaceIfExists;
            Status = SmbRequestPutBytes(Request, &Cursor, Target.Buffer, Target.Length, &Fixed->NewName);
            if (NT_SUCCESS(Status))
                Status = SmbSendAndCheck(Request, 0);
            SmbReleaseRequest(Request);
        }
        if (Allocated != NULL)
            ExFreePoolWithTag(Allocated, TAG_SMB_MISC);
        return Status;
    }

    switch (Class)
    {
        case FileBasicInformation: Size = sizeof(FILE_BASIC_INFORMATION); break;
        case FileEndOfFileInformation: Size = sizeof(FILE_END_OF_FILE_INFORMATION); break;
        case FileAllocationInformation: Size = sizeof(FILE_ALLOCATION_INFORMATION); break;
        case FileDispositionInformation: Size = sizeof(FILE_DISPOSITION_INFORMATION); break;
        default: return STATUS_NOT_SUPPORTED;
    }
    if (Length < Size)
        return STATUS_INFO_LENGTH_MISMATCH;

    Status = SmbAllocateHandleRequest(RxContext, SmbUpSetInfo, Size, &Handle, &Request);
    if (NT_SUCCESS(Status))
    {
        PSMBUP_SET_REQUEST Fixed = SmbRequestFixed(Request);
        SMBUP_STRING DataString;

        Fixed->ConnectionId = Handle->ConnectionId;
        Fixed->FileId = Handle->FileId;
        Fixed->InformationClass = Class;
        Fixed->Length = Size;
        Status = SmbRequestPutBytes(Request, &Cursor, RxContext->Info.Buffer, Size, &DataString);
        Fixed->DataOffset = DataString.Offset;
        if (NT_SUCCESS(Status))
            Status = SmbSendAndCheck(Request, 0);
        SmbReleaseRequest(Request);
    }
    return Status;
}

static
NTSTATUS
NTAPI
SmbSetFileInfoAtCleanup(PRX_CONTEXT RxContext)
{
    UNREFERENCED_PARAMETER(RxContext);
    /* Times and sizes are the server's */
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbIsValidDirectory(PRX_CONTEXT RxContext, PUNICODE_STRING DirectoryName)
{
    UNREFERENCED_PARAMETER(RxContext);
    UNREFERENCED_PARAMETER(DirectoryName);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbComputeNewBufferingState(PMRX_SRV_OPEN SrvOpen, PVOID MRxContext, PULONG NewBufferingState)
{
    UNREFERENCED_PARAMETER(SrvOpen);
    UNREFERENCED_PARAMETER(MRxContext);
    *NewBufferingState = 0;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbCompleteBufferingStateChangeRequest(PRX_CONTEXT RxContext, PMRX_SRV_OPEN SrvOpen, PVOID MRxContext)
{
    UNREFERENCED_PARAMETER(RxContext);
    UNREFERENCED_PARAMETER(SrvOpen);
    UNREFERENCED_PARAMETER(MRxContext);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbAreFilesAliased(PFCB Fcb1, PFCB Fcb2)
{
    UNREFERENCED_PARAMETER(Fcb1);
    UNREFERENCED_PARAMETER(Fcb2);
    return STATUS_NOT_IMPLEMENTED;
}

static
NTSTATUS
NTAPI
SmbSuccess(PRX_CONTEXT RxContext)
{
    UNREFERENCED_PARAMETER(RxContext);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbNotSupported(PRX_CONTEXT RxContext)
{
    UNREFERENCED_PARAMETER(RxContext);
    return STATUS_NOT_SUPPORTED;
}

static
NTSTATUS
NTAPI
SmbDeallocateForFcb(PMRX_FCB Fcb)
{
    UNREFERENCED_PARAMETER(Fcb);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbDeallocateForFobx(PMRX_FOBX Fobx)
{
    UNREFERENCED_PARAMETER(Fobx);
    return STATUS_SUCCESS;
}

/*
 * Byte-range locks go to the server (SMB2 LOCK, one range per request); rdbss keeps the granted ones
 * in the FCB's FILE_LOCK too, so that reads and writes of other handles of this computer are checked
 * against them locally, and the server checks those of other computers. A range the local FILE_LOCK
 * cannot hold (its end beyond 2^64) is refused before the server is asked (a lock the server granted
 * that rdbss then could not record would stay held at the server), with STATUS_INVALID_LOCK_RANGE:
 * Windows Server 2022 as a client refuses it so (error 307) against Samba and Windows alike.
 */
static
NTSTATUS
NTAPI
SmbIsLockRealizable(PMRX_FCB Fcb, PLARGE_INTEGER ByteOffset, PLARGE_INTEGER Length, ULONG LowIoLockFlags)
{
    UNREFERENCED_PARAMETER(Fcb);
    UNREFERENCED_PARAMETER(LowIoLockFlags);

    if ((ULONGLONG)ByteOffset->QuadPart + (ULONGLONG)Length->QuadPart < (ULONGLONG)ByteOffset->QuadPart)
        return STATUS_INVALID_LOCK_RANGE;
    return STATUS_SUCCESS;
}

/* RxContext->MRxContext of a lock request the server has: its request id, for the cancel routine */
#define SmbLockRequestId(RxContext) (*(ULONGLONG UNALIGNED *)&(RxContext)->MRxContext[0])

/* A lock request's answer as the caller gets it: the server's (STATUS_LOCK_NOT_GRANTED and
 * STATUS_FILE_LOCK_CONFLICT are both ERROR_LOCK_VIOLATION for LockFileEx), or the exchange's */
static
NTSTATUS
SmbLockStatus(PSMB_REQUEST Request)
{
    return SmbReplyStatus(Request, 0, NULL, NULL);
}

/* An asynchronous lock request ended (answered, cancelled, or the engine went) */
static
VOID
SmbLockCompletion(PSMB_REQUEST Request)
{
    PRX_CONTEXT RxContext = Request->CompletionContext;
    NTSTATUS Status;

    PAGED_CODE();

    /* No cancel any more: the request is gone (a cancel routine running now finds no request by the id) */
    RxSetMinirdrCancelRoutine(RxContext, NULL);
    Status = SmbLockStatus(Request);
    SmbReleaseRequest(Request);

    RxContext->IoStatusBlock.Status = Status;
    RxContext->IoStatusBlock.Information = 0;
    RxLowIoCompletion(RxContext);
}

/* How long a cancelled lock waits for the server's answer to the cancel before it ends anyway */
#define SMB_LOCK_CANCEL_GRACE_SECONDS 10

/* rdbss's cancel of a pended lock request (CancelIo, CancelSynchronousIo, the cleanup of its handle, the
 * end of its thread): the server answers it (SmbCancelRequestGracefully), so that the caller never sees a
 * cancelled lock that the server still holds */
static
NTSTATUS
NTAPI
SmbLockCancel(PRX_CONTEXT RxContext)
{
    PAGED_CODE();

    SmbCancelRequestGracefully(SmbLockRequestId(RxContext), SMB_LOCK_CANCEL_GRACE_SECONDS);
    return STATUS_SUCCESS;
}

/*
 * One range to the server. Flags: SMBUP_LOCK_*. A request rdbss sends asynchronously (an overlapped
 * handle's, and every lock that may wait at the server: rdbss posts those of synchronous callers too)
 * is pended: rdbss gets STATUS_PENDING, a cancel routine is set, and the reply completes it
 * (SmbLockCompletion); it has no time limit (the engine gives a waiting lock none either). The others
 * wait here with the request time limit. Irp: the caller's IRP (NULL for the unlocks of a cleanup,
 * which must not be given up).
 */
static
NTSTATUS
SmbSendLock(PRX_CONTEXT RxContext, ULONG Flags, LONGLONG Offset, LONGLONG Length, PIRP Irp, BOOLEAN Async)
{
    PSMBUP_LOCK_REQUEST Fixed;
    PSMB_SRVOPEN Handle;
    PSMB_REQUEST Request;
    PMRX_V_NET_ROOT VNetRoot;
    NTSTATUS Status;

    PAGED_CODE();

    Status = SmbGetHandle(RxContext->pRelevantSrvOpen, &Handle);
    if (!NT_SUCCESS(Status))
        return Status;
    VNetRoot = RxContext->pRelevantSrvOpen->pVNetRoot;
    Status = SmbAllocateRequestForIrp(SmbUpLock, 0, &VNetRoot->LogonId, Irp, &Request);
    if (!NT_SUCCESS(Status))
        return Status;
    Request->Irp = Irp;
    Fixed = SmbRequestFixed(Request);
    Fixed->ConnectionId = Handle->ConnectionId;
    Fixed->FileId = Handle->FileId;
    Fixed->Offset = (ULONGLONG)Offset;
    Fixed->Length = (ULONGLONG)Length;
    Fixed->Flags = Flags;

    if (Async)
    {
        /* The id first: the cancel routine finds the request by it, from the moment it is set */
        SmbLockRequestId(RxContext) = SmbAssignRequestId(Request);
        if (!NT_SUCCESS(RxSetMinirdrCancelRoutine(RxContext, SmbLockCancel)))
        {
            /* Cancelled already */
            SmbReleaseRequest(Request);
            return STATUS_CANCELLED;
        }

        /* The request may end (and rdbss free the context) as soon as it is sent: keep the context
         * until the check below, which catches a cancel that came after the routine was set but
         * before the request could be found by its id */
        InterlockedIncrement((volatile long *)&RxContext->ReferenceCount);
        Status = SmbSendRequestAsync(Request, SmbLockCompletion, RxContext);
        if (Status != STATUS_PENDING)
        {
            RxSetMinirdrCancelRoutine(RxContext, NULL);
            SmbReleaseRequest(Request);
        }
        else if (BooleanFlagOn(RxContext->Flags, RX_CONTEXT_FLAG_CANCELLED))
        {
            /* Cancelled after the routine was set, before the request could be found by its id: as the
             * cancel routine would have, so that the server answers the cancel (a lock it grants
             * meanwhile is not left behind) */
            SmbLockCancel(RxContext);
        }
        RxDereferenceAndDeleteRxContext(RxContext);
        return Status;
    }

    /* A lock that may wait at the server comes here asynchronously (rdbss posts it for a synchronous
     * caller too, RxCommonLockControl); what comes here has the request time limit */
    Status = SmbSendRequest(Request, Irp != NULL ? 0 : SMB_CLOSE_TIMEOUT_SECONDS);
    if (NT_SUCCESS(Status))
        Status = SmbLockStatus(Request);
    SmbReleaseRequest(Request);
    return Status;
}

/* LOWIO_OP_SHAREDLOCK, LOWIO_OP_EXCLUSIVELOCK, LOWIO_OP_UNLOCK */
static
NTSTATUS
NTAPI
SmbLock(PRX_CONTEXT RxContext)
{
    PLOWIO_CONTEXT LowIo = &RxContext->LowIoContext;
    BOOLEAN Async = BooleanFlagOn(RxContext->Flags, RX_CONTEXT_FLAG_ASYNC_OPERATION);
    ULONG Flags;

    PAGED_CODE();

    switch (LowIo->Operation)
    {
        case LOWIO_OP_SHAREDLOCK:
            Flags = SMBUP_LOCK_SHARED;
            break;
        case LOWIO_OP_EXCLUSIVELOCK:
            Flags = SMBUP_LOCK_EXCLUSIVE;
            break;
        default:
            Flags = SMBUP_LOCK_UNLOCK;
            break;
    }
    if (Flags != SMBUP_LOCK_UNLOCK && BooleanFlagOn(LowIo->ParamsFor.Locks.Flags, SL_FAIL_IMMEDIATELY))
        Flags |= SMBUP_LOCK_FAIL_IMMEDIATELY;

    return SmbSendLock(RxContext, Flags, LowIo->ParamsFor.Locks.ByteOffset, LowIo->ParamsFor.Locks.Length,
                       RxContext->CurrentIrp, Async);
}

/* Change notifications *****************************************************/

/*
 * Whether the name of a change stays below the watched directory: a relative path without a zero
 * character, a slash or a ".." component.
 */
static
BOOLEAN
SmbCheckNotifyName(const UCHAR *Name, ULONG Length)
{
    ULONG i, Start = 0;

    for (i = 0; i <= Length; i += sizeof(WCHAR))
    {
        WCHAR Char = (i < Length) ? *(const WCHAR UNALIGNED *)(Name + i) : L'\\';

        if (Char == UNICODE_NULL || Char == L'/')
            return FALSE;
        if (Char != L'\\')
            continue;
        if (i == 0 && Length != 0)
            return FALSE;
        if (i - Start == 2 * sizeof(WCHAR) &&
            *(const WCHAR UNALIGNED *)(Name + Start) == L'.' &&
            *(const WCHAR UNALIGNED *)(Name + Start + sizeof(WCHAR)) == L'.')
        {
            return FALSE;
        }
        Start = i + sizeof(WCHAR);
    }
    return TRUE;
}

/*
 * The FILE_NOTIFY_INFORMATION chain of a NOTIFY reply, as the server sent it ([MS-FSCC] 2.7.1): every
 * entry and its name inside the data, NextEntryOffset a multiple of 4 past the entry's name. A last
 * entry whose NextEntryOffset points exactly at the end of the data gets 0 (as SmbCheckEntryChain).
 */
static
BOOLEAN
SmbCheckNotifyChain(PUCHAR Data, ULONG Length)
{
    const ULONG Fixed = FIELD_OFFSET(FILE_NOTIFY_INFORMATION, FileName);
    ULONG Offset = 0, Next, NameLength;

    if (Length == 0)
        return TRUE;
    if (Data == NULL)
        return FALSE;
    for (;;)
    {
        if (Length - Offset < Fixed)
            return FALSE;
        Next = *(ULONG UNALIGNED *)(Data + Offset);
        NameLength = *(ULONG UNALIGNED *)(Data + Offset + FIELD_OFFSET(FILE_NOTIFY_INFORMATION, FileNameLength));
        if (NameLength > Length - Offset - Fixed || (NameLength & 1))
            return FALSE;
        if (!SmbCheckNotifyName(Data + Offset + Fixed, NameLength))
            return FALSE;
        if (Next == 0)
            return TRUE;
        if (Next < Fixed + NameLength || (Next & 3) != 0 || Next > Length - Offset)
            return FALSE;
        if (Next == Length - Offset)
        {
            *(ULONG UNALIGNED *)(Data + Offset) = 0;
            return TRUE;
        }
        Offset += Next;
    }
}

/* RxContext->MRxContext of a NOTIFY the server has: its request id (as a lock's), and whether the
 * cleanup of its handle ended it (rather than a cancel of the IRP) */
#define SmbNotifyRequestId(RxContext) SmbLockRequestId(RxContext)
#define SmbNotifyClosed(RxContext) ((RxContext)->MRxContext[2])

static
ULONG
SmbNotifyOutputLength(PRX_CONTEXT RxContext)
{
    return min(RxContext->LowIoContext.ParamsFor.NotifyChangeDirectory.NotificationBufferLength, SMBUP_MAX_INFO);
}

/* A NOTIFY ended (answered, given up, or the engine went) */
static
VOID
SmbNotifyCompletion(PSMB_REQUEST Request)
{
    PRX_CONTEXT RxContext = Request->CompletionContext;
    PVOID Data;
    ULONG DataLength;
    NTSTATUS Status;

    PAGED_CODE();

    RxSetMinirdrCancelRoutine(RxContext, NULL);
    Status = SmbReplyStatus(Request, SmbNotifyOutputLength(RxContext), &Data, &DataLength);
    if (Status == STATUS_SUCCESS)
    {
        /* The server's entries reach the caller's buffer only as a well-formed chain */
        if (!SmbCheckNotifyChain(Data, DataLength))
        {
            Status = STATUS_INVALID_NETWORK_RESPONSE;
            DataLength = 0;
        }
        else if (DataLength != 0)
        {
            RtlCopyMemory(RxContext->LowIoContext.ParamsFor.NotifyChangeDirectory.pNotificationBuffer, Data, DataLength);
        }
    }
    else
    {
        DataLength = 0;
        /* Ended by the cleanup of its handle, not by a cancel of its IRP: as a local directory's
         * notification at cleanup (FsRtlNotifyCleanup) */
        if (Status == STATUS_CANCELLED && SmbNotifyClosed(RxContext) != NULL)
            Status = STATUS_NOTIFY_CLEANUP;
    }
    SmbReleaseRequest(Request);

    RxContext->IoStatusBlock.Status = Status;
    RxContext->IoStatusBlock.Information = DataLength;
    RxLowIoCompletion(RxContext);
}

/* rdbss's cancel of a pended NOTIFY: CancelIo of its IRP, or the cleanup of its handle */
static
NTSTATUS
NTAPI
SmbNotifyCancel(PRX_CONTEXT RxContext)
{
    PAGED_CODE();

    if (RxContext->CurrentIrp == NULL || !RxContext->CurrentIrp->Cancel)
        SmbNotifyClosed(RxContext) = (PVOID)1;
    SmbCancelRequestById(SmbNotifyRequestId(RxContext));
    return STATUS_SUCCESS;
}

/*
 * LOWIO_OP_NOTIFY_CHANGE_DIRECTORY (always asynchronous in rdbss): the request waits at the server
 * without a time limit; rdbss's cancel (CancelIo, the cleanup of the handle) ends it. The output is
 * at most SMBUP_MAX_INFO bytes (a larger buffer is asked for with that much).
 */
static
NTSTATUS
NTAPI
SmbNotify(PRX_CONTEXT RxContext)
{
    PLOWIO_CONTEXT LowIo = &RxContext->LowIoContext;
    PSMBUP_NOTIFY_REQUEST Fixed;
    PSMB_SRVOPEN Handle;
    PSMB_REQUEST Request;
    PMRX_V_NET_ROOT VNetRoot;
    NTSTATUS Status;

    PAGED_CODE();

    RxContext->IoStatusBlock.Information = 0;
    if (!BooleanFlagOn(RxContext->Flags, RX_CONTEXT_FLAG_ASYNC_OPERATION))
        return STATUS_INVALID_DEVICE_REQUEST;
    if (LowIo->ParamsFor.NotifyChangeDirectory.pNotificationBuffer == NULL &&
        LowIo->ParamsFor.NotifyChangeDirectory.NotificationBufferLength != 0)
        return STATUS_INVALID_USER_BUFFER;

    Status = SmbGetHandle(RxContext->pRelevantSrvOpen, &Handle);
    if (!NT_SUCCESS(Status))
        return Status;
    VNetRoot = RxContext->pRelevantSrvOpen->pVNetRoot;
    Status = SmbAllocateRequestForIrp(SmbUpNotify, 0, &VNetRoot->LogonId, RxContext->CurrentIrp, &Request);
    if (!NT_SUCCESS(Status))
        return Status;
    Request->Irp = RxContext->CurrentIrp;
    Fixed = SmbRequestFixed(Request);
    Fixed->ConnectionId = Handle->ConnectionId;
    Fixed->FileId = Handle->FileId;
    Fixed->CompletionFilter = LowIo->ParamsFor.NotifyChangeDirectory.CompletionFilter;
    Fixed->OutputLength = SmbNotifyOutputLength(RxContext);
    Fixed->Flags = LowIo->ParamsFor.NotifyChangeDirectory.WatchTree ? SMBUP_NOTIFY_WATCH_TREE : 0;

    /* As a lock of an asynchronous request (SmbSendLock) */
    SmbNotifyClosed(RxContext) = NULL;
    SmbNotifyRequestId(RxContext) = SmbAssignRequestId(Request);
    if (!NT_SUCCESS(RxSetMinirdrCancelRoutine(RxContext, SmbNotifyCancel)))
    {
        SmbReleaseRequest(Request);
        return STATUS_CANCELLED;
    }
    InterlockedIncrement((volatile long *)&RxContext->ReferenceCount);
    Status = SmbSendRequestAsync(Request, SmbNotifyCompletion, RxContext);
    if (Status != STATUS_PENDING)
    {
        RxSetMinirdrCancelRoutine(RxContext, NULL);
        SmbReleaseRequest(Request);
    }
    else if (BooleanFlagOn(RxContext->Flags, RX_CONTEXT_FLAG_CANCELLED))
    {
        if (RxContext->CurrentIrp == NULL || !RxContext->CurrentIrp->Cancel)
            SmbNotifyClosed(RxContext) = (PVOID)1;
        SmbCancelRequestById(SmbNotifyRequestId(RxContext));
    }
    RxDereferenceAndDeleteRxContext(RxContext);
    return Status;
}

/* LOWIO_OP_UNLOCK_MULTIPLE: unlock-all (by key) and the cleanup of a handle; synchronous (rdbss) */
static
NTSTATUS
NTAPI
SmbUnlockMultiple(PRX_CONTEXT RxContext)
{
    PLOWIO_LOCK_LIST Entry;
    NTSTATUS Status, First = STATUS_SUCCESS;
    PIRP Irp = (RxContext->MajorFunction == IRP_MJ_LOCK_CONTROL) ? RxContext->CurrentIrp : NULL;

    PAGED_CODE();

    /* One request per range (the server releases every lock of the handle with its close anyway);
     * the first failure is the answer, but every range is tried */
    for (Entry = RxContext->LowIoContext.ParamsFor.Locks.LockList; Entry != NULL; Entry = Entry->Next)
    {
        Status = SmbSendLock(RxContext, SMBUP_LOCK_UNLOCK, Entry->ByteOffset, Entry->Length, Irp, FALSE);
        if (!NT_SUCCESS(Status) && NT_SUCCESS(First))
            First = Status;
        /* The handle is gone or the connection with it: the server has dropped its locks */
        if (Status == STATUS_INVALID_HANDLE || Status == STATUS_CONNECTION_DISCONNECTED)
            break;
    }
    return First;
}

/*
 * One connection id for all: connections are told apart by the logon id of their
 * virtual net roots. This fills the whole RX_CONNECTION_ID: rxce sets only the
 * SessionID part when a mini-redirector has no MRxGetConnectionId and compares the
 * whole LUID, so the uninitialized half made every lookup miss (a new virtual net
 * root, and a new connection, for every open).
 */
static
NTSTATUS
NTAPI
SmbGetConnectionId(PRX_CONTEXT RxContext, PRX_CONNECTION_ID UniqueId)
{
    UNREFERENCED_PARAMETER(RxContext);
    RtlZeroMemory(UniqueId, sizeof(*UniqueId));
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SmbDevFcbXXXControlFile(PRX_CONTEXT RxContext)
{
    UNREFERENCED_PARAMETER(RxContext);
    return STATUS_INVALID_DEVICE_REQUEST;
}

/* Start, logoff, dispatch ***************************************************/

static
NTSTATUS
NTAPI
SmbStart(PRX_CONTEXT RxContext, PRDBSS_DEVICE_OBJECT RxDeviceObject)
{
    UNICODE_STRING Routine = RTL_CONSTANT_STRING(L"FsRtlRegisterUncProviderEx");
    UNICODE_STRING ProviderName = RTL_CONSTANT_STRING(NITRO_SMBRDR_PROVIDER_NAME);
    PFN_REGISTER_UNC_PROVIDER_EX RegisterEx;

    UNREFERENCED_PARAMETER(RxContext);
    PAGED_CODE();

    /* By device object: MUP makes \Device\LanmanRedirector a link to \Device\Mup\;LanmanRedirector */
    RegisterEx = (PFN_REGISTER_UNC_PROVIDER_EX)MmGetSystemRoutineAddress(&Routine);
    if (RegisterEx == NULL)
        return STATUS_NOT_SUPPORTED;
    return RegisterEx(&SmbMupHandle, &ProviderName, &RxDeviceObject->DeviceObject, 0);
}

static
NTSTATUS
NTAPI
SmbStop(PRX_CONTEXT RxContext, PRDBSS_DEVICE_OBJECT RxDeviceObject)
{
    UNREFERENCED_PARAMETER(RxContext);
    UNREFERENCED_PARAMETER(RxDeviceObject);
    return STATUS_SUCCESS;
}

/* A logon session ended: the engine drops its connections */
static
NTSTATUS
NTAPI
SmbLogonTerminated(PLUID LogonId)
{
    PSMBUP_LOGOFF_REQUEST Fixed;
    PSMB_REQUEST Request;

    if (SmbEngine.FileObject == NULL)
        return STATUS_SUCCESS;
    if (NT_SUCCESS(SmbAllocateRequest(SmbUpLogoff, 0, LogonId, &Request)))
    {
        Fixed = SmbRequestFixed(Request);
        Fixed->LogonIdLow = LogonId->LowPart;
        Fixed->LogonIdHigh = LogonId->HighPart;
        SmbSendNotification(Request);
    }
    return STATUS_SUCCESS;
}

/*
 * Prefix claims are answered from a thread of their own. MUP asks the providers from inside the
 * caller's NtCreateFile, in its own critical region (FsRtlEnterFileSystem), with an IRP of its own;
 * a claim of a server that does not answer takes up to the engine's connect limit (20 s). Done in
 * the caller's thread, nothing could end that wait: CancelSynchronousIo cancels from a normal kernel
 * APC, which the critical region holds back. Pended to MUP, the caller waits for its create in the
 * I/O manager, where the APC runs; MUP then cancels its query IRPs (MupCancelCreate), and the wait
 * here (SmbIrpCancelled: the query IRP, the caller's thread) ends within 250 ms.
 */
typedef struct _SMB_QUERY_WORK
{
    LIST_ENTRY Link;                /* SmbQueryWorkList */
    PETHREAD Worker;                /* the thread doing it */
    PIRP Irp;                       /* MUP's IOCTL_REDIR_QUERY_PATH_EX, pended */
    PETHREAD Caller;                /* the thread of the open, referenced */
} SMB_QUERY_WORK, *PSMB_QUERY_WORK;

static KSPIN_LOCK SmbQueryWorkLock;
static LIST_ENTRY SmbQueryWorkList;

/* Whether the current thread answers a claim whose caller gave up (its open cancelled, its thread ending) */
BOOLEAN
SmbQueryCallerGaveUp(VOID)
{
    PETHREAD Self = PsGetCurrentThread();
    PLIST_ENTRY Entry;
    BOOLEAN Gave = FALSE;
    KIRQL OldIrql;

    KeAcquireSpinLock(&SmbQueryWorkLock, &OldIrql);
    for (Entry = SmbQueryWorkList.Flink; Entry != &SmbQueryWorkList; Entry = Entry->Flink)
    {
        PSMB_QUERY_WORK Work = CONTAINING_RECORD(Entry, SMB_QUERY_WORK, Link);

        /* Only the worker removes its own entry: the caller stays valid here, and the IRP until the
         * worker completes it (it is cleared first: MUP frees it in its completion routine and may hand
         * the create to us, in this thread, right after) */
        if (Work->Worker == Self)
        {
            Gave = (Work->Irp != NULL && Work->Irp->Cancel) || PsIsThreadTerminating(Work->Caller);
            break;
        }
    }
    KeReleaseSpinLock(&SmbQueryWorkLock, OldIrql);
    return Gave;
}

/*
 * MUP asks providers registered by device object with IOCTL_REDIR_QUERY_PATH_EX;
 * rdbss understands IOCTL_REDIR_QUERY_PATH only. Ask rdbss with that on its
 * device FCB, and answer MUP with what it accepted. Returns the status for Irp
 * (the caller completes it).
 */
static
NTSTATUS
SmbQueryPathExWork(PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PQUERY_PATH_REQUEST_EX RequestEx = Stack->Parameters.DeviceIoControl.Type3InputBuffer;
    PQUERY_PATH_RESPONSE Response = Irp->UserBuffer;
    PQUERY_PATH_REQUEST Request;
    IO_STATUS_BLOCK IoStatus;
    PIO_STACK_LOCATION Next;
    KEVENT Event;
    ULONG Size;
    PIRP QueryIrp;
    NTSTATUS Status;

    PAGED_CODE();

    /* Without an engine nothing can be claimed: do not make rdbss build connections. The starter
     * (the Workstation service) is asked for one first. */
    Status = SmbEnsureEngine(Irp);
    if (!NT_SUCCESS(Status))
    {
        if (Status != STATUS_CANCELLED)
            Status = STATUS_BAD_NETWORK_PATH;
        goto Complete;
    }

    Size = FIELD_OFFSET(QUERY_PATH_REQUEST, FilePathName) + RequestEx->PathName.Length;
    Request = ExAllocatePoolZero(NonPagedPool, max(Size, sizeof(QUERY_PATH_RESPONSE)), TAG_SMB_MISC);
    if (Request == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Complete;
    }
    Request->PathNameLength = RequestEx->PathName.Length;
    Request->SecurityContext = RequestEx->pSecurityContext;
    RtlCopyMemory(Request->FilePathName, RequestEx->PathName.Buffer, RequestEx->PathName.Length);

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    QueryIrp = IoBuildDeviceIoControlRequest(IOCTL_REDIR_QUERY_PATH,
                                             &SmbRdrDevice->DeviceObject,
                                             Request,
                                             Size,
                                             Request,
                                             sizeof(QUERY_PATH_RESPONSE),
                                             FALSE,
                                             &Event,
                                             &IoStatus);
    if (QueryIrp == NULL)
    {
        ExFreePoolWithTag(Request, TAG_SMB_MISC);
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Complete;
    }
    Next = IoGetNextIrpStackLocation(QueryIrp);
    Next->FileObject = SmbRdrDeviceFileObject;

    Status = IoCallDriver(&SmbRdrDevice->DeviceObject, QueryIrp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }

    if (NT_SUCCESS(Status))
    {
        ULONG Accepted = ((PQUERY_PATH_RESPONSE)Request)->LengthAccepted;

        Response->LengthAccepted = min(Accepted, RequestEx->PathName.Length);
        Status = STATUS_SUCCESS;
    }
    ExFreePoolWithTag(Request, TAG_SMB_MISC);

Complete:
    return Status;
}

/* Completes MUP's query IRP; MUP's completion routine takes its resources (and may hand the create to
 * us right here) as it does inside its own dispatch routine: in a critical region */
static
VOID
SmbCompleteQuery(PIRP Irp, NTSTATUS Status)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    FsRtlEnterFileSystem();
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    FsRtlExitFileSystem();
}

static
VOID
NTAPI
SmbQueryWorker(PVOID Context)
{
    PSMB_QUERY_WORK Work = Context;
    PIRP Irp = Work->Irp;
    NTSTATUS Status;
    KIRQL OldIrql;

    PAGED_CODE();

    Work->Worker = PsGetCurrentThread();
    KeAcquireSpinLock(&SmbQueryWorkLock, &OldIrql);
    InsertTailList(&SmbQueryWorkList, &Work->Link);
    KeReleaseSpinLock(&SmbQueryWorkLock, OldIrql);

    Status = SmbQueryPathExWork(Irp, IoGetCurrentIrpStackLocation(Irp));

    /* From here on only the caller's thread tells whether it gave up (see SmbQueryCallerGaveUp) */
    KeAcquireSpinLock(&SmbQueryWorkLock, &OldIrql);
    Work->Irp = NULL;
    KeReleaseSpinLock(&SmbQueryWorkLock, OldIrql);
    SmbCompleteQuery(Irp, Status);

    KeAcquireSpinLock(&SmbQueryWorkLock, &OldIrql);
    RemoveEntryList(&Work->Link);
    KeReleaseSpinLock(&SmbQueryWorkLock, OldIrql);
    ObDereferenceObject(Work->Caller);
    ExFreePoolWithTag(Work, TAG_SMB_MISC);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
NTSTATUS
SmbQueryPathEx(PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PQUERY_PATH_REQUEST_EX RequestEx = Stack->Parameters.DeviceIoControl.Type3InputBuffer;
    PSMB_QUERY_WORK Work;
    HANDLE Thread;
    NTSTATUS Status;

    PAGED_CODE();

    if (Irp->RequestorMode != KernelMode || RequestEx == NULL || Irp->UserBuffer == NULL ||
        Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(QUERY_PATH_REQUEST_EX) ||
        Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(QUERY_PATH_RESPONSE))
    {
        Status = STATUS_INVALID_DEVICE_REQUEST;
        goto Complete;
    }

    /* Nothing to claim (and the engine's own opens of a share would wait for the engine): at once,
     * in the caller's thread; so also when no engine can be had (SmbEnsureEngine answers at once then) */
    if (SmbRdrDeviceFileObject == NULL ||
        RequestEx->PathName.Length == 0 || RequestEx->PathName.Length >= MAXUSHORT - sizeof(WCHAR) ||
        SmbIsEngineProcess(IoGetCurrentProcess()))
    {
        Status = STATUS_BAD_NETWORK_PATH;
        goto Complete;
    }

    Work = ExAllocatePoolZero(NonPagedPool, sizeof(*Work), TAG_SMB_MISC);
    if (Work == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Complete;
    }
    Work->Irp = Irp;
    Work->Caller = Irp->Tail.Overlay.Thread != NULL ? Irp->Tail.Overlay.Thread : PsGetCurrentThread();
    ObReferenceObject(Work->Caller);

    IoMarkIrpPending(Irp);
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, SmbQueryWorker, Work);
    if (NT_SUCCESS(Status))
    {
        ZwClose(Thread);
        return STATUS_PENDING;
    }

    /* No thread: in the caller's (uncancellable) as before */
    DPRINT1("mrxsmb: no thread for a prefix claim (0x%08lx)\n", Status);
    ObDereferenceObject(Work->Caller);
    ExFreePoolWithTag(Work, TAG_SMB_MISC);
    SmbCompleteQuery(Irp, SmbQueryPathExWork(Irp, Stack));
    return STATUS_PENDING;

Complete:
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Connection list IOCTLs (smbconn.h) ****************************************/

/* The logon session of the caller (its impersonation token if it impersonates) */
static
NTSTATUS
SmbCallerLogonId(PLUID LogonId)
{
    SECURITY_SUBJECT_CONTEXT Subject;
    NTSTATUS Status;

    PAGED_CODE();

    SeCaptureSubjectContext(&Subject);
    /* An identification token (a server that may only look at its client) is no licence to act
     * on that client's connections */
    if (Subject.ClientToken != NULL && Subject.ImpersonationLevel < SecurityImpersonation)
        Status = STATUS_BAD_IMPERSONATION_LEVEL;
    else
        Status = SeQueryAuthenticationIdToken(SeQuerySubjectContextToken(&Subject), LogonId);
    SeReleaseSubjectContext(&Subject);
    return Status;
}

static
BOOLEAN
SmbConnVisible(PSMB_VNETROOT Ext, PLUID LogonId)
{
    PV_NET_ROOT V = (PV_NET_ROOT)Ext->VNetRoot;

    return RtlEqualLuid(&Ext->VNetRoot->LogonId, LogonId) && !V->UpperFinalizationDone &&
           !Ext->Deleted && Ext->Remote.Length != 0;
}

/*
 * After a delete: the engine gives up the connection now. rdbss finalizes the virtual net root
 * only when its scavenger gets to it, and until then the engine would keep the session (and its
 * identity for the server: a following connect with other credentials would get 1219, where
 * Windows lets it through right after "net use /delete").
 */
static
VOID
SmbDisconnectNow(PMRX_V_NET_ROOT VNetRoot)
{
    PSMB_VNETROOT Ext = SmbVNetRoot(VNetRoot);
    PSMBUP_DISCONNECT_REQUEST Fixed;
    PSMB_REQUEST Request;

    PAGED_CODE();

    ExAcquireFastMutex(&Ext->ConnectLock);
    Ext->Deleted = TRUE;
    if (Ext->ConnectionId != 0 && Ext->Generation == SmbCurrentGeneration() &&
        NT_SUCCESS(SmbAllocateRequest(SmbUpDisconnect, 0, &VNetRoot->LogonId, &Request)))
    {
        Fixed = SmbRequestFixed(Request);
        Fixed->ConnectionId = Ext->ConnectionId;
        Fixed->Flags = Ext->IsUse ? SMBUP_DISCONNECT_USE : 0;
        SmbSendAndCheck(Request, SMB_CLOSE_TIMEOUT_SECONDS);
        SmbReleaseRequest(Request);
    }
    Ext->ConnectionId = 0;
    ExReleaseFastMutex(&Ext->ConnectLock);
}

static
NTSTATUS
SmbConnEnum(PIRP Irp, PIO_STACK_LOCATION Stack)
{
    ULONG OutLength = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PSMBCONN_ENUM_OUTPUT Out = Irp->AssociatedIrp.SystemBuffer;
    ULONG Count = 0, Needed, Fixed, Strings;
    PLIST_ENTRY Entry;
    LUID LogonId;
    NTSTATUS Status;

    PAGED_CODE();

    if (OutLength < FIELD_OFFSET(SMBCONN_ENUM_OUTPUT, Entries) || Out == NULL)
        return STATUS_BUFFER_TOO_SMALL;
    Status = SmbCallerLogonId(&LogonId);
    if (!NT_SUCCESS(Status))
        return Status;

    ExAcquireFastMutex(&SmbConnLock);
    /* Sizes first */
    Strings = 0;
    for (Entry = SmbConnList.Flink; Entry != &SmbConnList; Entry = Entry->Flink)
    {
        PSMB_VNETROOT Ext = CONTAINING_RECORD(Entry, SMB_VNETROOT, UseLink);

        if (!SmbConnVisible(Ext, &LogonId))
            continue;
        Count++;
        Strings += Ext->Remote.Length + Ext->User.Length;
    }
    Fixed = FIELD_OFFSET(SMBCONN_ENUM_OUTPUT, Entries) + Count * sizeof(SMBCONN_ENTRY);
    Needed = Fixed + Strings;
    if (Needed > OutLength)
    {
        ExReleaseFastMutex(&SmbConnLock);
        Out->Count = 0;
        Out->Needed = Needed;
        Irp->IoStatus.Information = FIELD_OFFSET(SMBCONN_ENUM_OUTPUT, Entries);
        return STATUS_BUFFER_OVERFLOW;
    }

    RtlZeroMemory(Out, Needed);
    Out->Count = Count;
    Out->Needed = Needed;
    Count = 0;
    Strings = Fixed;
    for (Entry = SmbConnList.Flink; Entry != &SmbConnList; Entry = Entry->Flink)
    {
        PSMB_VNETROOT Ext = CONTAINING_RECORD(Entry, SMB_VNETROOT, UseLink);
        PSMBCONN_ENTRY e;

        if (!SmbConnVisible(Ext, &LogonId))
            continue;
        e = &Out->Entries[Count++];
        e->Id = Ext->UseId;
        e->Local = Ext->Local;
        if (((PV_NET_ROOT)Ext->VNetRoot)->AdditionalReferenceForDeleteFsctlTaken != 0)
            e->Flags |= SMBCONN_FLAG_TREE_CONNECTED;
        if (Ext->Explicit)
            e->Flags |= SMBCONN_FLAG_EXPLICIT;
        if (Ext->ConnectionId != 0 && Ext->Generation == SmbCurrentGeneration())
            e->Flags |= SMBCONN_FLAG_CONNECTED;
        e->RemoteOffset = Strings;
        e->RemoteLength = Ext->Remote.Length;
        RtlCopyMemory((PUCHAR)Out + Strings, Ext->Remote.Buffer, Ext->Remote.Length);
        Strings += Ext->Remote.Length;
        e->UserOffset = Strings;
        e->UserLength = Ext->User.Length;
        if (Ext->User.Length != 0)
            RtlCopyMemory((PUCHAR)Out + Strings, Ext->User.Buffer, Ext->User.Length);
        Strings += Ext->User.Length;
    }
    ExReleaseFastMutex(&SmbConnLock);

    Irp->IoStatus.Information = Needed;
    return STATUS_SUCCESS;
}

/*
 * Ends one connection of the caller's logon session (WNetCancelConnection2). Without FORCE, a
 * connection with open files or directory handles is kept and STATUS_FILES_OPEN returned; with
 * FORCE they are orphaned (their later I/O fails). Either way the connection leaves the list at once.
 */
static
NTSTATUS
SmbConnDelete(PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PSMBCONN_DELETE_INPUT In = Irp->AssociatedIrp.SystemBuffer;
    PRX_PREFIX_TABLE Table = SmbRdrDevice->pRxNetNameTable;
    PMRX_V_NET_ROOT VNetRoot = NULL;
    PLIST_ENTRY Entry;
    LUID LogonId;
    NTSTATUS Status;

    PAGED_CODE();

    if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(SMBCONN_DELETE_INPUT) || In == NULL)
        return STATUS_INVALID_PARAMETER;
    Status = SmbCallerLogonId(&LogonId);
    if (!NT_SUCCESS(Status))
        return Status;

    /* rdbss finalizes virtual net roots with its prefix table lock held exclusive (and our
     * finalize routine unlists them under SmbConnLock): shared + ours keeps the one found alive
     * until it is referenced */
    FsRtlEnterFileSystem();
    RxAcquirePrefixTableLockShared(Table, TRUE);
    ExAcquireFastMutex(&SmbConnLock);
    for (Entry = SmbConnList.Flink; Entry != &SmbConnList; Entry = Entry->Flink)
    {
        PSMB_VNETROOT Ext = CONTAINING_RECORD(Entry, SMB_VNETROOT, UseLink);

        if (Ext->UseId == In->Id && SmbConnVisible(Ext, &LogonId))
        {
            VNetRoot = Ext->VNetRoot;
            RxReferenceVNetRoot((PV_NET_ROOT)VNetRoot);
            break;
        }
    }
    ExReleaseFastMutex(&SmbConnLock);
    RxReleasePrefixTableLock(Table);

    if (VNetRoot == NULL)
    {
        FsRtlExitFileSystem();
        return STATUS_NOT_FOUND;
    }

    if (!(In->Flags & SMBCONN_DELETE_FORCE) && VNetRoot->NumberOfFobxs != 0)
        Status = STATUS_FILES_OPEN;
    else
        Status = RxFinalizeConnection((PNET_ROOT)VNetRoot->pNetRoot, (PV_NET_ROOT)VNetRoot, TRUE);
    DPRINT1("mrxsmb: delete connection %I64u (force %lu): %lx\n", In->Id, In->Flags & SMBCONN_DELETE_FORCE, Status);
    if (NT_SUCCESS(Status) || (Status == STATUS_FILES_OPEN && (In->Flags & SMBCONN_DELETE_FORCE)))
        SmbDisconnectNow(VNetRoot);

    RxDereferenceVNetRoot((PV_NET_ROOT)VNetRoot, LHS_LockNotHeld);
    FsRtlExitFileSystem();
    /* Open files orphaned by force are not an error for the caller */
    if (Status == STATUS_FILES_OPEN && (In->Flags & SMBCONN_DELETE_FORCE))
        Status = STATUS_SUCCESS;
    return Status;
}

static
BOOLEAN
SmbIsUseIoctl(PIO_STACK_LOCATION Stack)
{
    return Stack->MajorFunction == IRP_MJ_DEVICE_CONTROL &&
           (Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_SMBCONN_ENUM ||
            Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_SMBCONN_DELETE);
}

static
NTSTATUS
SmbConnDispatch(PIRP Irp, PIO_STACK_LOCATION Stack)
{
    NTSTATUS Status;

    PAGED_CODE();

    Irp->IoStatus.Information = 0;
    /* On the device itself only (opened without a name), from the caller's own thread */
    if (Stack->FileObject == NULL || Stack->FileObject->FileName.Length != 0 ||
        Stack->FileObject->RelatedFileObject != NULL)
        Status = STATUS_INVALID_DEVICE_REQUEST;
    else if (Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_SMBCONN_ENUM)
        Status = SmbConnEnum(Irp, Stack);
    else
        Status = SmbConnDelete(Irp, Stack);

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
NTAPI
SmbFsdDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    if (DeviceObject == SmbEngineDevice)
        return SmbEngineDispatch(DeviceObject, Irp);

    if (DeviceObject != &SmbRdrDevice->DeviceObject)
    {
        Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    if (Stack->MajorFunction == IRP_MJ_DEVICE_CONTROL &&
        Stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_REDIR_QUERY_PATH_EX)
    {
        return SmbQueryPathEx(Irp, Stack);
    }
    if (SmbIsUseIoctl(Stack))
        return SmbConnDispatch(Irp, Stack);

    return RxFsdDispatch(SmbRdrDevice, Irp);
}

/* Failures other than "not found" go to the debug log, with the class asked for */
#define SMB_TRACED(Name, Function) \
static NTSTATUS NTAPI Name(PRX_CONTEXT RxContext) \
{ \
    NTSTATUS Status = Function(RxContext); \
    if (!NT_SUCCESS(Status) && Status != STATUS_NO_MORE_FILES && Status != STATUS_NO_SUCH_FILE && \
        Status != STATUS_OBJECT_NAME_NOT_FOUND && Status != STATUS_OBJECT_PATH_NOT_FOUND && \
        Status != STATUS_OBJECT_NAME_COLLISION && Status != STATUS_END_OF_FILE) \
        DPRINT1("mrxsmb: " #Function " class %lu: %lx\n", (ULONG)RxContext->Info.FileInformationClass, Status); \
    return Status; \
}
SMB_TRACED(SmbCreateT, SmbCreate)
SMB_TRACED(SmbQueryDirectoryT, SmbQueryDirectory)
SMB_TRACED(SmbQueryVolumeInfoT, SmbQueryVolumeInfo)
SMB_TRACED(SmbQueryFileInfoT, SmbQueryFileInfo)
SMB_TRACED(SmbSetFileInfoT, SmbSetFileInfo)
SMB_TRACED(SmbReadT, SmbRead)
SMB_TRACED(SmbWriteT, SmbWrite)

static
VOID
SmbInitializeDispatch(VOID)
{
    ULONG i;

    ZeroAndInitializeNodeType(&SmbDispatch, RDBSS_NTC_MINIRDR_DISPATCH, sizeof(MINIRDR_DISPATCH));

    SmbDispatch.MRxFlags = RDBSS_MANAGE_V_NET_ROOT_EXTENSION | RDBSS_MANAGE_SRV_OPEN_EXTENSION;
    SmbDispatch.MRxVNetRootSize = sizeof(SMB_VNETROOT);
    SmbDispatch.MRxSrvOpenSize = sizeof(SMB_SRVOPEN);

    SmbDispatch.MRxStart = SmbStart;
    SmbDispatch.MRxStop = SmbStop;
    SmbDispatch.MRxDevFcbXXXControlFile = SmbDevFcbXXXControlFile;

    SmbDispatch.MRxCreateSrvCall = SmbCreateSrvCall;
    SmbDispatch.MRxSrvCallWinnerNotify = SmbSrvCallWinnerNotify;
    SmbDispatch.MRxCreateVNetRoot = SmbCreateVNetRoot;
    SmbDispatch.MRxExtractNetRootName = SmbExtractNetRootName;
    SmbDispatch.MRxFinalizeSrvCall = SmbFinalizeSrvCall;
    SmbDispatch.MRxFinalizeNetRoot = SmbFinalizeNetRoot;
    SmbDispatch.MRxFinalizeVNetRoot = SmbFinalizeVNetRoot;
    SmbDispatch.MRxGetConnectionId = SmbGetConnectionId;

    SmbDispatch.MRxCreate = SmbCreateT;
    SmbDispatch.MRxCollapseOpen = SmbCollapseOpen;
    SmbDispatch.MRxShouldTryToCollapseThisOpen = SmbShouldTryToCollapseThisOpen;
    SmbDispatch.MRxExtendForCache = SmbExtendFile;
    SmbDispatch.MRxExtendForNonCache = SmbExtendFile;
    SmbDispatch.MRxCloseSrvOpen = SmbCloseSrvOpen;
    SmbDispatch.MRxCleanupFobx = SmbSuccess;
    SmbDispatch.MRxFlush = SmbFlush;
    SmbDispatch.MRxDeallocateForFcb = SmbDeallocateForFcb;
    SmbDispatch.MRxDeallocateForFobx = SmbDeallocateForFobx;
    SmbDispatch.MRxIsLockRealizable = SmbIsLockRealizable;

    SmbDispatch.MRxQueryDirectory = SmbQueryDirectoryT;
    SmbDispatch.MRxQueryVolumeInfo = SmbQueryVolumeInfoT;
    SmbDispatch.MRxSetVolumeInfo = SmbNotSupported;
    SmbDispatch.MRxQueryFileInfo = SmbQueryFileInfoT;
    SmbDispatch.MRxSetFileInfo = SmbSetFileInfoT;
    SmbDispatch.MRxSetFileInfoAtCleanup = SmbSetFileInfoAtCleanup;
    SmbDispatch.MRxQueryEaInfo = SmbNotSupported;
    SmbDispatch.MRxSetEaInfo = SmbNotSupported;
    SmbDispatch.MRxQuerySdInfo = SmbNotSupported;
    SmbDispatch.MRxSetSdInfo = SmbNotSupported;
    SmbDispatch.MRxQueryQuotaInfo = SmbNotSupported;
    SmbDispatch.MRxSetQuotaInfo = SmbNotSupported;
    SmbDispatch.MRxIsValidDirectory = SmbIsValidDirectory;

    SmbDispatch.MRxComputeNewBufferingState = SmbComputeNewBufferingState;
    SmbDispatch.MRxCompleteBufferingStateChangeRequest = SmbCompleteBufferingStateChangeRequest;

    for (i = 0; i <= LOWIO_OP_MAXIMUM; i++)
        SmbDispatch.MRxLowIOSubmit[i] = SmbLowIoUnsupported;
    SmbDispatch.MRxLowIOSubmit[LOWIO_OP_READ] = SmbReadT;
    SmbDispatch.MRxLowIOSubmit[LOWIO_OP_WRITE] = SmbWriteT;
    SmbDispatch.MRxLowIOSubmit[LOWIO_OP_SHAREDLOCK] = SmbLock;
    SmbDispatch.MRxLowIOSubmit[LOWIO_OP_EXCLUSIVELOCK] = SmbLock;
    SmbDispatch.MRxLowIOSubmit[LOWIO_OP_UNLOCK] = SmbLock;
    SmbDispatch.MRxLowIOSubmit[LOWIO_OP_UNLOCK_MULTIPLE] = SmbUnlockMultiple;
    SmbDispatch.MRxLowIOSubmit[LOWIO_OP_NOTIFY_CHANGE_DIRECTORY] = SmbNotify;

    SmbDispatch.MRxTruncate = SmbNotSupported;
    SmbDispatch.MRxZeroExtend = SmbNotSupported;
    SmbDispatch.MRxAreFilesAliased = SmbAreFilesAliased;
}

/* A device FCB open of our own rdbss device, for the translated prefix claims */
static
NTSTATUS
SmbOpenOwnDevice(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(SMBRDR_DEVICE_NAME);
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatus;
    HANDLE Handle;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateFile(&Handle, SYNCHRONIZE, &ObjectAttributes, &IoStatus, NULL, 0,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ObReferenceObjectByHandle(Handle, 0, *IoFileObjectType, KernelMode, (PVOID *)&SmbRdrDeviceFileObject, NULL);
    ZwClose(Handle);
    return Status;
}

#if DBG
/*
 * Tests only (Debug builds): Parameters\RequestTimeoutSeconds (REG_DWORD, 1..120) of
 * the service key shortens the time limit of a request, so that a test engine that
 * drops replies on purpose can run many of them. A Release build always uses
 * NITRO_SMBRDR_REQUEST_TIMEOUT_SECONDS.
 */
static
VOID
SmbReadDebugParameters(PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING Name, Value = RTL_CONSTANT_STRING(L"RequestTimeoutSeconds");
    OBJECT_ATTRIBUTES ObjectAttributes;
    struct
    {
        KEY_VALUE_PARTIAL_INFORMATION Info;
        ULONG Data;
    } Buffer;
    HANDLE Key;
    ULONG Length;
    NTSTATUS Status;

    Name.MaximumLength = RegistryPath->Length + sizeof(L"\\Parameters");
    Name.Length = 0;
    Name.Buffer = ExAllocatePoolWithTag(PagedPool, Name.MaximumLength, TAG_SMB_MISC);
    if (Name.Buffer == NULL)
        return;
    RtlAppendUnicodeStringToString(&Name, RegistryPath);
    RtlAppendUnicodeToString(&Name, L"\\Parameters");

    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenKey(&Key, KEY_QUERY_VALUE, &ObjectAttributes);
    ExFreePoolWithTag(Name.Buffer, TAG_SMB_MISC);
    if (!NT_SUCCESS(Status))
        return;

    Status = ZwQueryValueKey(Key, &Value, KeyValuePartialInformation, &Buffer, sizeof(Buffer), &Length);
    ZwClose(Key);
    if (NT_SUCCESS(Status) && Buffer.Info.Type == REG_DWORD && Buffer.Info.DataLength == sizeof(ULONG))
    {
        ULONG Seconds = *(PULONG)Buffer.Info.Data;

        if (Seconds >= 1 && Seconds <= NITRO_SMBRDR_REQUEST_TIMEOUT_SECONDS)
        {
            SmbRequestTimeoutSeconds = Seconds;
            DPRINT1("mrxsmb: request time limit %lu s (test setting)\n", Seconds);
        }
    }
}
#endif

/*
 * No DriverUnload: rdbss's stop and unload (RxStopMinirdr, RxpUnregisterMinirdr,
 * RxUnload) are not implemented, and its worker threads and timer run code of this
 * image. The driver is demand-start and stays loaded once a share was used.
 */
NTSTATUS
NTAPI
DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING DeviceName = RTL_CONSTANT_STRING(SMBRDR_DEVICE_NAME);
    PRX_CONTEXT RxContext;
    BOOLEAN Post = FALSE;
    NTSTATUS Status;
    ULONG i;

    SmbEngineInitialize();
    ExInitializeFastMutex(&SmbConnLock);
    InitializeListHead(&SmbConnList);
    KeInitializeSpinLock(&SmbQueryWorkLock);
    InitializeListHead(&SmbQueryWorkList);
#if DBG
    SmbReadDebugParameters(RegistryPath);
#endif

    Status = RxDriverEntry(DriverObject, RegistryPath);
    if (!NT_SUCCESS(Status))
        return Status;

    SmbInitializeDispatch();

    Status = RxRegisterMinirdr(&SmbRdrDevice,
                               DriverObject,
                               &SmbDispatch,
                               RX_REGISTERMINI_FLAG_DONT_PROVIDE_UNCS | RX_REGISTERMINI_FLAG_DONT_PROVIDE_MAILSLOTS,
                               &DeviceName,
                               0,
                               FILE_DEVICE_NETWORK_FILE_SYSTEM,
                               FILE_REMOTE_DEVICE);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = SmbEngineCreateDevice(DriverObject);
    if (!NT_SUCCESS(Status))
        return Status;

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
        DriverObject->MajorFunction[i] = SmbFsdDispatch;

    /* Start right away: registers with MUP and as a file system */
    RxContext = RxCreateRxContext(NULL, SmbRdrDevice, RX_CONTEXT_FLAG_IN_FSP | RX_CONTEXT_FLAG_WAIT);
    if (RxContext == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = RxStartMinirdr(RxContext, &Post);
    RxDereferenceAndDeleteRxContext(RxContext);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("mrxsmb: RxStartMinirdr failed %lx\n", Status);
        return Status;
    }

    Status = SmbOpenOwnDevice();
    if (!NT_SUCCESS(Status))
        DPRINT1("mrxsmb: no device FCB open: %lx (UNC names will not be claimed)\n", Status);

    if (NT_SUCCESS(SeRegisterLogonSessionTerminatedRoutine(SmbLogonTerminated)))
        SmbLogonCallbackRegistered = TRUE;

    DPRINT1("mrxsmb: started\n");
    return STATUS_SUCCESS;
}
