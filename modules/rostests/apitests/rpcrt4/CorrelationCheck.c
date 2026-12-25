/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A server receives counts and union discriminants that belong to other data of the call (size_is,
 *              length_is, switch_is: a structure field, a parameter before or after the array, a constant). Requests
 *              whose counts agree with that data reach the server routine with the data the client sent, through the
 *              client stubs and as hand-built requests; a request that states more data than the message holds is
 *              refused with RPC_X_BAD_STUB_DATA and the routine does not run.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The server lives in this process (corr_check_srv.c), over ncalrpc. The rows run again under page heap, so the
 * receive buffers and the unmarshalled data end at a guard page.
 */

#include <apitest.h>

#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <rpc.h>

#include "corr_check_c.h"
#include "pageheap.inc"

RPC_STATUS corr_check_server_start(const char *endpoint);
void corr_check_server_stop(void);
extern LONG g_corr_calls, g_corr_read_data;

/* operation numbers, in the order of corr_check.idl */
enum
{
    OP_STRING, OP_PARAM, OP_LATE, OP_CONST, OP_LATE_FIELD, OP_UNION, OP_STRINGS
};

/* A request in NDR (little endian, 4-byte pointers on the wire), built field by field */
typedef struct
{
    BYTE Data[512];
    ULONG Length;
} CORR_REQUEST;

void CorrPut(CORR_REQUEST *Request, const void *Data, ULONG Size, ULONG Align)
{
    while (Request->Length % Align)
        Request->Data[Request->Length++] = 0;
    if (Request->Length + Size <= sizeof(Request->Data))
        memcpy(Request->Data + Request->Length, Data, Size);
    Request->Length += Size;
}

void CorrPutUlong(CORR_REQUEST *Request, ULONG Value)
{
    CorrPut(Request, &Value, 4, 4);
}

void CorrPutUshort(CORR_REQUEST *Request, USHORT Value)
{
    CorrPut(Request, &Value, 2, 2);
}

/* the fixed part of a counted string as received (a referent id stands for the buffer pointer) */
void CorrPutStringHeader(CORR_REQUEST *Request, USHORT Length, USHORT MaximumLength)
{
    CorrPutUshort(Request, Length);
    CorrPutUshort(Request, MaximumLength);
    CorrPutUlong(Request, 0x00020000);
}

/* the buffer of a counted string: conformance, offset, variance, then Count characters */
void CorrPutStringData(CORR_REQUEST *Request, ULONG MaxCount, ULONG ActualCount, ULONG Count)
{
    ULONG i;

    CorrPutUlong(Request, MaxCount);
    CorrPutUlong(Request, 0);
    CorrPutUlong(Request, ActualCount);
    for (i = 0; i < Count; i++)
        CorrPutUshort(Request, (USHORT)('a' + i % 26));
}

/* Sends Request for operation ProcNum. Returns the call's status: the server's fault, or RPC_S_OK and *Result the
 * value the routine returned */
RPC_STATUS CorrRawCall(RPC_BINDING_HANDLE Binding, ULONG ProcNum, const CORR_REQUEST *Request, int *Result)
{
    RPC_MESSAGE Msg;
    RPC_STATUS Status;

    *Result = -1;
    if (Request->Length > sizeof(Request->Data))
        return RPC_S_INTERNAL_ERROR;

    memset(&Msg, 0, sizeof(Msg));
    Msg.Handle = Binding;
    Msg.ProcNum = ProcNum;
    Msg.RpcInterfaceInformation = corr_check_v1_0_c_ifspec;
    Msg.DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
    Msg.BufferLength = Request->Length ? Request->Length : 4;

    Status = I_RpcGetBuffer(&Msg);
    if (Status != RPC_S_OK)
        return Status;
    memcpy(Msg.Buffer, Request->Data, Request->Length);
    Msg.BufferLength = Request->Length;

    RpcTryExcept
    {
        Status = I_RpcSendReceive(&Msg);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = RpcExceptionCode();
    }
    RpcEndExcept

    if (Status == RPC_S_OK && Msg.BufferLength >= sizeof(int))
        *Result = *(int *)Msg.Buffer;
    /* a call that failed has taken the message: on Windows a free after it ends the process */
    if (Status == RPC_S_OK)
        I_RpcFreeBuffer(&Msg);
    return Status;
}

