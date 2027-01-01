/*
 * Queue Manager (BITS) File
 *
 * Copyright 2007, 2008 Google (Roy Shea, Dan Hipschman)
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

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "winreg.h"
#include "winhttp.h"
#define COBJMACROS
#include "qmgr.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(qmgr);

#define READ_BUFFER_SIZE 0x10000

static inline BackgroundCopyFileImpl *impl_from_IBackgroundCopyFile2(
    IBackgroundCopyFile2 *iface)
{
    return CONTAINING_RECORD(iface, BackgroundCopyFileImpl, IBackgroundCopyFile2_iface);
}

static HRESULT WINAPI BackgroundCopyFile_QueryInterface(
    IBackgroundCopyFile2 *iface,
    REFIID riid,
    void **obj)
{
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);

    TRACE("(%p)->(%s %p)\n", file, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_IUnknown) ||
        IsEqualGUID(riid, &IID_IBackgroundCopyFile) ||
        IsEqualGUID(riid, &IID_IBackgroundCopyFile2))
    {
        *obj = iface;
    }
    else
    {
        *obj = NULL;
        return E_NOINTERFACE;
    }

    IBackgroundCopyFile2_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI BackgroundCopyFile_AddRef(
    IBackgroundCopyFile2 *iface)
{
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);
    ULONG ref = InterlockedIncrement(&file->ref);
    TRACE("(%p)->(%ld)\n", file, ref);
    return ref;
}

static ULONG WINAPI BackgroundCopyFile_Release(
    IBackgroundCopyFile2 *iface)
{
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);
    ULONG ref = InterlockedDecrement(&file->ref);

    TRACE("(%p)->(%ld)\n", file, ref);

    if (ref == 0)
    {
        IBackgroundCopyJob4_Release(&file->owner->IBackgroundCopyJob4_iface);
        free(file->info.LocalName);
        free(file->info.RemoteName);
        free(file->ranges);
        free(file);
    }

    return ref;
}

/* Get the remote name of a background copy file */
static HRESULT WINAPI BackgroundCopyFile_GetRemoteName(
    IBackgroundCopyFile2 *iface,
    LPWSTR *pVal)
{
    HRESULT hr;
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);

    TRACE("(%p)->(%p)\n", file, pVal);

    if (FAILED(hr = job_check_caller(file->owner))) return hr;

    return return_strval(file->info.RemoteName, pVal);
}

static HRESULT WINAPI BackgroundCopyFile_GetLocalName(
    IBackgroundCopyFile2 *iface,
    LPWSTR *pVal)
{
    HRESULT hr;
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);

    TRACE("(%p)->(%p)\n", file, pVal);

    if (FAILED(hr = job_check_caller(file->owner))) return hr;

    return return_strval(file->info.LocalName, pVal);
}

static HRESULT WINAPI BackgroundCopyFile_GetProgress(
    IBackgroundCopyFile2 *iface,
    BG_FILE_PROGRESS *pVal)
{
    HRESULT hr;
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);

    TRACE("(%p)->(%p)\n", file, pVal);

    if (FAILED(hr = job_check_caller(file->owner))) return hr;

    EnterCriticalSection(&file->owner->cs);
    *pVal = file->fileProgress;
    LeaveCriticalSection(&file->owner->cs);

    return S_OK;
}

static HRESULT WINAPI BackgroundCopyFile_GetFileRanges(
    IBackgroundCopyFile2 *iface,
    DWORD *RangeCount,
    BG_FILE_RANGE **Ranges)
{
    HRESULT hr;
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);
    BG_FILE_RANGE *copy;

    TRACE("(%p)->(%p %p)\n", file, RangeCount, Ranges);

    if (FAILED(hr = job_check_caller(file->owner))) return hr;

    if (!RangeCount || !Ranges) return E_INVALIDARG;

    /* A file added with AddFile is one range: all of it */
    copy = CoTaskMemAlloc((file->range_count ? file->range_count : 1) * sizeof(*copy));
    if (!copy) return E_OUTOFMEMORY;
    if (file->range_count)
        memcpy(copy, file->ranges, file->range_count * sizeof(*copy));
    else
    {
        copy[0].InitialOffset = 0;
        copy[0].Length = BG_LENGTH_TO_EOF;
    }
    *RangeCount = file->range_count ? file->range_count : 1;
    *Ranges = copy;
    return S_OK;
}

