/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for Windows.Web.Http requests (HttpClient over WinHTTP) against a local HTTP server
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The tests start a small HTTP server on 127.0.0.1 (an ephemeral port) inside the test process: no other host is
 * contacted. Every request of the server's own paths is answered from memory.
 */

#include <winsock2.h>
#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#ifndef ERROR_WINHTTP_CONNECTION_ERROR
#define ERROR_WINHTTP_CONNECTION_ERROR 12030
#endif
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

/* IBufferByteAccess (public) */
DEFINE_GUID(IID_Test_BufferByteAccess, 0x905a0fef, 0xbc53, 0x11df, 0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda);
struct test_byte_access_vtbl
{
    HRESULT (WINAPI *QueryInterface)(void *, REFIID, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *Buffer)(void *, BYTE **);
};
struct test_byte_access { const struct test_byte_access_vtbl *lpVtbl; };

/* the generic IAsyncOperationWithProgress<T, P> layout: the result type only shows in GetResults' out parameter */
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

/* a completed handler: IUnknown plus Invoke(info, status); it answers every interface (the identifier of the handler
 * depends on the result type) */
struct test_handler_vtbl
{
    HRESULT (WINAPI *QueryInterface)(void *, REFIID, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *Invoke)(void *, void *, AsyncStatus);
};
struct test_handler { const struct test_handler_vtbl *lpVtbl; LONG ref; volatile LONG calls; volatile LONG status; };

static HRESULT WINAPI handler_QI(void *iface, REFIID iid, void **out)
{
    *out = iface;
    InterlockedIncrement(&((struct test_handler *)iface)->ref);
    return S_OK;
}
static ULONG WINAPI handler_AddRef(void *iface) { return InterlockedIncrement(&((struct test_handler *)iface)->ref); }
static ULONG WINAPI handler_Release(void *iface) { return InterlockedDecrement(&((struct test_handler *)iface)->ref); }
static HRESULT WINAPI handler_Invoke(void *iface, void *info, AsyncStatus status)
{
    struct test_handler *h = iface;
    InterlockedExchange(&h->status, status);
    InterlockedIncrement(&h->calls);
    return S_OK;
}
static const struct test_handler_vtbl handler_vtbl = { handler_QI, handler_AddRef, handler_Release, handler_Invoke };

/* ---- the server ---- */

static SOCKET listen_sock = INVALID_SOCKET;
static USHORT server_port;
static HANDLE server_thread;
static volatile LONG server_stop;
static volatile LONG saw_authorization;
static volatile LONG hang_closed;
static volatile LONG hang_started;

#define HANG_SECONDS 12

static void send_all(SOCKET s, const char *data, int len)
{
    while (len > 0)
    {
        int n = send(s, data, len, 0);
        if (n <= 0) return;
        data += n;
        len -= n;
    }
}

static void reply(SOCKET s, const char *status, const char *extra, const char *body, int body_len)
{
    char head[512];
    int n = sprintf(head, "HTTP/1.1 %s\r\n%sContent-Length: %d\r\nConnection: close\r\n\r\n", status, extra, body_len);
    send_all(s, head, n);
    send_all(s, body, body_len);
}

static const char *find_header(const char *req, const char *name, char *out, int cap)
{
    const char *p = req;
    size_t len = strlen(name);

    while ((p = strstr(p, "\r\n")))
    {
        p += 2;
        if (!_strnicmp(p, name, len) && p[len] == ':')
        {
            const char *v = p + len + 1, *e;
            while (*v == ' ') v++;
            e = strstr(v, "\r\n");
            if (!e) e = v + strlen(v);
            if (e - v >= cap) return NULL;
            memcpy(out, v, e - v);
            out[e - v] = 0;
            return out;
        }
    }
    return NULL;
}

