/*
 * PROJECT:     ReactOS test tools
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test driver of the update commands against a lab mirror. It runs the commands of the update program (the same functions, base/system/
 *              nitro-update/nu_cmd.c) with a root file from its command line and the key ids of TEST material, which is the only thing that lets
 *              the engine use a plain http mirror. It can also stop the machine's work at a chosen point (a stand-in for a power cut that the lab
 *              host completes by ending the virtual machine) and print what the machine looks like afterwards.
 *
 *   nitroupdate_mirror [-r ROOTFILE] [-i IDSFILE] [-n NOW] [-S SEQ] [-w WAITMS] [-c cache:N|jrn:N|time:MS] [-d DELAYMS] [-u DELAYUS] [-k] [-A fill:KB|jump:SECS] [-o FILE] COMMAND [CHANNEL]
 *   -S SEQ: the release number of the image the engine is part of (the installed program has it built in)
 *   -o FILE: (system root relative) keeps the file open without share-delete while the command runs: a program that has the file in use
 *   -k: at the cut point end the program (TerminateProcess) instead of stopping it for a power cut
 *   -A ACTION: at the cut point (-c) do ACTION and let the command go on: fill:KB fills the system volume until KB kilobytes are free, jump:SECS moves
 *   the system clock by SECS seconds (negative goes back)
 *   COMMAND: check download apply repair verify rollback forget-state hold-set hold-clear hold-status show, and for the lab: fill KB (fill the system
 *   volume until KB kilobytes are free), unfill (delete that file), clock SECS (move the system clock by SECS seconds), free (print the free space)
 *
 * TEST TOOL: it is installed with the rostests only and is never part of an image that is published. The installed update program passes no test
 * ids, so it never uses plain http. Output: the lines of the command, then "EXIT n".
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include "nu_core.h"
#include "nu_txn.h"
#include "nu_cmd.h"

static void mark(const char *fmt, ...)
{
    char buf[1200];
    va_list ap;
    static HANDLE com = INVALID_HANDLE_VALUE;
    static int tried;
    DWORD w;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (!tried)
    {
        tried = 1;
        com = CreateFileW(L"\\\\.\\COM2", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    }
    if (com != INVALID_HANDLE_VALUE)
    {
        WriteFile(com, buf, (DWORD)strlen(buf), &w, NULL);
        WriteFile(com, "\r\n", 2, &w, NULL);
    }
    printf("%s\n", buf);
    fflush(stdout);
}

static void say_line(void *ctx, const char *line)
{
    (void)ctx;
    mark("  %s", line);                                /* stdout and the second serial port: a full volume cannot swallow the answer */
}

static uint8_t *slurp(const char *path, size_t *len, size_t cap)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD n, got = 0;
    uint8_t *b;

    if (h == INVALID_HANDLE_VALUE)
        return NULL;
    n = GetFileSize(h, NULL);
    if (n == INVALID_FILE_SIZE || n > cap)
    {
        CloseHandle(h);
        return NULL;
    }
    b = malloc(n + 1);
    if (b && ReadFile(h, b, n, &got, NULL) && got == n)
    {
        b[n] = 0;
        *len = n;
    }
    else
    {
        free(b);
        b = NULL;
    }
    CloseHandle(h);
    return b;
}

static char g_win[MAX_PATH];

static void path_in_windir(char *out, const char *rel)
{
    snprintf(out, MAX_PATH + 64, "%s\\%s", g_win, rel);
}

/* ---- the stand-in for a power cut: a thread watches the engine directory and, when the chosen point is reached, stops the main thread for good */
static HANDLE g_main;
static char g_cut_kind[8];
static long g_cut_n;
static DWORD g_cut_delay;
static DWORD g_cut_us;                                  /* a busy wait in microseconds after the cut point (a clock tick is too coarse for a run of renames) */
static int g_cut_kill;
static char g_act[8];                                   /* -A: what to do at the cut point instead of stopping: "fill" or "jump" */
static long long g_act_n;
static char g_hold[260];                                /* -o: a file to keep open while the command runs (system root relative) */

static long count_files(const char *dir)
{
    char pat[MAX_PATH + 80], sub[MAX_PATH + 80];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    long n = 0;

    snprintf(pat, sizeof(pat), "%s\\*", dir);
    h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, ".."))
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            snprintf(sub, sizeof(sub), "%s\\%s", dir, fd.cFileName);
            n += count_files(sub);
        }
        else
            n++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return n;
}

