/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The access permission a process gives CoInitializeSecurity decides who may call its objects
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A server process (a copy of this program) calls CoInitializeSecurity with one of several descriptors, or not at all,
 * and marshals a stream object for other processes. Clients (copies of this program) unmarshal it and make one call:
 * one with this program's token, one with the same token at Low integrity, and AppContainer clients (lowbox tokens of
 * two packages). The calls that the descriptor allows succeed; the others fail, also when the endpoint lets the client
 * connect (the descriptor denies one package although it allows ALL APPLICATION PACKAGES). A server without a
 * descriptor keeps the default endpoint: no AppContainer client reaches it, a Low-integrity one does (its label is
 * Untrusted), as before.
 *
 * The server also registers an RPC interface of its own (not COM's) and a second call goes to it through the endpoint
 * that COM published: an AppContainer client that the descriptor admits to the COM objects is refused there (the
 * descriptor is COM's, not the interface's); the client with the server's own token is not.
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <rpc.h>
#include <rpcdce.h>
#include <rpcdcep.h>
#include <sddl.h>
#include <stdio.h>

typedef LONG (NTAPI *PFN_NtCreateLowBoxToken)(PHANDLE, HANDLE, ACCESS_MASK, PVOID, PSID, ULONG, PVOID, ULONG, HANDLE *);

#define PACKAGE_A   "S-1-15-2-1201-2302-3403-4504-5605-6706-7807"
#define PACKAGE_B   "S-1-15-2-1202-2303-3404-4505-5606-6707-7808"
#define CHILD_WAIT  30000
#define BLOCKED     0xffffffff

/* An RPC interface that is not COM's, with one procedure: it returns its argument inverted */
static const GUID IfaceGuid = { 0x6f3b1a52, 0x1c1c, 0x4a42, { 0x9e, 0x11, 0x77, 0x6f, 0x72, 0x61, 0x6d, 0x38 } };
static const RPC_SYNTAX_IDENTIFIER NdrSyntax =
    { { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 } };
static RPC_SERVER_INTERFACE ServerIf;
static RPC_CLIENT_INTERFACE ClientIf;

static void __RPC_STUB Proc0(PRPC_MESSAGE Message)
{
    DWORD Value = *(DWORD *)Message->Buffer;

    Message->BufferLength = sizeof(DWORD);
    I_RpcGetBuffer(Message);
    *(DWORD *)Message->Buffer = ~Value;
}

static RPC_DISPATCH_FUNCTION DispatchFunctions[1] = { Proc0 };
static RPC_DISPATCH_TABLE DispatchTable = { 1, DispatchFunctions, 0 };

static void InitInterfaces(void)
{
    ServerIf.Length = sizeof(ServerIf);
    ServerIf.InterfaceId.SyntaxGUID = IfaceGuid;
    ServerIf.InterfaceId.SyntaxVersion.MajorVersion = 1;
    ServerIf.TransferSyntax = NdrSyntax;
    ServerIf.DispatchTable = &DispatchTable;
    ClientIf.Length = sizeof(ClientIf);
    ClientIf.InterfaceId = ServerIf.InterfaceId;
    ClientIf.TransferSyntax = NdrSyntax;
}

/* COM_RIGHTS_EXECUTE | COM_RIGHTS_EXECUTE_LOCAL = CC DC in SDDL */
static const struct { const char *name; const char *dacl; } Variants[] =
{
    { "all",     "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)S:(ML;;NX;;;LW)" },
    { "noac",    "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)S:(ML;;NX;;;LW)" },
    /* No label entry: the entries alone decide (Windows 10 rows Y05 "nolabel" and "wdnolabel", Z08) */
    { "nolabel", "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)" },
    { "nolabelnoac", "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)" },
    { "wdnolabel", "D:(A;;CCDC;;;WD)" },
    { "denya",   "D:(D;;CCDC;;;" PACKAGE_A ")(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)S:(ML;;NX;;;LW)" },
    { "onlyb",   "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;" PACKAGE_B ")S:(ML;;NX;;;LW)" },
    { "aconly",  "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)S:(ML;;NX;;;ME)" },
    /* a deny entry of one bit or of two: only for the sequences of CoInitializeSecurity calls */
    { "deny1",   "D:(D;;0x1;;;" PACKAGE_A ")(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)S:(ML;;NX;;;LW)" },
    { "deny2",   "D:(D;;0x2;;;" PACKAGE_A ")(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)S:(ML;;NX;;;LW)" },
    { "deny8",   "D:(D;;0x8;;;" PACKAGE_A ")(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)S:(ML;;NX;;;LW)" },
    { "deny3",   "D:(D;;0x3;;;" PACKAGE_A ")(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)S:(ML;;NX;;;LW)" },
    /* A label above Medium keeps an AppContainer out; so does one that an inherit-only label entry of Medium comes
       before (the access check passes over that entry) */
    { "achigh",  "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)S:(ML;;NX;;;HI)" },
    { "acio",    "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)S:(ML;IO;NX;;;ME)(ML;;NX;;;HI)" },
    /* Masks: one without COM_RIGHTS_EXECUTE (COM_RIGHTS_EXECUTE_LOCAL only; generic rights only), COM_RIGHTS_EXECUTE
       alone next to other masks, and COM_RIGHTS_EXECUTE alone in every entry */
    { "execlocal", "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;DC;;;AC)S:(ML;;NX;;;LW)" },
    { "genall",  "D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;%s)(A;;GA;;;AC)S:(ML;;NX;;;LW)" },
    { "mixed",   "D:(A;;CC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)S:(ML;;NX;;;LW)" },
    { "execonly", "D:(A;;CC;;;SY)(A;;CC;;;BA)(A;;CC;;;%s)(A;;CC;;;AC)S:(ML;;NX;;;LW)" },
    /* Only SYSTEM: the process's own user is not named (a call from another apartment of the process) */
    { "sysonly", "D:(A;;CCDC;;;SY)" },
};

static BOOL UserSid(char **Text)
{
    union { TOKEN_USER User; BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]; } User;
    HANDLE Token;
    DWORD Len;
    BOOL Ok;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;
    Ok = GetTokenInformation(Token, TokenUser, &User, sizeof(User), &Len) && ConvertSidToStringSidA(User.User.User.Sid, Text);
    CloseHandle(Token);
    return Ok;
}

