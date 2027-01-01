/*
 * Unit tests for a transfer job that several threads use while the service works on it: enumerators,
 * headers, credentials and callback changed during a download, cancelling, and the end of the service.
 * The downloads come from a server of the test itself.
 *
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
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

#define COBJMACROS

#include <stdio.h>
#include <winsock2.h>
#include <winsvc.h>

#include "wine/test.h"
#include "initguid.h"
#include "bits.h"
#include "bits1_5.h"
#include "bits2_0.h"
#include "bits2_5.h"
#include "bits3_0.h"

#define SMALL_SIZE 3000
#define THREADS 4

static IBackgroundCopyManager *manager;
static WCHAR directory[MAX_PATH];
static WORD port;

/* The server: /hold sends a part of the file and keeps the connection, everything else is SMALL_SIZE bytes */

static SOCKET listener = INVALID_SOCKET;
static HANDLE release_held;
static LONG held, served, with_header, bad_header;

static void check_header(const char *request)
{
    const char *value = strstr(request, "X-Row: ");
    size_t len;

    if (!value) return;
    value += 7;
    len = strcspn(value, "\r\n");
    InterlockedIncrement(&with_header);
    if (!((len == 40 && strspn(value, "a") == len) || (len == 400 && strspn(value, "b") == len)))
        InterlockedIncrement(&bad_header);
}

static DWORD WINAPI connection_proc(void *arg)
{
    SOCKET s = (SOCKET)arg;
    char request[4096] = "", body[SMALL_SIZE], head[128];
    int len = 0, n;
    BOOL hold;

    while (len < sizeof(request) - 1 && !strstr(request, "\r\n\r\n"))
    {
        n = recv(s, request + len, sizeof(request) - 1 - len, 0);
        if (n <= 0) break;
        len += n;
        request[len] = 0;
    }
    if (strstr(request, "\r\n\r\n"))
    {
        hold = strstr(request, " /hold") != NULL;
        check_header(request);
        memset(body, 'x', sizeof(body));
        n = sprintf(head, "HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
                    hold ? 10 * SMALL_SIZE : SMALL_SIZE);
        send(s, head, n, 0);
        send(s, body, sizeof(body), 0);
        if (hold)
        {
            InterlockedIncrement(&held);
            WaitForSingleObject(release_held, 60000);
        }
        else
            InterlockedIncrement(&served);
    }
    shutdown(s, SD_SEND);
    closesocket(s);
    return 0;
}

static DWORD WINAPI server_proc(void *arg)
{
    for (;;)
    {
        SOCKET s = accept(listener, NULL, NULL);
        HANDLE thread;

        if (s == INVALID_SOCKET) return 0;
        thread = CreateThread(NULL, 0, connection_proc, (void *)s, 0, NULL);
        if (thread) CloseHandle(thread);
        else closesocket(s);
    }
}

static BOOL start_server(void)
{
    struct sockaddr_in addr = {0};
    int size = sizeof(addr);
    HANDLE thread;
    WSADATA wsa;

    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return FALSE;
    release_held = CreateEventW(NULL, TRUE, FALSE, NULL);
    listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) return FALSE;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener, (struct sockaddr *)&addr, sizeof(addr)) || listen(listener, 16) ||
        getsockname(listener, (struct sockaddr *)&addr, &size))
        return FALSE;
    port = ntohs(addr.sin_port);
    thread = CreateThread(NULL, 0, server_proc, NULL, 0, NULL);
    if (!thread) return FALSE;
    CloseHandle(thread);
    return TRUE;
}

/* The callback object */

struct callback
{
    IBackgroundCopyCallback2 IBackgroundCopyCallback2_iface;
    LONG ref;
    LONG transferred;
};

static struct callback *impl_from_callback(IBackgroundCopyCallback2 *iface)
{
    return CONTAINING_RECORD(iface, struct callback, IBackgroundCopyCallback2_iface);
}

static HRESULT WINAPI callback_QueryInterface(IBackgroundCopyCallback2 *iface, REFIID riid, void **obj)
{
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IBackgroundCopyCallback) ||
        IsEqualGUID(riid, &IID_IBackgroundCopyCallback2))
    {
        *obj = iface;
        IBackgroundCopyCallback2_AddRef(iface);
        return S_OK;
    }
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI callback_AddRef(IBackgroundCopyCallback2 *iface)
{
    return InterlockedIncrement(&impl_from_callback(iface)->ref);
}

