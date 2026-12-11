/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     HttpClient: hostile gzip and deflate bodies, hostile progress handlers, the content of a response that
 *              completed at its headers used before its body came, header and charset bounds
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * A small HTTP server listens on 127.0.0.1 (an ephemeral port) inside the test process. No other host is contacted.
 * Where a row states what Windows does, the value is measured on Windows 10; the other rows state the bound or the
 * behaviour this implementation chose (no hang, no crash, no silent truncation, no unbounded memory).
 */

#include <winsock2.h>
#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <stdio.h>
#include <objbase.h>
#include <initguid.h>
#include <winstring.h>
#include <roapi.h>
#include <activation.h>
#include <asyncinfo.h>

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include <windows.foundation.h>
#define WIDL_using_Windows_Storage_Streams
#include <windows.storage.streams.h>
#define WIDL_using_Windows_Web_Http
#define WIDL_using_Windows_Web_Http_Headers
#include <windows.web.http.h>

/* the generic IAsyncOperationWithProgress<T, P> layout */
struct test_op_vtbl
{
    HRESULT (WINAPI *QueryInterface)(void *, REFIID, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *GetIids)(void *, ULONG *, IID **);
    HRESULT (WINAPI *GetRuntimeClassName)(void *, HSTRING *);
    HRESULT (WINAPI *GetTrustLevel)(void *, TrustLevel *);
    HRESULT (WINAPI *put_Progress)(void *, void *);
    HRESULT (WINAPI *get_Progress)(void *, void **);
    HRESULT (WINAPI *put_Completed)(void *, void *);
    HRESULT (WINAPI *get_Completed)(void *, void **);
    HRESULT (WINAPI *GetResults)(void *, void *);
};
struct test_op { const struct test_op_vtbl *lpVtbl; };

#define BODY_SLOW_LEN 100000
#define BOMB_MATCHES  1100000   /* 1100000 matches of 258 bytes: about 270 MiB decoded, above the 256 MiB bound */

/* ---- compressed bodies ---- */

static DWORD crc32_of(const BYTE *p, int len)
{
    DWORD crc = 0xffffffff;
    int i, k;

    for (i = 0; i < len; i++)
    {
        crc ^= p[i];
        for (k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xedb88320 & (0 - (crc & 1)));
    }
    return ~crc;
}

/* a gzip member with one stored deflate block: OUT gets 10 + 5 + LEN + 8 bytes */
static int make_gzip(const char *data, int len, BYTE *out)
{
    static const BYTE head[10] = { 0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 0xff };
    DWORD crc = crc32_of((const BYTE *)data, len);
    int n = 0;

    memcpy(out, head, 10); n = 10;
    out[n++] = 1;   /* the final block, stored */
    out[n++] = len & 0xff; out[n++] = (len >> 8) & 0xff;
    out[n++] = ~len & 0xff; out[n++] = (~len >> 8) & 0xff;
    memcpy(out + n, data, len); n += len;
    out[n++] = crc & 0xff; out[n++] = (crc >> 8) & 0xff; out[n++] = (crc >> 16) & 0xff; out[n++] = crc >> 24;
    out[n++] = len & 0xff; out[n++] = (len >> 8) & 0xff; out[n++] = (len >> 16) & 0xff; out[n++] = len >> 24;
    return n;
}

struct bits { BYTE *p; SIZE_T n; int bit; };

/* appends the LEN bits of a Huffman code, the most significant first (deflate packs codes from the top bit) */
static void put_code(struct bits *b, unsigned code, int len)
{
    while (len--)
    {
        if (!b->bit) b->p[b->n] = 0;
        if ((code >> len) & 1) b->p[b->n] |= 1 << b->bit;
        if (++b->bit == 8) { b->bit = 0; b->n++; }
    }
}

/* a zlib stream of one fixed-Huffman block: a zero byte, then BOMB_MATCHES copies of 258 bytes at distance 1, the end
 * of the block and the Adler-32 of all those zeros. About 1.7 MB that decode to about 270 MiB. */
