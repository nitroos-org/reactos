/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The update program. Commands:
 *                nitro-update recover   finish or undo what an interrupted update left, once
 *                nitro-update status    the installed release, the hold, the result of the last run of the service
 *                nitro-update check [CHANNEL]     verify what the mirrors offer (the channel of this image when none), say what would change
 *                nitro-update download [CHANNEL]  check, then fetch the changed files into the cache
 *                nitro-update apply [CHANNEL]     check, download, install
 *                nitro-update verify              the installed files against the installed record
 *                nitro-update repair [CHANNEL]    put missing or changed files of the installed release back
 *                nitro-update hold [on|off]       refuse (or allow again) updates; no argument: say which
 *                nitro-update rollback            put the files of the last update back
 *                nitro-update forget-state        put aside a saved state that cannot be read (the rollback floors are then forgotten)
 *              The commands that need a mirror trust the root that was built into this program; a build without one refuses them.
 *                nitro-update /service  the same as an auto-start LocalSystem service: reconciles at boot, in the background, and again on a schedule
 *              Exit codes: 0 clean, 10 files still in use (will be finished by a later run), 11 refused or failed, 12 another engine runs,
 *              13 not a native program on this system, 14 the records are of another format and were left alone,
 *              15 the system volume is not NTFS (updates need it: no command that changes the system does anything there; status, verify and
 *              hold without an argument still answer), 2 usage.
 *              It is a native program on every image: a 32-bit one on a 64-bit system would see (and write into) the redirected system directory,
 *              and refuses to run there.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#define WIN32_NO_STATUS
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <tlhelp32.h>
#include <sddl.h>
#include <aclapi.h>
#include "nu_txn.h"
#include "nu_fs_win32.h"
#include "nu_lock.h"
#include "nu_cmd.h"
#include "nu_core.h"
#include "nu_watch.h"

#ifdef NU_HAVE_PINNED_ROOT
#include "nu_pinned_root.h"
#define PINNED_ROOT_BYTES nu_pinned_root
#define PINNED_ROOT_LEN   sizeof(nu_pinned_root)
#else
#define PINNED_ROOT_BYTES NULL
#define PINNED_ROOT_LEN   0
#endif

#ifndef NU_IMAGE_SEQ
#define NU_IMAGE_SEQ      0             /* a build without a root states no release number: it cannot reach a mirror */
#endif
#ifndef NU_IMAGE_CHANNEL
#define NU_IMAGE_CHANNEL  "stable"
#endif
#ifndef NU_IMAGE_TIME
#define NU_IMAGE_TIME     0             /* a build without a root states no build time */
#endif

#define SVC_NAME   L"NitroUpdate"
#define REG_KEY    L"SOFTWARE\\Nitro\\Update"

enum { EX_CLEAN = 0, EX_PENDING = 10, EX_FAILED = 11, EX_BUSY = 12, EX_NOT_NATIVE = 13, EX_FORMAT = 14, EX_USAGE = 2 };

typedef struct recon
{
    int      exit_code;
    int      rc;            /* nu_code */
    int      state;         /* nu_txn_state of what was found */
    DWORD    ms;
    DWORD    pending;       /* files still in use */
    DWORD    userprocs;     /* programs of a user account (not the system, local service, network service) that ran when recovery started */
} recon;

static void say(const char *fmt, ...)
{
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    buf[sizeof(buf) - 2] = 0;
    va_end(ap);
    OutputDebugStringA("NITRO-UPDATE: ");
    OutputDebugStringA(buf);
    OutputDebugStringA("\n");
    printf("%s\n", buf);
}

static void cmd_say(void *ctx, const char *line)
{
    (void)ctx;
    say("%s", line);
}

static int running_in_wow64(void)
{
    BOOL w = FALSE;
    return IsWow64Process(GetCurrentProcess(), &w) && w;
}