/* An absolute descriptor (CoInitializeSecurity takes no other form) that points into the parts of Relative; without
   the owner and the group when Owner is FALSE */
static PSECURITY_DESCRIPTOR AbsoluteDescriptor(PSECURITY_DESCRIPTOR Relative, BOOL Owner)
{
    SECURITY_DESCRIPTOR *Absolute = LocalAlloc(LPTR, sizeof(*Absolute));
    PSID OwnerSid = NULL, GroupSid = NULL;
    PACL Dacl = NULL, Sacl = NULL;
    BOOL Present, Defaulted;

    if (!Absolute || !InitializeSecurityDescriptor(Absolute, SECURITY_DESCRIPTOR_REVISION))
        ExitProcess(0x5e);
    if (Owner)
    {
        GetSecurityDescriptorOwner(Relative, &OwnerSid, &Defaulted);
        GetSecurityDescriptorGroup(Relative, &GroupSid, &Defaulted);
        SetSecurityDescriptorOwner(Absolute, OwnerSid, FALSE);
        SetSecurityDescriptorGroup(Absolute, GroupSid, FALSE);
    }
    if (GetSecurityDescriptorDacl(Relative, &Present, &Dacl, &Defaulted) && Present)
        SetSecurityDescriptorDacl(Absolute, TRUE, Dacl, FALSE);
    if (GetSecurityDescriptorSacl(Relative, &Present, &Sacl, &Defaulted) && Present)
        SetSecurityDescriptorSacl(Absolute, TRUE, Sacl, FALSE);
    return Absolute;
}

/* The descriptor of a variant for this program's user, in the absolute form, or NULL for "none" and for a name that is
   not a variant. The forms: absolute with this user as owner and group, absolute with neither, self-relative */
enum { FORM_ABSOLUTE, FORM_NO_OWNER, FORM_RELATIVE };

static PSECURITY_DESCRIPTOR VariantDescriptor(const char *Name, int Form)
{
    char Sddl[1024], *User = NULL;
    PSECURITY_DESCRIPTOR Relative = NULL;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Variants); i++)
    {
        if (strcmp(Name, Variants[i].name) || !UserSid(&User))
            continue;
        sprintf(Sddl, "O:%sG:%s", User, User);
        sprintf(Sddl + strlen(Sddl), Variants[i].dacl, User);
        LocalFree(User);
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(Sddl, SDDL_REVISION_1, &Relative, NULL))
            ExitProcess(0x5d);
        return Form == FORM_RELATIVE ? Relative : AbsoluteDescriptor(Relative, Form == FORM_ABSOLUTE);
    }
    return NULL;
}

/* The server: CoInitializeSecurity with the variant's descriptor ("none": no call), a stream object marshaled for any
   number of other processes, its marshal data as hex on stdout; it lives until its stdin is closed */