static BYTE *make_bomb(SIZE_T *size)
{
    struct bits b;
    ULONGLONG total = 1 + (ULONGLONG)258 * BOMB_MATCHES;
    DWORD adler = (DWORD)(((total % 65521) << 16) | 1);
    int i;

    b.p = malloc(BOMB_MATCHES * 2 + 64);
    if (!b.p) return NULL;
    b.p[0] = 0x78; b.p[1] = 0x01;
    b.n = 2; b.bit = 0;
    put_code(&b, 1, 1);         /* BFINAL */
    put_code(&b, 1, 1);         /* BTYPE 01 (fixed), its low bit first */
    put_code(&b, 0, 1);
    put_code(&b, 0x30, 8);      /* the literal 0 */
    for (i = 0; i < BOMB_MATCHES; i++)
    {
        put_code(&b, 0xc5, 8);  /* length 258: symbol 285 */
        put_code(&b, 0, 5);     /* distance 1: code 0 */
    }
    put_code(&b, 0, 7);         /* end of block: symbol 256 */
    if (b.bit) { b.n++; b.bit = 0; }
    b.p[b.n++] = adler >> 24; b.p[b.n++] = (adler >> 16) & 0xff; b.p[b.n++] = (adler >> 8) & 0xff; b.p[b.n++] = adler & 0xff;
    *size = b.n;
    return b.p;
}

/* ---- the server ---- */

static SOCKET listener = INVALID_SOCKET;
static USHORT port;
static HANDLE server_thread;
static volatile LONG server_stop;
static volatile LONG endless_dropped;   /* GetTickCount when the client dropped /endless, 0 before */
static BYTE *bomb;
static SIZE_T bomb_size;

static void send_all(SOCKET s, const char *data, SIZE_T len)
{
    while (len > 0)
    {
        int n = send(s, data, len > 65536 ? 65536 : (int)len, 0);
        if (n <= 0) return;
        data += n;
        len -= n;
    }
}

static void reply(SOCKET s, const char *extra, const void *body, SIZE_T body_len)
{
    char head[8192];
    int n = _snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\n%sContent-Length: %lu\r\nConnection: close\r\n\r\n",
                      extra, (unsigned long)body_len);
    send_all(s, head, n);
    send_all(s, body, body_len);
}

