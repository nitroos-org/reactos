/*
 * Tests for whom the Background Intelligent Transfer Service acts: the files of a job are handled
 * with the rights of the account that created it, and the job is that account's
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

#include <stdio.h>
#include <winsock2.h>

#define COBJMACROS

#include "wine/test.h"
#include "rpc.h"
#include "sddl.h"
#include "bits.h"

static const char body[] = "a few bytes from the test's own server";

static SOCKET listener = INVALID_SOCKET;
static HANDLE server_thread;

static DWORD WINAPI server_proc(void *arg)
{
    for (;;)
    {
        char request[2048] = "", head[128];
        int len = 0, n;
        SOCKET s = accept(listener, NULL, NULL);

        if (s == INVALID_SOCKET) break;
        while (len < sizeof(request) - 1 && !strstr(request, "\r\n\r\n"))
        {
            n = recv(s, request + len, sizeof(request) - 1 - len, 0);
            if (n <= 0) break;
            len += n;
            request[len] = 0;
        }
        n = sprintf(head, "HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
                    (int)sizeof(body) - 1);
        send(s, head, n, 0);
        if (strncmp(request, "HEAD ", 5)) send(s, body, sizeof(body) - 1, 0);
        shutdown(s, SD_SEND);
        closesocket(s);
    }
    return 0;
}

static BOOL start_server(WORD *port)
{
    struct sockaddr_in addr = {0};
    int size = sizeof(addr);
    WSADATA wsa;

    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return FALSE;
    listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) return FALSE;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener, (struct sockaddr *)&addr, sizeof(addr)) || listen(listener, 4) ||
        getsockname(listener, (struct sockaddr *)&addr, &size))
        return FALSE;
    *port = ntohs(addr.sin_port);
    server_thread = CreateThread(NULL, 0, server_proc, NULL, 0, NULL);
    return server_thread != NULL;
}

static void stop_server(void)
{
    closesocket(listener);   /* wakes accept() */
    WaitForSingleObject(server_thread, 5000);
    CloseHandle(server_thread);
    WSACleanup();
}

static void get_user_string(HANDLE token, char *out, int size)
{
    union
    {
        TOKEN_USER user;
        BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } u;
    char *string;
    DWORD len;

    out[0] = 0;
    if (GetTokenInformation(token, TokenUser, &u, sizeof(u), &len) && ConvertSidToStringSidA(u.user.User.Sid, &string))
    {
        lstrcpynA(out, string, size);
        LocalFree(string);
    }
}

static void get_process_user(char *out, int size)
{
    HANDLE token;

    out[0] = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return;
    get_user_string(token, out, size);
    CloseHandle(token);
}

/* What the service's call on a callback object brings with it */
static struct
{
    LONG calls;
    RPC_STATUS impersonate;
    SECURITY_IMPERSONATION_LEVEL level;
    char user[128];
    HANDLE event;
} seen;

static HRESULT WINAPI callback_QueryInterface(IBackgroundCopyCallback *iface, REFIID riid, void **obj)
{
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IBackgroundCopyCallback))
    {
        *obj = iface;
        return S_OK;
    }
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI callback_AddRef(IBackgroundCopyCallback *iface) { return 2; }
static ULONG WINAPI callback_Release(IBackgroundCopyCallback *iface) { return 1; }

static HRESULT WINAPI callback_JobTransferred(IBackgroundCopyCallback *iface, IBackgroundCopyJob *job)
{
    HANDLE token;

    seen.impersonate = RpcImpersonateClient(NULL);
    if (seen.impersonate == RPC_S_OK)
    {
        if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
        {
            DWORD len;

            get_user_string(token, seen.user, sizeof(seen.user));
            if (!GetTokenInformation(token, TokenImpersonationLevel, &seen.level, sizeof(seen.level), &len))
                seen.level = SecurityDelegation;
            CloseHandle(token);
        }
        RpcRevertToSelf();
    }
    InterlockedIncrement(&seen.calls);
    SetEvent(seen.event);
    return S_OK;
}

static HRESULT WINAPI callback_JobError(IBackgroundCopyCallback *iface, IBackgroundCopyJob *job,
                                        IBackgroundCopyError *error)
{
    return S_OK;
}

static HRESULT WINAPI callback_JobModification(IBackgroundCopyCallback *iface, IBackgroundCopyJob *job, DWORD reserved)
{
    return S_OK;
}