static HRESULT WINAPI BackgroundCopyFile_SetRemoteName(
    IBackgroundCopyFile2 *iface,
    LPCWSTR Val)
{
    HRESULT hr;
    BackgroundCopyFileImpl *file = impl_from_IBackgroundCopyFile2(iface);
    FIXME("(%p)->(%s)\n", file, debugstr_w(Val));

    if (FAILED(hr = job_check_caller(file->owner))) return hr;
    return E_NOTIMPL;
}

static const IBackgroundCopyFile2Vtbl BackgroundCopyFile2Vtbl =
{
    BackgroundCopyFile_QueryInterface,
    BackgroundCopyFile_AddRef,
    BackgroundCopyFile_Release,
    BackgroundCopyFile_GetRemoteName,
    BackgroundCopyFile_GetLocalName,
    BackgroundCopyFile_GetProgress,
    BackgroundCopyFile_GetFileRanges,
    BackgroundCopyFile_SetRemoteName
};

HRESULT BackgroundCopyFileConstructor(BackgroundCopyJobImpl *owner,
                                      LPCWSTR remoteName, LPCWSTR localName,
                                      BackgroundCopyFileImpl **file)
{
    BackgroundCopyFileImpl *This;

    TRACE("(%s, %s, %p)\n", debugstr_w(remoteName), debugstr_w(localName), file);

    This = calloc(1, sizeof(*This));
    if (!This)
        return E_OUTOFMEMORY;

    This->info.RemoteName = wcsdup(remoteName);
    if (!This->info.RemoteName)
    {
        free(This);
        return E_OUTOFMEMORY;
    }

    This->info.LocalName = wcsdup(localName);
    if (!This->info.LocalName)
    {
        free(This->info.RemoteName);
        free(This);
        return E_OUTOFMEMORY;
    }

    This->IBackgroundCopyFile2_iface.lpVtbl = &BackgroundCopyFile2Vtbl;
    This->ref = 1;
    This->fileProgress.BytesTotal = BG_SIZE_UNKNOWN;
    This->owner = owner;
    IBackgroundCopyJob4_AddRef(&owner->IBackgroundCopyJob4_iface);

    *file = This;
    return S_OK;
}

static int compare_ranges(const void *a, const void *b)
{
    const BG_FILE_RANGE *x = a, *y = b;
    return x->InitialOffset < y->InitialOffset ? -1 : x->InitialOffset > y->InitialOffset;
}

/* The size of a ranged file is the sum of its ranges, unknown when one of them runs to the end of the file */
ULONG64 BackgroundCopyFileRangesTotal(const BackgroundCopyFileImpl *file)
{
    ULONG64 total = 0;
    DWORD i;

    for (i = 0; i < file->range_count; ++i)
    {
        if (file->ranges[i].Length == BG_LENGTH_TO_EOF) return BG_SIZE_UNKNOWN;
        total += file->ranges[i].Length;
    }
    return total;
}

/* A range is a non-empty part of the file, the last one may run to the end of it. No two ranges overlap.
 * The ranges are written to the local file one after the other in the order given (the BITS documentation),
 * so the local file is as long as the ranges together.
 * Offsets travel in an HTTP header, as signed 64-bit numbers. */
HRESULT BackgroundCopyFileSetRanges(BackgroundCopyFileImpl *file, DWORD count, const BG_FILE_RANGE *ranges)
{
    BG_FILE_RANGE *copy, *sorted;
    DWORD i;

    if (count > 0x1000000) return BG_E_TOO_MANY_RANGES_IN_FILE;
    for (i = 0; i < count; ++i)
    {
        if (!ranges[i].Length || ranges[i].InitialOffset > (ULONG64)MAXLONGLONG) return BG_E_INVALID_RANGE;
        if (ranges[i].Length != BG_LENGTH_TO_EOF &&
            (ranges[i].InitialOffset + ranges[i].Length < ranges[i].InitialOffset ||
             ranges[i].InitialOffset + ranges[i].Length - 1 > (ULONG64)MAXLONGLONG))
            return BG_E_INVALID_RANGE;
    }

    if (!(sorted = malloc(count * sizeof(*sorted)))) return E_OUTOFMEMORY;
    memcpy(sorted, ranges, count * sizeof(*sorted));
    qsort(sorted, count, sizeof(*sorted), compare_ranges);
    for (i = 0; i + 1 < count; ++i)
    {
        if (sorted[i].Length == BG_LENGTH_TO_EOF ||
            sorted[i].InitialOffset + sorted[i].Length > sorted[i + 1].InitialOffset)
        {
            free(sorted);
            return BG_E_OVERLAPPING_RANGES;
        }
    }
    free(sorted);

    if (!(copy = malloc(count * sizeof(*copy)))) return E_OUTOFMEMORY;
    memcpy(copy, ranges, count * sizeof(*copy));
    file->ranges = copy;
    file->range_count = count;
    file->fileProgress.BytesTotal = BackgroundCopyFileRangesTotal(file);
    return S_OK;
}