static DWORD WINAPI connection_thread(void *param)
{
    SOCKET s = (SOCKET)(ULONG_PTR)param;
    static char longhead[8192];
    char buf[16385], path[128] = "", method[16] = "", *end = NULL, *cl;
    BYTE gz[256];
    int have = 0, n;
    DWORD timeout = 10000;

    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    while (!end && have < 16384)
    {
        n = recv(s, buf + have, 16384 - have, 0);
        if (n <= 0) goto out;
        have += n;
        buf[have] = 0;
        end = strstr(buf, "\r\n\r\n");
    }
    if (!end) goto out;
    sscanf(buf, "%15s %127s", method, path);

    if (!strcmp(path, "/text"))
        reply(s, "Content-Type: text/plain\r\n", "hello world", 11);
    else if (!strcmp(path, "/delay"))
    {
        Sleep(1000);
        reply(s, "Content-Type: text/plain\r\n", "late", 4);
    }
    else if (!strcmp(path, "/gz-ok"))
    {
        n = make_gzip("hello gzip", 10, gz);
        reply(s, "Content-Type: text/plain\r\nContent-Encoding: gzip\r\n", gz, n);
    }
    else if (!strcmp(path, "/gz-trunc"))
    {
        /* the stream ends inside the stored block: the Content-Length is that of the cut stream */
        n = make_gzip("hello gzip, but cut", 19, gz);
        reply(s, "Content-Type: text/plain\r\nContent-Encoding: gzip\r\n", gz, n - 14);
    }
    else if (!strcmp(path, "/gz-corrupt"))
    {
        n = make_gzip("hello gzip", 10, gz);
        gz[10] = 0x07;      /* block type 11: reserved, an error in every inflater */
        reply(s, "Content-Type: text/plain\r\nContent-Encoding: gzip\r\n", gz, n);
    }
    else if (!strcmp(path, "/gz-trailing"))
    {
        n = make_gzip("hello gzip", 10, gz);
        memcpy(gz + n, "TRAILING", 8);
        reply(s, "Content-Type: text/plain\r\nContent-Encoding: gzip\r\n", gz, n + 8);
    }
    else if (!strcmp(path, "/gz-bomb"))
        reply(s, "Content-Type: application/octet-stream\r\nContent-Encoding: deflate\r\n", bomb, bomb_size);
    else if (!strcmp(path, "/longenc"))
    {
        n = sprintf(longhead, "Content-Type: text/plain\r\nContent-Encoding: ");
        memset(longhead + n, 'x', 100); n += 100;
        strcpy(longhead + n, "\r\n");
        reply(s, longhead, "plain", 5);
    }
    else if (!strcmp(path, "/longcharset"))
    {
        n = sprintf(longhead, "Content-Type: text/plain; charset=");
        memset(longhead + n, 'A', 4000); n += 4000;
        strcpy(longhead + n, "\r\n");
        reply(s, longhead, "hello", 5);
    }
    else if (!strcmp(path, "/utf16odd"))
        reply(s, "Content-Type: text/plain; charset=utf-16le\r\n", "abc", 3);
    else if (!strcmp(path, "/slowbody"))
    {
        /* the headers at once, the body 600 ms later */
        static char body[BODY_SLOW_LEN];
        char head[256];

        memset(body, 'b', sizeof(body));
        n = sprintf(head, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
                    BODY_SLOW_LEN);
        send_all(s, head, n);
        Sleep(600);
        send_all(s, body, sizeof(body));
    }
    else if (!strcmp(path, "/endless"))
    {
        /* the headers announce 10 MB, then one byte every 100 ms for at most 30 s */
        const char *head = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 10000000\r\n"
                           "Connection: close\r\n\r\n";
        DWORD start = GetTickCount();

        send_all(s, head, strlen(head));
        while (GetTickCount() - start < 30000 && !server_stop)
        {
            if (send(s, "e", 1, 0) != 1) { InterlockedExchange(&endless_dropped, GetTickCount() | 1); break; }
            Sleep(100);
        }
    }
    else if (!strcmp(path, "/echo-len"))
    {
        /* the length of the request body the server received, as text */
        long want = 0, got;
        char text[32];

        *end = 0;
        if ((cl = strstr(buf, "Content-Length:")) || (cl = strstr(buf, "content-length:"))) want = atol(cl + 15);
        got = have - (long)(end + 4 - buf);
        while (got < want)
        {
            n = recv(s, buf, sizeof(buf) - 1, 0);
            if (n <= 0) break;
            got += n;
        }
        n = sprintf(text, "%ld", got);
        reply(s, "Content-Type: text/plain\r\n", text, n);
    }
    else
    {
        const char *r = "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(s, r, strlen(r));
    }
out:
    shutdown(s, SD_SEND);
    closesocket(s);
    return 0;
}

static DWORD WINAPI server_proc(void *param)
{
    while (!server_stop)
    {
        fd_set set;
        struct timeval tv = { 0, 100000 };
        SOCKET s;

        FD_ZERO(&set);
        FD_SET(listener, &set);
        if (select(0, &set, NULL, NULL, &tv) <= 0) continue;
        if ((s = accept(listener, NULL, NULL)) == INVALID_SOCKET) continue;
        CloseHandle(CreateThread(NULL, 0, connection_thread, (void *)(ULONG_PTR)s, 0, NULL));
    }
    return 0;
}

static BOOL start_server(void)
{
    WSADATA wsa;
    struct sockaddr_in addr = {0};
    int len = sizeof(addr);

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    WSAStartup(MAKEWORD(2, 2), &wsa);
    server_stop = 0;
    endless_dropped = 0;
    listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener, (struct sockaddr *)&addr, sizeof(addr)) || listen(listener, 64) ||
        getsockname(listener, (struct sockaddr *)&addr, &len))
    {
        ok(0, "the local server could not start: %d\n", WSAGetLastError());
        return FALSE;
    }
    port = ntohs(addr.sin_port);
    server_thread = CreateThread(NULL, 0, server_proc, NULL, 0, NULL);
    return TRUE;
}

static void stop_server(void)
{
    server_stop = 1;
    WaitForSingleObject(server_thread, 5000);
    CloseHandle(server_thread);
    closesocket(listener);
    WSACleanup();
    CoUninitialize();
}

