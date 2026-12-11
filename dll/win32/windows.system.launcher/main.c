/*
 * PROJECT:     ReactOS Windows.System.Launcher
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The WinRT class that opens a URI with the program registered for its scheme
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Slice A1: LaunchUriAsync only. Apps (Spotify's "Log in") call it with a URI that may come
 * from a server, so the URI is checked before the shell sees it:
 *  - it must be a absolute URI with a scheme of two or more characters whose registry key
 *    (HKCR\<scheme>) has a "URL Protocol" value, i.e. a registered protocol handler;
 *  - file: is refused, and so is anything that is not a scheme (a bare path, a drive letter);
 *  - it is passed to ShellExecuteEx as the single file name with the plain "open" verb;
 *    a URI with a character that could end a quoted argument or start another (quote, white
 *    space, control character) is refused instead of being handed over;
 *  - its length is bounded.
 * The result is FALSE whenever nothing was started. The file and options variants return
 * E_NOTIMPL.
 */

#include <stdarg.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winreg.h"
#include "shellapi.h"
#include "objbase.h"
#include "initguid.h"
#include "inspectable.h"
#include "activation.h"
#include "winstring.h"
#include "wine/debug.h"

#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"

WINE_DEFAULT_DEBUG_CHANNEL(launcher);

static const WCHAR class_name[] = L"Windows.System.Launcher";

/* ILauncherStatics {277151C3-9E3E-42F6-91A4-5DFDEB232451} */
static const GUID IID_ILauncherStatics =
    {0x277151c3, 0x9e3e, 0x42f6, {0x91, 0xa4, 0x5d, 0xfd, 0xeb, 0x23, 0x24, 0x51}};

/* The longest URI handed to the shell (INTERNET_MAX_URL_LENGTH) */
#define MAX_URI_LENGTH 2083

/* ------------------------------------------------------------------------------------------
 * The URI checks (no Windows behaviour is assumed beyond "unregistered means not started")
 * ---------------------------------------------------------------------------------------- */

static BOOL scheme_char(WCHAR c, BOOL first)
{
    if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z'))
        return TRUE;
    if (first)
        return FALSE;
    return (c >= L'0' && c <= L'9') || c == L'+' || c == L'-' || c == L'.';
}

/* Returns the scheme length, 0 when the string does not start with scheme: */
static UINT scheme_length(const WCHAR *uri)
{
    UINT i = 0;

    while (uri[i] && uri[i] != L':')
    {
        if (!scheme_char(uri[i], i == 0))
            return 0;
        i++;
    }
    return uri[i] == L':' ? i : 0;
}

static BOOL is_protocol_handler(const WCHAR *uri, UINT scheme_len)
{
    WCHAR key_name[64];
    HKEY key;
    LONG ret;

    if (scheme_len >= ARRAYSIZE(key_name))
        return FALSE;
    memcpy(key_name, uri, scheme_len * sizeof(WCHAR));
    key_name[scheme_len] = 0;

    ret = RegOpenKeyExW(HKEY_CLASSES_ROOT, key_name, 0, KEY_QUERY_VALUE, &key);
    if (ret != ERROR_SUCCESS)
        return FALSE;
    ret = RegQueryValueExW(key, L"URL Protocol", NULL, NULL, NULL, NULL);
    RegCloseKey(key);
    return ret == ERROR_SUCCESS;
}

/* TRUE when the URI may be handed to the shell */
static BOOL uri_is_launchable(const WCHAR *uri, UINT length)
{
    UINT scheme_len, i;

    if (!length || length > MAX_URI_LENGTH || wcslen(uri) != length)
        return FALSE;

    /* A scheme of one character is a drive letter, not a protocol */
    scheme_len = scheme_length(uri);
    if (scheme_len < 2)
        return FALSE;

    if (scheme_len == 4 && !_wcsnicmp(uri, L"file", 4))
        return FALSE;

    for (i = 0; i < length; i++)
    {
        /* A well-formed absolute URI has these escaped; a raw one could split the handler's
         * command line into more arguments or close its quoting */
        if (uri[i] <= L' ' || uri[i] == 0x7f || uri[i] == L'"' || uri[i] == L'`' ||
            uri[i] == L'<' || uri[i] == L'>' || uri[i] == L'|' || uri[i] == L'^')
            return FALSE;
    }

    return is_protocol_handler(uri, scheme_len);
}

static BOOL launch_uri(const WCHAR *uri)
{
    SHELLEXECUTEINFOW info;

    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    info.lpVerb = L"open";
    info.lpFile = uri;
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info))
    {
        WARN("ShellExecuteEx failed, error %lu\n", GetLastError());
        return FALSE;
    }
    return TRUE;
}

/* ------------------------------------------------------------------------------------------
 * IAsyncOperation<boolean>, completed before it is returned
 * ---------------------------------------------------------------------------------------- */