static HRESULT hresult_from_http_response(DWORD code)
{
    switch (code)
    {
    case 200: return S_OK;
    case 206: return S_OK;
    case 400: return BG_E_HTTP_ERROR_400;
    case 401: return BG_E_HTTP_ERROR_401;
    case 404: return BG_E_HTTP_ERROR_404;
    case 407: return BG_E_HTTP_ERROR_407;
    case 414: return BG_E_HTTP_ERROR_414;
    case 501: return BG_E_HTTP_ERROR_501;
    case 503: return BG_E_HTTP_ERROR_503;
    case 504: return BG_E_HTTP_ERROR_504;
    case 505: return BG_E_HTTP_ERROR_505;
    default:
        FIXME("unhandled response code %lu\n", code);
        return S_OK;
    }
}

static UINT target_from_index(UINT index)
{
    switch (index)
    {
    case 0: return WINHTTP_AUTH_TARGET_SERVER;
    case 1: return WINHTTP_AUTH_TARGET_PROXY;
    default:
        ERR("unhandled index %u\n", index);
        break;
    }
    return 0;
}

static UINT scheme_from_index(UINT index)
{
    switch (index)
    {
    case 0: return WINHTTP_AUTH_SCHEME_BASIC;
    case 1: return WINHTTP_AUTH_SCHEME_NTLM;
    case 2: return WINHTTP_AUTH_SCHEME_PASSPORT;
    case 3: return WINHTTP_AUTH_SCHEME_DIGEST;
    case 4: return WINHTTP_AUTH_SCHEME_NEGOTIATE;
    default:
        ERR("unhandled index %u\n", index);
        break;
    }
    return 0;
}

/* A copy of a string of the job, which its owner may replace at any time. FALSE without memory */
static BOOL copy_job_string(const WCHAR *str, WCHAR **copy)
{
    *copy = NULL;
    return !str || (*copy = wcsdup(str));
}

static BOOL set_request_credentials(HINTERNET req, BackgroundCopyJobImpl *job)
{
    UINT i, j;

    for (i = 0; i < BG_AUTH_TARGET_PROXY; i++)
    {
        UINT target = target_from_index(i);
        for (j = 0; j < BG_AUTH_SCHEME_PASSPORT; j++)
        {
            UINT scheme = scheme_from_index(j);
            const BG_BASIC_CREDENTIALS *basic = &job->http_options.creds[i][j].Credentials.Basic;
            WCHAR *username, *password = NULL;
            BOOL ret;

            EnterCriticalSection(&job->cs);
            ret = copy_job_string(basic->UserName, &username) && copy_job_string(basic->Password, &password);
            LeaveCriticalSection(&job->cs);

            if (!ret)
                SetLastError(ERROR_OUTOFMEMORY);
            else if (username)
                ret = WinHttpSetCredentials(req, target, scheme, username, password, NULL);

            free(username);
            if (password)
            {
                RtlSecureZeroMemory(password, lstrlenW(password) * sizeof(WCHAR));
                free(password);
            }
            if (!ret) return FALSE;
        }
    }
    return TRUE;
}