static long journal_records(void)
{
    char p[MAX_PATH + 80];
    size_t n = 0;
    uint8_t *d;
    long r = 0;

    path_in_windir(p, "system32\\nitro\\journal");
    d = slurp(p, &n, 8u << 20);
    if (!d)
        return 0;
    for (const char *q = (const char *)d; (q = strstr(q, "\"k\":\"")) != NULL; q += 5)
        r++;
    free(d);
    return r;
}

/* ---- lab actions: a full system volume and a clock that jumps */
static void fill_path(char *out)
{
    snprintf(out, MAX_PATH + 64, "%c:\\nu-lab-fill.tmp", g_win[0]);
}

static unsigned long long free_bytes(void)
{
    ULARGE_INTEGER fb, tb, tf;
    char root[8];

    snprintf(root, sizeof(root), "%c:\\", g_win[0]);
    if (!GetDiskFreeSpaceExA(root, &fb, &tb, &tf))
        return 0;
    return fb.QuadPart;
}

static void do_unfill(void)
{
    char p[MAX_PATH + 64];

    fill_path(p);
    printf("UNFILL %s\n", DeleteFileA(p) ? "deleted" : "no file");
    printf("FREE %llu bytes\n", free_bytes());
    fflush(stdout);
}

static int do_fill(long keep_kb)
{
    char p[MAX_PATH + 64];
    unsigned long long want, have = free_bytes(), keep = (unsigned long long)keep_kb * 1024;
    HANDLE h;
    LARGE_INTEGER pos;
    static char zero[1 << 20];
    DWORD w;

    if (have <= keep)
    {
        printf("FILL nothing to do, %llu bytes free already\n", have);
        return 0;
    }
    want = have - keep;
    fill_path(p);
    h = CreateFileA(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        printf("FILL cannot create %s (%lu)\n", p, GetLastError());
        return 1;
    }
    pos.QuadPart = (LONGLONG)want;
    if (SetFilePointerEx(h, pos, NULL, FILE_BEGIN))
        SetEndOfFile(h);
    /* the file system may not have allocated anything for the end of file: write the bytes then */
    if (free_bytes() > keep + (64ull << 20))
    {
        unsigned long long done = 0;

        pos.QuadPart = 0;
        SetFilePointerEx(h, pos, NULL, FILE_BEGIN);
        while (done < want)
        {
            DWORD n = want - done > sizeof(zero) ? (DWORD)sizeof(zero) : (DWORD)(want - done);

            if (!WriteFile(h, zero, n, &w, NULL) || w != n)
                break;
            done += n;
        }
    }
    CloseHandle(h);
    printf("FILL wanted %llu bytes free, now %llu\n", keep, free_bytes());
    fflush(stdout);
    return 0;
}

