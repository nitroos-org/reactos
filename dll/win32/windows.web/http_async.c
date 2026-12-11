/* WinRT Windows.Web.Http: the asynchronous operation objects
 *
 * Copyright (C) 2026 Tomas Srnka
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "http.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(web);

/*
 * The operation objects of the HTTP classes: IAsyncOperationWithProgress<T, UINT64> (the response operation has
 * HttpProgress as its progress type) plus IAsyncInfo. One layout serves the three result types: the interface
 * vtables of the generic interfaces differ only in the type of GetResults' out parameter and of the handlers.
 * The identifiers of the generic interfaces are derived from the public signature rule (the same rule widl applies
 * to the other two result types, whose identifiers it generates): the response operation's are derived by hand
 * because widl cannot compute the signature of HttpProgress.
 *
 * Progress (the operations with HttpProgress): the worker reports the stages of the request, see http_async_progress.
 * Measured on Windows 10 for GetAsync of a 30000 byte body: DetectingProxy, ConnectingToServer, SendingHeaders,
 * WaitingForResponse, ReceivingHeaders, ReceivingContent with 0 bytes received, then ReceivingContent with all the bytes
 * received twice; BytesSent 0 and Retries 0. A handler set after the call still gets all of them, so the events are kept
 * (at most MAX_PROGRESS) and replayed to a handler set later. Not measured: the two Total fields, other methods than
 * GetAsync, a request with a body, the thread of the calls (here the worker's, or the thread that sets a handler while
 * no call runs; the probe set its handler 1 ms after the call, so whether Windows replays is not shown either).
 * Behaviour chosen where the documentation is silent (not measured on Windows):
 *  - Cancel on a started operation sets the status Canceled; the completed handler is called with Canceled.
 *  - GetResults: Started and Canceled -> E_ILLEGAL_METHOD_CALL (measured), Error -> the error HRESULT, Completed ->
 *    the result. The result can be taken more than once.
 *  - Close on a started operation fails with E_ILLEGAL_STATE_CHANGE and changes nothing; Close of a finished one makes
 *    GetResults and get_Status fail with E_ILLEGAL_METHOD_CALL (measured on Windows 10).
 */

static const GUID IID_op_response = { 0x5d144364, 0x77d7, 0x5eca, { 0x8b, 0x09, 0x93, 0x6a, 0x69, 0x44, 0x66, 0x52 } };
static const GUID IID_op_string   = { 0xc8bbcb29, 0x6b64, 0x5ce2, { 0xa8, 0x31, 0x03, 0x8f, 0x6e, 0x02, 0x19, 0x9e } };
static const GUID IID_op_string_p = { 0x91ecbe45, 0xe889, 0x5518, { 0xbd, 0x8d, 0xc5, 0xbd, 0xe1, 0x63, 0x10, 0x9b } };
static const GUID IID_op_buffer_p = { 0xcec69305, 0x406f, 0x5471, { 0x84, 0x68, 0xa0, 0x8b, 0x56, 0xc4, 0x79, 0x4f } };
static const GUID IID_op_buffer   = { 0x76acda5c, 0x3d2f, 0x5ac6, { 0x81, 0xc1, 0x49, 0x17, 0x43, 0x0f, 0x6c, 0x68 } };
static const GUID IID_op_uint64   = { 0x8f1db6e3, 0x6556, 0x5516, { 0x82, 0x5c, 0x10, 0x21, 0xee, 0x27, 0xcd, 0x0c } };

static const GUID IID_progress_response = { 0x68e4606a, 0x76ec, 0x5816, { 0xb2, 0xfe, 0xa0, 0x4e, 0xcd, 0xe4, 0x12, 0x6a } };
static const GUID IID_progress_string   = { 0x14da7de7, 0x40df, 0x5d4c, { 0x82, 0x3f, 0xcf, 0x31, 0x06, 0x25, 0xad, 0x39 } };
static const GUID IID_progress_string_p = { 0xcf0a03f6, 0xa80a, 0x5b46, { 0x9c, 0x80, 0xf4, 0xad, 0x9e, 0xd6, 0xe2, 0xd6 } };
static const GUID IID_progress_buffer_p = { 0x1399bda6, 0xd626, 0x5705, { 0x9c, 0x4c, 0x79, 0x7d, 0x9c, 0x5f, 0xd9, 0xa9 } };
static const GUID IID_progress_buffer   = { 0xf1d7302e, 0xb26d, 0x5ffd, { 0x84, 0x8e, 0xe1, 0x82, 0xca, 0xb2, 0xdd, 0x51 } };
static const GUID IID_progress_uint64   = { 0xffb2b65d, 0x4120, 0x5d13, { 0x82, 0x6d, 0x10, 0x78, 0x51, 0xe6, 0xbb, 0x1c } };

