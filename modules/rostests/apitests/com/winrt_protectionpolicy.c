/*
 * PROJECT:         ReactOS API Tests
 * LICENSE:         LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:         Tests for the Windows.Security.EnterpriseData.ProtectionPolicyManager WinRT class
 * COPYRIGHT:       Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values are those of Windows on a machine joined to no domain or directory,
 * which has no information protection policy.
 */

#include "com_apitest.h"

typedef struct IPolicy IPolicy;

typedef struct
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IPolicy *This, REFIID iid, void **out);
    ULONG (STDMETHODCALLTYPE *AddRef)(IPolicy *This);
    ULONG (STDMETHODCALLTYPE *Release)(IPolicy *This);
    /* GetIids, GetRuntimeClassName, GetTrustLevel, then the methods of the interface */
    void *Methods[18];
} PolicyVtbl;

struct IPolicy
{
    const PolicyVtbl *lpVtbl;
};

/* IProtectionPolicyManagerStatics and IProtectionPolicyManagerStatics2 */
static const GUID IID_IPolicyStatics =
    {0xc0bffc66, 0x8c3d, 0x4d56, {0x88, 0x04, 0xc6, 0x8f, 0x0a, 0xd3, 0x2e, 0xc5}};
static const GUID IID_IPolicyStatics2 =
    {0xb68f9a8c, 0x39e0, 0x4649, {0xb2, 0xe4, 0x07, 0x0a, 0xb8, 0xa5, 0x79, 0xb3}};

/* IThreadNetworkContext and Windows.Foundation.IClosable */
static const GUID IID_INetworkContext =
    {0xfa4ea8e9, 0xef13, 0x405a, {0xb1, 0x2c, 0xd7, 0x34, 0x8c, 0x6f, 0x41, 0xfc}};
static const GUID IID_INetworkContextClosable =
    {0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}};

typedef HRESULT (STDMETHODCALLTYPE *STRING_OBJECT)(IPolicy *, PVOID, IPolicy **);
typedef HRESULT (WINAPI *PRO_GET_ACTIVATION_FACTORY)(PVOID, REFIID, void **);
typedef HRESULT (WINAPI *PWINDOWS_CREATE_STRING)(LPCWSTR, UINT32, PVOID *);
typedef HRESULT (WINAPI *PWINDOWS_DELETE_STRING)(PVOID);

typedef HRESULT (STDMETHODCALLTYPE *STRING_BOOL)(IPolicy *, PVOID, BOOLEAN *);
typedef HRESULT (STDMETHODCALLTYPE *NO_ARGS)(IPolicy *);
typedef HRESULT (STDMETHODCALLTYPE *TWO_STRINGS_INT)(IPolicy *, PVOID, PVOID, INT32 *);
typedef HRESULT (STDMETHODCALLTYPE *STRING_DATE_BOOL)(IPolicy *, PVOID, INT64, BOOLEAN *);
typedef HRESULT (STDMETHODCALLTYPE *STRING_INT)(IPolicy *, PVOID, INT32 *);
typedef HRESULT (STDMETHODCALLTYPE *ADD_HANDLER)(IPolicy *, void *, INT64 *);
typedef HRESULT (STDMETHODCALLTYPE *REMOVE_HANDLER)(IPolicy *, INT64);
typedef HRESULT (STDMETHODCALLTYPE *GET_BOOL)(IPolicy *, BOOLEAN *);

/* An EventHandler<IInspectable>: it answers as the handler and is never expected to be called */
static HRESULT STDMETHODCALLTYPE Handler_QueryInterface(IUnknown *This, REFIID riid, void **ppv)
{
    *ppv = This;
    return S_OK;
}
static ULONG STDMETHODCALLTYPE Handler_AddRef(IUnknown *This) { return 2; }
static ULONG STDMETHODCALLTYPE Handler_Release(IUnknown *This) { return 1; }
static HRESULT STDMETHODCALLTYPE Handler_Invoke(IUnknown *This, void *sender, void *args)
{
    ok(0, "The policy handler was called\n");
    return S_OK;
}
static const struct
{
    void *QueryInterface, *AddRef, *Release, *Invoke;
} HandlerVtbl = { Handler_QueryInterface, Handler_AddRef, Handler_Release, Handler_Invoke };
static struct
{
    const void *lpVtbl;
} Handler = { &HandlerVtbl };