RPC_BINDING_HANDLE CorrBind(const char *Endpoint)
{
    char String[128];
    RPC_BINDING_HANDLE Binding = NULL;

    sprintf(String, "ncalrpc:[%s]", Endpoint);
    if (RpcBindingFromStringBindingA((RPC_CSTR)String, &Binding) != RPC_S_OK)
        return NULL;
    return Binding;
}

/* the exception a client stub call raised, 0 if none */
#define STUB_CALL(Expr, Result) \
    do { \
        RpcTryExcept { (Result) = (Expr); Code = 0; } \
        RpcExcept(EXCEPTION_EXECUTE_HANDLER) { Code = RpcExceptionCode(); } \
        RpcEndExcept \
    } while (0)

static void StubCalls(RPC_BINDING_HANDLE Binding)
{
    WCHAR Text[] = L"abcdefghij";
    CORR_STRING String, Strings[3];
    CORR_LATE_FIELD LateField;
    CORR_UNION Union;
    byte Bytes[5] = { 1, 2, 3, 4, 5 };
    long Values[16] = { 10, 20, 30 };
    LONG Before;
    DWORD Code;
    int Result = -1;

    g_corr_read_data = 1;

    /* structure field pair: Length below MaximumLength, empty, NULL buffer */
    String.Length = 6;
    String.MaximumLength = 20;
    String.Buffer = Text;
    Before = g_corr_calls;
    STUB_CALL(corr_string(Binding, &String), Result);
    ok(Code == 0, "corr_string raised %lu\n", Code);
    ok(Result == 6 + 1000 * 20, "corr_string returned %d\n", Result);
    ok(g_corr_calls == Before + 1, "calls %ld\n", g_corr_calls - Before);

    String.Length = 0;
    String.MaximumLength = 0;
    STUB_CALL(corr_string(Binding, &String), Result);
    ok(Code == 0 && Result == 0, "empty corr_string: raised %lu, returned %d\n", Code, Result);

    String.Buffer = NULL;
    STUB_CALL(corr_string(Binding, &String), Result);
    ok(Code == 0 && Result == 0, "NULL corr_string: raised %lu, returned %d\n", Code, Result);

    /* parameter before and after the array */
    STUB_CALL(corr_param(Binding, 5, Bytes), Result);
    ok(Code == 0 && Result == 15, "corr_param: raised %lu, returned %d\n", Code, Result);
    STUB_CALL(corr_late(Binding, Bytes, 4), Result);
    ok(Code == 0 && Result == 10, "corr_late: raised %lu, returned %d\n", Code, Result);
    STUB_CALL(corr_param(Binding, 0, Bytes), Result);
    ok(Code == 0 && Result == 0, "corr_param 0: raised %lu, returned %d\n", Code, Result);

    /* constant size, length from a parameter */
    STUB_CALL(corr_const(Binding, 3, Values), Result);
    ok(Code == 0 && Result == 60, "corr_const: raised %lu, returned %d\n", Code, Result);
    STUB_CALL(corr_const(Binding, 16, Values), Result);
    ok(Code == 0 && Result == 60, "corr_const 16: raised %lu, returned %d\n", Code, Result);

    /* structure field after the pointer */
    LateField.Data = Bytes;
    LateField.Count = 3;
    STUB_CALL(corr_late_field(Binding, &LateField), Result);
    ok(Code == 0 && Result == 6, "corr_late_field: raised %lu, returned %d\n", Code, Result);

    /* both union arms */
    Union.Number = 1234;
    STUB_CALL(corr_union(Binding, 1, &Union), Result);
    ok(Code == 0 && Result == 1234, "corr_union 1: raised %lu, returned %d\n", Code, Result);
    Union.String.Length = 8;
    Union.String.MaximumLength = 10;
    Union.String.Buffer = Text;
    STUB_CALL(corr_union(Binding, 2, &Union), Result);
    ok(Code == 0 && Result == 8, "corr_union 2: raised %lu, returned %d\n", Code, Result);

    /* an array of counted strings of different sizes */
    Strings[0].Length = 2;  Strings[0].MaximumLength = 2;  Strings[0].Buffer = Text;
    Strings[1].Length = 4;  Strings[1].MaximumLength = 20; Strings[1].Buffer = Text;
    Strings[2].Length = 0;  Strings[2].MaximumLength = 0;  Strings[2].Buffer = NULL;
    Before = g_corr_calls;
    STUB_CALL(corr_strings(Binding, 3, Strings), Result);
    ok(Code == 0 && Result == 6, "corr_strings: raised %lu, returned %d\n", Code, Result);
    ok(g_corr_calls == Before + 1, "calls %ld\n", g_corr_calls - Before);
}

