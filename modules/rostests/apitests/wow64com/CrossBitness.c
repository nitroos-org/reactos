/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Automation of a local server of the other bitness: a dual interface with a type library, marshalled by
 *              the type library marshaller, served by the 32-bit and by the 64-bit build of this program
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * "wow64com_apitest CrossBitness" registers both servers as their installers would (each build registers its own
 * type library and class from its own bitness), then calls both from this process: CoCreateInstance with
 * CLSCTX_LOCAL_SERVER, GetIDsOfNames and Invoke with a BSTR, a VARIANT and an interface pointer argument, and the same
 * calls through the dual interface's vtable; an exception whose EXCEPINFO has a pointer-sized member with bit 31 set;
 * and pointer-sized WPARAM, LPARAM and LRESULT values (bit 31 set, 4 GB and more) through the generated proxy of
 * ISimpleFrameSite. The x64 build covers 64->32 and 64->64 itself and starts the PE32 build as the client of both
 * servers ("CrossBitness client") for 32->64 and 32->32, counting its failures. It then unregisters both and checks
 * that no key of either is left in either registry view. A child still running after 15 s is ended and reported.
 * "CrossBitness regserver|unregserver|server|client" are the child modes; "CrossBitness keep" leaves both servers
 * registered.
 */

#define COBJMACROS
#define CONST_VTABLE
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <ole2.h>
#include <oleauto.h>
#include <stdio.h>
#include <shlwapi.h>
#include <ocidl.h>

#include "xbit.h"

#define EXE_NAME L"wow64com_apitest.exe"
#define OWN_BITS ((LONG)(sizeof(void *) * 8))
#define OWN_CLSID (sizeof(void *) == 8 ? &CLSID_Xb64 : &CLSID_Xb32)
#define OWN_PROGID (sizeof(void *) == 8 ? L"Wow64Com.Xb64" : L"Wow64Com.Xb32")

/* ---------------------------------------------------------------------------------------------------------------- */
/* the server                                                                                                       */

static ITypeInfo *server_typeinfo;
static LONG server_objects;
/* what the last ISimpleFrameSite::PreMessageFilter received, widened to 64 bits as each type widens */
static ULONG64 seen_wp, seen_lp;

typedef struct
{
    IXbTest IXbTest_iface;
    ISimpleFrameSite ISimpleFrameSite_iface;
    LONG ref;
} XbTest;

static inline XbTest *impl_from_IXbTest(IXbTest *iface)
{
    return CONTAINING_RECORD(iface, XbTest, IXbTest_iface);
}

