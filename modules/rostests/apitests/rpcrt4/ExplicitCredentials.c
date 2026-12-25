/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls over ncacn_np with explicit credentials, given as a Unicode and as an ANSI identity: a new binding
 *              with the same credentials in other memory shares the connection, a wrong password is refused with
 *              ERROR_ACCESS_DENIED, before the account has a connection and while it has one, also for a request of
 *              many fragments, and the right one is served again after it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <stdio.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>
#include <lmaccess.h>
#include <lmerr.h>

static const RPC_SYNTAX_IDENTIFIER NdrSyntax =
{
    { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
};

static RPC_SERVER_INTERFACE ServerIf;
static RPC_CLIENT_INTERFACE ClientIf;
static RPC_DISPATCH_TABLE DispatchTable;
static CHAR Endpoint[64];
static ULONG RequestLength = 4;

/* the server, in this process */
static volatile LONG Connections;   /* the security callback runs once for each connection of an authenticated caller */
static volatile LONG Served;        /* calls that reached the server */
static WCHAR SeenUser[64];          /* who the server impersonated in the last one */

static RPC_STATUS WINAPI IfCallback(RPC_IF_HANDLE Interface, void *Context)
{
    InterlockedIncrement(&Connections);
    return RPC_S_OK;
}

static void WINAPI Dispatch(PRPC_MESSAGE Message)
{
    DWORD Length = ARRAYSIZE(SeenUser);

    InterlockedIncrement(&Served);
    if (RpcImpersonateClient(Message->Handle) == RPC_S_OK)
    {
        if (!GetUserNameW(SeenUser, &Length))
            SeenUser[0] = 0;
        RpcRevertToSelf();
    }
    Message->BufferLength = sizeof(LONG);
    if (I_RpcGetBuffer(Message) == RPC_S_OK)
        *(LONG *)Message->Buffer = 0;
}

static BOOL StartServer(void)
{
    static RPC_DISPATCH_FUNCTION Function = (RPC_DISPATCH_FUNCTION)Dispatch;
    static const GUID Id = { 0x3d1c7e52, 0x90b4, 0x4c1f, { 0x8a, 0x36, 0x5e, 0x0b, 0x71, 0xd2, 0x4f, 0x98 } };
    RPC_STATUS Status;

    DispatchTable.DispatchTableCount = 1;
    DispatchTable.DispatchTable = &Function;
    ServerIf.Length = sizeof(ServerIf);
    ServerIf.InterfaceId.SyntaxGUID = Id;
    ServerIf.InterfaceId.SyntaxVersion.MajorVersion = 1;
    ServerIf.TransferSyntax = NdrSyntax;
    ServerIf.DispatchTable = &DispatchTable;
    ClientIf.Length = sizeof(ClientIf);
    ClientIf.InterfaceId = ServerIf.InterfaceId;
    ClientIf.TransferSyntax = NdrSyntax;

    sprintf(Endpoint, "\\pipe\\rpcrt4_explicit_%lu", GetCurrentProcessId());
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Endpoint, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerRegisterAuthInfoW(NULL, RPC_C_AUTHN_WINNT, NULL, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerRegisterIf2((RPC_IF_HANDLE)&ServerIf, NULL, NULL, 0, RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1, IfCallback);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok_eq_hex(Status, RPC_S_OK);
    return Status == RPC_S_OK;
}

static BOOL AddUser(PCWSTR Name, PCWSTR Password)
{
    USER_INFO_1 Info;
    NET_API_STATUS Status;

    ZeroMemory(&Info, sizeof(Info));
    Info.usri1_name = (PWSTR)Name;
    Info.usri1_password = (PWSTR)Password;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    Status = NetUserAdd(NULL, 1, (PBYTE)&Info, NULL);
    ok(Status == NERR_Success, "NetUserAdd(%ls) failed: %lu\n", Name, Status);
    return Status == NERR_Success;
}

/* Credentials in memory of their own, which stays as it is until the test ends */
typedef struct
{
    SEC_WINNT_AUTH_IDENTITY_W Wide;
    SEC_WINNT_AUTH_IDENTITY_A Ansi;
    WCHAR User[32], Domain[4], Password[32];
    CHAR UserA[32], DomainA[4], PasswordA[32];
} CREDENTIALS;

static CREDENTIALS *NewCredentials(PCWSTR User, PCWSTR Password)
{
    CREDENTIALS *New = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*New));

    if (!New)
        return NULL;
    lstrcpynW(New->User, User, ARRAYSIZE(New->User));
    lstrcpynW(New->Domain, L".", ARRAYSIZE(New->Domain));
    lstrcpynW(New->Password, Password, ARRAYSIZE(New->Password));
    sprintf(New->UserA, "%ls", New->User);
    sprintf(New->DomainA, "%ls", New->Domain);
    sprintf(New->PasswordA, "%ls", New->Password);

    New->Wide.User = (unsigned short *)New->User;
    New->Wide.UserLength = lstrlenW(New->User);
    New->Wide.Domain = (unsigned short *)New->Domain;
    New->Wide.DomainLength = lstrlenW(New->Domain);
    New->Wide.Password = (unsigned short *)New->Password;
    New->Wide.PasswordLength = lstrlenW(New->Password);
    New->Wide.Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;
    New->Ansi.User = (unsigned char *)New->UserA;
    New->Ansi.UserLength = lstrlenA(New->UserA);
    New->Ansi.Domain = (unsigned char *)New->DomainA;
    New->Ansi.DomainLength = lstrlenA(New->DomainA);
    New->Ansi.Password = (unsigned char *)New->PasswordA;
    New->Ansi.PasswordLength = lstrlenA(New->PasswordA);
    New->Ansi.Flags = SEC_WINNT_AUTH_IDENTITY_ANSI;
    return New;
}