static ULONG WINAPI callback_Release(IBackgroundCopyCallback2 *iface)
{
    /* The objects are static */
    return InterlockedDecrement(&impl_from_callback(iface)->ref);
}

static HRESULT WINAPI callback_JobTransferred(IBackgroundCopyCallback2 *iface, IBackgroundCopyJob *job)
{
    InterlockedIncrement(&impl_from_callback(iface)->transferred);
    return S_OK;
}

static HRESULT WINAPI callback_JobError(IBackgroundCopyCallback2 *iface, IBackgroundCopyJob *job,
                                        IBackgroundCopyError *error)
{
    return S_OK;
}

static HRESULT WINAPI callback_JobModification(IBackgroundCopyCallback2 *iface, IBackgroundCopyJob *job,
                                               DWORD reserved)
{
    return S_OK;
}

static HRESULT WINAPI callback_FileTransferred(IBackgroundCopyCallback2 *iface, IBackgroundCopyJob *job,
                                               IBackgroundCopyFile *file)
{
    return S_OK;
}

static IBackgroundCopyCallback2Vtbl callback_vtbl =
{
    callback_QueryInterface,
    callback_AddRef,
    callback_Release,
    callback_JobTransferred,
    callback_JobError,
    callback_JobModification,
    callback_FileTransferred
};

static struct callback callbacks[2] = {{{&callback_vtbl}, 1}, {{&callback_vtbl}, 1}};

/* Helpers */

static IBackgroundCopyJob *create_job(void)
{
    IBackgroundCopyJob *job = NULL;
    GUID id;
    HRESULT hr;

    hr = IBackgroundCopyManager_CreateJob(manager, L"Lifetime", BG_JOB_TYPE_DOWNLOAD, &id, &job);
    ok(hr == S_OK, "CreateJob: 0x%08lx\n", hr);
    return hr == S_OK ? job : NULL;
}

static HRESULT add_file(IBackgroundCopyJob *job, const WCHAR *path, int number)
{
    WCHAR url[100], local[MAX_PATH + 20];

    swprintf(url, ARRAY_SIZE(url), L"http://127.0.0.1:%u/%s%d", port, path, number);
    swprintf(local, ARRAY_SIZE(local), L"%s\\%s%d.bin", directory, path, number);
    return IBackgroundCopyJob_AddFile(job, url, local);
}

static BG_JOB_STATE wait_for_job(IBackgroundCopyJob *job, int seconds)
{
    BG_JOB_STATE state = BG_JOB_STATE_QUEUED;
    DWORD start = GetTickCount();
    HRESULT hr;

    while (GetTickCount() - start < seconds * 1000)
    {
        hr = IBackgroundCopyJob_GetState(job, &state);
        ok(hr == S_OK, "GetState: 0x%08lx\n", hr);
        if (hr != S_OK || state == BG_JOB_STATE_TRANSFERRED || state == BG_JOB_STATE_ERROR ||
            state == BG_JOB_STATE_CANCELLED)
            break;
        Sleep(20);
    }
    return state;
}

static int count_files(const WCHAR *mask)
{
    WCHAR name[MAX_PATH + 20];
    WIN32_FIND_DATAW data;
    HANDLE find;
    int count = 0;

    swprintf(name, ARRAY_SIZE(name), L"%s\\%s", directory, mask);
    find = FindFirstFileW(name, &data);
    if (find == INVALID_HANDLE_VALUE) return 0;
    do ++count; while (FindNextFileW(find, &data));
    FindClose(find);
    return count;
}

static void delete_files(void)
{
    WCHAR name[MAX_PATH + MAX_PATH];
    WIN32_FIND_DATAW data;
    HANDLE find;

    swprintf(name, ARRAY_SIZE(name), L"%s\\*.*", directory);
    find = FindFirstFileW(name, &data);
    if (find == INVALID_HANDLE_VALUE) return;
    do
    {
        swprintf(name, ARRAY_SIZE(name), L"%s\\%s", directory, data.cFileName);
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW(name);
    } while (FindNextFileW(find, &data));
    FindClose(find);
}