struct async_op
{
    IAsyncOperation_boolean IAsyncOperation_boolean_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    UINT32 id;
    CRITICAL_SECTION cs;
    AsyncStatus status;
    BOOLEAN result;
    BOOL closed;
    IAsyncOperationCompletedHandler_boolean *handler;
};

static LONG next_id = 1;

static struct async_op *impl_from_op(IAsyncOperation_boolean *iface)
{
    return CONTAINING_RECORD(iface, struct async_op, IAsyncOperation_boolean_iface);
}

static struct async_op *impl_from_info(IAsyncInfo *iface)
{
    return CONTAINING_RECORD(iface, struct async_op, IAsyncInfo_iface);
}

static HRESULT async_query_interface(struct async_op *op, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IAsyncOperation_boolean))
        *out = &op->IAsyncOperation_boolean_iface;
    else if (IsEqualGUID(iid, &IID_IAsyncInfo))
        *out = &op->IAsyncInfo_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&op->ref);
    return S_OK;
}

static ULONG async_release(struct async_op *op)
{
    ULONG ref = InterlockedDecrement(&op->ref);

    if (!ref)
    {
        if (op->handler)
            IAsyncOperationCompletedHandler_boolean_Release(op->handler);
        DeleteCriticalSection(&op->cs);
        HeapFree(GetProcessHeap(), 0, op);
    }
    return ref;
}