/* Is url on the server that the job names for the file? */
static BOOL is_file_server(const BackgroundCopyFileImpl *file, const WCHAR *url)
{
    URL_COMPONENTSW from, to;

    memset(&from, 0, sizeof(from));
    from.dwStructSize = sizeof(from);
    from.dwSchemeLength = from.dwHostNameLength = from.dwUrlPathLength = from.dwExtraInfoLength = ~0u;
    to = from;
    return WinHttpCrackUrl(file->info.RemoteName, 0, 0, &from) && WinHttpCrackUrl(url, 0, 0, &to) &&
           from.nScheme == to.nScheme && from.nPort == to.nPort && from.dwHostNameLength == to.dwHostNameLength &&
           !wcsnicmp(from.lpszHostName, to.lpszHostName, from.dwHostNameLength);
}

/* What WinHTTP's threads use of an HTTP transfer. The transfer has a reference and so has each request
 * handle, until WinHTTP has closed it: a read that is under way when the transfer ends still has its buffer. */
struct http_transfer
{
    LONG ref;
    BackgroundCopyFileImpl *file;
    /* Under the lock of the job. After the end nothing that a request reports is taken any more */
    BOOL ended;
    DWORD read_size;
    char buffer[READ_BUFFER_SIZE];
};

static struct http_transfer *http_transfer_create(BackgroundCopyFileImpl *file)
{
    struct http_transfer *transfer;

    if (!(transfer = malloc(sizeof(*transfer)))) return NULL;
    transfer->ref = 1;
    transfer->file = file;
    IBackgroundCopyFile2_AddRef(&file->IBackgroundCopyFile2_iface);
    transfer->ended = FALSE;
    transfer->read_size = 0;
    return transfer;
}

static void http_transfer_release(struct http_transfer *transfer)
{
    if (InterlockedDecrement(&transfer->ref)) return;
    IBackgroundCopyFile2_Release(&transfer->file->IBackgroundCopyFile2_iface);
    free(transfer);
}

/* Under the lock of the job */
static void set_error(BackgroundCopyJobImpl *job, BackgroundCopyFileImpl *file,
                      BG_ERROR_CONTEXT context, HRESULT code)
{
    IBackgroundCopyFile2 *previous = job->error.file;

    job->error.context = context;
    job->error.code = code;
    job->error.file = file ? &file->IBackgroundCopyFile2_iface : NULL;
    if (job->error.file) IBackgroundCopyFile2_AddRef(job->error.file);
    if (previous) IBackgroundCopyFile2_Release(previous);
}

static void CALLBACK progress_callback_http(HINTERNET handle, DWORD_PTR context, DWORD status,
                                            LPVOID buf, DWORD buflen)
{
    struct http_transfer *transfer = (struct http_transfer *)context;
    BOOL have_code = FALSE, have_len = FALSE;
    DWORD code = 0, len = 0, size;
    BackgroundCopyFileImpl *file;
    BackgroundCopyJobImpl *job;

    TRACE("%p, %p, %lx, %p, %lu\n", handle, transfer, status, buf, buflen);

    /* The session, the connection and a request that is not set up yet have no context */
    if (!transfer || status == WINHTTP_CALLBACK_STATUS_HANDLE_CREATED) return;
    if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING)
    {
        /* Nothing is reported for this request after this */
        http_transfer_release(transfer);
        return;
    }

    file = transfer->file;
    job = file->owner;

    if (status == WINHTTP_CALLBACK_STATUS_REDIRECT)
    {
        /* The credentials of a request end at a redirect; those of the job are for its server, not for another one.
         * The transfer thread waits for the response, not for this */
        if (is_file_server(file, buf)) set_request_credentials(handle, job);
        return;
    }

    if (status == WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE)
    {
        size = sizeof(code);
        have_code = WinHttpQueryHeaders(handle, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                                        NULL, &code, &size, NULL);
        size = sizeof(len);
        have_len = !file->range_count &&
                   WinHttpQueryHeaders(handle, WINHTTP_QUERY_CONTENT_LENGTH|WINHTTP_QUERY_FLAG_NUMBER,
                                       NULL, &len, &size, NULL);
    }

    EnterCriticalSection(&job->cs);
    if (!transfer->ended)
    {
        switch (status)
        {
        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
            if (have_code)
            {
                HRESULT hr = hresult_from_http_response(code);

                if (hr)
                    set_error(job, file, BG_ERROR_CONTEXT_REMOTE_FILE, hr);
                else
                    set_error(job, NULL, 0, S_OK);
            }
            if (have_len)
            {
                file->fileProgress.BytesTotal = len;
                update_job_total(job);
            }
            break;
        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
            transfer->read_size = buflen;
            break;
        case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
            set_error(job, file, BG_ERROR_CONTEXT_REMOTE_FILE,
                      HRESULT_FROM_WIN32(((WINHTTP_ASYNC_RESULT *)buf)->dwError));
            break;
        default:
            break;
        }
        SetEvent(job->wait);
    }
    LeaveCriticalSection(&job->cs);
}