static DWORD WINAPI connection_thread(void *param)
{
    SOCKET s = (SOCKET)(ULONG_PTR)param;
    char buf[65536 + 1];
    int have = 0, hdr_end = -1, body_len = 0;
    char path[128] = "", method[16] = "", tmp[256];
    DWORD timeout = 5000;

    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    while (hdr_end < 0 && have < 65536)
    {
        int n = recv(s, buf + have, 65536 - have, 0);
        char *p;
        if (n <= 0) goto out;
        have += n;
        buf[have] = 0;
        if ((p = strstr(buf, "\r\n\r\n"))) hdr_end = (int)(p - buf) + 4;
    }
    if (hdr_end < 0) goto out;
    sscanf(buf, "%15s %127s", method, path);
    if (find_header(buf, "Content-Length", tmp, sizeof(tmp))) body_len = atoi(tmp);
    while (have < hdr_end + body_len && have < 65536)
    {
        int n = recv(s, buf + have, 65536 - have, 0);
        if (n <= 0) goto out;
        have += n;
    }
    buf[have] = 0;
    if (find_header(buf, "Authorization", tmp, sizeof(tmp))) InterlockedIncrement(&saw_authorization);

    if (!strcmp(path, "/text"))
        reply(s, "200 OK", "Content-Type: text/plain; charset=utf-8\r\nX-Test: abc\r\n", "hello world", 11);
    else if (!strcmp(path, "/bin"))
    {
        char data[256];
        int i;
        for (i = 0; i < 256; i++) data[i] = (char)i;
        reply(s, "200 OK", "Content-Type: application/octet-stream\r\n", data, 256);
    }
    else if (!strcmp(path, "/404"))
        reply(s, "404 Not Found", "Content-Type: text/plain\r\n", "missing", 7);
    else if (!strcmp(path, "/redir"))
        reply(s, "302 Found", "Location: /text\r\n", "", 0);
    else if (!strcmp(path, "/echo"))
    {
        char out[1024], ctype[128] = "-", probe[128] = "-";
        int n;
        find_header(buf, "Content-Type", ctype, sizeof(ctype));
        find_header(buf, "X-Probe", probe, sizeof(probe));
        n = sprintf(out, "%s|%s|", method, ctype);
        memcpy(out + n, buf + hdr_end, body_len);
        n += body_len;
        n += sprintf(out + n, "|%s", probe);
        reply(s, "200 OK", "Content-Type: text/plain; charset=utf-8\r\n", out, n);
    }
    else if (!strcmp(path, "/reqhdrs"))
    {
        /* the header lines of the request, in their order, as one text with '|' between them */
        char out[2048];
        const char *p = strstr(buf, "\r\n"), *e;
        int n = 0;

        while (p && (p += 2) < buf + hdr_end - 2 && n < 1900)
        {
            e = strstr(p, "\r\n");
            if (!e) break;
            memcpy(out + n, p, e - p);
            n += (int)(e - p);
            out[n++] = '|';
            p = e;
        }
        reply(s, "200 OK", "Content-Type: text/plain; charset=utf-8\r\n", out, n);
    }
    else if (!strcmp(path, "/gzip"))
    {
        /* gzip of "hello" (25 bytes), as a server answers a client that sent Accept-Encoding: gzip */
        static const char gz[25] = { 0x1f, (char)0x8b, 8, 0, 0, 0, 0, 0, 0, 3, (char)0xcb, 0x48, (char)0xcd, (char)0xc9, (char)0xc9, 7, 0,
                                     (char)0x86, (char)0xa6, 0x10, 0x36, 5, 0, 0, 0 };
        if (find_header(buf, "Accept-Encoding", tmp, sizeof(tmp)) && strstr(tmp, "gzip"))
            reply(s, "200 OK", "Content-Type: text/plain\r\nContent-Encoding: gzip\r\n", gz, 25);
        else
            reply(s, "200 OK", "Content-Type: text/plain\r\n", "hello", 5);
    }
    else if (!strcmp(path, "/badutf8"))
        reply(s, "200 OK", "Content-Type: text/plain; charset=utf-8\r\n", "h\xff" "i", 3);
    else if (!strcmp(path, "/slow"))
    {
        /* the headers at once, the body of 9 bytes after 2 seconds */
        const char *head = "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: 9\r\nConnection: close\r\n\r\n";
        send_all(s, head, (int)strlen(head));
        Sleep(2000);
        send_all(s, "slow-body", 9);
    }
    else if (!strcmp(path, "/hang"))
    {
        /* no answer: wait until the client goes away */
        DWORD start = GetTickCount();
        timeout = 1000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
        InterlockedIncrement(&hang_started);
        while (GetTickCount() - start < HANG_SECONDS * 1000)
        {
            char c;
            int n = recv(s, &c, 1, 0);
            if (n == 0 || (n < 0 && WSAGetLastError() != WSAETIMEDOUT))
            {
                InterlockedIncrement(&hang_closed);
                break;
            }
        }
    }
    else if (!strcmp(path, "/manyheaders"))
    {
        /* 200 headers */
        char head[16384];
        int n = sprintf(head, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\nX-Keep: kept\r\n"), i;
        for (i = 0; i < 200; i++) n += sprintf(head + n, "X-N%d: v\r\n", i);
        n += sprintf(head + n, "\r\nok");
        send_all(s, head, n);
    }
    else if (!strcmp(path, "/longheaders"))
    {
        /* a name of 300 characters and a value of 20000: both over the bounds; one normal header */
        static char head[40000];
        int n = sprintf(head, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\nX-Keep: kept\r\n"), i;
        for (i = 0; i < 300; i++) head[n++] = 'N';
        n += sprintf(head + n, ": v\r\nX-Longvalue: ");
        for (i = 0; i < 20000; i++) head[n++] = 'V';
        n += sprintf(head + n, "\r\n\r\nok");
        send_all(s, head, n);
    }
    else if (!strcmp(path, "/bigheaders"))
    {
        /* 20 headers of 16000 characters: 320000 bytes of header text, over the 256 KB bound of a collection */
        static char head[400000];
        int n = sprintf(head, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n"), i, j;
        for (i = 0; i < 20; i++)
        {
            n += sprintf(head + n, "X-Big%d: ", i);
            for (j = 0; j < 16000; j++) head[n++] = 'V';
            head[n++] = '\r'; head[n++] = '\n';
        }
        n += sprintf(head + n, "\r\nok");
        send_all(s, head, n);
    }
    else if (!strcmp(path, "/chunkedlie"))
    {
        /* a chunk that says 0xFFFFFFF0 bytes and delivers 5, then the peer closes */
        const char *r = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\nFFFFFFF0\r\nhello";
        send_all(s, r, (int)strlen(r));
    }
    else if (!strcmp(path, "/shortbody"))
    {
        const char *r = "HTTP/1.1 200 OK\r\nContent-Length: 1000\r\nConnection: close\r\n\r\n0123456789";
        send_all(s, r, (int)strlen(r));
    }
    else if (!strcmp(path, "/loop"))
        reply(s, "302 Found", "Location: /loop\r\n", "", 0);
    else if (!strcmp(path, "/over"))
    {
        /* a body one byte over the 256 MB bound of a response */
        static char block[65536];
        unsigned long long total = 256ull * 1024 * 1024 + 1, sent = 0;
        char head[160];
        int n = sprintf(head, "HTTP/1.1 200 OK\r\nContent-Length: %llu\r\nConnection: close\r\n\r\n", total);
        send_all(s, head, n);
        while (sent < total)
        {
            int part = total - sent < sizeof(block) ? (int)(total - sent) : (int)sizeof(block);
            if (send(s, block, part, 0) <= 0) break;
            sent += part;
        }
    }
    else
        reply(s, "400 Bad Request", "", "", 0);
out:
    closesocket(s);
    return 0;
}

static DWORD WINAPI server_proc(void *param)
{
    while (!server_stop)
    {
        fd_set set;
        struct timeval tv = { 0, 100000 };
        SOCKET c;

        FD_ZERO(&set);
        FD_SET(listen_sock, &set);
        if (select(0, &set, NULL, NULL, &tv) <= 0) continue;
        if ((c = accept(listen_sock, NULL, NULL)) == INVALID_SOCKET) continue;
        CloseHandle(CreateThread(NULL, 0, connection_thread, (void *)(ULONG_PTR)c, 0, NULL));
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
    saw_authorization = hang_closed = hang_started = 0;
    listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listen_sock, (struct sockaddr *)&addr, sizeof(addr)) || listen(listen_sock, 16) ||
        getsockname(listen_sock, (struct sockaddr *)&addr, &len))
    {
        ok(0, "the local server could not start: %d\n", WSAGetLastError());
        return FALSE;
    }
    server_port = ntohs(addr.sin_port);
    server_thread = CreateThread(NULL, 0, server_proc, NULL, 0, NULL);
    return TRUE;
}

static void stop_server(void)
{
    server_stop = 1;
    WaitForSingleObject(server_thread, 5000);
    CloseHandle(server_thread);
    closesocket(listen_sock);
    WSACleanup();
    CoUninitialize();
}

/* a port nothing listens on */
static USHORT closed_port(void)
{
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in addr = {0};
    int len = sizeof(addr);
    USHORT port;

    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(s, (struct sockaddr *)&addr, sizeof(addr));
    getsockname(s, (struct sockaddr *)&addr, &len);
    port = ntohs(addr.sin_port);
    closesocket(s);
    return port;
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
    HRESULT hr;

    if (!f) return NULL;
    hr = IActivationFactory_ActivateInstance(f, &obj);
    ok(hr == S_OK, "ActivateInstance returned %lx\n", hr);
    IActivationFactory_Release(f);
    if (!obj) return NULL;
    hr = IInspectable_QueryInterface(obj, &IID_IHttpClient, (void **)&client);
    ok(hr == S_OK, "QueryInterface(IHttpClient) returned %lx\n", hr);
    IInspectable_Release(obj);
    return client;
}

static IUriRuntimeClass *new_uri(USHORT port, const char *path)
{
    IActivationFactory *f = get_factory(L"Windows.Foundation.Uri");
    IUriRuntimeClassFactory *uf = NULL;
    IUriRuntimeClass *uri = NULL;
    WCHAR text[9100];
    HSTRING str;
    HRESULT hr;

    if (!f) return NULL;
    hr = IActivationFactory_QueryInterface(f, &IID_IUriRuntimeClassFactory, (void **)&uf);
    ok(hr == S_OK, "QueryInterface(IUriRuntimeClassFactory) returned %lx\n", hr);
    IActivationFactory_Release(f);
    if (!uf) return NULL;
    _snwprintf(text, ARRAY_SIZE(text), L"http://127.0.0.1:%u%hs", port, path);
    str = hs(text);
    hr = IUriRuntimeClassFactory_CreateUri(uf, str, &uri);
    ok(hr == S_OK, "CreateUri returned %lx\n", hr);
    WindowsDeleteString(str);
    IUriRuntimeClassFactory_Release(uf);
    return uri;
}

/* waits for the operation to leave the Started state; returns the final status */
static AsyncStatus wait_op(IInspectable *op, HRESULT *error, DWORD ms)
{
    IAsyncInfo *info = NULL;
    AsyncStatus status = Started;
    DWORD start = GetTickCount();
    HRESULT hr;

    hr = IInspectable_QueryInterface(op, &IID_IAsyncInfo, (void **)&info);
    ok(hr == S_OK, "QueryInterface(IAsyncInfo) returned %lx\n", hr);
    if (!info) return Started;
    for (;;)
    {
        hr = IAsyncInfo_get_Status(info, &status);
        ok(hr == S_OK, "get_Status returned %lx\n", hr);
        if (status != Started || GetTickCount() - start > ms) break;
        Sleep(20);
    }
    if (error) IAsyncInfo_get_ErrorCode(info, error);
    IAsyncInfo_Release(info);
    return status;
}

static HRESULT op_results(IInspectable *op, void *out)
{
    struct test_op *o = (struct test_op *)op;
    return o->lpVtbl->GetResults(op, out);
}

static void put_handler(IInspectable *op, struct test_handler *h)
{
    struct test_op *o = (struct test_op *)op;
    HRESULT hr = o->lpVtbl->put_Completed(op, h);
    ok(hr == S_OK, "put_Completed returned %lx\n", hr);
}

#define GET_STRING_RESULT(op, status_var, text_var)                                            \
    do {                                                                                       \
        HRESULT err_ = E_FAIL;                                                                 \
        (status_var) = wait_op((op), &err_, 15000);                                            \
        (text_var) = NULL;                                                                     \
        if ((status_var) == Completed)                                                         \
        {                                                                                      \
            HRESULT hr_ = op_results((op), &(text_var));                                       \
            ok(hr_ == S_OK, "GetResults returned %lx\n", hr_);                                 \
        }                                                                                      \
    } while (0)

static BOOL string_is(HSTRING s, const WCHAR *expected)
{
    UINT32 len;
    const WCHAR *raw;

    if (!s) return FALSE;
    raw = WindowsGetStringRawBuffer(s, &len);
    return len == wcslen(expected) && !wcsncmp(raw, expected, len);
}

/* the string of a response's content, read as UTF-8 text of the echo server */
static HSTRING content_string(IHttpContent *content, AsyncStatus *status)
{
    IInspectable *op = NULL;
    HSTRING text = NULL;
    HRESULT hr = IHttpContent_ReadAsStringAsync(content, (void *)&op);

    ok(hr == S_OK, "ReadAsStringAsync returned %lx\n", hr);
    *status = Started;
    if (op)
    {
        GET_STRING_RESULT(op, *status, text);
        IInspectable_Release(op);
    }
    return text;
}

/* ---- tests ---- */

START_TEST(HttpGetString)
{
    IHttpClient *client;
    IUriRuntimeClass *uri;
    IInspectable *op = NULL;
    struct test_handler handler = { &handler_vtbl, 1, 0, -1 };
    AsyncStatus status;
    HSTRING text;
    HRESULT hr;
    IAsyncInfo *info;
    UINT32 id = 0;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;

    uri = new_uri(server_port, "/text");
    hr = IHttpClient_GetStringAsync(client, uri, &op);
    ok(hr == S_OK, "GetStringAsync returned %lx\n", hr);
    ok(op != NULL, "no operation\n");
    if (op)
    {
        put_handler(op, &handler);
        hr = IInspectable_QueryInterface(op, &IID_IAsyncInfo, (void **)&info);
        ok(hr == S_OK, "QueryInterface(IAsyncInfo) returned %lx\n", hr);
        if (info)
        {
            hr = IAsyncInfo_get_Id(info, &id);
            ok(hr == S_OK && id != 0, "get_Id returned %lx, %u\n", hr, id);
            IAsyncInfo_Release(info);
        }
        GET_STRING_RESULT(op, status, text);
        ok(status == Completed, "status %d\n", status);
        ok(string_is(text, L"hello world"), "got %ls\n", text ? WindowsGetStringRawBuffer(text, NULL) : L"(null)");
        WindowsDeleteString(text);
        Sleep(100);
        ok(handler.calls == 1, "the completed handler was called %ld times\n", handler.calls);
        ok(handler.status == Completed, "the handler saw status %ld\n", handler.status);
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);

    /* a redirect is followed as WinHTTP's default does */
    uri = new_uri(server_port, "/redir");
    op = NULL;
    hr = IHttpClient_GetStringAsync(client, uri, &op);
    ok(hr == S_OK, "GetStringAsync returned %lx\n", hr);
    if (op)
    {
        GET_STRING_RESULT(op, status, text);
        ok(status == Completed, "redirect: status %d\n", status);
        ok(string_is(text, L"hello world"), "redirect: got %ls\n", text ? WindowsGetStringRawBuffer(text, NULL) : L"(null)");
        WindowsDeleteString(text);
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);

    ok(saw_authorization == 0, "an Authorization header was sent\n");
    IHttpClient_Release(client);
done:
    stop_server();
}

START_TEST(HttpGetBuffer)
{
    IHttpClient *client;
    IUriRuntimeClass *uri;
    IInspectable *op = NULL, *buffer = NULL;
    IHttpResponseMessage *response = NULL;
    IHttpContent *content = NULL;
    AsyncStatus status;
    HRESULT hr, err = E_FAIL;
    UINT32 len = 0, cap = 0;
    struct test_byte_access *access = NULL;
    BYTE *data = NULL;
    HttpStatusCode code = 0;
    HSTRING text;
    int i;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;

    /* GetBufferAsync */
    uri = new_uri(server_port, "/bin");
    hr = IHttpClient_GetBufferAsync(client, uri, &op);
    ok(hr == S_OK, "GetBufferAsync returned %lx\n", hr);
    if (op)
    {
        status = wait_op(op, &err, 15000);
        ok(status == Completed, "status %d, error %lx\n", status, err);
        if (status == Completed)
        {
            hr = op_results(op, &buffer);
            ok(hr == S_OK && buffer, "GetResults returned %lx\n", hr);
        }
        IInspectable_Release(op);
    }
    if (buffer)
    {
        IBuffer *b = (IBuffer *)buffer;
        hr = IBuffer_get_Length(b, &len);
        ok(hr == S_OK && len == 256, "Length %lx, %u\n", hr, len);
        hr = IBuffer_get_Capacity(b, &cap);
        ok(hr == S_OK && cap >= 256, "Capacity %lx, %u\n", hr, cap);
        hr = IBuffer_QueryInterface(b, &IID_Test_BufferByteAccess, (void **)&access);
        ok(hr == S_OK, "QueryInterface(IBufferByteAccess) returned %lx\n", hr);
        if (access)
        {
            hr = access->lpVtbl->Buffer(access, &data);
            ok(hr == S_OK && data, "Buffer returned %lx\n", hr);
            for (i = 0; data && i < 256; i++)
                if (data[i] != i) { ok(0, "byte %d is %u\n", i, data[i]); break; }
            access->lpVtbl->Release(access);
        }
        {
            HSTRING cls = NULL;

            hr = IBuffer_GetRuntimeClassName(b, &cls);
            ok(hr == S_OK && string_is(cls, L"Windows.Storage.Streams.IBuffer"), "runtime class name of the buffer: %lx, %ls\n", hr,
               cls ? WindowsGetStringRawBuffer(cls, NULL) : L"(null)");
            WindowsDeleteString(cls);
        }
        hr = IBuffer_put_Length(b, cap + 1);
        ok(hr == E_INVALIDARG, "put_Length above the capacity returned %lx\n", hr);
        hr = IBuffer_put_Length(b, 10);
        ok(hr == S_OK, "put_Length returned %lx\n", hr);
        IBuffer_Release(b);
    }
    if (uri) IUriRuntimeClass_Release(uri);

    /* GetAsync: the response, its status and its content */
    uri = new_uri(server_port, "/text");
    op = NULL;
    hr = IHttpClient_GetAsync(client, uri, &op);
    ok(hr == S_OK, "GetAsync returned %lx\n", hr);
    if (op)
    {
        status = wait_op(op, &err, 15000);
        ok(status == Completed, "status %d, error %lx\n", status, err);
        if (status == Completed)
        {
            hr = op_results(op, &response);
            ok(hr == S_OK && response, "GetResults returned %lx\n", hr);
        }
        IInspectable_Release(op);
    }
    if (response)
    {
        hr = IHttpResponseMessage_get_StatusCode(response, &code);
        ok(hr == S_OK && code == 200, "StatusCode %lx, %d\n", hr, code);
        hr = IHttpResponseMessage_get_Content(response, &content);
        ok(hr == S_OK && content, "Content returned %lx\n", hr);
        if (content)
        {
            UINT64 length = 0;
            boolean known = FALSE;

            text = content_string(content, &status);
            ok(status == Completed && string_is(text, L"hello world"), "ReadAsStringAsync: %d, %ls\n", status,
               text ? WindowsGetStringRawBuffer(text, NULL) : L"(null)");
            WindowsDeleteString(text);

            op = NULL;
            hr = IHttpContent_ReadAsBufferAsync(content, (void *)&op);
            ok(hr == S_OK && op, "ReadAsBufferAsync returned %lx\n", hr);
            if (op)
            {
                status = wait_op(op, &err, 5000);
                ok(status == Completed, "ReadAsBufferAsync status %d\n", status);
                buffer = NULL;
                if (status == Completed) hr = op_results(op, &buffer);
                if (buffer)
                {
                    hr = IBuffer_get_Length((IBuffer *)buffer, &len);
                    ok(hr == S_OK && len == 11, "content buffer length %lx, %u\n", hr, len);
                    IBuffer_Release((IBuffer *)buffer);
                }
                IInspectable_Release(op);
            }
            hr = IHttpContent_TryComputeLength(content, &length, &known);
            ok(hr == S_OK && known && length == 11, "TryComputeLength %lx, %d, %I64u\n", hr, known, length);
            IHttpContent_Release(content);
        }
        IHttpResponseMessage_Release(response);
    }
    if (uri) IUriRuntimeClass_Release(uri);
    IHttpClient_Release(client);
done:
    stop_server();
}

START_TEST(HttpPost)
{
    IHttpClient *client;
    IUriRuntimeClass *uri;
    IActivationFactory *sf, *mf, *rf;
    IHttpStringContentFactory *scf = NULL;
    IHttpMethodStatics *statics = NULL;
    IHttpRequestMessageFactory *rmf = NULL;
    IHttpContent *content = NULL;
    IHttpRequestMessage *request = NULL;
    IHttpResponseMessage *response = NULL;
    IHttpMethod *method = NULL;
    IInspectable *op = NULL;
    IHttpContent *rcontent = NULL;
    AsyncStatus status;
    HRESULT hr, err = E_FAIL;
    HSTRING str, text;
    HttpStatusCode code = 0;
    char utf8[512];
    WCHAR wide[512];
    int n;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;

    sf = get_factory(L"Windows.Web.Http.HttpStringContent");
    if (sf)
    {
        hr = IActivationFactory_QueryInterface(sf, &IID_IHttpStringContentFactory, (void **)&scf);
        ok(hr == S_OK, "QueryInterface(IHttpStringContentFactory) returned %lx\n", hr);
        IActivationFactory_Release(sf);
    }
    ok(scf != NULL, "no string content factory\n");
    if (!scf) goto close_client;
    str = hs(L"payload \x00fc");
    hr = IHttpStringContentFactory_CreateFromString(scf, str, (void *)&content);
    ok(hr == S_OK && content, "CreateFromString returned %lx\n", hr);
    WindowsDeleteString(str);
    IHttpStringContentFactory_Release(scf);
    if (!content) goto close_client;

    /* PostAsync with string content */
    uri = new_uri(server_port, "/echo");
    hr = IHttpClient_PostAsync(client, uri, content, &op);
    ok(hr == S_OK && op, "PostAsync returned %lx\n", hr);
    if (op)
    {
        status = wait_op(op, &err, 15000);
        ok(status == Completed, "status %d, error %lx\n", status, err);
        if (status == Completed) hr = op_results(op, &response);
        IInspectable_Release(op);
    }
    if (response)
    {
        hr = IHttpResponseMessage_get_StatusCode(response, &code);
        ok(hr == S_OK && code == 200, "StatusCode %lx, %d\n", hr, code);
        hr = IHttpResponseMessage_get_Content(response, &rcontent);
        if (rcontent)
        {
            text = content_string(rcontent, &status);
            ok(status == Completed && text, "ReadAsStringAsync status %d\n", status);
            if (text)
            {
                UINT32 len;
                const WCHAR *raw = WindowsGetStringRawBuffer(text, &len);
                WideCharToMultiByte(CP_UTF8, 0, raw, len, utf8, sizeof(utf8) - 1, NULL, NULL);
                n = WideCharToMultiByte(CP_UTF8, 0, raw, len, utf8, sizeof(utf8) - 1, NULL, NULL);
                utf8[n] = 0;
                ok(!strncmp(utf8, "POST|text/plain", 15), "echo: %s\n", utf8);
                ok(strstr(utf8, "charset=UTF-8") != NULL, "no charset in %s\n", utf8);
                ok(strstr(utf8, "|payload \xc3\xbc|") != NULL, "body not echoed: %s\n", utf8);
                WindowsDeleteString(text);
            }
            IHttpContent_Release(rcontent);
        }
        IHttpResponseMessage_Release(response);
    }
    if (uri) IUriRuntimeClass_Release(uri);

    /* the same through a request message with an own header and the POST method */
    mf = get_factory(L"Windows.Web.Http.HttpMethod");
    if (mf)
    {
        IActivationFactory_QueryInterface(mf, &IID_IHttpMethodStatics, (void **)&statics);
        IActivationFactory_Release(mf);
    }
    ok(statics != NULL, "no HttpMethod statics\n");
    rf = get_factory(L"Windows.Web.Http.HttpRequestMessage");
    if (rf)
    {
        hr = IActivationFactory_QueryInterface(rf, &IID_IHttpRequestMessageFactory, (void **)&rmf);
        ok(hr == S_OK, "QueryInterface(IHttpRequestMessageFactory) returned %lx\n", hr);
        IActivationFactory_Release(rf);
    }
    if (statics && rmf)
    {
        hr = IHttpMethodStatics_get_Post(statics, &method);
        ok(hr == S_OK && method, "get_Post returned %lx\n", hr);
        uri = new_uri(server_port, "/echo");
        hr = IHttpRequestMessageFactory_Create(rmf, method, (IUriRuntimeClass *)uri, &request);
        ok(hr == S_OK && request, "Create returned %lx\n", hr);
        if (request)
        {
            IHttpRequestHeaderCollection *headers = NULL;
            IMap_HSTRING_HSTRING *map = NULL;
            HSTRING k = hs(L"X-Probe"), v = hs(L"probe-value");
            boolean replaced;

            hr = IHttpRequestMessage_put_Content(request, content);
            ok(hr == S_OK, "put_Content returned %lx\n", hr);
            hr = IHttpRequestMessage_get_Headers(request, &headers);
            ok(hr == S_OK && headers, "get_Headers returned %lx\n", hr);
            if (headers)
            {
                hr = IHttpRequestHeaderCollection_QueryInterface(headers, &IID_IMap_HSTRING_HSTRING, (void **)&map);
                ok(hr == S_OK && map, "QueryInterface(IMap) returned %lx\n", hr);
                if (map)
                {
                    hr = IMap_HSTRING_HSTRING_Insert(map, k, v, &replaced);
                    ok(hr == S_OK && !replaced, "Insert returned %lx, %d\n", hr, replaced);
                    IMap_HSTRING_HSTRING_Release(map);
                }
                IHttpRequestHeaderCollection_Release(headers);
            }
            WindowsDeleteString(k);
            WindowsDeleteString(v);

            op = NULL;
            response = NULL;
            hr = IHttpClient_SendRequestAsync(client, request, &op);
            ok(hr == S_OK && op, "SendRequestAsync returned %lx\n", hr);
            if (op)
            {
                status = wait_op(op, &err, 15000);
                ok(status == Completed, "status %d, error %lx\n", status, err);
                if (status == Completed) hr = op_results(op, &response);
                IInspectable_Release(op);
            }
            if (response)
            {
                hr = IHttpResponseMessage_get_Content(response, &rcontent);
                if (rcontent)
                {
                    text = content_string(rcontent, &status);
                    if (text)
                    {
                        UINT32 len;
                        const WCHAR *raw = WindowsGetStringRawBuffer(text, &len);
                        n = WideCharToMultiByte(CP_UTF8, 0, raw, len, utf8, sizeof(utf8) - 1, NULL, NULL);
                        utf8[n] = 0;
                        ok(strstr(utf8, "|probe-value") != NULL, "header not sent: %s\n", utf8);
                        ok(!strncmp(utf8, "POST|", 5), "method: %s\n", utf8);
                        WindowsDeleteString(text);
                    }
                    IHttpContent_Release(rcontent);
                }
                IHttpResponseMessage_Release(response);
            }
            IHttpRequestMessage_Release(request);
        }
        if (uri) IUriRuntimeClass_Release(uri);
        if (method) IHttpMethod_Release(method);
    }
    if (statics) IHttpMethodStatics_Release(statics);
    if (rmf) IHttpRequestMessageFactory_Release(rmf);
    ok(saw_authorization == 0, "an Authorization header was sent\n");
    IHttpContent_Release(content);
    (void)wide;
close_client:
    IHttpClient_Release(client);
done:
    stop_server();
}

START_TEST(HttpErrors)
{
    IHttpClient *client;
    IUriRuntimeClass *uri;
    IInspectable *op = NULL;
    IHttpResponseMessage *response = NULL;
    AsyncStatus status;
    HRESULT hr, err = S_OK;
    HSTRING text = NULL;
    HttpStatusCode code = 0;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;

    /* an error status: GetStringAsync fails (status code mapped into 0x80190000), GetAsync delivers the response */
    uri = new_uri(server_port, "/404");
    hr = IHttpClient_GetStringAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetStringAsync returned %lx\n", hr);
    if (op)
    {
        status = wait_op(op, &err, 15000);
        ok(status == Error, "status %d\n", status);
        ok(err == (HRESULT)0x80190194, "error %lx\n", err);
        hr = op_results(op, &text);
        ok(hr == (HRESULT)0x80190194, "GetResults returned %lx\n", hr);
        IInspectable_Release(op);
    }
    op = NULL;
    hr = IHttpClient_GetAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetAsync returned %lx\n", hr);
    if (op)
    {
        status = wait_op(op, &err, 15000);
        ok(status == Completed, "status %d, error %lx\n", status, err);
        if (status == Completed) hr = op_results(op, &response);
        if (response)
        {
            hr = IHttpResponseMessage_get_StatusCode(response, &code);
            ok(hr == S_OK && code == 404, "StatusCode %lx, %d\n", hr, code);
            IHttpResponseMessage_Release(response);
        }
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);

    /* an unreachable host: nothing listens on the port */
    uri = new_uri(closed_port(), "/text");
    op = NULL;
    hr = IHttpClient_GetStringAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetStringAsync returned %lx\n", hr);
    if (op)
    {
        status = wait_op(op, &err, 30000);
        ok(status == Error, "unreachable: status %d\n", status);
        ok(FAILED(err), "unreachable: error %lx\n", err);
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);

    /* no URI */
    op = (IInspectable *)(ULONG_PTR)1;
    hr = IHttpClient_GetStringAsync(client, NULL, &op);
    ok(FAILED(hr), "GetStringAsync(NULL) returned %lx\n", hr);
    ok(op == NULL, "an operation came back for a failed call\n");

    /* a header that is not one line of text is refused: it must not carry another header into the request */
    {
        IHttpRequestHeaderCollection *headers = NULL;
        IMap_HSTRING_HSTRING *map = NULL;
        static const struct { const WCHAR *name, *value; } bad[] =
        {
            { L"X-Bad", L"a\r\nInjected: 1" },
            { L"X-Bad", L"a\nInjected: 1" },
            { L"X-Bad", L"a\rb" },
            { L"X Bad", L"v" },
            { L"X-Bad:", L"v" },
            { L"", L"v" },
        };
        int i;

        hr = IHttpClient_get_DefaultRequestHeaders(client, &headers);
        ok(hr == S_OK && headers, "get_DefaultRequestHeaders returned %lx\n", hr);
        if (headers)
        {
            hr = IHttpRequestHeaderCollection_QueryInterface(headers, &IID_IMap_HSTRING_HSTRING, (void **)&map);
            ok(hr == S_OK && map, "QueryInterface(IMap) returned %lx\n", hr);
            for (i = 0; map && i < ARRAY_SIZE(bad); i++)
            {
                HSTRING k = hs(bad[i].name), v = hs(bad[i].value);
                boolean replaced = TRUE;

                hr = IMap_HSTRING_HSTRING_Insert(map, k, v, &replaced);
                ok(hr == E_INVALIDARG, "row %d: Insert returned %lx\n", i, hr);
                WindowsDeleteString(k);
                WindowsDeleteString(v);
            }
            if (map) IMap_HSTRING_HSTRING_Release(map);
            IHttpRequestHeaderCollection_Release(headers);
        }
    }

    /* a non-HTTP scheme is refused */
    {
        IActivationFactory *f = get_factory(L"Windows.Foundation.Uri");
        IUriRuntimeClassFactory *uf = NULL;
        IUriRuntimeClass *ftp = NULL;
        HSTRING s = hs(L"ftp://127.0.0.1/file");

        if (f)
        {
            IActivationFactory_QueryInterface(f, &IID_IUriRuntimeClassFactory, (void **)&uf);
            IActivationFactory_Release(f);
        }
        if (uf && SUCCEEDED(IUriRuntimeClassFactory_CreateUri(uf, s, &ftp)))
        {
            op = NULL;
            hr = IHttpClient_GetStringAsync(client, ftp, &op);
            /* measured on Windows 10: the call itself fails with E_ILLEGAL_METHOD_CALL, no operation */
            ok(hr == (HRESULT)0x8000000E && !op, "ftp: %lx, operation %p\n", hr, op);
            if (op) IInspectable_Release(op);
            IUriRuntimeClass_Release(ftp);
        }
        if (uf) IUriRuntimeClassFactory_Release(uf);
        WindowsDeleteString(s);
    }
    IHttpClient_Release(client);
done:
    stop_server();
}

START_TEST(HttpCancel)
{
    IHttpClient *client;
    IUriRuntimeClass *uri;
    IInspectable *op = NULL;
    struct test_handler handler = { &handler_vtbl, 1, 0, -1 };
    IAsyncInfo *info = NULL;
    AsyncStatus status;
    HRESULT hr, err = S_OK;
    HSTRING text = NULL;
    DWORD start;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;

    uri = new_uri(server_port, "/hang");
    hr = IHttpClient_GetStringAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetStringAsync returned %lx\n", hr);
    if (op)
    {
        put_handler(op, &handler);
        /* the request reaches the server and stays unanswered */
        start = GetTickCount();
        while (!hang_started && GetTickCount() - start < 10000) Sleep(20);
        ok(hang_started == 1, "the request did not reach the server\n");
        status = wait_op(op, &err, 300);
        ok(status == Started, "status before Cancel is %d\n", status);
        hr = IInspectable_QueryInterface(op, &IID_IAsyncInfo, (void **)&info);
        ok(hr == S_OK, "QueryInterface(IAsyncInfo) returned %lx\n", hr);
        if (info)
        {
            hr = IAsyncInfo_Cancel(info);
            ok(hr == S_OK, "Cancel returned %lx\n", hr);
            hr = IAsyncInfo_get_Status(info, &status);
            ok(hr == S_OK && status == Canceled, "status after Cancel is %d\n", status);
            IAsyncInfo_Release(info);
        }
        hr = op_results(op, &text);
        /* measured on Windows 10: GetResults of a canceled operation is E_ILLEGAL_METHOD_CALL, as of a started one */
        ok(hr == (HRESULT)0x8000000E, "GetResults after Cancel returned %lx\n", hr);
        /* the connection is closed: the server sees the client go */
        start = GetTickCount();
        while (!hang_closed && GetTickCount() - start < 6000) Sleep(20);
        ok(hang_closed == 1, "the request was not abandoned after Cancel\n");
        Sleep(100);
        ok(handler.calls == 1 && handler.status == Canceled, "handler: %ld calls, status %ld\n", handler.calls,
           handler.status);
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);
    IHttpClient_Release(client);
done:
    stop_server();
}

START_TEST(HttpClose)
{
    IHttpClient *client;
    IClosable *closable = NULL;
    IUriRuntimeClass *uri;
    IHttpRequestHeaderCollection *headers = (void *)1;
    IInspectable *op = NULL, *op2 = NULL;
    IAsyncInfo *info = NULL;
    AsyncStatus status;
    HRESULT hr, err = S_OK;
    HSTRING text = NULL;
    DWORD start;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;
    hr = IHttpClient_QueryInterface(client, &IID_IClosable, (void **)&closable);
    ok(hr == S_OK && closable, "QueryInterface(IClosable) returned %lx\n", hr);

    uri = new_uri(server_port, "/hang");
    hr = IHttpClient_GetStringAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetStringAsync returned %lx\n", hr);
    start = GetTickCount();
    while (!hang_started && GetTickCount() - start < 10000) Sleep(20);
    ok(hang_started == 1, "the request did not reach the server\n");

    /* Close while the request is in flight (measured on Windows 10): Close returns, the operation is not touched and
     * stays Started, the connection stays */
    if (closable)
    {
        hr = IClosable_Close(closable);
        ok(hr == S_OK, "Close returned %lx\n", hr);
        hr = IClosable_Close(closable);
        ok(hr == S_OK, "second Close returned %lx\n", hr);
    }
    if (op)
    {
        status = wait_op(op, &err, 1500);
        ok(status == Started, "the operation is %d 1.5 s after Close of the client\n", status);
        ok(hang_closed == 0, "the connection was closed by Close of the client\n");
        hr = op_results(op, &text);
        ok(hr == (HRESULT)0x8000000E, "GetResults of the started operation returned %lx\n", hr);
        hr = IInspectable_QueryInterface(op, &IID_IAsyncInfo, (void **)&info);
        ok(hr == S_OK && info, "QueryInterface(IAsyncInfo) returned %lx\n", hr);
        if (info)
        {
            /* Close of a started operation fails and changes nothing */
            hr = IAsyncInfo_Close(info);
            ok(hr == (HRESULT)0x8000000D, "Close of a started operation returned %lx\n", hr);
            hr = IAsyncInfo_get_Status(info, &status);
            ok(hr == S_OK && status == Started, "status after that Close: %lx, %d\n", hr, status);
            hr = IAsyncInfo_Cancel(info);
            ok(hr == S_OK, "Cancel returned %lx\n", hr);
            hr = IAsyncInfo_get_Status(info, &status);
            ok(hr == S_OK && status == Canceled, "status after Cancel: %lx, %d\n", hr, status);
            IAsyncInfo_Release(info);
        }
        hr = op_results(op, &text);
        ok(hr == (HRESULT)0x8000000E, "GetResults after Cancel returned %lx\n", hr);
        IInspectable_Release(op);
    }
    start = GetTickCount();
    while (!hang_closed && GetTickCount() - start < 6000) Sleep(20);
    ok(hang_closed == 1, "the request was not abandoned after Cancel\n");

    /* a closed client refuses new requests and its DefaultRequestHeaders */
    hr = IHttpClient_GetStringAsync(client, uri, &op2);
    ok(hr == (HRESULT)0x80000013, "GetStringAsync on a closed client returned %lx\n", hr);
    ok(op2 == NULL, "an operation came back for a closed client\n");
    hr = IHttpClient_get_DefaultRequestHeaders(client, &headers);
    ok(hr == (HRESULT)0x80000013 && !headers, "DefaultRequestHeaders of a closed client returned %lx, %p\n", hr, headers);

    if (uri) IUriRuntimeClass_Release(uri);
    if (closable) IClosable_Release(closable);
    IHttpClient_Release(client);
done:
    stop_server();
}

/* the states of a finished operation after Cancel and Close (measured on Windows 10) */
START_TEST(HttpOpStates)
{
    IHttpClient *client;
    IUriRuntimeClass *uri;
    IInspectable *op = NULL;
    IAsyncInfo *info = NULL;
    AsyncStatus status;
    HRESULT hr, err = S_OK;
    HSTRING text = NULL, text2 = NULL;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;
    uri = new_uri(server_port, "/text");
    hr = IHttpClient_GetStringAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetStringAsync returned %lx\n", hr);
    if (op)
    {
        status = wait_op(op, &err, 15000);
        ok(status == Completed, "status %d\n", status);
        hr = op_results(op, &text);
        ok(hr == S_OK, "GetResults returned %lx\n", hr);
        hr = op_results(op, &text2);
        ok(hr == S_OK, "second GetResults returned %lx\n", hr);
        WindowsDeleteString(text);
        WindowsDeleteString(text2);
        text = text2 = NULL;
        hr = IInspectable_QueryInterface(op, &IID_IAsyncInfo, (void **)&info);
        ok(hr == S_OK && info, "QueryInterface(IAsyncInfo) returned %lx\n", hr);
        if (info)
        {
            hr = IAsyncInfo_Cancel(info);
            ok(hr == S_OK, "Cancel of a completed operation returned %lx\n", hr);
            hr = IAsyncInfo_get_Status(info, &status);
            ok(hr == S_OK && status == Completed, "status after that Cancel: %lx, %d\n", hr, status);
            hr = IAsyncInfo_Close(info);
            ok(hr == S_OK, "Close of a completed operation returned %lx\n", hr);
            hr = op_results(op, &text);
            ok(hr == (HRESULT)0x8000000E, "GetResults after Close returned %lx\n", hr);
            hr = IAsyncInfo_get_Status(info, &status);
            ok(hr == (HRESULT)0x8000000E, "get_Status after Close returned %lx\n", hr);
            IAsyncInfo_Release(info);
        }
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);
    IHttpClient_Release(client);
done:
    stop_server();
}

static HSTRING get_text(IHttpClient *client, const char *path, AsyncStatus *status, HRESULT *err)
{
    IUriRuntimeClass *uri = new_uri(server_port, path);
    IInspectable *op = NULL;
    HSTRING text = NULL;
    HRESULT hr = IHttpClient_GetStringAsync(client, uri, &op);

    ok(hr == S_OK && op, "GetStringAsync(%s) returned %lx\n", path, hr);
    *status = Started;
    *err = S_OK;
    if (op)
    {
        *status = wait_op(op, err, 15000);
        if (*status == Completed) op_results(op, &text);
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);
    return text;
}

static const char *utf8_of(HSTRING text, char *out, int cap)
{
    UINT32 len = 0;
    const WCHAR *raw = text ? WindowsGetStringRawBuffer(text, &len) : L"";
    int n = WideCharToMultiByte(CP_UTF8, 0, raw, len, out, cap - 1, NULL, NULL);

    out[n] = 0;
    return out;
}

/* what the client puts on the wire and does with the answer by default (measured on Windows 10) */
START_TEST(HttpWireDefaults)
{
    IHttpClient *client;
    IHttpRequestHeaderCollection *headers = NULL;
    IMap_HSTRING_HSTRING *map = NULL;
    AsyncStatus status;
    HRESULT hr, err;
    HSTRING text, k, v;
    char utf8[2048];
    boolean replaced;
    const char *ae, *host, *dflt;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;

    hr = IHttpClient_get_DefaultRequestHeaders(client, &headers);
    ok(hr == S_OK && headers, "get_DefaultRequestHeaders returned %lx\n", hr);
    if (headers)
    {
        hr = IHttpRequestHeaderCollection_QueryInterface(headers, &IID_IMap_HSTRING_HSTRING, (void **)&map);
        ok(hr == S_OK && map, "QueryInterface(IMap) returned %lx\n", hr);
        k = hs(L"X-Dflt");
        v = hs(L"1");
        if (map) hr = IMap_HSTRING_HSTRING_Insert(map, k, v, &replaced);
        WindowsDeleteString(k);
        WindowsDeleteString(v);
        if (map) IMap_HSTRING_HSTRING_Release(map);
        IHttpRequestHeaderCollection_Release(headers);
    }

    /* Accept-Encoding "gzip, deflate" first, then the default headers, Host, Connection; no User-Agent, no Accept */
    text = get_text(client, "/reqhdrs", &status, &err);
    ok(status == Completed && text, "status %d, error %lx\n", status, err);
    utf8_of(text, utf8, sizeof(utf8));
    trace("request headers: %s\n", utf8);
    ok(!strncmp(utf8, "Accept-Encoding: gzip, deflate|", 31), "the first header is not Accept-Encoding: %s\n", utf8);
    ae = strstr(utf8, "Accept-Encoding:");
    dflt = strstr(utf8, "X-Dflt: 1|");
    host = strstr(utf8, "Host: ");
    ok(ae && dflt && host && ae < dflt && dflt < host, "wrong order of the lines: %s\n", utf8);
    ok(!strstr(utf8, "User-Agent"), "a User-Agent header is sent: %s\n", utf8);
    ok(!strstr(utf8, "Accept:"), "an Accept header is sent: %s\n", utf8);
    ok(strstr(utf8, "Connection: Keep-Alive|") != NULL, "no Connection: Keep-Alive: %s\n", utf8);
    WindowsDeleteString(text);

    /* a gzip body is decoded and its Content-Encoding is gone */
    text = get_text(client, "/gzip", &status, &err);
    ok(status == Completed && string_is(text, L"hello"), "gzip body: status %d, error %lx, text %ls\n", status, err,
       text ? WindowsGetStringRawBuffer(text, NULL) : L"(null)");
    WindowsDeleteString(text);
    {
        IUriRuntimeClass *uri = new_uri(server_port, "/gzip");
        IInspectable *op = NULL;
        IHttpResponseMessage *response = NULL;
        IHttpContent *content = NULL;
        IHttpContentHeaderCollection *ch = NULL;
        IMap_HSTRING_HSTRING *cmap = NULL;
        boolean has = TRUE;

        hr = IHttpClient_GetAsync(client, uri, &op);
        ok(hr == S_OK && op, "GetAsync returned %lx\n", hr);
        if (op)
        {
            status = wait_op(op, &err, 15000);
            if (status == Completed) op_results(op, &response);
            IInspectable_Release(op);
        }
        if (response && SUCCEEDED(IHttpResponseMessage_get_Content(response, &content)) && content &&
            SUCCEEDED(IHttpContent_get_Headers(content, &ch)) && ch &&
            SUCCEEDED(IHttpContentHeaderCollection_QueryInterface(ch, &IID_IMap_HSTRING_HSTRING, (void **)&cmap)) && cmap)
        {
            k = hs(L"Content-Encoding");
            hr = IMap_HSTRING_HSTRING_HasKey(cmap, k, &has);
            ok(hr == S_OK && !has, "Content-Encoding of the decoded body: %lx, %d\n", hr, has);
            WindowsDeleteString(k);
        }
        else
            ok(0, "the content headers of the gzip response could not be read\n");
        if (cmap) IMap_HSTRING_HSTRING_Release(cmap);
        if (ch) IHttpContentHeaderCollection_Release(ch);
        if (content) IHttpContent_Release(content);
        if (response) IHttpResponseMessage_Release(response);
        if (uri) IUriRuntimeClass_Release(uri);
    }

    /* text that is not UTF-8 is an error, not replacement characters */
    text = get_text(client, "/badutf8", &status, &err);
    ok(status == Error && err == (HRESULT)0x80070459, "bad UTF-8: status %d, error %lx\n", status, err);
    WindowsDeleteString(text);

    /* a null Uri */
    {
        IInspectable *op = (void *)1;

        hr = IHttpClient_GetAsync(client, NULL, &op);
        ok(hr == E_POINTER && !op, "GetAsync(NULL) returned %lx, operation %p\n", hr, op);
    }

    /* a method of 65 characters is accepted */
    {
        IActivationFactory *f = get_factory(L"Windows.Web.Http.HttpMethod");
        IHttpMethodFactory *mf = NULL;
        IHttpMethod *method = NULL;
        WCHAR name[66];
        int i;

        for (i = 0; i < 65; i++) name[i] = 'A';
        name[65] = 0;
        if (f)
        {
            IActivationFactory_QueryInterface(f, &IID_IHttpMethodFactory, (void **)&mf);
            IActivationFactory_Release(f);
        }
        ok(mf != NULL, "no HttpMethod factory\n");
        if (mf)
        {
            v = hs(name);
            hr = IHttpMethodFactory_Create(mf, v, &method);
            ok(hr == S_OK && method, "Create of a 65 character method returned %lx\n", hr);
            WindowsDeleteString(v);
            if (method) IHttpMethod_Release(method);
            IHttpMethodFactory_Release(mf);
        }
    }
    IHttpClient_Release(client);
done:
    stop_server();
}

/* a progress handler: IUnknown plus Invoke(info, HttpProgress) */
struct test_progress_vtbl
{
    HRESULT (WINAPI *QueryInterface)(void *, REFIID, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *Invoke)(void *, void *, HttpProgress);
};
struct test_progress
{
    const struct test_progress_vtbl *lpVtbl;
    LONG ref;
    volatile LONG count;
    int stage[32];
    UINT64 sent[32], received[32];
    UINT32 retries[32];
};

static HRESULT WINAPI progress_QI(void *iface, REFIID iid, void **out)
{
    *out = iface;
    InterlockedIncrement(&((struct test_progress *)iface)->ref);
    return S_OK;
}
static ULONG WINAPI progress_AddRef(void *iface) { return InterlockedIncrement(&((struct test_progress *)iface)->ref); }
static ULONG WINAPI progress_Release(void *iface) { return InterlockedDecrement(&((struct test_progress *)iface)->ref); }
static HRESULT WINAPI progress_Invoke(void *iface, void *info, HttpProgress progress)
{
    struct test_progress *h = iface;
    LONG n = h->count;

    if (n < 32)
    {
        h->stage[n] = progress.Stage;
        h->sent[n] = progress.BytesSent;
        h->received[n] = progress.BytesReceived;
        h->retries[n] = progress.Retries;
    }
    InterlockedIncrement(&h->count);
    return S_OK;
}
static const struct test_progress_vtbl progress_vtbl = { progress_QI, progress_AddRef, progress_Release, progress_Invoke };

/* the progress of GetAsync (measured on Windows 10), also for a handler that is set after the call */
START_TEST(HttpProgress)
{
    static const int stages[8] = { 10, 30, 50, 70, 80, 90, 90, 90 };
    IHttpClient *client;
    IUriRuntimeClass *uri;
    IInspectable *op = NULL, *response = NULL;
    struct test_progress handler = { &progress_vtbl, 1, 0 };
    struct test_op *o;
    AsyncStatus status;
    HRESULT hr, err = S_OK;
    int i;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;
    uri = new_uri(server_port, "/text");
    hr = IHttpClient_GetAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetAsync returned %lx\n", hr);
    if (op)
    {
        o = (struct test_op *)op;
        hr = o->lpVtbl->put_Progress(op, &handler);
        ok(hr == S_OK, "put_Progress returned %lx\n", hr);
        status = wait_op(op, &err, 15000);
        ok(status == Completed, "status %d, error %lx\n", status, err);
        Sleep(200);
        ok(handler.count == 8, "%ld progress callbacks\n", handler.count);
        for (i = 0; i < 8 && i < handler.count; i++)
        {
            ok(handler.stage[i] == stages[i], "callback %d: stage %d, expected %d\n", i, handler.stage[i], stages[i]);
            ok(handler.sent[i] == 0 && handler.retries[i] == 0, "callback %d: sent %I64u, retries %u\n", i, handler.sent[i],
               handler.retries[i]);
            ok(handler.received[i] == (i >= 6 ? 11 : 0), "callback %d: received %I64u\n", i, handler.received[i]);
        }
        if (status == Completed) op_results(op, &response);
        if (response) IInspectable_Release(response);
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);
    IHttpClient_Release(client);
done:
    stop_server();
}

/* GetAsync with ResponseHeadersRead completes at the headers, the body is read later (measured on Windows 10: 14 ms against
 * 5042 ms for the body that comes 5 s after the headers) */
START_TEST(HttpHeadersRead)
{
    IHttpClient *client;
    IUriRuntimeClass *uri;
    IInspectable *op = NULL, *response = NULL;
    IHttpResponseMessage *msg = NULL;
    IHttpContent *content = NULL;
    AsyncStatus status;
    HRESULT hr, err = S_OK;
    HSTRING text;
    DWORD start;
    HttpStatusCode code = 0;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;
    uri = new_uri(server_port, "/slow");

    start = GetTickCount();
    hr = IHttpClient_GetWithOptionAsync(client, uri, HttpCompletionOption_ResponseHeadersRead, &op);
    ok(hr == S_OK && op, "GetAsync(ResponseHeadersRead) returned %lx\n", hr);
    if (op)
    {
        status = wait_op(op, &err, 15000);
        ok(status == Completed, "status %d, error %lx\n", status, err);
        ok(GetTickCount() - start < 1500, "the operation took %lu ms: it waited for the body\n", GetTickCount() - start);
        if (status == Completed) op_results(op, &response);
        IInspectable_Release(op);
    }
    if (response)
    {
        msg = (IHttpResponseMessage *)response;
        hr = IHttpResponseMessage_get_StatusCode(msg, &code);
        ok(hr == S_OK && code == 200, "StatusCode %lx, %d\n", hr, code);
        hr = IHttpResponseMessage_get_Content(msg, &content);
        ok(hr == S_OK && content, "get_Content returned %lx\n", hr);
        if (content)
        {
            /* the reader waits for the body */
            text = content_string(content, &status);
            ok(status == Completed && string_is(text, L"slow-body"), "body: status %d, text %ls\n", status,
               text ? WindowsGetStringRawBuffer(text, NULL) : L"(null)");
            ok(GetTickCount() - start >= 1800, "the body was there after %lu ms\n", GetTickCount() - start);
            WindowsDeleteString(text);
            IHttpContent_Release(content);
        }
        IHttpResponseMessage_Release(msg);
    }

    /* the default option waits for the body */
    op = NULL;
    start = GetTickCount();
    hr = IHttpClient_GetAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetAsync returned %lx\n", hr);
    if (op)
    {
        status = wait_op(op, &err, 15000);
        ok(status == Completed && GetTickCount() - start >= 1800, "default option: status %d after %lu ms\n", status,
           GetTickCount() - start);
        IInspectable_Release(op);
    }

    /* a response that is dropped before its body came does not hold the process */
    op = NULL;
    hr = IHttpClient_GetWithOptionAsync(client, uri, HttpCompletionOption_ResponseHeadersRead, &op);
    if (op)
    {
        response = NULL;
        status = wait_op(op, &err, 15000);
        if (status == Completed && SUCCEEDED(op_results(op, &response)) && response) IInspectable_Release(response);
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);
    IHttpClient_Release(client);
    Sleep(2500);
done:
    stop_server();
}

START_TEST(UriRelative)
{
    IActivationFactory *f;
    IUriRuntimeClassFactory *uf = NULL;
    static const struct { const WCHAR *base, *rel, *expected; } rows[] =
    {
        { L"https://api.example.test/", L"v1/open", L"https://api.example.test/v1/open" },
        { L"https://api.example.test/a/b", L"c", L"https://api.example.test/a/c" },
        { L"https://api.example.test/a/", L"/root", L"https://api.example.test/root" },
        { L"https://api.example.test/", L"http://other.example.test/x", L"http://other.example.test/x" },
    };
    HRESULT hr;
    int i;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    f = get_factory(L"Windows.Foundation.Uri");
    if (f)
    {
        hr = IActivationFactory_QueryInterface(f, &IID_IUriRuntimeClassFactory, (void **)&uf);
        ok(hr == S_OK, "QueryInterface(IUriRuntimeClassFactory) returned %lx\n", hr);
        IActivationFactory_Release(f);
    }
    for (i = 0; uf && i < ARRAY_SIZE(rows); i++)
    {
        HSTRING base = hs(rows[i].base), rel = hs(rows[i].rel), abs = NULL;
        IUriRuntimeClass *uri = NULL;

        hr = IUriRuntimeClassFactory_CreateWithRelativeUri(uf, base, rel, &uri);
        ok(hr == S_OK && uri, "row %d: CreateWithRelativeUri returned %lx\n", i, hr);
        if (uri)
        {
            hr = IUriRuntimeClass_get_AbsoluteUri(uri, &abs);
            ok(hr == S_OK && string_is(abs, rows[i].expected), "row %d: got %ls\n", i,
               abs ? WindowsGetStringRawBuffer(abs, NULL) : L"(null)");
            WindowsDeleteString(abs);
            IUriRuntimeClass_Release(uri);
        }
        WindowsDeleteString(base);
        WindowsDeleteString(rel);
    }
    if (uf) IUriRuntimeClassFactory_Release(uf);
    CoUninitialize();
}


/* ---- bounds on what a server (or a caller) controls ---- */

/* ToString of the headers of a response */
static WCHAR *response_headers_text(IHttpResponseMessage *response)
{
    IHttpResponseHeaderCollection *headers = NULL;
    IStringable *str = NULL;
    HSTRING text = NULL;
    WCHAR *copy = NULL;
    HRESULT hr = IHttpResponseMessage_get_Headers(response, &headers);

    ok(hr == S_OK && headers, "get_Headers returned %lx\n", hr);
    if (!headers) return NULL;
    hr = IHttpResponseHeaderCollection_QueryInterface(headers, &IID_IStringable, (void **)&str);
    ok(hr == S_OK && str, "QueryInterface(IStringable) returned %lx\n", hr);
    if (str)
    {
        IStringable_ToString(str, &text);
        if (text)
        {
            UINT32 len;
            const WCHAR *raw = WindowsGetStringRawBuffer(text, &len);
            copy = malloc((len + 1) * sizeof(WCHAR));
            memcpy(copy, raw, len * sizeof(WCHAR));
            copy[len] = 0;
        }
        WindowsDeleteString(text);
        IStringable_Release(str);
    }
    IHttpResponseHeaderCollection_Release(headers);
    return copy;
}

static AsyncStatus get_response(IHttpClient *client, const char *path, IHttpResponseMessage **response, HRESULT *err)
{
    IUriRuntimeClass *uri = new_uri(server_port, path);
    IInspectable *op = NULL;
    AsyncStatus status = Started;
    HRESULT hr;

    *response = NULL;
    *err = S_OK;
    hr = IHttpClient_GetAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetAsync(%s) returned %lx\n", path, hr);
    if (op)
    {
        status = wait_op(op, err, 60000);
        if (status == Completed) op_results(op, response);
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);
    return status;
}

static int count_lines(const WCHAR *text)
{
    int n = 0;
    for (; *text; text++) if (*text == '\n') n++;
    return n;
}

START_TEST(HttpLimits)
{
    IHttpClient *client;
    IHttpResponseMessage *response;
    AsyncStatus status;
    HRESULT hr, err;
    WCHAR *text;
    HttpStatusCode code;
    DWORD start;

    if (!start_server()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;

    /* a response with 200 headers: delivered, at most 128 kept (plus the two lines of braces) */
    status = get_response(client, "/manyheaders", &response, &err);
    ok(status == Completed, "manyheaders: status %d, error %lx\n", status, err);
    if (response)
    {
        text = response_headers_text(response);
        ok(text != NULL, "no header text\n");
        if (text)
        {
            int lines = count_lines(text);
            ok(lines <= 128 + 2, "manyheaders: %d lines\n", lines);
            ok(lines >= 100, "manyheaders: only %d lines kept\n", lines);
            free(text);
        }
        IHttpResponseMessage_Release(response);
    }

    /* a header name of 300 characters and a value of 20000 are dropped, the normal header stays */
    status = get_response(client, "/longheaders", &response, &err);
    ok(status == Completed, "longheaders: status %d, error %lx\n", status, err);
    if (response)
    {
        hr = IHttpResponseMessage_get_StatusCode(response, &code);
        ok(hr == S_OK && code == 200, "longheaders: StatusCode %lx, %d\n", hr, code);
        text = response_headers_text(response);
        ok(text && wcsstr(text, L"X-Keep: kept"), "longheaders: the normal header is missing: %ls\n", text ? text : L"(null)");
        ok(text && !wcsstr(text, L"X-Longvalue"), "longheaders: the long value was kept\n");
        ok(text && !wcsstr(text, L"NNNNNNNNNN"), "longheaders: the long name was kept\n");
        free(text);
        IHttpResponseMessage_Release(response);
    }

    /* 320000 bytes of header text: over the bound of a collection, the headers are dropped, the response is delivered */
    status = get_response(client, "/bigheaders", &response, &err);
    ok(status == Completed, "bigheaders: status %d, error %lx\n", status, err);
    if (response)
    {
        text = response_headers_text(response);
        ok(text && !wcsstr(text, L"X-Big"), "bigheaders: the headers were kept\n");
        free(text);
        IHttpResponseMessage_Release(response);
    }

    /* a chunk size that lies: the call ends (error or the bytes that came), it does not hang or allocate the size */
    status = get_response(client, "/chunkedlie", &response, &err);
    ok(status == Completed || status == Error, "chunkedlie: status %d\n", status);
    trace("chunkedlie: status %d, error %lx\n", status, err);
    if (response) IHttpResponseMessage_Release(response);

    /* Content-Length larger than what the peer sent before it closed */
    status = get_response(client, "/shortbody", &response, &err);
    ok(status == Error && err == HRESULT_FROM_WIN32(ERROR_WINHTTP_CONNECTION_ERROR), "shortbody: status %d, error %lx\n", status, err);
    trace("shortbody: status %d, error %lx\n", status, err);
    if (response) IHttpResponseMessage_Release(response);

    /* a redirect loop ends with an error (WinHTTP's limit on redirects) */
    start = GetTickCount();
    status = get_response(client, "/loop", &response, &err);
    ok(status == Error && FAILED(err), "loop: status %d, error %lx\n", status, err);
    trace("loop: error %lx after %lu ms\n", err, GetTickCount() - start);
    if (response) IHttpResponseMessage_Release(response);

    /* a URL over 8192 characters is refused by the call; one of 8000 is sent (the server answers 400) */
    {
        char path[9000];
        IUriRuntimeClass *uri;
        IInspectable *op = NULL;
        int i;

        path[0] = '/';
        for (i = 1; i < 8300; i++) path[i] = 'a';
        path[8300] = 0;
        uri = new_uri(server_port, path);
        if (uri)
        {
            HSTRING abs = NULL;
            IUriRuntimeClass_get_AbsoluteUri(uri, &abs);
            trace("AbsoluteUri of the long URL: %u characters\n", abs ? (unsigned)wcslen(WindowsGetStringRawBuffer(abs, NULL)) : 0);
            WindowsDeleteString(abs);
            hr = IHttpClient_GetAsync(client, uri, &op);
            ok(FAILED(hr), "a URL of 8300 characters: GetAsync returned %lx\n", hr);
            ok(op == NULL, "an operation came back for the long URL\n");
            if (op) IInspectable_Release(op);
            IUriRuntimeClass_Release(uri);
        }
        else
            trace("the Uri class refused the long URL itself\n");
        path[7900] = 0;
        uri = new_uri(server_port, path);
        if (uri)
        {
            op = NULL;
            hr = IHttpClient_GetAsync(client, uri, &op);
            ok(hr == S_OK && op, "a URL of 7900 characters: GetAsync returned %lx\n", hr);
            if (op)
            {
                status = wait_op(op, &err, 15000);
                ok(status == Completed, "a URL of 7900 characters: status %d, error %lx\n", status, err);
                IInspectable_Release(op);
            }
            IUriRuntimeClass_Release(uri);
        }
    }

    /* the request header bounds: value 16384, name 256, 128 lines, 256 KB of text in one collection */
    {
        IHttpRequestHeaderCollection *headers = NULL;
        IMap_HSTRING_HSTRING *map = NULL;
        WCHAR *big = malloc(20000 * sizeof(WCHAR));
        HSTRING k, v;
        boolean replaced;
        int i;

        hr = IHttpClient_get_DefaultRequestHeaders(client, &headers);
        ok(hr == S_OK && headers, "get_DefaultRequestHeaders returned %lx\n", hr);
        if (headers) IHttpRequestHeaderCollection_QueryInterface(headers, &IID_IMap_HSTRING_HSTRING, (void **)&map);
        if (map)
        {
            for (i = 0; i < 20000; i++) big[i] = 'a';
            big[16385] = 0;
            k = hs(L"X-A"); v = hs(big);
            hr = IMap_HSTRING_HSTRING_Insert(map, k, v, &replaced);
            ok(hr == E_BOUNDS, "a value of 16385 characters: Insert returned %lx\n", hr);
            WindowsDeleteString(v);
            big[16384] = 0;
            v = hs(big);
            hr = IMap_HSTRING_HSTRING_Insert(map, k, v, &replaced);
            ok(hr == S_OK, "a value of 16384 characters: Insert returned %lx\n", hr);
            WindowsDeleteString(k);
            big[257] = 0;
            k = hs(big);
            hr = IMap_HSTRING_HSTRING_Insert(map, k, v, &replaced);
            ok(hr == E_BOUNDS, "a name of 257 characters: Insert returned %lx\n", hr);
            WindowsDeleteString(k);
            WindowsDeleteString(v);
            /* the text bound: 16384-character values until the collection is full (it holds 256 KB) */
            for (i = 0; i < 20000; i++) big[i] = 'a';
            big[16384] = 0;
            v = hs(big);
            hr = S_OK;
            for (i = 0; i < 40 && hr == S_OK; i++)
            {
                WCHAR name[16];
                _snwprintf(name, ARRAY_SIZE(name), L"X-F%d", i);
                k = hs(name);
                hr = IMap_HSTRING_HSTRING_Insert(map, k, v, &replaced);
                WindowsDeleteString(k);
            }
            ok(hr == E_BOUNDS && i > 4 && i < 20, "the collection took %d large values, the last Insert returned %lx\n", i, hr);
            WindowsDeleteString(v);
            IMap_HSTRING_HSTRING_Clear(map);
            /* the number of lines */
            v = hs(L"v");
            hr = S_OK;
            for (i = 0; i < 200 && hr == S_OK; i++)
            {
                WCHAR name[16];
                _snwprintf(name, ARRAY_SIZE(name), L"X-L%d", i);
                k = hs(name);
                hr = IMap_HSTRING_HSTRING_Insert(map, k, v, &replaced);
                WindowsDeleteString(k);
            }
            ok(hr == E_BOUNDS && i == 129, "the collection took %d lines, the last Insert returned %lx\n", i, hr);
            WindowsDeleteString(v);
            IMap_HSTRING_HSTRING_Clear(map);
            IMap_HSTRING_HSTRING_Release(map);
        }
        if (headers) IHttpRequestHeaderCollection_Release(headers);
        free(big);
    }

    /* a response body one byte over the 256 MB bound fails with ERROR_FILE_TOO_LARGE (the cap is a constant of the
     * product, not a switch, so the test moves the 256 MB over loopback) */
    start = GetTickCount();
    status = get_response(client, "/over", &response, &err);
    ok(status == Error && err == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), "over: status %d, error %lx\n", status, err);
    trace("over: error %lx after %lu ms\n", err, GetTickCount() - start);
    if (response) IHttpResponseMessage_Release(response);

    IHttpClient_Release(client);
done:
    stop_server();
}


/* ---- identity of the client object as measured on Windows 10 (orameas12 W14) ---- */

DEFINE_GUID(IID_Test_IWeakReferenceSource, 0x00000038, 0x0000, 0x0000, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
DEFINE_GUID(IID_Test_IWeakReference, 0x00000037, 0x0000, 0x0000, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
DEFINE_GUID(IID_Test_IHttpClient2, 0xcdd83348, 0xe8b7, 0x4cec, 0xb1, 0xb0, 0xdc, 0x45, 0x5f, 0xe7, 0x2c, 0x92);
DEFINE_GUID(IID_Test_IHttpClient3, 0x1a1f7cd0, 0x0f3c, 0x4e9b, 0x9a, 0xaa, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55);

struct test_weak_vtbl
{
    HRESULT (WINAPI *QueryInterface)(void *, REFIID, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *Resolve)(void *, REFIID, IInspectable **);
};
struct test_weak { const struct test_weak_vtbl *lpVtbl; };
struct test_wsrc_vtbl
{
    HRESULT (WINAPI *QueryInterface)(void *, REFIID, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *GetWeakReference)(void *, struct test_weak **);
};
struct test_wsrc { const struct test_wsrc_vtbl *lpVtbl; };

START_TEST(HttpClientIdentity)
{
    IActivationFactory *f;
    IInspectable *obj = NULL;
    HRESULT hr;
    ULONG count = 0, i;
    IID *iids = NULL;
    TrustLevel trust = 99;
    IStringable *str = NULL;
    HSTRING text = NULL, name = NULL;
    void *p;
    static const GUID *expected[] = { &IID_IHttpClient, &IID_Test_IWeakReferenceSource, &IID_Test_IHttpClient2,
                                      &IID_IStringable, &IID_IClosable };

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    f = get_factory(L"Windows.Web.Http.HttpClient");
    if (!f) return;
    hr = IActivationFactory_ActivateInstance(f, &obj);
    ok(hr == S_OK && obj, "ActivateInstance returned %lx\n", hr);
    IActivationFactory_Release(f);
    if (!obj) return;

    hr = IInspectable_GetIids(obj, &count, &iids);
    ok(hr == S_OK && count == 5, "GetIids returned %lx, %lu\n", hr, count);
    for (i = 0; hr == S_OK && i < count && i < 5; i++)
        ok(IsEqualGUID(&iids[i], expected[i]), "iid %lu is %s\n", i, wine_dbgstr_guid(&iids[i]));
    CoTaskMemFree(iids);

    hr = IInspectable_GetRuntimeClassName(obj, &name);
    ok(hr == S_OK && string_is(name, L"Windows.Web.Http.HttpClient"), "class name %lx\n", hr);
    WindowsDeleteString(name);
    hr = IInspectable_GetTrustLevel(obj, &trust);
    ok(hr == S_OK && trust == BaseTrust, "trust level %lx, %d\n", hr, trust);

    /* the interfaces Windows 10 answers (IHttpClient3 it does not) */
    {
        const GUID *yes[] = { &IID_IHttpClient, &IID_Test_IHttpClient2, &IID_IClosable, &IID_IStringable, &IID_IAgileObject,
                              &IID_IMarshal, &IID_Test_IWeakReferenceSource, &IID_IInspectable, &IID_IUnknown };
        for (i = 0; i < ARRAY_SIZE(yes); i++)
        {
            p = NULL;
            hr = IInspectable_QueryInterface(obj, yes[i], &p);
            ok(hr == S_OK && p, "QueryInterface(%s) returned %lx\n", wine_dbgstr_guid(yes[i]), hr);
            if (p) ((IUnknown *)p)->lpVtbl->Release((IUnknown *)p);
        }
        p = (void *)1;
        hr = IInspectable_QueryInterface(obj, &IID_Test_IHttpClient3, &p);
        ok(hr == E_NOINTERFACE && !p, "QueryInterface(IHttpClient3) returned %lx\n", hr);
    }

    /* ToString of a new client */
    hr = IInspectable_QueryInterface(obj, &IID_IStringable, (void **)&str);
    ok(hr == S_OK && str, "QueryInterface(IStringable) returned %lx\n", hr);
    if (str)
    {
        hr = IStringable_ToString(str, &text);
        ok(hr == S_OK && string_is(text, L"Filter: Windows.Web.Http.Filters.HttpBaseProtocolFilter, DefaultRequestHeaders:\n{\n}"),
           "ToString returned %lx, %ls\n", hr, text ? WindowsGetStringRawBuffer(text, NULL) : L"(null)");
        WindowsDeleteString(text);
        IStringable_Release(str);
    }

    /* IHttpClient2: the Try* operations are not implemented, DefaultPrivacyAnnotation is kept */
    {
        IHttpClient2 *c2 = NULL;
        IInspectable *op = (IInspectable *)(ULONG_PTR)1;
        HSTRING v = hs(L"annotation"), back = NULL;

        hr = IInspectable_QueryInterface(obj, &IID_Test_IHttpClient2, (void **)&c2);
        ok(hr == S_OK && c2, "QueryInterface(IHttpClient2) returned %lx\n", hr);
        if (c2)
        {
            hr = IHttpClient2_TryGetAsync(c2, NULL, &op);
            ok(hr == E_NOTIMPL && op == NULL, "TryGetAsync returned %lx\n", hr);
            hr = IHttpClient2_put_DefaultPrivacyAnnotation(c2, v);
            ok(hr == S_OK, "put_DefaultPrivacyAnnotation returned %lx\n", hr);
            hr = IHttpClient2_get_DefaultPrivacyAnnotation(c2, &back);
            ok(hr == S_OK && string_is(back, L"annotation"), "get_DefaultPrivacyAnnotation returned %lx\n", hr);
            WindowsDeleteString(back);
            IHttpClient2_Release(c2);
        }
        WindowsDeleteString(v);
    }

    /* weak references: resolve while the client lives, not after its last release */
    {
        struct test_wsrc *src = NULL;
        struct test_weak *weak = NULL;
        IInspectable *strong = NULL;
        ULONG refs;

        hr = IInspectable_QueryInterface(obj, &IID_Test_IWeakReferenceSource, (void **)&src);
        ok(hr == S_OK && src, "QueryInterface(IWeakReferenceSource) returned %lx\n", hr);
        if (src)
        {
            hr = src->lpVtbl->GetWeakReference(src, &weak);
            ok(hr == S_OK && weak, "GetWeakReference returned %lx\n", hr);
            src->lpVtbl->Release(src);
        }
        if (weak)
        {
            hr = weak->lpVtbl->Resolve(weak, &IID_IHttpClient, &strong);
            ok(hr == S_OK && strong, "Resolve returned %lx\n", hr);
            if (strong) IInspectable_Release(strong);
            strong = NULL;
            refs = IInspectable_Release(obj);
            ok(refs == 0, "the client has %lu references left\n", refs);
            obj = NULL;
            hr = weak->lpVtbl->Resolve(weak, &IID_IHttpClient, &strong);
            ok(hr == S_OK && strong == NULL, "Resolve after the last release returned %lx, %p\n", hr, strong);
            weak->lpVtbl->Release(weak);
        }
    }
    if (obj) IInspectable_Release(obj);
    CoUninitialize();
}