static HRESULT async_get_iids(ULONG *count, IID **iids)
{
    IID *list = CoTaskMemAlloc(2 * sizeof(IID));

    if (!list)
        return E_OUTOFMEMORY;
    list[0] = IID_IAsyncOperation_boolean;
    list[1] = IID_IAsyncInfo;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT async_get_class_name(HSTRING *name)
{
    static const WCHAR text[] = L"Windows.Foundation.IAsyncOperation`1<Boolean>";
    return WindowsCreateString(text, ARRAYSIZE(text) - 1, name);
}

/* IAsyncOperation<boolean> */
static HRESULT STDMETHODCALLTYPE op_QueryInterface(IAsyncOperation_boolean *This, REFIID iid, void **out)
{
    return async_query_interface(impl_from_op(This), iid, out);
}

static ULONG STDMETHODCALLTYPE op_AddRef(IAsyncOperation_boolean *This)
{
    return InterlockedIncrement(&impl_from_op(This)->ref);
}

static ULONG STDMETHODCALLTYPE op_Release(IAsyncOperation_boolean *This)
{
    return async_release(impl_from_op(This));
}

static HRESULT STDMETHODCALLTYPE op_GetIids(IAsyncOperation_boolean *This, ULONG *count, IID **iids)
{
    return async_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE op_GetRuntimeClassName(IAsyncOperation_boolean *This, HSTRING *name)
{
    return async_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE op_GetTrustLevel(IAsyncOperation_boolean *This, TrustLevel *level)
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE op_put_Completed(IAsyncOperation_boolean *This, IAsyncOperationCompletedHandler_boolean *handler)
{
    struct async_op *op = impl_from_op(This);
    BOOL call = FALSE;

    TRACE("(%p, %p)\n", This, handler);

    EnterCriticalSection(&op->cs);
    if (op->closed)
    {
        LeaveCriticalSection(&op->cs);
        return E_ILLEGAL_METHOD_CALL;
    }
    if (op->handler)
    {
        LeaveCriticalSection(&op->cs);
        return E_ILLEGAL_DELEGATE_ASSIGNMENT;
    }
    if (handler)
    {
        IAsyncOperationCompletedHandler_boolean_AddRef(handler);
        op->handler = handler;
        call = TRUE; /* the operation is complete already */
    }
    LeaveCriticalSection(&op->cs);

    if (call)
        IAsyncOperationCompletedHandler_boolean_Invoke(handler, This, op->status);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE op_get_Completed(IAsyncOperation_boolean *This, IAsyncOperationCompletedHandler_boolean **handler)
{
    struct async_op *op = impl_from_op(This);

    if (!handler)
        return E_POINTER;
    EnterCriticalSection(&op->cs);
    *handler = op->handler;
    if (*handler)
        IAsyncOperationCompletedHandler_boolean_AddRef(*handler);
    LeaveCriticalSection(&op->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE op_GetResults(IAsyncOperation_boolean *This, BOOLEAN *results)
{
    struct async_op *op = impl_from_op(This);

    if (!results)
        return E_POINTER;
    *results = op->status == Completed ? op->result : FALSE;
    return op->status == Completed ? S_OK : E_ILLEGAL_METHOD_CALL;
}

static const IAsyncOperation_booleanVtbl op_vtbl =
{
    op_QueryInterface,
    op_AddRef,
    op_Release,
    op_GetIids,
    op_GetRuntimeClassName,
    op_GetTrustLevel,
    op_put_Completed,
    op_get_Completed,
    op_GetResults,
};

/* IAsyncInfo */
static HRESULT STDMETHODCALLTYPE info_QueryInterface(IAsyncInfo *This, REFIID iid, void **out)
{
    return async_query_interface(impl_from_info(This), iid, out);
}

static ULONG STDMETHODCALLTYPE info_AddRef(IAsyncInfo *This)
{
    return InterlockedIncrement(&impl_from_info(This)->ref);
}

static ULONG STDMETHODCALLTYPE info_Release(IAsyncInfo *This)
{
    return async_release(impl_from_info(This));
}

static HRESULT STDMETHODCALLTYPE info_GetIids(IAsyncInfo *This, ULONG *count, IID **iids)
{
    return async_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE info_GetRuntimeClassName(IAsyncInfo *This, HSTRING *name)
{
    return async_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE info_GetTrustLevel(IAsyncInfo *This, TrustLevel *level)
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE info_get_Id(IAsyncInfo *This, UINT32 *id)
{
    struct async_op *op = impl_from_info(This);

    if (!id)
        return E_POINTER;
    if (op->closed)
        return E_ILLEGAL_METHOD_CALL;
    *id = op->id;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE info_get_Status(IAsyncInfo *This, AsyncStatus *status)
{
    struct async_op *op = impl_from_info(This);

    if (!status)
        return E_POINTER;
    if (op->closed)
        return E_ILLEGAL_METHOD_CALL;
    *status = op->status;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE info_get_ErrorCode(IAsyncInfo *This, HRESULT *code)
{
    struct async_op *op = impl_from_info(This);

    if (!code)
        return E_POINTER;
    if (op->closed)
        return E_ILLEGAL_METHOD_CALL;
    *code = S_OK;
    return S_OK;
}

/* The operation is complete before it is returned: there is nothing left to cancel */
static HRESULT STDMETHODCALLTYPE info_Cancel(IAsyncInfo *This)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE info_Close(IAsyncInfo *This)
{
    struct async_op *op = impl_from_info(This);

    EnterCriticalSection(&op->cs);
    op->closed = TRUE;
    LeaveCriticalSection(&op->cs);
    return S_OK;
}

static const IAsyncInfoVtbl info_vtbl =
{
    info_QueryInterface,
    info_AddRef,
    info_Release,
    info_GetIids,
    info_GetRuntimeClassName,
    info_GetTrustLevel,
    info_get_Id,
    info_get_Status,
    info_get_ErrorCode,
    info_Cancel,
    info_Close,
};

static HRESULT async_create(BOOLEAN result, IAsyncOperation_boolean **out)
{
    struct async_op *op = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*op));

    if (!op)
        return E_OUTOFMEMORY;
    op->IAsyncOperation_boolean_iface.lpVtbl = (IAsyncOperation_booleanVtbl *)&op_vtbl;
    op->IAsyncInfo_iface.lpVtbl = (IAsyncInfoVtbl *)&info_vtbl;
    op->ref = 1;
    op->id = InterlockedIncrement(&next_id);
    InitializeCriticalSection(&op->cs);
    op->status = Completed;
    op->result = result;
    *out = &op->IAsyncOperation_boolean_iface;
    return S_OK;
}

/* ------------------------------------------------------------------------------------------
 * The activation factory and ILauncherStatics
 * ---------------------------------------------------------------------------------------- */

typedef struct ILauncherStatics ILauncherStatics;

typedef struct
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ILauncherStatics *This, REFIID iid, void **out);
    ULONG (STDMETHODCALLTYPE *AddRef)(ILauncherStatics *This);
    ULONG (STDMETHODCALLTYPE *Release)(ILauncherStatics *This);
    HRESULT (STDMETHODCALLTYPE *GetIids)(ILauncherStatics *This, ULONG *count, IID **iids);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(ILauncherStatics *This, HSTRING *name);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(ILauncherStatics *This, TrustLevel *level);
    HRESULT (STDMETHODCALLTYPE *LaunchFileAsync)(ILauncherStatics *This, void *file, IAsyncOperation_boolean **op);
    HRESULT (STDMETHODCALLTYPE *LaunchFileWithOptionsAsync)(ILauncherStatics *This, void *file, void *options, IAsyncOperation_boolean **op);
    HRESULT (STDMETHODCALLTYPE *LaunchUriAsync)(ILauncherStatics *This, IUriRuntimeClass *uri, IAsyncOperation_boolean **op);
    HRESULT (STDMETHODCALLTYPE *LaunchUriWithOptionsAsync)(ILauncherStatics *This, IUriRuntimeClass *uri, void *options, IAsyncOperation_boolean **op);
} StaticsVtbl;

struct ILauncherStatics
{
    const StaticsVtbl *lpVtbl;
};

/* One object serves as the activation factory and as the statics: it lives as long as the DLL */
static struct
{
    IActivationFactory IActivationFactory_iface;
    ILauncherStatics statics;
    LONG ref;
} object;

static HRESULT object_query_interface(REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;

    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = &object.IActivationFactory_iface;
    else if (IsEqualGUID(iid, &IID_ILauncherStatics))
        *out = &object.statics;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&object.ref);
    return S_OK;
}

static HRESULT object_get_iids(ULONG *count, IID **iids)
{
    IID *list = CoTaskMemAlloc(2 * sizeof(IID));

    if (!list)
        return E_OUTOFMEMORY;
    list[0] = IID_IActivationFactory;
    list[1] = IID_ILauncherStatics;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT object_get_class_name(HSTRING *name)
{
    return WindowsCreateString(class_name, ARRAYSIZE(class_name) - 1, name);
}

/* IActivationFactory */
static HRESULT STDMETHODCALLTYPE factory_QueryInterface(IActivationFactory *This, REFIID iid, void **out)
{
    return object_query_interface(iid, out);
}

static ULONG STDMETHODCALLTYPE factory_AddRef(IActivationFactory *This)
{
    return InterlockedIncrement(&object.ref);
}

static ULONG STDMETHODCALLTYPE factory_Release(IActivationFactory *This)
{
    return InterlockedDecrement(&object.ref);
}

static HRESULT STDMETHODCALLTYPE factory_GetIids(IActivationFactory *This, ULONG *count, IID **iids)
{
    return object_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE factory_GetRuntimeClassName(IActivationFactory *This, HSTRING *name)
{
    return object_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE factory_GetTrustLevel(IActivationFactory *This, TrustLevel *level)
{
    *level = BaseTrust;
    return S_OK;
}

/* The class is static: it has no instances */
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

/* ILauncherStatics */
static HRESULT STDMETHODCALLTYPE statics_QueryInterface(ILauncherStatics *This, REFIID iid, void **out)
{
    return object_query_interface(iid, out);
}

static ULONG STDMETHODCALLTYPE statics_AddRef(ILauncherStatics *This)
{
    return InterlockedIncrement(&object.ref);
}

static ULONG STDMETHODCALLTYPE statics_Release(ILauncherStatics *This)
{
    return InterlockedDecrement(&object.ref);
}

static HRESULT STDMETHODCALLTYPE statics_GetIids(ILauncherStatics *This, ULONG *count, IID **iids)
{
    return object_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE statics_GetRuntimeClassName(ILauncherStatics *This, HSTRING *name)
{
    return object_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE statics_GetTrustLevel(ILauncherStatics *This, TrustLevel *level)
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE statics_LaunchFileAsync(ILauncherStatics *This, void *file, IAsyncOperation_boolean **op)
{
    FIXME("(%p, %p) stub\n", file, op);
    if (op)
        *op = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE statics_LaunchFileWithOptionsAsync(ILauncherStatics *This, void *file, void *options, IAsyncOperation_boolean **op)
{
    FIXME("(%p, %p, %p) stub\n", file, options, op);
    if (op)
        *op = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE statics_LaunchUriAsync(ILauncherStatics *This, IUriRuntimeClass *uri, IAsyncOperation_boolean **op)
{
    HSTRING absolute = NULL;
    const WCHAR *text;
    UINT32 length = 0;
    BOOLEAN started = FALSE;
    HRESULT hr;

    TRACE("(%p, %p)\n", uri, op);

    if (!op)
        return E_POINTER;
    *op = NULL;
    if (!uri)
        return E_INVALIDARG;

    hr = IUriRuntimeClass_get_AbsoluteUri(uri, &absolute);
    if (FAILED(hr))
        return hr;

    text = WindowsGetStringRawBuffer(absolute, &length);
    if (text && uri_is_launchable(text, length))
        started = launch_uri(text);
    else
        TRACE("refused %s\n", debugstr_wn(text, length > 100 ? 100 : length));
    WindowsDeleteString(absolute);

    return async_create(started, op);
}

static HRESULT STDMETHODCALLTYPE statics_LaunchUriWithOptionsAsync(ILauncherStatics *This, IUriRuntimeClass *uri, void *options, IAsyncOperation_boolean **op)
{
    FIXME("(%p, %p, %p) stub\n", uri, options, op);
    if (op)
        *op = NULL;
    return E_NOTIMPL;
}

static const StaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_LaunchFileAsync,
    statics_LaunchFileWithOptionsAsync,
    statics_LaunchUriAsync,
    statics_LaunchUriWithOptionsAsync,
};

HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **factory)
{
    LPCWSTR name = WindowsGetStringRawBuffer(classid, NULL);

    TRACE("(%p, %p)\n", classid, factory);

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
            object.ref = 1;
            break;
    }
    return TRUE;
}