static const IBackgroundCopyCallbackVtbl callback_vtbl =
{
    callback_QueryInterface,
    callback_AddRef,
    callback_Release,
    callback_JobTransferred,
    callback_JobError,
    callback_JobModification
};

static IBackgroundCopyCallback callback = { &callback_vtbl };

static BOOL exists(const WCHAR *dir, const WCHAR *name)
{
    WCHAR path[MAX_PATH];

    wsprintfW(path, L"%s\\%s", dir, name);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static void write_file(const WCHAR *dir, const WCHAR *name)
{
    WCHAR path[MAX_PATH];
    HANDLE file;
    DWORD written;

    wsprintfW(path, L"%s\\%s", dir, name);
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(file != INVALID_HANDLE_VALUE, "cannot create a file: %lu\n", GetLastError());
    if (file == INVALID_HANDLE_VALUE) return;
    WriteFile(file, body, sizeof(body) - 1, &written, NULL);
    CloseHandle(file);
}

static DWORD file_size(const WCHAR *dir, const WCHAR *name)
{
    WIN32_FILE_ATTRIBUTE_DATA info;
    WCHAR path[MAX_PATH];

    wsprintfW(path, L"%s\\%s", dir, name);
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &info)) return ~0u;
    return info.nFileSizeLow;
}

static int count_temp_files(const WCHAR *dir)
{
    WIN32_FIND_DATAW data;
    WCHAR path[MAX_PATH];
    HANDLE find;
    int count = 0;

    wsprintfW(path, L"%s\\BIT*.tmp", dir);
    find = FindFirstFileW(path, &data);
    if (find == INVALID_HANDLE_VALUE) return 0;
    do ++count; while (FindNextFileW(find, &data));
    FindClose(find);
    return count;
}

static BG_JOB_STATE wait_for_job(IBackgroundCopyJob *job)
{
    BG_JOB_STATE state = BG_JOB_STATE_QUEUED;
    int i;

    for (i = 0; i < 200; ++i)
    {
        HRESULT hr = IBackgroundCopyJob_GetState(job, &state);
        ok(hr == S_OK, "GetState: 0x%08lx\n", hr);
        if (FAILED(hr) || state == BG_JOB_STATE_TRANSFERRED || state == BG_JOB_STATE_ERROR ||
            state == BG_JOB_STATE_TRANSIENT_ERROR)
            break;
        Sleep(100);
    }
    return state;
}

static IBackgroundCopyJob *new_job(IBackgroundCopyManager *manager, const WCHAR *remote, const WCHAR *local,
                                   GUID *id)
{
    IBackgroundCopyJob *job = NULL;
    GUID guid;
    HRESULT hr;

    hr = IBackgroundCopyManager_CreateJob(manager, L"caller", BG_JOB_TYPE_DOWNLOAD, id ? id : &guid, &job);
    ok(hr == S_OK, "CreateJob: 0x%08lx\n", hr);
    if (hr != S_OK) return NULL;
    if (remote)
    {
        hr = IBackgroundCopyJob_AddFile(job, remote, local);
        ok(hr == S_OK, "AddFile: 0x%08lx\n", hr);
    }
    return job;
}

/* The transfer fails for lack of access, and says so */
static void check_refused_transfer(IBackgroundCopyJob *job)
{
    IBackgroundCopyError *error = NULL;
    BG_ERROR_CONTEXT context;
    BG_JOB_STATE state;
    HRESULT hr, code = S_OK;

    hr = IBackgroundCopyJob_Resume(job);
    ok(hr == S_OK, "Resume: 0x%08lx\n", hr);
    state = wait_for_job(job);
    ok(state == BG_JOB_STATE_ERROR, "state %d\n", state);
    hr = IBackgroundCopyJob_GetError(job, &error);
    ok(hr == S_OK, "GetError: 0x%08lx\n", hr);
    if (hr != S_OK) return;
    hr = IBackgroundCopyError_GetError(error, &context, &code);
    ok(hr == S_OK, "GetError: 0x%08lx\n", hr);
    ok(code == E_ACCESSDENIED, "code 0x%08lx, context %d\n", code, context);
    IBackgroundCopyError_Release(error);
}

static void cancel_job(IBackgroundCopyJob *job)
{
    IBackgroundCopyJob_Cancel(job);
    IBackgroundCopyJob_Release(job);
}

