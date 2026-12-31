/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A reply does not put more elements into a buffer of the caller than the caller stated
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The client uses the stubs of reply_counts.idl; the server routine writes its replies itself, with the number of
 * elements of the row. The buffer of the caller ends at a page that cannot be accessed. As many elements as stated, or
 * fewer, arrive; with more the call raises RPC_X_BAD_STUB_DATA and the buffer is as it was. An array that the stub
 * allocates has the size that came.
 *
 * A reply may bring another arm of a union than the one the caller filled. What the caller had there is then not taken for
 * a pointer of the new arm: the stub allocates what that points to.
 */

#include <apitest.h>

#include <stdio.h>
#include <windows.h>
#include <rpc.h>
#include <rpcdcep.h>

#include "reply_counts_c.h"

#define FILLER      0xcc
#define STATED      24
#define GUARD_SIZE  0x1000

enum { OP_BYTES, OP_VARYING, OP_SIZE_FIRST, OP_SIZE_LAST, OP_STRING, OP_STRUCT, OP_COMPLEX, OP_ITEMS, OP_ALLOCATED,
       OP_CHOICE, OP_UNION, OP_TAGGED, OP_COUNT };

static const char * const Names[OP_COUNT] =
{
    "bytes", "varying", "size first", "size last", "string", "structure", "complex structure", "items", "allocated",
    "union in a structure", "union", "union with its discriminant"
};

static ULONG ReplyCount;    /* elements in the reply */
static LONG ReplyKind;      /* the arm in the reply */

void __RPC_FAR * __RPC_USER midl_user_allocate(SIZE_T Size);
void __RPC_USER midl_user_free(void __RPC_FAR *Memory);

static BYTE *PutLong(BYTE *Buffer, ULONG Value)
{
    *(ULONG *)Buffer = Value;
    return Buffer + 4;
}

static BYTE *PutBytes(BYTE *Buffer, ULONG Count)
{
    ULONG i;

    for (i = 0; i < Count; i++)
        *Buffer++ = (BYTE)(i + 1);
    while (Count++ & 3)
        *Buffer++ = 0;
    return Buffer;
}

static void WINAPI Dispatch(PRPC_MESSAGE Msg)
{
    ULONG Op = Msg->ProcNum & ~RPC_FLAGS_VALID_BIT, i;
    BYTE *Buffer;

    Msg->BufferLength = 64 + ReplyCount * 8;
    if (I_RpcGetBuffer(Msg) != RPC_S_OK)
        return;
    Buffer = Msg->Buffer;
    switch (Op)
    {
        case OP_BYTES:
            Buffer = PutLong(Buffer, ReplyCount);
            Buffer = PutBytes(Buffer, ReplyCount);
            break;
        case OP_VARYING:
            Buffer = PutLong(Buffer, max(ReplyCount, STATED));
            Buffer = PutLong(Buffer, 0);
            Buffer = PutLong(Buffer, ReplyCount);
            for (i = 0; i < ReplyCount; i++)
                Buffer = PutLong(Buffer, i + 1);
            Buffer = PutLong(Buffer, ReplyCount);
            break;
        case OP_SIZE_FIRST:
            Buffer = PutLong(Buffer, ReplyCount);
            Buffer = PutLong(Buffer, ReplyCount);
            Buffer = PutBytes(Buffer, ReplyCount);
            break;
        case OP_SIZE_LAST:
            Buffer = PutLong(Buffer, ReplyCount);
            Buffer = PutBytes(Buffer, ReplyCount);
            Buffer = PutLong(Buffer, ReplyCount);
            break;
        case OP_STRING:
            Buffer = PutLong(Buffer, max(ReplyCount, STATED));
            Buffer = PutLong(Buffer, 0);
            Buffer = PutLong(Buffer, ReplyCount);
            for (i = 0; i < ReplyCount; i++, Buffer += 2)
                *(WCHAR *)Buffer = i + 1 < ReplyCount ? L'a' : 0;
            break;
        case OP_STRUCT:
            Buffer = PutLong(Buffer, ReplyCount);
            Buffer = PutLong(Buffer, 0x20000);
            Buffer = PutLong(Buffer, ReplyCount);
            Buffer = PutBytes(Buffer, ReplyCount);
            break;
        case OP_COMPLEX:
            Buffer = PutLong(Buffer, ReplyCount);
            Buffer = PutLong(Buffer, KIND_TWO);     /* two bytes and their padding */
            Buffer = PutLong(Buffer, 0x20000);
            Buffer = PutLong(Buffer, ReplyCount);
            Buffer = PutBytes(Buffer, ReplyCount);
            break;
        case OP_ITEMS:
            Buffer = PutLong(Buffer, ReplyCount);
            for (i = 0; i < ReplyCount; i++)
            {
                Buffer = PutLong(Buffer, i + 1);
                Buffer = PutLong(Buffer, KIND_ONE);
            }
            break;
        case OP_ALLOCATED:
            Buffer = PutLong(Buffer, ReplyCount);
            Buffer = PutLong(Buffer, 0x20000);
            Buffer = PutLong(Buffer, ReplyCount);
            Buffer = PutBytes(Buffer, ReplyCount);
            break;
        case OP_CHOICE:
        case OP_UNION:
            Buffer = PutLong(Buffer, ReplyKind);
            /* fall through */
        case OP_TAGGED:
            Buffer = PutLong(Buffer, ReplyKind);
            Buffer = PutLong(Buffer, ReplyKind == 1 ? 1001 : 0x20000);
            if (ReplyKind == 2)
            {
                Buffer = PutLong(Buffer, 1002);
                Buffer = PutLong(Buffer, 1003);
            }
            break;
    }
    Msg->BufferLength = (unsigned)(Buffer - (BYTE *)Msg->Buffer);
}

