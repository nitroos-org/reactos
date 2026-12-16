/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     rpcss: an endpoint map entry belongs to the user who registered it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (kbatch179 H101 group C), interface registered by user A: a different user registering the
 * same interface gets 0, but resolving still gives A's endpoint (20 of 20); a different user unregistering A's binding
 * gets EPT_S_CANT_PERFORM_OP and A's entry stays; A unregistering its own binding gets 0, and 1753 when it is gone; a
 * standard user may register a named pipe binding. The other user is a scratch local account, impersonated around
 * the calls; each call of rpcrt4 to the endpoint mapper opens its own binding, so the mapper sees that user.
 */

#include <apitest.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <lm.h>
#include <rpc.h>
#include <rpcndr.h>
#include <strsafe.h>

#define OTHER_PASSWORD L"Epm-Registrant-2026!x"

static RPC_SERVER_INTERFACE TestIf =
{
    sizeof(RPC_SERVER_INTERFACE),
    {{0x5ec0ac10, 0x4321, 0x1234, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18}}, {1, 0}},
    {{0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}}, {2, 0}},
};

/* A vector of the one binding of this process with the given endpoint */
static BOOL OneBinding(RPC_BINDING_VECTOR *All, const char *Endpoint, RPC_BINDING_VECTOR *One)
{
    RPC_CSTR String, Found;
    ULONG i;
    BOOL Match;

    for (i = 0; i < All->Count; i++)
    {
        if (RpcBindingToStringBindingA(All->BindingH[i], &String) != RPC_S_OK)
            continue;
        Found = NULL;
        Match = RpcStringBindingParseA(String, NULL, NULL, NULL, &Found, NULL) == RPC_S_OK && Found &&
                !_stricmp((char *)Found, Endpoint);
        if (Found)
            RpcStringFreeA(&Found);
        RpcStringFreeA(&String);
        if (Match)
        {
            One->Count = 1;
            One->BindingH[0] = All->BindingH[i];
            return TRUE;
        }
    }
    return FALSE;
}

/* Resolves the interface on Protseq (a partial binding of the W form); the endpoint goes to Endpoint, or "" */
static RPC_STATUS Resolve(const WCHAR *Protseq, char *Endpoint, size_t Size)
{
    RPC_CSTR String = NULL, Found = NULL;
    RPC_WSTR StringW = NULL;
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_STATUS Status;

    Endpoint[0] = 0;
    Status = RpcStringBindingComposeW(NULL, (RPC_WSTR)Protseq, NULL, NULL, NULL, &StringW);
    if (Status != RPC_S_OK)
        return Status;
    Status = RpcBindingFromStringBindingW(StringW, &Binding);
    RpcStringFreeW(&StringW);
    if (Status != RPC_S_OK)
        return Status;
    Status = RpcEpResolveBinding(Binding, (RPC_IF_HANDLE)&TestIf);
    if (Status == RPC_S_OK && RpcBindingToStringBindingA(Binding, &String) == RPC_S_OK)
    {
        if (RpcStringBindingParseA(String, NULL, NULL, NULL, &Found, NULL) == RPC_S_OK && Found)
        {
            StringCchCopyA(Endpoint, Size, (char *)Found);
            RpcStringFreeA(&Found);
        }
        RpcStringFreeA(&String);
    }
    RpcBindingFree(&Binding);
    return Status;
}

static HANDLE LogonOther(PCWSTR Name)
{
    USER_INFO_1 Info;
    DWORD Error = 0;
    HANDLE Token = NULL;
    NET_API_STATUS Status;

    ZeroMemory(&Info, sizeof(Info));
    Info.usri1_name = (PWSTR)Name;
    Info.usri1_password = (PWSTR)OTHER_PASSWORD;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT;
    Status = NetUserAdd(NULL, 1, (PBYTE)&Info, &Error);
    if (Status != NERR_Success)
    {
        skip("NetUserAdd(%ls): %lu\n", Name, Status);
        return NULL;
    }
    if (!LogonUserW((PWSTR)Name, L".", OTHER_PASSWORD, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Token))
    {
        skip("LogonUser(%ls): %lu\n", Name, GetLastError());
        Token = NULL;
    }
    return Token;
}

