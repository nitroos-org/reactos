/*
 * PROJECT:     ReactOS AppXDeploymentClient
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The Windows.ApplicationModel.AppService.AppServiceConnection WinRT class, for a system without packages
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A program that wants to talk to the app service of an installed package (the Adobe Acrobat Reader
 * uninstaller starts a helper that does, to clear the notifications of the package) activates this class,
 * names the service and the package family and opens the connection. No package is installed on this system,
 * so OpenAsync returns an operation that has completed with the documented status AppNotInstalled and the
 * program goes on as it does for a package that is gone. A connection that was never opened takes no
 * message.
 *
 * The interfaces, their IIDs and the order of their methods are those of the public Windows SDK metadata
 * (Windows.ApplicationModel.AppService), the status values are the documented AppServiceConnectionStatus.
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

WINE_DEFAULT_DEBUG_CHANNEL(appx);

HRESULT appservice_get_activation_factory(const WCHAR *name, IActivationFactory **out);

static const WCHAR connection_class_name[] = L"Windows.ApplicationModel.AppService.AppServiceConnection";
static const WCHAR operation_class_name[] =
    L"Windows.Foundation.IAsyncOperation`1<Windows.ApplicationModel.AppService.AppServiceConnectionStatus>";

DEFINE_GUID(IID_IAppServiceConnection, 0x9dd474a2, 0x871f, 0x4d52, 0x89, 0xa9, 0x9e, 0x09, 0x05, 0x31, 0xbd, 0x27);
DEFINE_GUID(IID_IAppServiceConnection2, 0x8bdfcd5f, 0x2302, 0x4fbd, 0x80, 0x61, 0x52, 0x51, 0x1c, 0x2f, 0x8b, 0xf9);
DEFINE_GUID(IID_IClosable_, 0x30d5a829, 0x7fa4, 0x4026, 0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e);
DEFINE_GUID(IID_IAsyncInfo_AS, 0x00000036, 0x0000, 0x0000, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
/* The pinterface IID of IAsyncOperation<AppServiceConnectionStatus> (WinRT pinterface hash of its signature) */
DEFINE_GUID(IID_IAsyncOperation_Status, 0x0d0e6663, 0x2639, 0x5a9a, 0x9c, 0xbc, 0x30, 0xd7, 0xd4, 0xce, 0x53, 0x3b);

/* AppServiceConnectionStatus */
#define STATUS_APP_NOT_INSTALLED        1
#define STATUS_REMOTE_SYSTEM_UNAVAILABLE 5
/* AsyncStatus */
#define ASYNC_STATUS_COMPLETED 1
/* E_ILLEGAL_METHOD_CALL: the call does not fit the state of the object */
#define APPSERVICE_E_ILLEGAL_METHOD_CALL ((HRESULT)0x8000000EL)

typedef struct object object;
typedef struct
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(object *This, REFIID iid, void **out);
    ULONG (STDMETHODCALLTYPE *AddRef)(object *This);
    ULONG (STDMETHODCALLTYPE *Release)(object *This);
    HRESULT (STDMETHODCALLTYPE *GetIids)(object *This, ULONG *count, IID **iids);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(object *This, HSTRING *name);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(object *This, TrustLevel *level);
} object_vtbl;

struct object
{
    const object_vtbl *vtbl;
};

typedef struct
{
    const void *const *vtbl;
} handler_object;

typedef HRESULT (STDMETHODCALLTYPE *handler_invoke)(handler_object *This, object *operation, int status);

