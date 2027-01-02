/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The boot-time step: a native program that the session manager runs before any other program of the session, before the logon and
 *              before any service. It finishes the renames and removals of an update that was already verified and journaled (the file replacements
 *              that could not be done while the old files ran) and does nothing else: no download, no signature decision, no new trust, no lock
 *              (nothing else of the engine runs yet). The journal is read first without changing anything; when it has nothing of that kind, or
 *              there is no engine directory, the program ends at once and creates nothing. Recovery of every other state is left to the service.
 *              A watchdog thread ends the process when nothing moved for a while, and after a fixed total whatever moves (nu_watch.h), so a boot
 *              cannot hang on it; a large update on a slow disk is not cut off while it gets somewhere. When the work takes more than a few
 *              seconds, one line on the boot screen says why. A transaction that is cut short is finished by a later run (the journal is the
 *              state); after NU_BOOT_ATTEMPTS attempts at it that never finished, this step leaves it to the service (nu_watch.h).
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#define WIN32_NO_STATUS
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <ndk/ntndk.h>
#include <ntstatus.h>
#include "nu_txn.h"
#include "nu_fs_win32.h"
#include "nu_watch.h"

#define NOTICE_SECONDS 5
#define RESULT_FILE   NU_BOOT_RECORD

/* memory for the engine: the process heap (a native program has no C runtime) */
void *malloc(size_t n) { return RtlAllocateHeap(RtlGetProcessHeap(), 0, n ? n : 1); }
void *calloc(size_t a, size_t b)
{
    size_t n;

    if (b && a > (size_t)-1 / b)
        return NULL;
    n = a * b;
    return RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, n != 0 ? n : 1);
}
void *realloc(void *p, size_t n)
{
    if (!p)
        return malloc(n);
    return RtlReAllocateHeap(RtlGetProcessHeap(), 0, p, n ? n : 1);
}
void free(void *p)
{
    if (p)
        RtlFreeHeap(RtlGetProcessHeap(), 0, p);
}

#ifndef NU_BOOTREC_TEST_NOWATCHDOG
static DWORD WINAPI watchdog(LPVOID arg)
{
    nu_watch watch = { 0 };
    LARGE_INTEGER d;
    int v;

    (void)arg;
    d.QuadPart = -10000000;
    do
    {
        NtDelayExecution(FALSE, &d);
        v = nu_watch_second(&watch, nu_fs_win32_progress());
    } while (v == NU_WATCH_GO);
    DbgPrint("NITRO-BOOTREC: %s after %u s, ended\n", v == NU_WATCH_STALLED ? "no progress" : "not done", watch.elapsed);
    NtTerminateProcess(NtCurrentProcess(), STATUS_TIMEOUT);
    return 0;
}
#endif

/* The line on the boot screen. The thread that works prints it, never the watchdog: nothing may stand between that one and the end of the
 * process. */
static LARGE_INTEGER g_work_since;

static void notice_when_late(void)
{
    UNICODE_STRING notice = RTL_CONSTANT_STRING(L"Finishing an update, please wait...\n");
    LARGE_INTEGER now;

    NtQuerySystemTime(&now);
    if (now.QuadPart - g_work_since.QuadPart >= (LONGLONG)NOTICE_SECONDS * 10000000)
    {
        nu_fs_win32_on_progress(NULL);                      /* once */
        NtDisplayString(&notice);
    }
}

/* what this run found, for `nitro-update status` and for whoever looks at the machine: one line in the engine directory, written only after the
 * journal had something to finish or was damaged */
static void write_result(nu_fs *fs, const char *what, int rc, unsigned ms)
{
    char line[160];
    int n = 0;

    if (fs->dir_trusted(fs->ctx, NU_P_ENGINE) != NU_FS_OK)
        return;                                         /* an engine directory that others can write in is not written to */
    n = _snprintf(line, sizeof(line) - 1, "%s rc=%d ms=%u\n", what, rc, ms);
    if (n < 0)
        return;
    fs->remove(fs->ctx, RESULT_FILE);
    if (fs->write_new(fs->ctx, RESULT_FILE, (const uint8_t *)line, (size_t)n) == NU_FS_OK)
    {
        fs->flush(fs->ctx, RESULT_FILE);
        fs->flush_dir(fs->ctx, NU_P_ENGINE);
    }
}