/* Until WinHTTP has done what it was asked for. FALSE when it failed, the job is cancelled or the service stops */
static BOOL wait_for_completion(BackgroundCopyJobImpl *job)
{
    HANDLE handles[3] = {stop_event, job->cancel, job->wait};
    BOOL ret;

    if (WaitForMultipleObjects(3, handles, FALSE, INFINITE) != WAIT_OBJECT_0 + 2) return FALSE;

    EnterCriticalSection(&job->cs);
    ret = SUCCEEDED(job->error.code);
    LeaveCriticalSection(&job->cs);
    return ret;
}

static BOOL send_request(HINTERNET req, BackgroundCopyJobImpl *job, struct http_transfer *transfer)
{
    WCHAR *headers;
    BOOL ret;

    EnterCriticalSection(&job->cs);
    ret = copy_job_string(job->http_options.headers, &headers);
    LeaveCriticalSection(&job->cs);
    if (!ret)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }

    /* The request has its own copy of the headers when this returns */
    ret = WinHttpSendRequest(req, headers, ~0u, NULL, 0, 0, (DWORD_PTR)transfer);
    free(headers);
    return ret;
}

/* One response of a ranged file must be the part asked for: a server that does not do ranges
 * answers 200 with the whole file */
static BOOL check_range_response(BackgroundCopyFileImpl *file, HINTERNET req)
{
    BackgroundCopyJobImpl *job = file->owner;
    DWORD code = 0, size = sizeof(code);

    if (WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &code, &size, NULL) &&
        code == 206)
        return TRUE;

    WARN("range request answered with %lu\n", code);
    EnterCriticalSection(&job->cs);
    set_error(job, file, BG_ERROR_CONTEXT_REMOTE_FILE,
              code >= 400 && code < 600 ? (HRESULT)(0x80190000 | code)
                                        : HRESULT_FROM_WIN32(ERROR_WINHTTP_INVALID_SERVER_RESPONSE));
    LeaveCriticalSection(&job->cs);
    return FALSE;
}

/* IBackgroundCopyCallback3::FileRangesTransferred, for a callback that has it, after each range */
static void notify_range_transferred(BackgroundCopyFileImpl *file, const BG_FILE_RANGE *range, ULONG64 length)
{
    BackgroundCopyJobImpl *job = file->owner;
    IBackgroundCopyCallback3 *callback;
    BG_FILE_RANGE done;

    EnterCriticalSection(&job->cs);
    callback = (job->notify_flags & BG_NOTIFY_FILE_RANGES_TRANSFERRED) ? job->callback3 : NULL;
    if (callback) IBackgroundCopyCallback3_AddRef(callback);
    LeaveCriticalSection(&job->cs);
    if (!callback) return;

    done.InitialOffset = range->InitialOffset;
    done.Length = length;
    TRACE("Calling FileRangesTransferred %I64u+%I64u -->\n", done.InitialOffset, done.Length);
    IBackgroundCopyCallback3_FileRangesTransferred(callback, (IBackgroundCopyJob *)&job->IBackgroundCopyJob4_iface,
                                                   (IBackgroundCopyFile *)&file->IBackgroundCopyFile2_iface, 1, &done);
    TRACE("Called FileRangesTransferred <--\n");
    IBackgroundCopyCallback3_Release(callback);
}