/* How many programs of a user account run: the recovery of an update that waits for files in use is meant to finish before any can. The count is
 * recorded with every run, so a machine shows whether that held at the last boot. Unreadable processes count as user programs (the stricter reading). */
static WCHAR g_userprog_names[160];

static DWORD count_user_programs(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe;
    DWORD n = 0;
    static const char *const ok[] = { "S-1-5-18", "S-1-5-19", "S-1-5-20", NULL };

    if (snap == INVALID_HANDLE_VALUE)
        return (DWORD)-1;
    pe.dwSize = sizeof(pe);
    for (BOOL more = Process32FirstW(snap, &pe); more; more = Process32NextW(snap, &pe))
    {
        HANDLE p, tok = NULL;
        BYTE buf[256];
        DWORD len = 0;
        int system = 0;

        if (!pe.th32ProcessID)
            continue;                                   /* the idle process */
        p = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pe.th32ProcessID);
        if (!p)
        {
            if (pe.th32ProcessID != 4)                  /* the system process cannot be opened: it is the system */
            {
                if (wcslen(g_userprog_names) + wcslen(pe.szExeFile) + 4 < 160)
                {
                    wcscat(g_userprog_names, pe.szExeFile);
                    wcscat(g_userprog_names, L"? ");
                }
                n++;
            }
            continue;
        }
        if (OpenProcessToken(p, TOKEN_QUERY, &tok) && GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &len))
        {
            PSID sid = ((TOKEN_USER *)buf)->User.Sid;
            for (int i = 0; ok[i] && !system; i++)
            {
                PSID t = NULL;
                if (ConvertStringSidToSidA(ok[i], &t))
                {
                    system = EqualSid(sid, t);
                    LocalFree(t);
                }
            }
        }
        if (!system)
        {
            if (wcslen(g_userprog_names) + wcslen(pe.szExeFile) + 2 < 160)
            {
                wcscat(g_userprog_names, pe.szExeFile);
                wcscat(g_userprog_names, L" ");
            }
            n++;
        }
        if (tok) CloseHandle(tok);
        CloseHandle(p);
    }
    CloseHandle(snap);
    return n;
}

/* The record key. It is created with its own descriptor (the system and the administrators full access, everyone else read), never by inheritance,
 * and a key that already exists is used only when the system or the administrators own it: a key that somebody else made first is not written. */
static int sid_is(PSID sid, const char *text)
{
    PSID t = NULL;
    int eq = 0;

    if (ConvertStringSidToSidA(text, &t))
    {
        eq = EqualSid(sid, t);
        LocalFree(t);
    }
    return eq;
}

/* One component of the path to the record key. It is created with the explicit list when it is not there; one that exists is used only when the system
 * or the administrators own it and it is not a registry link (it is opened as the link itself, never through it). The parent handle is closed. */
static int open_component(HKEY parent, const WCHAR *name, HKEY *out)
{
    SECURITY_ATTRIBUTES sa;
    DWORD disp = 0, type = 0, sz = 0;
    PSECURITY_DESCRIPTOR sd = NULL;
    PSID owner = NULL;
    HKEY k = NULL;
    int ok = 0;

    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    sa.lpSecurityDescriptor = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)(A;CI;KR;;;BU)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
        goto out;
    if (RegCreateKeyExW(parent, name, 0, NULL, REG_OPTION_OPEN_LINK, KEY_READ | KEY_WRITE | READ_CONTROL, &sa, &k, &disp) != ERROR_SUCCESS)
        goto out;
    if (disp != REG_CREATED_NEW_KEY)
    {
        if (RegQueryValueExW(k, L"SymbolicLinkValue", NULL, &type, NULL, &sz) == ERROR_SUCCESS)
        {
            say("a part of the path to the record key is a registry link: not written");
            goto out;
        }
        if (GetSecurityInfo(k, SE_REGISTRY_KEY, OWNER_SECURITY_INFORMATION, &owner, NULL, NULL, NULL, &sd) != ERROR_SUCCESS ||
            !owner || (!sid_is(owner, "S-1-5-18") && !sid_is(owner, "S-1-5-32-544")))
        {
            say("a part of the path to the record key is not owned by the system or the administrators: not written");
            goto out;
        }
    }
    *out = k;
    k = NULL;
    ok = 1;