static const GUID IID_completed_response = { 0xbeadb572, 0xf9a3, 0x5e93, { 0xb6, 0xca, 0xe3, 0x11, 0xb6, 0x59, 0x33, 0xfc } };
static const GUID IID_completed_string   = { 0xbd75eebe, 0xe7b5, 0x5af6, { 0x84, 0x15, 0xa4, 0xb9, 0xc9, 0x04, 0x52, 0x02 } };
static const GUID IID_completed_string_p = { 0x98ab9acb, 0x38db, 0x588f, { 0xa5, 0xf9, 0x9f, 0x48, 0x4b, 0x22, 0x00, 0xcd } };
static const GUID IID_completed_buffer_p = { 0xe1d5bc1b, 0xb289, 0x55ed, { 0x93, 0x60, 0x82, 0x15, 0xa7, 0xa2, 0xf6, 0x52 } };
static const GUID IID_completed_buffer   = { 0xea1dd368, 0xfb99, 0x5abe, { 0xbb, 0x2e, 0xae, 0x60, 0x9a, 0x4c, 0x8c, 0xd6 } };
static const GUID IID_completed_uint64   = { 0xd2024e41, 0x5500, 0x5b5a, { 0xba, 0x46, 0xcb, 0x70, 0x09, 0x59, 0x6a, 0x2f } };

static const GUID *op_iids[] = { &IID_op_response, &IID_op_string_p, &IID_op_buffer_p, &IID_op_string, &IID_op_buffer, &IID_op_uint64 };