/* The tests */

static void test_names(void)
{
    static const WCHAR *const relative[] = {L"x.bin", L"dir\\x.bin", L"C:x.bin", L"\\x.bin", L".\\x.bin", L""};
    static const BG_FILE_RANGE range = {0, 10};
    IEnumBackgroundCopyFiles *files;
    IBackgroundCopyJob3 *job3;
    IBackgroundCopyJob *job;
    BG_FILE_INFO set[2];
    WCHAR good[MAX_PATH + 20], *description;
    ULONG count;
    HRESULT hr;
    int i;

    if (!(job = create_job())) return;
    hr = IBackgroundCopyJob_QueryInterface(job, &IID_IBackgroundCopyJob3, (void **)&job3);
    ok(hr == S_OK, "IBackgroundCopyJob3: 0x%08lx\n", hr);

    description = NULL;
    hr = IBackgroundCopyJob_GetDescription(job, &description);
    ok(hr == S_OK, "GetDescription: 0x%08lx\n", hr);
    if (hr == S_OK) ok(!wcscmp(description, L""), "description %s\n", wine_dbgstr_w(description));
    CoTaskMemFree(description);

    swprintf(good, ARRAY_SIZE(good), L"%s\\good.bin", directory);
    for (i = 0; i < ARRAY_SIZE(relative); ++i)
    {
        winetest_push_context("%s", wine_dbgstr_w(relative[i]));
        hr = IBackgroundCopyJob_AddFile(job, L"http://127.0.0.1/x", relative[i]);
        ok(hr == E_INVALIDARG, "AddFile: 0x%08lx\n", hr);
        hr = IBackgroundCopyJob3_AddFileWithRanges(job3, L"http://127.0.0.1/x", relative[i], 1, (BG_FILE_RANGE *)&range);
        ok(hr == E_INVALIDARG, "AddFileWithRanges: 0x%08lx\n", hr);
        set[0].RemoteName = (WCHAR *)L"http://127.0.0.1/x";
        set[0].LocalName = good;
        set[1].RemoteName = (WCHAR *)L"http://127.0.0.1/x";
        set[1].LocalName = (WCHAR *)relative[i];
        hr = IBackgroundCopyJob_AddFileSet(job, 2, set);
        ok(hr == E_INVALIDARG, "AddFileSet: 0x%08lx\n", hr);
        winetest_pop_context();
    }

    hr = IBackgroundCopyJob_EnumFiles(job, &files);
    ok(hr == S_OK, "EnumFiles: 0x%08lx\n", hr);
    count = ~0u;
    hr = IEnumBackgroundCopyFiles_GetCount(files, &count);
    ok(hr == S_OK && !count, "GetCount: 0x%08lx, %lu files\n", hr, count);
    IEnumBackgroundCopyFiles_Release(files);

    hr = IBackgroundCopyJob_AddFile(job, L"http://127.0.0.1/x", good);
    ok(hr == S_OK, "AddFile, full path: 0x%08lx\n", hr);
    hr = IBackgroundCopyJob_AddFile(job, L"http://127.0.0.1/x", L"\\\\127.0.0.1\\share\\x.bin");
    ok(hr == S_OK, "AddFile, network path: 0x%08lx\n", hr);

    IBackgroundCopyJob3_Release(job3);
    IBackgroundCopyJob_Cancel(job);
    IBackgroundCopyJob_Release(job);
}

struct enumeration
{
    IEnumBackgroundCopyFiles *files;
    HANDLE start[THREADS], end[THREADS];
    LONG fetched, failed;
    BOOL quit;
};

struct enumeration_thread
{
    struct enumeration *shared;
    int index;
};