static void Server(const char *Variant)
{
    char Buffer[16];
    PSECURITY_DESCRIPTOR Sd = NULL;
    IStream *Object = NULL, *Out = NULL;
    LARGE_INTEGER Zero = { { 0 } };
    ULARGE_INTEGER Size;
    BYTE *Data;
    HGLOBAL Global;
    DWORD Read, i;
    HRESULT hr = S_OK;
    RPC_BINDING_VECTOR *Bindings = NULL;
    char *Endpoint = NULL;
    BOOL Late;
    RPC_STATUS Status;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(CreateStreamOnHGlobal(NULL, TRUE, &Object)) || FAILED(CreateStreamOnHGlobal(NULL, TRUE, &Out)))
        ExitProcess(0xe1);
    /* "late": the descriptor of "all", given only after the first marshal (the endpoint is the default one then);
       "latenolabel": that of "nolabel"; "latemedium": that of "aconly" (label Medium) */
    Late = !strncmp(Variant, "late", 4);
    if (Late)
    {
        hr = CoMarshalInterface(Out, &IID_IStream, (IUnknown *)Object, MSHCTX_LOCAL, NULL, MSHLFLAGS_TABLESTRONG);
        if (FAILED(hr))
            ExitProcess(hr);
    }
    /* "locked": a descriptor whose masks fail the call, which leaves the process refusing every other one */
    Sd = VariantDescriptor(Late ? (!strcmp(Variant, "latenolabel") ? "nolabel" :
                                   !strcmp(Variant, "latemedium") ? "aconly" : "all") :
                           !strcmp(Variant, "locked") ? "deny1" : Variant, FORM_ABSOLUTE);
    if (!strcmp(Variant, "nullfirst"))
    {
        /* a first call with no descriptor: every kind of client is admitted (Windows 10 row Z09) */
        hr = CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IDENTIFY, NULL,
                                  EOAC_NONE, NULL);
        if (FAILED(hr))
            ExitProcess(hr);
    }
    if (Sd)
    {
        hr = CoInitializeSecurity(Sd, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IDENTIFY, NULL, EOAC_NONE,
                                  NULL);
        /* after the first marshal the call is too late, and the default stays (Windows 10 row Z09) */
        if (Late && hr == RPC_E_TOO_LATE)
            hr = S_OK;
        if (!strcmp(Variant, "locked"))
            hr = hr == E_INVALIDARG ? S_OK : E_UNEXPECTED;
        if (FAILED(hr))
            ExitProcess(hr);
    }

    if (!Late)
        hr = CoMarshalInterface(Out, &IID_IStream, (IUnknown *)Object, MSHCTX_LOCAL, NULL, MSHLFLAGS_TABLESTRONG);
    if (FAILED(hr))
        ExitProcess(hr);
    IStream_Seek(Out, Zero, STREAM_SEEK_CUR, &Size);
    GetHGlobalFromStream(Out, &Global);
    Data = GlobalLock(Global);
    for (i = 0; i < Size.LowPart; i++)
        printf("%02x", Data[i]);
    printf("\n");
    GlobalUnlock(Global);

    /* The interface that is not COM's, and the endpoint that COM published (its apartment's ncalrpc endpoint) */
    InitInterfaces();
    if (RpcServerRegisterIfEx((RPC_IF_HANDLE)&ServerIf, NULL, NULL, RPC_IF_AUTOLISTEN, RPC_C_LISTEN_MAX_CALLS_DEFAULT,
                              NULL) != RPC_S_OK)
        ExitProcess(0xe2);
    /* COM listens already: that answer is as good as success */
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    if (Status != RPC_S_OK && Status != RPC_S_ALREADY_LISTENING)
        ExitProcess(0xe3);
    if (RpcServerInqBindings(&Bindings) == RPC_S_OK)
    {
        for (i = 0; i < Bindings->Count && !Endpoint; i++)
        {
            RPC_CSTR Text = NULL, Protseq = NULL, Name = NULL;

            if (RpcBindingToStringBindingA(Bindings->BindingH[i], &Text) != RPC_S_OK)
                continue;
            /* parsed, not cut out: the text form escapes the backslashes of the endpoint */
            if (RpcStringBindingParseA(Text, NULL, &Protseq, NULL, &Name, NULL) == RPC_S_OK)
            {
                if (!strcmp((char *)Protseq, "ncalrpc"))
                    Endpoint = _strdup((char *)Name);
                RpcStringFreeA(&Protseq);
                RpcStringFreeA(&Name);
            }
            RpcStringFreeA(&Text);
        }
    }
    printf("%s\n", Endpoint ? Endpoint : "-");
    fflush(stdout);

    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), Buffer, sizeof(Buffer), &Read, NULL) && Read)
        ;
    IStream_Seek(Out, Zero, STREAM_SEEK_SET, NULL);
    CoReleaseMarshalData(Out);
    ExitProcess(0);
}

static HRESULT InitSecurity(PSECURITY_DESCRIPTOR Sd)
{
    return CoInitializeSecurity(Sd, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IDENTIFY, NULL, EOAC_NONE,
                                NULL);
}

/* The "all" descriptor whose SACL holds one label entry with a SID of no sub-authority (S-1-16) */
static PSECURITY_DESCRIPTOR ZeroLabelDescriptor(void)
{
    static ULONG_PTR AclBuffer[16];
    PSECURITY_DESCRIPTOR Sd = VariantDescriptor("all", FORM_ABSOLUTE);
    struct { ACE_HEADER Header; ACCESS_MASK Mask; BYTE Sid[8]; } Ace =
        { { SYSTEM_MANDATORY_LABEL_ACE_TYPE, 0, sizeof(Ace) }, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP,
          { SID_REVISION, 0, 0, 0, 0, 0, 0, 16 } };

    if (!Sd || !InitializeAcl((PACL)AclBuffer, sizeof(AclBuffer), ACL_REVISION) ||
        !AddAce((PACL)AclBuffer, ACL_REVISION, MAXDWORD, &Ace, sizeof(Ace)) ||
        !SetSecurityDescriptorSacl(Sd, TRUE, (PACL)AclBuffer, FALSE))
        ExitProcess(0x5c);
    return Sd;
}

struct inproc_call
{
    IStream *Marshaled;
    HRESULT Result;
};

/* Another apartment of the same process: unmarshals the stream and writes one byte to it */
static DWORD WINAPI InprocThread(void *Param)
{
    struct inproc_call *Call = Param;
    LARGE_INTEGER Zero = { { 0 } };
    IStream *Remote = NULL;
    ULONG Written;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    IStream_Seek(Call->Marshaled, Zero, STREAM_SEEK_SET, NULL);
    Call->Result = CoUnmarshalInterface(Call->Marshaled, &IID_IStream, (void **)&Remote);
    if (SUCCEEDED(Call->Result))
    {
        Call->Result = IStream_Write(Remote, "x", 1, &Written);
        IStream_Release(Remote);
    }
    CoUninitialize();
    return 0;
}

