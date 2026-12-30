/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     rpcss: a request to the endpoint map without an object finds the entries without an object, and one
 *              without a tower finds nothing; the map goes on answering
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The requests go to the endpoint map of this computer over ncalrpc. Object and tower of ept_map are full pointers,
 * so both may be absent. What Windows answers without a tower is not recorded (VERIFY ON ORACLE).
 */

#include <apitest.h>
#include <pseh/pseh2.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>
#include "epm_c.h"

#define MAX_TOWERS 4

static RPC_SERVER_INTERFACE WithObject =
{
    sizeof(RPC_SERVER_INTERFACE),
    {{0x5ec0ac10, 0x4321, 0x1234, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2a}}, {1, 0}},
    {{0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}}, {2, 0}},
};

static RPC_SERVER_INTERFACE WithoutObject =
{
    sizeof(RPC_SERVER_INTERFACE),
    {{0x5ec0ac10, 0x4321, 0x1234, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2b}}, {1, 0}},
    {{0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}}, {2, 0}},
};

static GUID ObjectA = {0x5ec0ac10, 0x4321, 0x1234, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01}};
static GUID ObjectB = {0x5ec0ac10, 0x4321, 0x1234, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02}};
static GUID NilObject;

static char Endpoint[32];
static RPC_BINDING_HANDLE Map;

/* Binds to Name over ncalrpc */
static RPC_BINDING_HANDLE Bind(const char *Name)
{
    RPC_CSTR String;
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_STATUS Status;

    Status = RpcStringBindingComposeA(NULL, (RPC_CSTR)"ncalrpc", NULL, (RPC_CSTR)Name, NULL, &String);
    ok(Status == RPC_S_OK, "RpcStringBindingCompose: %ld\n", Status);
    if (Status != RPC_S_OK)
        return NULL;
    Status = RpcBindingFromStringBindingA(String, &Binding);
    ok(Status == RPC_S_OK, "RpcBindingFromStringBinding: %ld\n", Status);
    RpcStringFreeA(&String);
    return Status == RPC_S_OK ? Binding : NULL;
}