static ULONG ElementSize(ULONG Op)
{
    switch (Op)
    {
        case OP_VARYING:    return sizeof(LONG);
        case OP_STRING:     return sizeof(WCHAR);
        case OP_ITEMS:      return sizeof(REPLY_ITEM);
        default:            return 1;
    }
}

/* did the first Count elements arrive? */
static BOOL Arrived(ULONG Op, const BYTE *Data, ULONG Count)
{
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        BOOL Good;

        switch (Op)
        {
            case OP_VARYING:
                Good = ((const LONG *)Data)[i] == (LONG)i + 1;
                break;
            case OP_STRING:
                Good = ((const WCHAR *)Data)[i] == (i + 1 < Count ? L'a' : 0);
                break;
            case OP_ITEMS:
                Good = ((const REPLY_ITEM *)Data)[i].Value == (LONG)i + 1 &&
                       ((const REPLY_ITEM *)Data)[i].Kind == KIND_ONE;
                break;
            default:
                Good = Data[i] == (BYTE)(i + 1);
                break;
        }
        if (!Good)
            return FALSE;
    }
    return TRUE;
}

static BOOL IsFiller(const BYTE *Data, ULONG Length)
{
    ULONG i;

    for (i = 0; i < Length; i++)
        if (Data[i] != FILLER)
            return FALSE;
    return TRUE;
}