out:
    if (sd) LocalFree(sd);
    if (sa.lpSecurityDescriptor) LocalFree(sa.lpSecurityDescriptor);
    if (k) RegCloseKey(k);
    if (parent != HKEY_LOCAL_MACHINE) RegCloseKey(parent);
    return ok;
}

static int open_record_key(HKEY *k)
{
    HKEY soft = NULL, nitro = NULL;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE", 0, KEY_READ, &soft) != ERROR_SUCCESS)
        return 0;
    if (!open_component(soft, L"Nitro", &nitro))
        return 0;
    return open_component(nitro, L"Update", k);
}

/* what the last run found, for `status` and for whoever looks at the machine afterwards (the harness waits for it) */
static void record_run(const recon *r)
{
    HKEY k;
    DWORD runs = 0, sz = sizeof(runs), v;
    FILETIME ft;

    if (!open_record_key(&k))
        return;
    RegQueryValueExW(k, L"Runs", NULL, NULL, (LPBYTE)&runs, &sz);
    runs++;
    GetSystemTimeAsFileTime(&ft);
    RegSetValueExW(k, L"Runs", 0, REG_DWORD, (const BYTE *)&runs, sizeof(runs));
    v = (DWORD)r->rc; RegSetValueExW(k, L"LastResult", 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
    v = (DWORD)r->state; RegSetValueExW(k, L"LastState", 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
    v = (DWORD)r->exit_code; RegSetValueExW(k, L"LastExit", 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
    v = r->ms; RegSetValueExW(k, L"LastMs", 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
    v = r->pending; RegSetValueExW(k, L"Pending", 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
    v = r->userprocs; RegSetValueExW(k, L"UserPrograms", 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
    RegSetValueExW(k, L"UserProgramNames", 0, REG_SZ, (const BYTE *)g_userprog_names, (DWORD)((wcslen(g_userprog_names) + 1) * sizeof(WCHAR)));
    if (r->exit_code == EX_PENDING)
    {
        FILETIME old;
        DWORD osz = sizeof(old);
        if (RegQueryValueExW(k, L"PendingSince", NULL, NULL, (LPBYTE)&old, &osz) != ERROR_SUCCESS)
            RegSetValueExW(k, L"PendingSince", 0, REG_BINARY, (const BYTE *)&ft, sizeof(ft));      /* first run that found it: kept until it is clean */
    }
    else if (r->exit_code == EX_CLEAN)
        RegDeleteValueW(k, L"PendingSince");
    RegSetValueExW(k, L"LastRun", 0, REG_BINARY, (const BYTE *)&ft, sizeof(ft));
    RegCloseKey(k);
}

/* One reconciliation: under the machine lock, run recovery on the system directory. A system that never had an update has no engine directory:
 * nothing is created and nothing is written then. */
static void reconcile(DWORD lock_wait_ms, int asked, recon *r)
{
    WCHAR sys[MAX_PATH];
    nu_lock *lock = NULL;
    nu_w32fs *w = NULL;
    nu_fs *fs = NULL;
    nu_txn_env env;
    nu_txn_result res;
    DWORD t0 = GetTickCount();
    int lk, rc;

    memset(r, 0, sizeof(*r));
    r->exit_code = EX_FAILED;
    r->rc = -1;
    g_userprog_names[0] = 0;
    r->userprocs = count_user_programs();
    if (!GetSystemWindowsDirectoryW(sys, MAX_PATH))
    {
        say("recovery: no system directory");
        goto out;
    }
    rc = nu_fs_win32_open(sys, &w, &fs);
    if (rc)
    {
        r->rc = rc;
        say("recovery: the system directory cannot be opened (%s)", nu_code_name(rc));
        goto out;
    }
    lk = nu_lock_acquire(w, &lock, lock_wait_ms, 0);
    if (lk == NU_LOCK_NONE)
    {
        r->exit_code = EX_CLEAN;
        r->rc = NU_OK;
        say("recovery: no engine directory, nothing to do");
        goto out;
    }
    if (lk != NU_LOCK_OK)
    {
        r->exit_code = lk == NU_LOCK_BUSY ? EX_BUSY : EX_FAILED;
        say("recovery: the engine lock %s", lk == NU_LOCK_BUSY ? "is held by another run" : "cannot be taken (the engine directory is not trusted or not readable)");
        goto out;
    }
    memset(&env, 0, sizeof(env));
    env.fs = fs;
    memset(&res, 0, sizeof(res));
    /* asked for by the user: the step before the logon gets its attempts again (not beside records of another format, which are left alone) */
    if (asked && nu_txn_format_check(fs) == NU_OK && nu_txn_forget_boot_attempts(&env) != NU_OK)
        say("recovery: system32\\nitro\\bootrec.last cannot be removed (status 0x%08lx)", (unsigned long)nu_fs_win32_last_status());
    rc = nu_txn_recover(&env, &res);
    r->rc = rc;
    r->state = res.state;
    if (rc == NU_OK)
    {
        r->exit_code = EX_CLEAN;
        if (res.set_aside)
            say("recovery: an unfinished update was set aside, nothing more of it is written: it belongs to an earlier installation, "
                "or the update program was damaged or removed");
        say("recovery: clean (found state %d)", res.state);
    }
    else if (rc == NU_E_PENDING)
    {
        r->exit_code = EX_PENDING;
        r->pending = (DWORD)res.npending;
        char step[NU_BOOT_STEP_TEXT];

        if (nu_cmd_boot_step(step, sizeof(step)) == NU_BOOT_STEP_OK)
            say("recovery: %u file(s) in use, will be finished by a later run%s", (unsigned)res.npending, asked ? "; restart the computer" : "");
        else
            say("recovery: %u file(s) in use, a restart does not finish them; %s", (unsigned)res.npending, step);
    }
    else if (rc == NU_E_FORMAT)
    {
        r->exit_code = EX_FORMAT;
        say("recovery: " NU_FORMAT_TEXT);
    }
    else
        say("recovery: %s '%s' (status 0x%08lx)", nu_code_name(rc), rc == NU_E_JOURNAL ? NU_P_JOURNAL : res.offender,
            (unsigned long)nu_fs_win32_last_status());
    nu_txn_result_free(&res);
out:
    nu_lock_release(lock);
    nu_fs_win32_close(w);
    r->ms = GetTickCount() - t0;
}

static int cmd_status(void)
{
    WCHAR sys[MAX_PATH];
    nu_w32fs *w = NULL;
    nu_fs *fs = NULL;
    nu_txn_env env;
    int64_t seq = 0;
    int held = 0, rc, other;
    HKEY k;

    if (!GetSystemWindowsDirectoryW(sys, MAX_PATH) || nu_fs_win32_open(sys, &w, &fs))
    {
        say("status: the system directory cannot be opened");
        return EX_FAILED;
    }
    memset(&env, 0, sizeof(env));
    env.fs = fs;
    other = nu_txn_format_check(fs);
    if (other)
        say(NU_FORMAT_TEXT);
    rc = nu_txn_installed_seq(&env, &seq);
    if (rc)
        say("installed release: unreadable (%s)", nu_code_name(rc));
    else
        say("installed release: %lld%s", (long long)seq, seq ? "" : " (none)");
    if (NU_IMAGE_SEQ)
        say("release of this system: %lld (nothing older is installed)", (long long)NU_IMAGE_SEQ);
    if (NU_IMAGE_SEQ)
        say("update channel of this system: %s", NU_IMAGE_CHANNEL);
    rc = nu_hold_get(&env, &held);
    say("hold: %s", rc ? nu_code_name(rc) : held ? "set" : "not set");
    if (PINNED_ROOT_LEN)
    {
        uint8_t d[32];
        char hex[65];

        nu_sha256_buf(PINNED_ROOT_BYTES, PINNED_ROOT_LEN, d);
        nu_hex(d, 32, hex);
        say("pinned root: sha256 %s", hex);
    }
    else
        say("pinned root: none (this build cannot reach a mirror)");
    char step[NU_BOOT_STEP_TEXT];

    if (nu_cmd_boot_step(step, sizeof(step)) != NU_BOOT_STEP_OK)
        say("boot step (before the logon): apply, repair and rollback are refused; %s", step);
    else
    {
        uint8_t *d = NULL;
        size_t n = 0;

        if (fs->read(fs->ctx, NU_P_ENGINE "/bootrec.last", &d, &n, 512) == NU_FS_OK)
        {
            char line[520];
            size_t m = n < sizeof(line) - 1 ? n : sizeof(line) - 1;
            memcpy(line, d, m);
            while (m && (line[m - 1] == '\n' || line[m - 1] == '\r'))
                m--;
            line[m] = 0;
            unsigned ended = nu_boot_record_count(d, n, NULL);

            if (ended >= NU_BOOT_ATTEMPTS)
                say("boot step (before the logon): was ended %u times before it finished and now leaves this update alone; pending files wait. "
                    "To let it try again: run nitro-update recover in a command prompt run as administrator, then restart the computer", ended);
            else if (ended)
                say("boot step (before the logon): was ended before it finished (%u time(s) in a row)", ended);
            else
                say("boot step (before the logon), last time it had work: %s", line);
            free(d);
        }
        else
            say("boot step (before the logon): had no work at the last boot, or has not run");
    }
    nu_fs_win32_close(w);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS)
    {
        DWORD runs = 0, res = 0, ms = 0, sz = sizeof(DWORD);
        RegQueryValueExW(k, L"Runs", NULL, NULL, (LPBYTE)&runs, &sz); sz = sizeof(DWORD);
        RegQueryValueExW(k, L"LastExit", NULL, NULL, (LPBYTE)&res, &sz); sz = sizeof(DWORD);
        RegQueryValueExW(k, L"LastMs", NULL, NULL, (LPBYTE)&ms, &sz);
        DWORD pend = 0, up = 0;
        FILETIME since, now;
        DWORD ssz = sizeof(since);
        say("last run of the service: run %lu, exit %lu, %lu ms", (unsigned long)runs, (unsigned long)res, (unsigned long)ms);
        sz = sizeof(DWORD);
        RegQueryValueExW(k, L"UserPrograms", NULL, NULL, (LPBYTE)&up, &sz); sz = sizeof(DWORD);
        say("user programs running when it started: %lu", (unsigned long)up);
        RegQueryValueExW(k, L"Pending", NULL, NULL, (LPBYTE)&pend, &sz);
        if (RegQueryValueExW(k, L"PendingSince", NULL, NULL, (LPBYTE)&since, &ssz) == ERROR_SUCCESS)
        {
            ULARGE_INTEGER a, b;
            GetSystemTimeAsFileTime(&now);
            a.LowPart = since.dwLowDateTime; a.HighPart = since.dwHighDateTime;
            b.LowPart = now.dwLowDateTime; b.HighPart = now.dwHighDateTime;
            say("%lu file(s) in use, waiting for %llu minute(s). Close the programs that run them, run nitro-update recover in a command prompt run as administrator, and restart the computer",
                (unsigned long)pend, (unsigned long long)((b.QuadPart - a.QuadPart) / 600000000ULL));
        }
        RegCloseKey(k);
    }
    else
        say("last run of the service: none");
    return other ? EX_FORMAT : EX_CLEAN;
}

/* ---- the service ---- */
static SERVICE_STATUS_HANDLE g_hStatus;
static SERVICE_STATUS g_Status;
static HANDLE g_stop;

#define RETRY_MIN_MS   (30u * 1000u)            /* files in use or another run: look again soon, then less often */
#define RETRY_MAX_MS   (30u * 60u * 1000u)
#define IDLE_MS        (6u * 60u * 60u * 1000u) /* nothing left to do: look again every six hours */

static recon g_first;
static HANDLE g_ckpt_stop;

/* during a long first recovery the service manager is told, every few seconds, that the start still makes progress */
static DWORD WINAPI checkpointer(LPVOID arg)
{
    (void)arg;
    while (WaitForSingleObject(g_ckpt_stop, 5000) == WAIT_TIMEOUT)
    {
        g_Status.dwCheckPoint++;
        SetServiceStatus(g_hStatus, &g_Status);
    }
    return 0;
}                           /* what the run at the start of the service found */

static DWORD WINAPI worker(LPVOID arg)
{
    DWORD retry = RETRY_MIN_MS;
    (void)arg;

    for (int first = 1;; first = 0)
    {
        recon r;
        DWORD wait;

        if (first)
            r = g_first;                        /* done before the service reported that it runs */
        else
        {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);   /* background work */
            reconcile(60 * 1000, 0, &r);
            record_run(&r);
        }
        if (r.exit_code == EX_CLEAN)
        {
            wait = IDLE_MS;
            retry = RETRY_MIN_MS;
        }
        else
        {
            wait = retry;
            retry = retry * 2 > RETRY_MAX_MS ? RETRY_MAX_MS : retry * 2;
        }
        if (WaitForSingleObject(g_stop, wait) == WAIT_OBJECT_0)
            return 0;
    }
}

static VOID WINAPI ServiceHandler(DWORD Control)
{
    if (Control == SERVICE_CONTROL_STOP || Control == SERVICE_CONTROL_SHUTDOWN)
    {
        g_Status.dwCurrentState = SERVICE_STOP_PENDING;
        g_Status.dwWaitHint = 10000;
        SetServiceStatus(g_hStatus, &g_Status);
        SetEvent(g_stop);
        return;
    }
    SetServiceStatus(g_hStatus, &g_Status);
}

static VOID WINAPI ServiceMain(DWORD argc, LPWSTR *argv)
{
    HANDLE t;

    (void)argc; (void)argv;
    g_Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_Status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    g_hStatus = RegisterServiceCtrlHandlerW(SVC_NAME, ServiceHandler);
    if (!g_hStatus)
        return;
    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    /* The first reconciliation is done before the service says it runs: the service manager starts the automatic services before the logon
     * begins, so files that an update could not replace while the old ones ran are finished before a program of a user can hold them. It is
     * bounded: a busy lock gives up after ten seconds, and a clean system answers in milliseconds. */
    g_Status.dwCurrentState = SERVICE_START_PENDING;
    g_Status.dwWaitHint = 30000;
    g_Status.dwCheckPoint = 1;
    SetServiceStatus(g_hStatus, &g_Status);
    g_ckpt_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    t = g_ckpt_stop ? CreateThread(NULL, 0, checkpointer, NULL, 0, NULL) : NULL;
    reconcile(10 * 1000, 0, &g_first);
    record_run(&g_first);
    if (t)
    {
        SetEvent(g_ckpt_stop);
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
    }
    if (g_ckpt_stop)
        CloseHandle(g_ckpt_stop);
    g_Status.dwCurrentState = SERVICE_RUNNING;
    g_Status.dwWaitHint = 0;
    g_Status.dwCheckPoint = 0;
    SetServiceStatus(g_hStatus, &g_Status);
    t = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    if (t)
    {
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
    }
    g_Status.dwCurrentState = SERVICE_STOPPED;
    g_Status.dwControlsAccepted = 0;
    SetServiceStatus(g_hStatus, &g_Status);
}

int wmain(int argc, WCHAR **argv)
{
    SERVICE_TABLE_ENTRYW Table[] = { { (LPWSTR)SVC_NAME, ServiceMain }, { NULL, NULL } };
    recon r;

    if (running_in_wow64())
    {
        say("refused: this is a 32-bit program on a 64-bit system; it would see the redirected system directory");
        return EX_NOT_NATIVE;
    }
    if (argc == 2 && !_wcsicmp(argv[1], L"/service"))
        return StartServiceCtrlDispatcherW(Table) ? 0 : EX_FAILED;
    if (argc == 2 && !_wcsicmp(argv[1], L"recover"))
    {
        nu_cmd_cfg cfg;
        int ec;

        memset(&cfg, 0, sizeof(cfg));
        cfg.say = cmd_say;
        if ((ec = nu_cmd_need_ntfs(&cfg)))
            return ec;
        reconcile(0, 1, &r);
        return r.exit_code;
    }
    if (argc == 2 && !_wcsicmp(argv[1], L"status"))
        return cmd_status();
    if (argc >= 2)
    {
        nu_cmd_cfg cfg;
        char channel[64];

        memset(&cfg, 0, sizeof(cfg));
        cfg.root = PINNED_ROOT_BYTES;
        cfg.root_len = PINNED_ROOT_LEN;
        cfg.image_seq = NU_IMAGE_SEQ;
        cfg.channel = NU_IMAGE_CHANNEL;
        cfg.image_time = NU_IMAGE_TIME;
        cfg.lock_wait_ms = 10 * 1000;
        cfg.say = cmd_say;
        channel[0] = 0;
        if (argc == 3 && WideCharToMultiByte(CP_ACP, 0, argv[2], -1, channel, sizeof(channel), NULL, NULL) <= 0)
        {
            say("refused: that is not a channel name");
            return NU_CMD_FAILED;
        }
        if (argc <= 3 && !_wcsicmp(argv[1], L"check"))
            return nu_cmd_check(&cfg, channel[0] ? channel : NULL);
        if (argc <= 3 && !_wcsicmp(argv[1], L"download"))
            return nu_cmd_download(&cfg, channel[0] ? channel : NULL);
        if (argc <= 3 && !_wcsicmp(argv[1], L"apply"))
            return nu_cmd_apply(&cfg, channel[0] ? channel : NULL);
        if (argc <= 3 && !_wcsicmp(argv[1], L"repair"))
            return nu_cmd_repair(&cfg, channel[0] ? channel : NULL);
        if (argc == 2 && !_wcsicmp(argv[1], L"verify"))
            return nu_cmd_verify(&cfg);
        if (argc == 2 && !_wcsicmp(argv[1], L"rollback"))
            return nu_cmd_rollback(&cfg);
        if (argc == 2 && !_wcsicmp(argv[1], L"forget-state"))
            return nu_cmd_forget_state(&cfg);
        if (argc == 2 && !_wcsicmp(argv[1], L"hold"))
            return nu_cmd_hold(&cfg, -1);
        if (argc == 3 && !_wcsicmp(argv[1], L"hold") && !_wcsicmp(argv[2], L"on"))
            return nu_cmd_hold(&cfg, 1);
        if (argc == 3 && !_wcsicmp(argv[1], L"hold") && !_wcsicmp(argv[2], L"off"))
            return nu_cmd_hold(&cfg, 0);
    }
    fprintf(stderr, "usage: nitro-update recover | status | check|download|apply|repair [CHANNEL] | verify | rollback | forget-state | hold [on|off] | /service\n");
    return EX_USAGE;
}
