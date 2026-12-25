/*
 * PROJECT:     ReactOS Windows.Security.EnterpriseData
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The WinRT class ProtectionPolicyManager on a system without information protection
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Word and Excel 2016 ask this class whether enterprise data protection is in use while they
 * start, and abort when the class is not registered. This system has no information protection
 * policy: no identity is managed and nothing restricts a transfer. The answers, including those
 * that look odd for such a system, are those of Windows on a machine joined to no domain or
 * directory. What was not observed there fails with E_NOTIMPL.
 *
 * Interface ids, method order and enumeration values are those of
 * Windows.Security.EnterpriseData.idl in the public Windows SDK (10.0.19041).
 */

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "objbase.h"
#include "initguid.h"
#include "inspectable.h"
#include "activation.h"
#include "winstring.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(enterprisedata);

static const WCHAR class_name[] = L"Windows.Security.EnterpriseData.ProtectionPolicyManager";

/* IProtectionPolicyManagerStatics {C0BFFC66-8C3D-4D56-8804-C68F0AD32EC5} */
static const GUID IID_IProtectionPolicyManagerStatics =
    {0xc0bffc66, 0x8c3d, 0x4d56, {0x88, 0x04, 0xc6, 0x8f, 0x0a, 0xd3, 0x2e, 0xc5}};
/* IProtectionPolicyManagerStatics2 {B68F9A8C-39E0-4649-B2E4-070AB8A579B3} */
static const GUID IID_IProtectionPolicyManagerStatics2 =
    {0xb68f9a8c, 0x39e0, 0x4649, {0xb2, 0xe4, 0x07, 0x0a, 0xb8, 0xa5, 0x79, 0xb3}};

/* IThreadNetworkContext {FA4EA8E9-EF13-405A-B12C-D7348C6F41FC}, which has no methods of its own */
static const GUID IID_IThreadNetworkContext =
    {0xfa4ea8e9, 0xef13, 0x405a, {0xb1, 0x2c, 0xd7, 0x34, 0x8c, 0x6f, 0x41, 0xfc}};
/* Windows.Foundation.IClosable {30D5A829-7FA4-4026-83BB-D75BAE4EA99E} */
static const GUID IID_IThreadContextClosable =
    {0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}};

static const WCHAR context_name[] = L"Windows.Security.EnterpriseData.ThreadNetworkContext";

/* Windows.Security.EnterpriseData.ProtectionPolicyEvaluationResult and EnforcementLevel */
#define ProtectionPolicyEvaluationResult_Allowed 0
#define ProtectionPolicyEvaluationResult_Blocked 1
#define EnforcementLevel_NoProtection 0

typedef struct IStatics IStatics;
typedef struct IStatics2 IStatics2;

#define INSPECTABLE_METHODS(type) \
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(type *This, REFIID iid, void **out); \
    ULONG (STDMETHODCALLTYPE *AddRef)(type *This); \
    ULONG (STDMETHODCALLTYPE *Release)(type *This); \
    HRESULT (STDMETHODCALLTYPE *GetIids)(type *This, ULONG *count, IID **iids); \
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(type *This, HSTRING *name); \
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(type *This, TrustLevel *level)

