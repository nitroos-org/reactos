/* WinRT Windows.Web.Http implementation: shared declarations (included by private.h users of the HTTP classes)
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

#ifndef __WINE_WINDOWS_WEB_HTTP_H
#define __WINE_WINDOWS_WEB_HTTP_H

#include "private.h"

#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Web_Http
#define WIDL_using_Windows_Web_Http_Headers
#include "windows.storage.streams.h"
#include "windows.web.http.h"
#include "asyncinfo.h"
#include "winhttp.h"

/* Bounds on everything a server (or a caller) controls. */
#define HTTP_MAX_URL_CHARS        8192            /* request URI */
#define HTTP_MAX_HEADERS          128             /* header lines kept per collection */
#define HTTP_MAX_HEADER_NAME      256
#define HTTP_MAX_HEADER_VALUE     16384
#define HTTP_MAX_HEADER_BYTES     (256 * 1024)    /* all header text of one collection */
#define HTTP_MAX_BODY_BYTES       (256u * 1024 * 1024) /* request or response body */

/* ---- async operations ---------------------------------------------------------------------------------------- */

enum http_async_kind
{
    ASYNC_RESPONSE,   /* IAsyncOperationWithProgress<HttpResponseMessage, HttpProgress> */
    ASYNC_STRING_P,   /* IAsyncOperationWithProgress<HSTRING, HttpProgress> */
    ASYNC_BUFFER_P,   /* IAsyncOperationWithProgress<IBuffer, HttpProgress> */
    ASYNC_STRING,     /* IAsyncOperationWithProgress<HSTRING, UINT64> */
    ASYNC_BUFFER,     /* IAsyncOperationWithProgress<IBuffer, UINT64> */
    ASYNC_UINT64,     /* IAsyncOperationWithProgress<UINT64, UINT64> */
};

struct http_async;

typedef void (*http_async_work_fn)( struct http_async *op, void *ctx );

/* Creates an operation. With a work function it runs on a thread pool thread; without one the caller completes it
 * itself with http_async_complete (an operation that is finished at once). *out has one reference. */
HRESULT http_async_create( enum http_async_kind kind, http_async_work_fn work, void *ctx, IInspectable **out );

/* Completes an operation: hr, and the result (an interface pointer whose reference moves in, an HSTRING that moves
 * in, or a UINT64). Ignored if the operation was cancelled or already completed (the result is released). */
void http_async_complete( struct http_async *op, HRESULT hr, IInspectable *obj, HSTRING str, UINT64 u64 );
BOOL http_async_is_cancelled( struct http_async *op );
void http_async_addref( struct http_async *op );
void http_async_release( struct http_async *op );
/* the same as IAsyncInfo::Cancel */
void http_async_cancel( struct http_async *op );
/* TRUE when the worker's reference is the only one left (the caller released the operation) */
BOOL http_async_unused( struct http_async *op );
/* reports a stage of the request to the progress handler of the operation (HttpProgress operations only) */
void http_async_progress( struct http_async *op, int stage, UINT64 received );
/* WinHTTP handle of the request in flight: closed by Cancel, so a blocked call returns */
void http_async_set_request( struct http_async *op, void *request_handle );
/* takes the request handle back (NULL if Cancel already closed it): the work function closes what it takes */
void *http_async_take_request( struct http_async *op );
/* the operation behind an interface pointer made by http_async_create */
struct http_async *http_async_from( IInspectable *obj );

/* ---- header collections -------------------------------------------------------------------------------------- */

enum http_headers_kind { HEADERS_REQUEST, HEADERS_CONTENT, HEADERS_RESPONSE };

struct http_headers;

HRESULT http_headers_create( enum http_headers_kind kind, struct http_headers **out, IInspectable **iface );
struct http_headers *http_headers_from( IInspectable *obj );
void http_headers_release( struct http_headers *headers );
/* appends; an existing name (case-insensitive) gets ", value" added */
HRESULT http_headers_append( struct http_headers *headers, const WCHAR *name, UINT32 name_len,
                             const WCHAR *value, UINT32 value_len );
/* a copy of the lines, taken under the collection's lock (another thread may change the collection at any time) */
struct http_header_copy { WCHAR *name; WCHAR *value; };
HRESULT http_headers_copy( struct http_headers *headers, struct http_header_copy **lines, UINT32 *count );
void http_headers_free_copy( struct http_header_copy *lines, UINT32 count );
/* a copy of the value of NAME (case-insensitive); NULL if absent. Free with free(). */
WCHAR *http_headers_find( struct http_headers *headers, const WCHAR *name );

/* ---- content ------------------------------------------------------------------------------------------------- */