/* The method in slot n of the vtable, counted from the first method of the interface */
#define METHOD(iface, type, n) ((type)(iface)->lpVtbl->Methods[3 + (n)])

START_TEST(winrt_protectionpolicy)
{
    static const WCHAR ClassName[] = L"Windows.Security.EnterpriseData.ProtectionPolicyManager";
    static const WCHAR Identity[] = L"contoso.com";
    HMODULE hCombase = LoadLibraryW(L"combase.dll");
    PRO_GET_ACTIVATION_FACTORY pRoGetActivationFactory;
    PWINDOWS_CREATE_STRING pWindowsCreateString;
    PWINDOWS_DELETE_STRING pWindowsDeleteString;
    PVOID Class = NULL, Id = NULL;
    IPolicy *Statics = NULL, *Statics2 = NULL, *Context, *Context2;
    BOOLEAN Value;
    INT32 Result;
    INT64 Token;
    HRESULT hr;

    if (!hCombase)
    {
        skip("No combase.dll\n");
        return;
    }
    pRoGetActivationFactory = (PRO_GET_ACTIVATION_FACTORY)GetProcAddress(hCombase, "RoGetActivationFactory");
    pWindowsCreateString = (PWINDOWS_CREATE_STRING)GetProcAddress(hCombase, "WindowsCreateString");
    pWindowsDeleteString = (PWINDOWS_DELETE_STRING)GetProcAddress(hCombase, "WindowsDeleteString");
    if (!pRoGetActivationFactory || !pWindowsCreateString || !pWindowsDeleteString)
    {
        skip("No WinRT activation\n");
        return;
    }

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%08lx\n", hr);
    hr = pWindowsCreateString(ClassName, ARRAYSIZE(ClassName) - 1, &Class);
    ok(hr == S_OK, "WindowsCreateString returned 0x%08lx\n", hr);
    hr = pWindowsCreateString(Identity, ARRAYSIZE(Identity) - 1, &Id);
    ok(hr == S_OK, "WindowsCreateString returned 0x%08lx\n", hr);

    hr = pRoGetActivationFactory(Class, &IID_IPolicyStatics, (void **)&Statics);
    ok(hr == S_OK, "RoGetActivationFactory(Statics) returned 0x%08lx\n", hr);
    hr = pRoGetActivationFactory(Class, &IID_IPolicyStatics2, (void **)&Statics2);
    ok(hr == S_OK, "RoGetActivationFactory(Statics2) returned 0x%08lx\n", hr);
    if (!Statics || !Statics2)
        goto done;

    /* IsProtectionEnabled */
    Value = 0x55;
    hr = METHOD(Statics2, GET_BOOL, 8)(Statics2, &Value);
    ok(hr == S_OK && Value == FALSE, "IsProtectionEnabled: 0x%08lx, %d\n", hr, Value);

    /* IsIdentityManaged, TryApplyProcessUIPolicy, ClearProcessUIPolicy */
    Value = 0x55;
    hr = METHOD(Statics, STRING_BOOL, 0)(Statics, Id, &Value);
    ok(hr == S_OK && Value == FALSE, "IsIdentityManaged: 0x%08lx, %d\n", hr, Value);
    Value = 0x55;
    hr = METHOD(Statics, STRING_BOOL, 1)(Statics, Id, &Value);
    ok(hr == S_OK && Value == FALSE, "TryApplyProcessUIPolicy: 0x%08lx, %d\n", hr, Value);
    hr = METHOD(Statics, NO_ARGS, 2)(Statics);
    ok(hr == S_OK, "ClearProcessUIPolicy returned 0x%08lx\n", hr);

    /* CheckAccess and CheckAccessForApp */
    Result = 0x55;
    hr = METHOD(Statics, TWO_STRINGS_INT, 13)(Statics, Id, NULL, &Result);
    ok(hr == S_OK && Result == 0, "CheckAccess: 0x%08lx, %d\n", hr, Result);
    /* The identity is not a package family name: refused, and the result says blocked */
    Result = 0x55;
    hr = METHOD(Statics2, TWO_STRINGS_INT, 1)(Statics2, Id, Id, &Result);
    ok(hr == E_INVALIDARG && Result == 1, "CheckAccessForApp: 0x%08lx, %d\n", hr, Result);

    /* HasContentBeenRevokedSince, GetEnforcementLevel */
    Value = 0x55;
    hr = METHOD(Statics2, STRING_DATE_BOOL, 0)(Statics2, Id, 0, &Value);
    ok(hr == S_OK && Value == TRUE, "HasContentBeenRevokedSince: 0x%08lx, %d\n", hr, Value);
    Result = 0x55;
    hr = METHOD(Statics2, STRING_INT, 3)(Statics2, Id, &Result);
    ok(hr == S_OK && Result == 0, "GetEnforcementLevel: 0x%08lx, %d\n", hr, Result);

    /* IsUserDecryptionAllowed, IsProtectionUnderLockRequired */
    Value = 0x55;
    hr = METHOD(Statics2, STRING_BOOL, 4)(Statics2, Id, &Value);
    ok(hr == S_OK && Value == TRUE, "IsUserDecryptionAllowed: 0x%08lx, %d\n", hr, Value);
    Value = 0x55;
    hr = METHOD(Statics2, STRING_BOOL, 5)(Statics2, Id, &Value);
    ok(hr == S_OK && Value == FALSE, "IsProtectionUnderLockRequired: 0x%08lx, %d\n", hr, Value);

    /* PolicyChanged cannot be subscribed to here, removing succeeds all the same */
    Token = 0;
    hr = METHOD(Statics2, ADD_HANDLER, 6)(Statics2, &Handler, &Token);
    ok(hr == CO_E_NOT_SUPPORTED, "add_PolicyChanged returned 0x%08lx\n", hr);
    hr = METHOD(Statics2, REMOVE_HANDLER, 7)(Statics2, Token);
    ok(hr == S_OK, "remove_PolicyChanged returned 0x%08lx\n", hr);
    Token = 0x55;
    hr = METHOD(Statics2, ADD_HANDLER, 6)(Statics2, NULL, &Token);
    ok(hr == E_INVALIDARG && Token == 0x55, "add_PolicyChanged(NULL): 0x%08lx, %lu\n", hr, (ULONG)Token);

    /* CreateCurrentThreadNetworkContext gives an object, though no identity is managed */
    Context = NULL;
    hr = METHOD(Statics, STRING_OBJECT, 3)(Statics, Id, &Context);
    ok(hr == S_OK && Context != NULL, "CreateCurrentThreadNetworkContext: 0x%08lx, %p\n", hr, Context);
    if (hr == S_OK && Context)
    {
        hr = Context->lpVtbl->QueryInterface(Context, &IID_INetworkContext, (void **)&Context2);
        ok(hr == S_OK, "QueryInterface(IThreadNetworkContext) returned 0x%08lx\n", hr);
        if (hr == S_OK)
            Context2->lpVtbl->Release(Context2);
        hr = Context->lpVtbl->QueryInterface(Context, &IID_INetworkContextClosable, (void **)&Context2);
        ok(hr == S_OK, "QueryInterface(IClosable) returned 0x%08lx\n", hr);
        if (hr == S_OK)
        {
            hr = METHOD(Context2, NO_ARGS, 0)(Context2);
            ok(hr == S_OK, "Close returned 0x%08lx\n", hr);
            Context2->lpVtbl->Release(Context2);
        }
        Context->lpVtbl->Release(Context);
    }

done:
    if (Statics2)
        Statics2->lpVtbl->Release(Statics2);
    if (Statics)
        Statics->lpVtbl->Release(Statics);
    if (Id)
        pWindowsDeleteString(Id);
    if (Class)
        pWindowsDeleteString(Class);
    CoUninitialize();
}