static DWORD WINAPI enumeration_proc(void *arg)
{
    struct enumeration_thread *thread = arg;
    struct enumeration *shared = thread->shared;
    IBackgroundCopyFile *files[3];
    ULONG fetched, i;
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    for (;;)
    {
        WaitForSingleObject(shared->start[thread->index], INFINITE);
        if (shared->quit) break;
        do
        {
            fetched = 0;
            hr = IEnumBackgroundCopyFiles_Next(shared->files, 1 + thread->index % 3, files, &fetched);
            if (hr != S_OK && hr != S_FALSE)
            {
                InterlockedIncrement(&shared->failed);
                break;
            }
            InterlockedExchangeAdd(&shared->fetched, fetched);
            for (i = 0; i < fetched; ++i) IBackgroundCopyFile_Release(files[i]);
        } while (hr == S_OK);
        SetEvent(shared->end[thread->index]);
    }
    CoUninitialize();
    return 0;
}

static void test_enumerator(void)
{
    struct enumeration shared = {0};
    struct enumeration_thread arg[THREADS];
    HANDLE threads[THREADS];
    IBackgroundCopyJob *job;
    DWORD start = GetTickCount();
    ULONG count = 0;
    HRESULT hr;
    int i, round;

    if (!(job = create_job())) return;
    for (i = 0; i < 10; ++i)
    {
        hr = add_file(job, L"enum", i);
        ok(hr == S_OK, "AddFile: 0x%08lx\n", hr);
    }
    hr = IBackgroundCopyJob_EnumFiles(job, &shared.files);
    ok(hr == S_OK, "EnumFiles: 0x%08lx\n", hr);
    hr = IEnumBackgroundCopyFiles_GetCount(shared.files, &count);
    ok(hr == S_OK && count == 10, "GetCount: 0x%08lx, %lu\n", hr, count);

    for (i = 0; i < THREADS; ++i)
    {
        shared.start[i] = CreateEventW(NULL, FALSE, FALSE, NULL);
        shared.end[i] = CreateEventW(NULL, FALSE, FALSE, NULL);
        arg[i].shared = &shared;
        arg[i].index = i;
        threads[i] = CreateThread(NULL, 0, enumeration_proc, &arg[i], 0, NULL);
    }

    for (round = 0; round < 2000 && GetTickCount() - start < 12000; ++round)
    {
        shared.fetched = 0;
        for (i = 0; i < THREADS; ++i) SetEvent(shared.start[i]);
        if (WaitForMultipleObjects(THREADS, shared.end, TRUE, 20000) != WAIT_OBJECT_0)
        {
            ok(0, "round %d did not end\n", round);
            break;
        }
        if (shared.fetched != count || shared.failed)
        {
            ok(0, "round %d: %ld files of %lu, %ld failed calls\n", round, shared.fetched, count, shared.failed);
            break;
        }
        hr = IEnumBackgroundCopyFiles_Reset(shared.files);
        if (hr != S_OK)
        {
            ok(0, "Reset: 0x%08lx\n", hr);
            break;
        }
    }
    ok(round >= 100, "only %d rounds\n", round);
    trace("%d rounds\n", round);

    shared.quit = TRUE;
    for (i = 0; i < THREADS; ++i) SetEvent(shared.start[i]);
    ok(WaitForMultipleObjects(THREADS, threads, TRUE, 20000) == WAIT_OBJECT_0, "the threads did not end\n");
    for (i = 0; i < THREADS; ++i)
    {
        CloseHandle(threads[i]);
        CloseHandle(shared.start[i]);
        CloseHandle(shared.end[i]);
    }
    IEnumBackgroundCopyFiles_Release(shared.files);
    IBackgroundCopyJob_Cancel(job);
    IBackgroundCopyJob_Release(job);
}

struct change
{
    IBackgroundCopyJob *job;
    IBackgroundCopyJob2 *job2;
    IBackgroundCopyJobHttpOptions *options;
    LONG stop, rounds[3], failed[3];
};

static DWORD WINAPI change_headers_proc(void *arg)
{
    struct change *change = arg;
    WCHAR headers[2][420];
    HRESULT hr;
    int i;

    wcscpy(headers[0], L"X-Row: ");
    wcscpy(headers[1], L"X-Row: ");
    for (i = 7; i < 47; ++i) headers[0][i] = 'a';
    headers[0][i] = 0;
    for (i = 7; i < 407; ++i) headers[1][i] = 'b';
    headers[1][i] = 0;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    for (i = 0; !change->stop; ++i)
    {
        hr = IBackgroundCopyJobHttpOptions_SetCustomHeaders(change->options, i % 5 ? headers[i % 2] : NULL);
        if (hr != S_OK) InterlockedIncrement(&change->failed[0]);
        InterlockedIncrement(&change->rounds[0]);
    }
    CoUninitialize();
    return 0;
}

