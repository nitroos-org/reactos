/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     rpcss: a registration of the running object table (IrotRevoke) and of a class object
 *              (irpcss_server_revoke) is revoked through its own context handle and its own cookie only: a cookie
 *              of another registration with a handle that stands for a different one is refused, and both
 *              registrations still work
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The running object table is reached through the entry points combase exports for ole32 (InternalIrot*), the
 * class objects through the client stub of rpcss's irpcss interface. What Windows does with a cookie that does not
 * belong to the handle is not recorded: verify on the Windows reference (its running object table through
 * IRunningObjectTable::Register / Revoke can not be asked this: the rows need the raw interface).
 */

#include <apitest.h>
#include <stdio.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <rpc.h>
#include <rpcndr.h>

#include "irpcss_c.h"

void __RPC_FAR * __RPC_USER MIDL_user_allocate(SIZE_T len)
{
    return HeapAlloc(GetProcessHeap(), 0, len);
}

void __RPC_USER MIDL_user_free(void __RPC_FAR *ptr)
{
    HeapFree(GetProcessHeap(), 0, ptr);
}

/* ---------------------------------------------------------------- running object table */

typedef struct
{
    ULONG ulCntData;
    BYTE abData[16];
} RotData;

typedef HRESULT (WINAPI *PFN_REGISTER)(const void *moniker_data, const void *object, const void *moniker,
                                       const FILETIME *time, DWORD flags, DWORD *cookie, void **ctxt_handle);
typedef HRESULT (WINAPI *PFN_REVOKE)(DWORD cookie, void **ctxt_handle, void **object, void **moniker);
typedef HRESULT (WINAPI *PFN_ISRUNNING)(const void *moniker_data);

static PFN_REGISTER pRegister;
static PFN_REVOKE pRevoke;
static PFN_ISRUNNING pIsRunning;

static void MakeData(RotData *Data, BYTE Tag)
{
    GUID Unique;
    ULONG i;

    CoCreateGuid(&Unique);
    Data->ulCntData = sizeof(Data->abData);
    memcpy(Data->abData, &Unique, sizeof(Unique));
    for (i = sizeof(Unique); i < sizeof(Data->abData); i++)
        Data->abData[i] = Tag;
}

static HRESULT RegisterOne(RotData *Moniker, RotData *Object, DWORD *Cookie, void **Ctxt)
{
    FILETIME Time;

    GetSystemTimeAsFileTime(&Time);
    *Cookie = 0;
    *Ctxt = NULL;
    return pRegister(Moniker, Object, Moniker, &Time, 0, Cookie, Ctxt);
}

static void TestRot(void)
{
    RotData MonikerA, MonikerB, ObjectA, ObjectB;
    DWORD CookieA, CookieB;
    void *CtxtA, *CtxtB, *Obj = NULL, *Mk = NULL;
    HRESULT hr;
    BOOL Mismatch;

    pRegister = (PFN_REGISTER)GetProcAddress(GetModuleHandleW(L"combase.dll"), "InternalIrotRegister");
    pRevoke = (PFN_REVOKE)GetProcAddress(GetModuleHandleW(L"combase.dll"), "InternalIrotRevoke");
    pIsRunning = (PFN_ISRUNNING)GetProcAddress(GetModuleHandleW(L"combase.dll"), "InternalIrotIsRunning");
    if (!pRegister || !pRevoke || !pIsRunning)
    {
        skip("combase does not export InternalIrotRegister/Revoke/IsRunning\n");
        return;
    }

    MakeData(&MonikerA, 'a');
    MakeData(&MonikerB, 'b');
    MakeData(&ObjectA, 'A');
    MakeData(&ObjectB, 'B');

    hr = RegisterOne(&MonikerA, &ObjectA, &CookieA, &CtxtA);
    ok(SUCCEEDED(hr) && CtxtA != NULL, "IrotRegister A: 0x%08lx, handle %p\n", hr, CtxtA);
    if (FAILED(hr) || !CtxtA)
        return;
    hr = RegisterOne(&MonikerB, &ObjectB, &CookieB, &CtxtB);
    ok(SUCCEEDED(hr) && CtxtB != NULL, "IrotRegister B: 0x%08lx, handle %p\n", hr, CtxtB);
    if (FAILED(hr) || !CtxtB)
    {
        pRevoke(CookieA, &CtxtA, &Obj, &Mk);
        return;
    }
    ok(CookieA != CookieB, "both registrations got the cookie %lu\n", CookieA);
    ok(pIsRunning(&MonikerA) == S_OK, "A is not running\n");
    ok(pIsRunning(&MonikerB) == S_OK, "B is not running\n");

    /* the cookie of B with the handle of A: refused, nothing is revoked, the handle of A is still A's */
    hr = pRevoke(CookieB, &CtxtA, &Obj, &Mk);
    Mismatch = SUCCEEDED(hr);
    ok(FAILED(hr), "revoking the cookie of B through the handle of A returned 0x%08lx\n", hr);
    ok(CtxtA != NULL || Mismatch, "the handle of A was cleared by a refused revoke\n");
    ok(pIsRunning(&MonikerB) == S_OK, "B is not running after the refused revoke\n");
    ok(pIsRunning(&MonikerA) == S_OK, "A is not running after the refused revoke\n");

    if (Mismatch)
    {
        /* the revoke of another registration went through: its handle (B's) points at a revoked entry and A's
           handle was dropped: nothing more to do with them (a revoke through B's handle would free it again) */
        skip("a foreign cookie was accepted: not revoking A and B again\n");
        return;
    }

    /* each registration is revoked through its own handle and cookie, and is gone afterwards */
    hr = pRevoke(CookieA, &CtxtA, &Obj, &Mk);
    ok(hr == S_OK, "revoke A: 0x%08lx\n", hr);
    ok(CtxtA == NULL, "revoke A left the handle (%p)\n", CtxtA);
    ok(pIsRunning(&MonikerA) == S_FALSE, "A is still running after its revoke\n");
    ok(pIsRunning(&MonikerB) == S_OK, "B is not running after the revoke of A\n");
    hr = pRevoke(CookieB, &CtxtB, &Obj, &Mk);
    ok(hr == S_OK, "revoke B: 0x%08lx\n", hr);
    ok(CtxtB == NULL, "revoke B left the handle (%p)\n", CtxtB);
    ok(pIsRunning(&MonikerB) == S_FALSE, "B is still running after its revoke\n");
}