/* Event registration tokens and DateTime are structures of one INT64 */
typedef struct
{
    INSPECTABLE_METHODS(IStatics);
    HRESULT (STDMETHODCALLTYPE *IsIdentityManaged)(IStatics *This, HSTRING identity, BOOLEAN *result);
    HRESULT (STDMETHODCALLTYPE *TryApplyProcessUIPolicy)(IStatics *This, HSTRING identity, BOOLEAN *result);
    HRESULT (STDMETHODCALLTYPE *ClearProcessUIPolicy)(IStatics *This);
    HRESULT (STDMETHODCALLTYPE *CreateCurrentThreadNetworkContext)(IStatics *This, HSTRING identity, void **result);
    HRESULT (STDMETHODCALLTYPE *GetPrimaryManagedIdentityForNetworkEndpointAsync)(IStatics *This, void *host, void **operation);
    HRESULT (STDMETHODCALLTYPE *RevokeContent)(IStatics *This, HSTRING identity);
    HRESULT (STDMETHODCALLTYPE *GetForCurrentView)(IStatics *This, void **manager);
    HRESULT (STDMETHODCALLTYPE *add_ProtectedAccessSuspending)(IStatics *This, void *handler, INT64 *token);
    HRESULT (STDMETHODCALLTYPE *remove_ProtectedAccessSuspending)(IStatics *This, INT64 token);
    HRESULT (STDMETHODCALLTYPE *add_ProtectedAccessResumed)(IStatics *This, void *handler, INT64 *token);
    HRESULT (STDMETHODCALLTYPE *remove_ProtectedAccessResumed)(IStatics *This, INT64 token);
    HRESULT (STDMETHODCALLTYPE *add_ProtectedContentRevoked)(IStatics *This, void *handler, INT64 *token);
    HRESULT (STDMETHODCALLTYPE *remove_ProtectedContentRevoked)(IStatics *This, INT64 token);
    HRESULT (STDMETHODCALLTYPE *CheckAccess)(IStatics *This, HSTRING source, HSTRING target, INT32 *result);
    HRESULT (STDMETHODCALLTYPE *RequestAccessAsync)(IStatics *This, HSTRING source, HSTRING target, void **operation);
} StaticsVtbl;

typedef struct
{
    INSPECTABLE_METHODS(IStatics2);
    HRESULT (STDMETHODCALLTYPE *HasContentBeenRevokedSince)(IStatics2 *This, HSTRING identity, INT64 since, BOOLEAN *result);
    HRESULT (STDMETHODCALLTYPE *CheckAccessForApp)(IStatics2 *This, HSTRING source, HSTRING package, INT32 *result);
    HRESULT (STDMETHODCALLTYPE *RequestAccessForAppAsync)(IStatics2 *This, HSTRING source, HSTRING package, void **operation);
    HRESULT (STDMETHODCALLTYPE *GetEnforcementLevel)(IStatics2 *This, HSTRING identity, INT32 *value);
    HRESULT (STDMETHODCALLTYPE *IsUserDecryptionAllowed)(IStatics2 *This, HSTRING identity, BOOLEAN *value);
    HRESULT (STDMETHODCALLTYPE *IsProtectionUnderLockRequired)(IStatics2 *This, HSTRING identity, BOOLEAN *value);
    HRESULT (STDMETHODCALLTYPE *add_PolicyChanged)(IStatics2 *This, void *handler, INT64 *token);
    HRESULT (STDMETHODCALLTYPE *remove_PolicyChanged)(IStatics2 *This, INT64 token);
    HRESULT (STDMETHODCALLTYPE *get_IsProtectionEnabled)(IStatics2 *This, BOOLEAN *value);
} Statics2Vtbl;

struct IStatics
{
    const StaticsVtbl *lpVtbl;
};

struct IStatics2
{
    const Statics2Vtbl *lpVtbl;
};

/* One object serves as the activation factory and as the statics: it lives as long as the DLL */
static struct
{
    IActivationFactory IActivationFactory_iface;
    IStatics statics;
    IStatics2 statics2;
    LONG ref;
} object;

static HRESULT object_query_interface(REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;

    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = &object.IActivationFactory_iface;
    else if (IsEqualGUID(iid, &IID_IProtectionPolicyManagerStatics))
        *out = &object.statics;
    else if (IsEqualGUID(iid, &IID_IProtectionPolicyManagerStatics2))
        *out = &object.statics2;
    else
    {
        FIXME("interface %s not implemented\n", debugstr_guid(iid));
        *out = NULL;
        return E_NOINTERFACE;
    }

    InterlockedIncrement(&object.ref);
    return S_OK;
}