INT __cdecl _main(INT argc, PCHAR argv[], PCHAR envp[], ULONG debug)
{
    HANDLE thread = NULL;
    nu_w32fs *w = NULL;
    nu_fs *fs = NULL;
    nu_txn_env env;
    nu_txn_result res;
    LARGE_INTEGER t0, t1;
    int needed = 0, rc;
    unsigned ms;
    NTSTATUS status;

    (void)argc; (void)argv; (void)envp; (void)debug;
    /* no time bound, no work: the session manager waits for this program, so without its watchdog it must not start anything (the service finishes it later) */
#ifdef NU_BOOTREC_TEST_NOWATCHDOG
    status = STATUS_INSUFFICIENT_RESOURCES;                 /* test build only: the thread cannot be made */
#else
    status = RtlCreateUserThread(NtCurrentProcess(), NULL, FALSE, 0, 0, 0, watchdog, NULL, &thread, NULL);
#endif
    if (!NT_SUCCESS(status) || !thread)
    {
        DbgPrint("NITRO-BOOTREC: no time bound could be set (0x%08lx): nothing done\n", (unsigned long)status);
        return 0;
    }
    NtQuerySystemTime(&t0);
    if (nu_fs_win32_open_nt(L"\\SystemRoot", &w, &fs) != NU_OK)
    {
        DbgPrint("NITRO-BOOTREC: the system directory cannot be opened (0x%08lx)\n", (unsigned long)nu_fs_win32_last_status());
        return 0;
    }
    memset(&env, 0, sizeof(env));
    env.fs = fs;
    rc = nu_txn_boot_pending(&env, &needed);
    if (rc)
    {
        NtQuerySystemTime(&t1);
        ms = (unsigned)((t1.QuadPart - t0.QuadPart) / 10000);
        const char *what = rc == NU_E_FORMAT ? "journal of another format, left alone" :
                           rc == NU_E_STORE ? "a record cannot be read, left alone" : "journal damaged, left alone";

        DbgPrint("NITRO-BOOTREC: %s (%s)\n", what, nu_code_name(rc));
        write_result(fs, what, rc, ms);
        goto out;
    }
    if (!needed)
    {
        nu_boot_settled(fs);
        goto out;                       /* nothing to finish: nothing is written, nothing is created */
    }
    if (nu_boot_attempt(fs))
    {
        DbgPrint("NITRO-BOOTREC: ended %d times before it finished, the pending files are left to the service\n", NU_BOOT_ATTEMPTS);
        goto out;
    }
    g_work_since = t0;
    nu_fs_win32_on_progress(notice_when_late);
#ifdef NU_BOOTREC_TEST_HANG
    for (;;)                            /* test build only: the time bound below must end this */
    {
        LARGE_INTEGER forever;
        forever.QuadPart = -(LONGLONG)100 * 10000000;
        NtDelayExecution(FALSE, &forever);
    }
#endif
    memset(&res, 0, sizeof(res));
    rc = nu_txn_recover(&env, &res);
    NtQuerySystemTime(&t1);
    ms = (unsigned)((t1.QuadPart - t0.QuadPart) / 10000);
    if (rc == NU_OK && res.set_aside)
        DbgPrint("NITRO-BOOTREC: the unfinished update belongs to an earlier installation, or the update program was damaged or removed: set aside\n");
    else if (rc == NU_OK)
        DbgPrint("NITRO-BOOTREC: finished the update in %u ms\n", ms);
    else if (rc == NU_E_PENDING)
        DbgPrint("NITRO-BOOTREC: %u file(s) still in use, left for the service\n", (unsigned)res.npending);
    else
        DbgPrint("NITRO-BOOTREC: recovery stopped: %s '%s'\n", nu_code_name(rc), res.offender);
    write_result(fs, rc == NU_E_FORMAT ? "records of another format, left alone" : rc == NU_OK && res.set_aside ? "set aside, earlier installation" : rc == NU_OK ? "finished" : rc == NU_E_PENDING ? "files in use" : "stopped", rc, ms);
    nu_txn_result_free(&res);
out:
    nu_fs_win32_close(w);
    return 0;
}