static int do_jump(long long secs)
{
    HANDLE tok;
    TOKEN_PRIVILEGES tp;
    FILETIME ft;
    ULARGE_INTEGER u;
    SYSTEMTIME st, before;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
    {
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        if (LookupPrivilegeValueA(NULL, "SeSystemtimePrivilege", &tp.Privileges[0].Luid))
            AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
        CloseHandle(tok);
    }
    GetSystemTime(&before);
    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    u.QuadPart = (ULONGLONG)((LONGLONG)u.QuadPart + secs * 10000000LL);
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    FileTimeToSystemTime(&ft, &st);
    if (!SetSystemTime(&st))
    {
        printf("CLOCK jump %lld failed (%lu)\n", secs, GetLastError());
        return 1;
    }
    printf("CLOCK jumped %lld s: %04u-%02u-%02uT%02u:%02u:%02uZ -> %04u-%02u-%02uT%02u:%02u:%02uZ\n", secs, before.wYear, before.wMonth, before.wDay,
           before.wHour, before.wMinute, before.wSecond, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    fflush(stdout);
    return 0;
}

static DWORD WINAPI cut_thread(void *arg)
{
    char cache[MAX_PATH + 80];
    long have;

    (void)arg;
    path_in_windir(cache, "system32\\nitro\\cache");
    if (!strcmp(g_cut_kind, "time"))
    {
        Sleep((DWORD)g_cut_n);                          /* inside whatever the command is doing after this many milliseconds */
        have = g_cut_n;
    }
    else
    {
        char jp[MAX_PATH + 80];
        WIN32_FILE_ATTRIBUTE_DATA fa;
        long base = 0, prev = 0;

        path_in_windir(jp, "system32\\nitro\\journal");
        /* jrn:N counts the records a command adds: the journal may hold records of an earlier transaction when the command starts (and a new
         * transaction may start a fresh journal, which shows as a smaller size) */
        if (!strcmp(g_cut_kind, "jrn") && GetFileAttributesExA(jp, GetFileExInfoStandard, &fa))
            base = prev = (long)(fa.nFileSizeLow / 4096);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        for (;;)
        {
            if (!strcmp(g_cut_kind, "cache"))
            {
                have = count_files(cache);
                Sleep(1);
            }
            else
            {
                /* every record of the journal is one block of 4096 bytes: the size says how many there are, and asking for it takes microseconds */
                have = GetFileAttributesExA(jp, GetFileExInfoStandard, &fa) ? (long)(fa.nFileSizeLow / 4096) : 0;
                if (have < prev)
                    base = 0;
                prev = have;
                have -= base;
                Sleep(0);
            }
            if (have >= g_cut_n)
                break;
        }
    }
    if (g_cut_delay)
        Sleep(g_cut_delay);
    if (g_cut_us)
    {
        LARGE_INTEGER f, t0, t1;

        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        do
            QueryPerformanceCounter(&t1);
        while ((t1.QuadPart - t0.QuadPart) * 1000000 / f.QuadPart < (long long)g_cut_us);
    }
    if (g_act[0])
    {
        printf("NUACT %s %s=%ld (cache files %ld, journal records %ld)\n", g_act, g_cut_kind, have, count_files(cache), journal_records());
        SuspendThread(g_main);                          /* the command stands still while the volume is filled or the clock is moved */
        if (!strcmp(g_act, "fill"))
            do_fill((long)g_act_n);
        else
            do_jump(g_act_n);
        ResumeThread(g_main);
        return 0;
    }
    if (g_cut_kill)
    {
        /* the program ends at once, the machine goes on: the state of a crashed run, with no restart of the machine in between */
        printf("NUKILLED %s=%ld (cache files %ld, journal records %ld)\n", g_cut_kind, have, count_files(cache), journal_records());
        fflush(stdout);
        TerminateProcess(GetCurrentProcess(), 99);
    }
    SuspendThread(g_main);
    mark("NUCUT-STALLED %s=%ld (cache files %ld, journal records %ld)", g_cut_kind, have, count_files(cache), journal_records());
    Sleep(INFINITE);
    return 0;
}

/* ---- what the machine looks like */
static void print_file_head(const char *label, const char *rel, size_t cap)
{
    char p[MAX_PATH + 80], line[400];
    size_t n = 0;
    uint8_t *d;

    path_in_windir(p, rel);
    d = slurp(p, &n, 64u << 20);
    if (!d)
    {
        printf("SHOW %s: absent\n", label);
        return;
    }
    {
        uint8_t h[32];
        char hex[65];
        size_t m = n < cap ? n : cap;

        nu_sha256_buf(d, n, h);
        nu_hex(h, 32, hex);
        memcpy(line, d, m < sizeof(line) - 1 ? m : sizeof(line) - 1);
        line[m < sizeof(line) - 1 ? m : sizeof(line) - 1] = 0;
        for (char *c = line; *c; c++)
            if (*c == '\r' || *c == '\n')
                *c = ' ';
        printf("SHOW %s: %lu bytes sha256 %s | %s\n", label, (unsigned long)n, hex, line);
    }
    free(d);
}

static void print_tail_line(const char *label, const char *rel)
{
    char p[MAX_PATH + 80];
    size_t n = 0;
    uint8_t *d;
    const char *e, *s;
    char line[300];
    size_t len;

    path_in_windir(p, rel);
    d = slurp(p, &n, 8u << 20);
    if (!d)
    {
        printf("SHOW %s: absent\n", label);
        return;
    }
    e = (const char *)d + n;
    while (e > (const char *)d && (e[-1] == '\n' || e[-1] == '\r'))
        e--;
    s = e;
    while (s > (const char *)d && s[-1] != '\n')
        s--;
    len = (size_t)(e - s) < sizeof(line) - 1 ? (size_t)(e - s) : sizeof(line) - 1;
    memcpy(line, s, len);
    line[len] = 0;
    printf("SHOW %s last line: %s\n", label, line);
    free(d);
}

static void cmd_show(void)
{
    char p[MAX_PATH + 80];
    size_t n = 0;
    uint8_t *d;

    print_file_head("installed.json", "system32\\nitro\\installed.json", 160);
    print_file_head("state.json", "system32\\nitro\\state.json", 300);
    print_file_head("hold.json", "system32\\nitro\\hold.json", 80);
    print_file_head("rootchain.json", "system32\\nitro\\rootchain.json", 60);
    print_file_head("journal.reserve", "system32\\nitro\\journal.reserve", 0);
    print_file_head("bootrec.last", "system32\\nitro\\bootrec.last", 160);
    path_in_windir(p, "system32\\nitro\\journal");
    d = slurp(p, &n, 8u << 20);
    if (!d)
        printf("SHOW journal: absent\n");
    else
    {
        const char *k = NULL;
        char kind[16] = "";
        long r = 0;

        for (const char *q = (const char *)d; (q = strstr(q, "\"k\":\"")) != NULL; q += 5)
            k = q + 5, r++;
        if (k)
            for (size_t i = 0; i < sizeof(kind) - 1 && k[i] && k[i] != '"'; i++)
                kind[i] = k[i], kind[i + 1] = 0;
        printf("SHOW journal: %lu bytes, %ld record(s), last %s\n", (unsigned long)n, r, kind[0] ? kind : "-");
        free(d);
    }
    path_in_windir(p, "system32\\nitro\\journal.old");
    printf("SHOW journal.old: %s\n", GetFileAttributesA(p) == INVALID_FILE_ATTRIBUTES ? "absent" : "present");
    path_in_windir(p, "system32\\nitro\\cache");
    printf("SHOW cache: %ld file(s)\n", count_files(p));
    print_file_head("readme.txt", "readme.txt", 0);
    print_tail_line("readme.txt", "readme.txt");
    print_file_head("system32\\xcopy.exe", "system32\\xcopy.exe", 0);
    print_file_head("hosts", "system32\\drivers\\etc\\hosts", 0);
    print_tail_line("hosts", "system32\\drivers\\etc\\hosts");
    fflush(stdout);
}

static int read_ids(const char *file, char ***ids, size_t *nids)
{
    size_t n = 0;
    uint8_t *d = slurp(file, &n, 1u << 16);
    char *save, *t;
    size_t cap = 0;

    *ids = NULL;
    *nids = 0;
    if (!d)
        return -1;
    for (t = strtok_s((char *)d, "\r\n ", &save); t; t = strtok_s(NULL, "\r\n ", &save))
    {
        if (*nids == cap)
        {
            cap = cap ? cap * 2 : 8;
            *ids = realloc(*ids, cap * sizeof(char *));
        }
        (*ids)[(*nids)++] = _strdup(t);
    }
    return 0;
}

int main(int argc, char **argv)
{
    nu_cmd_cfg cfg;
    const char *rootfile = NULL, *idsfile = NULL, *cmd = NULL, *channel = NULL;
    char **ids = NULL;
    size_t nids = 0, rlen = 0;
    uint8_t *root = NULL;
    int i, rc = -1;
    DWORD wait_ms = 0;

    memset(&cfg, 0, sizeof(cfg));
    GetSystemWindowsDirectoryA(g_win, sizeof(g_win));
    for (i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "-r") && i + 1 < argc)
            rootfile = argv[++i];
        else if (!strcmp(argv[i], "-i") && i + 1 < argc)
            idsfile = argv[++i];
        else if (!strcmp(argv[i], "-n") && i + 1 < argc)
            cfg.now = _atoi64(argv[++i]);
        else if (!strcmp(argv[i], "-S") && i + 1 < argc)
            cfg.image_seq = _atoi64(argv[++i]);
        else if (!strcmp(argv[i], "-w") && i + 1 < argc)
            wait_ms = (DWORD)atol(argv[++i]);
        else if (!strcmp(argv[i], "-o") && i + 1 < argc)
            strncpy(g_hold, argv[++i], sizeof(g_hold) - 1);
        else if (!strcmp(argv[i], "-u") && i + 1 < argc)
            g_cut_us = (DWORD)atol(argv[++i]);
        else if (!strcmp(argv[i], "-k"))
            g_cut_kill = 1;
        else if (!strcmp(argv[i], "-A") && i + 1 < argc)
        {
            const char *a = argv[++i], *colon = strchr(a, ':');

            if (!colon || (strncmp(a, "fill:", 5) && strncmp(a, "jump:", 5)))
            {
                fprintf(stderr, "bad -A\n");
                return 2;
            }
            memcpy(g_act, a, 4);
            g_act[4] = 0;
            g_act_n = _atoi64(colon + 1);
        }
        else if (!strcmp(argv[i], "-d") && i + 1 < argc)
            g_cut_delay = (DWORD)atol(argv[++i]);
        else if (!strcmp(argv[i], "-c") && i + 1 < argc)
        {
            const char *a = argv[++i], *colon = strchr(a, ':');

            if (!colon || (size_t)(colon - a) >= sizeof(g_cut_kind) || (strncmp(a, "cache", 5) && strncmp(a, "jrn", 3) && strncmp(a, "time", 4)))
            {
                fprintf(stderr, "bad -c\n");
                return 2;
            }
            memcpy(g_cut_kind, a, (size_t)(colon - a));
            g_cut_n = atol(colon + 1);
        }
        else if (!cmd)
            cmd = argv[i];
        else if (!channel)
            channel = argv[i];
        else
        {
            fprintf(stderr, "too many arguments\n");
            return 2;
        }
    }
    if (!cmd)
    {
        fprintf(stderr, "usage: nitroupdate_mirror [-r ROOT] [-i IDS] [-n NOW] [-S SEQ] [-w MS] [-c cache:N|jrn:N|time:MS] [-d MS] [-u US] [-k] [-A fill:KB|jump:SECS] [-o FILE] COMMAND [CHANNEL]\n");
        return 2;
    }
    if (rootfile)
    {
        root = slurp(rootfile, &rlen, 1u << 20);
        if (!root)
        {
            fprintf(stderr, "cannot read %s\n", rootfile);
            return 2;
        }
        cfg.root = root;
        cfg.root_len = rlen;
    }
    if (idsfile && read_ids(idsfile, &ids, &nids))
    {
        fprintf(stderr, "cannot read %s\n", idsfile);
        return 2;
    }
    cfg.test_ids = (const char *const *)ids;
    cfg.ntest_ids = nids;
    cfg.lock_wait_ms = wait_ms;
    cfg.channel = "test";                 /* the lab mirrors publish this one */
    cfg.say = say_line;
    if (g_cut_kind[0])
    {
        g_main = OpenThread(THREAD_SUSPEND_RESUME, FALSE, GetCurrentThreadId());
        if (!g_main)
        {
            HANDLE dup = NULL;

            DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &dup, THREAD_SUSPEND_RESUME, FALSE, 0);
            g_main = dup;
        }
        CreateThread(NULL, 0, cut_thread, NULL, 0, NULL);
    }
    if (g_hold[0])
    {
        char p[MAX_PATH + 80];
        HANDLE h;

        path_in_windir(p, g_hold);
        h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);        /* never closed: the process ends with the command */
        printf("OPEN %s %s\n", g_hold, h == INVALID_HANDLE_VALUE ? "failed" : "held");
    }
    printf("RUN %s %s\n", cmd, channel ? channel : "");
    if (!strcmp(cmd, "check"))
        rc = nu_cmd_check(&cfg, channel);
    else if (!strcmp(cmd, "download"))
        rc = nu_cmd_download(&cfg, channel);
    else if (!strcmp(cmd, "apply"))
        rc = nu_cmd_apply(&cfg, channel);
    else if (!strcmp(cmd, "repair"))
        rc = nu_cmd_repair(&cfg, channel);
    else if (!strcmp(cmd, "verify"))
        rc = nu_cmd_verify(&cfg);
    else if (!strcmp(cmd, "rollback"))
        rc = nu_cmd_rollback(&cfg);
    else if (!strcmp(cmd, "forget-state"))
        rc = nu_cmd_forget_state(&cfg);
    else if (!strcmp(cmd, "hold-set"))
        rc = nu_cmd_hold(&cfg, 1);
    else if (!strcmp(cmd, "hold-clear"))
        rc = nu_cmd_hold(&cfg, 0);
    else if (!strcmp(cmd, "hold-status"))
        rc = nu_cmd_hold(&cfg, -1);
    else if (!strcmp(cmd, "fill"))
        rc = do_fill(channel ? atol(channel) : 0);
    else if (!strcmp(cmd, "unfill"))
    {
        do_unfill();
        rc = 0;
    }
    else if (!strcmp(cmd, "clock"))
        rc = do_jump(channel ? _atoi64(channel) : 0);
    else if (!strcmp(cmd, "free"))
    {
        printf("FREE %llu bytes\n", free_bytes());
        rc = 0;
    }
    else if (!strcmp(cmd, "show"))
    {
        cmd_show();
        rc = 0;
    }
    else
    {
        fprintf(stderr, "unknown command %s\n", cmd);
        return 2;
    }
    mark("EXIT %d", rc);
    return rc;
}