static BOOL transfer_file_http(BackgroundCopyFileImpl *file, URL_COMPONENTSW *uc,
                               const WCHAR *tmpfile)
{
    BackgroundCopyJobImpl *job = file->owner;
    HANDLE handle = INVALID_HANDLE_VALUE;
    HINTERNET ses = NULL, con = NULL, req = NULL;
    DWORD flags = (uc->nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    DWORD i, count = file->range_count ? file->range_count : 1;
    struct http_transfer *transfer;
    BOOL ret = FALSE;
    DWORD written;

    if (!(transfer = http_transfer_create(file)))
    {
        job_set_file_error(job, file, BG_ERROR_CONTEXT_REMOTE_FILE, ERROR_OUTOFMEMORY);
        return FALSE;
    }
    if (!(ses = WinHttpOpen(NULL, 0, NULL, NULL, WINHTTP_FLAG_ASYNC))) goto done;
    if (WinHttpSetStatusCallback(ses, progress_callback_http,
                                 WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES |
                                 WINHTTP_CALLBACK_FLAG_REDIRECT, 0) ==
        WINHTTP_INVALID_STATUS_CALLBACK) goto done;

    if (!(con = WinHttpConnect(ses, uc->lpszHostName, uc->nPort, 0))) goto done;

    for (i = 0; i < count; ++i)
    {
        const BG_FILE_RANGE *range = file->range_count ? &file->ranges[i] : NULL;
        ULONG64 left = range && range->Length != BG_LENGTH_TO_EOF ? range->Length : ~(ULONG64)0, got = 0;

        if (!(req = WinHttpOpenRequest(con, NULL, uc->lpszUrlPath, NULL, NULL, NULL, flags))) goto done;
        /* The reference is given back when the handle is closed */
        InterlockedIncrement(&transfer->ref);
        if (!WinHttpSetOption(req, WINHTTP_OPTION_CONTEXT_VALUE, &transfer, sizeof(transfer)))
        {
            http_transfer_release(transfer);
            goto done;
        }
        if (!set_request_credentials(req, job))
        {
            job_set_file_error(job, file, BG_ERROR_CONTEXT_REMOTE_FILE, GetLastError());
            goto done;
        }
        if (range)
        {
            WCHAR header[64];
            if (range->Length == BG_LENGTH_TO_EOF)
                swprintf(header, ARRAY_SIZE(header), L"Range: bytes=%I64u-", range->InitialOffset);
            else
                swprintf(header, ARRAY_SIZE(header), L"Range: bytes=%I64u-%I64u", range->InitialOffset,
                         range->InitialOffset + range->Length - 1);
            if (!WinHttpAddRequestHeaders(req, header, ~0u, WINHTTP_ADDREQ_FLAG_ADD|WINHTTP_ADDREQ_FLAG_REPLACE))
                goto done;
        }

        if (!send_request(req, job, transfer))
        {
            job_set_file_error(job, file, BG_ERROR_CONTEXT_REMOTE_FILE, GetLastError());
            goto done;
        }
        if (!wait_for_completion(job)) goto done;

        if (!(WinHttpReceiveResponse(req, NULL))) goto done;
        if (!wait_for_completion(job)) goto done;

        transitionJobState(job, BG_JOB_STATE_CONNECTING, BG_JOB_STATE_TRANSFERRING);

        if (range)
        {
            if (!check_range_response(file, req)) goto done;
            if (range->Length == BG_LENGTH_TO_EOF)
            {
                DWORD length, size = sizeof(length);
                if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH|WINHTTP_QUERY_FLAG_NUMBER,
                                        NULL, &length, &size, NULL))
                {
                    DWORD k;
                    ULONG64 fixed = 0;

                    EnterCriticalSection(&job->cs);
                    for (k = 0; k < file->range_count; ++k)
                        if (file->ranges[k].Length != BG_LENGTH_TO_EOF) fixed += file->ranges[k].Length;
                    file->fileProgress.BytesTotal = fixed + length;
                    update_job_total(job);
                    LeaveCriticalSection(&job->cs);
                }
            }
        }

        if (handle == INVALID_HANDLE_VALUE)
        {
            if (job_impersonate(job))
            {
                handle = CreateFileW(tmpfile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
                job_revert();
            }
            if (handle == INVALID_HANDLE_VALUE)
            {
                job_set_file_error(job, file, BG_ERROR_CONTEXT_LOCAL_FILE, GetLastError());
                goto done;
            }
        }

        for (;;)
        {
            DWORD want = left < READ_BUFFER_SIZE ? (DWORD)left : READ_BUFFER_SIZE;

            if (!want) break;
            /* No read is under way: read_size and buffer are this thread's until the next one */
            transfer->read_size = 0;
            if (!WinHttpReadData(req, transfer->buffer, want, NULL)) goto done;
            if (!wait_for_completion(job)) goto done;
            if (!transfer->read_size) break;
            if (!WriteFile(handle, transfer->buffer, transfer->read_size, &written, NULL))
            {
                job_set_file_error(job, file, BG_ERROR_CONTEXT_LOCAL_FILE, GetLastError());
                goto done;
            }
            if (left != ~(ULONG64)0) left -= transfer->read_size;
            got += transfer->read_size;

            EnterCriticalSection(&job->cs);
            file->fileProgress.BytesTransferred += transfer->read_size;
            job->jobProgress.BytesTransferred += transfer->read_size;
            LeaveCriticalSection(&job->cs);
        }
        /* A short range answer is a transfer that did not finish */
        if (left && left != ~(ULONG64)0) goto done;

        if (range) notify_range_transferred(file, range, left == ~(ULONG64)0 ? got : range->Length);

        WinHttpCloseHandle(req);
        req = NULL;
    }
    ret = TRUE;

done:
    EnterCriticalSection(&job->cs);
    transfer->ended = TRUE;
    LeaveCriticalSection(&job->cs);
    if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
    http_transfer_release(transfer);
    return ret;
}