static void RawCalls(RPC_BINDING_HANDLE Binding)
{
    CORR_REQUEST Request;
    RPC_STATUS Status;
    LONG Before;
    int Result;

    g_corr_read_data = 1;

    /* a consistent counted string, built by hand */
    memset(&Request, 0, sizeof(Request));
    CorrPutStringHeader(&Request, 20, 20);
    CorrPutStringData(&Request, 10, 10, 10);
    Before = g_corr_calls;
    Status = CorrRawCall(Binding, OP_STRING, &Request, &Result);
    ok(Status == RPC_S_OK, "consistent string: status %lu\n", Status);
    ok(Result == 20 + 1000 * 20, "consistent string: returned %d\n", Result);
    ok(g_corr_calls == Before + 1, "consistent string: calls %ld\n", g_corr_calls - Before);

    /* the same with the message cut after three of the ten characters it states */
    memset(&Request, 0, sizeof(Request));
    CorrPutStringHeader(&Request, 20, 20);
    CorrPutStringData(&Request, 10, 10, 3);
    Before = g_corr_calls;
    Status = CorrRawCall(Binding, OP_STRING, &Request, &Result);
    ok(Status == RPC_X_BAD_STUB_DATA, "cut string: status %lu\n", Status);
    ok(g_corr_calls == Before, "cut string: the routine ran\n");

    /* a consistent parameter after its array */
    memset(&Request, 0, sizeof(Request));
    CorrPutUlong(&Request, 4);
    CorrPut(&Request, "\x01\x02\x03\x04", 4, 1);
    CorrPutUlong(&Request, 4);
    Status = CorrRawCall(Binding, OP_LATE, &Request, &Result);
    ok(Status == RPC_S_OK && Result == 10, "consistent late parameter: status %lu, returned %d\n", Status, Result);

    /* a consistent union */
    memset(&Request, 0, sizeof(Request));
    CorrPutUlong(&Request, 1);
    CorrPutUlong(&Request, 1);
    CorrPutUlong(&Request, 77);
    Status = CorrRawCall(Binding, OP_UNION, &Request, &Result);
    ok(Status == RPC_S_OK && Result == 77, "consistent union: status %lu, returned %d\n", Status, Result);
}

START_TEST(CorrelationCheck)
{
    char Endpoint[64];
    RPC_BINDING_HANDLE Binding;
    RPC_STATUS Status;

    if (RunUnderPageHeap("CorrelationCheck"))
        return;

    sprintf(Endpoint, "corr_check_test_%lu", GetCurrentProcessId());
    Status = corr_check_server_start(Endpoint);
    ok(Status == RPC_S_OK, "server start: %lu\n", Status);
    if (Status != RPC_S_OK)
        return;
    Binding = CorrBind(Endpoint);
    ok(Binding != NULL, "no binding\n");
    if (Binding)
    {
        StubCalls(Binding);
        RawCalls(Binding);
        RpcBindingFree(&Binding);
    }
    corr_check_server_stop();
}