/* One call through a new binding with the credentials. FALSE if the binding does not take them */
static BOOL Call(CREDENTIALS *Credentials, BOOL Ansi, RPC_STATUS *CallStatus)
{
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_CSTR String = NULL;
    RPC_MESSAGE Message;
    RPC_STATUS Status;

    SeenUser[0] = 0;
    Status = RpcStringBindingComposeA(NULL, (RPC_CSTR)"ncacn_np", NULL, (RPC_CSTR)Endpoint, NULL, &String);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcBindingFromStringBindingA(String, &Binding);
    ok_eq_hex(Status, RPC_S_OK);
    RpcStringFreeA(&String);
    if (Ansi)
        Status = RpcBindingSetAuthInfoExA(Binding, NULL, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_WINNT, &Credentials->Ansi, 0, NULL);
    else
        Status = RpcBindingSetAuthInfoExW(Binding, NULL, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_WINNT, &Credentials->Wide, 0, NULL);
    if (Status != RPC_S_OK)
    {
        ok(FALSE, "RpcBindingSetAuthInfoEx: %ld\n", Status);
        RpcBindingFree(&Binding);
        return FALSE;
    }

    ZeroMemory(&Message, sizeof(Message));
    Message.Handle = Binding;
    Message.RpcInterfaceInformation = &ClientIf;
    Message.DataRepresentation = 0x10;
    Message.BufferLength = RequestLength;
    Status = I_RpcGetBuffer(&Message);
    if (Status == RPC_S_OK)
    {
        ZeroMemory(Message.Buffer, RequestLength);
        Status = I_RpcSendReceive(&Message);
        /* the buffer is the caller's only after a call that succeeded */
        if (Status == RPC_S_OK)
            I_RpcFreeBuffer(&Message);
    }
    RpcBindingFree(&Binding);
    *CallStatus = Status;
    return TRUE;
}