static DWORD CALLBACK progress_callback_local(LARGE_INTEGER totalSize, LARGE_INTEGER totalTransferred,
                                              LARGE_INTEGER streamSize, LARGE_INTEGER streamTransferred,
                                              DWORD streamNum, DWORD reason, HANDLE srcFile,
                                              HANDLE dstFile, LPVOID obj)
{
    BackgroundCopyFileImpl *file = obj;
    BackgroundCopyJobImpl *job = file->owner;
    BOOL go_on;
    ULONG64 diff;

    EnterCriticalSection(&job->cs);
    diff = (file->fileProgress.BytesTotal == BG_SIZE_UNKNOWN
            ? totalTransferred.QuadPart
            : totalTransferred.QuadPart - file->fileProgress.BytesTransferred);
    file->fileProgress.BytesTotal = totalSize.QuadPart;
    update_job_total(job);
    file->fileProgress.BytesTransferred = totalTransferred.QuadPart;
    job->jobProgress.BytesTransferred += diff;
    go_on = job->state == BG_JOB_STATE_TRANSFERRING;
    LeaveCriticalSection(&job->cs);

    if (WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0) go_on = FALSE;
    return go_on ? PROGRESS_CONTINUE : PROGRESS_CANCEL;
}

void job_set_file_error(BackgroundCopyJobImpl *job, BackgroundCopyFileImpl *file,
                        BG_ERROR_CONTEXT context, DWORD error)
{
    EnterCriticalSection(&job->cs);
    set_error(job, file, context, HRESULT_FROM_WIN32(error));
    LeaveCriticalSection(&job->cs);
}

static BOOL transfer_file_local(BackgroundCopyFileImpl *file, const WCHAR *tmpname)
{
    BackgroundCopyJobImpl *job = file->owner;
    const WCHAR *ptr;
    BOOL ret = FALSE;

    if (lstrlenW(file->info.RemoteName) > 7 && !wcsnicmp(file->info.RemoteName, L"file://", 7))
        ptr = file->info.RemoteName + 7;
    else
        ptr = file->info.RemoteName;

    if (job_impersonate(job))
    {
        ret = CopyFileExW(ptr, tmpname, progress_callback_local, file, NULL, 0);
        job_revert();
    }
    if (!ret)
    {
        DWORD error = GetLastError();

        WARN("Local file copy failed: error %lu\n", error);
        job_set_file_error(job, file, BG_ERROR_CONTEXT_REMOTE_FILE, error);
    }
    return ret;
}

/* The file is transferred, or not: the job can go on with its next file or is in the error state, unless it
 * was cancelled or completed in the meantime. Cancel waits for this. */