static HRESULT object_get_iids(ULONG *count, IID **iids)
{
    IID *list = CoTaskMemAlloc(3 * sizeof(IID));

    if (!list)
        return E_OUTOFMEMORY;
    list[0] = IID_IActivationFactory;
    list[1] = IID_IProtectionPolicyManagerStatics;
    list[2] = IID_IProtectionPolicyManagerStatics2;
    *count = 3;
    *iids = list;
    return S_OK;
}

#define INSPECTABLE_IMPL(prefix, type) \
static HRESULT STDMETHODCALLTYPE prefix##_QueryInterface(type *This, REFIID iid, void **out) \
{ \
    return object_query_interface(iid, out); \
} \
static ULONG STDMETHODCALLTYPE prefix##_AddRef(type *This) \
{ \
    return InterlockedIncrement(&object.ref); \
} \
static ULONG STDMETHODCALLTYPE prefix##_Release(type *This) \
{ \
    return InterlockedDecrement(&object.ref); \
} \
static HRESULT STDMETHODCALLTYPE prefix##_GetIids(type *This, ULONG *count, IID **iids) \
{ \
    return object_get_iids(count, iids); \
} \
static HRESULT STDMETHODCALLTYPE prefix##_GetRuntimeClassName(type *This, HSTRING *name) \
{ \
    return WindowsCreateString(class_name, ARRAYSIZE(class_name) - 1, name); \
} \
static HRESULT STDMETHODCALLTYPE prefix##_GetTrustLevel(type *This, TrustLevel *level) \
{ \
    *level = BaseTrust; \
    return S_OK; \
}

INSPECTABLE_IMPL(factory, IActivationFactory)
INSPECTABLE_IMPL(statics, IStatics)
INSPECTABLE_IMPL(statics2, IStatics2)

/* The class is used through its statics: the factory activates no instances */
static HRESULT STDMETHODCALLTYPE factory_ActivateInstance(IActivationFactory *This, IInspectable **instance)
{
    TRACE("(%p)\n", instance);
    *instance = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

static HRESULT get_false(BOOLEAN *value)
{
    if (!value)
        return E_POINTER;
    *value = FALSE;
    return S_OK;
}

/*
 * The object that stands for the network access of a thread on behalf of an identity. No identity
 * is managed, so creating and closing it change nothing.
 */
typedef struct ThreadContext ThreadContext;
typedef struct ContextClosable ContextClosable;

typedef struct
{
    INSPECTABLE_METHODS(ThreadContext);
} ThreadContextVtbl;

typedef struct
{
    INSPECTABLE_METHODS(ContextClosable);
    HRESULT (STDMETHODCALLTYPE *Close)(ContextClosable *This);
} ContextClosableVtbl;

struct ContextClosable
{
    const ContextClosableVtbl *lpVtbl;
};

struct ThreadContext
{
    const ThreadContextVtbl *lpVtbl;
    ContextClosable closable;
    LONG ref;
};

static HRESULT context_query_interface(ThreadContext *context, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;

    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IThreadNetworkContext))
        *out = context;
    else if (IsEqualGUID(iid, &IID_IThreadContextClosable))
        *out = &context->closable;
    else
    {
        FIXME("interface %s not implemented\n", debugstr_guid(iid));
        *out = NULL;
        return E_NOINTERFACE;
    }

    InterlockedIncrement(&context->ref);
    return S_OK;
}

static ULONG context_release(ThreadContext *context)
{
    ULONG ref = InterlockedDecrement(&context->ref);

    if (!ref)
        HeapFree(GetProcessHeap(), 0, context);
    return ref;
}

static HRESULT context_get_iids(ULONG *count, IID **iids)
{
    IID *list = CoTaskMemAlloc(2 * sizeof(IID));

    if (!list)
        return E_OUTOFMEMORY;
    list[0] = IID_IThreadNetworkContext;
    list[1] = IID_IThreadContextClosable;
    *count = 2;
    *iids = list;
    return S_OK;
}