/* ---- client helpers ---- */

static HSTRING hs(const WCHAR *s)
{
    HSTRING h = NULL;
    WindowsCreateString(s, wcslen(s), &h);
    return h;
}

static IActivationFactory *get_factory(const WCHAR *name)
{
    IActivationFactory *f = NULL;
    HSTRING cls = hs(name);
    HRESULT hr = RoGetActivationFactory(cls, &IID_IActivationFactory, (void **)&f);

    ok(hr == S_OK, "RoGetActivationFactory(%ls) returned %lx\n", name, hr);
    WindowsDeleteString(cls);
    return f;
}

static IHttpClient *new_client(void)
{
    IActivationFactory *f = get_factory(L"Windows.Web.Http.HttpClient");
    IInspectable *obj = NULL;
    IHttpClient *client = NULL;

    if (!f) return NULL;
    IActivationFactory_ActivateInstance(f, &obj);
    IActivationFactory_Release(f);
    if (!obj) return NULL;
    IInspectable_QueryInterface(obj, &IID_IHttpClient, (void **)&client);
    IInspectable_Release(obj);
    return client;
}

static IUriRuntimeClass *new_uri(const char *path)
{
    IActivationFactory *f = get_factory(L"Windows.Foundation.Uri");
    IUriRuntimeClassFactory *uf = NULL;
    IUriRuntimeClass *uri = NULL;
    WCHAR text[256];
    HSTRING str;

    if (!f) return NULL;
    IActivationFactory_QueryInterface(f, &IID_IUriRuntimeClassFactory, (void **)&uf);
    IActivationFactory_Release(f);
    if (!uf) return NULL;
    _snwprintf(text, ARRAY_SIZE(text), L"http://127.0.0.1:%u%hs", port, path);
    str = hs(text);
    IUriRuntimeClassFactory_CreateUri(uf, str, &uri);
    WindowsDeleteString(str);
    IUriRuntimeClassFactory_Release(uf);
    return uri;
}

static AsyncStatus wait_op(IInspectable *op, HRESULT *error, DWORD ms)
{
    IAsyncInfo *info = NULL;
    AsyncStatus status = Started;
    DWORD start = GetTickCount();

    if (FAILED(IInspectable_QueryInterface(op, &IID_IAsyncInfo, (void **)&info))) return Started;
    for (;;)
    {
        IAsyncInfo_get_Status(info, &status);
        if (status != Started || GetTickCount() - start > ms) break;
        Sleep(5);
    }
    if (error) IAsyncInfo_get_ErrorCode(info, error);
    IAsyncInfo_Release(info);
    return status;
}

static HRESULT op_results(IInspectable *op, void *out)
{
    return ((struct test_op *)op)->lpVtbl->GetResults(op, out);
}

static void cancel_op(IInspectable *op)
{
    IAsyncInfo *info = NULL;

    if (SUCCEEDED(IInspectable_QueryInterface(op, &IID_IAsyncInfo, (void **)&info)))
    {
        IAsyncInfo_Cancel(info);
        IAsyncInfo_Release(info);
    }
}

static BOOL string_is(HSTRING s, const WCHAR *expected)
{
    UINT32 len;
    const WCHAR *raw;

    if (!s) return FALSE;
    raw = WindowsGetStringRawBuffer(s, &len);
    return len == wcslen(expected) && !wcsncmp(raw, expected, len);
}

static AsyncStatus get_string(IHttpClient *client, const char *path, HSTRING *text, HRESULT *err, DWORD ms)
{
    IUriRuntimeClass *uri = new_uri(path);
    IInspectable *op = NULL;
    AsyncStatus status = Started;

    *text = NULL;
    *err = S_OK;
    if (uri && SUCCEEDED(IHttpClient_GetStringAsync(client, uri, &op)) && op)
    {
        status = wait_op(op, err, ms);
        if (status == Completed) op_results(op, text);
        else if (status == Started) cancel_op(op);
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);
    return status;
}