/* One process, one sequence of CoInitializeSecurity calls: the result of each as a line of hex on stdout */
static void InitCase(const char *Case)
{
    IStream *Object = NULL, *Out = NULL;
    HRESULT hr[2] = { S_OK, S_OK };
    int Count = 1, i;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (!strcmp(Case, "twice"))
    {
        hr[0] = InitSecurity(VariantDescriptor("all", FORM_ABSOLUTE));
        hr[1] = InitSecurity(VariantDescriptor("all", FORM_ABSOLUTE));
        Count = 2;
    }
    else if (!strcmp(Case, "marshal") || !strcmp(Case, "lateinit"))
    {
        /* after the first marshal of a process that never called it: a call with no descriptor, or with one */
        if (FAILED(CreateStreamOnHGlobal(NULL, TRUE, &Object)) || FAILED(CreateStreamOnHGlobal(NULL, TRUE, &Out)))
            ExitProcess(0xe1);
        hr[0] = CoMarshalInterface(Out, &IID_IStream, (IUnknown *)Object, MSHCTX_LOCAL, NULL, MSHLFLAGS_TABLESTRONG);
        hr[1] = InitSecurity(!strcmp(Case, "marshal") ? NULL : VariantDescriptor("all", FORM_ABSOLUTE));
        Count = 2;
    }
    else if (!strcmp(Case, "nullfirst"))
    {
        /* a first call with no descriptor, then one with a descriptor */
        hr[0] = InitSecurity(NULL);
        hr[1] = InitSecurity(VariantDescriptor("all", FORM_ABSOLUTE));
        Count = 2;
    }
    else if (strstr(Case, "+all"))
    {
        /* a call that fails, then one with the descriptor "all": whether the failure locked the process */
        char First[32];

        lstrcpynA(First, Case, min(sizeof(First), (int)(strstr(Case, "+all") - Case) + 1));
        hr[0] = InitSecurity(!strcmp(First, "relative") ? VariantDescriptor("all", FORM_RELATIVE) :
                             !strcmp(First, "noowner") ? VariantDescriptor("all", FORM_NO_OWNER) :
                             VariantDescriptor(First, FORM_ABSOLUTE));
        hr[1] = InitSecurity(VariantDescriptor("all", FORM_ABSOLUTE));
        Count = 2;
    }
    else if (!strcmp(Case, "relative"))
        hr[0] = InitSecurity(VariantDescriptor("all", FORM_RELATIVE));
    else if (!strcmp(Case, "noowner"))
        hr[0] = InitSecurity(VariantDescriptor("all", FORM_NO_OWNER));
    else if (!strcmp(Case, "zerolabel"))
        hr[0] = InitSecurity(ZeroLabelDescriptor());
    else if (!strcmp(Case, "inproc"))
    {
        /* a descriptor that does not name the process's user: a call from another apartment of the process passes */
        struct inproc_call Call = { NULL, E_FAIL };
        HANDLE Thread;

        hr[0] = InitSecurity(VariantDescriptor("sysonly", FORM_ABSOLUTE));
        if (FAILED(CreateStreamOnHGlobal(NULL, TRUE, &Object)) || FAILED(CreateStreamOnHGlobal(NULL, TRUE, &Out)))
            ExitProcess(0xe1);
        hr[1] = CoMarshalInterface(Out, &IID_IStream, (IUnknown *)Object, MSHCTX_LOCAL, NULL, MSHLFLAGS_TABLESTRONG);
        if (SUCCEEDED(hr[1]))
        {
            Call.Marshaled = Out;
            Thread = CreateThread(NULL, 0, InprocThread, &Call, 0, NULL);
            if (!Thread || WaitForSingleObject(Thread, CHILD_WAIT) != WAIT_OBJECT_0)
                ExitProcess(0xe6);
            CloseHandle(Thread);
            hr[1] = Call.Result;
        }
        Count = 2;
    }
    else
        hr[0] = InitSecurity(VariantDescriptor(Case, FORM_ABSOLUTE));
    for (i = 0; i < Count; i++)
        printf("%08lx\n", (ULONG)hr[i]);
    fflush(stdout);
    ExitProcess(0);
}

/* The client of the interface that is not COM's, through the endpoint that COM published: the exit code is the status
   of the call (0 when the reply came back), or of the binding when it could not be made */
static void RpcClient(const char *Endpoint)
{
    RPC_CSTR Text = NULL;
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_MESSAGE Message;
    RPC_STATUS Status;

    InitInterfaces();
    if (RpcStringBindingComposeA(NULL, (RPC_CSTR)"ncalrpc", NULL, (RPC_CSTR)Endpoint, NULL, &Text) != RPC_S_OK)
        ExitProcess(0xe4);
    Status = RpcBindingFromStringBindingA(Text, &Binding);
    RpcStringFreeA(&Text);
    if (Status != RPC_S_OK)
        ExitProcess(Status);

    memset(&Message, 0, sizeof(Message));
    Message.Handle = Binding;
    Message.DataRepresentation = 0x10;
    Message.RpcInterfaceInformation = &ClientIf;
    Message.ProcNum = 0;
    Message.BufferLength = sizeof(DWORD);
    Status = I_RpcGetBuffer(&Message);
    if (Status == RPC_S_OK)
    {
        *(DWORD *)Message.Buffer = 0x12345678;
        Status = I_RpcSendReceive(&Message);
        if (Status == RPC_S_OK)
        {
            if (*(DWORD *)Message.Buffer != ~0x12345678u)
                Status = 0xe5;
            I_RpcFreeBuffer(&Message);
        }
    }
    RpcBindingFree(&Binding);
    ExitProcess(Status);
}