START_TEST(EpmRegistrant)
{
    char Mine[32], Theirs[32], Pipe[40], Got[64];
    WCHAR Other[32];
    RPC_BINDING_VECTOR *All = NULL;
    RPC_BINDING_VECTOR VecMine, VecTheirs, VecPipe;
    RPC_STATUS Status;
    HANDLE Token;
    BOOL HavePipe;
    ULONG i, Hits;

    StringCchPrintfA(Mine, _countof(Mine), "k18epmA%lu", GetCurrentProcessId());
    StringCchPrintfA(Theirs, _countof(Theirs), "k18epmB%lu", GetCurrentProcessId());
    StringCchPrintfA(Pipe, _countof(Pipe), "\\pipe\\k18epm%lu", GetCurrentProcessId());

    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Mine, NULL);
    ok(Status == RPC_S_OK, "use endpoint %s: %lu\n", Mine, Status);
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Theirs, NULL);
    ok(Status == RPC_S_OK, "use endpoint %s: %lu\n", Theirs, Status);
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Pipe, NULL);
    ok(Status == RPC_S_OK, "use endpoint %s: %lu\n", Pipe, Status);
    Status = RpcServerInqBindings(&All);
    ok(Status == RPC_S_OK, "RpcServerInqBindings: %lu\n", Status);
    if (Status != RPC_S_OK)
        return;
    if (!OneBinding(All, Mine, &VecMine) || !OneBinding(All, Theirs, &VecTheirs))
    {
        skip("the test endpoints are not among the bindings\n");
        RpcBindingVectorFree(&All);
        return;
    }
    HavePipe = OneBinding(All, Pipe, &VecPipe);

    /* the registrant's entry */
    Status = RpcEpRegisterA((RPC_IF_HANDLE)&TestIf, &VecMine, NULL, (RPC_CSTR)"k18 epm registrant");
    ok(Status == RPC_S_OK, "register: %lu\n", Status);
    Status = Resolve(L"ncalrpc", Got, sizeof(Got));
    ok(Status == RPC_S_OK && !_stricmp(Got, Mine), "resolve: %lu, endpoint %s\n", Status, Got);

    StringCchPrintfW(Other, _countof(Other), L"k18epm%lu", GetCurrentProcessId());
    Token = LogonOther(Other);
    if (Token)
    {
        if (ImpersonateLoggedOnUser(Token))
        {
            /* another user cannot remove it */
            Status = RpcEpUnregister((RPC_IF_HANDLE)&TestIf, &VecMine, NULL);
            ok(Status == EPT_S_CANT_PERFORM_OP, "other user: unregister the registrant's binding: %lu\n", Status);

            /* nor displace it: its own registration succeeds, but the registrant's endpoint is still returned */
            Status = RpcEpRegisterA((RPC_IF_HANDLE)&TestIf, &VecTheirs, NULL, (RPC_CSTR)"k18 epm other");
            ok(Status == RPC_S_OK, "other user: register: %lu\n", Status);
            for (i = 0, Hits = 0; i < 20; i++)
            {
                if (Resolve(L"ncalrpc", Got, sizeof(Got)) == RPC_S_OK && !_stricmp(Got, Mine))
                    Hits++;
            }
            ok(Hits == 20, "other user: the registrant's endpoint resolved %lu of 20 times, last %s\n", Hits, Got);

            /* it removes its own entry, once */
            Status = RpcEpUnregister((RPC_IF_HANDLE)&TestIf, &VecTheirs, NULL);
            ok(Status == RPC_S_OK, "other user: unregister its own binding: %lu\n", Status);
            Status = RpcEpUnregister((RPC_IF_HANDLE)&TestIf, &VecTheirs, NULL);
            ok(Status == EPT_S_NOT_REGISTERED, "other user: unregister its own binding again: %lu\n", Status);

            /* a standard user may register a named pipe binding */
            if (HavePipe)
            {
                Status = RpcEpRegisterA((RPC_IF_HANDLE)&TestIf, &VecPipe, NULL, (RPC_CSTR)"k18 epm other pipe");
                ok(Status == RPC_S_OK, "other user: register a named pipe binding: %lu\n", Status);
                Status = RpcEpUnregister((RPC_IF_HANDLE)&TestIf, &VecPipe, NULL);
                ok(Status == RPC_S_OK, "other user: unregister the named pipe binding: %lu\n", Status);
            }
            else
            {
                skip("no named pipe binding\n");
            }
            RevertToSelf();
        }
        else
        {
            ok(0, "ImpersonateLoggedOnUser: %lu\n", GetLastError());
        }
        CloseHandle(Token);
    }
    NetUserDel(NULL, Other);

    /* still the registrant's, which removes it */
    for (i = 0, Hits = 0; i < 20; i++)
    {
        if (Resolve(L"ncalrpc", Got, sizeof(Got)) == RPC_S_OK && !_stricmp(Got, Mine))
            Hits++;
    }
    ok(Hits == 20, "the registrant's endpoint resolved %lu of 20 times, last %s\n", Hits, Got);
    Status = RpcEpUnregister((RPC_IF_HANDLE)&TestIf, &VecMine, NULL);
    ok(Status == RPC_S_OK, "unregister: %lu\n", Status);
    Status = RpcEpUnregister((RPC_IF_HANDLE)&TestIf, &VecMine, NULL);
    ok(Status == EPT_S_NOT_REGISTERED, "unregister again: %lu\n", Status);
    Status = Resolve(L"ncalrpc", Got, sizeof(Got));
    ok(Status == EPT_S_NOT_REGISTERED, "resolve after unregister: %lu, endpoint %s\n", Status, Got);

    RpcBindingVectorFree(&All);
}