static DWORD WINAPI change_credentials_proc(void *arg)
{
    struct change *change = arg;
    BG_AUTH_CREDENTIALS credentials;
    HRESULT hr;
    int i;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    for (i = 0; !change->stop; ++i)
    {
        credentials.Target = BG_AUTH_TARGET_SERVER;
        credentials.Scheme = BG_AUTH_SCHEME_BASIC;
        credentials.Credentials.Basic.UserName = (WCHAR *)(i % 2 ? L"user" : L"another user with a longer name");
        credentials.Credentials.Basic.Password = (WCHAR *)(i % 2 ? L"another password, a longer one" : L"password");
        hr = IBackgroundCopyJob2_SetCredentials(change->job2, &credentials);
        if (hr != S_OK) InterlockedIncrement(&change->failed[1]);
        if (!(i % 3))
        {
            hr = IBackgroundCopyJob2_RemoveCredentials(change->job2, BG_AUTH_TARGET_SERVER, BG_AUTH_SCHEME_BASIC);
            if (hr != S_OK) InterlockedIncrement(&change->failed[1]);
        }
        InterlockedIncrement(&change->rounds[1]);
    }
    CoUninitialize();
    return 0;
}

static DWORD WINAPI change_callback_proc(void *arg)
{
    struct change *change = arg;
    IUnknown *current;
    HRESULT hr;
    int i;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    for (i = 0; !change->stop; ++i)
    {
        hr = IBackgroundCopyJob_SetNotifyInterface(change->job, i % 3 == 2 ? NULL :
                                                   (IUnknown *)&callbacks[i % 3].IBackgroundCopyCallback2_iface);
        if (hr != S_OK) InterlockedIncrement(&change->failed[2]);
        current = NULL;
        hr = IBackgroundCopyJob_GetNotifyInterface(change->job, &current);
        if (hr != S_OK || !current != (i % 3 == 2)) InterlockedIncrement(&change->failed[2]);
        if (current) IUnknown_Release(current);
        InterlockedIncrement(&change->rounds[2]);
    }
    CoUninitialize();
    return 0;
}

static void test_changes_during_transfer(void)
{
    static const int file_count = 60;
    struct change change = {0};
    BG_JOB_PROGRESS progress;
    BG_JOB_STATE state;
    HANDLE threads[3];
    HRESULT hr;
    int i, k;

    if (!(change.job = create_job())) return;
    hr = IBackgroundCopyJob_QueryInterface(change.job, &IID_IBackgroundCopyJob2, (void **)&change.job2);
    ok(hr == S_OK, "IBackgroundCopyJob2: 0x%08lx\n", hr);
    hr = IBackgroundCopyJob_QueryInterface(change.job, &IID_IBackgroundCopyJobHttpOptions, (void **)&change.options);
    ok(hr == S_OK, "IBackgroundCopyJobHttpOptions: 0x%08lx\n", hr);
    for (i = 0; i < file_count; ++i)
    {
        hr = add_file(change.job, L"small", i);
        ok(hr == S_OK, "AddFile: 0x%08lx\n", hr);
    }

    threads[0] = CreateThread(NULL, 0, change_headers_proc, &change, 0, NULL);
    threads[1] = CreateThread(NULL, 0, change_credentials_proc, &change, 0, NULL);
    threads[2] = CreateThread(NULL, 0, change_callback_proc, &change, 0, NULL);

    hr = IBackgroundCopyJob_Resume(change.job);
    ok(hr == S_OK, "Resume: 0x%08lx\n", hr);
    state = wait_for_job(change.job, 25);
    ok(state == BG_JOB_STATE_TRANSFERRED, "state %d\n", state);

    InterlockedExchange(&change.stop, 1);
    ok(WaitForMultipleObjects(3, threads, TRUE, 20000) == WAIT_OBJECT_0, "the threads did not end\n");
    for (i = 0; i < 3; ++i)
    {
        CloseHandle(threads[i]);
        ok(change.rounds[i] > 10 && !change.failed[i], "thread %d: %ld rounds, %ld failed\n", i, change.rounds[i],
           change.failed[i]);
    }
    trace("%ld, %ld and %ld rounds; %ld requests, %ld with the header\n", change.rounds[0], change.rounds[1],
          change.rounds[2], served, with_header);

    ok(served >= file_count, "%ld requests\n", served);
    ok(with_header > 0, "no request with the header\n");
    ok(!bad_header, "%ld requests with a header nobody set\n", bad_header);

    hr = IBackgroundCopyJob_GetProgress(change.job, &progress);
    ok(hr == S_OK && progress.FilesTransferred == file_count, "GetProgress: 0x%08lx, %lu files\n", hr,
       progress.FilesTransferred);
    hr = IBackgroundCopyJob_SetNotifyInterface(change.job, NULL);
    ok(hr == S_OK, "SetNotifyInterface: 0x%08lx\n", hr);
    hr = IBackgroundCopyJob_Complete(change.job);
    ok(hr == S_OK, "Complete: 0x%08lx\n", hr);
    ok(count_files(L"small*.bin") == file_count, "%d files\n", count_files(L"small*.bin"));

    IBackgroundCopyJobHttpOptions_Release(change.options);
    IBackgroundCopyJob2_Release(change.job2);
    IBackgroundCopyJob_Release(change.job);

    /* The service gives every callback object back */
    for (i = 0; i < ARRAY_SIZE(callbacks); ++i)
    {
        for (k = 0; k < 100 && callbacks[i].ref != 1; ++k) Sleep(50);
        ok(callbacks[i].ref == 1, "callback %d has %ld references\n", i, callbacks[i].ref);
    }
}