/* Opens the pipe of the ncalrpc endpoint as the RPC runtime does: the exit code is 0 or the error of the open */
static void PipeClient(const char *Endpoint)
{
    char *Name = malloc(strlen(Endpoint) + 32);
    HANDLE Pipe;
    DWORD Error;

    sprintf(Name, "\\\\.\\pipe\\lrpc\\%s", Endpoint);
    Pipe = CreateFileA(Name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (Pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeA(Name, 5000))
        Pipe = CreateFileA(Name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    Error = Pipe == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    if (Pipe != INVALID_HANDLE_VALUE)
        CloseHandle(Pipe);
    ExitProcess(Error);
}

/* The client: unmarshals the stream and writes one byte to it; the exit code is the HRESULT of the first failure */
static void Client(const char *Hex)
{
    IStream *Stream = NULL, *Remote = NULL;
    size_t Len = strlen(Hex) / 2, i;
    HGLOBAL Global = GlobalAlloc(GMEM_MOVEABLE, Len);
    BYTE *Data = GlobalLock(Global);
    unsigned int Byte;
    ULONG Written;
    HRESULT hr;

    for (i = 0; i < Len; i++)
    {
        sscanf(Hex + 2 * i, "%2x", &Byte);
        Data[i] = (BYTE)Byte;
    }
    GlobalUnlock(Global);

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = CreateStreamOnHGlobal(Global, TRUE, &Stream);
    if (SUCCEEDED(hr))
        hr = CoUnmarshalInterface(Stream, &IID_IStream, (void **)&Remote);
    if (SUCCEEDED(hr))
    {
        hr = IStream_Write(Remote, "x", 1, &Written);
        IStream_Release(Remote);
    }
    ExitProcess(hr);
}

static HANDLE LowboxToken(const char *PackageText)
{
    PFN_NtCreateLowBoxToken pCreate =
        (PFN_NtCreateLowBoxToken)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateLowBoxToken");
    HANDLE Me = NULL, Plain = NULL, Lowbox = NULL, Primary = NULL;
    PSID Package = NULL;

    if (!pCreate || !ConvertStringSidToSidA(PackageText, &Package))
        return NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Me) &&
        DuplicateTokenEx(Me, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Plain) &&
        pCreate(&Lowbox, Plain, TOKEN_ALL_ACCESS, NULL, Package, 0, NULL, 0, NULL) >= 0)
    {
        if (!DuplicateTokenEx(Lowbox, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Primary))
            Primary = NULL;
        CloseHandle(Lowbox);
    }
    if (Plain)
        CloseHandle(Plain);
    if (Me)
        CloseHandle(Me);
    LocalFree(Package);
    return Primary;
}

/* This program's token at the integrity level Rid */
static HANDLE LowToken(DWORD Rid)
{
    SID_IDENTIFIER_AUTHORITY Mandatory = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    TOKEN_MANDATORY_LABEL Label;
    HANDLE Me = NULL, Low = NULL;
    PSID Sid = NULL;

    if (!AllocateAndInitializeSid(&Mandatory, 1, Rid, 0, 0, 0, 0, 0, 0, 0, &Sid))
        return NULL;
    Label.Label.Attributes = SE_GROUP_INTEGRITY;
    Label.Label.Sid = Sid;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Me) ||
        !DuplicateTokenEx(Me, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Low) ||
        !SetTokenInformation(Low, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(Sid)))
    {
        if (Low)
            CloseHandle(Low);
        Low = NULL;
    }
    if (Me)
        CloseHandle(Me);
    FreeSid(Sid);
    return Low;
}

/* Runs "Exe ComAccessDescriptor Mode Argument" (Mode "client": Argument is the marshal data; "rpc": the endpoint) with
   Token (NULL: this program's token); its exit code, BLOCKED if it had not ended after CHILD_WAIT ms */
static DWORD RunClient(HANDLE Token, const char *Exe, const char *Mode, const char *Argument)
{
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    char *CommandLine = malloc(strlen(Exe) + strlen(Mode) + strlen(Argument) + 64);
    DWORD Code = BLOCKED;
    BOOL Started;

    sprintf(CommandLine, "\"%s\" ComAccessDescriptor %s %s", Exe, Mode, Argument);
    Started = Token ? CreateProcessAsUserA(Token, Exe, CommandLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Si, &Pi)
                    : CreateProcessA(Exe, CommandLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Si, &Pi);
    free(CommandLine);
    if (!Started)
    {
        ok(0, "starting a client failed: %lu\n", GetLastError());
        return 0xdead;
    }
    if (WaitForSingleObject(Pi.hProcess, CHILD_WAIT) == WAIT_OBJECT_0)
        GetExitCodeProcess(Pi.hProcess, &Code);
    else
        TerminateProcess(Pi.hProcess, 1);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);
    return Code;
}

struct server
{
    PROCESS_INFORMATION Pi;
    HANDLE Input;
    char Hex[4096];
    char Endpoint[256];
};

