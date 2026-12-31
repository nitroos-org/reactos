/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Full pointers work with any referent id, and the memory for them does not depend on the ids
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The functions of the translation table are called directly, then the stubs of full_pointer_ids.idl get requests and
 * replies with chosen ids: two parameters with one id are one pointer, with two ids they are two.
 */

#include <apitest.h>

#include <stdio.h>
#include <windows.h>
#include <psapi.h>
#include <rpc.h>
#include <rpcdcep.h>
#include <rpcndr.h>

#include "full_pointer_ids_c.h"

#define MANY            3000
#define MEMORY_LIMIT    (16 * 1024 * 1024)
#define FIRST_VALUE     0x1234
#define SECOND_VALUE    0x5678

extern LONG g_full_calls, g_full_first, g_full_second;
extern BOOL g_full_same;
extern RPC_IF_HANDLE s_full_pointer_ids_v1_0_s_ifspec;

void __RPC_USER midl_user_free(void __RPC_FAR *Memory);

static const ULONG Ids[] =
{
    1, 2, 511, 512, 513, 1024, 0x20000, 0x100000, 0x10000000, 0x7fffffff, 0x80000000, 0x80000001, 0xfffffffe, 0xffffffff
};

static ULONG ReplyId;   /* 0: the server stub makes the reply */
static BOOL ReplyTwo;   /* the second pointer has an id of its own */

static SIZE_T PeakMemory(void)
{
    PROCESS_MEMORY_COUNTERS Counters = { sizeof(Counters) };

    ok(GetProcessMemoryInfo(GetCurrentProcess(), &Counters, sizeof(Counters)), "no memory counters\n");
    return Counters.PeakPagefileUsage;
}

/* another id than Id, and not 0 */
static ULONG OtherId(ULONG Id)
{
    return Id == 1 ? 2 : Id ^ 1;
}

static ULONG *PutLong(ULONG *Buffer, ULONG Value)
{
    *Buffer++ = Value;
    return Buffer;
}

static void TableRows(ULONG Size)
{
    PFULL_PTR_XLAT_TABLES Tables;
    static BYTE Objects[MANY];
    void *Pointer;
    ULONG i, Id, Other;
    int Ret;

    /* one id in a new table */
    for (i = 0; i < ARRAYSIZE(Ids); i++)
    {
        Tables = NdrFullPointerXlatInit(Size, XLAT_SERVER);
        Pointer = &Tables;
        Ret = NdrFullPointerQueryRefId(Tables, Ids[i], 1, &Pointer);
        ok(Ret == 0 && Pointer == NULL, "id 0x%lx: %d, %p\n", Ids[i], Ret, Pointer);
        NdrFullPointerInsertRefId(Tables, Ids[i], &Objects[0]);
        Ret = NdrFullPointerQueryRefId(Tables, Ids[i], 1, &Pointer);
        ok(Ret == 1 && Pointer == &Objects[0], "id 0x%lx again: %d, %p\n", Ids[i], Ret, Pointer);
        Ret = NdrFullPointerQueryRefId(Tables, OtherId(Ids[i]), 0, &Pointer);
        ok(Ret == 0 && Pointer == NULL, "id 0x%lx, the other: %d, %p\n", Ids[i], Ret, Pointer);

        /* the way back: the known pointer keeps its id, new ones get others */
        Ret = NdrFullPointerQueryPointer(Tables, &Objects[0], 2, &Id);
        ok(Ret == 0 && Id == Ids[i], "id 0x%lx of the pointer: %d, 0x%lx\n", Ids[i], Ret, Id);
        Ret = NdrFullPointerQueryPointer(Tables, &Objects[1], 2, &Id);
        ok(Ret == 0 && Id != 0 && Id != Ids[i], "id 0x%lx, new pointer: %d, 0x%lx\n", Ids[i], Ret, Id);
        Ret = NdrFullPointerQueryPointer(Tables, &Objects[2], 2, &Other);
        ok(Ret == 0 && Other != 0 && Other != Ids[i] && Other != Id, "id 0x%lx, next pointer: %d, 0x%lx\n",
           Ids[i], Ret, Other);
        Ret = NdrFullPointerQueryRefId(Tables, Id, 0, &Pointer);
        ok(Ret == 0 && Pointer == &Objects[1], "id 0x%lx, new id: %d, %p\n", Ids[i], Ret, Pointer);

        Ret = NdrFullPointerFree(Tables, &Objects[0]);
        ok(Ret == 1, "id 0x%lx: free %d\n", Ids[i], Ret);
        Ret = NdrFullPointerFree(Tables, &Objects[0]);
        ok(Ret == 0, "id 0x%lx: free again %d\n", Ids[i], Ret);
        NdrFullPointerXlatFree(Tables);
    }

    /* many ids, far from each other */
    Tables = NdrFullPointerXlatInit(Size, XLAT_SERVER);
    for (i = 0; i < MANY; i++)
        NdrFullPointerInsertRefId(Tables, i * 0x10001 + 1, &Objects[i]);
    for (i = 0; i < MANY; i++)
    {
        Ret = NdrFullPointerQueryRefId(Tables, i * 0x10001 + 1, 1, &Pointer);
        if (Ret != 0 || Pointer != &Objects[i])
            break;
    }
    ok(i == MANY, "many ids: number %lu is wrong\n", i);
    NdrFullPointerXlatFree(Tables);

    /* many pointers, more than the table was made for */
    Tables = NdrFullPointerXlatInit(Size, XLAT_CLIENT);
    for (i = 0; i < MANY; i++)
    {
        Ret = NdrFullPointerQueryPointer(Tables, &Objects[i], 1, &Id);
        if (Ret != 0 || Id != i + 1)
            break;
    }
    ok(i == MANY, "many pointers: number %lu is wrong\n", i);
    for (i = 0; i < MANY; i++)
    {
        Ret = NdrFullPointerQueryRefId(Tables, i + 1, 0, &Pointer);
        if (Ret != 0 || Pointer != &Objects[i])
            break;
    }
    ok(i == MANY, "many pointers: id %lu is wrong\n", i + 1);
    NdrFullPointerXlatFree(Tables);
}