static void Row(handle_t Handle, BYTE *Guard, ULONG Op, ULONG Count)
{
    ULONG Length = STATED * ElementSize(Op), Got = 0xdeadbeef, Size = STATED;
    BYTE *Data = Guard - Length;
    REPLY_BUFFER Buffer = { STATED, Data };
    REPLY_COMPLEX Complex = { STATED, KIND_ONE, Data };
    DWORD Code = 0;

    memset(Guard - GUARD_SIZE, FILLER, GUARD_SIZE);
    ReplyCount = Count;
    RpcTryExcept
    {
        switch (Op)
        {
            case OP_BYTES:      reply_bytes(Handle, STATED, Data); break;
            case OP_VARYING:    reply_varying(Handle, STATED, (LONG *)Data, &Got); break;
            case OP_SIZE_FIRST: reply_size_first(Handle, &Size, Data); break;
            case OP_SIZE_LAST:  reply_size_last(Handle, Data, &Size); break;
            case OP_STRING:     reply_string(Handle, STATED, (WCHAR *)Data); break;
            case OP_STRUCT:     reply_struct(Handle, &Buffer); break;
            case OP_COMPLEX:    reply_complex(Handle, &Complex); break;
            case OP_ITEMS:      reply_items(Handle, STATED, (REPLY_ITEM *)Data); break;
        }
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Code = RpcExceptionCode();
    }
    RpcEndExcept

    if (Count > STATED)
    {
        ok(Code == RPC_X_BAD_STUB_DATA, "%s, %lu elements for %u: code 0x%lx\n", Names[Op], Count, STATED, Code);
        ok(IsFiller(Data, Length), "%s, %lu elements for %u: the buffer was written\n", Names[Op], Count, STATED);
        return;
    }
    ok(Code == 0, "%s, %lu elements for %u: code 0x%lx\n", Names[Op], Count, STATED, Code);
    ok(Arrived(Op, Data, Count), "%s, %lu elements for %u: wrong data\n", Names[Op], Count, STATED);
    ok(IsFiller(Data + Count * ElementSize(Op), Length - Count * ElementSize(Op)),
       "%s, %lu elements for %u: the rest of the buffer was written\n", Names[Op], Count, STATED);
    switch (Op)
    {
        case OP_VARYING:
            ok_eq_ulong(Got, Count);
            break;
        case OP_SIZE_FIRST:
        case OP_SIZE_LAST:
            ok_eq_ulong(Size, Count);
            break;
        case OP_STRUCT:
            ok_eq_ulong(Buffer.Size, Count);
            ok_eq_pointer(Buffer.Data, Data);
            break;
        case OP_COMPLEX:
            ok_eq_ulong(Complex.Size, Count);
            ok_eq_ulong((ULONG)Complex.Kind, (ULONG)KIND_TWO);
            ok_eq_pointer(Complex.Data, Data);
            break;
    }
}

static void AllocatedRow(handle_t Handle, ULONG Count)
{
    BYTE *Data = NULL;
    ULONG Got = 0;
    DWORD Code = 0;

    ReplyCount = Count;
    RpcTryExcept
    {
        reply_allocated(Handle, &Got, &Data);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Code = RpcExceptionCode();
    }
    RpcEndExcept
    ok(Code == 0, "allocated, %lu elements: code 0x%lx\n", Count, Code);
    ok_eq_ulong(Got, Count);
    ok(Data != NULL && Arrived(OP_ALLOCATED, Data, Count), "allocated, %lu elements: wrong data\n", Count);
    if (Data)
        midl_user_free(Data);
}

/* the caller fills the arm Kind of a union, the reply brings the arm NewKind */
static void UnionRow(handle_t Handle, ULONG Op, LONG Kind, LONG NewKind)
{
    REPLY_BLOCK Block = { 1, 2 };
    REPLY_CHOICE Choice;
    REPLY_TAGGED Tagged;
    REPLY_ARM Arm;
    LONG GotKind = Kind;
    DWORD Code = 0;

    memset(&Arm, FILLER, sizeof(Arm));
    if (Kind == 1)
        Arm.Value = 16;
    else
        Arm.Block = &Block;
    memset(&Choice, FILLER, sizeof(Choice));
    Choice.Kind = Kind;
    Choice.Arm = Arm;
    memset(&Tagged, FILLER, sizeof(Tagged));
    Tagged.Kind = Kind;
    memcpy(&Tagged.Arm, &Arm, sizeof(Arm));

    ReplyCount = 0;
    ReplyKind = NewKind;
    RpcTryExcept
    {
        switch (Op)
        {
            case OP_CHOICE: reply_choice(Handle, &Choice); break;
            case OP_UNION:  reply_union(Handle, &GotKind, &Arm); break;
            case OP_TAGGED: reply_tagged(Handle, &Tagged); break;
        }
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Code = RpcExceptionCode();
    }
    RpcEndExcept
    ok(Code == 0, "%s, arm %ld for %ld: code 0x%lx\n", Names[Op], NewKind, Kind, Code);
    if (Code)
        return;

    if (Op == OP_CHOICE)
    {
        GotKind = Choice.Kind;
        Arm = Choice.Arm;
    }
    else if (Op == OP_TAGGED)
    {
        GotKind = Tagged.Kind;
        memcpy(&Arm, &Tagged.Arm, sizeof(Arm));
    }
    ok(GotKind == NewKind, "%s, arm %ld for %ld: arm %ld came\n", Names[Op], NewKind, Kind, GotKind);
    if (NewKind == 1)
    {
        ok(Arm.Value == 1001, "%s, arm %ld for %ld: value %ld\n", Names[Op], NewKind, Kind, Arm.Value);
        ok(Block.First == 1 && Block.Second == 2, "%s, arm %ld for %ld: the block was written\n", Names[Op], NewKind, Kind);
        return;
    }
    ok(Arm.Block != NULL, "%s, arm %ld for %ld: no block\n", Names[Op], NewKind, Kind);
    if (!Arm.Block)
        return;
    ok(Arm.Block->First == 1002 && Arm.Block->Second == 1003, "%s, arm %ld for %ld: block %ld %ld\n", Names[Op], NewKind,
       Kind, Arm.Block->First, Arm.Block->Second);
    /* the block of the caller is used when there is one */
    if (Kind == 2)
        ok_eq_pointer(Arm.Block, &Block);
    else
        midl_user_free(Arm.Block);
}