static BOOL StartServer(struct server *Server, const char *Exe, const char *Variant)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    STARTUPINFOA Si = { sizeof(Si) };
    HANDLE OutRead, OutWrite, InRead;
    char CommandLine[MAX_PATH + 64];
    DWORD Len = 0, EndLen, Read;

    if (!CreatePipe(&OutRead, &OutWrite, &Sa, 0) || !CreatePipe(&InRead, &Server->Input, &Sa, 0))
        return FALSE;
    SetHandleInformation(OutRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(Server->Input, HANDLE_FLAG_INHERIT, 0);
    Si.dwFlags = STARTF_USESTDHANDLES;
    Si.hStdOutput = OutWrite;
    Si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    Si.hStdInput = InRead;
    sprintf(CommandLine, "\"%s\" ComAccessDescriptor server %s", Exe, Variant);
    if (!CreateProcessA(Exe, CommandLine, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &Si, &Server->Pi))
        return FALSE;
    CloseHandle(OutWrite);
    CloseHandle(InRead);
    while (Len < sizeof(Server->Hex) - 1 && ReadFile(OutRead, Server->Hex + Len, 1, &Read, NULL) && Read &&
           Server->Hex[Len] != '\n')
        Len++;
    Server->Hex[Len] = 0;
    /* the second line: the endpoint that COM published */
    EndLen = 0;
    while (EndLen < sizeof(Server->Endpoint) - 1 && ReadFile(OutRead, Server->Endpoint + EndLen, 1, &Read, NULL) && Read &&
           Server->Endpoint[EndLen] != '\n')
        EndLen++;
    /* the server wrote the line in text mode: no carriage return stays in the endpoint */
    while (EndLen > 0 && Server->Endpoint[EndLen - 1] == '\r')
        EndLen--;
    Server->Endpoint[EndLen] = 0;
    CloseHandle(OutRead);
    return Len > 0 && EndLen > 0;
}

static void StopServer(struct server *Server)
{
    DWORD Code = BLOCKED;

    CloseHandle(Server->Input);
    if (WaitForSingleObject(Server->Pi.hProcess, CHILD_WAIT) != WAIT_OBJECT_0)
        TerminateProcess(Server->Pi.hProcess, 1);
    GetExitCodeProcess(Server->Pi.hProcess, &Code);
    ok(Code == 0, "server ended with %#lx\n", Code);
    CloseHandle(Server->Pi.hThread);
    CloseHandle(Server->Pi.hProcess);
}

/* Runs "Exe ComAccessDescriptor init Case" and reads the results (lines of hex) it prints; how many there were */
static int RunInit(const char *Exe, const char *Case, ULONG *Results, int Max)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    HANDLE Read, Write;
    char CommandLine[MAX_PATH + 64], Text[256], *Line;
    DWORD Len = 0, Got;
    int Count = 0;

    if (!CreatePipe(&Read, &Write, &Sa, 0))
        return 0;
    SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0);
    Si.dwFlags = STARTF_USESTDHANDLES;
    Si.hStdOutput = Write;
    Si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    Si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    sprintf(CommandLine, "\"%s\" ComAccessDescriptor init %s", Exe, Case);
    if (!CreateProcessA(Exe, CommandLine, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &Si, &Pi))
    {
        CloseHandle(Write);
        CloseHandle(Read);
        return 0;
    }
    CloseHandle(Write);
    while (Len < sizeof(Text) - 1 && ReadFile(Read, Text + Len, sizeof(Text) - 1 - Len, &Got, NULL) && Got)
        Len += Got;
    Text[Len] = 0;
    CloseHandle(Read);
    if (WaitForSingleObject(Pi.hProcess, CHILD_WAIT) != WAIT_OBJECT_0)
        TerminateProcess(Pi.hProcess, 1);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);

    for (Line = Text; *Line && Count < Max; Count++)
    {
        Results[Count] = strtoul(Line, &Line, 16);
        while (*Line == '\r' || *Line == '\n')
            Line++;
    }
    return Count;
}

/* The results of CoInitializeSecurity: one call decides, a later one is too late, a descriptor in the self-relative form or
   without an owner is refused */
static void TestInitSecurity(const char *Exe)
{
    static const struct { const char *Case; int Count; ULONG Expected[2]; } Rows[] =
    {
        { "twice",    2, { S_OK, RPC_E_TOO_LATE } },
        { "marshal",  2, { S_OK, RPC_E_TOO_LATE } },
        { "relative", 1, { HRESULT_FROM_WIN32(ERROR_BAD_DESCRIPTOR_FORMAT) } },
        { "noowner",  1, { E_INVALIDARG } },
        /* Every allow and deny entry holds COM_RIGHTS_EXECUTE, and one of COM_RIGHTS_EXECUTE alone is not mixed with
           entries of other rights; else the call fails. The variant "denya" (mask 3) then refuses the package it
           names */
        { "deny1",    1, { E_INVALIDARG } },
        { "deny2",    1, { E_INVALIDARG } },
        { "deny8",    1, { E_INVALIDARG } },
        { "deny3",    1, { S_OK } },
        { "execlocal", 1, { E_INVALIDARG } },
        { "genall",   1, { E_INVALIDARG } },
        { "mixed",    1, { E_INVALIDARG } },
        { "execonly", 1, { S_OK } },
        /* A failure of the masks locks the process: a later call is too late. The other failures do not. */
        { "deny1+all",    2, { E_INVALIDARG, RPC_E_TOO_LATE } },
        { "deny2+all",    2, { E_INVALIDARG, RPC_E_TOO_LATE } },
        { "relative+all", 2, { HRESULT_FROM_WIN32(ERROR_BAD_DESCRIPTOR_FORMAT), S_OK } },
        { "noowner+all",  2, { E_INVALIDARG, S_OK } },
        /* A descriptor after the first marshal is too late */
        { "lateinit", 2, { S_OK, RPC_E_TOO_LATE } },
        /* A first call with no descriptor decides too: a descriptor after it is too late (Windows 10 row Z09, a
           CoInitializeSecurity(NULL) first, then an explicit descriptor) */
        { "nullfirst", 2, { S_OK, RPC_E_TOO_LATE } },
        /* A label entry whose SID has no sub-authority is not a label: the call succeeds (it does not end the process) */
        { "zerolabel", 1, { S_OK } },
        /* A descriptor that names only SYSTEM: another apartment of the same process still calls the object */
        { "inproc",   2, { S_OK, S_OK } },
    };
    ULONG Results[2];
    int i, j, Count;

    for (i = 0; i < ARRAYSIZE(Rows); i++)
    {
        Count = RunInit(Exe, Rows[i].Case, Results, ARRAYSIZE(Results));
        ok(Count == Rows[i].Count, "%s: got %d results, expected %d\n", Rows[i].Case, Count, Rows[i].Count);
        for (j = 0; j < Count && j < Rows[i].Count; j++)
            ok(Results[j] == Rows[i].Expected[j], "%s: call %d: got %#lx, expected %#lx\n", Rows[i].Case, j + 1,
               Results[j], Rows[i].Expected[j]);
    }
}

