/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     rpcss: a class object registered through irpcss_server_register is handed back unchanged by
 *              irpcss_get_class_object, a single-use registration once, and is gone after its revoke
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * irpcss is rpcss's own interface (combase is its only client), so there is no Windows reference for it.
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
    BYTE abData[24];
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

/* S_OK and the object's bytes equal to Expected, or the result of the call */
static HRESULT GetObjectBytes(handle_t Binding, const GUID *Clsid, const ClassObject *Expected, BOOL *Same)
{
    PMInterfacePointer Object = NULL;
    HRESULT hr = irpcss_get_class_object(Binding, Clsid, &Object);

    *Same = FALSE;
    if (Object)
    {
        *Same = Object->ulCntData == Expected->ulCntData &&
                memcmp(Object->abData, Expected->abData, Expected->ulCntData) == 0;
        MIDL_user_free(Object);
    }
    return hr;
}

START_TEST(RpcssRegisterObject)
{
    handle_t Binding;
    GUID ClsidMulti, ClsidSingle;
    ClassObject Object;
    unsigned int CookieMulti = 0, CookieSingle = 0, i;
    IrpcssContextHandle CtxtMulti = NULL, CtxtSingle = NULL;
    HRESULT hr;
    BOOL Same;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    Binding = IrpcssBinding();
    if (!Binding)
    {
        skip("no binding to irpcss\n");
        CoUninitialize();
        return;
    }

    CoCreateGuid(&ClsidMulti);
    CoCreateGuid(&ClsidSingle);
    Object.ulCntData = sizeof(Object.abData);
    for (i = 0; i < sizeof(Object.abData); i++)
        Object.abData[i] = (BYTE)(i * 7 + 1);

    /* a multiple-use registration: handed back unchanged, as often as asked */
    hr = irpcss_server_register(Binding, &ClsidMulti, REGCLS_MULTIPLEUSE, (PMInterfacePointer)&Object,
                                &CookieMulti, &CtxtMulti);
    ok(hr == S_OK && CtxtMulti != NULL, "register (multiple use): 0x%08lx, handle %p\n", hr, CtxtMulti);
    if (hr == S_OK && CtxtMulti)
    {
        hr = GetObjectBytes(Binding, &ClsidMulti, &Object, &Same);
        ok(hr == S_OK && Same, "first get: 0x%08lx, same bytes %d\n", hr, Same);
        hr = GetObjectBytes(Binding, &ClsidMulti, &Object, &Same);
        ok(hr == S_OK && Same, "second get: 0x%08lx, same bytes %d\n", hr, Same);
        hr = irpcss_server_revoke(Binding, CookieMulti, &CtxtMulti);
        ok(hr == S_OK && CtxtMulti == NULL, "revoke: 0x%08lx, handle %p\n", hr, CtxtMulti);
        hr = GetObjectBytes(Binding, &ClsidMulti, &Object, &Same);
        ok(hr == E_NOINTERFACE, "get after the revoke: 0x%08lx\n", hr);
    }

    /* a single-use registration: handed back once */
    hr = irpcss_server_register(Binding, &ClsidSingle, REGCLS_SINGLEUSE, (PMInterfacePointer)&Object,
                                &CookieSingle, &CtxtSingle);
    ok(hr == S_OK && CtxtSingle != NULL, "register (single use): 0x%08lx, handle %p\n", hr, CtxtSingle);
    if (hr == S_OK && CtxtSingle)
    {
        hr = GetObjectBytes(Binding, &ClsidSingle, &Object, &Same);
        ok(hr == S_OK && Same, "get (single use): 0x%08lx, same bytes %d\n", hr, Same);
        hr = GetObjectBytes(Binding, &ClsidSingle, &Object, &Same);
        ok(hr == E_NOINTERFACE, "second get (single use): 0x%08lx\n", hr);
        /* the registration is gone already: the revoke finds no class, the handle is released */
        hr = irpcss_server_revoke(Binding, CookieSingle, &CtxtSingle);
        ok(hr == S_OK && CtxtSingle == NULL, "revoke (single use): 0x%08lx, handle %p\n", hr, CtxtSingle);
    }

    RpcBindingFree(&Binding);
    CoUninitialize();
}