static BOOL wait_for_held(LONG count)
{
    int i;

    for (i = 0; i < 200 && InterlockedCompareExchange(&held, 0, 0) < count; ++i) Sleep(50);
    return InterlockedCompareExchange(&held, 0, 0) >= count;
}

static void test_cancel(void)
{
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    DWORD start;
    HRESULT hr;
    int i;

    for (i = 0; i < 5; ++i)
    {
        winetest_push_context("cancel %d", i);
        if (!(job = create_job()))
        {
            winetest_pop_context();
            return;
        }
        hr = add_file(job, L"hold", i);
        ok(hr == S_OK, "AddFile: 0x%08lx\n", hr);
        hr = IBackgroundCopyJob_Resume(job);
        ok(hr == S_OK, "Resume: 0x%08lx\n", hr);
        ok(wait_for_held(i + 1), "no request\n");

        start = GetTickCount();
        hr = IBackgroundCopyJob_Cancel(job);
        ok(hr == S_OK, "Cancel: 0x%08lx\n", hr);
        ok(GetTickCount() - start < 5000, "Cancel took %lu ms\n", GetTickCount() - start);
        state = -1;
        hr = IBackgroundCopyJob_GetState(job, &state);
        ok(hr == S_OK && state == BG_JOB_STATE_CANCELLED, "GetState: 0x%08lx, %d\n", hr, state);
        ok(!count_files(L"BIT*.tmp"), "%d temporary files\n", count_files(L"BIT*.tmp"));
        IBackgroundCopyJob_Release(job);
        winetest_pop_context();
    }
}

static BOOL wait_for_service(SC_HANDLE service, DWORD state)
{
    SERVICE_STATUS status;
    int i;

    for (i = 0; i < 300; ++i)
    {
        if (!QueryServiceStatus(service, &status)) return FALSE;
        if (status.dwCurrentState == state) return TRUE;
        Sleep(50);
    }
    return FALSE;
}

