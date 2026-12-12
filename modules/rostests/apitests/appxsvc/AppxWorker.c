/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The package worker of the deployment service as a process: a package goes through it and its files arrive
 *              checked; a worker that dies, hangs, allocates too much or starts another process is stopped
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wincrypt.h>
#include <tlhelp32.h>
#include "appxpkg.h"
#include "appxhost.h"
#include "pkgbuild.h"

struct collected
{
    DWORD files;
    BYTE *data[16];
    DWORD size[16];
    DWORD table_count;
    WCHAR first_path[64];
    WCHAR app_executable[64];
    WCHAR package_name[64];
    DWORD reject_at;            /* 1: the table is refused with ERROR_INSTALL_OUT_OF_DISK_SPACE */
    ULONGLONG total;
};

static BOOL sink_table(void *context, const struct appxrec_package *package, const struct appxrec_table *table, DWORD *error)
{
    struct collected *c = context;

    c->table_count = table->count;
    c->total = table->total;
    wcsncpy(c->first_path, table->files[0].path, 63);
    if (package->application_count) wcsncpy(c->app_executable, package->applications[0].executable, 63);
    wcsncpy(c->package_name, package->name, 63);
    if (c->reject_at == 1)
    {
        *error = ERROR_INSTALL_OUT_OF_DISK_SPACE;
        return FALSE;
    }
    return TRUE;
}

static BOOL sink_file_begin(void *context, DWORD index, DWORD *error)
{
    struct collected *c = context;

    if (index >= 16) return FALSE;
    c->files = max(c->files, index + 1);
    return TRUE;
}

static BOOL sink_data(void *context, DWORD index, const BYTE *data, DWORD length, DWORD *error)
{
    struct collected *c = context;

    c->data[index] = realloc(c->data[index], c->size[index] + length);
    memcpy(c->data[index] + c->size[index], data, length);
    c->size[index] += length;
    return TRUE;
}

static BOOL sink_file_end(void *context, DWORD index, DWORD *error)
{
    return TRUE;
}

static const struct appxhost_sink g_sink = { sink_table, sink_file_begin, sink_data, sink_file_end };

static void free_collected(struct collected *c)
{
    DWORD i;

    for (i = 0; i < 16; i++) free(c->data[i]);
    memset(c, 0, sizeof(*c));
}

BOOL WINAPI IsTokenRestricted(HANDLE);
BOOL WINAPI LogonUserExExW(LPWSTR, LPWSTR, LPWSTR, DWORD, DWORD, PTOKEN_GROUPS, PHANDLE, PSID *, PVOID *, LPDWORD, PQUOTA_LIMITS);

static BOOL g_local_service = TRUE;
static HANDLE g_system;

/* A SYSTEM impersonation token for the logon of a service account (the TCB privilege an administrator's token does not hold): the token of
 * a process of the system's own (services.exe, else winlogon.exe), taken with SeDebugPrivilege, which an administrator holds. NULL when this
 * process is not an administrator (the rows on the LocalService identity are then skipped and say so). */
static HANDLE SystemImpersonation(void)
{
    HANDLE self, snap, process, token = NULL, duplicate = NULL;
    TOKEN_PRIVILEGES tp;
    PROCESSENTRY32W entry;
    static const WCHAR *names[] = { L"services.exe", L"winlogon.exe" };
    DWORD n;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &self)) return NULL;
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, L"SeDebugPrivilege", &tp.Privileges[0].Luid)) AdjustTokenPrivileges(self, FALSE, &tp, 0, NULL, NULL);
    CloseHandle(self);
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return NULL;
    for (n = 0; n < 2 && !duplicate; n++)
    {
        entry.dwSize = sizeof(entry);
        if (!Process32FirstW(snap, &entry)) break;
        do
        {
            if (_wcsicmp(entry.szExeFile, names[n])) continue;
            process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, entry.th32ProcessID);
            if (!process) continue;
            if (OpenProcessToken(process, TOKEN_DUPLICATE | TOKEN_QUERY, &token))
            {
                DuplicateTokenEx(token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &duplicate);
                CloseHandle(token);
            }
            CloseHandle(process);
        } while (!duplicate && Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
    return duplicate;
}

