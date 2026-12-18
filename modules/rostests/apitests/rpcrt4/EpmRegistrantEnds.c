/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     rpcss: an endpoint map entry ends with the process that registered it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (measurement rows EP2 and EP5): an interface registered by a process that exits without
 * unregistering is gone about 3 s later, and resolving it gives EPT_S_NOT_REGISTERED. Here a child of this
 * executable registers an ncalrpc endpoint, the parent resolves it while the child lives, then lets the child exit
 * and resolves again (up to 10 s).
 */

#include <apitest.h>
#include <string.h>
#include <stdio.h>
#include <windef.h>
#include <winbase.h>
#include <rpc.h>
#include <rpcndr.h>
#include <strsafe.h>

static RPC_SERVER_INTERFACE TestIf =
{
    sizeof(RPC_SERVER_INTERFACE),
    {{0x5ec0ac10, 0x4321, 0x1234, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x19}}, {1, 0}},
    {{0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}}, {2, 0}},
};

/* Resolves the interface over ncalrpc; the endpoint goes to Endpoint, or "" */
static RPC_STATUS Resolve(char *Endpoint, size_t Size)
{
    RPC_CSTR String = NULL, Found = NULL;
    RPC_WSTR StringW = NULL;
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_STATUS Status;

    Endpoint[0] = 0;
    Status = RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, NULL, NULL, &StringW);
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

/* The child: registers Endpoint, tells the parent, waits for the word to exit and exits without unregistering */
static void Registrant(const char *Endpoint, const char *ReadyName, const char *ExitName)
{
    RPC_BINDING_VECTOR *All = NULL, One;
    RPC_CSTR String, Found;
    HANDLE Ready, Exit;
    ULONG i;
    BOOL Match = FALSE;

    Ready = OpenEventA(EVENT_MODIFY_STATE, FALSE, ReadyName);
    Exit = OpenEventA(SYNCHRONIZE, FALSE, ExitName);
    if (!Ready || !Exit)
        return;
    if (RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Endpoint, NULL) != RPC_S_OK ||
        RpcServerInqBindings(&All) != RPC_S_OK)
        return;
    for (i = 0; i < All->Count && !Match; i++)
    {
        if (RpcBindingToStringBindingA(All->BindingH[i], &String) != RPC_S_OK)
            continue;
        Found = NULL;
        Match = RpcStringBindingParseA(String, NULL, NULL, NULL, &Found, NULL) == RPC_S_OK && Found &&
                !_stricmp((char *)Found, Endpoint);
        if (Match)
        {
            One.Count = 1;
            One.BindingH[0] = All->BindingH[i];
        }
        if (Found)
            RpcStringFreeA(&Found);
        RpcStringFreeA(&String);
    }
    if (Match && RpcEpRegisterA((RPC_IF_HANDLE)&TestIf, &One, NULL, (RPC_CSTR)"epm registrant ends") == RPC_S_OK)
        SetEvent(Ready);
    WaitForSingleObject(Exit, 60000);
    /* no RpcEpUnregister: the process ends with its entry still registered */
}

START_TEST(EpmRegistrantEnds)
{
    char Endpoint[32], ReadyName[48], ExitName[48], Got[64], Path[MAX_PATH], CommandLine[MAX_PATH + 160];
    char **argv;
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    HANDLE Ready, Exit;
    RPC_STATUS Status;
    DWORD Start, Elapsed;
    int argc;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 6 && !strcmp(argv[2], "registrant"))
    {
        Registrant(argv[3], argv[4], argv[5]);
        return;
    }

    StringCchPrintfA(Endpoint, _countof(Endpoint), "epmEndsE%lu", GetCurrentProcessId());
    StringCchPrintfA(ReadyName, _countof(ReadyName), "epmEndsReady%lu", GetCurrentProcessId());
    StringCchPrintfA(ExitName, _countof(ExitName), "epmEndsExit%lu", GetCurrentProcessId());
    Ready = CreateEventA(NULL, TRUE, FALSE, ReadyName);
    Exit = CreateEventA(NULL, TRUE, FALSE, ExitName);
    ok(Ready && Exit, "CreateEvent: %lu\n", GetLastError());
    if (!Ready || !Exit)
        return;

    /* nothing registered for the interface yet */
    Status = Resolve(Got, sizeof(Got));
    ok(Status == EPT_S_NOT_REGISTERED, "resolve before: %lu, endpoint %s\n", Status, Got);

    GetModuleFileNameA(NULL, Path, sizeof(Path));
    StringCchPrintfA(CommandLine, _countof(CommandLine), "\"%s\" EpmRegistrantEnds registrant %s %s %s",
                     Path, Endpoint, ReadyName, ExitName);
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        ok(0, "CreateProcess: %lu\n", GetLastError());
        return;
    }
    ok(WaitForSingleObject(Ready, 30000) == WAIT_OBJECT_0, "the registrant did not register\n");

    /* the entry lives with its registrant */
    Status = Resolve(Got, sizeof(Got));
    ok(Status == RPC_S_OK && !_stricmp(Got, Endpoint), "resolve while the registrant runs: %lu, endpoint %s\n",
       Status, Got);
    Sleep(1000);
    Status = Resolve(Got, sizeof(Got));
    ok(Status == RPC_S_OK && !_stricmp(Got, Endpoint), "resolve again while the registrant runs: %lu, endpoint %s\n",
       Status, Got);

    /* the registrant exits without unregistering: its entry goes */
    SetEvent(Exit);
    ok(WaitForSingleObject(Pi.hProcess, 30000) == WAIT_OBJECT_0, "the registrant did not exit\n");
    Start = GetTickCount();
    do
    {
        Status = Resolve(Got, sizeof(Got));
        if (Status == EPT_S_NOT_REGISTERED)
            break;
        Sleep(250);
    } while ((Elapsed = GetTickCount() - Start) < 10000);
    Elapsed = GetTickCount() - Start;
    ok(Status == EPT_S_NOT_REGISTERED, "resolve after the registrant exited (%lu ms): %lu, endpoint %s\n",
       Elapsed, Status, Got);
    trace("entry gone %lu ms after the registrant exited\n", Elapsed);

    if (Status != EPT_S_NOT_REGISTERED)
    {
        /* do not leave the entry for later tests: a stale entry can be replaced only by its own user */
        RPC_BINDING_HANDLE Binding;
        RPC_BINDING_VECTOR Vec;
        RPC_CSTR String;
        if (RpcStringBindingComposeA(NULL, (RPC_CSTR)"ncalrpc", NULL, (RPC_CSTR)Endpoint, NULL, &String) == RPC_S_OK)
        {
            if (RpcBindingFromStringBindingA(String, &Binding) == RPC_S_OK)
            {
                Vec.Count = 1;
                Vec.BindingH[0] = Binding;
                RpcEpUnregister((RPC_IF_HANDLE)&TestIf, &Vec, NULL);
                RpcBindingFree(&Binding);
            }
            RpcStringFreeA(&String);
        }
    }

    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    CloseHandle(Ready);
    CloseHandle(Exit);
}