static BOOL find_job(IBackgroundCopyManager *manager, const GUID *wanted)
{
    IEnumBackgroundCopyJobs *jobs = NULL;
    IBackgroundCopyJob *job;
    BOOL found = FALSE;
    ULONG fetched;
    HRESULT hr;
    GUID id;

    hr = IBackgroundCopyManager_EnumJobs(manager, 0, &jobs);
    ok(hr == S_OK, "EnumJobs: 0x%08lx\n", hr);
    if (hr != S_OK) return FALSE;
    while (IEnumBackgroundCopyJobs_Next(jobs, 1, &job, &fetched) == S_OK)
    {
        if (IBackgroundCopyJob_GetId(job, &id) == S_OK && IsEqualGUID(&id, wanted)) found = TRUE;
        IBackgroundCopyJob_Release(job);
    }
    IEnumBackgroundCopyJobs_Release(jobs);
    return found;
}

static IBackgroundCopyManager *create_manager(void)
{
    IBackgroundCopyManager *manager = NULL;
    HRESULT hr;

    hr = CoCreateInstance(&CLSID_BackgroundCopyManager, NULL, CLSCTX_LOCAL_SERVER,
                          &IID_IBackgroundCopyManager, (void **)&manager);
    ok(hr == S_OK, "CoCreateInstance: 0x%08lx\n", hr);
    return manager;
}

/* The same user without the administrators' rights */
static void child_test(const WCHAR *dir, const WCHAR *url, const GUID *parent_id)
{
    IBackgroundCopyManager *manager;
    IBackgroundCopyJob *job, *other;
    IEnumBackgroundCopyJobs *jobs = NULL;
    WCHAR shut[MAX_PATH], local[MAX_PATH], remote[MAX_PATH + 16];
    HANDLE file;
    HRESULT hr;
    char user[128] = "";

    wsprintfW(shut, L"%s\\protected", dir);

    wsprintfW(local, L"%s\\direct.bin", shut);
    file = CreateFileW(local, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED,
       "the protected directory is open to the child: %lu\n", GetLastError());
    if (file != INVALID_HANDLE_VALUE)
    {
        CloseHandle(file);
        return;
    }

    if (!(manager = create_manager())) return;

    /* the child's own download into its own directory */
    wsprintfW(local, L"%s\\child.bin", dir);
    if ((job = new_job(manager, url, local, NULL)))
    {
        hr = IBackgroundCopyJob_Resume(job);
        ok(hr == S_OK, "Resume: 0x%08lx\n", hr);
        ok(wait_for_job(job) == BG_JOB_STATE_TRANSFERRED, "the download did not finish\n");
        hr = IBackgroundCopyJob_Complete(job);
        ok(hr == S_OK, "Complete: 0x%08lx\n", hr);
        ok(file_size(dir, L"child.bin") == sizeof(body) - 1, "size %lu\n", file_size(dir, L"child.bin"));
        IBackgroundCopyJob_Release(job);
    }

    /* a job of the administrator's process */
    other = NULL;
    hr = IBackgroundCopyManager_GetJob(manager, parent_id, &other);
    ok(hr == E_ACCESSDENIED, "GetJob: 0x%08lx\n", hr);
    ok(!other, "got the job\n");
    if (other) IBackgroundCopyJob_Release(other);
    ok(!find_job(manager, parent_id), "the job is listed\n");
    hr = IBackgroundCopyManager_EnumJobs(manager, BG_JOB_ENUM_ALL_USERS, &jobs);
    ok(hr == E_ACCESSDENIED, "EnumJobs: 0x%08lx\n", hr);
    if (hr == S_OK) IEnumBackgroundCopyJobs_Release(jobs);

    /* download into the protected directory */
    wsprintfW(local, L"%s\\new.bin", shut);
    if ((job = new_job(manager, url, local, NULL)))
    {
        check_refused_transfer(job);
        hr = IBackgroundCopyJob_Complete(job);
        ok(hr == BG_S_PARTIAL_COMPLETE, "Complete: 0x%08lx\n", hr);
        IBackgroundCopyJob_Release(job);
    }

    /* copy a file only administrators may read, by path and as a file: URL */
    wsprintfW(local, L"%s\\copy.txt", dir);
    wsprintfW(remote, L"%s\\secret.txt", shut);
    if ((job = new_job(manager, remote, local, NULL)))
    {
        check_refused_transfer(job);
        cancel_job(job);
    }
    wsprintfW(remote, L"file://%s\\secret.txt", shut);
    if ((job = new_job(manager, remote, local, NULL)))
    {
        check_refused_transfer(job);
        cancel_job(job);
    }

    /* replace and delete a file that is there */
    wsprintfW(local, L"%s\\keep.txt", shut);
    if ((job = new_job(manager, url, local, NULL)))
    {
        check_refused_transfer(job);
        hr = IBackgroundCopyJob_Cancel(job);
        ok(hr == S_OK, "Cancel: 0x%08lx\n", hr);
        IBackgroundCopyJob_Release(job);
    }
    /* delete without any transfer */
    if ((job = new_job(manager, url, local, NULL)))
    {
        hr = IBackgroundCopyJob_Cancel(job);
        ok(hr == S_OK, "Cancel: 0x%08lx\n", hr);
        IBackgroundCopyJob_Release(job);
    }

    /* The service's call on a callback does not hand a lesser caller an account to act as. Last,
     * because a thread that was given an identification token here may not get rid of it, and COM
     * sends later calls from such threads; the job is left for the administrator to cancel. */
    seen.event = CreateEventW(NULL, TRUE, FALSE, NULL);
    get_process_user(user, sizeof(user));
    wsprintfW(local, L"%s\\callback.bin", dir);
    if ((job = new_job(manager, url, local, NULL)))
    {
        hr = IBackgroundCopyJob_SetNotifyInterface(job, (IUnknown *)&callback);
        ok(hr == S_OK, "SetNotifyInterface: 0x%08lx\n", hr);
        hr = IBackgroundCopyJob_Resume(job);
        ok(hr == S_OK, "Resume: 0x%08lx\n", hr);
        ok(WaitForSingleObject(seen.event, 10000) == WAIT_OBJECT_0, "no callback\n");
        trace("callback: impersonation %ld, level %d, user %s\n", seen.impersonate, seen.level, seen.user);
        ok(seen.impersonate != RPC_S_OK || seen.level <= SecurityIdentification || !strcmp(seen.user, user),
           "the callback can act as %s (level %d)\n", seen.user, seen.level);
        IBackgroundCopyJob_Release(job);
    }

    IBackgroundCopyManager_Release(manager);
}