/* GetBufferAsync to the end: the status and the length of the buffer */
static AsyncStatus get_buffer_len(IHttpClient *client, const char *path, UINT32 *length, HRESULT *err, DWORD ms)
{
    IUriRuntimeClass *uri = new_uri(path);
    IInspectable *op = NULL;
    IBuffer *buffer = NULL;
    AsyncStatus status = Started;

    *length = 0;
    *err = S_OK;
    if (uri && SUCCEEDED(IHttpClient_GetBufferAsync(client, uri, &op)) && op)
    {
        status = wait_op(op, err, ms);
        if (status == Completed && SUCCEEDED(op_results(op, &buffer)) && buffer)
        {
            IBuffer_get_Length(buffer, length);
            IBuffer_Release(buffer);
        }
        else if (status == Started) cancel_op(op);
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);
    return status;
}

/* GetAsync with ResponseHeadersRead to the response */
static IHttpResponseMessage *get_headers_read(IHttpClient *client, const char *path)
{
    IUriRuntimeClass *uri = new_uri(path);
    IInspectable *op = NULL, *response = NULL;
    AsyncStatus status = Started;
    HRESULT err = S_OK;

    if (uri && SUCCEEDED(IHttpClient_GetWithOptionAsync(client, uri, HttpCompletionOption_ResponseHeadersRead, &op)) && op)
    {
        status = wait_op(op, &err, 15000);
        ok(status == Completed, "GetAsync(ResponseHeadersRead) %s: status %d, error %lx\n", path, status, err);
        if (status == Completed) op_results(op, &response);
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);
    return (IHttpResponseMessage *)response;
}

/* ---- gzip and deflate ---- */

START_TEST(HttpGzipHostile)
{
    IHttpClient *client;
    AsyncStatus status;
    HRESULT err;
    HSTRING text;
    UINT32 len;
    DWORD start;

    if (!(bomb = make_bomb(&bomb_size))) { skip("no memory for the compressed body\n"); return; }
    if (!start_server()) goto done;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;

    /* a gzip body is decoded (measured on Windows 10, row H8) */
    status = get_string(client, "/gz-ok", &text, &err, 15000);
    ok(status == Completed && string_is(text, L"hello gzip"), "gzip body: status %d, error %lx, text %ls\n", status, err,
       text ? WindowsGetStringRawBuffer(text, NULL) : L"(null)");
    WindowsDeleteString(text);

    /* a stream that ends early is an error, not a success with the bytes decoded so far */
    status = get_string(client, "/gz-trunc", &text, &err, 15000);
    ok(status == Error, "truncated gzip body: status %d, error %lx, text %ls\n", status, err,
       text ? WindowsGetStringRawBuffer(text, NULL) : L"(null)");
    WindowsDeleteString(text);

    /* a corrupt stream is an error */
    status = get_string(client, "/gz-corrupt", &text, &err, 15000);
    ok(status == Error, "corrupt gzip body: status %d, error %lx\n", status, err);
    WindowsDeleteString(text);

    /* bytes after the end of the stream: the operation ends (this implementation ignores them; not measured) */
    status = get_string(client, "/gz-trailing", &text, &err, 15000);
    ok(status == Completed || status == Error, "gzip body with trailing bytes: status %d\n", status);
    trace("gzip body with trailing bytes: status %d, error %lx, text %ls\n", status, err,
          text ? WindowsGetStringRawBuffer(text, NULL) : L"(null)");
    WindowsDeleteString(text);

    /* about 1.7 MB that decode to about 270 MiB: the decoder stops at the body bound (256 MiB) and fails */
    start = GetTickCount();
    status = get_buffer_len(client, "/gz-bomb", &len, &err, 180000);
    ok(status == Error && err == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE),
       "a deflate bomb: status %d, error %lx, buffer length %u\n", status, err, len);
    trace("deflate bomb of %lu bytes: status %d after %lu ms\n", (unsigned long)bomb_size, status, GetTickCount() - start);

    /* a Content-Encoding value that is not gzip or deflate: the body comes as it is */
    status = get_buffer_len(client, "/longenc", &len, &err, 15000);
    ok(status == Completed && len == 5, "unknown long Content-Encoding: status %d, error %lx, length %u\n", status, err,
       len);

    IHttpClient_Release(client);
done:
    stop_server();
    free(bomb);
    bomb = NULL;
}

/* ---- charset bounds ---- */

