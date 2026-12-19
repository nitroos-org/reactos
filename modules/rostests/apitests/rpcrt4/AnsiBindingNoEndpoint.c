/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A string binding without an endpoint gives a partial binding, A and W form
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <rpc.h>

static void TestA(const char *String)
{
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_CSTR Back = NULL, Endpoint = NULL;
    RPC_STATUS Status;

    Status = RpcBindingFromStringBindingA((RPC_CSTR)String, &Binding);
    ok(Status == RPC_S_OK, "A %s: %lu\n", String, Status);
    ok(Binding != NULL, "A %s: no binding\n", String);
    if (Status != RPC_S_OK || !Binding)
        return;
    Status = RpcBindingToStringBindingA(Binding, &Back);
    ok(Status == RPC_S_OK, "A %s: back to a string: %lu\n", String, Status);
    if (Status == RPC_S_OK)
    {
        Status = RpcStringBindingParseA(Back, NULL, NULL, NULL, &Endpoint, NULL);
        ok(Status == RPC_S_OK, "A %s: parse: %lu\n", String, Status);
        ok(Endpoint == NULL || Endpoint[0] == 0, "A %s: endpoint %s\n", String, Endpoint ? (char *)Endpoint : "");
        if (Endpoint)
            RpcStringFreeA(&Endpoint);
        RpcStringFreeA(&Back);
    }
    RpcBindingFree(&Binding);
}

static void TestW(const WCHAR *String)
{
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_STATUS Status;

    Status = RpcBindingFromStringBindingW((RPC_WSTR)String, &Binding);
    ok(Status == RPC_S_OK, "W %ls: %lu\n", String, Status);
    ok(Binding != NULL, "W %ls: no binding\n", String);
    if (Binding)
        RpcBindingFree(&Binding);
}

START_TEST(AnsiBindingNoEndpoint)
{
    TestA("ncalrpc:");
    TestA("ncacn_np:");
    TestA("ncacn_ip_tcp:127.0.0.1");
    TestW(L"ncalrpc:");
    TestW(L"ncacn_np:");
    TestW(L"ncacn_ip_tcp:127.0.0.1");
}