static HRESULT WINAPI XbTest_QueryInterface(IXbTest *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDispatch) || IsEqualIID(riid, &IID_IXbTest))
    {
        *ppv = iface;
        IXbTest_AddRef(iface);
        return S_OK;
    }
    /* ISimpleFrameSite: an interface of oleaut32's generated proxy whose WPARAM, LPARAM and LRESULT are pointer-sized */
    if (IsEqualIID(riid, &IID_ISimpleFrameSite))
    {
        *ppv = &impl_from_IXbTest(iface)->ISimpleFrameSite_iface;
        IXbTest_AddRef(iface);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI XbTest_AddRef(IXbTest *iface)
{
    return InterlockedIncrement(&impl_from_IXbTest(iface)->ref);
}

static ULONG WINAPI XbTest_Release(IXbTest *iface)
{
    XbTest *This = impl_from_IXbTest(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
    {
        HeapFree(GetProcessHeap(), 0, This);
        if (!InterlockedDecrement(&server_objects))
            PostQuitMessage(0);
    }
    return ref;
}

static HRESULT WINAPI XbTest_GetTypeInfoCount(IXbTest *iface, UINT *count)
{
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI XbTest_GetTypeInfo(IXbTest *iface, UINT index, LCID lcid, ITypeInfo **info)
{
    if (index) return DISP_E_BADINDEX;
    ITypeInfo_AddRef(server_typeinfo);
    *info = server_typeinfo;
    return S_OK;
}

static HRESULT WINAPI XbTest_GetIDsOfNames(IXbTest *iface, REFIID riid, LPOLESTR *names, UINT count, LCID lcid,
                                           DISPID *ids)
{
    return DispGetIDsOfNames(server_typeinfo, names, count, ids);
}

static HRESULT WINAPI XbTest_Invoke(IXbTest *iface, DISPID id, REFIID riid, LCID lcid, WORD flags, DISPPARAMS *params,
                                    VARIANT *result, EXCEPINFO *excep, UINT *arg_err)
{
    if (id == 7 && excep)
    {
        /* an exception with every field of EXCEPINFO set, for the reply's wire format */
        memset(excep, 0, sizeof(*excep));
        excep->wCode = 0;
        excep->bstrSource = SysAllocString(sizeof(void *) == 8 ? L"xb64" : L"xb32");
        excep->bstrDescription = SysAllocString(L"failed on purpose");
        excep->bstrHelpFile = SysAllocString(L"xbit.hlp");
        excep->dwHelpContext = 1234;
        excep->scode = E_FAIL;
        /* a pointer-sized member with bit 31 set (pfnDeferredFillIn stays NULL: a client would call it) */
        excep->pvReserved = (PVOID)(ULONG_PTR)0x80001234;
        return DISP_E_EXCEPTION;
    }
    return DispInvoke(iface, server_typeinfo, id, flags, params, result, excep, arg_err);
}

static HRESULT WINAPI XbTest_get_Name(IXbTest *iface, BSTR *name)
{
    *name = SysAllocString(sizeof(void *) == 8 ? L"xb64" : L"xb32");
    return *name ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI XbTest_Echo(IXbTest *iface, BSTR in, BSTR *out)
{
    *out = SysAllocString(in);
    return *out || !in ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI XbTest_EchoVar(IXbTest *iface, VARIANT in, VARIANT *out)
{
    VariantInit(out);
    return VariantCopy(out, &in);
}

static HRESULT WINAPI XbTest_TakeObj(IXbTest *iface, IDispatch *obj, LONG *count)
{
    UINT n = 0;
    HRESULT hr;

    if (!obj) return E_POINTER;
    hr = IDispatch_GetTypeInfoCount(obj, &n);
    *count = SUCCEEDED(hr) ? (LONG)n : -1;
    return hr;
}

static HRESULT WINAPI XbTest_Bitness(IXbTest *iface, LONG *bits)
{
    *bits = OWN_BITS;
    return S_OK;
}

static HRESULT WINAPI XbTest_Quit(IXbTest *iface)
{
    return S_OK;
}

static HRESULT WINAPI XbTest_Fail(IXbTest *iface)
{
    return E_FAIL;
}

static HRESULT WINAPI XbTest_LastSeen(IXbTest *iface, BSTR *seen)
{
    WCHAR buf[64];

    _snwprintf(buf, ARRAYSIZE(buf), L"%I64x %I64x", seen_wp, seen_lp);
    *seen = SysAllocString(buf);
    return *seen ? S_OK : E_OUTOFMEMORY;
}

static inline XbTest *impl_from_ISimpleFrameSite(ISimpleFrameSite *iface)
{
    return CONTAINING_RECORD(iface, XbTest, ISimpleFrameSite_iface);
}

static HRESULT WINAPI Sfs_QueryInterface(ISimpleFrameSite *iface, REFIID riid, void **ppv)
{
    return IXbTest_QueryInterface(&impl_from_ISimpleFrameSite(iface)->IXbTest_iface, riid, ppv);
}

static ULONG WINAPI Sfs_AddRef(ISimpleFrameSite *iface)
{
    return IXbTest_AddRef(&impl_from_ISimpleFrameSite(iface)->IXbTest_iface);
}

static ULONG WINAPI Sfs_Release(ISimpleFrameSite *iface)
{
    return IXbTest_Release(&impl_from_ISimpleFrameSite(iface)->IXbTest_iface);
}

/* Keeps what arrived; gives the WPARAM back as the LRESULT */
static HRESULT WINAPI Sfs_PreMessageFilter(ISimpleFrameSite *iface, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                           LRESULT *result, DWORD *cookie)
{
    seen_wp = (ULONG64)wp;
    seen_lp = (ULONG64)(LONG64)lp;
    *result = (LRESULT)wp;
    *cookie = 7;
    return S_OK;
}

static HRESULT WINAPI Sfs_PostMessageFilter(ISimpleFrameSite *iface, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                            LRESULT *result, DWORD cookie)
{
    return S_OK;
}

static const ISimpleFrameSiteVtbl SfsVtbl =
{
    Sfs_QueryInterface, Sfs_AddRef, Sfs_Release, Sfs_PreMessageFilter, Sfs_PostMessageFilter
};

static const IXbTestVtbl XbTestVtbl =
{
    XbTest_QueryInterface, XbTest_AddRef, XbTest_Release,
    XbTest_GetTypeInfoCount, XbTest_GetTypeInfo, XbTest_GetIDsOfNames, XbTest_Invoke,
    XbTest_get_Name, XbTest_Echo, XbTest_EchoVar, XbTest_TakeObj, XbTest_Bitness, XbTest_Quit, XbTest_Fail,
    XbTest_LastSeen
};

static HRESULT WINAPI Factory_QueryInterface(IClassFactory *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory))
    {
        *ppv = iface;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Factory_AddRef(IClassFactory *iface) { return 2; }
static ULONG WINAPI Factory_Release(IClassFactory *iface) { return 1; }

static HRESULT WINAPI Factory_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid, void **ppv)
{
    XbTest *obj;
    HRESULT hr;

    *ppv = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    obj = HeapAlloc(GetProcessHeap(), 0, sizeof(*obj));
    if (!obj) return E_OUTOFMEMORY;
    obj->IXbTest_iface.lpVtbl = &XbTestVtbl;
    obj->ISimpleFrameSite_iface.lpVtbl = &SfsVtbl;
    obj->ref = 1;
    InterlockedIncrement(&server_objects);
    hr = IXbTest_QueryInterface(&obj->IXbTest_iface, riid, ppv);
    IXbTest_Release(&obj->IXbTest_iface);
    return hr;
}

static HRESULT WINAPI Factory_LockServer(IClassFactory *iface, BOOL lock) { return S_OK; }

static const IClassFactoryVtbl FactoryVtbl =
{
    Factory_QueryInterface, Factory_AddRef, Factory_Release, Factory_CreateInstance, Factory_LockServer
};
static IClassFactory Factory = { &FactoryVtbl };

static HRESULT load_own_typelib(ITypeLib **lib, REGKIND kind)
{
    WCHAR path[MAX_PATH];

    GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    return LoadTypeLibEx(path, kind, lib);
}

static void run_server(void)
{
    ITypeLib *lib;
    DWORD cookie;
    MSG msg;
    HRESULT hr;

    CoInitialize(NULL);
    hr = load_own_typelib(&lib, REGKIND_NONE);
    if (FAILED(hr))
    {
        trace("server %ld: LoadTypeLibEx 0x%08lx\n", OWN_BITS, hr);
        return;
    }
    hr = ITypeLib_GetTypeInfoOfGuid(lib, &IID_IXbTest, &server_typeinfo);
    ITypeLib_Release(lib);
    if (FAILED(hr))
    {
        trace("server %ld: GetTypeInfoOfGuid 0x%08lx\n", OWN_BITS, hr);
        return;
    }
    hr = CoRegisterClassObject(OWN_CLSID, (IUnknown *)&Factory, CLSCTX_LOCAL_SERVER, REGCLS_SINGLEUSE, &cookie);
    if (FAILED(hr))
    {
        trace("server %ld: CoRegisterClassObject 0x%08lx\n", OWN_BITS, hr);
        return;
    }
    /* until the last object is released, or two minutes */
    SetTimer(NULL, 0, 120000, NULL);
    while (GetMessageW(&msg, NULL, 0, 0))
    {
        if (msg.message == WM_TIMER) break;
        DispatchMessageW(&msg);
    }
    CoRevokeClassObject(cookie);
    ITypeInfo_Release(server_typeinfo);
    CoUninitialize();
}

static LONG set_value(HKEY root, const WCHAR *subkey, const WCHAR *name, const WCHAR *value)
{
    HKEY key;
    LONG ret = RegCreateKeyExW(root, subkey, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL);

    if (ret) return ret;
    ret = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value, (DWORD)(wcslen(value) + 1) * sizeof(WCHAR));
    RegCloseKey(key);
    return ret;
}

/* what an installer of this bitness writes: the type library (with its interfaces) and the class */
static int register_server(BOOL unregister)
{
    WCHAR path[MAX_PATH], clsid[40], key[128], command[MAX_PATH + 32];
    ITypeLib *lib;
    HRESULT hr;
    LONG ret = 0;

    CoInitialize(NULL);
    GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    StringFromGUID2(OWN_CLSID, clsid, ARRAYSIZE(clsid));
    if (unregister)
    {
        hr = UnRegisterTypeLib(&LIBID_Wow64ComXbit, 1, 0, LOCALE_NEUTRAL, sizeof(void *) == 8 ? SYS_WIN64 : SYS_WIN32);
        _snwprintf(key, ARRAYSIZE(key), L"CLSID\\%s", clsid);
        ret |= SHDeleteKeyW(HKEY_CLASSES_ROOT, key);
        ret |= SHDeleteKeyW(HKEY_CLASSES_ROOT, OWN_PROGID);
        CoUninitialize();
        printf("unregister %ld: typelib 0x%08lx, class keys %ld\n", OWN_BITS, hr, ret);
        return FAILED(hr) || ret;
    }
    hr = load_own_typelib(&lib, REGKIND_REGISTER);
    if (SUCCEEDED(hr)) ITypeLib_Release(lib);
    _snwprintf(command, ARRAYSIZE(command), L"\"%s\" CrossBitness server", path);
    _snwprintf(key, ARRAYSIZE(key), L"CLSID\\%s", clsid);
    ret |= set_value(HKEY_CLASSES_ROOT, key, NULL, OWN_PROGID);
    _snwprintf(key, ARRAYSIZE(key), L"CLSID\\%s\\LocalServer32", clsid);
    ret |= set_value(HKEY_CLASSES_ROOT, key, NULL, command);
    _snwprintf(key, ARRAYSIZE(key), L"CLSID\\%s\\ProgID", clsid);
    ret |= set_value(HKEY_CLASSES_ROOT, key, NULL, OWN_PROGID);
    _snwprintf(key, ARRAYSIZE(key), L"%s\\CLSID", OWN_PROGID);
    ret |= set_value(HKEY_CLASSES_ROOT, key, NULL, clsid);
    CoUninitialize();
    printf("register %ld: typelib 0x%08lx, class keys %ld\n", OWN_BITS, hr, ret);
    return FAILED(hr) || ret;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* the client                                                                                                       */

/* an IDispatch of the client, passed to the server as an argument; GetTypeInfoCount answers 7 */
static HRESULT WINAPI Arg_QueryInterface(IDispatch *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDispatch))
    {
        *ppv = iface;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI Arg_AddRef(IDispatch *iface) { return 2; }
static ULONG WINAPI Arg_Release(IDispatch *iface) { return 1; }
static HRESULT WINAPI Arg_GetTypeInfoCount(IDispatch *iface, UINT *count) { *count = 7; return S_OK; }
static HRESULT WINAPI Arg_GetTypeInfo(IDispatch *iface, UINT index, LCID lcid, ITypeInfo **info) { return E_NOTIMPL; }
static HRESULT WINAPI Arg_GetIDsOfNames(IDispatch *iface, REFIID riid, LPOLESTR *names, UINT count, LCID lcid,
                                        DISPID *ids) { return E_NOTIMPL; }
static HRESULT WINAPI Arg_Invoke(IDispatch *iface, DISPID id, REFIID riid, LCID lcid, WORD flags, DISPPARAMS *params,
                                 VARIANT *result, EXCEPINFO *excep, UINT *arg_err) { return E_NOTIMPL; }
static const IDispatchVtbl ArgVtbl =
{
    Arg_QueryInterface, Arg_AddRef, Arg_Release, Arg_GetTypeInfoCount, Arg_GetTypeInfo, Arg_GetIDsOfNames, Arg_Invoke
};
static IDispatch Arg = { &ArgVtbl };

static HRESULT invoke(IDispatch *disp, const WCHAR *name, WORD flags, VARIANT *args, UINT count, VARIANT *result)
{
    DISPPARAMS params = { args, NULL, count, 0 };
    LPOLESTR names[1] = { (LPOLESTR)name };
    DISPID id;
    HRESULT hr;

    hr = IDispatch_GetIDsOfNames(disp, &IID_NULL, names, 1, LOCALE_USER_DEFAULT, &id);
    if (FAILED(hr))
    {
        trace("GetIDsOfNames(%ls) 0x%08lx\n", name, hr);
        return hr;
    }
    VariantInit(result);
    return IDispatch_Invoke(disp, id, &IID_NULL, LOCALE_USER_DEFAULT, flags, &params, result, NULL, NULL);
}

static void test_server(const CLSID *clsid, LONG server_bits)
{
    IDispatch *disp = NULL;
    IXbTest *xb = NULL;
    VARIANT arg, result;
    BSTR str = NULL, arg_str;
    LONG value = 0;
    HRESULT hr;

    trace("client %ld -> server %ld\n", OWN_BITS, server_bits);
    hr = CoCreateInstance(clsid, NULL, CLSCTX_LOCAL_SERVER, &IID_IDispatch, (void **)&disp);
    ok(hr == S_OK, "%ld->%ld: CoCreateInstance 0x%08lx\n", OWN_BITS, server_bits, hr);
    if (FAILED(hr))
        return;

    hr = invoke(disp, L"Bitness", DISPATCH_METHOD, NULL, 0, &result);
    ok(hr == S_OK && V_VT(&result) == VT_I4 && V_I4(&result) == server_bits, "%ld->%ld: Bitness 0x%08lx vt %u %ld\n",
       OWN_BITS, server_bits, hr, V_VT(&result), V_VT(&result) == VT_I4 ? V_I4(&result) : 0);
    VariantClear(&result);

    hr = invoke(disp, L"Name", DISPATCH_PROPERTYGET, NULL, 0, &result);
    ok(hr == S_OK && V_VT(&result) == VT_BSTR &&
       !wcscmp(V_BSTR(&result), server_bits == 64 ? L"xb64" : L"xb32"), "%ld->%ld: Name 0x%08lx vt %u\n",
       OWN_BITS, server_bits, hr, V_VT(&result));
    VariantClear(&result);

    V_VT(&arg) = VT_BSTR;
    V_BSTR(&arg) = SysAllocString(L"hello");
    hr = invoke(disp, L"Echo", DISPATCH_METHOD, &arg, 1, &result);
    ok(hr == S_OK && V_VT(&result) == VT_BSTR && !wcscmp(V_BSTR(&result), L"hello"), "%ld->%ld: Echo 0x%08lx vt %u\n",
       OWN_BITS, server_bits, hr, V_VT(&result));
    VariantClear(&result);
    VariantClear(&arg);

    V_VT(&arg) = VT_I4;
    V_I4(&arg) = 42;
    hr = invoke(disp, L"EchoVar", DISPATCH_METHOD, &arg, 1, &result);
    ok(hr == S_OK && V_VT(&result) == VT_I4 && V_I4(&result) == 42, "%ld->%ld: EchoVar(I4) 0x%08lx vt %u\n",
       OWN_BITS, server_bits, hr, V_VT(&result));
    VariantClear(&result);

    V_VT(&arg) = VT_BSTR;
    V_BSTR(&arg) = SysAllocString(L"variant");
    hr = invoke(disp, L"EchoVar", DISPATCH_METHOD, &arg, 1, &result);
    ok(hr == S_OK && V_VT(&result) == VT_BSTR && !wcscmp(V_BSTR(&result), L"variant"),
       "%ld->%ld: EchoVar(BSTR) 0x%08lx vt %u\n", OWN_BITS, server_bits, hr, V_VT(&result));
    VariantClear(&result);
    VariantClear(&arg);

    V_VT(&arg) = VT_DISPATCH;
    V_DISPATCH(&arg) = &Arg;
    hr = invoke(disp, L"TakeObj", DISPATCH_METHOD, &arg, 1, &result);
    ok(hr == S_OK && V_VT(&result) == VT_I4 && V_I4(&result) == 7, "%ld->%ld: TakeObj 0x%08lx vt %u %ld\n",
       OWN_BITS, server_bits, hr, V_VT(&result), V_VT(&result) == VT_I4 ? V_I4(&result) : 0);
    VariantClear(&result);

    /* the same through the dual interface's vtable */
    hr = IDispatch_QueryInterface(disp, &IID_IXbTest, (void **)&xb);
    ok(hr == S_OK, "%ld->%ld: QueryInterface(IXbTest) 0x%08lx\n", OWN_BITS, server_bits, hr);
    if (SUCCEEDED(hr))
    {
        hr = IXbTest_Bitness(xb, &value);
        ok(hr == S_OK && value == server_bits, "%ld->%ld: vtable Bitness 0x%08lx %ld\n", OWN_BITS, server_bits, hr,
           value);
        arg_str = SysAllocString(L"vtable");
        hr = IXbTest_Echo(xb, arg_str, &str);
        ok(hr == S_OK && str && !wcscmp(str, L"vtable"), "%ld->%ld: vtable Echo 0x%08lx\n", OWN_BITS, server_bits, hr);
        SysFreeString(str);
        SysFreeString(arg_str);
        value = 0;
        hr = IXbTest_TakeObj(xb, &Arg, &value);
        ok(hr == S_OK && value == 7, "%ld->%ld: vtable TakeObj 0x%08lx %ld\n", OWN_BITS, server_bits, hr, value);
        IXbTest_Release(xb);
    }

    /* an exception: the EXCEPINFO of the reply */
    {
        DISPPARAMS params = { NULL, NULL, 0, 0 };
        LPOLESTR names[1] = { (LPOLESTR)L"Fail" };
        EXCEPINFO excep;
        DISPID id = 0;
        UINT arg_err = 0;

        memset(&excep, 0, sizeof(excep));
        hr = IDispatch_GetIDsOfNames(disp, &IID_NULL, names, 1, LOCALE_USER_DEFAULT, &id);
        ok(hr == S_OK && id == 7, "%ld->%ld: GetIDsOfNames(Fail) 0x%08lx %ld\n", OWN_BITS, server_bits, hr, id);
        VariantInit(&result);
        hr = IDispatch_Invoke(disp, 7, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &params, &result, &excep,
                              &arg_err);
        ok(hr == DISP_E_EXCEPTION, "%ld->%ld: Fail 0x%08lx\n", OWN_BITS, server_bits, hr);
        ok(excep.scode == E_FAIL && excep.dwHelpContext == 1234 &&
           excep.bstrSource && !wcscmp(excep.bstrSource, server_bits == 64 ? L"xb64" : L"xb32") &&
           excep.bstrDescription && !wcscmp(excep.bstrDescription, L"failed on purpose") &&
           excep.bstrHelpFile && !wcscmp(excep.bstrHelpFile, L"xbit.hlp") && !excep.pfnDeferredFillIn &&
           excep.pvReserved == (PVOID)(ULONG_PTR)0x80001234,
           "%ld->%ld: EXCEPINFO scode 0x%08lx context %lu source %ls reserved %p\n", OWN_BITS, server_bits, excep.scode,
           excep.dwHelpContext, excep.bstrSource, excep.pvReserved);
        SysFreeString(excep.bstrSource);
        SysFreeString(excep.bstrDescription);
        SysFreeString(excep.bstrHelpFile);
        VariantClear(&result);
    }

    /* Pointer-sized integers through a generated proxy (oleaut32's ISimpleFrameSite). Our own contract, the wire form
       of __int3264: the low 4 bytes travel; an unsigned type (WPARAM) is widened with zeros, a signed one (LPARAM,
       LRESULT) by its sign. A value of 4 GB or more loses its high half. */
    {
        static const ULONG64 rows[] = { 0x7fffffff, 0x80000000, 0xc0000001, 0xffffffff, 0x100000001ULL, 0xffffffff80000000ULL };
        ISimpleFrameSite *sfs = NULL;
        ULONG i;

        hr = IDispatch_QueryInterface(disp, &IID_ISimpleFrameSite, (void **)&sfs);
        ok(hr == S_OK, "%ld->%ld: QueryInterface(ISimpleFrameSite) 0x%08lx\n", OWN_BITS, server_bits, hr);
        for (i = 0; sfs && i < ARRAYSIZE(rows); i++)
        {
            ULONG low = (ULONG)rows[i];
            ULONG64 want_wp = low, want_lp = (ULONG64)(LONG64)(LONG)low, got_wp = 0, got_lp = 0;
            LRESULT res = 0;
            DWORD cookie = 0;

            hr = ISimpleFrameSite_PreMessageFilter(sfs, NULL, WM_USER, (WPARAM)rows[i], (LPARAM)rows[i], &res, &cookie);
            ok(hr == S_OK && cookie == 7, "%ld->%ld: PreMessageFilter(%I64x) 0x%08lx cookie %lu\n", OWN_BITS, server_bits,
               rows[i], hr, cookie);
            ok((LONG64)res == (LONG64)(LONG)low, "%ld->%ld: %I64x: LRESULT back %I64x, expected %I64x\n", OWN_BITS,
               server_bits, rows[i], (LONG64)res, (LONG64)(LONG)low);
            hr = invoke(disp, L"LastSeen", DISPATCH_METHOD, NULL, 0, &result);
            ok(hr == S_OK && V_VT(&result) == VT_BSTR, "%ld->%ld: LastSeen 0x%08lx\n", OWN_BITS, server_bits, hr);
            if (hr == S_OK && V_VT(&result) == VT_BSTR)
                swscanf(V_BSTR(&result), L"%I64x %I64x", &got_wp, &got_lp);
            VariantClear(&result);
            ok(got_wp == want_wp, "%ld->%ld: WPARAM %I64x arrived as %I64x, expected %I64x\n", OWN_BITS, server_bits,
               rows[i], got_wp, want_wp);
            ok(got_lp == want_lp, "%ld->%ld: LPARAM %I64x arrived as %I64x, expected %I64x\n", OWN_BITS, server_bits,
               rows[i], got_lp, want_lp);
        }
        if (sfs)
            ISimpleFrameSite_Release(sfs);
    }

    hr = invoke(disp, L"Quit", DISPATCH_METHOD, NULL, 0, &result);
    ok(hr == S_OK, "%ld->%ld: Quit 0x%08lx\n", OWN_BITS, server_bits, hr);
    VariantClear(&result);
    IDispatch_Release(disp);
}

/* Runs EXE in MODE with this console's output and returns its exit code; a child still running after 15 s is ended
   and reported (exit code 0xDEAD) */
static DWORD run_and_wait(const WCHAR *exe, const WCHAR *mode)
{
    WCHAR cmd[MAX_PATH + 64];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD code = 0xDEAD;

    _snwprintf(cmd, ARRAYSIZE(cmd), L"\"%s\" CrossBitness %s", exe, mode);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessW(exe, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi))
    {
        trace("CreateProcess %ls: %lu\n", exe, GetLastError());
        return 0xDEAD;
    }
    if (WaitForSingleObject(pi.hProcess, 15000) != WAIT_OBJECT_0)
    {
        ok(0, "%ls %ls still running after 15 s: ended\n", exe, mode);
        TerminateProcess(pi.hProcess, 0xDEAD);
        WaitForSingleObject(pi.hProcess, 5000);
    }
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return code;
}

/* TRUE if KEY exists under HKCR in the registry view VIEW */
static BOOL key_left(const WCHAR *key, REGSAM view)
{
    HKEY hkey;

    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, key, 0, KEY_READ | view, &hkey))
        return FALSE;
    RegCloseKey(hkey);
    return TRUE;
}

/* Nothing of either registration is left, in either registry view */
static void check_leftovers(void)
{
    static const REGSAM views[] = { KEY_WOW64_64KEY, KEY_WOW64_32KEY };
    WCHAR guid[40], keys[6][64];
    ULONG i, v;

    StringFromGUID2(&CLSID_Xb32, guid, ARRAYSIZE(guid));
    _snwprintf(keys[0], ARRAYSIZE(keys[0]), L"CLSID\\%s", guid);
    StringFromGUID2(&CLSID_Xb64, guid, ARRAYSIZE(guid));
    _snwprintf(keys[1], ARRAYSIZE(keys[1]), L"CLSID\\%s", guid);
    StringFromGUID2(&IID_IXbTest, guid, ARRAYSIZE(guid));
    _snwprintf(keys[2], ARRAYSIZE(keys[2]), L"Interface\\%s", guid);
    StringFromGUID2(&LIBID_Wow64ComXbit, guid, ARRAYSIZE(guid));
    _snwprintf(keys[3], ARRAYSIZE(keys[3]), L"TypeLib\\%s", guid);
    wcscpy(keys[4], L"Wow64Com.Xb32");
    wcscpy(keys[5], L"Wow64Com.Xb64");
    for (v = 0; v < ARRAYSIZE(views); v++)
        for (i = 0; i < ARRAYSIZE(keys); i++)
            ok(!key_left(keys[i], views[v]), "HKCR\\%ls left in the %s view\n", keys[i], v ? "32-bit" : "64-bit");
}

START_TEST(CrossBitness)
{
    WCHAR exe32[MAX_PATH], exe64[MAX_PATH];
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    BOOL have32, have64;

    if (argc >= 3 && !strcmp(argv[2], "server"))
    {
        run_server();
        return;
    }
    if (argc >= 3 && (!strcmp(argv[2], "regserver") || !strcmp(argv[2], "unregserver")))
    {
        ExitProcess(register_server(!strcmp(argv[2], "unregserver")));
    }
    if (argc >= 3 && !strcmp(argv[2], "client"))
    {
        /* the PE32 build as the client of both servers, started by the x64 test: its failures are its exit code */
        CoInitialize(NULL);
        test_server(&CLSID_Xb32, 32);
        test_server(&CLSID_Xb64, 64);
        CoUninitialize();
        ExitProcess(winetest_failures);
    }

    /* the PE32 build in SysWOW64, the 64-bit build in the test directory */
    if (!GetSystemWow64DirectoryW(exe32, ARRAYSIZE(exe32)))
    {
        skip("no SysWOW64: %lu\n", GetLastError());
        return;
    }
    wcscat(exe32, L"\\" EXE_NAME);
    GetWindowsDirectoryW(exe64, ARRAYSIZE(exe64));
    wcscat(exe64, L"\\bin\\" EXE_NAME);
    have32 = GetFileAttributesW(exe32) != INVALID_FILE_ATTRIBUTES;
    have64 = GetFileAttributesW(exe64) != INVALID_FILE_ATTRIBUTES;
    ok(have32, "%ls is missing\n", exe32);
    ok(have64, "%ls is missing\n", exe64);

    if (have32) ok(run_and_wait(exe32, L"regserver") == 0, "32-bit registration failed\n");
    if (have64) ok(run_and_wait(exe64, L"regserver") == 0, "64-bit registration failed\n");

    CoInitialize(NULL);
    if (have32) test_server(&CLSID_Xb32, 32);
    if (have64) test_server(&CLSID_Xb64, 64);
    CoUninitialize();

    /* the other two directions: the PE32 build as the client, from the x64 test */
    if (OWN_BITS == 64 && have32 && have64)
    {
        DWORD failures = run_and_wait(exe32, L"client");
        ok(failures == 0, "the 32-bit client had %lu failures\n", failures);
    }

    /* "CrossBitness keep" leaves both servers registered (for a script host) */
    if (argc >= 3 && !strcmp(argv[2], "keep"))
        return;
    if (have32) ok(run_and_wait(exe32, L"unregserver") == 0, "32-bit unregistration failed\n");
    if (have64) ok(run_and_wait(exe64, L"unregserver") == 0, "64-bit unregistration failed\n");
    if (have32 && have64)
        check_leftovers();
}