START_TEST(HttpCharsetHostile)
{
    IHttpClient *client;
    AsyncStatus status;
    HRESULT err;
    HSTRING text;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;

    /* a charset name of 4000 characters is not known: the body is read as UTF-8 */
    status = get_string(client, "/longcharset", &text, &err, 15000);
    ok(status == Completed && string_is(text, L"hello"), "a charset of 4000 characters: status %d, error %lx\n", status,
       err);
    WindowsDeleteString(text);

    /* UTF-16 with an odd number of bytes: the operation ends */
    status = get_string(client, "/utf16odd", &text, &err, 15000);
    ok(status == Completed || status == Error, "UTF-16 body of 3 bytes: status %d\n", status);
    WindowsDeleteString(text);

    IHttpClient_Release(client);
done:
    stop_server();
}

/* ---- progress handlers ---- */

struct test_progress_vtbl
{
    HRESULT (WINAPI *QueryInterface)(void *, REFIID, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *Invoke)(void *, void *, HttpProgress);
};

enum handler_action { ACT_COUNT, ACT_CANCEL, ACT_CLOSE_CLIENT, ACT_BLOCK, ACT_RESET };

struct test_handler
{
    const struct test_progress_vtbl *lpVtbl;
    volatile LONG ref, count;
    enum handler_action action;
    int stage;                  /* ACT_CANCEL: the stage at which the operation is cancelled */
    IInspectable *op;
    IClosable *closable;        /* ACT_CLOSE_CLIENT */
    HANDLE in_handler, may_return;
    DWORD main_thread;
    volatile LONG blocked, timed_out, acted;
};

static HRESULT WINAPI handler_QI(void *iface, REFIID iid, void **out)
{
    *out = iface;
    InterlockedIncrement(&((struct test_handler *)iface)->ref);
    return S_OK;
}
static ULONG WINAPI handler_AddRef(void *iface) { return InterlockedIncrement(&((struct test_handler *)iface)->ref); }
static ULONG WINAPI handler_Release(void *iface) { return InterlockedDecrement(&((struct test_handler *)iface)->ref); }

static HRESULT WINAPI handler_Invoke(void *iface, void *info, HttpProgress progress)
{
    struct test_handler *h = iface;

    InterlockedIncrement(&h->count);
    switch (h->action)
    {
    case ACT_CANCEL:
        if (progress.Stage == h->stage && !InterlockedExchange(&h->acted, 1)) cancel_op(h->op);
        break;
    case ACT_CLOSE_CLIENT:
        if (!InterlockedExchange(&h->acted, 1) && h->closable) IClosable_Close(h->closable);
        break;
    case ACT_BLOCK:
        /* the first call on a thread other than the test's waits until the test set another handler */
        if (GetCurrentThreadId() != h->main_thread && !InterlockedExchange(&h->blocked, 1))
        {
            SetEvent(h->in_handler);
            if (WaitForSingleObject(h->may_return, 5000) == WAIT_TIMEOUT) h->timed_out = 1;
        }
        break;
    case ACT_RESET:
        /* the handler sets itself again from inside its own call */
        ((struct test_op *)h->op)->lpVtbl->put_Progress(h->op, h);
        break;
    default:
        break;
    }
    return S_OK;
}
static const struct test_progress_vtbl handler_vtbl = { handler_QI, handler_AddRef, handler_Release, handler_Invoke };

static void init_handler(struct test_handler *h, enum handler_action action)
{
    memset(h, 0, sizeof(*h));
    h->lpVtbl = &handler_vtbl;
    h->ref = 1;
    h->action = action;
    h->main_thread = GetCurrentThreadId();
}