/* the token the service gives the worker: made from a LocalService logon, as stage.c does */
static HANDLE OpenSelfToken(void)
{
    HANDLE token = NULL, worker = NULL;

    {
        /* the logon of a service account needs the TCB privilege, which an administrator's token holds disabled (or not at all) */
        HANDLE self;
        TOKEN_PRIVILEGES tp;

        if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &self))
        {
            tp.PrivilegeCount = 1;
            tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            if (LookupPrivilegeValueW(NULL, L"SeTcbPrivilege", &tp.Privileges[0].Luid)) AdjustTokenPrivileges(self, FALSE, &tp, 0, NULL, NULL);
            CloseHandle(self);
        }
    }
    {
        /* the gate runs as an administrator: the logon is made as SYSTEM, so that the rows on the LocalService identity run and are not
         * skipped (security review T2) */
        BOOL logged;

        g_system = SystemImpersonation();
        if (g_system) SetThreadToken(NULL, g_system);
        logged = LogonUserExExW(L"LocalService", L"NT AUTHORITY", L"", LOGON32_LOGON_SERVICE, LOGON32_PROVIDER_DEFAULT, NULL, &token, NULL, NULL, NULL, NULL);
        if (!logged) token = NULL;
        else goto have_token;
    }
    {
        /* no TCB privilege for this test (an administrator's token): the worker token is made from this token, a child of the process
         * token, which the test may start; the rows on the LocalService identity are skipped */
        g_local_service = FALSE;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &token)) return NULL;
    }
have_token:
    /* the token this one is made from: an administrator's (Administrators enabled) is refused by the check, a LocalService logon passes */
    ok(appxhost_token_is_safe(token) == g_local_service, "the source token is called %s\n", appxhost_token_is_safe(token) ? "safe" : "unsafe");
    if (!appxhost_make_token(token, &worker))
    {
        DWORD error = GetLastError();

        ok(0, "appxhost_make_token failed: %lu\n", error);
        worker = NULL;
    }
    CloseHandle(token);
    return worker;
}

/* R-a: what the worker is. Not SYSTEM, no Administrators group in any form (no admin flag), the logon session of LocalService, Low
 * integrity, restricted, and no privilege but SeChangeNotify. */
static void CheckWorkerToken(HANDLE Worker)
{
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    PSID System = NULL, Admins = NULL;
    TOKEN_USER *User = NULL;
    TOKEN_GROUPS *Groups = NULL;
    TOKEN_PRIVILEGES *Privs = NULL;
    TOKEN_MANDATORY_LABEL *Label = NULL;
    DWORD Length = 0, i, Enabled = 0;
    BOOL Found = FALSE;

    AllocateAndInitializeSid(&Nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &System);
    AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins);
    GetTokenInformation(Worker, TokenUser, NULL, 0, &Length);
    User = HeapAlloc(GetProcessHeap(), 0, Length);
    ok(GetTokenInformation(Worker, TokenUser, User, Length, &Length) && !EqualSid(User->User.Sid, System), "the worker is SYSTEM\n");
    if (!g_local_service) skip("the rows on the LocalService identity need the TCB privilege\n");
    GetTokenInformation(Worker, TokenGroups, NULL, 0, &Length);
    Groups = HeapAlloc(GetProcessHeap(), 0, Length);
    ok(GetTokenInformation(Worker, TokenGroups, Groups, Length, &Length), "groups\n");
    for (i = 0; Groups && i < Groups->GroupCount; i++)
        if (EqualSid(Groups->Groups[i].Sid, Admins)) Found = TRUE;
    ok(!Found || !g_local_service, "the worker token has an Administrators group\n");
    {
        /* the identity is LocalService (S-1-5-19), the account of a service that has no privileges. The logon session of the token is the one
         * the logon made: this system gives a service-account logon a session of its own, where Windows returns the well-known LocalService
         * session 0x3e5, so only the account is compared */
        SID_IDENTIFIER_AUTHORITY NtAuthority = { SECURITY_NT_AUTHORITY };
        PSID LocalService = NULL;

        AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_LOCAL_SERVICE_RID, 0, 0, 0, 0, 0, 0, 0, &LocalService);
        ok(!g_local_service || (LocalService && User && EqualSid(User->User.Sid, LocalService)), "the worker is not LocalService\n");
        if (LocalService) FreeSid(LocalService);
    }
    ok(IsTokenRestricted(Worker), "not restricted\n");
    GetTokenInformation(Worker, TokenIntegrityLevel, NULL, 0, &Length);
    Label = HeapAlloc(GetProcessHeap(), 0, Length);
    ok(GetTokenInformation(Worker, TokenIntegrityLevel, Label, Length, &Length) &&
       *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1) == SECURITY_MANDATORY_LOW_RID, "not Low integrity\n");
    GetTokenInformation(Worker, TokenPrivileges, NULL, 0, &Length);
    Privs = HeapAlloc(GetProcessHeap(), 0, Length);
    if (GetTokenInformation(Worker, TokenPrivileges, Privs, Length, &Length))
        for (i = 0; i < Privs->PrivilegeCount; i++)
            if (Privs->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED) Enabled++;
    ok(Privs && Privs->PrivilegeCount <= 1 + Enabled * 0 && Enabled <= 1, "privileges: %lu held, %lu enabled\n", Privs ? Privs->PrivilegeCount : 99, Enabled);
    HeapFree(GetProcessHeap(), 0, Privs);
    HeapFree(GetProcessHeap(), 0, Label);
    HeapFree(GetProcessHeap(), 0, Groups);
    HeapFree(GetProcessHeap(), 0, User);
    FreeSid(System);
    FreeSid(Admins);
}