#define ALLOWED(code, what) ok((code) == S_OK, "%s: %s: got %#lx, expected S_OK\n", Variant, what, (code))
#define REFUSED(code, what) ok((code) != S_OK && (code) != BLOCKED && (code) != 0xdead, \
                               "%s: %s: got %#lx, expected a refusal\n", Variant, what, (code))

static void TestVariant(const char *Exe, const char *Variant, HANDLE TokenA, HANDLE TokenB, HANDLE TokenLow,
                        HANDLE TokenUntrusted)
{
    struct server Server;
    DWORD Code;

    if (!StartServer(&Server, Exe, Variant))
    {
        ok(0, "%s: the server did not start\n", Variant);
        return;
    }

    Code = RunClient(NULL, Exe, "client", Server.Hex);
    ALLOWED(Code, "a client with the same token");
    Code = RunClient(NULL, Exe, "rpc", Server.Endpoint);
    ok(Code == 0, "%s: the interface that is not COM's, same token: got %lu, expected 0\n", Variant, Code);

    /* An AppContainer client that the descriptor lets call the COM objects is still refused by an interface that is
       not COM's, at the call, through the same endpoint (the descriptor is COM's) */
    Code = RunClient(TokenA, Exe, "client", Server.Hex);
    if (!strcmp(Variant, "all") || !strcmp(Variant, "aconly") || !strcmp(Variant, "nolabel") ||
        !strcmp(Variant, "nullfirst"))
    {
        ALLOWED(Code, "AppContainer A");
        Code = RunClient(TokenA, Exe, "rpc", Server.Endpoint);
        ok(Code == ERROR_ACCESS_DENIED, "%s: the interface that is not COM's, AppContainer A: got %lu, expected %u\n",
           Variant, Code, ERROR_ACCESS_DENIED);
    }
    else
        REFUSED(Code, "AppContainer A");

    Code = RunClient(TokenB, Exe, "client", Server.Hex);
    if (!strcmp(Variant, "all") || !strcmp(Variant, "denya") || !strcmp(Variant, "onlyb") || !strcmp(Variant, "aconly") ||
        !strcmp(Variant, "nolabel") || !strcmp(Variant, "nullfirst"))
    {
        ALLOWED(Code, "AppContainer B");
        Code = RunClient(TokenB, Exe, "rpc", Server.Endpoint);
        ok(Code == ERROR_ACCESS_DENIED, "%s: the interface that is not COM's, AppContainer B: got %lu, expected %u\n",
           Variant, Code, ERROR_ACCESS_DENIED);
    }
    else
        REFUSED(Code, "AppContainer B");

    /* Without a descriptor the endpoint is the default ncalrpc one, whose label is Untrusted: a Low client reaches the
       server (unchanged). A descriptor without a label has no label check: its entries alone decide, so a Low client
       that an entry admits gets in (Windows 10 rows Y05 "nolabel", "wdnolabel", Z08 "nolabel and no AC entry": the Low
       client is admitted in all three, the AppContainer ones where the entries admit them). Measured on Windows: a Low
       client that is not an AppContainer is refused when the label of the descriptor is Medium ("aconly": the
       AppContainer client passes it) and when the descriptor names one package and not ALL APPLICATION PACKAGES
       ("onlyb"), also when its entry for the user would admit it */
    Code = RunClient(TokenLow, Exe, "client", Server.Hex);
    if (!strcmp(Variant, "aconly") || !strcmp(Variant, "onlyb"))
        REFUSED(Code, "Low integrity");
    else
        ALLOWED(Code, "Low integrity");

    /* Below the label of the descriptor (Low, or the implicit Medium): refused, also by the call itself where the endpoint
       is the default one ("late"); without a descriptor the default endpoint admits it (unchanged) */
    Code = RunClient(TokenUntrusted, Exe, "client", Server.Hex);
    if (!strcmp(Variant, "none"))
        ALLOWED(Code, "Untrusted integrity");
    else
        REFUSED(Code, "Untrusted integrity");

    StopServer(&Server);
}

/* The integrity level of this program's token, 0 if it cannot be read */
static DWORD OwnLevel(void)
{
    union { TOKEN_MANDATORY_LABEL Label; BYTE Buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE]; } Label;
    HANDLE Token;
    DWORD Len, Level = 0;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return 0;
    if (GetTokenInformation(Token, TokenIntegrityLevel, &Label, sizeof(Label), &Len) &&
        *GetSidSubAuthorityCount(Label.Label.Label.Sid))
        Level = *GetSidSubAuthority(Label.Label.Label.Sid, *GetSidSubAuthorityCount(Label.Label.Label.Sid) - 1);
    CloseHandle(Token);
    return Level;
}

