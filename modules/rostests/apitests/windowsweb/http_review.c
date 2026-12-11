/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     HttpClient against a hostile local server (a redirect to another origin, a long reason phrase, a status
 *              code out of range, a Content-Length beyond 32 bits) and a hostile caller (a media type that carries a
 *              header, header collections changed while requests are built, Cancel and Close racing new requests)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Two small HTTP servers listen on 127.0.0.1 (ephemeral ports) inside the test process: two ports are two origins.
 * No other host is contacted.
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

/* ---- the servers ---- */

static SOCKET listeners[2] = { INVALID_SOCKET, INVALID_SOCKET };
static USHORT ports[2];
static HANDLE server_thread;
static volatile LONG server_stop;
static volatile LONG saw_auth[2], saw_cookie[2];

struct conn { SOCKET s; int origin; };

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

static BOOL has_header(const char *req, const char *name)
{
    const char *p = req;
    size_t len = strlen(name);

    while ((p = strstr(p, "\r\n")))
    {
        p += 2;
        if (!_strnicmp(p, name, len) && p[len] == ':') return TRUE;
    }
    return FALSE;
}

static DWORD WINAPI connection_thread(void *param)
{
    struct conn *c = param;
    SOCKET s = c->s;
    int origin = c->origin, have = 0;
    static char big[8192];
    char buf[16385], path[128] = "", method[16] = "", *end = NULL;
    DWORD timeout = 5000;

    free(c);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    while (!end && have < 16384)
    {
        int n = recv(s, buf + have, 16384 - have, 0);
        if (n <= 0) goto out;
        have += n;
        buf[have] = 0;
        end = strstr(buf, "\r\n\r\n");
    }
    if (!end) goto out;
    end[2] = 0;   /* the header block without the empty line */
    sscanf(buf, "%15s %127s", method, path);

    if (!strcmp(path, "/to-other"))
    {
        char extra[128];
        sprintf(extra, "Location: http://127.0.0.1:%u/creds\r\n", ports[!origin]);
        reply(s, "302 Found", extra, "", 0);
    }
    else if (!strcmp(path, "/to-same"))
        reply(s, "302 Found", "Location: /creds\r\n", "", 0);
    else if (!strcmp(path, "/creds"))
    {
        if (has_header(buf, "Authorization")) InterlockedIncrement(&saw_auth[origin]);
        if (has_header(buf, "Cookie")) InterlockedIncrement(&saw_cookie[origin]);
        reply(s, "200 OK", "Content-Type: text/plain\r\n", "ok", 2);
    }
    else if (!strcmp(path, "/longreason"))
    {
        int n = sprintf(big, "HTTP/1.1 200 ");
        memset(big + n, 'R', 5000);
        n += 5000;
        n += sprintf(big + n, "\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok");
        send_all(s, big, n);
    }
    else if (!strcmp(path, "/bigstatus"))
    {
        const char *r = "HTTP/1.1 4294967496 Odd\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";
        send_all(s, r, (int)strlen(r));
    }
    else if (!strcmp(path, "/cl64"))
    {
        /* 2^32 + 10 announced, 10 delivered, then the peer closes */
        const char *r = "HTTP/1.1 200 OK\r\nContent-Length: 4294967306\r\nConnection: close\r\n\r\n0123456789";
        send_all(s, r, (int)strlen(r));
    }
    else if (!strcmp(path, "/headers"))
        reply(s, "200 OK", "Content-Type: text/plain\r\n", buf, (int)strlen(buf));
    else if (!strcmp(path, "/text"))
        reply(s, "200 OK", "Content-Type: text/plain; charset=utf-8\r\n", "hello world", 11);
    else if (!strcmp(path, "/slow"))
    {
        Sleep(30);
        reply(s, "200 OK", "Content-Type: text/plain\r\n", "slow body", 9);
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
        int i;

        FD_ZERO(&set);
        FD_SET(listeners[0], &set);
        FD_SET(listeners[1], &set);
        if (select(0, &set, NULL, NULL, &tv) <= 0) continue;
        for (i = 0; i < 2; i++)
        {
            struct conn *c;
            SOCKET s;

            if (!FD_ISSET(listeners[i], &set)) continue;
            if ((s = accept(listeners[i], NULL, NULL)) == INVALID_SOCKET) continue;
            if (!(c = malloc(sizeof(*c)))) { closesocket(s); continue; }
            c->s = s;
            c->origin = i;
            CloseHandle(CreateThread(NULL, 0, connection_thread, c, 0, NULL));
        }
    }
    return 0;
}