#define CONTEXT_IMPL(prefix, type, context) \
static HRESULT STDMETHODCALLTYPE prefix##_QueryInterface(type *This, REFIID iid, void **out) \
{ \
    return context_query_interface(context, iid, out); \
} \
static ULONG STDMETHODCALLTYPE prefix##_AddRef(type *This) \
{ \
    return InterlockedIncrement(&(context)->ref); \
} \
static ULONG STDMETHODCALLTYPE prefix##_Release(type *This) \
{ \
    return context_release(context); \
} \
static HRESULT STDMETHODCALLTYPE prefix##_GetIids(type *This, ULONG *count, IID **iids) \
{ \
    return context_get_iids(count, iids); \
} \
static HRESULT STDMETHODCALLTYPE prefix##_GetRuntimeClassName(type *This, HSTRING *name) \
{ \
    return WindowsCreateString(context_name, ARRAYSIZE(context_name) - 1, name); \
} \
static HRESULT STDMETHODCALLTYPE prefix##_GetTrustLevel(type *This, TrustLevel *level) \
{ \
    *level = BaseTrust; \
    return S_OK; \
}

CONTEXT_IMPL(context, ThreadContext, This)
CONTEXT_IMPL(closable, ContextClosable, CONTAINING_RECORD(This, ThreadContext, closable))

static HRESULT STDMETHODCALLTYPE closable_Close(ContextClosable *This)
{
    TRACE("()\n");
    return S_OK;
}

static const ThreadContextVtbl context_vtbl =
{
    context_QueryInterface,
    context_AddRef,
    context_Release,
    context_GetIids,
    context_GetRuntimeClassName,
    context_GetTrustLevel,
};

static const ContextClosableVtbl closable_vtbl =
{
    closable_QueryInterface,
    closable_AddRef,
    closable_Release,
    closable_GetIids,
    closable_GetRuntimeClassName,
    closable_GetTrustLevel,
    closable_Close,
};

/* No event can be subscribed to: a missing handler is an invalid argument, any other fails */
static HRESULT refuse_handler(void *handler, HRESULT hr)
{
    return handler ? hr : E_INVALIDARG;
}