/* A finished job that was not completed, and one whose file is being transferred, when the service stops */
static void test_service_stop(void)
{
    IBackgroundCopyJob *finished, *running;
    SC_HANDLE scm, service;
    SERVICE_STATUS status;
    BG_JOB_STATE state;
    LONG held_before = held;
    HRESULT hr;
    BOOL ret;

    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    service = scm ? OpenServiceW(scm, L"BITS", SERVICE_STOP | SERVICE_START | SERVICE_QUERY_STATUS) : NULL;
    if (!service)
    {
        skip("the service cannot be stopped: %lu\n", GetLastError());
        if (scm) CloseServiceHandle(scm);
        return;
    }

    finished = create_job();
    running = create_job();
    if (finished && running)
    {
        hr = add_file(finished, L"stop", 0);
        ok(hr == S_OK, "AddFile: 0x%08lx\n", hr);
        hr = IBackgroundCopyJob_Resume(finished);
        ok(hr == S_OK, "Resume: 0x%08lx\n", hr);
        state = wait_for_job(finished, 20);
        ok(state == BG_JOB_STATE_TRANSFERRED, "state %d\n", state);

        hr = add_file(running, L"hold", 100);
        ok(hr == S_OK, "AddFile: 0x%08lx\n", hr);
        hr = IBackgroundCopyJob_Resume(running);
        ok(hr == S_OK, "Resume: 0x%08lx\n", hr);
        ok(wait_for_held(held_before + 1), "no request\n");
        ok(count_files(L"BIT*.tmp") == 2, "%d temporary files\n", count_files(L"BIT*.tmp"));

        ret = ControlService(service, SERVICE_CONTROL_STOP, &status);
        ok(ret, "ControlService: %lu\n", GetLastError());
        ok(wait_for_service(service, SERVICE_STOPPED), "the service did not stop\n");
        ok(!count_files(L"BIT*.tmp"), "%d temporary files\n", count_files(L"BIT*.tmp"));
        ok(!count_files(L"stop*.bin"), "%d files\n", count_files(L"stop*.bin"));
    }
    if (finished) IBackgroundCopyJob_Release(finished);
    if (running) IBackgroundCopyJob_Release(running);
    IBackgroundCopyManager_Release(manager);
    manager = NULL;

    ret = StartServiceW(service, 0, NULL);
    ok(ret || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING, "StartService: %lu\n", GetLastError());
    ok(wait_for_service(service, SERVICE_RUNNING), "the service did not start\n");
    hr = CoCreateInstance(&CLSID_BackgroundCopyManager, NULL, CLSCTX_LOCAL_SERVER, &IID_IBackgroundCopyManager,
                          (void **)&manager);
    ok(hr == S_OK, "CoCreateInstance: 0x%08lx\n", hr);
    if (hr == S_OK && (finished = create_job()))
    {
        hr = add_file(finished, L"again", 0);
        ok(hr == S_OK, "AddFile: 0x%08lx\n", hr);
        hr = IBackgroundCopyJob_Resume(finished);
        ok(hr == S_OK, "Resume: 0x%08lx\n", hr);
        state = wait_for_job(finished, 20);
        ok(state == BG_JOB_STATE_TRANSFERRED, "state %d\n", state);
        IBackgroundCopyJob_Cancel(finished);
        IBackgroundCopyJob_Release(finished);
    }
    CloseServiceHandle(service);
    CloseServiceHandle(scm);
}

START_TEST(lifetime)
{
    WCHAR temp[MAX_PATH];
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_IMP_LEVEL_IMPERSONATE, NULL,
                              EOAC_NONE, NULL);
    ok(hr == S_OK, "CoInitializeSecurity: 0x%08lx\n", hr);
    hr = CoCreateInstance(&CLSID_BackgroundCopyManager, NULL, CLSCTX_LOCAL_SERVER, &IID_IBackgroundCopyManager,
                          (void **)&manager);
    if (hr != S_OK)
    {
        skip("the background transfer service is not available: 0x%08lx\n", hr);
        CoUninitialize();
        return;
    }
    GetTempPathW(ARRAY_SIZE(temp), temp);
    GetTempFileNameW(temp, L"lft", 0, directory);
    DeleteFileW(directory);
    ok(CreateDirectoryW(directory, NULL), "CreateDirectory: %lu\n", GetLastError());

    if (start_server())
    {
        test_names();
        test_enumerator();
        test_changes_during_transfer();
        test_cancel();
        test_service_stop();
        SetEvent(release_held);
        closesocket(listener);
    }
    else
        skip("no server: %d\n", WSAGetLastError());

    delete_files();
    ok(RemoveDirectoryW(directory), "RemoveDirectory: %lu\n", GetLastError());
    if (manager) IBackgroundCopyManager_Release(manager);
    CoUninitialize();
}