START_TEST(ReplyCounts)
{
    static const RPC_SYNTAX_IDENTIFIER NdrSyntax =
    {
        { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 }
    };
    static const ULONG Counts[] = { 1, STATED - 1, STATED, STATED + 1, STATED + 8, 4 * STATED, 5000 };
    static RPC_DISPATCH_FUNCTION Functions[OP_COUNT];
    static RPC_DISPATCH_TABLE Table = { OP_COUNT, Functions };
    static RPC_SERVER_INTERFACE ServerIf;
    char Endpoint[64], String[96];
    handle_t Handle = NULL;
    RPC_STATUS Status;
    BYTE *Memory;
    DWORD Old;
    ULONG Op, i;

    for (Op = 0; Op < OP_COUNT; Op++)
        Functions[Op] = (RPC_DISPATCH_FUNCTION)Dispatch;
    ServerIf.Length = sizeof(ServerIf);
    ServerIf.InterfaceId = ((RPC_CLIENT_INTERFACE *)reply_counts_v1_0_c_ifspec)->InterfaceId;
    ServerIf.TransferSyntax = NdrSyntax;
    ServerIf.DispatchTable = &Table;

    sprintf(Endpoint, "rpcrt4_reply_counts_%lu", GetCurrentProcessId());
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)Endpoint, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerRegisterIf(&ServerIf, NULL, NULL);
    ok_eq_hex(Status, RPC_S_OK);
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok_eq_hex(Status, RPC_S_OK);
    sprintf(String, "ncalrpc:[%s]", Endpoint);
    Status = RpcBindingFromStringBindingA((RPC_CSTR)String, &Handle);
    ok_eq_hex(Status, RPC_S_OK);

    Memory = VirtualAlloc(NULL, 2 * GUARD_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok(Memory && VirtualProtect(Memory + GUARD_SIZE, GUARD_SIZE, PAGE_NOACCESS, &Old), "no guard page\n");

    for (Op = 0; Op < OP_ALLOCATED; Op++)
        for (i = 0; i < ARRAYSIZE(Counts); i++)
            Row(Handle, Memory + GUARD_SIZE, Op, Counts[i]);
    for (i = 0; i < ARRAYSIZE(Counts); i++)
        AllocatedRow(Handle, Counts[i]);
    for (Op = OP_CHOICE; Op <= OP_TAGGED; Op++)
        for (i = 0; i < 4; i++)
            UnionRow(Handle, Op, 1 + i / 2, 1 + i % 2);

    VirtualFree(Memory, 0, MEM_RELEASE);
    RpcBindingFree(&Handle);
    RpcMgmtStopServerListening(NULL);
    RpcServerUnregisterIf(&ServerIf, NULL, FALSE);
}