static void WINAPI Dispatch(PRPC_MESSAGE Msg)
{
    ULONG *Buffer;

    if (!ReplyId || (Msg->ProcNum & ~RPC_FLAGS_VALID_BIT) != 1)
    {
        NdrServerCall2(Msg);
        return;
    }
    Msg->BufferLength = 16;
    if (I_RpcGetBuffer(Msg) != RPC_S_OK)
        return;
    Buffer = Msg->Buffer;
    Buffer = PutLong(Buffer, ReplyId);
    Buffer = PutLong(Buffer, FIRST_VALUE);
    Buffer = PutLong(Buffer, ReplyTwo ? OtherId(ReplyId) : ReplyId);
    if (ReplyTwo)
        Buffer = PutLong(Buffer, SECOND_VALUE);
    Msg->BufferLength = (unsigned)((BYTE *)Buffer - (BYTE *)Msg->Buffer);
}

/* a request made here, with the ids of the row */
static RPC_STATUS Request(handle_t Handle, ULONG Op, ULONG FirstId, ULONG SecondId, ULONG Reply[4], ULONG *ReplyLength)
{
    RPC_MESSAGE Msg;
    RPC_STATUS Status;
    ULONG *Buffer;

    ZeroMemory(&Msg, sizeof(Msg));
    Msg.Handle = Handle;
    Msg.RpcInterfaceInformation = full_pointer_ids_v1_0_c_ifspec;
    Msg.DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
    Msg.ProcNum = Op;
    Msg.BufferLength = 16;
    Status = I_RpcGetBuffer(&Msg);
    if (Status != RPC_S_OK)
        return Status;
    Buffer = Msg.Buffer;
    Buffer = PutLong(Buffer, FirstId);
    Buffer = PutLong(Buffer, FIRST_VALUE);
    if (Op == 0)
    {
        Buffer = PutLong(Buffer, SecondId);
        if (SecondId != FirstId)
            Buffer = PutLong(Buffer, SECOND_VALUE);
    }
    Msg.BufferLength = (unsigned)((BYTE *)Buffer - (BYTE *)Msg.Buffer);
    Status = I_RpcSendReceive(&Msg);
    if (Status != RPC_S_OK)
        return Status;
    *ReplyLength = Msg.BufferLength;
    memcpy(Reply, Msg.Buffer, min(Msg.BufferLength, 16));
    I_RpcFreeBuffer(&Msg);
    return Status;
}