/* For the methods that need an object this system cannot have: nothing is managed */
static HRESULT no_object(void **out)
{
    if (!out)
        return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

/* IProtectionPolicyManagerStatics */
static HRESULT STDMETHODCALLTYPE statics_IsIdentityManaged(IStatics *This, HSTRING identity, BOOLEAN *result)
{
    TRACE("(%s, %p)\n", debugstr_w(WindowsGetStringRawBuffer(identity, NULL)), result);
    return get_false(result);
}

/* There is no policy for this or any identity, so none is applied to the process */
static HRESULT STDMETHODCALLTYPE statics_TryApplyProcessUIPolicy(IStatics *This, HSTRING identity, BOOLEAN *result)
{
    TRACE("(%s, %p)\n", debugstr_w(WindowsGetStringRawBuffer(identity, NULL)), result);
    return get_false(result);
}

static HRESULT STDMETHODCALLTYPE statics_ClearProcessUIPolicy(IStatics *This)
{
    TRACE("()\n");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE statics_CreateCurrentThreadNetworkContext(IStatics *This, HSTRING identity, void **result)
{
    ThreadContext *context;

    TRACE("(%s, %p)\n", debugstr_w(WindowsGetStringRawBuffer(identity, NULL)), result);
    if (!result)
        return E_POINTER;
    *result = NULL;
    if (!WindowsGetStringLen(identity))
        return E_NOTIMPL;

    context = HeapAlloc(GetProcessHeap(), 0, sizeof(*context));
    if (!context)
        return E_OUTOFMEMORY;
    context->lpVtbl = &context_vtbl;
    context->closable.lpVtbl = &closable_vtbl;
    context->ref = 1;
    *result = context;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE statics_GetPrimaryManagedIdentityForNetworkEndpointAsync(IStatics *This, void *host, void **operation)
{
    FIXME("(%p, %p) not implemented\n", host, operation);
    return no_object(operation);
}

static HRESULT STDMETHODCALLTYPE statics_RevokeContent(IStatics *This, HSTRING identity)
{
    FIXME("(%s) not implemented\n", debugstr_w(WindowsGetStringRawBuffer(identity, NULL)));
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE statics_GetForCurrentView(IStatics *This, void **manager)
{
    FIXME("(%p) not implemented\n", manager);
    return no_object(manager);
}

static HRESULT STDMETHODCALLTYPE statics_add_ProtectedAccessSuspending(IStatics *This, void *handler, INT64 *token)
{
    FIXME("(%p, %p) not implemented\n", handler, token);
    return refuse_handler(handler, E_NOTIMPL);
}

static HRESULT STDMETHODCALLTYPE statics_remove_ProtectedAccessSuspending(IStatics *This, INT64 token)
{
    TRACE("(%s)\n", wine_dbgstr_longlong(token));
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE statics_add_ProtectedAccessResumed(IStatics *This, void *handler, INT64 *token)
{
    FIXME("(%p, %p) not implemented\n", handler, token);
    return refuse_handler(handler, E_NOTIMPL);
}

static HRESULT STDMETHODCALLTYPE statics_remove_ProtectedAccessResumed(IStatics *This, INT64 token)
{
    TRACE("(%s)\n", wine_dbgstr_longlong(token));
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE statics_add_ProtectedContentRevoked(IStatics *This, void *handler, INT64 *token)
{
    FIXME("(%p, %p) not implemented\n", handler, token);
    return refuse_handler(handler, E_NOTIMPL);
}

static HRESULT STDMETHODCALLTYPE statics_remove_ProtectedContentRevoked(IStatics *This, INT64 token)
{
    TRACE("(%s)\n", wine_dbgstr_longlong(token));
    return S_OK;
}

/* No policy forbids a transfer between any two identities */
static HRESULT STDMETHODCALLTYPE statics_CheckAccess(IStatics *This, HSTRING source, HSTRING target, INT32 *result)
{
    TRACE("(%s, %s, %p)\n", debugstr_w(WindowsGetStringRawBuffer(source, NULL)),
          debugstr_w(WindowsGetStringRawBuffer(target, NULL)), result);
    if (!result)
        return E_POINTER;
    *result = ProtectionPolicyEvaluationResult_Allowed;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE statics_RequestAccessAsync(IStatics *This, HSTRING source, HSTRING target, void **operation)
{
    FIXME("(%p) not implemented\n", operation);
    return no_object(operation);
}

static const StaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_IsIdentityManaged,
    statics_TryApplyProcessUIPolicy,
    statics_ClearProcessUIPolicy,
    statics_CreateCurrentThreadNetworkContext,
    statics_GetPrimaryManagedIdentityForNetworkEndpointAsync,
    statics_RevokeContent,
    statics_GetForCurrentView,
    statics_add_ProtectedAccessSuspending,
    statics_remove_ProtectedAccessSuspending,
    statics_add_ProtectedAccessResumed,
    statics_remove_ProtectedAccessResumed,
    statics_add_ProtectedContentRevoked,
    statics_remove_ProtectedContentRevoked,
    statics_CheckAccess,
    statics_RequestAccessAsync,
};

/* IProtectionPolicyManagerStatics2 */
static HRESULT STDMETHODCALLTYPE statics2_HasContentBeenRevokedSince(IStatics2 *This, HSTRING identity, INT64 since, BOOLEAN *result)
{
    TRACE("(%s, %s, %p)\n", debugstr_w(WindowsGetStringRawBuffer(identity, NULL)), wine_dbgstr_longlong(since), result);
    if (!result)
        return E_POINTER;
    *result = FALSE;
    if (since)
        return E_NOTIMPL;
    /* Asked about the whole of time, Windows answers that content has been revoked */
    *result = TRUE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE statics2_CheckAccessForApp(IStatics2 *This, HSTRING source, HSTRING package, INT32 *result)
{
    const WCHAR *name = WindowsGetStringRawBuffer(package, NULL);

    TRACE("(%s, %s, %p)\n", debugstr_w(WindowsGetStringRawBuffer(source, NULL)), debugstr_w(name), result);
    if (!result)
        return E_POINTER;

    /* A package family name is a name and a publisher id joined by an underscore */
    if (wcschr(name, L'_'))
    {
        FIXME("package family %s not implemented\n", debugstr_w(name));
        return E_NOTIMPL;
    }
    *result = ProtectionPolicyEvaluationResult_Blocked;
    return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE statics2_RequestAccessForAppAsync(IStatics2 *This, HSTRING source, HSTRING package, void **operation)
{
    FIXME("(%p) not implemented\n", operation);
    return no_object(operation);
}

static HRESULT STDMETHODCALLTYPE statics2_GetEnforcementLevel(IStatics2 *This, HSTRING identity, INT32 *value)
{
    TRACE("(%s, %p)\n", debugstr_w(WindowsGetStringRawBuffer(identity, NULL)), value);
    if (!value)
        return E_POINTER;
    *value = EnforcementLevel_NoProtection;
    return S_OK;
}

/* Nothing is protected, so no policy keeps the user from reading it */
static HRESULT STDMETHODCALLTYPE statics2_IsUserDecryptionAllowed(IStatics2 *This, HSTRING identity, BOOLEAN *value)
{
    TRACE("(%s, %p)\n", debugstr_w(WindowsGetStringRawBuffer(identity, NULL)), value);
    if (!value)
        return E_POINTER;
    *value = TRUE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE statics2_IsProtectionUnderLockRequired(IStatics2 *This, HSTRING identity, BOOLEAN *value)
{
    TRACE("(%s, %p)\n", debugstr_w(WindowsGetStringRawBuffer(identity, NULL)), value);
    return get_false(value);
}

static HRESULT STDMETHODCALLTYPE statics2_add_PolicyChanged(IStatics2 *This, void *handler, INT64 *token)
{
    TRACE("(%p, %p)\n", handler, token);
    return refuse_handler(handler, CO_E_NOT_SUPPORTED);
}

static HRESULT STDMETHODCALLTYPE statics2_remove_PolicyChanged(IStatics2 *This, INT64 token)
{
    TRACE("(%s)\n", wine_dbgstr_longlong(token));
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE statics2_get_IsProtectionEnabled(IStatics2 *This, BOOLEAN *value)
{
    TRACE("(%p)\n", value);
    return get_false(value);
}

static const Statics2Vtbl statics2_vtbl =
{
    statics2_QueryInterface,
    statics2_AddRef,
    statics2_Release,
    statics2_GetIids,
    statics2_GetRuntimeClassName,
    statics2_GetTrustLevel,
    statics2_HasContentBeenRevokedSince,
    statics2_CheckAccessForApp,
    statics2_RequestAccessForAppAsync,
    statics2_GetEnforcementLevel,
    statics2_IsUserDecryptionAllowed,
    statics2_IsProtectionUnderLockRequired,
    statics2_add_PolicyChanged,
    statics2_remove_PolicyChanged,
    statics2_get_IsProtectionEnabled,
};

HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **factory)
{
    LPCWSTR name = WindowsGetStringRawBuffer(classid, NULL);

    TRACE("(%s, %p)\n", debugstr_w(name), factory);

    if (!factory)
        return E_POINTER;
    *factory = NULL;

    if (!name || _wcsicmp(name, class_name) != 0)
        return CLASS_E_CLASSNOTAVAILABLE;

    *factory = &object.IActivationFactory_iface;
    InterlockedIncrement(&object.ref);
    return S_OK;
}

/* The object is static and may be in use by anyone holding a reference: stay loaded */
HRESULT WINAPI DllCanUnloadNow(void)
{
    return S_FALSE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    switch (reason)
    {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(instance);
            object.IActivationFactory_iface.lpVtbl = (IActivationFactoryVtbl *)&factory_vtbl;
            object.statics.lpVtbl = &statics_vtbl;
            object.statics2.lpVtbl = &statics2_vtbl;
            object.ref = 1;
            break;
    }
    return TRUE;
}