static BOOL finish_file(BackgroundCopyFileImpl *file, BackgroundCopyJobImpl *job, BOOL ok, const WCHAR *tmpfile)
{
    BG_JOB_STATE next = ok ? BG_JOB_STATE_QUEUED : BG_JOB_STATE_ERROR;
    BOOL ret;

    EnterCriticalSection(&job->cs);
    ret = transitionJobState(job, BG_JOB_STATE_CONNECTING, next) ||
          transitionJobState(job, BG_JOB_STATE_TRANSFERRING, next);
    ret = ret && ok;
    if (ret)
    {
        lstrcpyW(file->tempFileName, tmpfile);
        file->fileProgress.Completed = TRUE;
        job->jobProgress.FilesTransferred++;
    }
    LeaveCriticalSection(&job->cs);

    if (!ret && tmpfile && job_impersonate(job))
    {
        if (!DeleteFileW(tmpfile))
            WARN("Couldn't delete %s (%lu)\n", debugstr_w(tmpfile), GetLastError());
        job_revert();
    }
    SetEvent(job->done);
    return ret;
}

BOOL processFile(BackgroundCopyFileImpl *file, BackgroundCopyJobImpl *job)
{
    WCHAR tmpDir[MAX_PATH], tmpName[MAX_PATH];
    WCHAR host[MAX_PATH];
    URL_COMPONENTSW uc;
    DWORD error, dir_len;
    BOOL ret, http;

    uc.dwStructSize      = sizeof(uc);
    uc.nScheme           = 0;
    uc.lpszScheme        = NULL;
    uc.dwSchemeLength    = 0;
    uc.lpszUserName      = NULL;
    uc.dwUserNameLength  = 0;
    uc.lpszPassword      = NULL;
    uc.dwPasswordLength  = 0;
    uc.lpszHostName      = host;
    uc.dwHostNameLength  = ARRAY_SIZE(host);
    uc.nPort             = 0;
    uc.lpszUrlPath       = NULL;
    uc.dwUrlPathLength   = ~0u;
    uc.lpszExtraInfo     = NULL;
    uc.dwExtraInfoLength = 0;
    http = WinHttpCrackUrl(file->info.RemoteName, 0, 0, &uc);

    /* What the events say from here on is about this file. A job that was cancelled is not started. */
    EnterCriticalSection(&job->cs);
    ResetEvent(job->wait);
    ResetEvent(job->done);
    ret = transitionJobState(job, BG_JOB_STATE_QUEUED, http ? BG_JOB_STATE_CONNECTING : BG_JOB_STATE_TRANSFERRING);
    LeaveCriticalSection(&job->cs);
    if (!ret) return FALSE;

    /* The temporary file lies beside the destination, where the owner of the job has to be
     * able to create files anyway. The local name is a full path. */
    for (dir_len = lstrlenW(file->info.LocalName); dir_len; --dir_len)
        if (file->info.LocalName[dir_len - 1] == '\\' || file->info.LocalName[dir_len - 1] == '/')
            break;
    if (dir_len >= MAX_PATH - 14)
        error = ERROR_FILENAME_EXCED_RANGE;
    else
    {
        memcpy(tmpDir, file->info.LocalName, dir_len * sizeof(WCHAR));
        tmpDir[dir_len] = 0;
        ret = FALSE;
        if (job_impersonate(job))
        {
            ret = GetTempFileNameW(tmpDir, L"BIT", 0, tmpName) != 0;
            job_revert();
        }
        error = ret ? ERROR_SUCCESS : GetLastError();
    }

    if (error)
    {
        WARN("Couldn't create temp file: %lu\n", error);
        job_set_file_error(job, file, BG_ERROR_CONTEXT_LOCAL_FILE, error);
        return finish_file(file, job, FALSE, NULL);
    }

    EnterCriticalSection(&job->cs);
    file->fileProgress.BytesTotal = file->range_count ? BackgroundCopyFileRangesTotal(file) : BG_SIZE_UNKNOWN;
    update_job_total(job);
    file->fileProgress.BytesTransferred = 0;
    file->fileProgress.Completed = FALSE;
    LeaveCriticalSection(&job->cs);

    TRACE("Transferring: %s -> %s -> %s\n",
          debugstr_w(file->info.RemoteName),
          debugstr_w(tmpName),
          debugstr_w(file->info.LocalName));

    if (!http)
    {
        TRACE("WinHttpCrackUrl failed, trying local file copy\n");
        ret = transfer_file_local(file, tmpName);
        if (!ret) WARN("local transfer failed\n");
    }
    else
    {
        ret = transfer_file_http(file, &uc, tmpName);
        if (!ret) WARN("HTTP transfer failed\n");
    }
    return finish_file(file, job, ret, tmpName);
}
