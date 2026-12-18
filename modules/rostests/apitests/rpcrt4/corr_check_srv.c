/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The server side of the CorrelationCheck test (in a file of its own: the server and client headers of one
 *              interface cannot be included together)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <rpc.h>

#include "corr_check_s.h"

/* calls that reached a server routine */
LONG g_corr_calls;
/* 0: the routines only count the call and return 0 (for requests the runtime must refuse: what such a request
 * carries is not read) */
LONG g_corr_read_data = 1;

int __cdecl s_corr_string(handle_t h, CORR_STRING *s)
{
    InterlockedIncrement(&g_corr_calls);
    if (!g_corr_read_data)
        return 0;
    return s->Length + 1000 * s->MaximumLength;
}

static int sum_bytes(const byte *data, unsigned long count)
{
    int sum = 0;
    unsigned long i;

    for (i = 0; i < count; i++)
        sum += data[i];
    return sum;
}

int __cdecl s_corr_param(handle_t h, unsigned long count, byte *data)
{
    InterlockedIncrement(&g_corr_calls);
    if (!g_corr_read_data)
        return 0;
    return sum_bytes(data, count);
}

int __cdecl s_corr_late(handle_t h, byte *data, unsigned long count)
{
    InterlockedIncrement(&g_corr_calls);
    if (!g_corr_read_data)
        return 0;
    return sum_bytes(data, count);
}

int __cdecl s_corr_const(handle_t h, unsigned long count, long *values)
{
    int sum = 0;
    unsigned long i;

    InterlockedIncrement(&g_corr_calls);
    if (!g_corr_read_data)
        return 0;
    for (i = 0; i < count; i++)
        sum += values[i];
    return sum;
}

int __cdecl s_corr_late_field(handle_t h, CORR_LATE_FIELD *s)
{
    InterlockedIncrement(&g_corr_calls);
    if (!g_corr_read_data)
        return 0;
    return sum_bytes(s->Data, s->Count);
}

int __cdecl s_corr_union(handle_t h, unsigned long level, CORR_UNION *u)
{
    InterlockedIncrement(&g_corr_calls);
    if (!g_corr_read_data)
        return 0;
    if (level == 1)
        return u->Number;
    if (level == 2)
        return u->String.Length;
    return -1;
}

int __cdecl s_corr_strings(handle_t h, unsigned long count, CORR_STRING *s)
{
    int sum = 0;
    unsigned long i;

    InterlockedIncrement(&g_corr_calls);
    if (!g_corr_read_data)
        return 0;
    for (i = 0; i < count; i++)
        sum += s[i].Length;
    return sum;
}

int __cdecl s_corr_union_small(handle_t h, small level, CORR_SMALL_UNION *u)
{
    InterlockedIncrement(&g_corr_calls);
    if (!g_corr_read_data)
        return 0;
    return level == 1 ? u->One : u->Number;
}

int __cdecl s_corr_union_short(handle_t h, short level, CORR_SHORT_UNION *u)
{
    InterlockedIncrement(&g_corr_calls);
    if (!g_corr_read_data)
        return 0;
    return level == 1 ? u->One : u->Number;
}

RPC_STATUS corr_check_server_start(const char *endpoint)
{
    RPC_STATUS status;

    status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)endpoint, NULL);
    if (status != RPC_S_OK && status != RPC_S_DUPLICATE_ENDPOINT)
        return status;
    status = RpcServerRegisterIf(s_corr_check_v1_0_s_ifspec, NULL, NULL);
    if (status != RPC_S_OK)
        return status;
    status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    if (status == RPC_S_ALREADY_LISTENING)
        status = RPC_S_OK;
    return status;
}

void corr_check_server_stop(void)
{
    RpcServerUnregisterIf(s_corr_check_v1_0_s_ifspec, NULL, FALSE);
}