static HRESULT get_trust_level(TrustLevel *level)
{
    if (!level)
        return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT get_iids(const GUID *const *list, ULONG count, ULONG *out_count, IID **iids)
{
    IID *copy;
    ULONG i;

    if (!out_count || !iids)
        return E_POINTER;
    copy = CoTaskMemAlloc(count * sizeof(IID));
    if (!copy)
        return E_OUTOFMEMORY;
    for (i = 0; i < count; i++)
        copy[i] = *list[i];
    *out_count = count;
    *iids = copy;
    return S_OK;
}

/* ---- IAsyncOperation<AppServiceConnectionStatus> that has completed, and its IAsyncInfo ---- */

typedef struct
{
    object operation_iface;   /* IAsyncOperation<AppServiceConnectionStatus> */
    object info_iface;        /* IAsyncInfo */
    LONG ref;
    int result;
    handler_object *completed;
} status_operation;

static status_operation *op_from_op(object *iface)
{
    return CONTAINING_RECORD(iface, status_operation, operation_iface);
}

static status_operation *op_from_info(object *iface)
{
    return CONTAINING_RECORD(iface, status_operation, info_iface);
}

static HRESULT op_query_interface(status_operation *This, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IAsyncOperation_Status))
        *out = &This->operation_iface;
    else if (IsEqualGUID(iid, &IID_IAsyncInfo_AS))
        *out = &This->info_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&This->ref);
    return S_OK;
}

static ULONG op_release(status_operation *This)
{
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
    {
        if (This->completed)
            ((ULONG (STDMETHODCALLTYPE *)(handler_object *))This->completed->vtbl[2])(This->completed);
        HeapFree(GetProcessHeap(), 0, This);
    }
    return ref;
}

static HRESULT STDMETHODCALLTYPE op_GetIids(object *iface, ULONG *count, IID **iids)
{
    static const GUID *const list[] = { &IID_IAsyncInfo_AS };
    return get_iids(list, ARRAYSIZE(list), count, iids);
}

static HRESULT STDMETHODCALLTYPE op_GetRuntimeClassName(object *iface, HSTRING *name)
{
    if (!name)
        return E_POINTER;
    return WindowsCreateString(operation_class_name, ARRAYSIZE(operation_class_name) - 1, name);
}

static HRESULT STDMETHODCALLTYPE op_GetTrustLevel(object *iface, TrustLevel *level)
{
    return get_trust_level(level);
}