struct http_content;

/* a content object holding BYTES (copied); the Content-Type of its headers is MEDIA_TYPE if not NULL */
HRESULT http_content_create( const BYTE *bytes, SIZE_T len, const WCHAR *media_type, IHttpContent **out );
/* a content object whose bytes are not there yet (the response of a request completed at its headers): its readers
 * wait until http_content_finish gives it the bytes (which move in) or the error that ended the body */
HRESULT http_content_create_pending( const WCHAR *media_type, IHttpContent **out );
void http_content_finish( struct http_content *content, HRESULT hr, BYTE *bytes, SIZE_T len );
/* TRUE while the bytes of a content made by http_content_create_pending are not final */
BOOL http_content_pending( struct http_content *content );
/* waits until the bytes are final (S_OK or the error that ended the body), or until OP is cancelled (E_ABORT) */
HRESULT http_content_wait( struct http_content *content, struct http_async *op );
/* the references to the object (for the worker that makes its bytes: see body_abandoned in http_client.c) */
LONG http_content_refs( struct http_content *content );
struct http_content *http_content_from( IHttpContent *content );
const BYTE *http_content_bytes( struct http_content *content, SIZE_T *len );
struct http_headers *http_content_headers( struct http_content *content );
HRESULT http_content_text( struct http_content *content, HSTRING *out );
HRESULT http_content_create_string( HSTRING text, UINT32 encoding, const WCHAR *media_type, IInspectable **out );

/* ---- buffers ---- */

/* an IBuffer object holding a copy of BYTES (capacity = length = LEN) */
HRESULT http_buffer_create( const BYTE *bytes, SIZE_T len, IInspectable **out );

/* ---- messages ------------------------------------------------------------------------------------------------ */

WCHAR *method_text_of( IHttpMethod *method );
HRESULT http_method_create( const WCHAR *name, UINT32 len, IInspectable **out );
HRESULT http_method_get_name( IInspectable *method, WCHAR **name );   /* free() */

struct http_request;
struct http_request *http_request_from( IInspectable *obj );
HRESULT http_request_create( IHttpMethod *method, IUriRuntimeClass *uri, IInspectable **out );
HRESULT http_request_get( struct http_request *req, WCHAR **method, IUriRuntimeClass **uri,
                          struct http_headers **headers, IHttpContent **content );

/* TRUE when RESPONSE has one reference (the operation's result) and CONTENT is its content */
BOOL http_response_unused( IInspectable *response, IHttpContent *content );
HRESULT http_response_create( int status, const WCHAR *reason, struct http_headers *headers, IInspectable *headers_iface,
                              IHttpContent *content, IInspectable *request, IInspectable **out );

/* ---- the transport (WinHTTP) --------------------------------------------------------------------------------- */

struct http_client;
void http_client_send( struct http_async *op, void *ctx );   /* the work function of the request operations */

/* ---- shared IInspectable helpers (main.c) -------------------------------------------------------------------- */

HRESULT json_get_iids( const IID *iids, ULONG count, ULONG *iid_count, IID **out );
HRESULT json_get_class_name( const WCHAR *name, HSTRING *class_name );
HRESULT json_get_trust_level( TrustLevel *trust_level );

extern IActivationFactory *http_client_factory_iface;
extern IActivationFactory *http_method_factory_iface;
extern IActivationFactory *http_request_factory_iface;
extern IActivationFactory *http_string_content_factory_iface;

/* IWeakReferenceSource / IWeakReference (public, {00000038-...} and {00000037-...}); no header in the tree has them */
struct weak_reference_vtbl
{
    HRESULT (WINAPI *QueryInterface)( void *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( void * );
    ULONG (WINAPI *Release)( void * );
    HRESULT (WINAPI *Resolve)( void *, REFIID, IInspectable ** );
};
struct weak_reference { const struct weak_reference_vtbl *lpVtbl; };
struct weak_source_vtbl
{
    HRESULT (WINAPI *QueryInterface)( void *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( void * );
    ULONG (WINAPI *Release)( void * );
    HRESULT (WINAPI *GetWeakReference)( void *, struct weak_reference ** );
};
struct weak_source { const struct weak_source_vtbl *lpVtbl; };

#define DEFINE_IINSPECTABLE_N( pfx, iface_type, impl_type, base_iface ) \
    DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from_##pfx, iface_type##_iface, &impl->base_iface )

#define RO_E_CLOSED_HR ((HRESULT)0x80000013)
#define E_ILLEGAL_METHOD_CALL_HR ((HRESULT)0x8000000E)
#define E_ILLEGAL_STATE_CHANGE_HR ((HRESULT)0x8000000D)

#endif
