/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The server side of the AppContainerClient test (in a file of its own: the server and client headers of
 *              one interface cannot be included together)
 */

#include <windows.h>
#include <rpc.h>

#include "appcontainer_client_s.h"

LONG g_ac_srv_calls;

int __cdecl s_ac_add(handle_t binding, int a, int b)
{
    InterlockedIncrement(&g_ac_srv_calls);
    return a + b;
}

/* One more ncalrpc endpoint of this process, with the descriptor Sd (NULL: the default one) */
RPC_STATUS ac_server_add_endpoint(const char *endpoint, PSECURITY_DESCRIPTOR sd)
{
    return RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)endpoint, sd);
}

RPC_STATUS ac_server_start(void)
{
    RPC_STATUS status;

    status = RpcServerRegisterIf(s_ac_client_v1_0_s_ifspec, NULL, NULL);
    if (status != RPC_S_OK)
        return status;
    status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    if (status == RPC_S_ALREADY_LISTENING)
        status = RPC_S_OK;
    return status;
}

void ac_server_stop(void)
{
    RpcServerUnregisterIf(s_ac_client_v1_0_s_ifspec, NULL, FALSE);
}