/* ---------------------------------------------------------------- class objects (irpcss) */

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

typedef struct
{
    ULONG ulCntData;
    BYTE abData[8];
} ClassObject;

static BOOL ClassIsRegistered(handle_t Binding, const GUID *Clsid)
{
    PMInterfacePointer Object = NULL;
    HRESULT hr = irpcss_get_class_object(Binding, Clsid, &Object);

    if (Object)
        MIDL_user_free(Object);
    return hr == S_OK;
}

static void TestClasses(void)
{
    handle_t Binding = IrpcssBinding();
    GUID ClsidX, ClsidY;
    ClassObject Object;
    unsigned int CookieX = 0, CookieY = 0;
    IrpcssContextHandle CtxtX = NULL, CtxtY = NULL;
    HRESULT hr;
    BOOL Mismatch;

    if (!Binding)
    {
        skip("no binding to irpcss\n");
        return;
    }

    CoCreateGuid(&ClsidX);
    CoCreateGuid(&ClsidY);
    Object.ulCntData = sizeof(Object.abData);
    memset(Object.abData, 0x5a, sizeof(Object.abData));

    hr = irpcss_server_register(Binding, &ClsidX, REGCLS_MULTIPLEUSE, (PMInterfacePointer)&Object, &CookieX, &CtxtX);
    ok(hr == S_OK && CtxtX != NULL, "irpcss_server_register X: 0x%08lx, handle %p\n", hr, CtxtX);
    if (hr != S_OK || !CtxtX)
        goto done;
    hr = irpcss_server_register(Binding, &ClsidY, REGCLS_MULTIPLEUSE, (PMInterfacePointer)&Object, &CookieY, &CtxtY);
    ok(hr == S_OK && CtxtY != NULL, "irpcss_server_register Y: 0x%08lx, handle %p\n", hr, CtxtY);
    if (hr != S_OK || !CtxtY)
    {
        irpcss_server_revoke(Binding, CookieX, &CtxtX);
        goto done;
    }
    ok(CookieX != CookieY, "both registrations got the cookie %u\n", CookieX);
    ok(ClassIsRegistered(Binding, &ClsidX), "class X is not registered\n");
    ok(ClassIsRegistered(Binding, &ClsidY), "class Y is not registered\n");

    /* the cookie of Y with the handle of X: refused, nothing is revoked, the handle of X is still X's */
    hr = irpcss_server_revoke(Binding, CookieY, &CtxtX);
    Mismatch = (hr == S_OK);
    ok(hr != S_OK, "revoking the cookie of Y through the handle of X returned 0x%08lx\n", hr);
    ok(CtxtX != NULL || Mismatch, "the handle of X was cleared by a refused revoke\n");
    ok(ClassIsRegistered(Binding, &ClsidY), "class Y is not registered after the refused revoke\n");
    ok(ClassIsRegistered(Binding, &ClsidX), "class X is not registered after the refused revoke\n");

    if (Mismatch)
    {
        /* X's registration is left behind with no handle; Y's handle is still held (its rundown finds no cookie) */
        irpcss_server_revoke(Binding, CookieY, &CtxtY);
        skip("a foreign cookie was accepted: class X stays registered until the process ends\n");
        goto done;
    }

    hr = irpcss_server_revoke(Binding, CookieX, &CtxtX);
    ok(hr == S_OK, "revoke X: 0x%08lx\n", hr);
    ok(CtxtX == NULL, "revoke X left the handle (%p)\n", CtxtX);
    ok(!ClassIsRegistered(Binding, &ClsidX), "class X is still registered after its revoke\n");
    ok(ClassIsRegistered(Binding, &ClsidY), "class Y is not registered after the revoke of X\n");
    hr = irpcss_server_revoke(Binding, CookieY, &CtxtY);
    ok(hr == S_OK, "revoke Y: 0x%08lx\n", hr);
    ok(!ClassIsRegistered(Binding, &ClsidY), "class Y is still registered after its revoke\n");

done:
    RpcBindingFree(&Binding);
}