static BOOL start_servers(void)
{
    WSADATA wsa;
    int i;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    WSAStartup(MAKEWORD(2, 2), &wsa);
    server_stop = 0;
    for (i = 0; i < 2; i++)
    {
        struct sockaddr_in addr = {0};
        int len = sizeof(addr);

        saw_auth[i] = saw_cookie[i] = 0;
        listeners[i] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(listeners[i], (struct sockaddr *)&addr, sizeof(addr)) || listen(listeners[i], 64) ||
            getsockname(listeners[i], (struct sockaddr *)&addr, &len))
        {
            ok(0, "the local server could not start: %d\n", WSAGetLastError());
            return FALSE;
        }
        ports[i] = ntohs(addr.sin_port);
    }
    server_thread = CreateThread(NULL, 0, server_proc, NULL, 0, NULL);
    return TRUE;
}

static void stop_servers(void)
{
    server_stop = 1;
    WaitForSingleObject(server_thread, 5000);
    CloseHandle(server_thread);
    closesocket(listeners[0]);
    closesocket(listeners[1]);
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

static IUriRuntimeClass *new_uri(int origin, const char *path)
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
    _snwprintf(text, ARRAY_SIZE(text), L"http://127.0.0.1:%u%hs", ports[origin], path);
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

/* GetStringAsync to completion: the status, and the text (or NULL) */
static AsyncStatus get_string(IHttpClient *client, int origin, const char *path, HSTRING *text, HRESULT *err)
{
    IUriRuntimeClass *uri = new_uri(origin, path);
    IInspectable *op = NULL;
    AsyncStatus status = Started;

    *text = NULL;
    *err = S_OK;
    if (uri && SUCCEEDED(IHttpClient_GetStringAsync(client, uri, &op)) && op)
    {
        status = wait_op(op, err, 15000);
        if (status == Completed) op_results(op, text);
        IInspectable_Release(op);
    }
    if (uri) IUriRuntimeClass_Release(uri);
    return status;
}

static BOOL string_is(HSTRING s, const WCHAR *expected)
{
    UINT32 len;
    const WCHAR *raw;

    if (!s) return FALSE;
    raw = WindowsGetStringRawBuffer(s, &len);
    return len == wcslen(expected) && !wcsncmp(raw, expected, len);
}

static IMap_HSTRING_HSTRING *default_headers_map(IHttpClient *client)
{
    IHttpRequestHeaderCollection *headers = NULL;
    IMap_HSTRING_HSTRING *map = NULL;

    IHttpClient_get_DefaultRequestHeaders(client, &headers);
    if (!headers) return NULL;
    IHttpRequestHeaderCollection_QueryInterface(headers, &IID_IMap_HSTRING_HSTRING, (void **)&map);
    IHttpRequestHeaderCollection_Release(headers);
    return map;
}

static void map_set(IMap_HSTRING_HSTRING *map, const WCHAR *name, const WCHAR *value)
{
    HSTRING k = hs(name), v = hs(value);
    boolean replaced;
    HRESULT hr = IMap_HSTRING_HSTRING_Insert(map, k, v, &replaced);

    ok(hr == S_OK, "Insert(%ls) returned %lx\n", name, hr);
    WindowsDeleteString(k);
    WindowsDeleteString(v);
}

/* ---- the hostile server ---- */

START_TEST(HttpHostile)
{
    IHttpClient *client;
    IMap_HSTRING_HSTRING *map;
    IUriRuntimeClass *uri;
    IInspectable *op = NULL;
    IHttpResponseMessage *response = NULL;
    AsyncStatus status;
    HSTRING text = NULL;
    HRESULT hr, err;

    if (!start_servers()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;

    /* 1. A redirect to another origin (another port) does not take the caller's credential headers along; a
     *    redirect within the origin keeps them. The server chooses where the client goes next. */
    map = default_headers_map(client);
    ok(map != NULL, "no default headers\n");
    if (map)
    {
        map_set(map, L"Authorization", L"Bearer s3cret");
        map_set(map, L"Cookie", L"sid=s3cret");
        IMap_HSTRING_HSTRING_Release(map);
    }
    status = get_string(client, 0, "/to-other", &text, &err);
    ok(status == Completed && string_is(text, L"ok"), "redirect to another origin: status %d, error %lx\n", status, err);
    WindowsDeleteString(text);
    ok(saw_auth[1] == 0, "the Authorization header followed a redirect to another origin (%ld times)\n", saw_auth[1]);
    ok(saw_cookie[1] == 0, "the Cookie header followed a redirect to another origin (%ld times)\n", saw_cookie[1]);
    status = get_string(client, 0, "/to-same", &text, &err);
    ok(status == Completed && string_is(text, L"ok"), "redirect within the origin: status %d, error %lx\n", status, err);
    WindowsDeleteString(text);
    ok(saw_auth[0] == 1, "a redirect within the origin lost the Authorization header (%ld)\n", saw_auth[0]);
    ok(saw_cookie[0] == 1, "a redirect within the origin lost the Cookie header (%ld)\n", saw_cookie[0]);

    /* 2. A reason phrase of 5000 characters: the response is delivered, the phrase is bounded */
    uri = new_uri(0, "/longreason");
    hr = IHttpClient_GetAsync(client, uri, &op);
    ok(hr == S_OK && op, "GetAsync returned %lx\n", hr);
    if (op)
    {
        status = wait_op(op, &err, 15000);
        ok(status == Completed, "long reason phrase: status %d, error %lx\n", status, err);
        if (status == Completed) op_results(op, &response);
        IInspectable_Release(op);
        op = NULL;
    }
    if (response)
    {
        HttpStatusCode code = 0;
        HSTRING reason = NULL;

        IHttpResponseMessage_get_StatusCode(response, &code);
        ok(code == 200, "status code %d\n", code);
        hr = IHttpResponseMessage_get_ReasonPhrase(response, &reason);
        ok(hr == S_OK && WindowsGetStringLen(reason) < 5000, "reason phrase %lx, %u characters\n", hr,
           WindowsGetStringLen(reason));
        WindowsDeleteString(reason);
        IHttpResponseMessage_Release(response);
        response = NULL;
    }
    if (uri) IUriRuntimeClass_Release(uri);

    /* 3. A status code beyond 32 bits: the operation ends (an error or a response), it does not hang or crash */
    status = get_string(client, 0, "/bigstatus", &text, &err);
    ok(status != Started, "status code out of range: the operation did not end\n");
    trace("status code out of range: status %d, error %lx\n", status, err);
    WindowsDeleteString(text);

    /* 4. Content-Length 2^32 + 10 and 10 bytes, then the peer closes: not a success with a cut body */
    status = get_string(client, 0, "/cl64", &text, &err);
    ok(status == Error, "Content-Length beyond 32 bits with a short body: status %d, error %lx\n", status, err);
    WindowsDeleteString(text);

    IHttpClient_Release(client);
done:
    stop_servers();
}

/* ---- the hostile caller ---- */

static IHttpClient *race_client;
static volatile LONG race_stop, race_done, race_bad;

/* requests that must come back intact while other requests of the process are cancelled and closed */
static DWORD WINAPI bystander_thread(void *param)
{
    HSTRING text;
    HRESULT err;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    while (!race_stop)
    {
        AsyncStatus status = get_string(race_client, 0, "/text", &text, &err);

        if (status != Completed || !string_is(text, L"hello world"))
        {
            if (InterlockedIncrement(&race_bad) <= 3)
                trace("bystander request: status %d, error %lx\n", status, err);
        }
        WindowsDeleteString(text);
        InterlockedIncrement(&race_done);
    }
    CoUninitialize();
    return 0;
}

/* changes the default header collection of RACE_CLIENT while it builds requests */
static DWORD WINAPI mutator_thread(void *param)
{
    IMap_HSTRING_HSTRING *map = param;
    WCHAR value[2049];
    int i;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    for (i = 0; !race_stop; i++)
    {
        HSTRING k = hs(L"X-Race"), v;
        boolean replaced;
        int len = 1 + (i * 37) % 2048, j;

        for (j = 0; j < len; j++) value[j] = 'a' + (i + j) % 26;
        value[len] = 0;
        v = hs(value);
        IMap_HSTRING_HSTRING_Insert(map, k, v, &replaced);
        if (i % 3 == 0) IMap_HSTRING_HSTRING_Remove(map, k);
        if (i % 7 == 0) IMap_HSTRING_HSTRING_Clear(map);
        WindowsDeleteString(k);
        WindowsDeleteString(v);
    }
    CoUninitialize();
    return 0;
}

START_TEST(HttpHostileCaller)
{
    IActivationFactory *sf;
    IHttpStringContentFactory *scf = NULL;
    IHttpContent *content = NULL;
    IHttpClient *client;
    IMap_HSTRING_HSTRING *map;
    HANDLE thread;
    HSTRING str, media;
    HRESULT hr, err;
    AsyncStatus status;
    int i, sent;

    if (!start_servers()) return;
    client = new_client();
    ok(client != NULL, "HttpClient was not created\n");
    if (!client) goto done;

    /* 5. A media type with CR LF does not carry another header into the request */
    sf = get_factory(L"Windows.Web.Http.HttpStringContent");
    if (sf)
    {
        IActivationFactory_QueryInterface(sf, &IID_IHttpStringContentFactory, (void **)&scf);
        IActivationFactory_Release(sf);
    }
    if (scf)
    {
        str = hs(L"payload");
        media = hs(L"text/plain\r\nX-Injected: 1");
        hr = IHttpStringContentFactory_CreateFromStringWithEncodingAndMediaType(scf, str, UnicodeEncoding_Utf8, media,
                                                                                (void *)&content);
        ok(hr == E_INVALIDARG, "a media type with CR LF: %lx\n", hr);
        if (content)
        {
            IUriRuntimeClass *uri = new_uri(0, "/headers");
            IInspectable *op = NULL;
            IHttpResponseMessage *response = NULL;

            if (uri && SUCCEEDED(IHttpClient_PostAsync(client, uri, content, &op)) && op)
            {
                status = wait_op(op, &err, 15000);
                if (status == Completed) op_results(op, &response);
                IInspectable_Release(op);
            }
            if (response)
            {
                IHttpContent *rc = NULL;

                IHttpResponseMessage_get_Content(response, &rc);
                if (rc)
                {
                    IInspectable *rop = NULL;
                    HSTRING text = NULL;

                    if (SUCCEEDED(IHttpContent_ReadAsStringAsync(rc, (void *)&rop)) && rop)
                    {
                        if (wait_op(rop, NULL, 5000) == Completed) op_results(rop, &text);
                        IInspectable_Release(rop);
                    }
                    ok(text && !wcsstr(WindowsGetStringRawBuffer(text, NULL), L"X-Injected"),
                       "the media type put a header of its own into the request\n");
                    WindowsDeleteString(text);
                    IHttpContent_Release(rc);
                }
                IHttpResponseMessage_Release(response);
            }
            if (uri) IUriRuntimeClass_Release(uri);
            IHttpContent_Release(content);
        }
        WindowsDeleteString(str);
        WindowsDeleteString(media);
        IHttpStringContentFactory_Release(scf);
    }

    /* 6. The default headers change on another thread while requests are built from them: every request completes */
    race_client = client;
    race_stop = 0;
    map = default_headers_map(client);
    ok(map != NULL, "no default headers\n");
    if (map)
    {
        thread = CreateThread(NULL, 0, mutator_thread, map, 0, NULL);
        for (i = sent = 0; i < 200; i++)
        {
            HSTRING text;

            status = get_string(client, 0, "/text", &text, &err);
            if (status == Completed && string_is(text, L"hello world")) sent++;
            WindowsDeleteString(text);
        }
        race_stop = 1;
        WaitForSingleObject(thread, 10000);
        CloseHandle(thread);
        ok(sent == 200, "%d of 200 requests completed while the default headers changed\n", sent);
        IMap_HSTRING_HSTRING_Clear(map);
        IMap_HSTRING_HSTRING_Release(map);
    }

    /* 7. Requests of another client are cancelled at any point, and clients are closed with a request in flight,
     *    while this client's requests run: they all come back intact */
    race_stop = race_done = race_bad = 0;
    thread = CreateThread(NULL, 0, bystander_thread, NULL, 0, NULL);
    for (i = 0; i < 300; i++)
    {
        IHttpClient *victim = new_client();
        IUriRuntimeClass *uri = new_uri(0, "/slow");
        IInspectable *op = NULL;

        if (victim && uri && SUCCEEDED(IHttpClient_GetStringAsync(victim, uri, &op)) && op)
        {
            Sleep(i % 41);
            if (i % 5 == 4)
            {
                IClosable *closable = NULL;

                IHttpClient_QueryInterface(victim, &IID_IClosable, (void **)&closable);
                if (closable)
                {
                    IClosable_Close(closable);
                    IClosable_Release(closable);
                }
            }
            else cancel_op(op);
            wait_op(op, NULL, 15000);
            IInspectable_Release(op);
        }
        if (uri) IUriRuntimeClass_Release(uri);
        if (victim) IHttpClient_Release(victim);
    }
    race_stop = 1;
    WaitForSingleObject(thread, 20000);
    CloseHandle(thread);
    ok(race_done > 0, "the other client sent nothing\n");
    ok(race_bad == 0, "%ld of %ld requests of the other client failed or came back wrong\n", race_bad, race_done);

    IHttpClient_Release(client);
done:
    stop_servers();
}
