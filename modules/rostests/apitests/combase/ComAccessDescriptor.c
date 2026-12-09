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
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <sddl.h>
#include <stdio.h>

typedef LONG (NTAPI *PFN_NtCreateLowBoxToken)(PHANDLE, HANDLE, ACCESS_MASK, PVOID, PSID, ULONG, PVOID, ULONG, HANDLE *);

#define PACKAGE_A   "S-1-15-2-1201-2302-3403-4504-5605-6706-7807"
#define PACKAGE_B   "S-1-15-2-1202-2303-3404-4505-5606-6707-7808"
#define CHILD_WAIT  30000
#define BLOCKED     0xffffffff

/* COM_RIGHTS_EXECUTE | COM_RIGHTS_EXECUTE_LOCAL = CC DC in SDDL */
static const struct { const char *name; const char *dacl; } Variants[] =
{
    { "all",     "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)S:(ML;;NX;;;LW)" },
    { "noac",    "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)S:(ML;;NX;;;LW)" },
    { "nolabel", "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)" },
    { "denya",   "D:(D;;CCDC;;;" PACKAGE_A ")(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;AC)S:(ML;;NX;;;LW)" },
    { "onlyb",   "D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)(A;;CCDC;;;" PACKAGE_B ")S:(ML;;NX;;;LW)" },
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

/* The server: CoInitializeSecurity with the variant's descriptor ("none": no call), a stream object marshaled for any
   number of other processes, its marshal data as hex on stdout; it lives until its stdin is closed */
static void Server(const char *Variant)
{
    char Sddl[1024], *User = NULL, Buffer[16];
    PSECURITY_DESCRIPTOR Sd = NULL;
    IStream *Object = NULL, *Out = NULL;
    LARGE_INTEGER Zero = { { 0 } };
    ULARGE_INTEGER Size;
    BYTE *Data;
    HGLOBAL Global;
    DWORD Read, i;
    HRESULT hr = S_OK;
    BOOL Late;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(CreateStreamOnHGlobal(NULL, TRUE, &Object)) || FAILED(CreateStreamOnHGlobal(NULL, TRUE, &Out)))
        ExitProcess(0xe1);
    /* "late": the descriptor of "all", given only after the first marshal (the endpoint is the default one then) */
    Late = !strcmp(Variant, "late");
    if (Late)
    {
        hr = CoMarshalInterface(Out, &IID_IStream, (IUnknown *)Object, MSHCTX_LOCAL, NULL, MSHLFLAGS_TABLESTRONG);
        if (FAILED(hr))
            ExitProcess(hr);
    }
    for (i = 0; i < ARRAYSIZE(Variants); i++)
    {
        if (strcmp(Late ? "all" : Variant, Variants[i].name) || !UserSid(&User))
            continue;
        sprintf(Sddl, "O:%sG:%s", User, User);
        sprintf(Sddl + strlen(Sddl), Variants[i].dacl, User);
        LocalFree(User);
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(Sddl, SDDL_REVISION_1, &Sd, NULL))
            ExitProcess(0x5d);
        hr = CoInitializeSecurity(Sd, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IDENTIFY, NULL, EOAC_NONE,
                                  NULL);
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
    fflush(stdout);
    GlobalUnlock(Global);

    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), Buffer, sizeof(Buffer), &Read, NULL) && Read)
        ;
    IStream_Seek(Out, Zero, STREAM_SEEK_SET, NULL);
    CoReleaseMarshalData(Out);
    ExitProcess(0);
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

/* Runs "Exe ComAccessDescriptor client Hex" with Token (NULL: this program's token); its exit code, BLOCKED if it had
   not ended after CHILD_WAIT ms */
static DWORD RunClient(HANDLE Token, const char *Exe, const char *Hex)
{
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    char *CommandLine = malloc(strlen(Exe) + strlen(Hex) + 64);
    DWORD Code = BLOCKED;
    BOOL Started;

    sprintf(CommandLine, "\"%s\" ComAccessDescriptor client %s", Exe, Hex);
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
};

static BOOL StartServer(struct server *Server, const char *Exe, const char *Variant)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    STARTUPINFOA Si = { sizeof(Si) };
    HANDLE OutRead, OutWrite, InRead;
    char CommandLine[MAX_PATH + 64];
    DWORD Len = 0, Read;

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
    CloseHandle(OutRead);
    return Len > 0;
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

    Code = RunClient(NULL, Exe, Server.Hex);
    ALLOWED(Code, "a client with the same token");

    Code = RunClient(TokenA, Exe, Server.Hex);
    if (!strcmp(Variant, "all"))
        ALLOWED(Code, "AppContainer A");
    else
        REFUSED(Code, "AppContainer A");

    Code = RunClient(TokenB, Exe, Server.Hex);
    if (!strcmp(Variant, "all") || !strcmp(Variant, "denya") || !strcmp(Variant, "onlyb"))
        ALLOWED(Code, "AppContainer B");
    else
        REFUSED(Code, "AppContainer B");

    /* Without a descriptor the endpoint is the default ncalrpc one, whose label is Untrusted: a Low client reaches the
       server (unchanged); a descriptor without a label leaves its endpoint at Medium */
    Code = RunClient(TokenLow, Exe, Server.Hex);
    if (!strcmp(Variant, "nolabel"))
        REFUSED(Code, "Low integrity");
    else
        ALLOWED(Code, "Low integrity");

    /* Below the label of the descriptor (Low, or the implicit Medium): refused, also by the call itself where the endpoint
       is the default one ("late"); without a descriptor the default endpoint admits it (unchanged) */
    Code = RunClient(TokenUntrusted, Exe, Server.Hex);
    if (!strcmp(Variant, "none"))
        ALLOWED(Code, "Untrusted integrity");
    else
        REFUSED(Code, "Untrusted integrity");

    StopServer(&Server);
}

START_TEST(ComAccessDescriptor)
{
    static const char *Order[] = { "none", "all", "noac", "nolabel", "denya", "onlyb", "late" };
    HANDLE TokenA, TokenB, TokenLow, TokenUntrusted;
    char Exe[MAX_PATH], **Argv;
    int Argc, i;

    Argc = winetest_get_mainargs(&Argv);
    if (Argc >= 4 && !strcmp(Argv[2], "server"))
        Server(Argv[3]);
    if (Argc >= 4 && !strcmp(Argv[2], "client"))
        Client(Argv[3]);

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

    CloseHandle(TokenA);
    CloseHandle(TokenB);
    CloseHandle(TokenLow);
    CloseHandle(TokenUntrusted);
}