START_TEST(HttpProgressHostile)
{
    static const int stages[6] = { 10, 30, 50, 70, 80, 90 };
    struct test_handler h, h2;
    IHttpClient *client;
    IUriRuntimeClass *uri;
    IInspectable *op;
    AsyncStatus status;
    HRESULT hr, err;
    DWORD start, took;
    int i, k;

    if (!start_server()) return;

    /* a handler that closes the client: the request goes on (Close does not cancel, measured on Windows 10, row H3) */
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;
    init_handler(&h, ACT_CLOSE_CLIENT);
    IHttpClient_QueryInterface(client, &IID_IClosable, (void **)&h.closable);
    uri = new_uri("/delay");
    op = NULL;
    hr = IHttpClient_GetAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetAsync returned %lx\n", hr);
    IHttpClient_Release(client);    /* the handler holds the last reference of the test, through IClosable */
    if (op)
    {
        ((struct test_op *)op)->lpVtbl->put_Progress(op, &h);
        status = wait_op(op, &err, 15000);
        ok(status == Completed, "a handler that closed the client: status %d, error %lx\n", status, err);
        ok(h.acted == 1, "the handler was not called\n");
        IInspectable_Release(op);
    }
    if (h.closable) IClosable_Release(h.closable);
    IUriRuntimeClass_Release(uri);

    /* a handler that cancels the operation at each stage: the operation ends Canceled */
    client = new_client();
    if (!client) goto done;
    uri = new_uri("/delay");
    for (i = 0; i < 6; i++)
    {
        for (k = 0; k < 3; k++)
        {
            init_handler(&h, ACT_CANCEL);
            h.stage = stages[i];
            op = NULL;
            hr = IHttpClient_GetAsync(client, uri, &op);
            if (FAILED(hr) || !op) { ok(0, "GetAsync returned %lx\n", hr); continue; }
            h.op = op;
            ((struct test_op *)op)->lpVtbl->put_Progress(op, &h);
            status = wait_op(op, &err, 15000);
            ok(status == Canceled, "a handler that cancels at stage %d: status %d, error %lx\n", stages[i], status, err);
            IInspectable_Release(op);
        }
    }

    /* a handler that runs on the worker and waits for the test, which meanwhile sets another handler: setting it does
     * not wait for the running call */
    init_handler(&h, ACT_BLOCK);
    init_handler(&h2, ACT_COUNT);
    h.in_handler = CreateEventW(NULL, TRUE, FALSE, NULL);
    h.may_return = CreateEventW(NULL, TRUE, FALSE, NULL);
    op = NULL;
    hr = IHttpClient_GetAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetAsync returned %lx\n", hr);
    if (op)
    {
        ((struct test_op *)op)->lpVtbl->put_Progress(op, &h);
        if (WaitForSingleObject(h.in_handler, 10000) == WAIT_OBJECT_0)
        {
            start = GetTickCount();
            hr = ((struct test_op *)op)->lpVtbl->put_Progress(op, &h2);
            took = GetTickCount() - start;
            SetEvent(h.may_return);
            ok(hr == S_OK, "put_Progress returned %lx\n", hr);
            ok(took < 1000, "put_Progress waited %lu ms for the handler running on another thread\n", took);
            ok(!h.timed_out, "the running handler timed out waiting for the test\n");
        }
        else
            skip("no progress call came on the worker\n");
        status = wait_op(op, &err, 15000);
        ok(status == Completed, "status %d, error %lx\n", status, err);
        Sleep(200);
        ok(h2.count > 0, "the handler set during a call got no call\n");
        ok(h.count + h2.count == 8, "%ld + %ld progress calls, expected 8\n", h.count, h2.count);
        IInspectable_Release(op);
    }
    SetEvent(h.may_return);
    CloseHandle(h.in_handler);
    CloseHandle(h.may_return);

    /* a handler that sets itself again from inside its call: every stage once, no hang */
    init_handler(&h, ACT_RESET);
    op = NULL;
    hr = IHttpClient_GetAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetAsync returned %lx\n", hr);
    if (op)
    {
        h.op = op;
        ((struct test_op *)op)->lpVtbl->put_Progress(op, &h);
        status = wait_op(op, &err, 15000);
        ok(status == Completed, "status %d, error %lx\n", status, err);
        Sleep(200);
        ok(h.count == 8, "%ld progress calls for a handler that sets itself again, expected 8\n", h.count);
        ((struct test_op *)op)->lpVtbl->put_Progress(op, NULL);
        IInspectable_Release(op);
    }

    IUriRuntimeClass_Release(uri);
    IHttpClient_Release(client);
done:
    stop_server();
}

/* ---- the content of a response that completed at its headers ---- */