/* Asks the map; returns how many towers came back. Each of them must name our endpoint */
static ULONG Ask(int Line, GUID *Object, twr_t *Tower, error_status_t *Result)
{
    twr_t *Towers[MAX_TOWERS] = { NULL };
    ept_lookup_handle_t Lookup = NULL;
    unsigned32 Count = 0, i;
    ULONG Exception = 0;
    char *Found;

    *Result = RPC_S_CALL_FAILED;
    _SEH2_TRY
    {
        ept_map(Map, Object, Tower, &Lookup, MAX_TOWERS, &Count, Towers, Result);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Exception = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok_(__FILE__, Line)(Exception == 0, "ept_map raised 0x%lx\n", Exception);
    if (Exception)
        return ~0;
    for (i = 0; i < Count; i++)
    {
        Found = NULL;
        ok_(__FILE__, Line)(TowerExplode(Towers[i], NULL, NULL, NULL, &Found, NULL) == RPC_S_OK && Found &&
                            !_stricmp(Found, Endpoint), "tower %lu: endpoint %s\n", i, Found ? Found : "(none)");
        I_RpcFree(Found);
        I_RpcFree(Towers[i]);
    }
    return Count;
}

/* Adds or removes the entries of WithObject for both objects in one request */
static error_status_t Change(BOOL Add, twr_t *Tower)
{
    ept_entry_t Entries[2];
    error_status_t Result = RPC_S_CALL_FAILED;

    memset(Entries, 0, sizeof(Entries));
    Entries[0].object = ObjectA;
    Entries[0].tower = Tower;
    strcpy((char *)Entries[0].annotation, "epm no object A");
    Entries[1].object = ObjectB;
    Entries[1].tower = Tower;
    strcpy((char *)Entries[1].annotation, "epm no object B");
    _SEH2_TRY
    {
        if (Add)
            ept_insert(Map, 2, Entries, TRUE, &Result);
        else
            ept_delete(Map, 2, Entries, &Result);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Result = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    return Result;
}

static DWORD WINAPI RegisterThread(void *Param)
{
    RPC_BINDING_VECTOR Vector = { 1, { Param } };

    return RpcEpRegisterA((RPC_IF_HANDLE)&WithoutObject, &Vector, NULL, (RPC_CSTR)"epm no object");
}

/* Another thread registers an interface; the map must answer it */
static BOOL RegisterFromThread(int Line, RPC_BINDING_HANDLE Server)
{
    HANDLE Thread = CreateThread(NULL, 0, RegisterThread, Server, 0, NULL);
    DWORD Wait, Code = ~0;

    if (!Thread)
        return FALSE;
    Wait = WaitForSingleObject(Thread, 15000);
    ok_(__FILE__, Line)(Wait == WAIT_OBJECT_0, "RpcEpRegister does not return\n");
    if (Wait == WAIT_OBJECT_0)
    {
        GetExitCodeThread(Thread, &Code);
        ok_(__FILE__, Line)(Code == RPC_S_OK, "RpcEpRegister: %lu\n", Code);
    }
    CloseHandle(Thread);
    return Wait == WAIT_OBJECT_0;
}

START_TEST(EpmNoObject)
{
    twr_t *Tower = NULL, *NilTower = NULL, *Pattern = NULL;
    RPC_BINDING_VECTOR Vector = { 1 };
    RPC_BINDING_HANDLE Server;
    error_status_t Result;
    RPC_STATUS Status;
    ULONG Count;

    sprintf(Endpoint, "epmNoObject%lu", GetCurrentProcessId());
    Map = Bind("epmapper");
    Server = Bind(Endpoint);
    if (!Map || !Server)
        return;
    Vector.BindingH[0] = Server;

    Status = TowerConstruct(&WithObject.InterfaceId, &WithObject.TransferSyntax, "ncalrpc", Endpoint, NULL, &Tower);
    ok(Status == RPC_S_OK, "TowerConstruct: %ld\n", Status);
    if (Status == RPC_S_OK)
        Status = TowerConstruct(&WithoutObject.InterfaceId, &WithoutObject.TransferSyntax, "ncalrpc", "", NULL,
                                &Pattern);
    ok(Status == RPC_S_OK, "TowerConstruct: %ld\n", Status);
    if (Status != RPC_S_OK)
        return;

    /* an interface that is registered only for two objects */
    Result = Change(TRUE, Tower);
    ok(Result == RPC_S_OK, "ept_insert: %lu\n", Result);
    Count = Ask(__LINE__, &ObjectA, Tower, &Result);
    ok(Count == 1 && Result == RPC_S_OK, "object A: %lu towers, status %lu\n", Count, Result);
    Count = Ask(__LINE__, &ObjectB, Tower, &Result);
    ok(Count == 1 && Result == RPC_S_OK, "object B: %lu towers, status %lu\n", Count, Result);

    /* is not found without an object, nor with the nil object */
    Count = Ask(__LINE__, NULL, Tower, &Result);
    ok(Count == 0 && (Result == RPC_S_OK || Result == EPT_S_NOT_REGISTERED), "no object: %lu towers, status %lu\n",
       Count, Result);
    Count = Ask(__LINE__, &NilObject, Tower, &Result);
    ok(Count == 0 && (Result == RPC_S_OK || Result == EPT_S_NOT_REGISTERED), "nil object: %lu towers, status %lu\n",
       Count, Result);

    /* the map answers other threads, and an entry without an object is found without one */
    if (!RegisterFromThread(__LINE__, Server))
        return;
    Count = Ask(__LINE__, NULL, Pattern, &Result);
    ok(Count == 1 && Result == RPC_S_OK, "no object: %lu towers, status %lu\n", Count, Result);
    Count = Ask(__LINE__, &NilObject, Pattern, &Result);
    ok(Count == 1 && Result == RPC_S_OK, "nil object: %lu towers, status %lu\n", Count, Result);
    Count = Ask(__LINE__, &ObjectA, Pattern, &Result);
    ok(Count == 0, "object A: %lu towers, status %lu\n", Count, Result);

    /* no tower: nothing is found */
    Count = Ask(__LINE__, NULL, NilTower, &Result);
    ok(Count == 0 && Result != RPC_S_OK, "no tower: %lu towers, status %lu\n", Count, Result);
    Count = Ask(__LINE__, &ObjectA, NilTower, &Result);
    ok(Count == 0 && Result != RPC_S_OK, "no tower: %lu towers, status %lu\n", Count, Result);
    if (!RegisterFromThread(__LINE__, Server))
        return;
    Count = Ask(__LINE__, NULL, Pattern, &Result);
    ok(Count == 1 && Result == RPC_S_OK, "registered again: %lu towers, status %lu\n", Count, Result);

    /* everything is removed; a second removal finds nothing */
    Status = RpcEpUnregister((RPC_IF_HANDLE)&WithoutObject, &Vector, NULL);
    ok(Status == RPC_S_OK, "RpcEpUnregister: %ld\n", Status);
    Count = Ask(__LINE__, NULL, Pattern, &Result);
    ok(Count == 0, "after the removal: %lu towers, status %lu\n", Count, Result);
    Result = Change(FALSE, Tower);
    ok(Result == RPC_S_OK, "ept_delete: %lu\n", Result);
    Count = Ask(__LINE__, &ObjectA, Tower, &Result);
    ok(Count == 0, "object A after the removal: %lu towers\n", Count);
    Count = Ask(__LINE__, &ObjectB, Tower, &Result);
    ok(Count == 0, "object B after the removal: %lu towers\n", Count);
    Result = Change(FALSE, Tower);
    ok(Result == EPT_S_NOT_REGISTERED, "second ept_delete: %lu\n", Result);

    I_RpcFree(Tower);
    I_RpcFree(Pattern);
    RpcBindingFree(&Server);
    RpcBindingFree(&Map);
}