/* A call that is served, and as whom. NewConnections: how many it needs, -1 if it does not matter */
static void ExpectServed(PCSTR What, PCWSTR User, PCWSTR Password, BOOL Ansi, LONG NewConnections)
{
    CREDENTIALS *Credentials = NewCredentials(User, Password);
    LONG Before = Connections, CallsBefore = Served;
    RPC_STATUS Status;

    if (!Credentials)
    {
        skip("no memory\n");
        return;
    }
    if (!Call(Credentials, Ansi, &Status))
        return;
    ok(Status == RPC_S_OK, "%s, %s: status %ld\n", What, Ansi ? "ANSI" : "Unicode", Status);
    ok(Served - CallsBefore == 1, "%s, %s: %ld calls reached the server\n", What, Ansi ? "ANSI" : "Unicode", Served - CallsBefore);
    ok(!_wcsicmp(SeenUser, User), "%s, %s: the server saw '%ls', expected '%ls'\n", What, Ansi ? "ANSI" : "Unicode", SeenUser, User);
    if (NewConnections >= 0)
        ok(Connections - Before == NewConnections, "%s, %s: %ld new connections, expected %ld\n", What,
           Ansi ? "ANSI" : "Unicode", Connections - Before, NewConnections);
    /* not freed: no two credentials of this test are ever at the same address */
}

/* A call that is not served. Windows 10 (19045, 32 and 64 bit) answers a wrong password with ERROR_ACCESS_DENIED, whether
 * the process has a connection of the account or not */
static void ExpectRefused(PCSTR What, PCWSTR User, PCWSTR Password, BOOL Ansi)
{
    CREDENTIALS *Credentials = NewCredentials(User, Password);
    LONG CallsBefore = Served;
    RPC_STATUS Status;

    if (!Credentials)
    {
        skip("no memory\n");
        return;
    }
    if (!Call(Credentials, Ansi, &Status))
        return;
    ok(Status != RPC_S_OK, "%s, %s: the call succeeded\n", What, Ansi ? "ANSI" : "Unicode");
    ok(Status == ERROR_ACCESS_DENIED, "%s, %s: status %ld\n", What, Ansi ? "ANSI" : "Unicode", Status);
    ok(Served == CallsBefore, "%s, %s: the server served it as '%ls'\n", What, Ansi ? "ANSI" : "Unicode", SeenUser);
}

static void StopServer(void)
{
    RpcMgmtStopServerListening(NULL);
    RpcServerUnregisterIf((RPC_IF_HANDLE)&ServerIf, NULL, FALSE);
}

START_TEST(ExplicitCredentials)
{
    static const WCHAR Password[] = L"Explicit#First1", Wrong[] = L"Explicit#First2", OtherWrong[] = L"Another#Secret1";
    WCHAR User[21];
    BOOL HaveUser;
    int Ansi;

    _snwprintf(User, ARRAYSIZE(User), L"rpcexpl%lu", GetCurrentProcessId() % 100000);
    HaveUser = AddUser(User, Password);

    if (HaveUser && StartServer())
    {
        ExpectRefused("a wrong password, no connection yet", User, Wrong, FALSE);
        ExpectServed("the account", User, Password, FALSE, 1);
        for (Ansi = 0; Ansi < 2; Ansi++)
        {
            /* the same credentials share the connection, whichever character set they were given in */
            ExpectServed("the account again", User, Password, Ansi, 0);
            ExpectRefused("a wrong password, the account has a connection", User, OtherWrong, Ansi);
            ExpectServed("the account after the wrong password", User, Password, Ansi, 0);
        }

        /* A request that takes many fragments. With a wrong password this call does not return on Windows 10.0.19045
           over ncacn_np (over ncacn_ip_tcp it gives ERROR_ACCESS_DENIED), so it is not made there */
        RequestLength = 60000;
        if (is_reactos())
            ExpectRefused("a wrong password, a long request", User, OtherWrong, FALSE);
        ExpectServed("the account, a long request", User, Password, FALSE, 0);
        RequestLength = 4;
        StopServer();
    }
    else
        skip("no account or no server\n");

    if (HaveUser)
        NetUserDel(NULL, User);
}