static void RequestRows(handle_t Handle)
{
    ULONG Reply[4], Length, i;
    RPC_STATUS Status;
    LONG Calls;

    for (i = 0; i < ARRAYSIZE(Ids); i++)
    {
        Calls = g_full_calls;
        Status = Request(Handle, 0, Ids[i], Ids[i], Reply, &Length);
        ok(Status == RPC_S_OK && g_full_calls == Calls + 1, "id 0x%lx twice: %ld\n", Ids[i], Status);
        ok(g_full_same && g_full_first == FIRST_VALUE, "id 0x%lx twice: same %d, 0x%lx\n",
           Ids[i], g_full_same, g_full_first);

        Status = Request(Handle, 0, Ids[i], OtherId(Ids[i]), Reply, &Length);
        ok(Status == RPC_S_OK && g_full_calls == Calls + 2, "id 0x%lx and another: %ld\n", Ids[i], Status);
        ok(!g_full_same && g_full_first == FIRST_VALUE && g_full_second == SECOND_VALUE,
           "id 0x%lx and another: same %d, 0x%lx, 0x%lx\n", Ids[i], g_full_same, g_full_first, g_full_second);

        /* the server stub chooses an id for its new pointer */
        ZeroMemory(Reply, sizeof(Reply));
        Length = 0;
        Status = Request(Handle, 1, Ids[i], 0, Reply, &Length);
        ok(Status == RPC_S_OK && Length == 12, "id 0x%lx, reply: %ld, %lu bytes\n", Ids[i], Status, Length);
        ok(Reply[0] != 0 && Reply[0] != Ids[i] && Reply[1] == FIRST_VALUE + 1 && Reply[2] == Reply[0],
           "id 0x%lx, reply: 0x%lx, 0x%lx, 0x%lx\n", Ids[i], Reply[0], Reply[1], Reply[2]);
    }
}

static void CallOut(handle_t Handle, ULONG Id, BOOL Two)
{
    FULL_LONG First = NULL, Second = NULL;
    LONG Value = FIRST_VALUE - 1;
    DWORD Code = 0;

    ReplyId = Id;
    ReplyTwo = Two;
    RpcTryExcept
    {
        full_out(Handle, &Value, &First, &Second);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Code = RpcExceptionCode();
    }
    RpcEndExcept
    ReplyId = 0;

    ok(Code == 0, "reply with id 0x%lx: code 0x%lx\n", Id, Code);
    ok(First && *First == FIRST_VALUE, "reply with id 0x%lx: wrong first value\n", Id);
    if (Two)
        ok(Second && Second != First && *Second == SECOND_VALUE, "reply with id 0x%lx: wrong second value\n", Id);
    else
        ok(Second == First, "reply with id 0x%lx: two pointers\n", Id);
    if (Second && Second != First)
        midl_user_free(Second);
    if (First)
        midl_user_free(First);
}

static void StubRows(handle_t Handle)
{
    LONG One = 11, Two = 22;
    ULONG i;

    full_in(Handle, &One, &Two);
    ok(!g_full_same && g_full_first == 11 && g_full_second == 22, "two pointers: same %d, %ld, %ld\n",
       g_full_same, g_full_first, g_full_second);
    full_in(Handle, &One, &One);
    ok(g_full_same && g_full_first == 11, "one pointer twice: same %d, %ld\n", g_full_same, g_full_first);
    full_in(Handle, NULL, &Two);
    ok(!g_full_same && g_full_first == 0 && g_full_second == 22, "NULL first: same %d, %ld, %ld\n",
       g_full_same, g_full_first, g_full_second);
    full_in(Handle, NULL, NULL);
    ok(g_full_same && g_full_first == 0, "NULL twice: same %d, %ld\n", g_full_same, g_full_first);

    CallOut(Handle, 0, FALSE);
    /* id 1 is the one that the client stub gave its own pointer */
    for (i = 1; i < ARRAYSIZE(Ids); i++)
    {
        CallOut(Handle, Ids[i], FALSE);
        if (OtherId(Ids[i]) != 1)
            CallOut(Handle, Ids[i], TRUE);
    }
}

START_TEST(FullPointerIds)
{
    static RPC_DISPATCH_FUNCTION Functions[] = { Dispatch, Dispatch };
    static RPC_DISPATCH_TABLE Table = { 2, Functions };
    static RPC_SERVER_INTERFACE ServerIf;
    char Endpoint[64], String[96];
    handle_t Handle = NULL;
    RPC_STATUS Status;
    SIZE_T Before, After;

    ServerIf = *(RPC_SERVER_INTERFACE *)s_full_pointer_ids_v1_0_s_ifspec;
    ServerIf.DispatchTable = &Table;
    sprintf(Endpoint, "rpcrt4_full_pointer_ids_%lu", GetCurrentProcessId());
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Endpoint, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerRegisterIf(&ServerIf, NULL, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok_eq_hex(Status, RPC_S_OK);
    sprintf(String, "ncalrpc:[%s]", Endpoint);
    Status = RpcBindingFromStringBindingA((RPC_CSTR)String, &Handle);
    ok_eq_hex(Status, RPC_S_OK);

    Before = PeakMemory();
    TableRows(0);
    TableRows(2);
    StubRows(Handle);
    RequestRows(Handle);
    After = PeakMemory();
    ok(After - Before < MEMORY_LIMIT, "the memory of the process grew by %lu KB\n", (ULONG)((After - Before) / 1024));

    RpcBindingFree(&Handle);
    RpcMgmtStopServerListening(NULL);
    RpcServerUnregisterIf(&ServerIf, NULL, FALSE);
}
