/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     rpcss: irpcss_server_register without an object is refused with E_INVALIDARG, registers nothing,
 *              and rpcss still answers
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Before the change rpcss read the missing object, so this row stays private until the release.
 */

#include <apitest.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <rpc.h>
#include <rpcndr.h>

#include "irpcss_c.h"

typedef struct
{
    ULONG ulCntData;
    BYTE abData[8];
} ClassObject;

static handle_t IrpcssBinding(void)
{
    RPC_WSTR String = NULL;
    handle_t Binding = NULL;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, (RPC_WSTR)L"irpcss", NULL, &String) != RPC_S_OK)
        return NULL;
    if (RpcBindingFromStringBindingW(String, &Binding) != RPC_S_OK)
        Binding = NULL;
    RpcStringFreeW(&String);
    return Binding;
}

START_TEST(RpcssRegisterNull)
{
    handle_t Binding;
    GUID Clsid, ClsidAlive;
    ClassObject Object;
    PMInterfacePointer Got = NULL;
    unsigned int Cookie = 0, CookieAlive = 0;
    IrpcssContextHandle Ctxt = NULL, CtxtAlive = NULL;
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    Binding = IrpcssBinding();
    if (!Binding)
    {
        skip("no binding to irpcss\n");
        CoUninitialize();
        return;
    }
    CoCreateGuid(&Clsid);
    CoCreateGuid(&ClsidAlive);

    hr = irpcss_server_register(Binding, &Clsid, REGCLS_MULTIPLEUSE, NULL, &Cookie, &Ctxt);
    ok(hr == E_INVALIDARG, "register without an object: 0x%08lx\n", hr);
    ok(Ctxt == NULL, "register without an object gave a handle %p\n", Ctxt);
    hr = irpcss_get_class_object(Binding, &Clsid, &Got);
    ok(hr == E_NOINTERFACE, "get of the refused class: 0x%08lx\n", hr);
    if (Got)
        MIDL_user_free(Got);
    if (Ctxt)
        irpcss_server_revoke(Binding, Cookie, &Ctxt);

    /* rpcss still registers and answers */
    Object.ulCntData = sizeof(Object.abData);
    memset(Object.abData, 0x33, sizeof(Object.abData));
    hr = irpcss_server_register(Binding, &ClsidAlive, REGCLS_MULTIPLEUSE, (PMInterfacePointer)&Object,
                                &CookieAlive, &CtxtAlive);
    ok(hr == S_OK && CtxtAlive != NULL, "register afterwards: 0x%08lx, handle %p\n", hr, CtxtAlive);
    if (hr == S_OK && CtxtAlive)
    {
        Got = NULL;
        hr = irpcss_get_class_object(Binding, &ClsidAlive, &Got);
        ok(hr == S_OK && Got != NULL, "get afterwards: 0x%08lx\n", hr);
        if (Got)
            MIDL_user_free(Got);
        hr = irpcss_server_revoke(Binding, CookieAlive, &CtxtAlive);
        ok(hr == S_OK, "revoke afterwards: 0x%08lx\n", hr);
    }

    RpcBindingFree(&Binding);
    CoUninitialize();
}