static IHttpContent *response_content(IHttpResponseMessage *msg)
{
    IHttpContent *content = NULL;

    if (msg) IHttpResponseMessage_get_Content(msg, &content);
    return content;
}

START_TEST(HttpHeadersReadHostile)
{
    IHttpClient *client;
    IHttpResponseMessage *msg, *msg2;
    IHttpContent *content, *content2;
    IStringable *stringable = NULL;
    IUriRuntimeClass *uri;
    IInspectable *op;
    AsyncStatus status;
    HRESULT hr, err;
    HSTRING text = NULL;
    DWORD start;
    int i;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;

    /* the content, whose body comes 600 ms after the headers, is the body of another request at once: the request
     * sends the whole body, not what was there when it was made */
    msg = get_headers_read(client, "/slowbody");
    content = response_content(msg);
    ok(content != NULL, "no content\n");
    if (content)
    {
        uri = new_uri("/echo-len");
        op = NULL;
        hr = IHttpClient_PostAsync(client, uri, content, &op);
        ok(hr == S_OK && op, "PostAsync returned %lx\n", hr);
        if (op)
        {
            status = wait_op(op, &err, 15000);
            ok(status == Completed, "PostAsync of a content still arriving: status %d, error %lx\n", status, err);
            msg2 = NULL;
            if (status == Completed) op_results(op, &msg2);
            content2 = response_content(msg2);
            if (content2)
            {
                IHttpContent_QueryInterface(content2, &IID_IStringable, (void **)&stringable);
                if (stringable) IStringable_ToString(stringable, &text);
                ok(string_is(text, L"100000"), "the server got %ls bytes, expected 100000\n",
                   text ? WindowsGetStringRawBuffer(text, NULL) : L"(null)");
                WindowsDeleteString(text);
                text = NULL;
                if (stringable) IStringable_Release(stringable);
                stringable = NULL;
                IHttpContent_Release(content2);
            }
            if (msg2) IHttpResponseMessage_Release(msg2);
            IInspectable_Release(op);
        }
        IUriRuntimeClass_Release(uri);
        IHttpContent_Release(content);
    }
    if (msg) IHttpResponseMessage_Release(msg);

    /* ToString of such a content gives the whole body */
    msg = get_headers_read(client, "/slowbody");
    content = response_content(msg);
    if (content)
    {
        UINT32 len = 0;

        IHttpContent_QueryInterface(content, &IID_IStringable, (void **)&stringable);
        ok(stringable != NULL, "the content is not IStringable\n");
        if (stringable)
        {
            hr = IStringable_ToString(stringable, &text);
            if (text) WindowsGetStringRawBuffer(text, &len);
            ok(hr == S_OK && len == BODY_SLOW_LEN, "ToString of a content still arriving: %lx, %u characters\n", hr, len);
            WindowsDeleteString(text);
            text = NULL;
            IStringable_Release(stringable);
            stringable = NULL;
        }
        IHttpContent_Release(content);
    }
    if (msg) IHttpResponseMessage_Release(msg);

    /* a response dropped before its endless body ends: the client stops reading and drops the connection */
    endless_dropped = 0;
    msg = get_headers_read(client, "/endless");
    start = GetTickCount();
    if (msg) IHttpResponseMessage_Release(msg);
    while (!endless_dropped && GetTickCount() - start < 10000) Sleep(50);
    ok(endless_dropped != 0, "the connection of a dropped response was still read after %lu ms\n", GetTickCount() - start);

    /* Cancel at any time around the completion at the headers: every operation ends */
    uri = new_uri("/text");
    for (i = 0; i < 100; i++)
    {
        op = NULL;
        if (FAILED(IHttpClient_GetWithOptionAsync(client, uri, HttpCompletionOption_ResponseHeadersRead, &op)) || !op)
            continue;
        if (i % 4) Sleep(i % 9);
        cancel_op(op);
        status = wait_op(op, &err, 15000);
        ok(status != Started, "round %d: the operation did not end\n", i);
        if (status == Completed)
        {
            msg = NULL;
            op_results(op, &msg);
            if (msg) IHttpResponseMessage_Release(msg);
        }
        IInspectable_Release(op);
    }
    IUriRuntimeClass_Release(uri);

    IHttpClient_Release(client);
done:
    stop_server();
}