/* the delegates: IUnknown, then Invoke(this, info, status) (completed) or Invoke(this, info, progress) (progress) */
struct handler_vtbl
{
    HRESULT (WINAPI *QueryInterface)( void *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( void * );
    ULONG (WINAPI *Release)( void * );
    HRESULT (WINAPI *Invoke)( void *, void *, AsyncStatus );
};
struct handler { const struct handler_vtbl *lpVtbl; };

/* the generic operation interface: the layout all instantiations share */
struct op_vtbl
{
    HRESULT (WINAPI *QueryInterface)( void *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( void * );
    ULONG (WINAPI *Release)( void * );
    HRESULT (WINAPI *GetIids)( void *, ULONG *, IID ** );
    HRESULT (WINAPI *GetRuntimeClassName)( void *, HSTRING * );
    HRESULT (WINAPI *GetTrustLevel)( void *, TrustLevel * );
    HRESULT (WINAPI *put_Progress)( void *, void * );
    HRESULT (WINAPI *get_Progress)( void *, void ** );
    HRESULT (WINAPI *put_Completed)( void *, void * );
    HRESULT (WINAPI *get_Completed)( void *, void ** );
    HRESULT (WINAPI *GetResults)( void *, void * );
};
struct op_iface { const struct op_vtbl *lpVtbl; };

#define MAX_PROGRESS 16
struct progress_event { int stage; UINT64 received; };

/* the progress delegate: Invoke(this, info, HttpProgress) with the structure by value */
struct progress_vtbl
{
    HRESULT (WINAPI *QueryInterface)( void *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( void * );
    ULONG (WINAPI *Release)( void * );
    HRESULT (WINAPI *Invoke)( void *, void *, HttpProgress );
};
struct progress_handler { const struct progress_vtbl *lpVtbl; };

struct http_async
{
    struct op_iface op_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    enum http_async_kind kind;
    CRITICAL_SECTION cs;
    AsyncStatus status;
    HRESULT error;
    UINT32 id;
    BOOL closed;
    struct handler *progress;
    struct handler *completed;
    IInspectable *result_obj;
    HSTRING result_str;
    UINT64 result_u64;
    struct progress_event events[MAX_PROGRESS];
    UINT32 event_count, event_delivered;
    BOOL delivering;            /* a thread is calling the progress handler (guarded by cs) */
    void *request;              /* WinHTTP request handle in flight */
    http_async_work_fn work;
    void *ctx;
};

static LONG next_id;

static inline struct http_async *impl_from_op( void *iface )
{
    return CONTAINING_RECORD( iface, struct http_async, op_iface );
}

static inline struct http_async *impl_from_IAsyncInfo( IAsyncInfo *iface )
{
    return CONTAINING_RECORD( iface, struct http_async, IAsyncInfo_iface );
}

static void async_free( struct http_async *op )
{
    if (op->progress) op->progress->lpVtbl->Release( op->progress );
    if (op->completed) op->completed->lpVtbl->Release( op->completed );
    if (op->result_obj) IInspectable_Release( op->result_obj );
    WindowsDeleteString( op->result_str );
    DeleteCriticalSection( &op->cs );
    free( op );
}

static HRESULT WINAPI op_QueryInterface( void *iface, REFIID iid, void **out )
{
    struct http_async *op = impl_from_op( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, op_iids[op->kind] ))
        *out = &op->op_iface;
    else if (IsEqualGUID( iid, &IID_IAsyncInfo ))
        *out = &op->IAsyncInfo_iface;
    else
    {
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI op_AddRef( void *iface )
{
    return InterlockedIncrement( &impl_from_op( iface )->ref );
}

static ULONG WINAPI op_Release( void *iface )
{
    struct http_async *op = impl_from_op( iface );
    ULONG ref = InterlockedDecrement( &op->ref );

    if (!ref) async_free( op );
    return ref;
}

static HRESULT WINAPI op_GetIids( void *iface, ULONG *iid_count, IID **iids )
{
    struct http_async *op = impl_from_op( iface );
    IID list[2];

    list[0] = *op_iids[op->kind];
    list[1] = IID_IAsyncInfo;
    return json_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI op_GetRuntimeClassName( void *iface, HSTRING *class_name )
{
    static const WCHAR *names[] =
    {
        L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Web.Http.HttpResponseMessage, Windows.Web.Http.HttpProgress>",
        L"Windows.Foundation.IAsyncOperationWithProgress`2<String, Windows.Web.Http.HttpProgress>",
        L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer, Windows.Web.Http.HttpProgress>",
        L"Windows.Foundation.IAsyncOperationWithProgress`2<String, UInt64>",
        L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer, UInt64>",
        L"Windows.Foundation.IAsyncOperationWithProgress`2<UInt64, UInt64>",
    };
    struct http_async *op = impl_from_op( iface );

    return json_get_class_name( names[op->kind], class_name );
}

static HRESULT WINAPI op_GetTrustLevel( void *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static BOOL has_progress( struct http_async *op )
{
    return op->kind == ASYNC_RESPONSE || op->kind == ASYNC_STRING_P || op->kind == ASYNC_BUFFER_P;
}

/* calls the progress handler for every event it has not seen yet, in order, one call at a time and with no lock
 * held: a handler may block, call back into the operation or set another handler. Only one thread delivers; a
 * thread that finds another one delivering leaves the new events (or the new handler) to it, which checks for them
 * under the same lock before it stops. */
static void deliver_progress( struct http_async *op )
{
    EnterCriticalSection( &op->cs );
    if (op->delivering)
    {
        LeaveCriticalSection( &op->cs );
        return;
    }
    op->delivering = TRUE;
    for (;;)
    {
        struct progress_handler *handler = (struct progress_handler *)op->progress;
        struct progress_event event;
        HttpProgress progress = {0};

        if (!handler || op->event_delivered >= op->event_count) break;
        event = op->events[op->event_delivered++];
        handler->lpVtbl->AddRef( handler );
        LeaveCriticalSection( &op->cs );

        progress.Stage = event.stage;
        progress.BytesReceived = event.received;
        handler->lpVtbl->Invoke( handler, &op->op_iface, progress );
        handler->lpVtbl->Release( handler );
        EnterCriticalSection( &op->cs );
    }
    op->delivering = FALSE;
    LeaveCriticalSection( &op->cs );
}

void http_async_progress( struct http_async *op, int stage, UINT64 received )
{
    if (!has_progress( op )) return;
    EnterCriticalSection( &op->cs );
    if (op->status == Started && op->event_count < MAX_PROGRESS)
    {
        op->events[op->event_count].stage = stage;
        op->events[op->event_count].received = received;
        op->event_count++;
    }
    LeaveCriticalSection( &op->cs );
    deliver_progress( op );
}

static HRESULT WINAPI op_put_Progress( void *iface, void *handler )
{
    struct http_async *op = impl_from_op( iface );
    struct handler *old, *new = handler;

    TRACE( "iface %p, handler %p.\n", iface, handler );

    if (new) new->lpVtbl->AddRef( new );
    EnterCriticalSection( &op->cs );
    old = op->progress;
    op->progress = new;
    LeaveCriticalSection( &op->cs );
    if (old) old->lpVtbl->Release( old );
    /* the stages that came before the handler was set */
    if (new) deliver_progress( op );
    return S_OK;
}

static HRESULT WINAPI op_get_Progress( void *iface, void **handler )
{
    struct http_async *op = impl_from_op( iface );

    if (!handler) return E_POINTER;
    EnterCriticalSection( &op->cs );
    *handler = op->progress;
    if (op->progress) op->progress->lpVtbl->AddRef( op->progress );
    LeaveCriticalSection( &op->cs );
    return S_OK;
}

static void call_completed( struct http_async *op, struct handler *handler, AsyncStatus status )
{
    handler->lpVtbl->Invoke( handler, &op->op_iface, status );
    handler->lpVtbl->Release( handler );
}

static HRESULT WINAPI op_put_Completed( void *iface, void *handler )
{
    struct http_async *op = impl_from_op( iface );
    struct handler *new = handler, *old;
    AsyncStatus status;
    BOOL call = FALSE;

    TRACE( "iface %p, handler %p.\n", iface, handler );

    EnterCriticalSection( &op->cs );
    if (op->closed)
    {
        LeaveCriticalSection( &op->cs );
        return E_ILLEGAL_METHOD_CALL_HR;
    }
    old = op->completed;
    if (old && op->status == Started)
    {
        /* the handler can be set only once */
        LeaveCriticalSection( &op->cs );
        return E_ILLEGAL_DELEGATE_ASSIGNMENT;
    }
    op->completed = new;
    if (new) new->lpVtbl->AddRef( new );
    status = op->status;
    /* an operation that already finished calls a handler set now at once */
    if (new && status != Started) { call = TRUE; new->lpVtbl->AddRef( new ); }
    LeaveCriticalSection( &op->cs );
    if (old) old->lpVtbl->Release( old );
    if (call) call_completed( op, new, status );
    return S_OK;
}

static HRESULT WINAPI op_get_Completed( void *iface, void **handler )
{
    struct http_async *op = impl_from_op( iface );

    if (!handler) return E_POINTER;
    EnterCriticalSection( &op->cs );
    *handler = op->completed;
    if (op->completed) op->completed->lpVtbl->AddRef( op->completed );
    LeaveCriticalSection( &op->cs );
    return S_OK;
}

static HRESULT WINAPI op_GetResults( void *iface, void *result )
{
    struct http_async *op = impl_from_op( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, result %p.\n", iface, result );

    if (!result) return E_POINTER;
    EnterCriticalSection( &op->cs );
    if (op->closed)
    {
        LeaveCriticalSection( &op->cs );
        return E_ILLEGAL_METHOD_CALL_HR;
    }
    switch (op->status)
    {
        case Started: hr = E_ILLEGAL_METHOD_CALL_HR; break;
        case Canceled: hr = E_ILLEGAL_METHOD_CALL_HR; break;
        case Error: hr = op->error; break;
        default:
            switch (op->kind)
            {
                case ASYNC_RESPONSE:
                case ASYNC_BUFFER_P:
                case ASYNC_BUFFER:
                    *(IInspectable **)result = op->result_obj;
                    if (op->result_obj) IInspectable_AddRef( op->result_obj );
                    break;
                case ASYNC_STRING_P:
                case ASYNC_STRING:
                    hr = WindowsDuplicateString( op->result_str, (HSTRING *)result );
                    break;
                case ASYNC_UINT64:
                    *(UINT64 *)result = op->result_u64;
                    break;
            }
            break;
    }
    LeaveCriticalSection( &op->cs );
    return hr;
}

static const struct op_vtbl op_vtbl =
{
    op_QueryInterface,
    op_AddRef,
    op_Release,
    /* IInspectable methods */
    op_GetIids,
    op_GetRuntimeClassName,
    op_GetTrustLevel,
    /* IAsyncOperationWithProgress methods */
    op_put_Progress,
    op_get_Progress,
    op_put_Completed,
    op_get_Completed,
    op_GetResults,
};

static HRESULT WINAPI info_QueryInterface( IAsyncInfo *iface, REFIID iid, void **out )
{
    return op_QueryInterface( &impl_from_IAsyncInfo( iface )->op_iface, iid, out );
}

static ULONG WINAPI info_AddRef( IAsyncInfo *iface )
{
    return InterlockedIncrement( &impl_from_IAsyncInfo( iface )->ref );
}

static ULONG WINAPI info_Release( IAsyncInfo *iface )
{
    return op_Release( &impl_from_IAsyncInfo( iface )->op_iface );
}

static HRESULT WINAPI info_GetIids( IAsyncInfo *iface, ULONG *iid_count, IID **iids )
{
    return op_GetIids( &impl_from_IAsyncInfo( iface )->op_iface, iid_count, iids );
}

static HRESULT WINAPI info_GetRuntimeClassName( IAsyncInfo *iface, HSTRING *class_name )
{
    return op_GetRuntimeClassName( &impl_from_IAsyncInfo( iface )->op_iface, class_name );
}

static HRESULT WINAPI info_GetTrustLevel( IAsyncInfo *iface, TrustLevel *trust_level )
{
    return json_get_trust_level( trust_level );
}

static HRESULT WINAPI info_get_Id( IAsyncInfo *iface, UINT32 *id )
{
    struct http_async *op = impl_from_IAsyncInfo( iface );

    if (!id) return E_POINTER;
    EnterCriticalSection( &op->cs );
    *id = op->id;
    LeaveCriticalSection( &op->cs );
    return S_OK;
}

static HRESULT WINAPI info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    struct http_async *op = impl_from_IAsyncInfo( iface );

    if (!status) return E_POINTER;
    EnterCriticalSection( &op->cs );
    if (op->closed)
    {
        LeaveCriticalSection( &op->cs );
        return E_ILLEGAL_METHOD_CALL_HR;
    }
    *status = op->status;
    LeaveCriticalSection( &op->cs );
    return S_OK;
}

static HRESULT WINAPI info_get_ErrorCode( IAsyncInfo *iface, HRESULT *error_code )
{
    struct http_async *op = impl_from_IAsyncInfo( iface );

    if (!error_code) return E_POINTER;
    EnterCriticalSection( &op->cs );
    *error_code = op->status == Error ? op->error : S_OK;
    LeaveCriticalSection( &op->cs );
    return S_OK;
}

static HRESULT async_cancel( struct http_async *op )
{
    struct handler *handler = NULL;
    void *request = NULL;
    BOOL cancelled = FALSE;

    EnterCriticalSection( &op->cs );
    if (op->status == Started)
    {
        op->status = Canceled;
        cancelled = TRUE;
        request = op->request;
        op->request = NULL;
        handler = op->completed;
        if (handler) handler->lpVtbl->AddRef( handler );
    }
    LeaveCriticalSection( &op->cs );

    /* closing the request handle makes the blocked WinHTTP call return */
    if (request) WinHttpCloseHandle( request );
    if (cancelled && handler) call_completed( op, handler, Canceled );
    return S_OK;
}

static HRESULT WINAPI info_Cancel( IAsyncInfo *iface )
{
    struct http_async *op = impl_from_IAsyncInfo( iface );

    TRACE( "iface %p.\n", iface );
    return async_cancel( op );
}

static HRESULT WINAPI info_Close( IAsyncInfo *iface )
{
    struct http_async *op = impl_from_IAsyncInfo( iface );

    TRACE( "iface %p.\n", iface );

    /* measured on Windows: Close of an operation that is still started fails and changes nothing; Close of a
     * finished one makes GetResults and Status fail */
    EnterCriticalSection( &op->cs );
    if (op->status == Started)
    {
        LeaveCriticalSection( &op->cs );
        return E_ILLEGAL_STATE_CHANGE_HR;
    }
    op->closed = TRUE;
    LeaveCriticalSection( &op->cs );
    return S_OK;
}

static const IAsyncInfoVtbl info_vtbl =
{
    info_QueryInterface,
    info_AddRef,
    info_Release,
    /* IInspectable methods */
    info_GetIids,
    info_GetRuntimeClassName,
    info_GetTrustLevel,
    /* IAsyncInfo methods */
    info_get_Id,
    info_get_Status,
    info_get_ErrorCode,
    info_Cancel,
    info_Close,
};

void http_async_addref( struct http_async *op )
{
    InterlockedIncrement( &op->ref );
}

void http_async_release( struct http_async *op )
{
    IInspectable_Release( (IInspectable *)&op->op_iface );
}

BOOL http_async_unused( struct http_async *op )
{
    return InterlockedCompareExchange( &op->ref, 0, 0 ) == 1;
}

void http_async_cancel( struct http_async *op )
{
    async_cancel( op );
}

BOOL http_async_is_cancelled( struct http_async *op )
{
    BOOL cancelled;

    EnterCriticalSection( &op->cs );
    cancelled = op->status == Canceled;
    LeaveCriticalSection( &op->cs );
    return cancelled;
}

void http_async_set_request( struct http_async *op, void *request_handle )
{
    EnterCriticalSection( &op->cs );
    op->request = request_handle;
    LeaveCriticalSection( &op->cs );
}

void *http_async_take_request( struct http_async *op )
{
    void *request;

    EnterCriticalSection( &op->cs );
    request = op->request;
    op->request = NULL;
    LeaveCriticalSection( &op->cs );
    return request;
}

struct http_async *http_async_from( IInspectable *obj )
{
    return impl_from_op( obj );
}

void http_async_complete( struct http_async *op, HRESULT hr, IInspectable *obj, HSTRING str, UINT64 u64 )
{
    struct handler *handler = NULL;
    AsyncStatus status;

    EnterCriticalSection( &op->cs );
    op->request = NULL;
    if (op->status != Started)
    {
        /* cancelled (the handler was called by Cancel) or completed twice */
        LeaveCriticalSection( &op->cs );
        if (obj) IInspectable_Release( obj );
        WindowsDeleteString( str );
        return;
    }
    if (FAILED( hr ))
    {
        op->status = Error;
        op->error = hr;
        if (obj) IInspectable_Release( obj );
        WindowsDeleteString( str );
    }
    else
    {
        op->status = Completed;
        op->result_obj = obj;
        op->result_str = str;
        op->result_u64 = u64;
    }
    status = op->status;
    handler = op->completed;
    if (handler) handler->lpVtbl->AddRef( handler );
    LeaveCriticalSection( &op->cs );

    if (handler) call_completed( op, handler, status );
}

static DWORD WINAPI async_thread( void *param )
{
    struct http_async *op = param;

    op->work( op, op->ctx );
    /* a work function that returned without completing the operation failed */
    http_async_complete( op, E_FAIL, NULL, NULL, 0 );
    IInspectable_Release( (IInspectable *)&op->op_iface );
    return 0;
}

HRESULT http_async_create( enum http_async_kind kind, http_async_work_fn work, void *ctx, IInspectable **out )
{
    struct http_async *op;

    if (!(op = calloc( 1, sizeof(*op) ))) return E_OUTOFMEMORY;
    op->op_iface.lpVtbl = &op_vtbl;
    op->IAsyncInfo_iface.lpVtbl = &info_vtbl;
    op->ref = 1;
    op->kind = kind;
    op->status = Started;
    op->id = InterlockedIncrement( &next_id );
    op->work = work;
    op->ctx = ctx;
    InitializeCriticalSectionEx( &op->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    *out = (IInspectable *)&op->op_iface;

    if (work)
    {
        /* the thread owns one reference */
        InterlockedIncrement( &op->ref );
        if (!QueueUserWorkItem( async_thread, op, WT_EXECUTELONGFUNCTION ))
        {
            HRESULT hr = HRESULT_FROM_WIN32( GetLastError() );

            InterlockedDecrement( &op->ref );
            IInspectable_Release( *out );
            *out = NULL;
            return hr;
        }
    }
    return S_OK;
}