/* ---------------------------------------------------------------- handles of the two interfaces */

static DWORD IrpcssRevokeRaw(handle_t Binding, unsigned int Cookie, IrpcssContextHandle *pCtxt)
{
    DWORD Err;

    RpcTryExcept
    {
        Err = (DWORD)irpcss_server_revoke(Binding, Cookie, pCtxt);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Err = 0x40000000 + RpcExceptionCode();
    }
    RpcEndExcept;
    return Err;
}

/* The running object table (a strict context handle of the irot interface) and the class objects (irpcss) both live in
   rpcss: the handle of one is not a handle of the other. The runtime refuses it, and the registrations stay as they
   were. (The guard of a strict handle is the interface, which is all the runtime can tell apart.) */
static void TestCrossInterface(void)
{
    handle_t Binding;
    RotData Moniker, Object;
    ClassObject Class;
    GUID Clsid;
    DWORD CookieM = 0;
    unsigned int CookieX = 0;
    void *CtxtM = NULL, *Obj = NULL, *Mk = NULL;
    IrpcssContextHandle CtxtX = NULL;
    HRESULT hr;
    DWORD Err;

    if (!pRegister || !pRevoke || !pIsRunning)
    {
        skip("no running object table entry points\n");
        return;
    }
    Binding = IrpcssBinding();
    if (!Binding)
    {
        skip("no binding to irpcss\n");
        return;
    }

    MakeData(&Moniker, 'm');
    MakeData(&Object, 'M');
    CoCreateGuid(&Clsid);
    Class.ulCntData = sizeof(Class.abData);
    memset(Class.abData, 0x5a, sizeof(Class.abData));

    hr = RegisterOne(&Moniker, &Object, &CookieM, &CtxtM);
    ok(SUCCEEDED(hr) && CtxtM != NULL, "IrotRegister: 0x%08lx, handle %p\n", hr, CtxtM);
    if (FAILED(hr) || !CtxtM)
        goto done;
    hr = irpcss_server_register(Binding, &Clsid, REGCLS_MULTIPLEUSE, (PMInterfacePointer)&Class, &CookieX, &CtxtX);
    ok(hr == S_OK && CtxtX != NULL, "irpcss_server_register: 0x%08lx, handle %p\n", hr, CtxtX);
    if (hr != S_OK || !CtxtX)
    {
        pRevoke(CookieM, &CtxtM, &Obj, &Mk);
        goto done;
    }

    /* the handle of a class registration through IrotRevoke */
    hr = pRevoke(CookieX, (void **)&CtxtX, &Obj, &Mk);
    ok(FAILED(hr), "IrotRevoke with the handle of a class registration returned 0x%08lx\n", hr);
    ok(CtxtX != NULL, "the handle of the class registration was cleared by IrotRevoke\n");

    /* the handle of a running object through irpcss_server_revoke */
    Err = IrpcssRevokeRaw(Binding, CookieM, (IrpcssContextHandle *)&CtxtM);
    ok(Err != S_OK, "irpcss_server_revoke with the handle of a running object returned 0x%08lx\n", Err);
    ok(CtxtM != NULL, "the handle of the running object was cleared by irpcss_server_revoke\n");

    /* both registrations are still there and are revoked through their own handles */
    ok(pIsRunning(&Moniker) == S_OK, "the running object is gone after the foreign revoke\n");
    ok(ClassIsRegistered(Binding, &Clsid), "the class is gone after the foreign revoke\n");
    if (CtxtM)
    {
        hr = pRevoke(CookieM, &CtxtM, &Obj, &Mk);
        ok(hr == S_OK, "revoke of the running object: 0x%08lx\n", hr);
    }
    if (CtxtX)
    {
        hr = irpcss_server_revoke(Binding, CookieX, &CtxtX);
        ok(hr == S_OK, "revoke of the class: 0x%08lx\n", hr);
    }
    ok(pIsRunning(&Moniker) == S_FALSE, "the running object is still there after its revoke\n");
    ok(!ClassIsRegistered(Binding, &Clsid), "the class is still there after its revoke\n");

done:
    RpcBindingFree(&Binding);
}

START_TEST(RpcssRevoke)
{
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    TestRot();
    TestClasses();
    TestCrossInterface();
    CoUninitialize();
}