static HRESULT STDMETHODCALLTYPE aop_QueryInterface(object *iface, REFIID iid, void **out)
{
    return op_query_interface(op_from_op(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE aop_AddRef(object *iface)
{
    return InterlockedIncrement(&op_from_op(iface)->ref);
}

static ULONG STDMETHODCALLTYPE aop_Release(object *iface)
{
    return op_release(op_from_op(iface));
}

static HRESULT STDMETHODCALLTYPE aop_put_Completed(object *iface, handler_object *handler)
{
    status_operation *This = op_from_op(iface);

    if (This->completed)
        return APPSERVICE_E_ILLEGAL_METHOD_CALL;
    if (!handler)
        return S_OK;
    ((ULONG (STDMETHODCALLTYPE *)(handler_object *))handler->vtbl[1])(handler);
    This->completed = handler;
    /* The operation is done: the handler runs now, as for any operation that completed before it was set */
    ((handler_invoke)handler->vtbl[3])(handler, iface, ASYNC_STATUS_COMPLETED);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aop_get_Completed(object *iface, handler_object **handler)
{
    status_operation *This = op_from_op(iface);

    if (!handler)
        return E_POINTER;
    *handler = This->completed;
    if (*handler)
        ((ULONG (STDMETHODCALLTYPE *)(handler_object *))(*handler)->vtbl[1])(*handler);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aop_GetResults(object *iface, int *result)
{
    if (!result)
        return E_POINTER;
    *result = op_from_op(iface)->result;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ainfo_QueryInterface(object *iface, REFIID iid, void **out)
{
    return op_query_interface(op_from_info(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE ainfo_AddRef(object *iface)
{
    return InterlockedIncrement(&op_from_info(iface)->ref);
}

static ULONG STDMETHODCALLTYPE ainfo_Release(object *iface)
{
    return op_release(op_from_info(iface));
}

static HRESULT STDMETHODCALLTYPE ainfo_get_Id(object *iface, UINT32 *id)
{
    if (!id)
        return E_POINTER;
    *id = 1;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ainfo_get_Status(object *iface, int *status)
{
    if (!status)
        return E_POINTER;
    *status = ASYNC_STATUS_COMPLETED;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ainfo_get_ErrorCode(object *iface, HRESULT *code)
{
    if (!code)
        return E_POINTER;
    *code = S_OK;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ainfo_Cancel(object *iface)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ainfo_Close(object *iface)
{
    return S_OK;
}

static const struct
{
    object_vtbl base;
    void *methods[3];
} aop_vtbl =
{
    { aop_QueryInterface, aop_AddRef, aop_Release, op_GetIids, op_GetRuntimeClassName, op_GetTrustLevel },
    { (void *)aop_put_Completed, (void *)aop_get_Completed, (void *)aop_GetResults },
};

static const struct
{
    object_vtbl base;
    void *methods[5];
} ainfo_vtbl =
{
    { ainfo_QueryInterface, ainfo_AddRef, ainfo_Release, op_GetIids, op_GetRuntimeClassName, op_GetTrustLevel },
    { (void *)ainfo_get_Id, (void *)ainfo_get_Status, (void *)ainfo_get_ErrorCode, (void *)ainfo_Cancel,
      (void *)ainfo_Close },
};

/* The answer of an open: the call succeeds and the operation has completed with Status */
static HRESULT completed_operation(int result, void **operation)
{
    status_operation *This;

    if (!operation)
        return E_POINTER;
    *operation = NULL;
    This = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*This));
    if (!This)
        return E_OUTOFMEMORY;
    This->operation_iface.vtbl = &aop_vtbl.base;
    This->info_iface.vtbl = &ainfo_vtbl.base;
    This->ref = 1;
    This->result = result;
    *operation = &This->operation_iface;
    return S_OK;
}

/* ---- the connection: IAppServiceConnection, IAppServiceConnection2 and IClosable ---- */

typedef struct
{
    object connection_iface;  /* IAppServiceConnection */
    object connection2_iface; /* IAppServiceConnection2 */
    object closable_iface;    /* IClosable */
    LONG ref;
    LONG next_token;
    HSTRING service_name;
    HSTRING package_family_name;
    IUnknown *user;
} connection;

static connection *conn_from_c(object *iface)
{
    return CONTAINING_RECORD(iface, connection, connection_iface);
}

static connection *conn_from_c2(object *iface)
{
    return CONTAINING_RECORD(iface, connection, connection2_iface);
}

static connection *conn_from_closable(object *iface)
{
    return CONTAINING_RECORD(iface, connection, closable_iface);
}

static HRESULT conn_query_interface(connection *This, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IAppServiceConnection))
        *out = &This->connection_iface;
    else if (IsEqualGUID(iid, &IID_IAppServiceConnection2))
        *out = &This->connection2_iface;
    else if (IsEqualGUID(iid, &IID_IClosable_))
        *out = &This->closable_iface;
    else
    {
        TRACE("%s not supported\n", debugstr_guid(iid));
        *out = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&This->ref);
    return S_OK;
}

static ULONG conn_release(connection *This)
{
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
    {
        WindowsDeleteString(This->service_name);
        WindowsDeleteString(This->package_family_name);
        if (This->user)
            This->user->lpVtbl->Release(This->user);
        HeapFree(GetProcessHeap(), 0, This);
    }
    return ref;
}

static HRESULT STDMETHODCALLTYPE conn_GetIids(object *iface, ULONG *count, IID **iids)
{
    static const GUID *const list[] = { &IID_IAppServiceConnection, &IID_IAppServiceConnection2, &IID_IClosable_ };
    return get_iids(list, ARRAYSIZE(list), count, iids);
}

static HRESULT STDMETHODCALLTYPE conn_GetRuntimeClassName(object *iface, HSTRING *name)
{
    if (!name)
        return E_POINTER;
    return WindowsCreateString(connection_class_name, ARRAYSIZE(connection_class_name) - 1, name);
}

static HRESULT STDMETHODCALLTYPE conn_GetTrustLevel(object *iface, TrustLevel *level)
{
    return get_trust_level(level);
}

static HRESULT STDMETHODCALLTYPE c_QueryInterface(object *iface, REFIID iid, void **out)
{
    return conn_query_interface(conn_from_c(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE c_AddRef(object *iface)
{
    return InterlockedIncrement(&conn_from_c(iface)->ref);
}

static ULONG STDMETHODCALLTYPE c_Release(object *iface)
{
    return conn_release(conn_from_c(iface));
}

static HRESULT get_string(HSTRING value, HSTRING *out)
{
    if (!out)
        return E_POINTER;
    /* A name that was never set is the empty string, as for every WinRT string property */
    return WindowsDuplicateString(value, out);
}

static HRESULT put_string(HSTRING *slot, HSTRING value)
{
    HSTRING copy;
    HRESULT hr = WindowsDuplicateString(value, &copy);

    if (FAILED(hr))
        return hr;
    WindowsDeleteString(*slot);
    *slot = copy;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE c_get_AppServiceName(object *iface, HSTRING *value)
{
    return get_string(conn_from_c(iface)->service_name, value);
}

static HRESULT STDMETHODCALLTYPE c_put_AppServiceName(object *iface, HSTRING value)
{
    return put_string(&conn_from_c(iface)->service_name, value);
}

static HRESULT STDMETHODCALLTYPE c_get_PackageFamilyName(object *iface, HSTRING *value)
{
    return get_string(conn_from_c(iface)->package_family_name, value);
}

static HRESULT STDMETHODCALLTYPE c_put_PackageFamilyName(object *iface, HSTRING value)
{
    return put_string(&conn_from_c(iface)->package_family_name, value);
}

static HRESULT STDMETHODCALLTYPE c_OpenAsync(object *iface, void **operation)
{
    connection *This = conn_from_c(iface);

    TRACE("service %s, package family %s: no package is installed\n",
          debugstr_hstring(This->service_name), debugstr_hstring(This->package_family_name));
    return completed_operation(STATUS_APP_NOT_INSTALLED, operation);
}

static HRESULT STDMETHODCALLTYPE c_SendMessageAsync(object *iface, void *message, void **operation)
{
    /* VERIFY ON ORACLE: the HRESULT of SendMessageAsync on a connection that was never opened */
    TRACE("(%p): the connection is not open\n", message);
    if (!operation)
        return E_POINTER;
    *operation = NULL;
    return APPSERVICE_E_ILLEGAL_METHOD_CALL;
}

static HRESULT add_handler(connection *This, void *handler, INT64 *token)
{
    if (!token)
        return E_POINTER;
    /* Nothing is ever raised: the token is all that the caller keeps */
    *token = InterlockedIncrement(&This->next_token);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE c_add_RequestReceived(object *iface, void *handler, INT64 *token)
{
    return add_handler(conn_from_c(iface), handler, token);
}

static HRESULT STDMETHODCALLTYPE c_remove_RequestReceived(object *iface, INT64 token)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE c_add_ServiceClosed(object *iface, void *handler, INT64 *token)
{
    return add_handler(conn_from_c(iface), handler, token);
}

static HRESULT STDMETHODCALLTYPE c_remove_ServiceClosed(object *iface, INT64 token)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE c2_QueryInterface(object *iface, REFIID iid, void **out)
{
    return conn_query_interface(conn_from_c2(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE c2_AddRef(object *iface)
{
    return InterlockedIncrement(&conn_from_c2(iface)->ref);
}

static ULONG STDMETHODCALLTYPE c2_Release(object *iface)
{
    return conn_release(conn_from_c2(iface));
}

static HRESULT STDMETHODCALLTYPE c2_OpenRemoteAsync(object *iface, void *request, void **operation)
{
    TRACE("(%p): there are no remote systems\n", request);
    return completed_operation(STATUS_REMOTE_SYSTEM_UNAVAILABLE, operation);
}

static HRESULT STDMETHODCALLTYPE c2_get_User(object *iface, IUnknown **user)
{
    connection *This = conn_from_c2(iface);

    if (!user)
        return E_POINTER;
    *user = This->user;
    if (*user)
        (*user)->lpVtbl->AddRef(*user);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE c2_put_User(object *iface, IUnknown *user)
{
    connection *This = conn_from_c2(iface);

    if (user)
        user->lpVtbl->AddRef(user);
    if (This->user)
        This->user->lpVtbl->Release(This->user);
    This->user = user;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE closable_QueryInterface(object *iface, REFIID iid, void **out)
{
    return conn_query_interface(conn_from_closable(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE closable_AddRef(object *iface)
{
    return InterlockedIncrement(&conn_from_closable(iface)->ref);
}

static ULONG STDMETHODCALLTYPE closable_Release(object *iface)
{
    return conn_release(conn_from_closable(iface));
}

static HRESULT STDMETHODCALLTYPE closable_Close(object *iface)
{
    return S_OK;
}

static const struct
{
    object_vtbl base;
    void *methods[10];
} c_vtbl =
{
    { c_QueryInterface, c_AddRef, c_Release, conn_GetIids, conn_GetRuntimeClassName, conn_GetTrustLevel },
    {
        (void *)c_get_AppServiceName,
        (void *)c_put_AppServiceName,
        (void *)c_get_PackageFamilyName,
        (void *)c_put_PackageFamilyName,
        (void *)c_OpenAsync,
        (void *)c_SendMessageAsync,
        (void *)c_add_RequestReceived,
        (void *)c_remove_RequestReceived,
        (void *)c_add_ServiceClosed,
        (void *)c_remove_ServiceClosed,
    },
};

static const struct
{
    object_vtbl base;
    void *methods[3];
} c2_vtbl =
{
    { c2_QueryInterface, c2_AddRef, c2_Release, conn_GetIids, conn_GetRuntimeClassName, conn_GetTrustLevel },
    { (void *)c2_OpenRemoteAsync, (void *)c2_get_User, (void *)c2_put_User },
};

static const struct
{
    object_vtbl base;
    void *methods[1];
} closable_vtbl =
{
    { closable_QueryInterface, closable_AddRef, closable_Release, conn_GetIids, conn_GetRuntimeClassName,
      conn_GetTrustLevel },
    { (void *)closable_Close },
};

/* ---- the activation factory: static, lives as long as the DLL ---- */

static struct
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
} factory;

static HRESULT STDMETHODCALLTYPE factory_QueryInterface(IActivationFactory *This, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IActivationFactory))
    {
        *out = This;
        InterlockedIncrement(&factory.ref);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE factory_AddRef(IActivationFactory *This)
{
    return InterlockedIncrement(&factory.ref);
}

static ULONG STDMETHODCALLTYPE factory_Release(IActivationFactory *This)
{
    return InterlockedDecrement(&factory.ref);
}

static HRESULT STDMETHODCALLTYPE factory_GetIids(IActivationFactory *This, ULONG *count, IID **iids)
{
    static const GUID *const list[] = { &IID_IActivationFactory };
    return get_iids(list, ARRAYSIZE(list), count, iids);
}

static HRESULT STDMETHODCALLTYPE factory_GetRuntimeClassName(IActivationFactory *This, HSTRING *name)
{
    if (!name)
        return E_POINTER;
    return WindowsCreateString(connection_class_name, ARRAYSIZE(connection_class_name) - 1, name);
}

static HRESULT STDMETHODCALLTYPE factory_GetTrustLevel(IActivationFactory *This, TrustLevel *level)
{
    return get_trust_level(level);
}

static HRESULT STDMETHODCALLTYPE factory_ActivateInstance(IActivationFactory *This, IInspectable **instance)
{
    connection *conn;

    TRACE("(%p)\n", instance);
    if (!instance)
        return E_POINTER;
    *instance = NULL;
    conn = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*conn));
    if (!conn)
        return E_OUTOFMEMORY;
    conn->connection_iface.vtbl = &c_vtbl.base;
    conn->connection2_iface.vtbl = &c2_vtbl.base;
    conn->closable_iface.vtbl = &closable_vtbl.base;
    conn->ref = 1;
    *instance = (IInspectable *)&conn->connection_iface;
    return S_OK;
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

HRESULT appservice_get_activation_factory(const WCHAR *name, IActivationFactory **out)
{
    if (!name || _wcsicmp(name, connection_class_name) != 0)
        return CLASS_E_CLASSNOTAVAILABLE;

    /* Static, set up on first use (a plain store: the same values from every thread) */
    factory.IActivationFactory_iface.lpVtbl = (IActivationFactoryVtbl *)&factory_vtbl;
    if (!factory.ref)
        InterlockedCompareExchange(&factory.ref, 1, 0);
    *out = &factory.IActivationFactory_iface;
    InterlockedIncrement(&factory.ref);
    return S_OK;
}