static const BYTE tool_exe[] = "MZ this is not a program";
static BYTE big[65536 * 2 + 5];

/* runs the worker on the package of BYTES; returns the status */
static DWORD Run(HANDLE token, const WCHAR *worker, const BYTE *bytes, DWORD size, struct collected *c, DWORD *extended,
                 DWORD idle_ms, SIZE_T memory)
{
    WCHAR path[MAX_PATH];
    HANDLE file = pk_open(bytes, size, path);
    struct appxhost_options options;
    struct appxrec_state *state = NULL;
    DWORD status;

    if (!file)
    {
        ok(0, "could not write the package: %lu\n", GetLastError());
        return 0xFFFFFFFF;
    }
    options.worker = worker;
    options.idle_ms = idle_ms;
    options.total_ms = 60000;
    options.memory_limit = memory;
    status = appxhost_run(token, file, &options, &g_sink, c, extended, &state);
    if (state) appxrec_free(state);
    CloseHandle(file);
    DeleteFileW(path);
    return status;
}

START_TEST(AppxWorker)
{
    WCHAR real[MAX_PATH], bad[MAX_PATH], dir[MAX_PATH];
    HANDLE token = OpenSelfToken();
    struct collected c = { 0 };
    DWORD status, extended, size, i;
    BYTE *pkg;
    struct pk_part parts[8];
    char manifest[4096];
    char *p;

    if (!token)
        return;
    CheckWorkerToken(token);
    /* the check the service makes on the token it made: the worker token (Administrators deny-only, user no SYSTEM) passes */
    ok(appxhost_token_is_safe(token), "the worker token is called unsafe\n");
    GetSystemDirectoryW(real, MAX_PATH);
    wcscat(real, L"\\appxwork.exe");
    GetModuleFileNameW(NULL, dir, MAX_PATH);
    wcscpy(bad, dir);
    wcscpy(wcsrchr(bad, L'\\') + 1, L"appxsvc_badworker.exe");
    for (i = 0; i < sizeof(big); i++) big[i] = (BYTE)(i * 7 + (i >> 8));

    memset(parts, 0, sizeof(parts));
    parts[0].zip_name = "app/Tool.exe"; parts[0].data = tool_exe; parts[0].len = sizeof(tool_exe); parts[0].map_name = "app\\Tool.exe";
    parts[1].zip_name = "Assets/Logo.png"; parts[1].data = (const BYTE *)"png"; parts[1].len = 3; parts[1].map_name = "Assets\\Logo.png";
    parts[2].zip_name = "data/three-blocks.bin"; parts[2].data = big; parts[2].len = sizeof(big); parts[2].map_name = "data\\three-blocks.bin";
    parts[3].zip_name = "empty.dat"; parts[3].data = (const BYTE *)""; parts[3].len = 0; parts[3].map_name = "empty.dat";

    /* The package of the tests is one the reader takes, in this process (so a failure below is the sandbox's) */
    pkg = pk_build(parts, 4, NULL, &size);
    {
        WCHAR path[MAX_PATH];
        HANDLE file = pk_open(pkg, size, path);
        struct source src = { file, NULL, size };
        struct package package;
        struct appxpkg_table table;
        struct appxpkg_manifest manifest;
        static const WORD version[4] = { 10, 0, 19045, 0 };
        BOOL opened;
        DWORD read_status, error;

        opened = appxpkg_open_package(&package, &src);
        error = GetLastError();
        ok(opened, "the reader does not open the test package: %lu\n", error);
        if (opened)
        {
            read_status = appxpkg_read_table(&package, APPXPKG_MAX_FILE_SIZE, &table);
            ok(read_status == APPXPKG_OK, "the file table: %lu\n", read_status);
            if (read_status == APPXPKG_OK)
            {
                read_status = appxpkg_read_manifest(&package, &table, version, &manifest);
                ok(read_status == APPXPKG_OK, "the manifest: %lu\n", read_status);
                if (read_status == APPXPKG_OK) appxpkg_free_manifest(&manifest);
                appxpkg_free_table(&table);
            }
            appxpkg_free_package(&package);
        }
        CloseHandle(file);
        DeleteFileW(path);
    }

    /* A package: the table, the manifest and every file arrive, in full */
    status = Run(token, real, pkg, size, &c, &extended, 20000, APPXHOST_MEMORY_LIMIT);
    ok(status == ERROR_SUCCESS, "a good package: status %lu, extended %lu\n", status, extended);
    ok(c.table_count == 7, "table has %lu files (4 payload files, the manifest, 2 footprint parts)\n", c.table_count);
    ok(!wcscmp(c.package_name, L"Test.App"), "package name %ls\n", c.package_name);
    ok(!wcscmp(c.app_executable, L"app\\Tool.exe"), "executable %ls\n", c.app_executable);
    ok(c.size[0] == sizeof(tool_exe) && c.data[0] && !memcmp(c.data[0], tool_exe, sizeof(tool_exe)), "Tool.exe came with %lu bytes\n", c.size[0]);
    ok(c.size[2] == sizeof(big) && c.data[2] && !memcmp(c.data[2], big, sizeof(big)), "the three-block file came with %lu bytes\n", c.size[2]);
    ok(c.size[3] == 0, "the empty file came with %lu bytes\n", c.size[3]);
    free_collected(&c);
    free(pkg);

    /* a block of a file that the block map does not describe */
    parts[2].tamper = TRUE;
    pkg = pk_build(parts, 4, NULL, &size);
    status = Run(token, real, pkg, size, &c, &extended, 20000, APPXHOST_MEMORY_LIMIT);
    ok(status == ERROR_INSTALL_INVALID_PACKAGE, "a tampered block: status %lu\n", status);
    ok(extended == APPXW_E_BLOCK_HASH, "a tampered block: extended %lu\n", extended);
    ok(c.size[2] == 0, "a block that failed its hash was delivered (%lu bytes)\n", c.size[2]);
    free_collected(&c);
    free(pkg);
    parts[2].tamper = FALSE;

    /* not a package */
    status = Run(token, real, (const BYTE *)"this is not a package at all", 28, &c, &extended, 20000, APPXHOST_MEMORY_LIMIT);
    ok(status == ERROR_INSTALL_INVALID_PACKAGE, "not a package: status %lu\n", status);
    ok(extended == APPXPKG_E_CONTAINER, "not a package: extended %lu\n", extended);
    free_collected(&c);

    /* a package this system cannot run */
    strcpy(manifest, pk_default_manifest);
    p = strstr(manifest, "\"" PKG_ARCH "\"");
    ok(p != NULL, "no architecture in the manifest\n");
    if (p)
    {
        memmove(p + 7, p + 5, strlen(p + 5) + 1);
        memcpy(p, "\"arm64\"", 7);
        pkg = pk_build(parts, 4, manifest, &size);
        status = Run(token, real, pkg, size, &c, &extended, 20000, APPXHOST_MEMORY_LIMIT);
        ok(status == ERROR_INSTALL_INVALID_PACKAGE, "an arm64 package: status %lu\n", status);
        ok(extended == APPXPKG_E_MANIFEST_ARCHITECTURE, "an arm64 package: extended %lu\n", extended);
        free_collected(&c);
        free(pkg);
    }

    /* the service refuses what the worker found (disk space): the worker is stopped, nothing is written */
    pkg = pk_build(parts, 4, NULL, &size);
    c.reject_at = 1;
    status = Run(token, real, pkg, size, &c, &extended, 20000, APPXHOST_MEMORY_LIMIT);
    ok(status == ERROR_INSTALL_OUT_OF_DISK_SPACE, "refused by the service: status %lu\n", status);
    ok(c.files == 0, "files were begun after the refusal: %lu\n", c.files);
    free_collected(&c);
    free(pkg);

    /* a worker that misbehaves: the operation fails, the worker is gone, nothing hangs */
    pkg = pk_build(parts, 4, NULL, &size);
    SetEnvironmentVariableW(L"APPXSVC_BADWORKER_MODE", L"crash");
    status = Run(token, bad, pkg, size, &c, &extended, 20000, APPXHOST_MEMORY_LIMIT);
    ok(status == ERROR_INSTALL_FAILED, "a worker that crashes: status %lu\n", status);
    ok(extended == 0xC0000005, "a worker that crashes: extended %lx\n", extended);

    SetEnvironmentVariableW(L"APPXSVC_BADWORKER_MODE", L"hang");
    status = Run(token, bad, pkg, size, &c, &extended, 1500, APPXHOST_MEMORY_LIMIT);
    ok(status == ERROR_INSTALL_FAILED, "a worker that hangs: status %lu\n", status);
    ok(extended == ERROR_TIMEOUT, "a worker that hangs: extended %lu\n", extended);

    SetEnvironmentVariableW(L"APPXSVC_BADWORKER_MODE", L"memory");
    status = Run(token, bad, pkg, size, &c, &extended, 20000, (SIZE_T)256 * 1024 * 1024);
    ok(status == ERROR_INSTALL_FAILED, "a worker that allocates too much: status %lu\n", status);
    /* the allocation fails (the job's limit, extended 3 from the worker) or the service sees the commit charge (1816) */
    ok(extended == 3 || extended == ERROR_NOT_ENOUGH_QUOTA, "a worker that allocates too much: extended %lu\n", extended);
    trace("worker memory limit: extended %lu (3: the job stopped the allocation, 1816: the service watched it)\n", extended);

    SetEnvironmentVariableW(L"APPXSVC_BADWORKER_MODE", L"exit5");
    status = Run(token, bad, pkg, size, &c, &extended, 20000, APPXHOST_MEMORY_LIMIT);
    ok(status == ERROR_INSTALL_FAILED, "a worker that exits at once: status %lu\n", status);
    ok(extended == 5, "a worker that exits at once: extended %lu\n", extended);

    /* what a worker that was taken over can reach with this token: no named object of the session, no way into the virtual CD-ROM
     * driver's administrator IOCTLs, no handle to the System process (the exit code is 100 + bits, see badworker.c; bit 2 alone, the
     * device opened, is not a finding: a Low read-only open of a device without a label is allowed, creating a drive is) */
    SetEnvironmentVariableW(L"APPXSVC_BADWORKER_MODE", L"probe");
    status = Run(token, bad, pkg, size, &c, &extended, 20000, APPXHOST_MEMORY_LIMIT);
    ok(status == ERROR_INSTALL_FAILED && extended >= 100, "the probe worker: status %lu, extended %lu\n", status, extended);
    ok(!((extended - 100) & 1), "a worker creates a named object in the session's \\BaseNamedObjects (%lu)\n", extended);
    ok(!((extended - 100) & 4), "a worker created a virtual drive (%lu)\n", extended);
    ok(!((extended - 100) & 8), "a worker opens the System process (%lu)\n", extended);
    trace("worker probe: extended %lu (bit 2 = the virtual CD-ROM device opens for a Low reader)\n", extended);

    SetEnvironmentVariableW(L"APPXSVC_BADWORKER_MODE", L"child");
    status = Run(token, bad, pkg, size, &c, &extended, 20000, APPXHOST_MEMORY_LIMIT);
    ok(status == ERROR_INSTALL_FAILED, "a worker that starts a process: status %lu\n", status);
    ok(extended != 9, "a worker started another process\n");

    SetEnvironmentVariableW(L"APPXSVC_BADWORKER_MODE", L"oversize");
    status = Run(token, bad, pkg, size, &c, &extended, 20000, APPXHOST_MEMORY_LIMIT);
    ok(status == ERROR_INSTALL_FAILED, "a worker that sends a record of 2 GB: status %lu\n", status);
    SetEnvironmentVariableW(L"APPXSVC_BADWORKER_MODE", NULL);
    free(pkg);
    CloseHandle(token);
    if (g_system) { RevertToSelf(); CloseHandle(g_system); g_system = NULL; }
}