/* An administrator sees and cancels the jobs of others; returns how many of this test's there were */
static int cancel_all_jobs(IBackgroundCopyManager *manager)
{
    IEnumBackgroundCopyJobs *jobs = NULL;
    IBackgroundCopyJob *job;
    int count = 0;
    ULONG fetched;
    HRESULT hr;
    WCHAR *name;

    hr = IBackgroundCopyManager_EnumJobs(manager, BG_JOB_ENUM_ALL_USERS, &jobs);
    ok(hr == S_OK, "EnumJobs: 0x%08lx\n", hr);
    if (hr != S_OK) return 0;
    while (IEnumBackgroundCopyJobs_Next(jobs, 1, &job, &fetched) == S_OK)
    {
        if (IBackgroundCopyJob_GetDisplayName(job, &name) == S_OK)
        {
            if (!lstrcmpW(name, L"caller") && IBackgroundCopyJob_Cancel(job) == S_OK) ++count;
            CoTaskMemFree(name);
        }
        IBackgroundCopyJob_Release(job);
    }
    IEnumBackgroundCopyJobs_Release(jobs);
    return count;
}

static BOOL run_without_admin_rights(const WCHAR *dir, const WCHAR *url, const GUID *id)
{
    SID_AND_ATTRIBUTES disable;
    BYTE admins[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(admins);
    HANDLE token, restricted;
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi;
    WCHAR cmdline[3 * MAX_PATH], self[MAX_PATH];
    char **argv;
    LPOLESTR id_string;
    BOOL ret;

    winetest_get_mainargs(&argv);
    GetModuleFileNameW(NULL, self, ARRAY_SIZE(self));
    StringFromCLSID(id, &id_string);
    wsprintfW(cmdline, L"\"%s\" caller child \"%s\" %s %s", self, dir, url, id_string);
    CoTaskMemFree(id_string);

    ret = CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admins, &size);
    ok(ret, "CreateWellKnownSid: %lu\n", GetLastError());
    disable.Sid = admins;
    disable.Attributes = 0;
    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &token);
    ok(ret, "OpenProcessToken: %lu\n", GetLastError());
    ret = CreateRestrictedToken(token, DISABLE_MAX_PRIVILEGE, 1, &disable, 0, NULL, 0, NULL, &restricted);
    ok(ret, "CreateRestrictedToken: %lu\n", GetLastError());
    CloseHandle(token);
    if (!ret) return FALSE;

    ret = CreateProcessAsUserW(restricted, NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(ret, "CreateProcessAsUser: %lu\n", GetLastError());
    CloseHandle(restricted);
    if (!ret) return FALSE;
    winetest_wait_child_process(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

START_TEST(caller)
{
    IBackgroundCopyManager *manager;
    IBackgroundCopyJob *job, *found;
    IEnumBackgroundCopyJobs *jobs = NULL;
    WCHAR dir[MAX_PATH], shut[MAX_PATH], local[MAX_PATH], remote[MAX_PATH + 16], url[64];
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, FALSE};
    char **argv, user[128] = "";
    GUID id;
    HRESULT hr;
    BOOL ret;
    WORD port;
    int argc, i;
    static const WCHAR *files[] =
    {
        L"protected\\secret.txt", L"protected\\keep.txt", L"protected\\new.bin", L"protected\\direct.bin",
        L"source.txt", L"copy.txt", L"web.bin", L"local.txt", L"child.bin", L"callback.bin"
    };

    argc = winetest_get_mainargs(&argv);
    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    if (argc >= 6 && !strcmp(argv[2], "child"))
    {
        WCHAR id_string[64];

        MultiByteToWideChar(CP_ACP, 0, argv[3], -1, dir, ARRAY_SIZE(dir));
        MultiByteToWideChar(CP_ACP, 0, argv[4], -1, url, ARRAY_SIZE(url));
        MultiByteToWideChar(CP_ACP, 0, argv[5], -1, id_string, ARRAY_SIZE(id_string));
        hr = CLSIDFromString(id_string, &id);
        ok(hr == S_OK, "CLSIDFromString: 0x%08lx\n", hr);
        child_test(dir, url, &id);
        CoUninitialize();
        return;
    }

    get_process_user(user, sizeof(user));

    if (!(manager = create_manager()))
    {
        CoUninitialize();
        return;
    }
    if (!start_server(&port))
    {
        skip("no loopback server\n");
        IBackgroundCopyManager_Release(manager);
        CoUninitialize();
        return;
    }
    wsprintfW(url, L"http://127.0.0.1:%u/x", port);

    GetTempPathW(ARRAY_SIZE(dir), dir);
    wsprintfW(dir + lstrlenW(dir), L"qmgr_caller_%lu", GetCurrentProcessId());
    ret = CreateDirectoryW(dir, NULL);
    ok(ret, "CreateDirectory: %lu\n", GetLastError());

    /* the own user's download, with a callback */
    seen.event = CreateEventW(NULL, TRUE, FALSE, NULL);
    wsprintfW(local, L"%s\\web.bin", dir);
    if ((job = new_job(manager, url, local, &id)))
    {
        hr = IBackgroundCopyJob_SetNotifyInterface(job, (IUnknown *)&callback);
        ok(hr == S_OK, "SetNotifyInterface: 0x%08lx\n", hr);

        found = NULL;
        hr = IBackgroundCopyManager_GetJob(manager, &id, &found);
        ok(hr == S_OK, "GetJob: 0x%08lx\n", hr);
        if (found) IBackgroundCopyJob_Release(found);
        ok(find_job(manager, &id), "the own job is not listed\n");
        hr = IBackgroundCopyManager_EnumJobs(manager, BG_JOB_ENUM_ALL_USERS, &jobs);
        ok(hr == S_OK, "EnumJobs for all users, as an administrator: 0x%08lx\n", hr);
        if (hr == S_OK) IEnumBackgroundCopyJobs_Release(jobs);

        hr = IBackgroundCopyJob_Resume(job);
        ok(hr == S_OK, "Resume: 0x%08lx\n", hr);
        ok(wait_for_job(job) == BG_JOB_STATE_TRANSFERRED, "the download did not finish\n");
        ok(WaitForSingleObject(seen.event, 10000) == WAIT_OBJECT_0, "no callback\n");
        /* An administrator may act as whoever calls him: only shown */
        trace("callback: impersonation %ld, level %d, user %s\n", seen.impersonate, seen.level, seen.user);
        hr = IBackgroundCopyJob_Complete(job);
        ok(hr == S_OK, "Complete: 0x%08lx\n", hr);
        ok(file_size(dir, L"web.bin") == sizeof(body) - 1, "size %lu\n", file_size(dir, L"web.bin"));
        ok(!count_temp_files(dir), "a temporary file is left\n");
        IBackgroundCopyJob_Release(job);
    }

    /* Cancel takes the job's temporary file, not what is there under the local name */
    write_file(dir, L"local.txt");
    wsprintfW(local, L"%s\\local.txt", dir);
    if ((job = new_job(manager, url, local, NULL)))
    {
        hr = IBackgroundCopyJob_Resume(job);
        ok(hr == S_OK, "Resume: 0x%08lx\n", hr);
        ok(wait_for_job(job) == BG_JOB_STATE_TRANSFERRED, "the download did not finish\n");
        ok(count_temp_files(dir) == 1, "%d temporary files\n", count_temp_files(dir));
        hr = IBackgroundCopyJob_Cancel(job);
        ok(hr == S_OK, "Cancel: 0x%08lx\n", hr);
        ok(file_size(dir, L"local.txt") == sizeof(body) - 1, "the file under the local name is gone\n");
        ok(!count_temp_files(dir), "a temporary file is left\n");
        IBackgroundCopyJob_Release(job);
    }

    /* the own user's local copy */
    write_file(dir, L"source.txt");
    wsprintfW(remote, L"%s\\source.txt", dir);
    wsprintfW(local, L"%s\\local.txt", dir);
    if ((job = new_job(manager, remote, local, NULL)))
    {
        hr = IBackgroundCopyJob_Resume(job);
        ok(hr == S_OK, "Resume: 0x%08lx\n", hr);
        ok(wait_for_job(job) == BG_JOB_STATE_TRANSFERRED, "the copy did not finish\n");
        hr = IBackgroundCopyJob_Complete(job);
        ok(hr == S_OK, "Complete: 0x%08lx\n", hr);
        ok(file_size(dir, L"local.txt") == sizeof(body) - 1, "size %lu\n", file_size(dir, L"local.txt"));
        IBackgroundCopyJob_Release(job);
    }

    if (!strcmp(user, "S-1-5-18"))
        skip("running as LocalSystem: no lesser caller to make\n");
    else
    {
        /* a directory of the test's own that only the system and administrators may use */
        ret = ConvertStringSecurityDescriptorToSecurityDescriptorA(
                "O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL);
        ok(ret, "ConvertStringSecurityDescriptor: %lu\n", GetLastError());
        wsprintfW(shut, L"%s\\protected", dir);
        ret = ret && CreateDirectoryW(shut, &sa);
        ok(ret, "CreateDirectory: %lu\n", GetLastError());
        LocalFree(sa.lpSecurityDescriptor);
        if (ret)
        {
            write_file(shut, L"secret.txt");
            write_file(shut, L"keep.txt");
            if ((job = new_job(manager, NULL, NULL, &id)))
            {
                run_without_admin_rights(dir, url, &id);
                IBackgroundCopyJob_Release(job);
                /* this job and the one the child left */
                i = cancel_all_jobs(manager);
                ok(i >= 2, "cancelled %d jobs\n", i);
            }
            ok(!exists(shut, L"new.bin"), "a file was made in the protected directory\n");
            ok(!count_temp_files(shut), "a temporary file was made in the protected directory\n");
            ok(file_size(shut, L"keep.txt") == sizeof(body) - 1, "size %lu\n", file_size(shut, L"keep.txt"));
            ok(exists(shut, L"secret.txt"), "secret.txt is gone\n");
            ok(!exists(dir, L"copy.txt"), "the protected file was copied out\n");
        }
    }

    stop_server();
    for (i = 0; i < ARRAY_SIZE(files); ++i)
    {
        wsprintfW(local, L"%s\\%s", dir, files[i]);
        DeleteFileW(local);
    }
    wsprintfW(shut, L"%s\\protected", dir);
    RemoveDirectoryW(shut);
    RemoveDirectoryW(dir);
    CloseHandle(seen.event);
    IBackgroundCopyManager_Release(manager);
    CoUninitialize();
}