/* The label and the entries that decide the endpoint and the check of each call, client by client: TRUE where the
   COM call is allowed; Pipe is the result of opening the endpoint's pipe as AppContainer A */
static void TestEndpointRows(const char *Exe, HANDLE TokenA, HANDLE TokenB, HANDLE TokenLow, HANDLE TokenUntrusted)
{
    static const struct
    {
        const char *Variant;
        BOOL Same, A, B, Low, Untrusted;
        DWORD Pipe;
        BOOL High;
    } Rows[] =
    {
        { "all",         TRUE,  TRUE,  TRUE,  TRUE,  FALSE, 0,                   FALSE },
        { "achigh",      TRUE,  FALSE, FALSE, FALSE, FALSE, ERROR_ACCESS_DENIED, TRUE },
        { "acio",        TRUE,  FALSE, FALSE, FALSE, FALSE, ERROR_ACCESS_DENIED, TRUE },
        /* after the first marshal the default stays whatever the descriptor says (Z09: same token and Low admitted,
           AppContainer refused); an Untrusted client is refused (as the reviewer measured) */
        { "latenolabel", TRUE,  FALSE, FALSE, TRUE,  FALSE, ERROR_ACCESS_DENIED, FALSE },
        { "latemedium",  TRUE,  FALSE, FALSE, TRUE,  FALSE, ERROR_ACCESS_DENIED, FALSE },
        { "locked",      FALSE, FALSE, FALSE, FALSE, FALSE, ERROR_ACCESS_DENIED, FALSE },
        { "sysonly",     FALSE, FALSE, FALSE, FALSE, FALSE, ERROR_ACCESS_DENIED, FALSE },
    };
    struct server Server;
    const char *Variant;
    DWORD Code;
    int i;

    for (i = 0; i < ARRAYSIZE(Rows); i++)
    {
        Variant = Rows[i].Variant;
        if (Rows[i].High && OwnLevel() < SECURITY_MANDATORY_HIGH_RID)
        {
            skip("%s: this program is below High integrity\n", Variant);
            continue;
        }
        if (!StartServer(&Server, Exe, Variant))
        {
            ok(0, "%s: the server did not start\n", Variant);
            continue;
        }
        Code = RunClient(NULL, Exe, "client", Server.Hex);
        if (Rows[i].Same) ALLOWED(Code, "a client with the same token"); else REFUSED(Code, "a client with the same token");
        Code = RunClient(TokenA, Exe, "client", Server.Hex);
        if (Rows[i].A) ALLOWED(Code, "AppContainer A"); else REFUSED(Code, "AppContainer A");
        Code = RunClient(TokenB, Exe, "client", Server.Hex);
        if (Rows[i].B) ALLOWED(Code, "AppContainer B"); else REFUSED(Code, "AppContainer B");
        Code = RunClient(TokenLow, Exe, "client", Server.Hex);
        if (Rows[i].Low) ALLOWED(Code, "Low integrity"); else REFUSED(Code, "Low integrity");
        Code = RunClient(TokenUntrusted, Exe, "client", Server.Hex);
        if (Rows[i].Untrusted) ALLOWED(Code, "Untrusted integrity"); else REFUSED(Code, "Untrusted integrity");
        Code = RunClient(TokenA, Exe, "pipe", Server.Endpoint);
        ok(Code == Rows[i].Pipe, "%s: the pipe of the endpoint, AppContainer A: got %lu, expected %lu\n", Variant, Code,
           Rows[i].Pipe);
        StopServer(&Server);
    }
}

START_TEST(ComAccessDescriptor)
{
    static const char *Order[] = { "none", "all", "noac", "nolabel", "nolabelnoac", "wdnolabel", "denya", "onlyb", "aconly", "late", "latemedium", "nullfirst" };
    HANDLE TokenA, TokenB, TokenLow, TokenUntrusted;
    char Exe[MAX_PATH], **Argv;
    int Argc, i;

    Argc = winetest_get_mainargs(&Argv);
    if (Argc >= 4 && !strcmp(Argv[2], "server"))
        Server(Argv[3]);
    if (Argc >= 4 && !strcmp(Argv[2], "client"))
        Client(Argv[3]);
    if (Argc >= 4 && !strcmp(Argv[2], "rpc"))
        RpcClient(Argv[3]);
    if (Argc >= 4 && !strcmp(Argv[2], "init"))
        InitCase(Argv[3]);
    if (Argc >= 4 && !strcmp(Argv[2], "pipe"))
        PipeClient(Argv[3]);

    GetModuleFileNameA(NULL, Exe, MAX_PATH);
    TokenA = LowboxToken(PACKAGE_A);
    TokenB = LowboxToken(PACKAGE_B);
    TokenLow = LowToken(SECURITY_MANDATORY_LOW_RID);
    TokenUntrusted = LowToken(SECURITY_MANDATORY_UNTRUSTED_RID);
    if (!TokenA || !TokenB || !TokenLow || !TokenUntrusted)
    {
        skip("cannot make the client tokens (%p %p %p %p)\n", TokenA, TokenB, TokenLow, TokenUntrusted);
        return;
    }

    for (i = 0; i < ARRAYSIZE(Order); i++)
        TestVariant(Exe, Order[i], TokenA, TokenB, TokenLow, TokenUntrusted);
    TestEndpointRows(Exe, TokenA, TokenB, TokenLow, TokenUntrusted);
    TestInitSecurity(Exe);

    CloseHandle(TokenA);
    CloseHandle(TokenB);
    CloseHandle(TokenLow);
    CloseHandle(TokenUntrusted);
}
