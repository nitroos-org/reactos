/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The update engine on a real volume: the Windows file system backend measured and the engine run through it. It applies nothing to the
 *              system directory: every row works in a scratch root of its own (C:\nuroot with a protected ACL, or nutest below the system directory),
 *              with ONE exception: the layout `s` of the power-cut rows works in the real system directory (four files of its own, the engine
 *              directory and a registered auto-start service) and is for throwaway machines only.
 *              Modes:
 *                  vols                   list the volumes and their file systems
 *                  meas  [h|p]            measurements of the backend (flush of a directory, atomic replace, block size, ACLs, reparse points, a running image)
 *                  func  [h|p]            update, roll back, verify and repair through the backend on that layout
 *                  fat   DRIVE:           the same engine on a volume without ACLs (FAT): it must refuse
 *                  lock                   the machine-wide engine lock: held, busy, handed on after a holder dies, its access list
 *                  rights                 reads: owner and access list of the system directories and some system files, what the backend gives what it
 *                                         creates next to what the system gives, what a volume reached through a loopback share reports
 *                  cut   [h|p|s] SCENARIO one power-cut scenario, two boots: the first stops (stalls) at a chosen operation or journal record and the
 *                                         host kills the machine; the second boot recovers and compares. SCENARIO: apply N | applyrec R | rollback N |
 *                                         rollbackrec R | dura V | trace apply|rollback. State between the boots is kept in C:\nucut.
 *              No arguments: nothing is done (the rows need a volume prepared for them and are run from the harness, not in the tree test list).
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#define WIN32_NO_STATUS
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <winsock2.h>
#include <windef.h>
#include <winbase.h>
#include <winioctl.h>
#include <aclapi.h>
#include <winsvc.h>
#include <winreg.h>
#include <sddl.h>
#include <ndk/ntndk.h>
#include <ntstatus.h>
#include <ntddstor.h>
#include "nu_core.h"
#include "nu_txn.h"
#include "nu_fs_win32.h"
#include "nu_lock.h"
#include "nu_win.h"
#include "nu_cmd.h"
#include "nu_vecrun.h"
#include "nu_watch.h"

/* the tree's msvcrt has the old swprintf (no size argument): the sized one is _snwprintf */
#undef swprintf
#define swprintf(buf, ...) _snwprintf(buf, sizeof(buf) / sizeof((buf)[0]) - 1, __VA_ARGS__)

extern int nu_fs_win32_test_allow_wow64;      /* exists in the test library only */
extern const char *nu_fs_win32_test_fs_name;   /* ... and so does this */

static unsigned g_checks, g_fail;

#define NUT_CHECK(cond, ...) \
    do { \
        g_checks++; \
        if (cond) { printf("ok   "); } \
        else { g_fail++; printf("FAIL (line %d) ", __LINE__); } \
        printf(__VA_ARGS__); \
        fflush(stdout); \
    } while (0)

#include "nu_trel.h"

#define SDDL_ADMIN_ONLY "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)"

/* ---- scratch roots ---- */
static const WCHAR *const ROOT_H = L"C:\\nuroot";
static WCHAR g_root_p[MAX_PATH];

static void mark(const char *fmt, ...);

static void rm_tree(const WCHAR *dir)
{
    WCHAR pat[MAX_PATH + 4], sub[MAX_PATH + 4];
    WIN32_FIND_DATAW fd;
    HANDLE h;

    swprintf(pat, L"%ls\\*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
                continue;
            swprintf(sub, L"%ls\\%ls", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            {
                if (!RemoveDirectoryW(sub)) DeleteFileW(sub);               /* the link itself, never what it points to */
            }
            else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                rm_tree(sub);
            else
            {
                SetFileAttributesW(sub, FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(sub);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}

static BOOL make_dir_sddl(const WCHAR *path, const char *sddl)
{
    SECURITY_ATTRIBUTES sa;
    BOOL ok;

    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    sa.lpSecurityDescriptor = NULL;
    if (sddl && !ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
        return FALSE;
    ok = CreateDirectoryW(path, sddl ? &sa : NULL);
    if (sa.lpSecurityDescriptor)
        LocalFree(sa.lpSecurityDescriptor);
    return ok;
}

typedef struct mpbuf
{
    DWORD ReparseTag;
    WORD  ReparseDataLength, Reserved;
    WORD  SubstituteNameOffset, SubstituteNameLength, PrintNameOffset, PrintNameLength;
    WCHAR PathBuffer[600];
} mpbuf;

/* a directory junction at 'link' (created here) pointing to the directory 'target' (a DOS path). 0 on success, else the Win32 error. */
static DWORD make_junction(const WCHAR *link, const WCHAR *target)
{
    mpbuf b;
    WCHAR sub[300];
    HANDLE h;
    DWORD got, err = 0;
    size_t sl, pl;

    if (!CreateDirectoryW(link, NULL))
        return GetLastError();
    swprintf(sub, L"\\??\\%ls", target);
    sl = wcslen(sub) * sizeof(WCHAR);
    pl = wcslen(target) * sizeof(WCHAR);
    memset(&b, 0, sizeof(b));
    b.ReparseTag = 0xA0000003;                                     /* IO_REPARSE_TAG_MOUNT_POINT */
    b.SubstituteNameOffset = 0;
    b.SubstituteNameLength = (WORD)sl;
    b.PrintNameOffset = (WORD)(sl + sizeof(WCHAR));
    b.PrintNameLength = (WORD)pl;
    memcpy(b.PathBuffer, sub, sl + sizeof(WCHAR));
    memcpy((BYTE *)b.PathBuffer + sl + sizeof(WCHAR), target, pl + sizeof(WCHAR));
    b.ReparseDataLength = (WORD)(8 + sl + pl + 2 * sizeof(WCHAR));
    h = CreateFileW(link, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return GetLastError();
    if (!DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, &b, (DWORD)(16 + b.ReparseDataLength - 8), NULL, 0, &got, NULL))
        err = GetLastError();
    CloseHandle(h);
    if (err)
        RemoveDirectoryW(link);
    return err;
}

/* ---- the engine on the backend, with a counter that can stop it ---- */
typedef struct cfs
{
    nu_fs    real;
    nu_fs    iface;
    unsigned ops, recs;
    unsigned stall_op, stall_rec;       /* 0 = never */
    int      trace;
    int      armed;                     /* counting and stopping are on */
} cfs;

static void stall(cfs *c, const char *what)
{
    mark("NUCUT-STALLED %s ops=%u recs=%u", what, c->ops, c->recs);
    Sleep(INFINITE);
}

static void tick(cfs *c, const char *op, const char *path, int r)
{
    if (r != NU_FS_OK && r != NU_FS_NOENT && r != NU_FS_BUSY && r != NU_FS_EXISTS)
        printf("BACKEND-FAIL %s %s rc=%d status=0x%08lx\n", op, path, r, (unsigned long)nu_fs_win32_last_status());
    if (!c->armed)
        return;
    c->ops++;
    if (c->trace)
        mark("NUOP %u %s %s rc=%d", c->ops, op, path, r);
    if (c->stall_op && c->ops == c->stall_op)
        stall(c, "op");
}

#define CF(c) ((cfs *)(c))
static int c_read(void *c, const char *p, uint8_t **d, size_t *l, size_t m) { return CF(c)->real.read(CF(c)->real.ctx, p, d, l, m); }
static int c_write_new(void *c, const char *p, const uint8_t *d, size_t l) { int r = CF(c)->real.write_new(CF(c)->real.ctx, p, d, l); tick(CF(c), "write_new", p, r); return r; }
static int c_append(void *c, const char *p, const uint8_t *d, size_t l) { int r = CF(c)->real.append(CF(c)->real.ctx, p, d, l); tick(CF(c), "append", p, r); return r; }
static int c_flush(void *c, const char *p) { int r = CF(c)->real.flush(CF(c)->real.ctx, p); tick(CF(c), "flush", p, r); return r; }
static int c_flush_dir(void *c, const char *p) { int r = CF(c)->real.flush_dir(CF(c)->real.ctx, p); tick(CF(c), "flush_dir", p, r); return r; }
static int c_rename(void *c, const char *a, const char *b) { int r = CF(c)->real.rename(CF(c)->real.ctx, a, b); tick(CF(c), "rename", b, r); return r; }
static int c_remove(void *c, const char *p) { int r = CF(c)->real.remove(CF(c)->real.ctx, p); tick(CF(c), "remove", p, r); return r; }
static int c_hash(void *c, const char *p, uint8_t o[32], int *e, uint64_t *s) { return CF(c)->real.hash(CF(c)->real.ctx, p, o, e, s); }
static int c_mkdirs(void *c, const char *p) { int r = CF(c)->real.mkdirs(CF(c)->real.ctx, p); tick(CF(c), "mkdirs", p, r); return r; }
static int c_list(void *c, const char *d, int (*cb)(void *, const char *), void *x) { return CF(c)->real.list(CF(c)->real.ctx, d, cb, x); }
static int c_free(void *c, uint64_t *b) { return CF(c)->real.free_space(CF(c)->real.ctx, b); }
static int c_trusted(void *c, const char *d) { return CF(c)->real.dir_trusted(CF(c)->real.ctx, d); }
static int c_block(void *c, uint32_t *b) { return CF(c)->real.block_size(CF(c)->real.ctx, b); }
static int c_get_sd(void *c, const char *p, char *h, size_t cap) { return CF(c)->real.get_sd(CF(c)->real.ctx, p, h, cap); }
static int c_set_sd(void *c, const char *p, const char *h) { int r = CF(c)->real.set_sd(CF(c)->real.ctx, p, h); tick(CF(c), "set_sd", p, r); return r; }
static int c_rename_sd(void *c, const char *a, const char *b, const char *h) { int r = CF(c)->real.rename_sd(CF(c)->real.ctx, a, b, h); tick(CF(c), "rename", b, r); return r; }

static int c_sd_valid(void *c, const char *h) { return CF(c)->real.sd_valid(CF(c)->real.ctx, h); }

static void cfs_init(cfs *c, nu_fs *real)
{
    memset(c, 0, sizeof(*c));
    c->real = *real;
    c->iface.ctx = c;
    c->iface.read = c_read; c->iface.write_new = c_write_new; c->iface.append = c_append; c->iface.flush = c_flush;
    c->iface.flush_dir = c_flush_dir; c->iface.rename = c_rename; c->iface.remove = c_remove; c->iface.hash = c_hash;
    c->iface.mkdirs = c_mkdirs; c->iface.list = c_list; c->iface.free_space = c_free; c->iface.dir_trusted = c_trusted;
    c->iface.block_size = c_block;
    c->iface.get_sd = c_get_sd; c->iface.set_sd = c_set_sd; c->iface.rename_sd = c_rename_sd; c->iface.sd_valid = c_sd_valid;
}

static void on_record(void *ctx, const char *line)
{
    cfs *c = ctx;
    if (!c->armed)
        return;
    c->recs++;
    mark("NUJ %u %.24s", c->recs, line);
    if (c->stall_rec && c->recs == c->stall_rec)
        stall(c, "record");
}

typedef struct wenv
{
    nu_w32fs *w;
    cfs       c;
    nu_txn_env env;
} wenv;

static int wenv_open(wenv *e, const WCHAR *root)
{
    nu_fs *fs = NULL;
    int rc = nu_fs_win32_open(root, &e->w, &fs);
    if (rc)
        return rc;
    cfs_init(&e->c, fs);
    memset(&e->env, 0, sizeof(e->env));
    e->env.fs = &e->c.iface;
    e->env.on_record = on_record;
    e->env.record_ctx = &e->c;
    return NU_OK;
}

static void wenv_close(wenv *e) { nu_fs_win32_close(e->w); e->w = NULL; }

static void mark(const char *fmt, ...)
{
    char buf[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    DbgPrint("%s\n", buf);
    /* builds without a kernel debugger have the markers on the second serial port, which the harness also watches */
    {
        static HANDLE com = INVALID_HANDLE_VALUE;
        static int tried;
        DWORD w;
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
    }
    printf("%s\n", buf);
    fflush(stdout);
}

/* a layout: a fresh scratch root (h: C:\nuroot, protected ACL; p: below the system directory, inherited ACL) with the directories a release uses */
static WCHAR g_root_s[MAX_PATH];

/* layout s: the real system directory, the service finishes the recovery at boot. Layout n: the same, but the boot-time native step does (no service). */
static int is_sys(char kind) { return kind == 's' || kind == 'n'; }

static const WCHAR *layout_root(char kind)
{
    if (is_sys(kind))
    {
        if (!g_root_s[0])
            GetSystemWindowsDirectoryW(g_root_s, MAX_PATH);
        return g_root_s;
    }
    if (kind == 'p')
    {
        if (!g_root_p[0])
        {
            WCHAR sd[MAX_PATH];
            GetSystemDirectoryW(sd, MAX_PATH);
            wcscpy(g_root_p, sd);
            *wcsrchr(g_root_p, L'\\') = 0;
            wcscat(g_root_p, L"\\nutest");
        }
        return g_root_p;
    }
    return ROOT_H;
}

static int layout_fresh(char kind, wenv *e)
{
    const WCHAR *root = layout_root(kind);
    int rc;

    if (is_sys(kind))
    {
        /* the real system directory: only what this program put there goes away, then the engine directory */
        static const WCHAR *const files[] = { L"system32\\nutest-a.dll", L"system32\\nutest-b.dll", L"system32\\nutest-old.dll", L"system32\\nutest-same.dll", L"bin\\nutest-new.dll", L"system32\\nutest-canary.dll", L"bin\\nutest-canary2.dll" };
        WCHAR p[MAX_PATH];

        for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
        {
            swprintf(p, L"%ls\\%ls", root, files[i]);
            DeleteFileW(p);
            wcscat(p, L".nitro-new");
            DeleteFileW(p);
        }
        swprintf(p, L"%ls\\system32\\nitro", root);
        rm_tree(p);
        return wenv_open(e, root);
    }
    rm_tree(root);
    if (!make_dir_sddl(root, kind == 'p' ? NULL : SDDL_ADMIN_ONLY))
    {
        printf("cannot create %ls: %lu\n", root, (unsigned long)GetLastError());
        return NU_E_FS;
    }
    rc = wenv_open(e, root);
    if (rc)
        return rc;
    e->c.iface.mkdirs(&e->c, "system32/drivers/etc");
    e->c.iface.mkdirs(&e->c, "syswow64");
    e->c.iface.mkdirs(&e->c, "bin");
    return NU_OK;
}

/* ---- release helpers ---- */
static trel R1, R2;
static nu_txn_blobs B1, B2;

/* the set a power-cut scenario works on: the harness releases, or on the real system directory (layout s) files of their own names */
static trel S1r, S2r;
static nu_txn_blobs SB1, SB2;
static const expect XS_OLD[] =
{
    { "system32/nutest-a.dll", "A1" PAD }, { "system32/nutest-b.dll", "B1" PAD }, { "system32/nutest-old.dll", "O1" PAD },
    { "system32/nutest-same.dll", "S1" PAD }, { "bin/nutest-new.dll", NULL }
};
static const expect XS_NEW[] =
{
    { "system32/nutest-a.dll", "A2" PAD }, { "system32/nutest-b.dll", "B2" PAD }, { "system32/nutest-old.dll", NULL },
    { "system32/nutest-same.dll", "S1" PAD }, { "bin/nutest-new.dll", "N2" PAD }
};
static trel *sel_r1, *sel_r2;
static nu_txn_blobs *sel_b1, *sel_b2;
static const expect *sel_xo, *sel_xn;
static size_t sel_nx;
static int sel_real;                    /* layout s: the real system directory, no hosts file, and the service finishes the recovery */

static void select_set(char kind)
{
    sel_real = is_sys(kind);
    sel_r1 = sel_real ? &S1r : &R1; sel_r2 = sel_real ? &S2r : &R2;
    sel_b1 = sel_real ? &SB1 : &B1; sel_b2 = sel_real ? &SB2 : &B2;
    sel_xo = sel_real ? XS_OLD : X_OLD; sel_xn = sel_real ? XS_NEW : X_NEW;
    sel_nx = sel_real ? sizeof(XS_OLD) / sizeof(XS_OLD[0]) : NX;
}

static void rels_init(void)
{
    trel_init(&S1r, 1);
    trel_add(&S1r, "system32/nutest-a.dll", "A1" PAD, 0);
    trel_add(&S1r, "system32/nutest-b.dll", "B1" PAD, 0);
    trel_add(&S1r, "system32/nutest-old.dll", "O1" PAD, 0);
    trel_add(&S1r, "system32/nutest-same.dll", "S1" PAD, 0);
    trel_init(&S2r, 2);
    trel_add(&S2r, "system32/nutest-a.dll", "A2" PAD, 0);
    trel_add(&S2r, "system32/nutest-b.dll", "B2" PAD, 0);
    trel_add(&S2r, "bin/nutest-new.dll", "N2" PAD, 0);
    trel_add(&S2r, "system32/nutest-same.dll", "S1" PAD, 0);
    SB1.get = blob_get; SB1.ctx = &S1r;
    SB2.get = blob_get; SB2.ctx = &S2r;

    build_r1(&R1);
    build_r2(&R2);
    B1.get = blob_get; B1.ctx = &R1;
    B2.get = blob_get; B2.ctx = &R2;
}

static int file_is(wenv *e, const char *path, const char *content)
{
    uint8_t *d = NULL;
    size_t l = 0;
    int r = e->c.iface.read(&e->c, path, &d, &l, 1u << 20), ok;

    if (!content)
        return r == NU_FS_NOENT;
    ok = r == NU_FS_OK && l == strlen(content) && !memcmp(d, content, l);
    free(d);
    return ok;
}

static int tree_is(wenv *e, const expect *x, size_t n)
{
    int ok = 1;
    for (size_t i = 0; i < n; i++)
        ok &= file_is(e, x[i].dest, x[i].content);
    return ok;
}

static void user_edit_hosts(wenv *e)
{
    e->c.iface.remove(&e->c, "system32/drivers/etc/hosts");
    e->c.iface.write_new(&e->c, "system32/drivers/etc/hosts", (const uint8_t *)HOSTS_USER, strlen(HOSTS_USER));
    e->c.iface.flush(&e->c, "system32/drivers/etc/hosts");
    e->c.iface.flush_dir(&e->c, "system32/drivers/etc");
}

static int seq_of(wenv *e)
{
    int64_t s = -1;
    nu_txn_installed_seq(&e->env, &s);
    return (int)s;
}

static int stage_files_below(const WCHAR *dir)
{
    WCHAR pat[MAX_PATH + 4], sub[MAX_PATH + 4];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int n = 0;

    swprintf(pat, L"%ls\\*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        size_t l = wcslen(fd.cFileName);
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
            continue;
        if (l > 10 && !_wcsicmp(fd.cFileName + l - 10, L".nitro-new"))
            n++;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
            swprintf(sub, L"%ls\\%ls", dir, fd.cFileName);
            n += stage_files_below(sub);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}

/* the whole tree below root (except the engine directory) as sorted "path size sha256" lines: what "byte for byte" is compared on */
static int cmp_line(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void snap_walk(const WCHAR *dir, size_t rootlen, char ***lines, size_t *n, size_t *cap)
{
    WCHAR pat[MAX_PATH + 4], sub[MAX_PATH + 4];
    WIN32_FIND_DATAW fd;
    HANDLE h;

    swprintf(pat, L"%ls\\*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
            continue;
        swprintf(sub, L"%ls\\%ls", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (!_wcsicmp(fd.cFileName, L"nitro"))
                continue;
            snap_walk(sub, rootlen, lines, n, cap);
        }
        else
        {
            HANDLE f = CreateFileW(sub, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
            char hex[65] = "unreadable", line[600];
            DWORD sz = 0, got = 0;
            uint8_t *buf = NULL, dg[32];

            if (f != INVALID_HANDLE_VALUE)
            {
                sz = GetFileSize(f, NULL);
                buf = malloc(sz ? sz : 1);
                if (buf && ReadFile(f, buf, sz, &got, NULL) && got == sz)
                {
                    nu_sha256_buf(buf, sz, dg);
                    for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", dg[i]);
                }
                free(buf);
                CloseHandle(f);
            }
            snprintf(line, sizeof(line), "%ls %lu %s", sub + rootlen, (unsigned long)sz, hex);
            if (*n == *cap)
            {
                *cap = *cap ? *cap * 2 : 64;
                *lines = realloc(*lines, *cap * sizeof(char *));
            }
            (*lines)[(*n)++] = _strdup(line);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static char *snapshot(const WCHAR *root)
{
    char **lines = NULL, *out;
    size_t n = 0, cap = 0, tot = 1;

    snap_walk(root, wcslen(root), &lines, &n, &cap);
    qsort(lines, n, sizeof(char *), cmp_line);
    for (size_t i = 0; i < n; i++) tot += strlen(lines[i]) + 1;
    out = calloc(tot, 1);
    for (size_t i = 0; i < n; i++) { strcat(out, lines[i]); strcat(out, "\n"); free(lines[i]); }
    free(lines);
    return out;
}

/* ================================================================ rows ================================================================ */

static void show_status(const char *what, NTSTATUS st) { printf("MEAS %s: status 0x%08lx\n", what, (unsigned long)st); }

static HANDLE open_dir_raw(const WCHAR *dos, ACCESS_MASK access, NTSTATUS *stp)
{
    WCHAR nt[MAX_PATH + 8];
    UNICODE_STRING us;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;

    swprintf(nt, L"\\??\\%ls", dos);
    us.Buffer = nt;
    us.Length = (USHORT)(wcslen(nt) * sizeof(WCHAR));
    us.MaximumLength = us.Length + sizeof(WCHAR);
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE, NULL, NULL);
    *stp = NtCreateFile(&h, access | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_OPEN, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    return NT_SUCCESS(*stp) ? h : NULL;
}

static void sddl_of(HANDLE h, char *out, size_t cap)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    LPSTR s = NULL;

    out[0] = 0;
    if (GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd) != ERROR_SUCCESS)
    {
        snprintf(out, cap, "(cannot read)");
        return;
    }
    if (ConvertSecurityDescriptorToStringSecurityDescriptorA(sd, SDDL_REVISION_1, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &s, NULL))
    {
        snprintf(out, cap, "%s", s);
        LocalFree(s);
    }
    LocalFree(sd);
}

/* which access rights a file create may ask for in a directory of the scratch root (and the security the new file gets) */
static void row_create(const WCHAR *root)
{
    static const struct { ACCESS_MASK m; const char *n; } t[] =
    {
        { FILE_WRITE_DATA, "WRITE_DATA" }, { FILE_APPEND_DATA, "APPEND_DATA" }, { FILE_WRITE_ATTRIBUTES, "WRITE_ATTRIBUTES" },
        { FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, "WRITE_DATA|WRITE_ATTRIBUTES" }, { FILE_APPEND_DATA | FILE_WRITE_ATTRIBUTES, "APPEND_DATA|WRITE_ATTRIBUTES" },
        { DELETE | FILE_READ_ATTRIBUTES, "DELETE|READ_ATTRIBUTES" }, { GENERIC_WRITE, "GENERIC_WRITE" }
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
    {
        WCHAR nt[MAX_PATH + 16];
        UNICODE_STRING us;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK iosb;
        HANDLE h = NULL;
        NTSTATUS st;
        char sd[400];

        swprintf(nt, L"\\??\\%ls\\bin\\c%u.tmp", root, (unsigned)i);
        us.Buffer = nt; us.Length = (USHORT)(wcslen(nt) * sizeof(WCHAR)); us.MaximumLength = us.Length + sizeof(WCHAR);
        InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE, NULL, NULL);
        st = NtCreateFile(&h, t[i].m | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, 0, FILE_CREATE, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
        printf("MEAS create with %s: status 0x%08lx\n", t[i].n, (unsigned long)st);
        if (h)
        {
            sddl_of(h, sd, sizeof(sd));
            printf("MEAS   security of the new file: %s\n", sd);
            CloseHandle(h);
        }
    }
}

static void row_create_rel(const WCHAR *root)
{
    static const struct { ACCESS_MASK parent; ULONG opts; const char *n; } t[] =
    {
        { FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES, 0, "parent DIR_BASE, no reparse flag" },
        { FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES, FILE_OPEN_REPARSE_POINT, "parent DIR_BASE, OPEN_REPARSE_POINT" },
        { FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | FILE_ADD_FILE, 0, "parent +ADD_FILE, no reparse flag" },
        { FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | FILE_ADD_FILE, FILE_OPEN_REPARSE_POINT, "parent +ADD_FILE, OPEN_REPARSE_POINT" },
    };
    WCHAR bin[MAX_PATH];
    swprintf(bin, L"%ls\\bin", root);
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
    {
        NTSTATUS st;
        HANDLE d = open_dir_raw(bin, t[i].parent, &st), h = NULL;
        WCHAR nm[32];
        UNICODE_STRING us;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK iosb;

        if (!d) { printf("MEAS relative create: cannot open parent (0x%08lx)\n", (unsigned long)st); continue; }
        swprintf(nm, L"r%u.tmp", (unsigned)i);
        us.Buffer = nm; us.Length = (USHORT)(wcslen(nm) * sizeof(WCHAR)); us.MaximumLength = us.Length + sizeof(WCHAR);
        InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE, d, NULL);
        st = NtCreateFile(&h, FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, 0, FILE_CREATE,
                          FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | t[i].opts, NULL, 0);
        printf("MEAS relative create, %s: status 0x%08lx\n", t[i].n, (unsigned long)st);
        if (h) CloseHandle(h);
        CloseHandle(d);
    }
}

static void row_volume(wenv *e, const WCHAR *root)
{
    union { FILE_FS_ATTRIBUTE_INFORMATION fi; BYTE raw[sizeof(FILE_FS_ATTRIBUTE_INFORMATION) + 64 * sizeof(WCHAR)]; } u;
    FILE_FS_SIZE_INFORMATION si;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st, st2;
    HANDLE h = open_dir_raw(root, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, &st);
    uint32_t bs = 0;
    int r;

    NUT_CHECK(h != NULL, "open the root for volume queries (0x%08lx)\n", (unsigned long)st);
    if (!h)
        return;
    memset(&u, 0, sizeof(u));
    st = NtQueryVolumeInformationFile(h, &iosb, &u, sizeof(u), FileFsAttributeInformation);
    st2 = NtQueryVolumeInformationFile(h, &iosb, &si, sizeof(si), FileFsSizeInformation);
    NUT_CHECK(NT_SUCCESS(st), "FileFsAttributeInformation (0x%08lx)\n", (unsigned long)st);
    if (NT_SUCCESS(st))
        printf("MEAS volume: fs '%.*ls' flags 0x%08lx (persistent ACLs %d, reparse points %d) max component %ld\n",
               (int)(u.fi.FileSystemNameLength / sizeof(WCHAR)), u.fi.FileSystemName, (unsigned long)u.fi.FileSystemAttributes,
               !!(u.fi.FileSystemAttributes & FILE_PERSISTENT_ACLS), !!(u.fi.FileSystemAttributes & FILE_SUPPORTS_REPARSE_POINTS),
               (long)u.fi.MaximumComponentNameLength);
    if (NT_SUCCESS(st2))
        printf("MEAS volume: logical sector %lu bytes, cluster %lu sectors\n", (unsigned long)si.BytesPerSector, (unsigned long)si.SectorsPerAllocationUnit);
    CloseHandle(h);
    r = e->c.iface.block_size(&e->c, &bs);
    NUT_CHECK(r == NU_FS_OK && bs && bs <= 4096 && !(4096 % bs), "backend block size: rc %d, %lu bytes (the engine needs a divisor of 4096)\n", r, (unsigned long)bs);
    /* the volume's own answer, in all its parts */
    {
        WCHAR vp[8];
        HANDLE v;
        STORAGE_PROPERTY_QUERY q;
        STORAGE_ACCESS_ALIGNMENT_DESCRIPTOR ad;
        DWORD got = 0;

        swprintf(vp, L"\\\\.\\%c:", (char)root[0]);
        v = CreateFileW(vp, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (v == INVALID_HANDLE_VALUE)
            printf("MEAS volume: cannot open %ls: %lu\n", vp, (unsigned long)GetLastError());
        else
        {
            memset(&q, 0, sizeof(q)); memset(&ad, 0, sizeof(ad));
            q.PropertyId = StorageAccessAlignmentProperty;
            q.QueryType = PropertyStandardQuery;
            if (DeviceIoControl(v, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), &ad, sizeof(ad), &got, NULL))
                printf("MEAS volume: alignment descriptor: logical %lu, physical %lu, cache line %lu, offset %lu\n", (unsigned long)ad.BytesPerLogicalSector,
                       (unsigned long)ad.BytesPerPhysicalSector, (unsigned long)ad.BytesPerCacheLine, (unsigned long)ad.BytesOffsetForSectorAlignment);
            else
                printf("MEAS volume: IOCTL_STORAGE_QUERY_PROPERTY(alignment) failed: %lu\n", (unsigned long)GetLastError());
            CloseHandle(v);
        }
    }
}

static void row_flushdir(wenv *e, const WCHAR *root)
{
    NTSTATUS st;
    IO_STATUS_BLOCK iosb;
    HANDLE h;
    int r;

    /* which access right a directory handle needs for NtFlushBuffersFile */
    h = open_dir_raw(root, FILE_LIST_DIRECTORY, &st);
    if (h)
    {
        st = NtFlushBuffersFile(h, &iosb);
        show_status("flush of a directory opened for listing only", st);
        printf("MEAS flush_dir: list-only handle %s\n", NT_SUCCESS(st) ? "CAN flush" : "cannot flush");
        CloseHandle(h);
    }
    h = open_dir_raw(root, FILE_ADD_FILE, &st);
    NUT_CHECK(h != NULL, "open a directory with FILE_ADD_FILE (0x%08lx)\n", (unsigned long)st);
    if (h)
    {
        st = NtFlushBuffersFile(h, &iosb);
        NUT_CHECK(NT_SUCCESS(st), "NtFlushBuffersFile on a directory handle with FILE_ADD_FILE (0x%08lx)\n", (unsigned long)st);
        CloseHandle(h);
    }
    h = open_dir_raw(root, FILE_ADD_SUBDIRECTORY, &st);
    if (h)
    {
        st = NtFlushBuffersFile(h, &iosb);
        show_status("flush with FILE_ADD_SUBDIRECTORY", st);
        CloseHandle(h);
    }
    r = e->c.iface.flush_dir(&e->c, "");
    NUT_CHECK(r == NU_FS_OK, "backend flush_dir of the root: %d\n", r);
    r = e->c.iface.flush_dir(&e->c, "system32/drivers/etc");
    NUT_CHECK(r == NU_FS_OK, "backend flush_dir of a nested directory: %d\n", r);
    r = e->c.iface.flush_dir(&e->c, "no/such/dir");
    NUT_CHECK(r == NU_FS_NOENT, "backend flush_dir of a missing directory: NOENT, got %d\n", r);
}

typedef struct rdr { volatile LONG stop; unsigned reads, noent, other, garbled; WCHAR path[MAX_PATH]; } rdr;

static DWORD WINAPI reader_thread(LPVOID p)
{
    rdr *r = p;
    while (!r->stop)
    {
        HANDLE h = CreateFileW(r->path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE)
        {
            DWORD err = GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) r->noent++; else r->other++;
            continue;
        }
        {
            char buf[64] = { 0 };
            DWORD got = 0;
            ReadFile(h, buf, sizeof(buf) - 1, &got, NULL);
            r->reads++;
            if (got != 8 || (strncmp(buf, "AAAAAAAA", 8) && strncmp(buf, "BBBBBBBB", 8)))
                r->garbled++;
        }
        CloseHandle(h);
    }
    return 0;
}

static void row_replace(wenv *e, const WCHAR *root)
{
    rdr r;
    HANDLE th;
    int bad = 0;
    unsigned i, busy = 0;
    DWORD tid;

    memset(&r, 0, sizeof(r));
    swprintf(r.path, L"%ls\\bin\\target.dat", root);
    e->c.iface.write_new(&e->c, "bin/target.dat", (const uint8_t *)"AAAAAAAA", 8);
    e->c.iface.flush(&e->c, "bin/target.dat");
    th = CreateThread(NULL, 0, reader_thread, &r, 0, &tid);
    for (i = 0; i < 1500; i++)
    {
        const char *c = (i & 1) ? "AAAAAAAA" : "BBBBBBBB";
        int rc = e->c.iface.write_new(&e->c, "bin/target.tmp", (const uint8_t *)c, 8), tries = 0;
        if (!rc)
            while ((rc = e->c.iface.rename(&e->c, "bin/target.tmp", "bin/target.dat")) == NU_FS_BUSY && ++tries < 2000)   /* a reader has the target open: in use */
            {
                busy++;
                Sleep(0);
            }
        if (rc) { bad++; printf("replace %u: rc %d after %d tries\n", i, rc, tries); break; }
    }
    InterlockedExchange(&r.stop, 1);
    WaitForSingleObject(th, 10000);
    CloseHandle(th);
    NUT_CHECK(!bad, "rename-over of an existing file, 1500 times: every call succeeded\n");
    printf("MEAS rename-over: %u of 1500 replaces found the target open by the reader (BUSY, retried)\n", busy);
    printf("MEAS rename-over atomicity: reader saw %u reads, %u not-found, %u other open errors, %u wrong contents\n", r.reads, r.noent, r.other, r.garbled);
    NUT_CHECK(r.reads > 100 && !r.noent && !r.garbled, "rename-over is an atomic replace: no moment without the file, no mixed content\n");
    if (r.other)
        printf("MEAS rename-over: %u opens failed for another reason (sharing while the replace ran)\n", r.other);
}

/* a read-only destination: replace and delete refuse it; the backend clears the attribute and goes on (what the new file brings is its own) */
static void row_readonly(wenv *e, const WCHAR *root)
{
    WCHAR p[MAX_PATH], q[MAX_PATH];
    int r;
    DWORD a;

    swprintf(p, L"%ls\\bin\\ro1", root);
    swprintf(q, L"%ls\\bin\\ro1.new", root);
    e->c.iface.write_new(&e->c, "bin/ro1", (const uint8_t *)"old", 3);
    e->c.iface.flush(&e->c, "bin/ro1");
    e->c.iface.write_new(&e->c, "bin/ro1.new", (const uint8_t *)"new", 3);
    SetFileAttributesW(p, FILE_ATTRIBUTE_READONLY);
    SetLastError(0);
    printf("MEAS read-only target: MoveFileEx(replace) %s, error %lu\n", MoveFileExW(q, p, MOVEFILE_REPLACE_EXISTING) ? "succeeded" : "failed", (unsigned long)GetLastError());
    e->c.iface.write_new(&e->c, "bin/ro1.new", (const uint8_t *)"new", 3);          /* EXISTS when the move above worked: fine */
    SetFileAttributesW(p, FILE_ATTRIBUTE_READONLY);
    r = e->c.iface.rename(&e->c, "bin/ro1.new", "bin/ro1");
    NUT_CHECK(r == NU_FS_OK && file_is(e, "bin/ro1", "new"), "rename over a read-only file: done (rc %d)\n", r);
    a = GetFileAttributesW(p);
    NUT_CHECK(a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_READONLY), "the replaced file has the attributes of the new one (0x%lx)\n", (unsigned long)a);
    SetFileAttributesW(p, FILE_ATTRIBUTE_READONLY);
    SetLastError(0);
    printf("MEAS read-only target: DeleteFile %s, error %lu\n", DeleteFileW(p) ? "succeeded" : "failed", (unsigned long)GetLastError());
    e->c.iface.write_new(&e->c, "bin/ro1", (const uint8_t *)"again", 5);
    SetFileAttributesW(p, FILE_ATTRIBUTE_READONLY);
    r = e->c.iface.remove(&e->c, "bin/ro1");
    NUT_CHECK(r == NU_FS_OK && file_is(e, "bin/ro1", NULL), "remove of a read-only file: done (rc %d)\n", r);
}

/* a target that a program holds open without delete sharing (win32k does that for every font it has loaded): the replace is "in use" (BUSY), the
 * target keeps its bytes, and it works once the program lets go. A target the ACL does not let us delete stays a refusal (not tested here). */
static void row_held(wenv *e, const WCHAR *root)
{
    WCHAR p[MAX_PATH];
    HANDLE h;
    int r;

    swprintf(p, L"%ls\\bin\\held.dat", root);
    e->c.iface.write_new(&e->c, "bin/held.dat", (const uint8_t *)"old", 3);
    e->c.iface.flush(&e->c, "bin/held.dat");
    e->c.iface.write_new(&e->c, "bin/held.new", (const uint8_t *)"new", 3);
    h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    NUT_CHECK(h != INVALID_HANDLE_VALUE, "a data file held open for reading with FILE_SHARE_READ only\n");
    if (h == INVALID_HANDLE_VALUE)
        return;
    r = e->c.iface.rename(&e->c, "bin/held.new", "bin/held.dat");
    NUT_CHECK(r == NU_FS_BUSY && file_is(e, "bin/held.dat", "old"), "rename over a file held without delete sharing: BUSY, the old bytes stay (rc %d)\n", r);
    r = e->c.iface.remove(&e->c, "bin/held.dat");
    NUT_CHECK(r == NU_FS_BUSY && file_is(e, "bin/held.dat", "old"), "remove of a file held without delete sharing: BUSY, the old bytes stay (rc %d)\n", r);
    CloseHandle(h);
    r = e->c.iface.rename(&e->c, "bin/held.new", "bin/held.dat");
    NUT_CHECK(r == NU_FS_OK && file_is(e, "bin/held.dat", "new"), "the same rename once the holder is gone: done (rc %d)\n", r);
    e->c.iface.remove(&e->c, "bin/held.dat");
}

/* the sddl text of the DACL of a file or directory at a DOS path; "" when it cannot be read */
static void file_sddl_text(const WCHAR *path, char *out, size_t cap)
{
    HANDLE h = CreateFileW(path, READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
    out[0] = 0;
    if (h == INVALID_HANDLE_VALUE)
        return;
    sddl_of(h, out, cap);
    CloseHandle(h);
}

static int count_aces(const char *sd)
{
    int n = 0;
    for (; *sd; sd++)
        if (*sd == '(')
            n++;
    return n;
}

/* a directory whose DACL holds one allow ace of a type the trust check does not evaluate (a callback ace for Users). 1 when it could be made. */
static int make_dir_callback_ace(const WCHAR *path)
{
    BYTE acl[512];
    BYTE ace[128];
    PSID bu = NULL, sy = NULL, ba = NULL;
    ACCESS_ALLOWED_ACE *a = (ACCESS_ALLOWED_ACE *)ace;
    DWORD sl;
    int ok = 0;

    if (!CreateDirectoryW(path, NULL))
        return 0;
    if (!ConvertStringSidToSidA("S-1-5-32-545", &bu) || !ConvertStringSidToSidA("S-1-5-18", &sy) || !ConvertStringSidToSidA("S-1-5-32-544", &ba))
        goto out;
    sl = GetLengthSid(bu);
    memset(ace, 0, sizeof(ace));
    a->Header.AceType = 9;                                          /* ACCESS_ALLOWED_CALLBACK_ACE_TYPE */
    a->Header.AceFlags = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;
    a->Header.AceSize = (WORD)(FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + sl);
    a->Mask = FILE_ALL_ACCESS;
    CopySid(sl, (PSID)&a->SidStart, bu);
    if (!InitializeAcl((PACL)acl, sizeof(acl), 4) || !AddAccessAllowedAceEx((PACL)acl, 4, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE, FILE_ALL_ACCESS, sy) ||
        !AddAccessAllowedAceEx((PACL)acl, 4, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE, FILE_ALL_ACCESS, ba) ||
        !AddAce((PACL)acl, 4, MAXDWORD, ace, a->Header.AceSize))
        goto out;
    ok = SetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL, (PACL)acl, NULL) == ERROR_SUCCESS;
out:
    LocalFree(bu); LocalFree(sy); LocalFree(ba);
    if (!ok)
        RemoveDirectoryW(path);
    return ok;
}

/* 1 when the restore privilege is enabled in the token, 0 when it is held and off, -1 when it is not held or cannot be told */
static int restore_priv_state(HANDLE tk)
{
    BYTE buf[2048];
    DWORD len = 0;
    LUID l;
    TOKEN_PRIVILEGES *tp = (TOKEN_PRIVILEGES *)buf;

    if (!LookupPrivilegeValueW(NULL, L"SeRestorePrivilege", &l) || !GetTokenInformation(tk, TokenPrivileges, buf, sizeof(buf), &len))
        return -1;
    for (DWORD i = 0; i < tp->PrivilegeCount; i++)
        if (tp->Privileges[i].Luid.LowPart == l.LowPart && tp->Privileges[i].Luid.HighPart == l.HighPart)
            return (tp->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED) ? 1 : 0;
    return -1;
}

/* what the trust check says about inheritable aces, and which access rights the files and directories this backend creates carry */
static void row_acl_inherit(wenv *e, const WCHAR *root)
{
    int r;
    WCHAR p[MAX_PATH], q[MAX_PATH];
    char sd[600];

    swprintf(p, L"%ls\\bin\\inh1", root);
    NUT_CHECK(make_dir_sddl(p, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICIIO;FA;;;BU)") != 0, "create a directory whose inherit-only ace gives Users full access\n");
    r = e->c.iface.dir_trusted(&e->c, "bin/inh1");
    NUT_CHECK(r == NU_FS_UNTRUSTED, "inherit-only ace that lets Users write: UNTRUSTED (rc %d)\n", r);
    swprintf(p, L"%ls\\bin\\inh2", root);
    NUT_CHECK(make_dir_sddl(p, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICIIO;FA;;;S-1-3-0)") != 0, "create a directory whose inherit-only ace is for the creator\n");
    r = e->c.iface.dir_trusted(&e->c, "bin/inh2");
    NUT_CHECK(r == NU_FS_OK, "inherit-only ace for CREATOR OWNER: trusted (rc %d)\n", r);
    swprintf(p, L"%ls\\bin\\inh3", root);
    NUT_CHECK(make_dir_sddl(p, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICIIO;0x1200a9;;;BU)") != 0, "create a directory whose inherit-only ace gives Users read\n");
    r = e->c.iface.dir_trusted(&e->c, "bin/inh3");
    NUT_CHECK(r == NU_FS_OK, "inherit-only ace that only reads: trusted (rc %d)\n", r);
    swprintf(p, L"%ls\\bin\\inh4", root);
    NUT_CHECK(make_dir_sddl(p, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OIIO;0x100002;;;BU)") != 0, "create a directory whose object-inherit-only ace lets Users add files\n");
    r = e->c.iface.dir_trusted(&e->c, "bin/inh4");
    NUT_CHECK(r == NU_FS_UNTRUSTED, "object-inherit-only ace that lets Users write: UNTRUSTED (rc %d)\n", r);
    swprintf(p, L"%ls\\bin\\inh6", root);
    NUT_CHECK(make_dir_sddl(p, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICIIO;FA;;;S-1-3-1)") != 0, "create a directory whose inherit-only ace is for the creator's group\n");
    r = e->c.iface.dir_trusted(&e->c, "bin/inh6");
    NUT_CHECK(r == NU_FS_UNTRUSTED, "inherit-only ace for CREATOR GROUP: UNTRUSTED (rc %d)\n", r);
    swprintf(p, L"%ls\\bin\\inh5", root);
    if (make_dir_callback_ace(p))
    {
        r = e->c.iface.dir_trusted(&e->c, "bin/inh5");
        NUT_CHECK(r == NU_FS_UNTRUSTED, "an allow ace of a type that is not evaluated (callback): UNTRUSTED (rc %d)\n", r);
    }
    else
        printf("MEAS callback ace: this system does not take one in a DACL (error %lu); that row is not run\n", (unsigned long)GetLastError());

    /* names that carry a path separator or a stream are refused by the backend itself */
    r = e->c.iface.write_new(&e->c, "bin/a:b", (const uint8_t *)"x", 1);
    NUT_CHECK(r == NU_FS_ERR, "a name with a colon is refused (rc %d)\n", r);
    r = e->c.iface.write_new(&e->c, "bin/a\\b", (const uint8_t *)"x", 1);
    NUT_CHECK(r == NU_FS_ERR, "a name with a backslash is refused (rc %d)\n", r);

    /* a file the backend creates is protected from the first moment: nothing is inherited from the directory */
    swprintf(p, L"%ls\\bin\\inh3\\stg", root);
    r = e->c.iface.write_new(&e->c, "bin/inh3/stg", (const uint8_t *)"staged", 6);
    NUT_CHECK(r == NU_FS_OK, "write a file into a directory whose ace inherits read for Users (rc %d)\n", r);
    file_sddl_text(p, sd, sizeof(sd));
    printf("MEAS created file security: %s\n", sd);
    NUT_CHECK(strstr(sd, "D:P") && count_aces(sd) == 2 && strstr(sd, ";;;SY)") && strstr(sd, ";;;BA)") && !strstr(sd, ";;;BU"),
              "a created file has the protected system/administrators DACL, nothing inherited\n");
    r = e->c.iface.write_new(&e->c, "bin/inh1/stg", (const uint8_t *)"staged", 6);
    swprintf(p, L"%ls\\bin\\inh1\\stg", root);
    file_sddl_text(p, sd, sizeof(sd));
    NUT_CHECK(r == NU_FS_OK && count_aces(sd) == 2 && !strstr(sd, ";;;BU"), "a file created below an inherit-only ace for Users does not carry it\n");

    /* a directory created by mkdirs */
    r = e->c.iface.mkdirs(&e->c, "bin/inh3/nd/sub");
    swprintf(p, L"%ls\\bin\\inh3\\nd", root);
    file_sddl_text(p, sd, sizeof(sd));
    printf("MEAS created directory security: %s\n", sd);
    NUT_CHECK(r == NU_FS_OK && strstr(sd, "D:P") && strstr(sd, ";;;SY)") && strstr(sd, ";;;BA)"), "a created directory has an explicit protected DACL (rc %d)\n", r);
    r = e->c.iface.dir_trusted(&e->c, "bin/inh3/nd/sub");
    NUT_CHECK(r == NU_FS_OK, "and it is trusted (rc %d)\n", r);

    /* the file that replaces another one gets the rights of the replaced one; a new name gets the rights of a new file; in the engine directory
     * the rights it was created with */
    r = e->c.iface.write_new(&e->c, "bin/tgt", (const uint8_t *)"old", 3);
    swprintf(p, L"%ls\\bin\\tgt", root);
    {
        PSECURITY_DESCRIPTOR psd = NULL;
        BOOL ok = ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1200a9;;;BU)(A;;0x1200a9;;;WD)", SDDL_REVISION_1, &psd, NULL);
        ok = ok && SetFileSecurityW(p, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, psd);
        LocalFree(psd);
        NUT_CHECK(r == NU_FS_OK && ok, "a target with its own DACL (error %lu)\n", (unsigned long)GetLastError());
    }
    r = e->c.iface.write_new(&e->c, "bin/tgt.new", (const uint8_t *)"new", 3);
    NUT_CHECK(r == NU_FS_OK, "staged file for it (rc %d)\n", r);
    r = e->c.iface.rename(&e->c, "bin/tgt.new", "bin/tgt");
    file_sddl_text(p, sd, sizeof(sd));
    printf("MEAS replaced file security: %s\n", sd);
    NUT_CHECK(r == NU_FS_OK && file_is(e, "bin/tgt", "new") && count_aces(sd) == 4 && strstr(sd, ";;;BU)") && strstr(sd, ";;;WD)") && strstr(sd, "D:P"),
              "the replacing file has the DACL of the file it replaced (rc %d)\n", r);
    /* owner, group and the protected flag stay with the replaced file too: a target owned by Users with a list that is not protected, and the round trip
     * of the text form the journal keeps (get_sd, set_sd) */
    {
        char before[700], after[700], rt[700], hex[NU_SD_HEXMAX + 2];
        WCHAR t2[MAX_PATH], t3[MAX_PATH];
        PSID bu = NULL;
        HANDLE tk = NULL;
        TOKEN_PRIVILEGES tp;
        DWORD er = 1;
        PSECURITY_DESCRIPTOR psd = NULL;
        PACL dacl = NULL;
        BOOL present = FALSE, def = FALSE;

        swprintf(t2, L"%ls\\bin\\tgt2", root);
        swprintf(t3, L"%ls\\bin\\rt3", root);
        r = e->c.iface.write_new(&e->c, "bin/tgt2", (const uint8_t *)"old", 3);
        NUT_CHECK(r == NU_FS_OK, "a second target (rc %d)\n", r);
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tk) && ConvertStringSidToSidA("S-1-5-32-545", &bu))
        {
            tp.PrivilegeCount = 1;
            tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            LookupPrivilegeValueW(NULL, L"SeRestorePrivilege", &tp.Privileges[0].Luid);
            AdjustTokenPrivileges(tk, FALSE, &tp, 0, NULL, NULL);
            if (ConvertStringSecurityDescriptorToSecurityDescriptorA("D:(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1200a9;;;BU)", SDDL_REVISION_1, &psd, NULL) && GetSecurityDescriptorDacl(psd, &present, &dacl, &def))
                er = SetNamedSecurityInfoW(t2, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, bu, NULL, dacl, NULL);
        }
        NUT_CHECK(er == ERROR_SUCCESS, "give the target an owner (Users) and a list that is not protected (error %lu)\n", (unsigned long)er);
        if (psd) LocalFree(psd);
        if (bu) LocalFree(bu);
        if (tk) CloseHandle(tk);
        file_sddl_text(t2, before, sizeof(before));
        r = e->c.iface.write_new(&e->c, "bin/tgt2.new", (const uint8_t *)"new", 3);
        r = r ? r : e->c.iface.rename(&e->c, "bin/tgt2.new", "bin/tgt2");
        file_sddl_text(t2, after, sizeof(after));
        printf("MEAS target before: %s\nMEAS target after the replace: %s\n", before, after);
        NUT_CHECK(r == NU_FS_OK && file_is(e, "bin/tgt2", "new") && !strcmp(before, after) && strstr(after, "O:BU") && !strstr(after, "D:P"),
                  "owner, group and the unprotected list are those of the replaced file (rc %d)\n", r);
        r = e->c.iface.get_sd(&e->c, "bin/tgt2", hex, sizeof(hex));
        NUT_CHECK(r == NU_FS_OK && strlen(hex) > 20, "get_sd of the file (rc %d, %u characters)\n", r, (unsigned)strlen(hex));
        /* rename with the rights given first: the file appears under its new name with exactly the descriptor of the text, replaces nothing, and a
         * text that is not a valid descriptor leaves the file where it was */
        {
            WCHAR t4[MAX_PATH];
            char got[700];

            swprintf(t4, L"%ls\\bin\\rs", root);
            r = e->c.iface.write_new(&e->c, "bin/rs.new", (const uint8_t *)"rs", 2);
            r = r ? r : e->c.iface.rename_sd(&e->c, "bin/rs.new", "bin/rs", hex);
            file_sddl_text(t4, got, sizeof(got));
            NUT_CHECK(r == NU_FS_OK && file_is(e, "bin/rs", "rs") && !strcmp(got, after), "rename_sd: the file has the owner, group and list of the text (rc %d)\n", r);
            r = e->c.iface.write_new(&e->c, "bin/rs2.new", (const uint8_t *)"r2", 2);
            r = r ? r : e->c.iface.rename_sd(&e->c, "bin/rs2.new", "bin/rs", hex);
            NUT_CHECK(r == NU_FS_EXISTS && file_is(e, "bin/rs", "rs") && file_is(e, "bin/rs2.new", "r2"), "rename_sd onto a name that is taken: refused, nothing replaced (rc %d)\n", r);
            r = e->c.iface.rename_sd(&e->c, "bin/rs2.new", "bin/rs3", "zz");
            NUT_CHECK(r == NU_FS_ERR && file_is(e, "bin/rs2.new", "r2"), "rename_sd with text that is not a descriptor: refused, the file stays (rc %d)\n", r);
            r = e->c.iface.rename_sd(&e->c, "bin/rs2.new", "bin/rs3", "0102030405060708090a0b0c0d0e0f10");
            NUT_CHECK(r == NU_FS_ERR && file_is(e, "bin/rs2.new", "r2"), "rename_sd with a block that is not valid: refused, the file stays (rc %d)\n", r);
            /* sd_valid: the text of a real descriptor is valid, anything else the backend would refuse to set is not (nothing is touched) */
            {
                char bad[NU_SD_HEXMAX + 8];
                size_t hl = strlen(hex);

                NUT_CHECK(e->c.iface.sd_valid(&e->c, hex) == 1, "sd_valid: the text of a real descriptor is valid\n");
                NUT_CHECK(!e->c.iface.sd_valid(&e->c, "") && !e->c.iface.sd_valid(&e->c, "zz") && !e->c.iface.sd_valid(&e->c, "0102030405060708090a0b0c0d0e0f10"),
                          "sd_valid: empty, not hex, a block that is not a descriptor: not valid\n");
                strcpy(bad, hex);
                strcat(bad, "00");
                NUT_CHECK(!e->c.iface.sd_valid(&e->c, bad), "sd_valid: a descriptor with a byte more: not valid\n");
                strcpy(bad, hex);
                bad[hl - 1] = '\0';
                NUT_CHECK(!e->c.iface.sd_valid(&e->c, bad), "sd_valid: an odd length: not valid\n");
                bad[hl - 2] = '\0';
                NUT_CHECK(!e->c.iface.sd_valid(&e->c, bad), "sd_valid: a descriptor with a byte less: not valid\n");
                strcpy(bad, hex);
                bad[0] = bad[0] == '0' ? '1' : '0';
                bad[1] = 'f';
                {
                    int v = e->c.iface.sd_valid(&e->c, bad);
                    int ok2 = (v == 0) || (v == 1 && e->c.iface.rename_sd(&e->c, "bin/rs2.new", "bin/rs5", bad) == NU_FS_OK);
                    NUT_CHECK(ok2, "sd_valid agrees with what rename_sd accepts for a changed first byte (valid=%d)\n", v);
                    if (v == 1 && ok2)
                        e->c.iface.rename(&e->c, "bin/rs5", "bin/rs2.new");
                }
            }
            r = e->c.iface.rename_sd(&e->c, "bin/no-such.new", "bin/rs4", hex);
            NUT_CHECK(r == NU_FS_NOENT, "rename_sd of a file that is not there: not found (rc %d)\n", r);
        }
        /* the restore privilege is on only around the call that sets rights: its state after a replace, a set_sd and a rename_sd is what it was before,
         * whether it was off or on */
        for (int want = 0; want < 2; want++)
        {
            HANDLE tk2 = NULL;
            TOKEN_PRIVILEGES tq;
            int before_state = -1, after_state = -1;

            if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tk2))
            {
                tq.PrivilegeCount = 1;
                tq.Privileges[0].Attributes = want ? SE_PRIVILEGE_ENABLED : 0;
                if (LookupPrivilegeValueW(NULL, L"SeRestorePrivilege", &tq.Privileges[0].Luid)
                    && AdjustTokenPrivileges(tk2, FALSE, &tq, 0, NULL, NULL) && GetLastError() == ERROR_SUCCESS)
                    before_state = restore_priv_state(tk2);
            }
            if (before_state < 0)
            {
                printf("MEAS restore privilege: cannot be set to %d here, row not applicable\n", want);
                if (tk2) CloseHandle(tk2);
                continue;
            }
            r = e->c.iface.write_new(&e->c, "bin/pv.new", (const uint8_t *)"pv", 2);
            r = r ? r : e->c.iface.rename(&e->c, "bin/pv.new", "bin/tgt2");
            r = r ? r : e->c.iface.set_sd(&e->c, "bin/tgt2", hex);
            r = r ? r : e->c.iface.write_new(&e->c, "bin/pv2.new", (const uint8_t *)"pv", 2);
            r = r ? r : e->c.iface.rename_sd(&e->c, "bin/pv2.new", want ? "bin/pv2" : "bin/pv3", hex);
            after_state = restore_priv_state(tk2);
            printf("MEAS restore privilege: before %d, after replace, set and rename_sd %d\n", before_state, after_state);
            NUT_CHECK(r == NU_FS_OK && before_state == want && after_state == want, "restore privilege back to %d after the calls (rc %d, now %d)\n", want, r, after_state);
            CloseHandle(tk2);
        }
        /* a staged file whose owner may not be changed by this program is not renamed with the rights it happens to have: the rename is refused */
        {
            PSECURITY_DESCRIPTOR psd2 = NULL;
            WCHAR t5[MAX_PATH];
            HANDLE probe;
            BOOL ok;

            swprintf(t5, L"%ls\\bin\\nw.new", root);
            r = e->c.iface.write_new(&e->c, "bin/nw", (const uint8_t *)"old", 3);
            r = r ? r : e->c.iface.write_new(&e->c, "bin/nw.new", (const uint8_t *)"new", 3);
            ok = ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(A;;0x1701ff;;;BA)", SDDL_REVISION_1, &psd2, NULL)
                 && SetFileSecurityW(t5, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, psd2);
            if (psd2) LocalFree(psd2);
            NUT_CHECK(r == NU_FS_OK && ok, "a staged file that allows write of the list but not of the owner (error %lu)\n", (unsigned long)GetLastError());
            probe = CreateFileW(t5, WRITE_OWNER, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
            if (probe != INVALID_HANDLE_VALUE)
            {
                CloseHandle(probe);
                printf("MEAS the token can open the file for owner write by a privilege: row not applicable\n");
            }
            else
            {
                r = e->c.iface.rename(&e->c, "bin/nw.new", "bin/nw");
                NUT_CHECK(r != NU_FS_OK && file_is(e, "bin/nw", "old") && file_is(e, "bin/nw.new", "new"), "such a staged file is not renamed (rc %d)\n", r);
            }
        }
        e->c.iface.write_new(&e->c, "bin/rt3", (const uint8_t *)"x", 1);
        r = e->c.iface.set_sd(&e->c, "bin/rt3", hex);
        file_sddl_text(t3, rt, sizeof(rt));
        NUT_CHECK(r == NU_FS_OK && !strcmp(rt, after), "set_sd gives another file the same owner, group and list (rc %d)\n", r);
        /* the text comes from a journal: a block that is not exactly one valid self-relative descriptor is refused before any file is opened (a path that
         * does not exist answers "not found" only for a block that passed, "error" for one that did not) */
        {
            BYTE raw[NU_SD_HEXMAX / 2 + 8];
            size_t n = strlen(hex) / 2, nacc = 0, nrej = 0, bad_short = 0, bad_cut = 0;
            char tx[NU_SD_HEXMAX + 8];
            ULONG off_dacl;
            int r2, seen_bad = 0;

            for (size_t i = 0; i < n; i++)
            {
                unsigned v = 0;
                sscanf(hex + 2 * i, "%2x", &v);
                raw[i] = (BYTE)v;
            }
#define SETTEXT(buf, len) do { for (size_t q_ = 0; q_ < (len); q_++) sprintf((buf) + 2 * q_, "%02x", raw2[q_]); } while (0)
            for (size_t cut = 0; cut < n; cut++)                              /* every shorter block */
            {
                BYTE raw2[NU_SD_HEXMAX / 2 + 8];
                memcpy(raw2, raw, n);
                SETTEXT(tx, cut);
                if (cut == 0) { tx[0] = 0; }
                r2 = e->c.real.set_sd(e->c.real.ctx, "bin/no-such-file", tx);
                if (r2 != NU_FS_ERR) bad_cut++;
            }
            NUT_CHECK(bad_cut == 0, "every block shorter than the descriptor is refused (%u accepted of %u)\n", (unsigned)bad_cut, (unsigned)n);
            {
                BYTE raw2[NU_SD_HEXMAX / 2 + 8];
                memcpy(raw2, raw, n);
                raw2[n] = 0;
                SETTEXT(tx, n + 1);
                NUT_CHECK(e->c.real.set_sd(e->c.real.ctx, "bin/no-such-file", tx) == NU_FS_ERR, "a byte after the descriptor: refused\n");
            }
            for (int pass = 0; pass < 2; pass++)                              /* every byte changed, once with all bits and once with the lowest bit */
                for (size_t i = 0; i < n; i++)
                {
                    BYTE raw2[NU_SD_HEXMAX / 2 + 8];
                    memcpy(raw2, raw, n);
                    raw2[i] ^= pass ? 0x01 : 0xff;
                    SETTEXT(tx, n);
                    r2 = e->c.real.set_sd(e->c.real.ctx, "bin/no-such-file", tx);
                    if (r2 == NU_FS_NOENT) nacc++; else if (r2 == NU_FS_ERR) nrej++; else seen_bad++;
                }
            printf("MEAS descriptor text with one byte changed: %u accepted by the check, %u refused, %d other answers\n", (unsigned)nacc, (unsigned)nrej, seen_bad);
            NUT_CHECK(seen_bad == 0 && nrej > 0 && nrej + nacc == 2 * n, "every changed block gets an answer, and the structural changes are refused\n");
            memcpy(&off_dacl, raw + 16, 4);
            {   /* named cases */
                struct { const char *what; size_t at; BYTE v; } c[] = {
                    { "revision 2", 0, 2 }, { "not self-relative", 3, 0 }, { "owner offset 0", 4, 0 }, { "owner offset beyond the block", 5, 0x7f },
                    { "group offset 0", 8, 0 }, { "dacl offset beyond the block", 17, 0x7f }, { "dacl present flag cleared", 2, 0 }
                };
                for (size_t k = 0; k < sizeof(c) / sizeof(c[0]); k++)
                {
                    BYTE raw2[NU_SD_HEXMAX / 2 + 8];
                    memcpy(raw2, raw, n);
                    raw2[c[k].at] = c[k].v;
                    SETTEXT(tx, n);
                    NUT_CHECK(e->c.real.set_sd(e->c.real.ctx, "bin/no-such-file", tx) == NU_FS_ERR, "descriptor with %s: refused\n", c[k].what);
                }
                {   /* an audit list that points at the access list */
                    BYTE raw2[NU_SD_HEXMAX / 2 + 8];
                    memcpy(raw2, raw, n);
                    raw2[2] |= 0x10;
                    memcpy(raw2 + 12, raw + 16, 4);
                    SETTEXT(tx, n);
                    NUT_CHECK(e->c.real.set_sd(e->c.real.ctx, "bin/no-such-file", tx) == NU_FS_ERR, "descriptor with an audit list: refused\n");
                }
                {   /* an owner SID that claims 255 sub-authorities */
                    BYTE raw2[NU_SD_HEXMAX / 2 + 8];
                    ULONG oo;
                    memcpy(raw2, raw, n);
                    memcpy(&oo, raw + 4, 4);
                    raw2[oo + 1] = 0xff;
                    SETTEXT(tx, n);
                    NUT_CHECK(e->c.real.set_sd(e->c.real.ctx, "bin/no-such-file", tx) == NU_FS_ERR, "owner SID with 255 sub-authorities: refused\n");
                }
                {   /* an access list that claims 65535 entries */
                    BYTE raw2[NU_SD_HEXMAX / 2 + 8];
                    memcpy(raw2, raw, n);
                    raw2[off_dacl + 4] = 0xff; raw2[off_dacl + 5] = 0xff;
                    SETTEXT(tx, n);
                    NUT_CHECK(e->c.real.set_sd(e->c.real.ctx, "bin/no-such-file", tx) == NU_FS_ERR, "access list with 65535 entries: refused\n");
                }
            }
#undef SETTEXT
            seen_bad = (int)bad_short;
        }
        NUT_CHECK(e->c.iface.set_sd(&e->c, "bin/no-such-file", hex) == NU_FS_NOENT, "set_sd of a file that is not there: not found\n");
        NUT_CHECK(e->c.iface.set_sd(&e->c, "bin/rt3", "zz") == NU_FS_ERR && e->c.iface.set_sd(&e->c, "bin/rt3", "0102") == NU_FS_ERR, "set_sd refuses text that is not a valid block\n");
        NUT_CHECK(e->c.iface.get_sd(&e->c, "bin/no-such-file", hex, sizeof(hex)) == NU_FS_NOENT, "get_sd of a file that is not there: not found\n");
        NUT_CHECK(e->c.iface.get_sd(&e->c, "bin/tgt2", hex, 8) == NU_FS_ERR, "get_sd into a buffer that is too small: error, not a cut text\n");
    }
    e->c.iface.write_new(&e->c, "bin/fresh.new", (const uint8_t *)"n", 1);
    r = e->c.iface.rename(&e->c, "bin/fresh.new", "bin/fresh");
    swprintf(q, L"%ls\\bin\\fresh", root);
    file_sddl_text(q, sd, sizeof(sd));
    printf("MEAS new name file security: %s\n", sd);
    NUT_CHECK(r == NU_FS_OK && strstr(sd, "D:P") && strstr(sd, ";;;BU)") && strstr(sd, ";;;SY)") && strstr(sd, ";;;BA)") && !strstr(sd, ";;;WD"),
              "a file that replaces nothing: administrators write, users read (rc %d)\n", r);
    e->c.iface.mkdirs(&e->c, "system32/nitro");
    e->c.iface.write_new(&e->c, "system32/nitro/t.tmp", (const uint8_t *)"j", 1);
    r = e->c.iface.rename(&e->c, "system32/nitro/t.tmp", "system32/nitro/t");
    swprintf(q, L"%ls\\system32\\nitro\\t", root);
    file_sddl_text(q, sd, sizeof(sd));
    NUT_CHECK(r == NU_FS_OK && count_aces(sd) == 2 && !strstr(sd, ";;;BU"), "a file renamed inside the engine directory keeps the protected DACL (rc %d)\n", r);
    swprintf(p, L"%ls\\bin\\inh1", root); rm_tree(p);
    swprintf(p, L"%ls\\bin\\inh2", root); rm_tree(p);
    swprintf(p, L"%ls\\bin\\inh3", root); rm_tree(p);
    swprintf(p, L"%ls\\bin\\inh4", root); rm_tree(p);
    swprintf(p, L"%ls\\bin\\inh5", root); rm_tree(p);
    swprintf(p, L"%ls\\bin\\inh6", root); rm_tree(p);
}

/* ---- the rights rows: they read, and make nothing outside the scratch directory ---- */
static void print_rights(const char *label, const WCHAR *path)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    PACL dacl = NULL;
    LPSTR str = NULL;
    DWORD err = GetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &sd);

    if (err)
    {
        printf("MEAS rights %s: cannot be read (error %lu)\n", label, (unsigned long)err);
        return;
    }
    if (ConvertSecurityDescriptorToStringSecurityDescriptorA(sd, SDDL_REVISION_1, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &str, NULL))
    {
        printf("MEAS rights %s: %s\n", label, str);
        LocalFree(str);
    }
    if (dacl)
    {
        static const char *const who[] = { "S-1-3-0", "S-1-3-1" };
        static const char *const nm[] = { "CREATOR OWNER", "CREATOR GROUP" };
        for (DWORD i = 0; i < dacl->AceCount; i++)
        {
            ACE_HEADER *h;
            if (!GetAce(dacl, i, (LPVOID *)&h) || h->AceType != ACCESS_ALLOWED_ACE_TYPE)
                continue;
            for (int k = 0; k < 2; k++)
            {
                PSID t = NULL;
                if (ConvertStringSidToSidA(who[k], &t))
                {
                    if (EqualSid((PSID)&((ACCESS_ALLOWED_ACE *)h)->SidStart, t))
                        printf("MEAS creator-ace %s: %s flags 0x%02x mask 0x%08lx%s\n", label, nm[k], h->AceFlags, (unsigned long)((ACCESS_ALLOWED_ACE *)h)->Mask,
                               (h->AceFlags & INHERIT_ONLY_ACE) ? " (inherit only)" : "");
                    LocalFree(t);
                }
            }
        }
    }
    LocalFree(sd);
}

static void print_device(const char *label, const WCHAR *ntpath)
{
    UNICODE_STRING us;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h;
    NTSTATUS st;
    WCHAR buf[600];

    swprintf(buf, L"%ls", ntpath);
    us.Buffer = buf;
    us.Length = (USHORT)(wcslen(buf) * sizeof(WCHAR));
    us.MaximumLength = us.Length + sizeof(WCHAR);
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE, NULL, NULL);
    st = NtCreateFile(&h, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                      FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(st))
    {
        printf("MEAS device %s: cannot be opened (status 0x%08lx)\n", label, (unsigned long)st);
        return;
    }
    {
        FILE_FS_DEVICE_INFORMATION di;
        union { FILE_FS_ATTRIBUTE_INFORMATION fi; BYTE raw[sizeof(FILE_FS_ATTRIBUTE_INFORMATION) + 64 * sizeof(WCHAR)]; } u;
        NTSTATUS s1 = NtQueryVolumeInformationFile(h, &iosb, &di, sizeof(di), FileFsDeviceInformation);
        NTSTATUS s2 = NtQueryVolumeInformationFile(h, &iosb, &u, sizeof(u), FileFsAttributeInformation);

        printf("MEAS device %s: device type 0x%lx characteristics 0x%lx (query 0x%08lx); file system '%.*ls' attributes 0x%08lx (query 0x%08lx)\n", label,
               NT_SUCCESS(s1) ? (unsigned long)di.DeviceType : 0, NT_SUCCESS(s1) ? (unsigned long)di.Characteristics : 0, (unsigned long)s1,
               NT_SUCCESS(s2) ? (int)(u.fi.FileSystemNameLength / sizeof(WCHAR)) : 0, NT_SUCCESS(s2) ? u.fi.FileSystemName : L"",
               NT_SUCCESS(s2) ? (unsigned long)u.fi.FileSystemAttributes : 0, (unsigned long)s2);
    }
    CloseHandle(h);
}

static void row_rights(void)
{
    WCHAR sys[MAX_PATH], s32[MAX_PATH], w64[MAX_PATH], p[MAX_PATH], q[MAX_PATH];
    const WCHAR *root = layout_root('p');
    wenv e;
    int rc, r;
    HANDLE h;
    static const char *const names[] = { "", "system32", "system32/drivers", "system32/drivers/etc", "syswow64", "inf", "fonts", "bin" };

    printf("== rights (reads; scratch below the system directory: %ls)\n", root);
    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    GetSystemDirectoryW(s32, MAX_PATH);
    /* what the system directories and some system files carry */
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
    {
        WCHAR rel[MAX_PATH];
        swprintf(rel, L"%hs", names[i]);
        for (WCHAR *w = rel; *w; w++) if (*w == L'/') *w = L'\\';
        swprintf(p, L"%ls%ls%ls", sys, rel[0] ? L"\\" : L"", rel);
        if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES)
            print_rights(names[i][0] ? names[i] : "systemroot", p);
    }
    if (GetSystemWow64DirectoryW(w64, MAX_PATH))
        print_rights("syswow64 (api)", w64);
    swprintf(p, L"%ls\\kernel32.dll", s32); print_rights("file system32/kernel32.dll", p);
    swprintf(p, L"%ls\\drivers\\etc\\hosts", s32); print_rights("file system32/drivers/etc/hosts", p);
    swprintf(p, L"%ls\\drivers\\ntfs.sys", s32); print_rights("file system32/drivers/ntfs.sys", p);
    swprintf(p, L"%ls\\notepad.exe", sys); print_rights("file notepad.exe", p);
    swprintf(p, L"%ls\\win.ini", sys); print_rights("file win.ini", p);

    /* what the backend gives what it creates, below the system directory, next to what the system gives by default */
    rc = layout_fresh('p', &e);
    NUT_CHECK(rc == NU_OK, "fresh scratch root below the system directory (%s)\n", nu_code_name(rc));
    if (rc)
        return;
    print_rights("scratch root", root);
    r = e.c.iface.mkdirs(&e.c, "bin/newdir/sub");
    swprintf(p, L"%ls\\bin\\newdir", root); print_rights("backend: new directory", p);
    swprintf(p, L"%ls\\bin\\newdir\\sub", root); print_rights("backend: new subdirectory", p);
    printf("MEAS rights backend mkdirs rc %d, trusted answer for it: %d\n", r, e.c.iface.dir_trusted(&e.c, "bin/newdir/sub"));
    swprintf(p, L"%ls\\bin\\plaindir", root);
    CreateDirectoryW(p, NULL); print_rights("system default: new directory", p);
    swprintf(p, L"%ls\\bin\\plain.txt", root);
    h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    print_rights("system default: new file", p);
    e.c.iface.write_new(&e.c, "bin/new.stage", (const uint8_t *)"n", 1);
    swprintf(p, L"%ls\\bin\\new.stage", root); print_rights("backend: staged file before the rename", p);
    r = e.c.iface.rename(&e.c, "bin/new.stage", "bin/new");
    swprintf(p, L"%ls\\bin\\new", root); print_rights("backend: staged file renamed to a new name", p);
    printf("MEAS rights rename to a new name rc %d\n", r);
    swprintf(p, L"%ls\\bin\\tgt", root);
    h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    print_rights("target before the replace (system default)", p);
    e.c.iface.write_new(&e.c, "bin/tgt.nitro-new", (const uint8_t *)"r", 1);
    r = e.c.iface.rename(&e.c, "bin/tgt.nitro-new", "bin/tgt");
    print_rights("backend: target after the replace", p);
    printf("MEAS rights replace rc %d\n", r);
    swprintf(p, L"%ls\\bin\\tgt2", root);
    swprintf(q, L"%ls\\bin\\src2", root);
    h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    h = CreateFileW(q, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    print_rights("system: target of MoveFileEx before", p);
    print_rights("system: source of MoveFileEx before", q);
    printf("MEAS rights MoveFileEx(replace) %s\n", MoveFileExW(q, p, MOVEFILE_REPLACE_EXISTING) ? "succeeded" : "failed");
    print_rights("system: target of MoveFileEx after", p);
    wenv_close(&e);

    /* what a file system opened over the network reports */
    print_device("C: (local)", L"\\??\\C:\\");
    {
        WCHAR unc[MAX_PATH], nt[MAX_PATH], rootpath[MAX_PATH];
        const WCHAR *tail = sys + 3;                       /* "Windows" of "C:\Windows" */
        nu_w32fs *w = NULL;
        nu_fs *f = NULL;

        swprintf(nt, L"\\??\\UNC\\localhost\\%lc$\\", sys[0]);
        print_device("loopback share (reads only; refused or absent is an answer)", nt);
        swprintf(unc, L"UNC\\localhost\\%lc$\\%ls\\nutest", sys[0], tail);
        swprintf(rootpath, L"%ls", unc);
        rc = nu_fs_win32_open(rootpath, &w, &f);
        printf("MEAS device backend open of the scratch root through the share: %s\n", nu_code_name(rc));
        if (rc == NU_OK)
        {
            printf("MEAS device backend trust answer through the share: %d (7 = untrusted)\n", f->dir_trusted(f->ctx, ""));
            nu_fs_win32_close(w);
        }
    }
}

/* what Windows gives a file that replaces another whose rights differ from its own (reads and writes in the scratch directory only) */
static int set_dacl_sddl(const WCHAR *path, const WCHAR *sddl)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    PACL dacl = NULL;
    BOOL present = FALSE, def = FALSE;
    DWORD er = 1;

    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL) && GetSecurityDescriptorDacl(sd, &present, &dacl, &def))
        er = SetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL, dacl, NULL);
    if (sd) LocalFree(sd);
    return er == ERROR_SUCCESS;
}

static void row_rights2(void)
{
    const WCHAR *root = layout_root('p');
    WCHAR p[MAX_PATH], q[MAX_PATH];
    wenv e;
    int rc;

    printf("== rights2 (scratch below the system directory: %ls)\n", root);
    rc = layout_fresh('p', &e);
    NUT_CHECK(rc == NU_OK, "fresh scratch root below the system directory (%s)\n", nu_code_name(rc));
    if (rc)
        return;
    for (int v = 0; v < 2; v++)
    {
        HANDLE h;
        swprintf(p, L"%ls\\bin\\target%d", root, v);
        swprintf(q, L"%ls\\bin\\source%d", root, v);
        h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = CreateFileW(q, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        printf("MEAS rights2 give the target its own list (system and administrators full, users modify, protected): %s\n",
               set_dacl_sddl(p, L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1301bf;;;BU)") ? "done" : "failed");
        print_rights(v ? "ReplaceFile: target before" : "MoveFileEx: target before", p);
        print_rights(v ? "ReplaceFile: source before" : "MoveFileEx: source before", q);
        if (v)
            printf("MEAS rights2 ReplaceFile %s\n", ReplaceFileW(p, q, NULL, 0, NULL, NULL) ? "succeeded" : "failed");
        else
            printf("MEAS rights2 MoveFileEx(replace) %s\n", MoveFileExW(q, p, MOVEFILE_REPLACE_EXISTING) ? "succeeded" : "failed");
        print_rights(v ? "ReplaceFile: file under the target name after" : "MoveFileEx: file under the target name after", p);
    }
    wenv_close(&e);
}

/* what Windows keeps of a mandatory label and an audit entry (SACL) of the file that is replaced (reads and writes in the scratch directory only) */
static void print_label(const char *label, const WCHAR *path)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    LPSTR str = NULL;
    DWORD err = GetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd);

    if (err)
    {
        printf("MEAS label %s: cannot be read (error %lu)\n", label, (unsigned long)err);
        return;
    }
    if (ConvertSecurityDescriptorToStringSecurityDescriptorA(sd, SDDL_REVISION_1, LABEL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION, &str, NULL))
    {
        printf("MEAS label %s: %s\n", label, str[0] ? str : "(empty)");
        LocalFree(str);
    }
    LocalFree(sd);
}

/* the label and audit list of a file as text ("" when it has none, "?" when it cannot be read) */
static void label_text(const WCHAR *path, char *out, size_t cap)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    LPSTR str = NULL;
    DWORD err = GetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd);

    strcpy(out, "?");
    if (err)
        return;
    if (ConvertSecurityDescriptorToStringSecurityDescriptorA(sd, SDDL_REVISION_1, LABEL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION, &str, NULL))
    {
        strncpy(out, str, cap - 1);
        out[cap - 1] = 0;
        LocalFree(str);
    }
    LocalFree(sd);
}

static int set_sacl_sddl(const WCHAR *path, const WCHAR *sddl)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    PACL sacl = NULL;
    BOOL present = FALSE, def = FALSE;
    DWORD er = 1;

    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL) && GetSecurityDescriptorSacl(sd, &present, &sacl, &def) && present)
        er = SetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION, NULL, NULL, NULL, sacl);
    if (sd) LocalFree(sd);
    printf("MEAS label set error %lu\n", (unsigned long)er);
    return er == ERROR_SUCCESS;
}

static void row_label(void)
{
    const WCHAR *root = layout_root('p');
    WCHAR p[MAX_PATH], q[MAX_PATH];
    wenv e;
    int rc;
    HANDLE tk = NULL;
    TOKEN_PRIVILEGES tp;

    printf("== label (scratch below the system directory: %ls)\n", root);
    rc = layout_fresh('p', &e);
    NUT_CHECK(rc == NU_OK, "fresh scratch root below the system directory (%s)\n", nu_code_name(rc));
    if (rc)
        return;
    /* the audit list can be read and written only with the security privilege, which an elevated administrator holds and has switched off: this program
     * switches it on in its own token for the rest of its run (no policy, right or setting of the system changes) */
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tk))
    {
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        LookupPrivilegeValueW(NULL, L"SeSecurityPrivilege", &tp.Privileges[0].Luid);
        AdjustTokenPrivileges(tk, FALSE, &tp, 0, NULL, NULL);
        printf("MEAS label security privilege enable: error %lu (0 = on)\n", (unsigned long)GetLastError());
        CloseHandle(tk);
    }
    for (int v = 0; v < 2; v++)
    {
        HANDLE h;
        swprintf(p, L"%ls\\bin\\target%d", root, v);
        swprintf(q, L"%ls\\bin\\source%d", root, v);
        h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = CreateFileW(q, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        printf("MEAS label give the target a High mandatory label (no write up) and an audit entry for failed and successful access by Everyone: %s\n",
               set_sacl_sddl(p, L"S:(ML;;NW;;;HI)(AU;SAFA;FA;;;WD)") ? "done" : "failed");
        print_label(v ? "ReplaceFile: target before" : "MoveFileEx: target before", p);
        print_label(v ? "ReplaceFile: source before" : "MoveFileEx: source before", q);
        if (v)
            printf("MEAS label ReplaceFile %s\n", ReplaceFileW(p, q, NULL, 0, NULL, NULL) ? "succeeded" : "failed");
        else
            printf("MEAS label MoveFileEx(replace) %s\n", MoveFileExW(q, p, MOVEFILE_REPLACE_EXISTING) ? "succeeded" : "failed");
        print_label(v ? "ReplaceFile: file under the target name after" : "MoveFileEx: file under the target name after", p);
    }
    /* the call the engine itself makes for a replaced file (the backend's rename). This row runs on our system only and shows what that rename leaves: the
     * file under the target name carries the label and audit list of the SOURCE (here the staged file's: none), not the target's, which is also what the
     * measured MoveFileEx(replace) line of Windows says. The engine's own call was not run on Windows. */
    {
        char before_t[300], before_s[300], after[300];
        int r;

        swprintf(p, L"%ls\\bin\\target2", root);
        swprintf(q, L"%ls\\bin\\target2.stage", root);
        {
            HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        }
        NUT_CHECK(set_sacl_sddl(p, L"S:(ML;;NW;;;HI)(AU;SAFA;FA;;;WD)"), "the target of the engine's rename has a High label and an audit entry\n");
        r = e.c.iface.write_new(&e.c, "bin/target2.stage", (const uint8_t *)"new", 3);
        NUT_CHECK(r == NU_FS_OK, "a staged file\n");
        label_text(p, before_t, sizeof(before_t));
        label_text(q, before_s, sizeof(before_s));
        r = e.c.iface.rename(&e.c, "bin/target2.stage", "bin/target2");
        label_text(p, after, sizeof(after));
        printf("MEAS label engine rename: target before %s | source before %s | under the target name after %s (rc %d)\n", before_t, before_s, after, r);
        NUT_CHECK(r == NU_FS_OK && strstr(before_t, "ML") && strstr(before_t, "AU") && strcmp(before_s, "?") && !strcmp(after, before_s),
                  "the engine's rename leaves the SOURCE's label and audit list under the target name (on ours; the measured MoveFileEx line of Windows says the same, the engine's own call was not run there) (before: target %s, source %s; after: %s)\n", before_t, before_s, after);
    }
    wenv_close(&e);
}


/* ---- the download cache: a directory only administrators can write in, a blob read into memory and verified there ---- */
static void row_cache(void)
{
    wenv e;
    trel r;
    nu_fs *fs;
    const nu_file *f;
    uint8_t *blob = NULL, *got = NULL, *bad;
    size_t bl = 0, gl = 0;
    char path[300], hex[65];
    WCHAR wp[MAX_PATH];
    int rc;

    rc = layout_fresh('h', &e);
    NUT_CHECK(rc == NU_OK, "fresh scratch root (%s)\n", nu_code_name(rc));
    if (rc)
        return;
    fs = &e.c.iface;
    trel_init(&r, 1);
    trel_add(&r, "system32/nutest-a.dll", "A1" PAD, 0);
    f = &r.files[0];
    blob_get(&r, f, &blob, &bl);
    nu_hex(f->blob_sha256, 32, hex);
    snprintf(path, sizeof(path), "cache/blobs/%s", hex);

    rc = nu_cache_read_blob(f, fs, "cache", &got, &gl);
    NUT_CHECK(rc == NU_E_MISSING, "a blob that is not in the cache: not there (%s)\n", nu_code_name(rc));
    NUT_CHECK(fs->dir_trusted(fs->ctx, "cache") == NU_FS_OK && fs->dir_trusted(fs->ctx, "cache/blobs") == NU_FS_OK, "the cache directories were made and only administrators can write in them\n");
    swprintf(wp, L"%ls\\cache\\blobs", layout_root('h'));
    {
        char sd[700];
        file_sddl_text(wp, sd, sizeof(sd));
        printf("MEAS cache blobs directory security: %s\n", sd);
        NUT_CHECK(strstr(sd, "D:P") && strstr(sd, ";;;SY)") && strstr(sd, ";;;BA)") && !strstr(sd, ";;;WD)") && !strstr(sd, "FA;;;BU)") && !strstr(sd, "0x1201bf;;;BU)"),
                  "the blobs directory has an explicit protected list: Users can read it, not write in it, and Everyone has no entry\n");
    }
    NUT_CHECK(fs->write_new(fs->ctx, path, blob, bl) == NU_FS_OK, "put the blob into the cache\n");
    rc = nu_cache_read_blob(f, fs, "cache", &got, &gl);
    NUT_CHECK(rc == NU_OK && gl == bl && !memcmp(got, blob, bl), "the blob is read back and verified (%s)\n", nu_code_name(rc));
    free(got); got = NULL;
    rc = nu_cache_verify_blob(f, fs, "cache");
    NUT_CHECK(rc == NU_OK, "verify (%s)\n", nu_code_name(rc));

    bad = malloc(bl + 200);
    memcpy(bad, blob, bl);
    bad[bl / 2] ^= 0x40;                                           /* one byte of the same size */
    fs->remove(fs->ctx, path);
    fs->write_new(fs->ctx, path, bad, bl);
    rc = nu_cache_read_blob(f, fs, "cache", &got, &gl);
    NUT_CHECK(rc == NU_E_BLOB_HASH && !got, "a changed byte: refused (%s)\n", nu_code_name(rc));
    memcpy(bad, blob, bl);
    fs->remove(fs->ctx, path);
    fs->write_new(fs->ctx, path, bad, bl - 1);
    rc = nu_cache_read_blob(f, fs, "cache", &got, &gl);
    NUT_CHECK(rc == NU_E_BLOB_SIZE && !got, "one byte short: refused (%s)\n", nu_code_name(rc));
    memset(bad + bl, 0x41, 200);
    fs->remove(fs->ctx, path);
    fs->write_new(fs->ctx, path, bad, bl + 1);
    rc = nu_cache_read_blob(f, fs, "cache", &got, &gl);
    NUT_CHECK(rc == NU_E_BLOB_SIZE && !got, "one byte more: refused (%s)\n", nu_code_name(rc));
    fs->remove(fs->ctx, path);
    fs->write_new(fs->ctx, path, bad, bl + 200);
    rc = nu_cache_read_blob(f, fs, "cache", &got, &gl);
    NUT_CHECK(rc == NU_E_BLOB_SIZE && !got, "much larger: refused without reading all of it (%s)\n", nu_code_name(rc));
    fs->remove(fs->ctx, path);
    fs->write_new(fs->ctx, path, (const uint8_t *)"", 0);
    rc = nu_cache_read_blob(f, fs, "cache", &got, &gl);
    NUT_CHECK(rc == NU_E_BLOB_SIZE && !got, "an empty file: refused (%s)\n", nu_code_name(rc));
    free(bad);

    /* a bytes copy stays what it was verified as, whatever happens to the file afterwards */
    fs->remove(fs->ctx, path);
    fs->write_new(fs->ctx, path, blob, bl);
    rc = nu_cache_read_blob(f, fs, "cache", &got, &gl);
    fs->remove(fs->ctx, path);
    fs->write_new(fs->ctx, path, (const uint8_t *)"changed afterwards", 18);
    NUT_CHECK(rc == NU_OK && nu_verify_blob(f, got, gl, NULL, NULL) == NU_OK, "the bytes that were read still verify after the file was changed\n");
    free(got); got = NULL;

    /* a cache directory that others can write in is refused, and nothing is made in it */
    swprintf(wp, L"%ls\\squat", layout_root('h'));
    NUT_CHECK(make_dir_sddl(wp, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;WD)") != 0, "a directory that Everyone can write in\n");
    rc = nu_cache_read_blob(f, fs, "squat", &got, &gl);
    NUT_CHECK(rc == NU_E_DIR_REFUSED && !got, "it is refused as the cache (%s)\n", nu_code_name(rc));
    NUT_CHECK(fs->dir_trusted(fs->ctx, "squat/blobs") == NU_FS_NOENT, "and nothing was made in it\n");
    /* a blobs directory that others can write in, below a cache directory that is fine */
    swprintf(wp, L"%ls\\c2", layout_root('h'));
    NUT_CHECK(make_dir_sddl(wp, SDDL_ADMIN_ONLY) != 0, "a cache directory that is fine\n");
    swprintf(wp, L"%ls\\c2\\blobs", layout_root('h'));
    NUT_CHECK(make_dir_sddl(wp, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x100002;;;BU)") != 0, "its blobs directory that Users can add files to\n");
    rc = nu_cache_read_blob(f, fs, "c2", &got, &gl);
    NUT_CHECK(rc == NU_E_DIR_REFUSED && !got, "refused (%s)\n", nu_code_name(rc));
    /* a junction in place of the blobs directory */
    {
        DWORD err;
        swprintf(wp, L"%ls\\c3", layout_root('h'));
        make_dir_sddl(wp, SDDL_ADMIN_ONLY);
        swprintf(wp, L"%ls\\c3\\blobs", layout_root('h'));
        err = make_junction(wp, layout_root('h'));
        if (err)
            printf("MEAS cache: a junction cannot be made here (%lu); that row is not run\n", (unsigned long)err);
        else
        {
            rc = nu_cache_read_blob(f, fs, "c3", &got, &gl);
            NUT_CHECK(rc != NU_OK && rc != NU_E_BLOB_HASH && !got, "a junction in place of the blobs directory: not used (%s)\n", nu_code_name(rc));
        }
    }
    free(blob);
    trel_free(&r);
    wenv_close(&e);
}

/* ---- the commands of the update program, on a scratch root (the ones that need a mirror are only refused here: there is no mirror) ---- */
static char g_cmd_out[8192];

static void cmd_collect(void *ctx, const char *line)
{
    (void)ctx;
    if (strlen(g_cmd_out) + strlen(line) + 2 < sizeof(g_cmd_out))
    {
        strcat(g_cmd_out, line);
        strcat(g_cmd_out, "\n");
    }
}

static int cmd_run(const nu_cmd_cfg *base, int which, int arg)
{
    int rc = -1;

    g_cmd_out[0] = 0;
    switch (which)
    {
        case 0: rc = nu_cmd_check(base, NULL); break;
        case 1: rc = nu_cmd_download(base, NULL); break;
        case 2: rc = nu_cmd_apply(base, NULL); break;
        case 3: rc = nu_cmd_repair(base, NULL); break;
        case 4: rc = nu_cmd_verify(base); break;
        case 5: rc = nu_cmd_hold(base, arg); break;
        case 6: rc = nu_cmd_rollback(base); break;
        case 7: rc = nu_cmd_forget_state(base); break;
    }
    return rc;
}

/* A system volume that is not NTFS: every command that changes the system says the one line and ends with its own exit code, nothing is made; the
 * read-only commands answer as before. nitro is the engine directory of cfg's scratch root, absent on entry. */
static void cmd_not_ntfs(const nu_cmd_cfg *cfg, const char *fsname, const WCHAR *nitro)
{
    static const struct { int which, arg; const char *name; } changing[] =
    {
        { 0, 0, "check" }, { 1, 0, "download" }, { 2, 0, "apply" }, { 3, 0, "repair" }, { 5, 1, "hold on" }, { 5, 0, "hold off" },
        { 6, 0, "rollback" }, { 7, 0, "forget-state" }
    };
    char line[160];
    int rc;

    _snprintf(line, sizeof(line) - 1, "Updates need a system volume formatted with NTFS; this system uses %s.\n", fsname);
    line[sizeof(line) - 1] = 0;
    for (unsigned k = 0; k < sizeof(changing) / sizeof(changing[0]); k++)
    {
        rc = cmd_run(cfg, changing[k].which, changing[k].arg);
        NUT_CHECK(rc == NU_CMD_NOT_NTFS && !strcmp(g_cmd_out, line), "%s on %s: the one line and exit 15 (exit %d: %s)\n", changing[k].name, fsname, rc, g_cmd_out);
        NUT_CHECK(GetFileAttributesW(nitro) == INVALID_FILE_ATTRIBUTES, "...and no engine directory was made\n");
    }
    rc = cmd_run(cfg, 5, -1);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "not set"), "hold without an argument on %s still answers (exit %d: %s)\n", fsname, rc, g_cmd_out);
    rc = cmd_run(cfg, 4, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "nothing is installed"), "verify on %s still answers (exit %d: %s)\n", fsname, rc, g_cmd_out);
    NUT_CHECK(GetFileAttributesW(nitro) == INVALID_FILE_ATTRIBUTES, "...and they made nothing either\n");
}

/* The value as the registry holds it, read from a scratch key in place of the session manager's: every type, a value that is not there, one that is
 * longer than the program reads and a key that cannot be opened. cfg is a build with a root. */
static void cmd_boot_list_values(const nu_cmd_cfg *cfg)
{
    static const WCHAR key[] = L"SOFTWARE\\ReactOS\\Nitro\\UpdateTestBootList";
    static const WCHAR with[] = L"autocheck autochk *\0nitro-bootrec\0", without[] = L"autocheck autochk *\0";
    static WCHAR huge[40000];
    static const DWORD number = 1;
    static const struct { DWORD type; const void *data; DWORD size; int want; const char *say; const char *what; } row[] =
    {
        { REG_MULTI_SZ, with, sizeof(with), NU_BOOT_STEP_OK, "", "a list with the step" },
        { REG_MULTI_SZ, without, sizeof(without), NU_BOOT_STEP_NOT_LISTED, "has no nitro-bootrec", "a list without it" },
        { REG_MULTI_SZ, with, sizeof(with) - 2 * sizeof(WCHAR), NU_BOOT_STEP_OK, "", "a list stored without its final zeros" },
        { REG_SZ, L"nitro-bootrec", sizeof(L"nitro-bootrec"), NU_BOOT_STEP_OK, "", "a single string that is the step" },
        { REG_SZ, L"autocheck autochk *", sizeof(L"autocheck autochk *"), NU_BOOT_STEP_WRONG_TYPE, "has type 1", "a single string that is not" },
        { REG_DWORD, &number, sizeof(number), NU_BOOT_STEP_WRONG_TYPE, "has type 4", "a number" },
        { REG_MULTI_SZ, huge, sizeof(huge), NU_BOOT_STEP_UNREADABLE, "cannot be read (BootExecute, error 234)", "a value longer than is read" },
    };
    char text[NU_BOOT_STEP_TEXT];
    HKEY k;
    int rc;

    for (size_t i = 0; i < sizeof(huge) / sizeof(huge[0]) - 2; i++)
        huge[i] = L'x';
    nu_cmd_test_boot_list = NULL;
    nu_cmd_test_boot_key = key;
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, key);

    rc = nu_cmd_boot_step(text, sizeof(text));
    NUT_CHECK(rc == NU_BOOT_STEP_UNREADABLE && strstr(text, "cannot be read (BootExecute, error 2)"), "a key that cannot be opened (%d: %s)\n", rc, text);
    rc = cmd_run(cfg, 2, 0);
    NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "refused: restart the computer") && strstr(g_cmd_out, "cannot be read") && !strstr(g_cmd_out, "ISO"),
              "apply is refused with its own sentence (exit %d: %s)\n", rc, g_cmd_out);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, key, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k, NULL) != ERROR_SUCCESS)
    {
        NUT_CHECK(0, "cannot make the scratch key\n");
        nu_cmd_test_boot_key = NULL;
        return;
    }
    rc = nu_cmd_boot_step(text, sizeof(text));
    NUT_CHECK(rc == NU_BOOT_STEP_NOT_LISTED, "a key without the value (%d: %s)\n", rc, text);
    for (unsigned i = 0; i < sizeof(row) / sizeof(row[0]); i++)
    {
        RegSetValueExW(k, L"BootExecute", 0, row[i].type, row[i].data, row[i].size);
        rc = nu_cmd_boot_step(text, sizeof(text));
        NUT_CHECK(rc == row[i].want && (row[i].say[0] ? strstr(text, row[i].say) != NULL : !text[0]), "%s (%d: %s)\n", row[i].what, rc, text);
    }
    RegCloseKey(k);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, key);
    nu_cmd_test_boot_key = NULL;
}

/* The step before the logon: a list without it makes apply, repair and rollback refuse with one sentence before anything is made or written, the
 * commands that only look answer as before. cfg's scratch root has release 2 installed and everything as recorded. */
static void cmd_no_boot_step(const nu_cmd_cfg *cfg, const WCHAR *root)
{
    static const struct { const WCHAR *list; const char *what; } without[] =
    {
        { L"\0", "an empty list" },
        { L"autocheck autochk *\0", "the list without the step" },
        { L"autocheck autochk *\0nitro-bootrec2\0", "another program's name that begins the same" },
        { L"autocheck nitro-bootrec\0", "the name inside another entry" },
    };
    static const struct { int which; const char *name; } refused[] = { { 2, "apply" }, { 3, "repair" }, { 6, "rollback" } };
    static const uint8_t no_mirror[] = "never read";
    const WCHAR *was = nu_cmd_test_boot_list;
    nu_cmd_cfg c = *cfg;
    WCHAR journal[MAX_PATH], lock[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA before, after;
    char text[NU_BOOT_STEP_TEXT];
    int rc;

    c.root = no_mirror;                     /* a build with a root; the refusal comes before it is parsed or a mirror is asked */
    c.root_len = sizeof(no_mirror) - 1;
    swprintf(journal, L"%ls\\system32\\nitro\\journal", root);
    swprintf(lock, L"%ls\\system32\\nitro\\lock", root);
    NUT_CHECK(GetFileAttributesExW(journal, GetFileExInfoStandard, &before), "the journal of the installed release is there (%lu)\n", GetLastError());
    DeleteFileW(lock);
    for (unsigned i = 0; i < sizeof(without) / sizeof(without[0]); i++)
    {
        nu_cmd_test_boot_list = without[i].list;
        NUT_CHECK(nu_cmd_boot_step(text, sizeof(text)) == NU_BOOT_STEP_NOT_LISTED, "%s: not registered (%s)\n", without[i].what, text);
        for (unsigned k = 0; k < sizeof(refused) / sizeof(refused[0]); k++)
        {
            rc = cmd_run(&c, refused[k].which, 0);
            NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "BootExecute has no nitro-bootrec") && strstr(g_cmd_out, "ISO of this release or a newer one"),
                      "%s with %s: refused (exit %d: %s)\n", refused[k].name, without[i].what, rc, g_cmd_out);
        }
    }
    NUT_CHECK(GetFileAttributesW(lock) == INVALID_FILE_ATTRIBUTES && GetFileAttributesExW(journal, GetFileExInfoStandard, &after)
              && after.nFileSizeLow == before.nFileSizeLow && !CompareFileTime(&after.ftLastWriteTime, &before.ftLastWriteTime),
              "the refused commands took no lock and wrote no journal\n");
    rc = cmd_run(&c, 4, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "release 2") && !strstr(g_cmd_out, "BootExecute"), "verify without the step answers as before (exit %d: %s)\n", rc, g_cmd_out);
    rc = cmd_run(&c, 5, -1);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "not set"), "hold without the step answers as before (exit %d: %s)\n", rc, g_cmd_out);
    rc = cmd_run(&c, 0, 0);
    NUT_CHECK(!strstr(g_cmd_out, "BootExecute"), "check is not refused for the step (exit %d: %s)\n", rc, g_cmd_out);
    nu_cmd_test_boot_list = L"autocheck autochk *\0NITRO-BOOTREC\0";
    NUT_CHECK(nu_cmd_boot_step(text, sizeof(text)) == NU_BOOT_STEP_OK && !text[0], "the step in another letter case is registered\n");
    rc = cmd_run(&c, 2, 0);
    NUT_CHECK(!strstr(g_cmd_out, "BootExecute"), "...and apply goes on to its next question (exit %d: %s)\n", rc, g_cmd_out);
    cmd_boot_list_values(&c);
    nu_cmd_test_boot_list = was;
}

/* ---- the transport against a mirror of its own on the loopback ---- */
/* The stub serves the files below origin/ of one test vector. One path at a time can be given another status, and the paths asked for are kept. */
static struct
{
    SOCKET          s;
    unsigned short  port;
    const nu_vec   *v;
    char            path[128];
    int             status;
    char            asked[2048];
    CRITICAL_SECTION lock;
} g_stub;

static void stub_set(const char *path, int status)
{
    EnterCriticalSection(&g_stub.lock);
    strcpy(g_stub.path, path);
    g_stub.status = status;
    g_stub.asked[0] = 0;
    LeaveCriticalSection(&g_stub.lock);
}

static DWORD WINAPI stub_thread(void *arg)
{
    for (;;)
    {
        SOCKET c = accept(g_stub.s, NULL, NULL);
        char req[2048], head[256], name[600], *path, *end;
        const nu_vfile *f = NULL;
        int n = 0, r, status;

        if (c == INVALID_SOCKET)
            return 0;
        while (n < (int)sizeof(req) - 1 && (r = recv(c, req + n, sizeof(req) - 1 - n, 0)) > 0)
        {
            n += r;
            req[n] = 0;
            if (strstr(req, "\r\n\r\n"))
                break;
        }
        req[n] = 0;
        if (!strncmp(req, "CONNECT ", 8))
        {
            /* the stub as a proxy that does not open the tunnel; a negative status: with an empty body */
            EnterCriticalSection(&g_stub.lock);
            strcat(g_stub.asked, " CONNECT ");
            status = g_stub.status;
            LeaveCriticalSection(&g_stub.lock);
            sprintf(head, "HTTP/1.1 %d X\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s", status < 0 ? -status : status, status < 0 ? 0 : 1,
                    status < 0 ? "" : "x");
            send(c, head, (int)strlen(head), 0);
        }
        else if (!strncmp(req, "GET /", 5) && (end = strchr(req + 5, ' ')) && end - (req + 5) < 500)
        {
            *end = 0;
            path = req + 5;
            EnterCriticalSection(&g_stub.lock);
            if (strlen(g_stub.asked) + strlen(path) + 3 < sizeof(g_stub.asked))
            {
                strcat(g_stub.asked, " ");
                strcat(g_stub.asked, path);
                strcat(g_stub.asked, " ");
            }
            status = !strcmp(path, g_stub.path) ? g_stub.status : 0;
            LeaveCriticalSection(&g_stub.lock);
            if (status == -1)
                Sleep(6000);                    /* longer than the client waits */
            if (status == -200 || status == -1)
            {
                status = 200;                   /* a 200 with nothing in it */
                f = NULL;
            }
            else if (!status)
            {
                sprintf(name, "origin/%s", path);
                f = nu_vec_find(g_stub.v, name);
                status = f ? 200 : 404;
            }
            else if (status == 200)
            {
                sprintf(name, "origin/%s", "channels/test.json");
                f = nu_vec_find(g_stub.v, name);
            }
            sprintf(head, "HTTP/1.1 %d X\r\n%sContent-Length: %u\r\nConnection: close\r\n\r\n", status,
                    status == 302 ? "Location: http://127.0.0.1:1/\r\n" : "", status == 200 && f ? (unsigned)f->len : 0);
            send(c, head, (int)strlen(head), 0);
            if (status == 200 && f)
                send(c, (const char *)f->data, (int)f->len, 0);
        }
        shutdown(c, SD_SEND);
        while (recv(c, head, sizeof(head), 0) > 0)
            ;
        closesocket(c);
    }
}

static SOCKET loopback_socket(unsigned short *port)
{
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    int l = sizeof(a);

    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (s == INVALID_SOCKET || bind(s, (struct sockaddr *)&a, sizeof(a)) || getsockname(s, (struct sockaddr *)&a, &l))
        return INVALID_SOCKET;
    *port = ntohs(a.sin_port);
    return s;
}

/* a file from the testdata directory next to this program */
static uint8_t *testdata(const char *name, size_t *len)
{
    char path[MAX_PATH + 64], *s;
    HANDLE h;
    DWORD n, got = 0;
    uint8_t *b;

    GetModuleFileNameA(NULL, path, MAX_PATH);
    s = strrchr(path, '\\');
    if (s)
        s[1] = 0;
    strcat(path, "testdata\\");
    strcat(path, name);
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return NULL;
    n = GetFileSize(h, NULL);
    b = calloc(1, (size_t)n + 1);
    if (b && (!ReadFile(h, b, n, &got, NULL) || got != n))
    {
        free(b);
        b = NULL;
    }
    CloseHandle(h);
    *len = n;
    return b;
}

/* the pinned root of a vector with its mirror list replaced by the stub, plain http permitted (its keys are listed test keys) */
static char *stub_root(const nu_vfile *pr, unsigned short port)
{
    char *in = calloc(1, pr->len + 1), *out = calloc(1, pr->len + 256), *m, *a, *b;

    memcpy(in, pr->data, pr->len);
    m = strstr(in, "\"mirrors\"");
    a = m ? strchr(m, '[') : NULL;
    b = a ? strchr(a, ']') : NULL;
    if (in[0] != '{' || !b)
    {
        free(in);
        free(out);
        return NULL;
    }
    a[1] = 0;
    sprintf(out, "{\"allow_insecure_transport\": true,%s\"http://127.0.0.1:%u/\"%s", in + 1, port, b);
    free(in);
    return out;
}

/* From the record in the registry through check, apply, verify and repair of the update program: release 2 of the vector has a file of
 * the component "games" beside a file of the system. Only on a system that has no component record (a throwaway guest). */
static void row_leftout_cmd(const WCHAR *root, const char *const *idp, size_t nids, int64_t now)
{
    static const WCHAR base[] = L"SOFTWARE\\ReactOS\\Nitro\\Components";
    static const WCHAR games[] = L"SOFTWARE\\ReactOS\\Nitro\\Components\\games";
    size_t plen = 0;
    uint8_t *pack = testdata("nitro-update-leftout.nuv", &plen);
    nu_vecset set;
    const nu_vfile *pr;
    char *rootjson;
    nu_cmd_cfg cfg;
    wenv e;
    HKEY k;
    DWORD val = 0;
    WCHAR sol[MAX_PATH], hello[MAX_PATH];
    int rc;

    printf("== cmd with a component that is not installed\n");
    NUT_CHECK(pack && nu_vec_unpack(pack, plen, &set) && set.n == 1, "the vector is read\n");
    if (!pack || set.n != 1)
        return;
    pr = nu_vec_find(&set.v[0], "pinned-root.json");
    rootjson = pr ? stub_root(pr, g_stub.port) : NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, base, 0, KEY_READ, &k) == ERROR_SUCCESS)
    {
        RegCloseKey(k);
        printf("left-out commands: this system has a component record, nothing done\n");
        free(rootjson);
        return;
    }
    rc = layout_fresh('h', &e);
    NUT_CHECK(rootjson && rc == NU_OK, "a root for the loopback mirror and a fresh scratch root\n");
    if (!rootjson || rc)
    {
        free(rootjson);
        return;
    }
    wenv_close(&e);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, games, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS)
    {
        NUT_CHECK(0, "cannot make the record\n");
        free(rootjson);
        return;
    }
    RegSetValueExW(k, L"Installed", 0, REG_DWORD, (const BYTE *)&val, sizeof(val));
    g_stub.v = &set.v[0];
    stub_set("", 0);
    memset(&cfg, 0, sizeof(cfg));
    cfg.root = (const uint8_t *)rootjson;
    cfg.root_len = strlen(rootjson);
    cfg.sysdir = root;
    cfg.say = cmd_collect;
    cfg.test_ids = idp;
    cfg.ntest_ids = nids;
    cfg.now = now;
    cfg.channel = "test";
    swprintf(sol, L"%ls\\system32\\sol.exe", root);
    swprintf(hello, L"%ls\\system32\\hello.txt", root);
    DeleteFileW(sol);
    DeleteFileW(hello);

    rc = cmd_run(&cfg, 0, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "1 file(s) of 2 differ") && strstr(g_cmd_out, "not installed (games)"), "check (exit %d: %s)\n", rc, g_cmd_out);
    rc = cmd_run(&cfg, 2, 0);
    NUT_CHECK(rc == NU_CMD_OK && GetFileAttributesW(hello) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(sol) == INVALID_FILE_ATTRIBUTES,
              "apply adds the file of the system only (exit %d: %s)\n", rc, g_cmd_out);
    rc = cmd_run(&cfg, 4, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "0 missing, 0 changed"), "verify (exit %d: %s)\n", rc, g_cmd_out);
    rc = cmd_run(&cfg, 3, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "nothing to repair") && GetFileAttributesW(sol) == INVALID_FILE_ATTRIBUTES, "repair adds nothing (exit %d: %s)\n", rc, g_cmd_out);
    val = 1;                                            /* the component is installed again, its file is not there yet */
    RegSetValueExW(k, L"Installed", 0, REG_DWORD, (const BYTE *)&val, sizeof(val));
    rc = cmd_run(&cfg, 4, 0);
    NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "1 missing") && strstr(g_cmd_out, "system32/sol.exe"), "verify with the component installed (exit %d: %s)\n", rc, g_cmd_out);
    rc = cmd_run(&cfg, 0, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "1 file(s) of 2 differ"), "check offers it (exit %d: %s)\n", rc, g_cmd_out);
    rc = cmd_run(&cfg, 3, 0);
    NUT_CHECK(rc == NU_CMD_OK && GetFileAttributesW(sol) != INVALID_FILE_ATTRIBUTES, "repair puts it there (exit %d: %s)\n", rc, g_cmd_out);

    RegCloseKey(k);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, games);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, base);
    free(rootjson);
}

static void row_engine_cmd(const WCHAR *root, const char *const *idp, size_t nids);
static void row_fresh_cmd(const WCHAR *root, const char *const *idp, size_t nids, int64_t now);

static void row_net(const WCHAR *root)
{
    static const struct { int status, want, failed; } st_[] =
    {
        { 200, NU_OK, 0 }, { 404, NU_E_MISSING, 0 }, { 410, NU_E_MISSING, 0 },
        { 302, NU_E_UNREACHABLE, 1 }, { 403, NU_E_UNREACHABLE, 1 }, { 500, NU_E_UNREACHABLE, 1 }, { 503, NU_E_UNREACHABLE, 1 },
    };
    static const struct { int status, want; } chain[] =
    {
        { 404, NU_OK }, { 410, NU_OK }, { 500, NU_E_UNREACHABLE }, { 403, NU_E_UNREACHABLE }, { 302, NU_E_UNREACHABLE }, { -200, NU_E_ROOT_CHAIN_SIG },
    };
    size_t plen = 0, ilen = 0, nids = 0, i;
    uint8_t *pack = testdata("nitro-update-test-vectors.nuv", &plen), *ids = testdata("nitro-update-test-key-ids.txt", &ilen);
    const char *idp[64];
    nu_vecset set;
    const nu_vec *good = NULL;
    const nu_vfile *pr;
    char *rootjson, *mirror_url, url[64], *tok;
    const char *mirrors[1];
    nu_net *net;
    WSADATA wsa;
    HANDLE th;
    int64_t now = 0;
    unsigned short dead = 0;
    SOCKET ds;

    printf("== net (a mirror on the loopback)\n");
    NUT_CHECK(pack && ids && nu_vec_unpack(pack, plen, &set), "the test data is read\n");
    if (!pack || !ids)
        return;
    for (i = 0; i < set.n; i++)
        if (!strcmp(set.v[i].name, "01-good"))
            good = &set.v[i];
    for (tok = strtok((char *)ids, "\r\n"); tok; tok = strtok(NULL, "\r\n"))
        if (tok[0] != '#' && strlen(tok) == 16 && nids < 64)
            idp[nids++] = tok;
    pr = good ? nu_vec_find(good, "pinned-root.json") : NULL;
    NUT_CHECK(pr && nids, "vector 01-good and the test key ids\n");
    if (!pr || !nids || WSAStartup(MAKEWORD(2, 2), &wsa))
        return;
    InitializeCriticalSection(&g_stub.lock);
    g_stub.v = good;
    g_stub.s = loopback_socket(&g_stub.port);
    NUT_CHECK(g_stub.s != INVALID_SOCKET && !listen(g_stub.s, 8), "a mirror listens on the loopback\n");
    th = CreateThread(NULL, 0, stub_thread, NULL, 0, NULL);
    sprintf(url, "http://127.0.0.1:%u/", g_stub.port);
    mirror_url = url;
    mirrors[0] = mirror_url;
    net = nu_net_new(mirrors, 1, 1, 10000);

    /* only 404 and 410 say "not there"; every other failure says that the mirror did not answer */
    for (i = 0; i < sizeof(st_) / sizeof(st_[0]); i++)
    {
        uint8_t *d = NULL;
        size_t n = 0;
        int tf = -1, rc;

        stub_set("x", st_[i].status);
        rc = nu_net_fetch_from(net, 0, "x", 1 << 20, &d, &n, &tf);
        NUT_CHECK(rc == st_[i].want && tf == st_[i].failed, "status %d: %s, transport failed %d\n", st_[i].status, nu_code_name(rc), tf);
        if (rc == NU_OK)
            free(d);
    }
    nu_net_free(net);
    ds = loopback_socket(&dead);
    closesocket(ds);
    sprintf(url, "http://127.0.0.1:%u/", dead);
    net = nu_net_new(mirrors, 1, 1, 10000);
    {
        uint8_t *d = NULL;
        size_t n = 0;
        int tf = 0, rc = nu_net_fetch_from(net, 0, "x", 100, &d, &n, &tf);

        NUT_CHECK(rc == NU_E_UNREACHABLE && tf, "a mirror that refuses the connection: %s\n", nu_code_name(rc));
    }
    nu_net_free(net);

    /* the walk over the root versions ends on "not there" only: a mirror that fails at the next root does not get its metadata accepted */
    sprintf(url, "http://127.0.0.1:%u/", g_stub.port);
    nu_parse_ts("2026-11-12T12:00:00Z", &now);
    net = nu_net_new(mirrors, 1, 1, 10000);
    for (i = 0; i < sizeof(chain) / sizeof(chain[0]); i++)
    {
        nu_state st;
        nu_verified ver;
        size_t used = 0;
        char log[512];
        int rc;

        memset(&st, 0, sizeof(st));
        stub_set("root/2.root.json", chain[i].status);
        rc = nu_net_check(net, pr->data, pr->len, &st, "test", now, &ver, &used, log, sizeof(log));
        NUT_CHECK(rc == chain[i].want && (strstr(g_stub.asked, " channels/test.json ") != NULL) == (chain[i].want == NU_OK),
                  "status %d for the next root: %s (asked:%s)\n", chain[i].status, nu_code_name(rc), g_stub.asked);
        nu_verified_free(&ver);
    }
    nu_net_free(net);

    /* a mirror that does not answer in time has not said that there is no next root */
    net = nu_net_new(mirrors, 1, 1, 2000);
    {
        nu_state st;
        nu_verified ver;
        size_t used = 0;
        char log[512];
        int rc;

        memset(&st, 0, sizeof(st));
        stub_set("root/2.root.json", -1);
        rc = nu_net_check(net, pr->data, pr->len, &st, "test", now, &ver, &used, log, sizeof(log));
        NUT_CHECK(rc == NU_E_UNREACHABLE && !strstr(g_stub.asked, "channels/"), "no answer for the next root in time: %s (asked:%s)\n", nu_code_name(rc), g_stub.asked);
        nu_verified_free(&ver);
    }
    nu_net_free(net);

    /* "not there" for an https mirror counts only from the mirror: what a proxy says to the request for a tunnel does not */
    {
        static const int answers[] = { 404, 410, -404, -410 };
        static const char *const secure[] = { "https://mirror.invalid/" };
        char proxy[64];

        net = nu_net_new(secure, 1, 0, 10000);
        sprintf(proxy, "127.0.0.1:%u", g_stub.port);
        NUT_CHECK(net && nu_net_test_proxy(net, proxy), "a mirror asked through a proxy\n");
        for (i = 0; net && i < sizeof(answers) / sizeof(answers[0]); i++)
        {
            uint8_t *d = NULL;
            size_t n = 0;
            int tf = 0, rc;

            stub_set("", answers[i]);
            rc = nu_net_fetch_from(net, 0, "root/2.root.json", 1 << 20, &d, &n, &tf);
            NUT_CHECK(rc == NU_E_UNREACHABLE && tf && strstr(g_stub.asked, " CONNECT "), "the proxy answers %d to the tunnel request: %s\n", answers[i], nu_code_name(rc));
        }
        nu_net_free(net);
    }

    /* the channel a command asks for: the one named, else the one of the image, else "stable" */
    rootjson = stub_root(pr, g_stub.port);
    NUT_CHECK(rootjson != NULL, "a root that names the loopback mirror\n");
    if (rootjson)
    {
        static const struct { const char *image, *named, *asked; } ch[] =
        {
            { NULL, NULL, " channels/stable.json " },
            { "test", NULL, " channels/test.json " },
            { "test", "beta", " channels/beta.json " },
        };

        for (i = 0; i < sizeof(ch) / sizeof(ch[0]); i++)
        {
            nu_cmd_cfg cfg;
            wenv e;

            if (layout_fresh('h', &e))
                break;
            wenv_close(&e);
            memset(&cfg, 0, sizeof(cfg));
            cfg.root = (const uint8_t *)rootjson;
            cfg.root_len = strlen(rootjson);
            cfg.sysdir = root;
            cfg.say = cmd_collect;
            cfg.test_ids = idp;
            cfg.ntest_ids = nids;
            cfg.now = now;
            cfg.channel = ch[i].image;
            stub_set("", 0);
            g_cmd_out[0] = 0;
            nu_cmd_check(&cfg, ch[i].named);
            NUT_CHECK(strstr(g_stub.asked, ch[i].asked), "image channel %s, named %s: asked%s(%s)\n", ch[i].image ? ch[i].image : "none",
                      ch[i].named ? ch[i].named : "none", g_stub.asked, g_cmd_out);
        }
        /* a system without a record: no release older than its image, and no metadata signed before its image was built */
        {
            static const struct { int seq; const char *built, *want; } im[] =
            {
                { 8, NULL, "RELEASE_OLDER" },
                { 7, "2026-11-12T10:00:01Z", "CLOCK_BACK" },
                { 7, "2026-11-12T10:00:00Z", "verified by mirror" },
            };

            for (i = 0; i < sizeof(im) / sizeof(im[0]); i++)
            {
                nu_cmd_cfg cfg;
                wenv e;

                if (layout_fresh('h', &e))
                    break;
                wenv_close(&e);
                memset(&cfg, 0, sizeof(cfg));
                cfg.root = (const uint8_t *)rootjson;
                cfg.root_len = strlen(rootjson);
                cfg.sysdir = root;
                cfg.say = cmd_collect;
                cfg.test_ids = idp;
                cfg.ntest_ids = nids;
                cfg.now = now;
                cfg.channel = "test";
                cfg.image_seq = im[i].seq;
                if (im[i].built)
                    nu_parse_ts(im[i].built, &cfg.image_time);
                stub_set("", 0);
                g_cmd_out[0] = 0;
                nu_cmd_check(&cfg, NULL);
                NUT_CHECK(strstr(g_cmd_out, im[i].want) != NULL, "image release %d built %s: %s expected (%s)\n", im[i].seq,
                          im[i].built ? im[i].built : "-", im[i].want, g_cmd_out);
            }
        }
        free(rootjson);
    }
    row_leftout_cmd(root, idp, nids, now);
    row_fresh_cmd(root, idp, nids, now);
    row_engine_cmd(root, idp, nids);
    closesocket(g_stub.s);
    WaitForSingleObject(th, 10000);
    CloseHandle(th);
    WSACleanup();
}

static void row_cmd(void)
{
    const WCHAR *root = layout_root('h');
    WCHAR p[MAX_PATH];
    nu_cmd_cfg cfg;
    wenv e;
    nu_txn_result res;
    nu_state st, back;
    char txt[512];
    int rc;

    printf("== cmd (scratch root %ls)\n", root);
    rc = layout_fresh('h', &e);
    NUT_CHECK(rc == NU_OK, "fresh scratch root (%s)\n", nu_code_name(rc));
    if (rc)
        return;
    wenv_close(&e);
    memset(&cfg, 0, sizeof(cfg));
    cfg.sysdir = root;
    cfg.say = cmd_collect;
    swprintf(p, L"%ls\\system32\\nitro", root);
    rm_tree(p);

    /* a build without a root: every command that needs a mirror refuses, and nothing is made */
    for (int k = 0; k < 4; k++)
    {
        rc = cmd_run(&cfg, k, 0);
        NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "no pinned root"), "command %d without a pinned root: refused (exit %d: %s)\n", k, rc, g_cmd_out);
    }
    NUT_CHECK(GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES, "...and no engine directory was made by them\n");

    /* the answer to a file system that is not NTFS, asked before the root: the name is given by the test hook here (row_fat asks a real volume) */
    nu_fs_win32_test_fs_name = "FAT32";
    cmd_not_ntfs(&cfg, "FAT32", p);
    nu_fs_win32_test_fs_name = "Btrfs";
    cmd_not_ntfs(&cfg, "Btrfs", p);
    nu_fs_win32_test_fs_name = NULL;

    /* the same build finds a persisted root file: it says that the file is ignored, refuses, and leaves the file as it was */
    {
        WCHAR f[MAX_PATH];
        HANDLE h;
        DWORD wr = 0;
        static const char body[] = "{\"v\":1,\"files\":[]}";

        swprintf(f, L"%ls\\system32", root);
        CreateDirectoryW(f, NULL);
        CreateDirectoryW(p, NULL);
        swprintf(f, L"%ls\\system32\\nitro\\rootchain.json", root);
        h = CreateFileW(f, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        NUT_CHECK(h != INVALID_HANDLE_VALUE, "a persisted root file for the rootless build (%lu)\n", GetLastError());
        if (h != INVALID_HANDLE_VALUE)
        {
            WriteFile(h, body, sizeof(body) - 1, &wr, NULL);
            CloseHandle(h);
            rc = cmd_run(&cfg, 0, 0);
            NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "rootchain.json") && strstr(g_cmd_out, "is ignored") && strstr(g_cmd_out, "no pinned root"),
                      "a persisted root file on a build without a root: said to be ignored, refused (exit %d: %s)\n", rc, g_cmd_out);
            NUT_CHECK(GetFileAttributesW(f) != INVALID_FILE_ATTRIBUTES, "...and the file is still there\n");
        }
        rm_tree(p);
        NUT_CHECK(GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES, "...removed again for the rows that follow\n");
    }
    rc = cmd_run(&cfg, 5, -1);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "not set") && GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES, "hold status on a system that never had an update: not set, nothing made (%s)\n", g_cmd_out);
    rc = cmd_run(&cfg, 4, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "nothing is installed"), "verify on a system that never had an update (%s)\n", g_cmd_out);

    /* a pinned root that cannot be parsed or names no mirror: refused, with the state untouched */
    {
        static const uint8_t junk[] = "not a root";
        nu_cmd_cfg c2 = cfg;

        c2.root = junk;
        c2.root_len = sizeof(junk) - 1;
        rc = cmd_run(&c2, 0, 0);
        NUT_CHECK(rc == NU_CMD_FAILED, "a pinned root that is not a root file: refused (exit %d: %s)\n", rc, g_cmd_out);
    }

    /* an engine directory with nothing installed in it (the service made it): the same answers, as sentences */
    {
        nu_cmd_cfg c2 = cfg;
        wenv e2;
        int rc2 = layout_fresh('h', &e2);

        if (!rc2)
        {
            e2.c.iface.mkdirs(&e2.c, "system32/nitro");
            wenv_close(&e2);
        }
        rc = cmd_run(&c2, 4, 0);
        NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "nothing is installed"), "verify with an engine directory and nothing installed (exit %d: %s)\n", rc, g_cmd_out);
        rc = cmd_run(&c2, 6, 0);
        NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "nothing to roll back"), "rollback with nothing installed: refused in words (exit %d: %s)\n", rc, g_cmd_out);
    }

    /* install through the library, then the commands that look at it and change it locally */
    rc = layout_fresh('h', &e);
    rc = rc ? rc : nu_txn_apply(&e.env, &R1.rel, &B1, &res);
    nu_txn_result_free(&res);
    rc = rc ? rc : nu_txn_apply(&e.env, &R2.rel, &B2, &res);
    nu_txn_result_free(&res);
    NUT_CHECK(rc == NU_OK, "two releases installed for the commands (%s)\n", nu_code_name(rc));
    wenv_close(&e);
    rc = cmd_run(&cfg, 4, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "release 2") && strstr(g_cmd_out, "0 missing, 0 changed") && !strstr(g_cmd_out, "not checked"),
              "verify: release 2, everything as recorded (exit %d: %s)\n", rc, g_cmd_out);

    cmd_no_boot_step(&cfg, root);

    /* a system installed again from release 3 over this one: the record and the kept files are of the older installation and are not used */
    {
        nu_cmd_cfg c2 = cfg;

        c2.image_seq = 3;
        rc = cmd_run(&c2, 4, 0);
        NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "installed again"), "verify with a record older than the image: refused (exit %d: %s)\n", rc, g_cmd_out);
        rc = cmd_run(&c2, 6, 0);
        NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "installed again"), "rollback with a record older than the image: refused (exit %d: %s)\n", rc, g_cmd_out);
        c2.image_seq = 2;
        rc = cmd_run(&c2, 4, 0);
        NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "release 2") && strstr(g_cmd_out, "0 missing, 0 changed"),
                  "...the refusals changed nothing, and an image of the recorded release verifies it (exit %d: %s)\n", rc, g_cmd_out);
    }
    swprintf(p, L"%ls\\system32\\a.dll", root);
    {
        HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, 0, NULL);
        DWORD n;

        if (h != INVALID_HANDLE_VALUE)
        {
            WriteFile(h, "damaged", 7, &n, NULL);
            CloseHandle(h);
        }
        NUT_CHECK(h != INVALID_HANDLE_VALUE, "a file is damaged (error %lu)\n", (unsigned long)GetLastError());
    }
    rc = cmd_run(&cfg, 4, 0);
    NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "1 changed") && strstr(g_cmd_out, "differs: system32/a.dll"), "verify names the damaged file (exit %d: %s)\n", rc, g_cmd_out);
    rc = cmd_run(&cfg, 5, -1);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "not set"), "hold: not set (%s)\n", g_cmd_out);
    rc = cmd_run(&cfg, 5, 1);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "hold: set"), "hold on (%s)\n", g_cmd_out);
    rc = cmd_run(&cfg, 5, -1);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "hold: set"), "hold stays set (%s)\n", g_cmd_out);
    rc = cmd_run(&cfg, 5, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "not set"), "hold off (%s)\n", g_cmd_out);
    rc = cmd_run(&cfg, 6, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "rolled back"), "rollback (exit %d: %s)\n", rc, g_cmd_out);
    rc = cmd_run(&cfg, 4, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "release 1") && strstr(g_cmd_out, "0 missing, 0 changed"), "after the rollback verify says release 1, all as recorded (exit %d: %s)\n", rc, g_cmd_out);
    /* a driver of the system that is not the release's is counted in the total and in no other number: the line says so and the file is named */
    {
        trel k1;
        nu_txn_blobs kb;
        HANDLE h;
        WCHAR a[MAX_PATH];
        DWORD n = 0;

        trel_init(&k1, 1);
        trel_add(&k1, "system32/a.dll", "file 1", 0);
        trel_add(&k1, "system32/drivers/vendor.sys", "the release's driver", 0);
        k1.files[1].boot_critical = 1;
        rc = layout_fresh('h', &e);
        if (!rc)
        {
            e.c.iface.mkdirs(&e.c, "system32/drivers");
            swprintf(a, L"%ls\\system32\\drivers\\vendor.sys", root);
            h = CreateFileW(a, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            NUT_CHECK(h != INVALID_HANDLE_VALUE && WriteFile(h, "a vendor's driver", 17, &n, NULL), "a driver that is not the release's (%lu)\n", GetLastError());
            if (h != INVALID_HANDLE_VALUE)
                CloseHandle(h);
        }
        kb.get = blob_get; kb.ctx = &k1;
        rc = rc ? rc : nu_txn_apply(&e.env, &k1.rel, &kb, &res);
        NUT_CHECK(rc == NU_OK, "a release beside that driver (%s)\n", nu_code_name(rc));
        nu_txn_result_free(&res);
        wenv_close(&e);
        rc = cmd_run(&cfg, 4, 0);
        NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "2 file(s), 1 as recorded, 0 missing, 0 changed, 0 config file(s) edited (allowed), 1 not checked\n")
                  && strstr(g_cmd_out, "kept: system32/drivers/vendor.sys"), "verify adds up and names the file (exit %d: %s)\n", rc, g_cmd_out);
        trel_free(&k1);
    }
    /* an update that has replaced the program and waits for another file: a roll-back says that, not that the record is of another installation */
    {
        trel p1, p2;
        nu_txn_blobs pb;
        HANDLE h;
        WCHAR a[MAX_PATH];

        trel_init(&p1, 1);
        trel_add(&p1, "system32/nitro-update.exe", "program 1", 0);
        trel_add(&p1, "system32/a.dll", "file 1", 0);
        trel_init(&p2, 2);
        trel_add(&p2, "system32/nitro-update.exe", "program 2", 0);
        trel_add(&p2, "system32/a.dll", "file 2", 0);
        rc = layout_fresh('h', &e);
        pb.get = blob_get; pb.ctx = &p1;
        rc = rc ? rc : nu_txn_apply(&e.env, &p1.rel, &pb, &res);
        nu_txn_result_free(&res);
        swprintf(a, L"%ls\\system32\\a.dll", root);
        h = CreateFileW(a, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        pb.ctx = &p2;
        rc = rc ? rc : nu_txn_apply(&e.env, &p2.rel, &pb, &res);
        NUT_CHECK(rc == NU_OK && h != INVALID_HANDLE_VALUE && res.state == NU_TX_PENDING, "an update waits for a file, the program is already the new one (%s)\n", nu_code_name(rc));
        nu_txn_result_free(&res);
        wenv_close(&e);
        rc = cmd_run(&cfg, 6, 0);
        NUT_CHECK(rc != NU_CMD_OK && strstr(g_cmd_out, "was not finished") && strstr(g_cmd_out, "in use") && !strstr(g_cmd_out, "installation"),
                  "roll-back of it: the unfinished update is the reason (exit %d: %s)\n", rc, g_cmd_out);
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
        rc = cmd_run(&cfg, 6, 0);
        NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "finishing or undoing it first") && strstr(g_cmd_out, "rolled back"),
                  "...the file is free: the update is finished, then rolled back (exit %d: %s)\n", rc, g_cmd_out);
        swprintf(a, L"%ls\\system32\\nitro-update.exe", root);
        DeleteFileW(a);
        rc = cmd_run(&cfg, 6, 0);
        NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "damaged or removed") && strstr(g_cmd_out, "nitro-update apply"),
                  "without the program the refusal names the way out (exit %d: %s)\n", rc, g_cmd_out);
        trel_free(&p1);
        trel_free(&p2);
        rc = layout_fresh('h', &e);
        NUT_CHECK(rc == NU_OK, "a fresh scratch root for the rows that follow (%s)\n", nu_code_name(rc));
        if (!rc)
        {
            rc = nu_txn_apply(&e.env, &R1.rel, &B1, &res);
            nu_txn_result_free(&res);
            wenv_close(&e);
        }
    }

    /* a saved state that cannot be read: kept while it reads, put aside (never deleted) only by the command that is asked for it */
    {
        WCHAR sp[MAX_PATH], bp[MAX_PATH];
        static const char *const texts[] = { "{}\n", "{\"channels\":{\"test\":{\"seq\":3}}}\n", "garbage", "{\"channels\":[]}", "" };
        size_t k;

        swprintf(sp, L"%ls\\system32\\nitro\\state.json", root);
        swprintf(bp, L"%ls\\system32\\nitro\\state.json.unreadable", root);
        DeleteFileW(sp);
        DeleteFileW(bp);
        rc = cmd_run(&cfg, 7, 0);
        NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "no saved state"), "forget-state with no state: nothing to do (exit %d: %s)\n", rc, g_cmd_out);
        for (k = 0; k < sizeof(texts) / sizeof(texts[0]); k++)
        {
            HANDLE h = CreateFileW(sp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            DWORD n;
            int readable = k < 2;

            NUT_CHECK(h != INVALID_HANDLE_VALUE, "state text %u written\n", (unsigned)k);
            if (h == INVALID_HANDLE_VALUE)
                continue;
            if (strlen(texts[k]))
                WriteFile(h, texts[k], (DWORD)strlen(texts[k]), &n, NULL);
            CloseHandle(h);
            rc = cmd_run(&cfg, 7, 0);
            if (readable)
                NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "can be read") && GetFileAttributesW(sp) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(bp) == INVALID_FILE_ATTRIBUTES,
                          "forget-state on a readable state %u: refused, nothing moved (exit %d: %s)\n", (unsigned)k, rc, g_cmd_out);
            else
            {
                char nb[512] = "";
                HANDLE h2 = CreateFileW(sp, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
                DWORD got = 0;
                char ob[64] = "";
                HANDLE h3 = CreateFileW(bp, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);

                if (h2 != INVALID_HANDLE_VALUE)
                {
                    ReadFile(h2, nb, sizeof(nb) - 1, &got, NULL);
                    CloseHandle(h2);
                }
                if (h3 != INVALID_HANDLE_VALUE)
                {
                    DWORD g3 = 0;
                    ReadFile(h3, ob, sizeof(ob) - 1, &g3, NULL);
                    CloseHandle(h3);
                    ob[g3] = 0;
                }
                NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "are forgotten") && strstr(g_cmd_out, "floor of the root version") && strstr(g_cmd_out, "chain of roots") && strstr(g_cmd_out, "older than 1") && h3 != INVALID_HANDLE_VALUE && !strncmp(ob, texts[k], strlen(texts[k]) < 63 ? strlen(texts[k]) : 63) &&
                          strstr(nb, "\"installed_seq\": 1") && !strstr(nb, "channels"),
                          "forget-state on an unreadable state %u: the old file kept beside, a new state with the installed release (exit %d: %s | %s)\n", (unsigned)k, rc, g_cmd_out, nb);
                nu_state_parse((const uint8_t *)nb, strlen(nb), &st);
                NUT_CHECK(st.installed_seq == 1, "the new state reads back\n");
            }
            DeleteFileW(sp);
            DeleteFileW(bp);
        }
        /* a file that cannot be read for a reason other than damage is not "unreadable": a program holds it open, or it is not a file at all */
        {
            HANDLE h = CreateFileW(sp, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            DWORD n;

            NUT_CHECK(h != INVALID_HANDLE_VALUE, "the state held open without sharing\n");
            if (h != INVALID_HANDLE_VALUE)
            {
                WriteFile(h, "garbage", 7, &n, NULL);
                rc = cmd_run(&cfg, 7, 0);
                NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "not because it is damaged") && GetFileAttributesW(bp) == INVALID_FILE_ATTRIBUTES,
                          "forget-state while another program holds the file: refused, nothing moved (exit %d: %s)\n", rc, g_cmd_out);
                CloseHandle(h);
                NUT_CHECK(GetFileAttributesW(sp) != INVALID_FILE_ATTRIBUTES, "...and the file is still there\n");
                rc = cmd_run(&cfg, 7, 0);
                NUT_CHECK(rc == NU_CMD_OK && GetFileAttributesW(bp) != INVALID_FILE_ATTRIBUTES, "...and once it is free the command puts it aside (exit %d: %s)\n", rc, g_cmd_out);
            }
            DeleteFileW(sp);
            DeleteFileW(bp);
            /* larger than the limit: that is damage */
            h = CreateFileW(sp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            if (h != INVALID_HANDLE_VALUE)
            {
                static char big[8192];

                memset(big, '{', sizeof(big));
                WriteFile(h, big, sizeof(big), &n, NULL);
                CloseHandle(h);
                rc = cmd_run(&cfg, 7, 0);
                NUT_CHECK(rc == NU_CMD_OK && GetFileAttributesW(bp) != INVALID_FILE_ATTRIBUTES, "a state larger than the limit is put aside (exit %d: %s)\n", rc, g_cmd_out);
            }
            DeleteFileW(sp);
            DeleteFileW(bp);
            /* a second put-aside must not replace the first copy: it is numbered; with nine copies already there the command refuses */
            {
                WCHAR b1[MAX_PATH], bk[MAX_PATH];
                char first[32] = "", num[32] = "";
                int k2;

                swprintf(b1, L"%ls\\system32\\nitro\\state.json.unreadable.1", root);
                for (k2 = 0; k2 < 2; k2++)
                {
                    h = CreateFileW(sp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
                    if (h != INVALID_HANDLE_VALUE)
                    {
                        WriteFile(h, k2 ? "second damaged" : "first damaged", k2 ? 14 : 13, &n, NULL);
                        CloseHandle(h);
                    }
                    rc = cmd_run(&cfg, 7, 0);
                    NUT_CHECK(rc == NU_CMD_OK, "put-aside number %d (exit %d: %s)\n", k2 + 1, rc, g_cmd_out);
                }
                h = CreateFileW(bp, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
                if (h != INVALID_HANDLE_VALUE) { ReadFile(h, first, 31, &n, NULL); first[n] = 0; CloseHandle(h); }
                h = CreateFileW(b1, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
                if (h != INVALID_HANDLE_VALUE) { ReadFile(h, num, 31, &n, NULL); num[n] = 0; CloseHandle(h); }
                NUT_CHECK(!strcmp(first, "first damaged") && !strcmp(num, "second damaged") && strstr(g_cmd_out, "state.json.unreadable.1"),
                          "the first copy is kept and the second is numbered (%s | %s | %s)\n", first, num, g_cmd_out);
                for (k2 = 2; k2 <= 8; k2++)
                {
                    swprintf(bk, L"%ls.%d", bp, k2);
                    h = CreateFileW(bk, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
                    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
                }
                h = CreateFileW(sp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
                if (h != INVALID_HANDLE_VALUE) { WriteFile(h, "third damaged", 13, &n, NULL); CloseHandle(h); }
                rc = cmd_run(&cfg, 7, 0);
                NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "nine copies") && GetFileAttributesW(sp) != INVALID_FILE_ATTRIBUTES,
                          "with nine copies there: refused, the state stays (exit %d: %s)\n", rc, g_cmd_out);
                for (k2 = 1; k2 <= 8; k2++)
                {
                    swprintf(bk, L"%ls.%d", bp, k2);
                    DeleteFileW(bk);
                }
                DeleteFileW(sp);
                DeleteFileW(bp);
            }
            /* a directory where the file should be: not a state that can be read and not a file to move */
            if (CreateDirectoryW(sp, NULL))
            {
                rc = cmd_run(&cfg, 7, 0);
                NUT_CHECK(rc == NU_CMD_FAILED && GetFileAttributesW(bp) == INVALID_FILE_ATTRIBUTES, "forget-state with a directory in the place of the file: refused, nothing moved (exit %d: %s)\n", rc, g_cmd_out);
                RemoveDirectoryW(sp);
            }
        }
    }
    /* forget-state from the same account without the Administrators group (a restricted token of this process, the group deny-only: what a
     * non-elevated administrator token looks like): refused before anything is opened, and the unreadable file stays where it is. Twice: with the
     * plain restricted token and with the LUA flag (0x4), the way the system filters the token of an administrator; the second also clears the
     * administrator mark of the token and its privileges */
    for (int lua = 0; lua < 2; lua++)
    {
        WCHAR sp[MAX_PATH], bp[MAX_PATH];
        BYTE sidbuf[SECURITY_MAX_SID_SIZE];
        DWORD sl = sizeof(sidbuf);
        SID_AND_ATTRIBUTES dis;
        HANDLE tok = NULL, rt = NULL, imp = NULL, h;
        BOOL member = TRUE, made;
        DWORD n;

        swprintf(sp, L"%ls\\system32\\nitro\\state.json", root);
        swprintf(bp, L"%ls\\system32\\nitro\\state.json.unreadable", root);
        DeleteFileW(bp);
        h = CreateFileW(sp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (h != INVALID_HANDLE_VALUE)
        {
            WriteFile(h, "garbage", 7, &n, NULL);
            CloseHandle(h);
        }
        NUT_CHECK(h != INVALID_HANDLE_VALUE, "an unreadable state written for the restricted-token row\n");
        made = CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, sidbuf, &sl) &&
               OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &tok);
        dis.Sid = sidbuf;
        dis.Attributes = 0;
        made = made && CreateRestrictedToken(tok, lua ? 0x4 : 0, 1, &dis, 0, NULL, 0, NULL, &rt) &&
               DuplicateTokenEx(rt, TOKEN_IMPERSONATE | TOKEN_QUERY, NULL, SecurityImpersonation, TokenImpersonation, &imp);
        NUT_CHECK(made, "a restricted token (%s) of this process with the Administrators group deny-only (error %lu)\n", lua ? "LUA flag" : "plain", (unsigned long)GetLastError());
        if (made)
        {
            NUT_CHECK(CheckTokenMembership(imp, sidbuf, &member) && !member, "control: that token (%s) is not a member of Administrators (member=%d)\n", lua ? "LUA flag" : "plain", (int)member);
            NUT_CHECK(SetThreadToken(NULL, imp), "the thread runs with the restricted token (error %lu)\n", (unsigned long)GetLastError());
            rc = cmd_run(&cfg, 7, 0);
            SetThreadToken(NULL, NULL);
            NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "elevated administrator") && GetFileAttributesW(sp) != INVALID_FILE_ATTRIBUTES &&
                      GetFileAttributesW(bp) == INVALID_FILE_ATTRIBUTES, "forget-state without the Administrators group (%s token): refused, the file stays (exit %d: %s)\n", lua ? "LUA flag" : "plain", rc, g_cmd_out);
            rc = cmd_run(&cfg, 7, 0);
            NUT_CHECK(rc == NU_CMD_OK && GetFileAttributesW(bp) != INVALID_FILE_ATTRIBUTES, "control: the same command with the full token puts it aside (exit %d: %s)\n", rc, g_cmd_out);
        }
        if (imp) CloseHandle(imp);
        if (rt) CloseHandle(rt);
        if (tok) CloseHandle(tok);
        DeleteFileW(sp);
        DeleteFileW(bp);
    }
    /* the engine lock is held by another run: a command does not wait for ever and does not change anything */
    {
        HANDLE lk = INVALID_HANDLE_VALUE;
        nu_w32fs *w = NULL;
        nu_fs *f = NULL;
        void *lh = NULL;
        nu_cmd_cfg c3 = cfg;

        if (nu_fs_win32_open(root, &w, &f) == NU_OK)
        {
            if (nu_fs_win32_lock_try(w, 0, &lh) == NU_FS_OK)
            {
                c3.lock_wait_ms = 0;
                rc = cmd_run(&c3, 6, 0);
                NUT_CHECK(rc == NU_CMD_BUSY && strstr(g_cmd_out, "another run"), "rollback while another run holds the lock: busy (exit %d: %s)\n", rc, g_cmd_out);
                rc = cmd_run(&c3, 5, 1);
                NUT_CHECK(rc == NU_CMD_BUSY, "hold on while another run holds the lock: busy (exit %d)\n", rc);
                CloseHandle((HANDLE)lh);
            }
            else
                NUT_CHECK(0, "the lock of the engine could not be taken for the row\n");
            nu_fs_win32_close(w);
        }
        (void)lk;
    }

    /* the persisted state: what is written is what is read back, and a text that does not fit is refused */
    memset(&st, 0, sizeof(st));
    st.last_root_version = 3;
    st.last_channel_seq = 41;
    st.installed_seq = 40;
    NUT_CHECK(nu_state_format(&st, txt, sizeof(txt)) == NU_OK && nu_state_parse((const uint8_t *)txt, strlen(txt), &back) == NU_OK && back.last_root_version == 3 &&
              back.last_channel_seq == 41 && back.installed_seq == 40 && !back.has_last_signed_at, "state without a time: written and read back\n");
    st.has_last_signed_at = 1;
    NUT_CHECK(nu_parse_ts("2026-12-27T03:04:05Z", &st.last_signed_at), "a time\n");
    NUT_CHECK(nu_state_format(&st, txt, sizeof(txt)) == NU_OK && strstr(txt, "2026-12-27T03:04:05Z") && nu_state_parse((const uint8_t *)txt, strlen(txt), &back) == NU_OK &&
              back.has_last_signed_at && back.last_signed_at == st.last_signed_at, "state with a time: the text has it and it reads back (%s)\n", txt);
    NUT_CHECK(nu_parse_ts("2024-02-29T23:59:59Z", &st.last_signed_at) && nu_state_format(&st, txt, sizeof(txt)) == NU_OK && strstr(txt, "2024-02-29T23:59:59Z"), "a leap day\n");
    NUT_CHECK(nu_parse_ts("1970-01-01T00:00:00Z", &st.last_signed_at) && nu_state_format(&st, txt, sizeof(txt)) == NU_OK && strstr(txt, "1970-01-01T00:00:00Z"), "the epoch\n");
    NUT_CHECK(nu_state_format(&st, txt, 20) == NU_E_TOO_BIG, "a buffer that is too small: refused\n");
}

/* the backend refuses to run where the system rewrites the system directory */
static void row_wow(const WCHAR *root)
{
    BOOL wow = FALSE;
    nu_w32fs *w = NULL;
    nu_fs *f = NULL;
    int rc, saved = nu_fs_win32_test_allow_wow64;

    IsWow64Process(GetCurrentProcess(), &wow);
    nu_fs_win32_test_allow_wow64 = 0;
    rc = nu_fs_win32_open(root, &w, &f);
    nu_fs_win32_test_allow_wow64 = saved;
    if (wow)
        NUT_CHECK(rc != NU_OK, "this is a WoW64 process: the backend refuses to open (%s)\n", nu_code_name(rc));
    else
        NUT_CHECK(rc == NU_OK, "this is a native process: the backend opens (%s)\n", nu_code_name(rc));
    if (rc == NU_OK)
        nu_fs_win32_close(w);
}

static void row_acl(wenv *e, const WCHAR *root)
{
    int r;
    char sd[600];
    WCHAR p[MAX_PATH];
    HANDLE h;
    NTSTATUS st;

    r = e->c.iface.dir_trusted(&e->c, "");
    NUT_CHECK(r == NU_FS_OK, "scratch root itself is trusted (rc %d)\n", r);
    r = e->c.iface.mkdirs(&e->c, "system32/nitro/store/objects");
    NUT_CHECK(r == NU_FS_OK, "mkdirs of the engine directory (rc %d)\n", r);
    swprintf(p, L"%ls\\system32\\nitro", root);
    h = open_dir_raw(p, READ_CONTROL | FILE_READ_ATTRIBUTES, &st);
    NUT_CHECK(h != NULL, "engine directory opens (0x%08lx)\n", (unsigned long)st);
    if (h)
    {
        sddl_of(h, sd, sizeof(sd));
        printf("MEAS engine directory security: %s\n", sd);
        NUT_CHECK(strstr(sd, "D:P") && strstr(sd, ";;;SY)") && strstr(sd, ";;;BA)") && !strstr(sd, ";;;WD") && !strstr(sd, ";;;BU") && !strstr(sd, ";;;AU"),
                  "engine directory has the protected admin/system-only DACL\n");
        CloseHandle(h);
    }
    r = e->c.iface.dir_trusted(&e->c, "system32/nitro");
    NUT_CHECK(r == NU_FS_OK, "engine directory is trusted (rc %d)\n", r);
    r = e->c.iface.dir_trusted(&e->c, "system32/nitro/store/objects");
    NUT_CHECK(r == NU_FS_OK, "a directory below it inherits that (rc %d)\n", r);
    /* a directory everybody can write: not trusted */
    swprintf(p, L"%ls\\bin\\open", root);
    NUT_CHECK(make_dir_sddl(p, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;WD)") != 0, "create a directory writable by Everyone\n");
    r = e->c.iface.dir_trusted(&e->c, "bin/open");
    NUT_CHECK(r == NU_FS_UNTRUSTED, "directory writable by Everyone: UNTRUSTED (rc %d)\n", r);
    swprintf(p, L"%ls\\bin\\users", root);
    NUT_CHECK(make_dir_sddl(p, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;BU)") != 0, "create a directory Users can only read\n");
    r = e->c.iface.dir_trusted(&e->c, "bin/users");
    NUT_CHECK(r == NU_FS_OK, "directory that Users can only read: trusted (rc %d)\n", r);
    swprintf(p, L"%ls\\bin\\usersw", root);
    NUT_CHECK(make_dir_sddl(p, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x100002;;;BU)") != 0, "create a directory Users can add files to\n");
    r = e->c.iface.dir_trusted(&e->c, "bin/usersw");
    NUT_CHECK(r == NU_FS_UNTRUSTED, "directory Users can add files to: UNTRUSTED (rc %d)\n", r);
    {
        /* a directory with the right list but another owner: the owner can change the list at will, so it is not trusted. The owner is set to the
         * Users group (S-1-5-32-545) with the restore privilege, which an administrator or the system holds. */
        HANDLE tok = NULL;
        TOKEN_PRIVILEGES tp;
        PSID bu = NULL;
        SECURITY_DESCRIPTOR_CONTROL dummy = 0;

        (void)dummy;
        swprintf(p, L"%ls\\bin\\owned", root);
        NUT_CHECK(make_dir_sddl(p, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)") != 0, "create a directory with a good list\n");
        r = e->c.iface.dir_trusted(&e->c, "bin/owned");
        NUT_CHECK(r == NU_FS_OK, "its list alone makes it trusted (rc %d)\n", r);
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok) && ConvertStringSidToSidA("S-1-5-32-545", &bu))
        {
            DWORD er;
            tp.PrivilegeCount = 1;
            tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            LookupPrivilegeValueW(NULL, L"SeRestorePrivilege", &tp.Privileges[0].Luid);
            AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
            er = SetNamedSecurityInfoW(p, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, bu, NULL, NULL, NULL);
            NUT_CHECK(er == ERROR_SUCCESS, "give the directory another owner (%lu)\n", (unsigned long)er);
            r = e->c.iface.dir_trusted(&e->c, "bin/owned");
            NUT_CHECK(r == NU_FS_UNTRUSTED, "the same list with another owner: UNTRUSTED (rc %d)\n", r);
        }
        else
            NUT_CHECK(0, "the token and the Users SID for the owner row\n");
        if (bu) LocalFree(bu);
        if (tok) CloseHandle(tok);
    }
    r = e->c.iface.dir_trusted(&e->c, "no/such");
    NUT_CHECK(r == NU_FS_NOENT, "missing directory: NOENT (rc %d)\n", r);
    swprintf(p, L"%ls\\bin\\open", root);
    rm_tree(p);
    /* the engine directory below a directory whose inheritable ACL lets everybody in: its own explicit ACL must win */
    {
        static const WCHAR r2[] = L"C:\\nuroot2";
        wenv e2;
        WCHAR sp[MAX_PATH];
        HANDLE hh;
        NTSTATUS st2;
        char sd2[600];

        rm_tree(r2);
        NUT_CHECK(make_dir_sddl(r2, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;WD)") != 0, "create a second root that Everyone can write\n");
        swprintf(sp, L"%ls\\system32", r2);
        NUT_CHECK(make_dir_sddl(sp, "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;WD)") != 0, "create its system32\n");
        if (wenv_open(&e2, r2) == NU_OK)
        {
            r = e2.c.iface.mkdirs(&e2.c, "system32/nitro/store");
            NUT_CHECK(r == NU_FS_OK, "mkdirs of the engine directory below an Everyone-writable directory (rc %d)\n", r);
            swprintf(sp, L"%ls\\system32\\nitro", r2);
            hh = open_dir_raw(sp, READ_CONTROL, &st2);
            if (hh)
            {
                sddl_of(hh, sd2, sizeof(sd2));
                printf("MEAS engine directory below an open parent: %s\n", sd2);
                NUT_CHECK(!strstr(sd2, ";;;WD)") && strstr(sd2, "D:P"), "its explicit ACL won over the inherited Everyone entry\n");
                CloseHandle(hh);
            }
            r = e2.c.iface.dir_trusted(&e2.c, "system32/nitro/store");
            NUT_CHECK(r == NU_FS_OK, "and what is below it is trusted (rc %d)\n", r);
            r = e2.c.iface.dir_trusted(&e2.c, "system32");
            NUT_CHECK(r == NU_FS_UNTRUSTED, "while its system32 is not (rc %d)\n", r);
            wenv_close(&e2);
        }
        rm_tree(r2);
    }
}

static void row_reparse(const WCHAR *root, char kind)
{
    WCHAR link[MAX_PATH], target[MAX_PATH], tgtfile[MAX_PATH];
    wenv e2;
    DWORD err;
    int rc;
    nu_txn_result res;
    HANDLE f;

    /* a target outside the root, with a file a release must never reach */
    wcscpy(target, L"C:\\nutarget");
    rm_tree(target);
    CreateDirectoryW(target, NULL);
    swprintf(link, L"%ls\\jsys", root);
    err = make_junction(link, target);
    if (err)
    {
        printf("MEAS reparse: creating a directory junction fails with %lu: this volume has none, the rows are not applicable\n", (unsigned long)err);
        rm_tree(target);
        return;
    }
    swprintf(tgtfile, L"%ls\\marker.txt", target);
    f = CreateFileW(tgtfile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(f, "keep", 4, &w, NULL); CloseHandle(f); }
    if (wenv_open(&e2, root) == NU_OK)
    {
        uint8_t *d = NULL; size_t l = 0; int ex = 0; uint64_t sz = 0; uint8_t h[32];
        rc = e2.c.iface.write_new(&e2.c, "jsys/evil.txt", (const uint8_t *)"x", 1);
        NUT_CHECK(rc != NU_FS_OK, "write_new through a junction directory is refused (rc %d)\n", rc);
        rc = e2.c.iface.read(&e2.c, "jsys/marker.txt", &d, &l, 100);
        NUT_CHECK(rc != NU_FS_OK, "read through a junction is refused (rc %d)\n", rc);
        free(d);
        rc = e2.c.iface.hash(&e2.c, "jsys/marker.txt", h, &ex, &sz);
        NUT_CHECK(rc != NU_FS_OK || !ex, "hash through a junction is refused (rc %d)\n", rc);
        rc = e2.c.iface.mkdirs(&e2.c, "jsys/sub/dir");
        NUT_CHECK(rc != NU_FS_OK, "mkdirs through a junction is refused (rc %d)\n", rc);
        rc = e2.c.iface.rename(&e2.c, "jsys/marker.txt", "bin/m.txt");
        NUT_CHECK(rc != NU_FS_OK, "rename out of a junction is refused (rc %d)\n", rc);
        rc = e2.c.iface.remove(&e2.c, "jsys/marker.txt");
        NUT_CHECK(rc != NU_FS_OK, "remove through a junction is refused (rc %d)\n", rc);
        rc = e2.c.iface.flush_dir(&e2.c, "jsys");
        NUT_CHECK(rc != NU_FS_OK, "flush_dir of a junction is refused (rc %d)\n", rc);
        rc = e2.c.iface.dir_trusted(&e2.c, "jsys");
        NUT_CHECK(rc != NU_FS_OK, "dir_trusted of a junction does not say trusted (rc %d)\n", rc);
        wenv_close(&e2);
    }
    {
        WCHAR ap[MAX_PATH];
        swprintf(ap, L"%ls\\jsys\\evil.txt", target);
        NUT_CHECK(GetFileAttributesW(ap) == INVALID_FILE_ATTRIBUTES, "nothing was written into the junction's target\n");
        swprintf(ap, L"%ls\\marker.txt", target);
        NUT_CHECK(GetFileAttributesW(ap) != INVALID_FILE_ATTRIBUTES, "what the target held is still there\n");
    }
    /* a release whose directory is that junction: the whole update is refused, the target stays as it was */
    {
        wenv e3;
        trel rj;
        nu_txn_blobs bj;
        WCHAR ap[MAX_PATH];

        trel_init(&rj, 1);
        trel_add(&rj, "jsys/z.dll", "Z" PAD, 0);
        bj.get = blob_get; bj.ctx = &rj;
        if (wenv_open(&e3, root) == NU_OK)
        {
            rc = nu_txn_apply(&e3.env, &rj.rel, &bj, &res);
            NUT_CHECK(rc != NU_OK, "apply into a junction directory fails (%s)\n", nu_code_name(rc));
            nu_txn_result_free(&res);
            wenv_close(&e3);
        }
        swprintf(ap, L"%ls\\z.dll", target);
        NUT_CHECK(GetFileAttributesW(ap) == INVALID_FILE_ATTRIBUTES, "no file reached the junction's target\n");
        swprintf(ap, L"%ls\\z.dll.nitro-new", target);
        NUT_CHECK(GetFileAttributesW(ap) == INVALID_FILE_ATTRIBUTES, "no staged file reached the junction's target\n");
        trel_free(&rj);
    }
    /* the root itself reached through a junction */
    {
        WCHAR jroot[] = L"C:\\nujunc";
        wenv e4;
        rm_tree(jroot);
        err = make_junction(jroot, root);
        if (!err)
        {
            rc = wenv_open(&e4, jroot);
            NUT_CHECK(rc != NU_OK, "opening the system directory through a junction is refused (%s)\n", nu_code_name(rc));
            if (!rc) wenv_close(&e4);
            rm_tree(jroot);
        }
    }
    (void)kind;
    rm_tree(link);
    rm_tree(target);
}

/* ---- a running image ---- */
static int run_child(const WCHAR *exe, const WCHAR *flag, PROCESS_INFORMATION *pi)
{
    STARTUPINFOW si;
    WCHAR cmd[MAX_PATH * 2];

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    swprintf(cmd, L"\"%ls\" wait \"%ls\"", exe, flag);
    return CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, pi);
}

static void wait_for_flag_loop(const WCHAR *flag)
{
    for (int i = 0; i < 600; i++)
    {
        if (GetFileAttributesW(flag) != INVALID_FILE_ATTRIBUTES)
            return;
        Sleep(100);
    }
}

static trel RB[2];

static void row_busy(char kind)
{
    const WCHAR *root = layout_root(kind);
    WCHAR self[MAX_PATH], exe[MAX_PATH], flag[MAX_PATH], tmpf[MAX_PATH];
    HANDLE f;
    DWORD got, sz;
    uint8_t *img;
    char *v2;
    wenv e;
    PROCESS_INFORMATION pi;
    nu_txn_result res;
    nu_txn_blobs b1, b2;
    int rc;
    NTSTATUS st;
    IO_STATUS_BLOCK iosb;
    FILE_DISPOSITION_INFORMATION di;
    uint8_t h1[32], h2[32];
    int ex;
    uint64_t sz64;

    GetModuleFileNameW(NULL, self, MAX_PATH);
    f = CreateFileW(self, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { printf("FAIL cannot read own image\n"); g_fail++; return; }
    sz = GetFileSize(f, NULL);
    img = malloc(sz + 64);
    ReadFile(f, img, sz, &got, NULL);
    CloseHandle(f);
    /* two versions of the image: the program itself, and the program with a trailer (an exe ignores bytes after its last section) */
    v2 = malloc((size_t)sz + 64);
    memcpy(v2, img, sz);
    memcpy(v2 + sz, "NITRO-UPDATE-TRAILER", 21);
    trel_init(&RB[0], 1);
    trel_init(&RB[1], 2);
    {
        /* trel_add takes text: the images are binary, so build the entries by hand with a gzip of the raw bytes */
        for (int v = 0; v < 2; v++)
        {
            const uint8_t *src = v ? (const uint8_t *)v2 : img;
            size_t n = v ? (size_t)sz + 21 : sz;
            trel *r = &RB[v];
            nu_file *fl = &r->files[r->n];

            strcpy(r->dest[r->n], "bin/busy.exe");
            r->plain[r->n] = malloc(n);
            memcpy(r->plain[r->n], src, n);
            r->gz[r->n] = t_gzip(src, n, &r->gzlen[r->n]);
            fl->dest = r->dest[r->n];
            nu_sha256_buf(src, n, fl->sha256);
            fl->size = n;
            nu_sha256_buf(r->gz[r->n], r->gzlen[r->n], fl->blob_sha256);
            fl->blob_size = r->gzlen[r->n];
            strcpy(fl->attrs, "A");
            r->n++;
            r->rel.nfiles = r->n;
            trel_add(r, "bin/other.dll", v ? "OTHER2" PAD : "OTHER1" PAD, 0);
        }
    }
    b1.get = blob_get; b1.ctx = &RB[0];
    b2.get = blob_get; b2.ctx = &RB[1];
    rc = layout_fresh(kind, &e);
    NUT_CHECK(rc == NU_OK, "fresh root for the running-image row (%s)\n", nu_code_name(rc));
    if (rc) return;
    rc = nu_txn_apply(&e.env, &RB[0].rel, &b1, &res);
    NUT_CHECK(rc == NU_OK && res.state == NU_TX_COMMITTED, "install the image: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    swprintf(exe, L"%ls\\bin\\busy.exe", root);
    swprintf(flag, L"%ls\\bin\\go.flag", root);
    NUT_CHECK(run_child(exe, flag, &pi) != 0, "start the installed image (error %lu)\n", (unsigned long)GetLastError());
    Sleep(1500);
    /* what a running image gives, raw */
    swprintf(tmpf, L"%ls\\bin\\busy.new", root);
    f = CreateFileW(tmpf, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) { WriteFile(f, "x", 1, &got, NULL); CloseHandle(f); }
    SetLastError(0);
    {
        BOOL ok = MoveFileExW(tmpf, exe, MOVEFILE_REPLACE_EXISTING);
        printf("MEAS running image: MoveFileEx(replace) %s, error %lu\n", ok ? "succeeded" : "failed", (unsigned long)GetLastError());
    }
    DeleteFileW(tmpf);
    {
        BOOL ok = DeleteFileW(exe);
        printf("MEAS running image: DeleteFile %s, error %lu\n", ok ? "succeeded" : "failed", (unsigned long)GetLastError());
        if (ok) printf("FAIL the running image could be deleted\n"), g_fail++;
    }
    {
        HANDLE d = CreateFileW(exe, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        if (d != INVALID_HANDLE_VALUE)
        {
            di.DeleteFile = TRUE;
            st = NtSetInformationFile(d, &iosb, &di, sizeof(di), FileDispositionInformation);
            show_status("running image: FileDispositionInformation", st);
            CloseHandle(d);
        }
        else
            printf("MEAS running image: open with DELETE fails, error %lu\n", (unsigned long)GetLastError());
    }
    {
        DWORD at;
        int r;

        SetFileAttributesW(exe, FILE_ATTRIBUTE_READONLY);
        r = e.c.iface.remove(&e.c, "bin/busy.exe");
        at = GetFileAttributesW(exe);
        NUT_CHECK(r == NU_FS_BUSY && at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_READONLY), "a read-only running image: remove is BUSY and the attribute is still set (rc %d, 0x%lx)\n", r, (unsigned long)at);
        e.c.iface.write_new(&e.c, "bin/busy.new", (const uint8_t *)"x", 1);
        r = e.c.iface.rename(&e.c, "bin/busy.new", "bin/busy.exe");
        at = GetFileAttributesW(exe);
        NUT_CHECK(r == NU_FS_BUSY && at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_READONLY), "a read-only running image: rename is BUSY and the attribute is still set (rc %d, 0x%lx)\n", r, (unsigned long)at);
        e.c.iface.remove(&e.c, "bin/busy.new");
        SetFileAttributesW(exe, FILE_ATTRIBUTE_NORMAL);
        r = e.c.iface.remove(&e.c, "bin/busy.exe");
        NUT_CHECK(r == NU_FS_BUSY, "backend remove of a running image: BUSY (rc %d)\n", r);
        e.c.iface.write_new(&e.c, "bin/busy.new", (const uint8_t *)"x", 1);
        r = e.c.iface.rename(&e.c, "bin/busy.new", "bin/busy.exe");
        NUT_CHECK(r == NU_FS_BUSY, "backend rename over a running image: BUSY (rc %d)\n", r);
        e.c.iface.remove(&e.c, "bin/busy.new");
    }
    rc = nu_txn_apply(&e.env, &RB[1].rel, &b2, &res);
    NUT_CHECK(rc == NU_OK && res.state == NU_TX_PENDING && res.npending == 1, "apply with the image running: PENDING (%s, state %d, pending %u)\n", nu_code_name(rc), res.state, (unsigned)res.npending);
    nu_txn_result_free(&res);
    NUT_CHECK(file_is(&e, "bin/other.dll", "OTHER2" PAD), "the other file of the release is already updated\n");
    e.c.iface.hash(&e.c, "bin/busy.exe", h1, &ex, &sz64);
    nu_sha256_buf(img, sz, h2);
    NUT_CHECK(ex && !memcmp(h1, h2, 32), "the running image is still the old one\n");
    rc = nu_txn_recover(&e.env, &res);
    NUT_CHECK(rc == NU_E_PENDING, "recovery while it still runs: still PENDING (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    f = CreateFileW(flag, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    WaitForSingleObject(pi.hProcess, 20000);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    Sleep(300);
    rc = nu_txn_recover(&e.env, &res);
    NUT_CHECK(rc == NU_OK && res.state == NU_TX_COMMITTED, "recovery after the image exited: committed (%s, state %d)\n", nu_code_name(rc), res.state);
    nu_txn_result_free(&res);
    e.c.iface.hash(&e.c, "bin/busy.exe", h1, &ex, &sz64);
    nu_sha256_buf(v2, (size_t)sz + 21, h2);
    NUT_CHECK(ex && !memcmp(h1, h2, 32) && seq_of(&e) == 2, "the image is the new one now, release 2 installed\n");
    wenv_close(&e);
    trel_free(&RB[0]); trel_free(&RB[1]);
    free(img); free(v2);
}

/* the real system directory, read only: is each directory that an update writes in trusted by the backend, and what is its ACL */
static void row_systrust(void)
{
    BOOL wow = FALSE;

    IsWow64Process(GetCurrentProcess(), &wow);       /* under WoW64 the names are rewritten: what the rows below print is the effect, not a rule to check */
    static const char *const dirs[] = { "", "system32", "system32/drivers", "system32/drivers/etc", "system32/config", "syswow64", "bin", "inf", "fonts" };
    WCHAR sys[MAX_PATH], full[MAX_PATH + 40], rel[80];
    wenv e;
    uint64_t freeb = 0;
    uint32_t bs = 0;
    int r;

    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    printf("== system directory %ls\n", sys);
    r = wenv_open(&e, sys);
    NUT_CHECK(r == NU_OK, "open the backend on the system directory (%s)\n", nu_code_name(r));
    if (r)
        return;
    r = e.c.iface.free_space(&e.c, &freeb);
    printf("MEAS system directory: free space rc %d, %lu MiB\n", r, (unsigned long)(freeb >> 20));
    r = e.c.iface.block_size(&e.c, &bs);
    NUT_CHECK(r == NU_FS_OK && bs && bs <= 4096, "block size of the system volume: rc %d, %lu\n", r, (unsigned long)bs);
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
    {
        HANDLE h;
        NTSTATUS st;
        char sd[600];
        const char *c;

        r = e.c.iface.dir_trusted(&e.c, dirs[i]);
        swprintf(rel, L"%hs", dirs[i]);
        for (WCHAR *w = rel; *w; w++) if (*w == L'/') *w = L'\\';
        swprintf(full, L"%ls%ls%ls", sys, rel[0] ? L"\\" : L"", rel);
        sd[0] = 0;
        h = open_dir_raw(full, READ_CONTROL | FILE_READ_ATTRIBUTES, &st);
        if (h) { sddl_of(h, sd, sizeof(sd)); CloseHandle(h); }
        c = r == NU_FS_OK ? "trusted" : r == NU_FS_UNTRUSTED ? "UNTRUSTED" : r == NU_FS_NOENT ? "not there" : "error";
        printf("MEAS system directory '%s': %s (rc %d) %s\n", dirs[i], c, r, sd);
        if (i < 4 && !wow)
            NUT_CHECK(r == NU_FS_OK, "'%s' of the system directory passes the trust check\n", dirs[i]);
    }
    wenv_close(&e);
}

static void row_meas(char kind)
{
    wenv e;
    const WCHAR *root = layout_root(kind);
    int rc = layout_fresh(kind, &e);

    printf("== meas layout %c root %ls\n", kind, root);
    NUT_CHECK(rc == NU_OK, "fresh scratch root (%s)\n", nu_code_name(rc));
    if (rc)
        return;
    row_volume(&e, root);
    row_create(root);
    row_create_rel(root);
    row_flushdir(&e, root);
    row_replace(&e, root);
    row_readonly(&e, root);
    row_held(&e, root);
    row_acl(&e, root);
    row_acl_inherit(&e, root);
    row_wow(root);
    row_reparse(root, kind);
    wenv_close(&e);
    row_busy(kind);
    row_systrust();
}

/* ---- functional rows through the real backend ---- */
static int verify_bad(wenv *e, size_t *nbad)
{
    nu_txn_report rep;
    int rc = nu_txn_verify(&e->env, &rep);
    *nbad = rc == NU_OK ? rep.nbad : (size_t)-1;
    if (rc == NU_OK) nu_txn_report_free(&rep);
    return rc;
}

typedef struct bigctx { nu_file *fl; uint8_t **gz; size_t *gzl; } bigctx;

static int big_get(void *ctx, const nu_file *f, uint8_t **blob, size_t *len)
{
    bigctx *c = ctx;
    size_t i = (size_t)(f - c->fl);
    *blob = malloc(c->gzl[i]);
    memcpy(*blob, c->gz[i], c->gzl[i]);
    *len = c->gzl[i];
    return NU_OK;
}

static void row_big(char kind)
{
    enum { N = 500 };
    nu_release rel;
    nu_file *fl = calloc(N, sizeof(nu_file));
    char (*dest)[64] = calloc(N, 64);
    uint8_t **gz = calloc(N, sizeof(uint8_t *));
    size_t *gzl = calloc(N, sizeof(size_t));
    char **plain = calloc(N, sizeof(char *));
    wenv e;
    nu_txn_result res;
    int rc;
    size_t nbad = 0;

    memset(&rel, 0, sizeof(rel));
    rel.seq = 1; rel.os_version = "test"; rel.files = fl; rel.nfiles = N;
    for (int i = 0; i < N; i++)
    {
        char txt[200];
        snprintf(txt, sizeof(txt), "file %d of the big release " PAD PAD, i);
        snprintf(dest[i], 64, "%s/f%03d.dll", i < N / 2 ? "system32" : "syswow64", i % (N / 2));      /* every name in both: the WoW64 pair */
        plain[i] = _strdup(txt);
        gz[i] = t_gzip(txt, strlen(txt), &gzl[i]);
        fl[i].dest = dest[i];
        nu_sha256_buf(txt, strlen(txt), fl[i].sha256);
        fl[i].size = strlen(txt);
        nu_sha256_buf(gz[i], gzl[i], fl[i].blob_sha256);
        fl[i].blob_size = gzl[i];
        strcpy(fl[i].attrs, "A");
    }
    {
        bigctx bc;
        nu_txn_blobs b;
        bc.fl = fl; bc.gz = gz; bc.gzl = gzl;
        b.get = big_get; b.ctx = &bc;
        rc = layout_fresh(kind, &e);
        NUT_CHECK(rc == NU_OK, "fresh root (%s)\n", nu_code_name(rc));
        if (!rc)
        {
            DWORD t0 = GetTickCount();
            rc = nu_txn_apply(&e.env, &rel, &b, &res);
            printf("MEAS %d files applied in %lu ms\n", N, (unsigned long)(GetTickCount() - t0));
            NUT_CHECK(rc == NU_OK && res.state == NU_TX_COMMITTED && res.nnew == N, "%d files including the WoW64 pair, committed (%s, new %u)\n", N, nu_code_name(rc), (unsigned)res.nnew);
            nu_txn_result_free(&res);
            rc = verify_bad(&e, &nbad);
            NUT_CHECK(rc == NU_OK && nbad == 0, "verify finds all %d files good (%s, bad %u)\n", N, nu_code_name(rc), (unsigned)nbad);
            NUT_CHECK(file_is(&e, "system32/f007.dll", plain[7]) && file_is(&e, "syswow64/f007.dll", plain[N / 2 + 7]), "the pair has its own bytes in each directory\n");
            NUT_CHECK(!stage_files_below(layout_root(kind)), "no staged file is left\n");
            wenv_close(&e);
        }
    }
    for (int i = 0; i < N; i++) { free(plain[i]); free(gz[i]); }
    free(fl); free(dest); free(gz); free(gzl); free(plain);
}

static void row_func(char kind)
{
    wenv e;
    nu_txn_result res;
    char *s1, *s2;
    const WCHAR *root = layout_root(kind);
    int rc;
    size_t nbad = 99;

    printf("== func layout %c root %ls\n", kind, root);
    rc = layout_fresh(kind, &e);
    NUT_CHECK(rc == NU_OK, "fresh scratch root (%s)\n", nu_code_name(rc));
    if (rc)
        return;
    /* A01 */
    rc = nu_txn_apply(&e.env, &R1.rel, &B1, &res);
    NUT_CHECK(rc == NU_OK && res.state == NU_TX_COMMITTED && res.nnew == 6, "install release 1: %s state %d new %u (offender '%s')\n", nu_code_name(rc), res.state, (unsigned)res.nnew, res.offender);
    nu_txn_result_free(&res);
    if (rc) { wenv_close(&e); return; }
    user_edit_hosts(&e);
    s1 = snapshot(root);
    rc = nu_txn_apply(&e.env, &R2.rel, &B2, &res);
    NUT_CHECK(rc == NU_OK && res.state == NU_TX_COMMITTED, "update to release 2: %s state %d\n", nu_code_name(rc), res.state);
    nu_txn_result_free(&res);
    NUT_CHECK(tree_is(&e, X_NEW, NX) && seq_of(&e) == 2, "files are release 2, the edited hosts file is kept, record says 2\n");
    NUT_CHECK(!stage_files_below(root), "no staged file is left\n");
    rc = verify_bad(&e, &nbad);
    NUT_CHECK(rc == NU_OK && nbad == 0, "verify finds everything good (%s, bad %u)\n", nu_code_name(rc), (unsigned)nbad);
    /* the same again: nothing to do */
    rc = nu_txn_apply(&e.env, &R2.rel, &B2, &res);
    NUT_CHECK((rc == NU_OK && res.noop) || rc == NU_E_NOTHING, "applying the current release is a no-op (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    /* R01 */
    rc = nu_txn_rollback(&e.env, &res);
    NUT_CHECK(rc == NU_OK, "rollback (%s state %d)\n", nu_code_name(rc), res.state);
    nu_txn_result_free(&res);
    s2 = snapshot(root);
    NUT_CHECK(!strcmp(s1, s2) && seq_of(&e) == 1, "the tree is byte for byte what it was before the update, record says 1\n");
    if (strcmp(s1, s2)) printf("---- before\n%s---- after rollback\n%s----\n", s1, s2);
    free(s1); free(s2);
    /* P01, P02 */
    rc = nu_txn_apply(&e.env, &R2.rel, &B2, &res);       /* the update again (redo) */
    nu_txn_result_free(&res);
    NUT_CHECK(rc == NU_OK && tree_is(&e, X_NEW, NX), "update again after a rollback (%s)\n", nu_code_name(rc));
    e.c.iface.remove(&e.c, "system32/a.dll");
    e.c.iface.write_new(&e.c, "system32/a.dll", (const uint8_t *)"damaged", 7);
    e.c.iface.flush(&e.c, "system32/a.dll");
    rc = verify_bad(&e, &nbad);
    NUT_CHECK(rc == NU_OK && nbad == 1, "verify finds the damaged file (%s, bad %u)\n", nu_code_name(rc), (unsigned)nbad);
    rc = nu_txn_repair(&e.env, &R2.rel, &B2, &res);
    NUT_CHECK(rc == NU_OK && res.nrepaired == 1, "repair puts one file back (%s, %u)\n", nu_code_name(rc), (unsigned)res.nrepaired);
    nu_txn_result_free(&res);
    NUT_CHECK(tree_is(&e, X_NEW, NX), "the tree is release 2 again\n");
    e.c.iface.remove(&e.c, "system32/b.dll");
    rc = nu_txn_repair(&e.env, &R2.rel, &B2, &res);
    NUT_CHECK(rc == NU_OK && res.nrepaired == 1 && tree_is(&e, X_NEW, NX), "a missing file is put back (%s, %u)\n", nu_code_name(rc), (unsigned)res.nrepaired);
    nu_txn_result_free(&res);
    rc = verify_bad(&e, &nbad);
    NUT_CHECK(rc == NU_OK && nbad == 0, "after the repairs verify finds everything good\n");
    /* hold */
    rc = nu_hold_set(&e.env);
    NUT_CHECK(rc == NU_OK, "hold set (%s)\n", nu_code_name(rc));
    rc = nu_txn_apply(&e.env, &R1.rel, &B1, &res);
    NUT_CHECK(rc == NU_E_HELD, "apply while held is refused (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    nu_hold_clear(&e.env);
    wenv_close(&e);
    row_big(kind);
}

static void row_fat(const WCHAR *drive)
{
    WCHAR root[MAX_PATH];
    wenv e;
    int rc, r;
    nu_txn_result res;
    uint32_t bs = 0;

    printf("== fat %ls\n", drive);
    swprintf(root, L"%ls\\nuroot", drive);
    rm_tree(root);
    NUT_CHECK(CreateDirectoryW(root, NULL) != 0, "create %ls\n", root);
    rc = wenv_open(&e, root);
    NUT_CHECK(rc == NU_OK, "open the backend on the volume (%s)\n", nu_code_name(rc));
    if (rc)
        return;
    e.c.iface.mkdirs(&e.c, "system32/drivers/etc");
    e.c.iface.mkdirs(&e.c, "bin");
    r = e.c.iface.dir_trusted(&e.c, "");
    NUT_CHECK(r == NU_FS_UNTRUSTED, "a volume without ACLs: dir_trusted answers UNTRUSTED (rc %d)\n", r);
    r = e.c.iface.dir_trusted(&e.c, "system32");
    NUT_CHECK(r == NU_FS_UNTRUSTED, "... for every directory (rc %d)\n", r);
    r = e.c.iface.block_size(&e.c, &bs);
    printf("MEAS fat: block size rc %d, %lu\n", r, (unsigned long)bs);
    rc = nu_txn_apply(&e.env, &R1.rel, &B1, &res);
    NUT_CHECK(rc == NU_E_DIR_REFUSED, "apply on that volume is refused (%s, '%s')\n", nu_code_name(rc), res.offender);
    nu_txn_result_free(&res);
    NUT_CHECK(file_is(&e, "system32/a.dll", NULL), "nothing was installed\n");
    wenv_close(&e);
    {
        WCHAR vol[8], wfs[32] = L"", nitro[MAX_PATH];
        char fsname[32] = "";
        nu_cmd_cfg cfg;

        swprintf(vol, L"%ls\\", drive);
        GetVolumeInformationW(vol, NULL, 0, NULL, NULL, NULL, wfs, 32);
        WideCharToMultiByte(CP_ACP, 0, wfs, -1, fsname, sizeof(fsname), NULL, NULL);
        printf("MEAS fat: file system '%s'\n", fsname);
        memset(&cfg, 0, sizeof(cfg));
        cfg.sysdir = root;
        cfg.say = cmd_collect;
        swprintf(nitro, L"%ls\\system32\\nitro", root);
        cmd_not_ntfs(&cfg, fsname, nitro);
    }
    rm_tree(root);
}

/* ================================================================ power cuts ================================================================ */
#define STATE_DIR   L"C:\\nucut"
#define STATE_FILE  L"C:\\nucut\\state.txt"

static int read_state(char *out, size_t cap)
{
    HANDLE f = CreateFileW(STATE_FILE, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    DWORD got = 0;
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    ReadFile(f, out, (DWORD)cap - 1, &got, NULL);
    CloseHandle(f);
    out[got] = 0;
    return 1;
}

static void write_state(const char *text)
{
    HANDLE f;
    DWORD w;
    CreateDirectoryW(STATE_DIR, NULL);
    f = CreateFileW(STATE_FILE, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f != INVALID_HANDLE_VALUE)
    {
        WriteFile(f, text, (DWORD)strlen(text), &w, NULL);
        FlushFileBuffers(f);
        CloseHandle(f);
    }
}

static int w32_is_tree(wenv *e, int which)
{
    return tree_is(e, which ? sel_xn : sel_xo, sel_nx);
}

/* prepare release 1 (with the edited hosts file) and, for a rollback scenario, release 2 on top */
static int cut_prep(char kind, int with_r2, wenv *e)
{
    nu_txn_result res;
    int rc = layout_fresh(kind, e);

    if (rc) return rc;
    rc = nu_txn_apply(&e->env, &sel_r1->rel, sel_b1, &res);
    nu_txn_result_free(&res);
    if (rc) return rc;
    if (!sel_real)
        user_edit_hosts(e);
    if (with_r2)
    {
        rc = nu_txn_apply(&e->env, &sel_r2->rel, sel_b2, &res);
        nu_txn_result_free(&res);
    }
    return rc;
}

/* what a file is after a cut: absent, or present with the expected bytes, with no bytes, or with other bytes (a size) */
static const char *describe(wenv *e, const char *path, const char *expect, char *buf)
{
    uint8_t *d = NULL;
    size_t l = 0;
    int r = e->c.iface.read(&e->c, path, &d, &l, 1u << 20);

    if (r == NU_FS_NOENT) strcpy(buf, "absent");
    else if (r) sprintf(buf, "unreadable(%d)", r);
    else if (l == strlen(expect) && !memcmp(d, expect, l)) strcpy(buf, "present, data complete");
    else if (!l) strcpy(buf, "present, size 0");
    else sprintf(buf, "present, %lu bytes, not the data", (unsigned long)l);
    free(d);
    return buf;
}

static void cut_dura(char kind, int v, int phase2)
{
    wenv e;
    int rc;

    if (!phase2)
    {
        rc = layout_fresh(kind, &e);
        if (rc) { mark("NUCUT-ERR prep %d", rc); return; }
        /* known files and directories, all durable */
        e.c.iface.write_new(&e.c, "bin/old1", (const uint8_t *)"old1", 4);
        e.c.iface.flush(&e.c, "bin/old1");
        e.c.iface.write_new(&e.c, "bin/victim", (const uint8_t *)"victim", 6);
        e.c.iface.flush(&e.c, "bin/victim");
        e.c.iface.write_new(&e.c, "bin/tmp1", (const uint8_t *)"new1", 4);
        e.c.iface.flush(&e.c, "bin/tmp1");
        e.c.iface.write_new(&e.c, "bin/other", (const uint8_t *)"other-file", 10);
        e.c.iface.flush(&e.c, "bin/other");
        e.c.iface.mkdirs(&e.c, "bin/d1/d2/d3");                            /* durable on return by contract */
        e.c.iface.flush_dir(&e.c, "bin");
        write_state("dura");
        /* what follows: a create (data never flushed), a rename over an existing file and a remove, and then what v says */
        e.c.iface.write_new(&e.c, "bin/created", (const uint8_t *)"created-data", 12);
        e.c.iface.rename(&e.c, "bin/tmp1", "bin/old1");
        e.c.iface.remove(&e.c, "bin/victim");
        if (!(v & 2))
            e.c.iface.flush(&e.c, "bin/other");                            /* a later flush of another file */
        if (v & 1)
            e.c.iface.flush_dir(&e.c, "bin");
        mark("NUCUT-STALLED dura v=%d", v);
        Sleep(INFINITE);
        return;
    }
    rc = wenv_open(&e, layout_root(kind));
    if (rc) { mark("NUCUT-RESULT dura v=%d open=%d", v, rc); return; }
    {
        char b1[80];
        printf("DURA v=%d: created: %s; old1 %s; victim %s; d1/d2/d3 %s\n", v, describe(&e, "bin/created", "created-data", b1),
               file_is(&e, "bin/old1", "new1") ? "replaced" : file_is(&e, "bin/old1", "old1") ? "still the old file" : "other",
               file_is(&e, "bin/victim", NULL) ? "removed" : "still there",
               e.c.iface.flush_dir(&e.c, "bin/d1/d2/d3") == NU_FS_OK ? "present" : "absent");
    }
    mark("NUCUT-RESULT dura v=%d created_entry=%d created_data=%d old1_replaced=%d victim_removed=%d dirs=%d other=%d", v,
         !file_is(&e, "bin/created", NULL), file_is(&e, "bin/created", "created-data"), file_is(&e, "bin/old1", "new1"), file_is(&e, "bin/victim", NULL),
         e.c.iface.flush_dir(&e.c, "bin/d1/d2/d3") == NU_FS_OK, file_is(&e, "bin/other", "other-file"));
    NUT_CHECK(e.c.iface.flush_dir(&e.c, "bin/d1/d2/d3") == NU_FS_OK, "mkdirs is durable when it returns\n");
    if (v & 1)
        NUT_CHECK(file_is(&e, "bin/old1", "new1") && file_is(&e, "bin/victim", NULL) && file_is(&e, "bin/other", "other-file") && !file_is(&e, "bin/created", NULL),
                  "after flush_dir the rename, the remove and the create (entry) are on the medium\n");
    wenv_close(&e);
}

/* scenarios: apply N | applyrec R | rollback N | rollbackrec R | dura V | trace apply|rollback
 * dura V: bit 0 = flush_dir of the directory at the end, bit 1 = leave out the flush of another file at the end */
/* ---- the update service, for the scenarios that let it do the recovery at boot (layout s) ---- */
static int svc_install(void)
{
    SC_HANDLE m = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS), sv;
    WCHAR exe[MAX_PATH + 40], *slash;

    if (!m)
        return 0;
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    slash = wcsrchr(exe, L'\\');
    if (!slash)
        return 0;
    wcscpy(slash + 1, L"nitro-update.exe /service");
    sv = CreateServiceW(m, L"NitroUpdate", L"NitroOS Update", SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_IGNORE,
                        exe, NULL, NULL, NULL, L"LocalSystem", NULL);
    if (sv)
        CloseServiceHandle(sv);
    CloseServiceHandle(m);
    RegFlushKey(HKEY_LOCAL_MACHINE);                            /* the registration must be on the disk before the machine is cut */
    return sv != NULL || GetLastError() == ERROR_SERVICE_EXISTS;
}

/* ---- the boot-time native step, for layout n: the program in the system directory and its entry in the session manager's list ---- */
#define SM_KEY     L"SYSTEM\\CurrentControlSet\\Control\\Session Manager"
#define BOOT_FLAG  L"system32\\nutest-bootexec.flag"

/* the list of native programs the session manager runs, as the multi-string it is stored in; *cb receives its size in bytes (0 when absent) */
static WCHAR *bootexec_get(DWORD *cb)
{
    HKEY k;
    DWORD sz = 0, type = 0;
    WCHAR *buf = NULL;

    *cb = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SM_KEY, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return NULL;
    if (RegQueryValueExW(k, L"BootExecute", NULL, &type, NULL, &sz) == ERROR_SUCCESS && type == REG_MULTI_SZ && sz)
    {
        buf = calloc(1, sz + 4 * sizeof(WCHAR));
        if (buf && RegQueryValueExW(k, L"BootExecute", NULL, &type, (LPBYTE)buf, &sz) == ERROR_SUCCESS)
            *cb = sz;
        else
        {
            free(buf);
            buf = NULL;
        }
    }
    RegCloseKey(k);
    return buf;
}

static int bootexec_set(const WCHAR *list, DWORD cb)
{
    HKEY k;
    LONG r;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SM_KEY, 0, KEY_WRITE, &k) != ERROR_SUCCESS)
        return 0;
    r = RegSetValueExW(k, L"BootExecute", 0, REG_MULTI_SZ, (const BYTE *)list, cb);
    RegCloseKey(k);
    RegFlushKey(HKEY_LOCAL_MACHINE);
    return r == ERROR_SUCCESS;
}

static int boot_install(void)
{
    WCHAR self[MAX_PATH], src[MAX_PATH], dst[MAX_PATH], sys[MAX_PATH], flag[MAX_PATH], *slash, *old, *nl;
    DWORD cb = 0, used = 0;
    HANDLE f;

    old = bootexec_get(&cb);
    for (const WCHAR *q = old; q && *q; q += wcslen(q) + 1)
        if (!_wcsicmp(q, L"nitro-bootrec"))
        {
            free(old);
            return 1;                                                           /* an image that has the step registered (built with a root): nothing is copied or flagged */
        }
    free(old);
    GetModuleFileNameW(NULL, self, MAX_PATH);
    wcscpy(src, self);
    slash = wcsrchr(src, L'\\');
    wcscpy(slash + 1, L"nitro-bootrec.exe");
    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    swprintf(dst, L"%ls\\system32\\nitro-bootrec.exe", sys);
    swprintf(flag, L"%ls\\" BOOT_FLAG, sys);
    f = CreateFileW(flag, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);     /* what this program added, so that the clean-up removes only that */
    if (f != INVALID_HANDLE_VALUE)
        CloseHandle(f);
    if (!CopyFileW(src, dst, FALSE))
        return 0;
    f = CreateFileW(dst, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE || !FlushFileBuffers(f))                      /* the program must be on the disk before the machine is cut */
        return 0;
    CloseHandle(f);
    old = bootexec_get(&cb);
    for (const WCHAR *q = old; q && *q; q += wcslen(q) + 1)
        if (!_wcsicmp(q, L"nitro-bootrec"))
        {
            free(old);
            return 1;                                                           /* already there */
        }
    nl = calloc(1, cb + 64 * sizeof(WCHAR));
    if (!nl)
        return 0;
    if (old && cb > 2 * sizeof(WCHAR))
    {
        used = cb / sizeof(WCHAR) - 1;            /* the characters before the final terminator of the list */
        memcpy(nl, old, used * sizeof(WCHAR));
    }
    wcscpy(nl + used, L"nitro-bootrec");
    used += (DWORD)wcslen(L"nitro-bootrec") + 1;
    nl[used++] = 0;
    free(old);
    cb = used * sizeof(WCHAR);
    used = bootexec_set(nl, cb);
    free(nl);
    return (int)used;
}

static void boot_cleanup(const WCHAR *sys)
{
    WCHAR flag[MAX_PATH], exe[MAX_PATH];
    DWORD cb = 0;
    WCHAR *old, *out;

    swprintf(flag, L"%ls\\" BOOT_FLAG, sys);
    if (GetFileAttributesW(flag) == INVALID_FILE_ATTRIBUTES)
        return;
    old = bootexec_get(&cb);
    out = old ? calloc(1, cb + 4 * sizeof(WCHAR)) : NULL;
    if (old && out)
    {
        DWORD o = 0;
        for (const WCHAR *p = old; *p; p += wcslen(p) + 1)
            if (_wcsicmp(p, L"nitro-bootrec"))
            {
                wcscpy(out + o, p);
                o += (DWORD)wcslen(p) + 1;
            }
        out[o++] = 0;
        bootexec_set(out, o * sizeof(WCHAR));
    }
    free(old);
    free(out);
    swprintf(exe, L"%ls\\system32\\nitro-bootrec.exe", sys);
    DeleteFileW(exe);
    DeleteFileW(flag);
}

/* waits for the service to have reconciled once (its record in the registry); fills what it recorded. 0 on timeout. */
static void svc_diag(const char *when)
{
    SC_HANDLE m = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), sv = NULL;
    SERVICE_STATUS st;

    if (!m)
    {
        mark("NUCUT-SVC %s: no service manager (%lu)", when, (unsigned long)GetLastError());
        return;
    }
    sv = OpenServiceW(m, L"NitroUpdate", SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG);
    if (!sv)
        mark("NUCUT-SVC %s: service not registered (%lu)", when, (unsigned long)GetLastError());
    else
    {
        BYTE buf[1024];
        DWORD need = 0;
        QUERY_SERVICE_CONFIGW *c = (QUERY_SERVICE_CONFIGW *)buf;
        if (QueryServiceStatus(sv, &st))
            mark("NUCUT-SVC %s: state %lu", when, (unsigned long)st.dwCurrentState);
        if (QueryServiceConfigW(sv, c, sizeof(buf), &need))
            mark("NUCUT-SVC %s: start type %lu image %ls", when, (unsigned long)c->dwStartType, c->lpBinaryPathName);
        CloseServiceHandle(sv);
    }
    CloseServiceHandle(m);
    {
        HKEY k;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\NitroUpdate", 0, KEY_READ, &k) == ERROR_SUCCESS)
        {
            WCHAR name[64];
            BYTE data[300];
            for (DWORD i = 0;; i++)
            {
                DWORD nl = 64, dl = sizeof(data), ty;
                if (RegEnumValueW(k, i, name, &nl, NULL, &ty, data, &dl) != ERROR_SUCCESS)
                    break;
                if (ty == REG_DWORD)
                    mark("NUCUT-SVC %s: value %ls = %lu", when, name, (unsigned long)*(DWORD *)data);
                else if (ty == REG_SZ || ty == REG_EXPAND_SZ)
                    mark("NUCUT-SVC %s: value %ls = %ls (type %lu)", when, name, (WCHAR *)data, (unsigned long)ty);
                else
                    mark("NUCUT-SVC %s: value %ls type %lu", when, name, (unsigned long)ty);
            }
            RegCloseKey(k);
        }
    }
}

static int svc_wait(DWORD *runs, DWORD *last_exit, DWORD *last_ms, DWORD *waited)
{
    DWORD t0 = GetTickCount();

    for (;;)
    {
        HKEY k;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro\\Update", 0, KEY_READ, &k) == ERROR_SUCCESS)
        {
            DWORD sz = sizeof(DWORD);
            *runs = 0;
            RegQueryValueExW(k, L"Runs", NULL, NULL, (LPBYTE)runs, &sz); sz = sizeof(DWORD);
            RegQueryValueExW(k, L"LastExit", NULL, NULL, (LPBYTE)last_exit, &sz); sz = sizeof(DWORD);
            RegQueryValueExW(k, L"LastMs", NULL, NULL, (LPBYTE)last_ms, &sz);
            RegCloseKey(k);
            if (*runs)
            {
                *waited = GetTickCount() - t0;
                return 1;
            }
        }
        if (GetTickCount() - t0 > 120000)
            return 0;
        Sleep(250);
    }
}

/* staged files left in the directories a layout writes in (on the real system directory: system32 and bin only, not the whole tree) */
static int stage_count(char kind, const WCHAR *root)
{
    if (!is_sys(kind))
        return stage_files_below(root);
    {
        static const WCHAR *const d[] = { L"system32", L"bin" };
        int n = 0;
        for (size_t i = 0; i < 2; i++)
        {
            WCHAR pat[MAX_PATH + 40];
            WIN32_FIND_DATAW fd;
            HANDLE h;
            swprintf(pat, L"%ls\\%ls\\*.nitro-new", root, d[i]);
            h = FindFirstFileW(pat, &fd);
            if (h != INVALID_HANDLE_VALUE)
            {
                do n++; while (FindNextFileW(h, &fd));
                FindClose(h);
            }
        }
        return n;
    }
}

static void row_cut(char kind, const char *scen, unsigned num, int trace)
{
    char st[200];
    int have = read_state(st, sizeof(st));
    int is_rb = !strncmp(scen, "rollback", 8), is_rec = strstr(scen, "rec") != NULL;
    wenv e;
    nu_txn_result res;
    int rc;

    select_set(kind);
    if (!strncmp(scen, "dura", 4))
    {
        cut_dura(kind, (int)num, have);
        return;
    }
    if (!have)
    {
        /* first boot: prepare, then run the operation and stop where asked */
        if (kind == 'n' && !boot_install()) { mark("NUCUT-ERR boot step not installed (%lu)", (unsigned long)GetLastError()); return; }
        if (kind == 's' && !svc_install()) { mark("NUCUT-ERR service not installed (%lu)", (unsigned long)GetLastError()); return; }
        rc = cut_prep(kind, is_rb, &e);
        if (rc) { mark("NUCUT-ERR prep %s", nu_code_name(rc)); return; }
        snprintf(st, sizeof(st), "%s %u", scen, num);
        write_state(st);
        RegFlushKey(HKEY_LOCAL_MACHINE);
        e.c.armed = 1;
        e.c.trace = trace;
        if (is_rec) e.c.stall_rec = num; else e.c.stall_op = num;
        rc = is_rb ? nu_txn_rollback(&e.env, &res) : nu_txn_apply(&e.env, &sel_r2->rel, sel_b2, &res);
        mark("NUCUT-P1DONE %s %u ops=%u recs=%u rc=%s", scen, num, e.c.ops, e.c.recs, nu_code_name(rc));
        nu_txn_result_free(&res);
        write_state("done");
        wenv_close(&e);
        return;
    }
    /* second boot: recover and compare */
    {
        size_t nbad = 99;
        int tree_old, tree_new, seq, stage;
        const WCHAR *root = layout_root(kind);
        int rc2, rc3;

        rc = wenv_open(&e, root);
        if (rc) { mark("NUCUT-RESULT %s %u open=%s", scen, num, nu_code_name(rc)); g_fail++; return; }
        if (kind == 'n')
        {
            /* the boot-time native step has run before anything of this program: it must have finished what was armed and left the rest alone */
            uint8_t *d = NULL;
            size_t n = 0;
            char jk[16] = "", rs[100] = "";
            int needed = -1, acted, pre_old, pre_new, term;

            if (e.env.fs->read(e.env.fs->ctx, NU_P_JOURNAL, &d, &n, NU_TXN_MAX_META) == NU_FS_OK)
            {
                const char *k = NULL, *q = (const char *)d;
                char *z = malloc(n + 1);
                if (z)
                {
                    memcpy(z, d, n);
                    z[n] = 0;
                    for (q = z; (q = strstr(q, "\"k\":\"")) != NULL; q += 5)
                        k = q + 5;
                    if (k)
                        for (size_t i = 0; i < sizeof(jk) - 1 && k[i] && k[i] != '"'; i++)
                            jk[i] = k[i], jk[i + 1] = 0;
                    free(z);
                }
                free(d);
                d = NULL;
            }
            acted = e.env.fs->read(e.env.fs->ctx, NU_P_ENGINE "/bootrec.last", &d, &n, 4096) == NU_FS_OK;
            if (acted)
            {
                size_t m = n < sizeof(rs) - 1 ? n : sizeof(rs) - 1;
                memcpy(rs, d, m);
                rs[m] = 0;
                for (char *c = rs; *c; c++)
                    if (*c == '\n' || *c == '\r') *c = ' ';
                free(d);
            }
            {
                DWORD cb2 = 0;
                WCHAR *lst = bootexec_get(&cb2);
                char line[200] = "";
                for (const WCHAR *q = lst; q && *q; q += wcslen(q) + 1)
                    snprintf(line + strlen(line), sizeof(line) - strlen(line) - 1, "[%ls]", q);
                {
                    WCHAR exe[MAX_PATH];
                    WIN32_FILE_ATTRIBUTE_DATA fa;
                    GetSystemWindowsDirectoryW(exe, MAX_PATH);
                    wcscat(exe, L"\\system32\\nitro-bootrec.exe");
                    if (GetFileAttributesExW(exe, GetFileExInfoStandard, &fa))
                        snprintf(line + strlen(line), sizeof(line) - strlen(line) - 1, " exe=%lu bytes", (unsigned long)fa.nFileSizeLow);
                    else
                        snprintf(line + strlen(line), sizeof(line) - strlen(line) - 1, " exe=missing");
                }
                mark("NUCUT-BOOTEXEC list=%s", line);
                free(lst);
            }
            rc2 = nu_txn_boot_pending(&e.env, &needed);
            pre_old = w32_is_tree(&e, 0);
            pre_new = w32_is_tree(&e, 1);
            term = !strcmp(jk, "COMMIT") || !strcmp(jk, "RBDONE") || !strcmp(jk, "ABORT");
            mark("NUCUT-BOOTREC %s %u journal=%s acted=%d needed=%d tree-before-any-engine-run=%s result='%s'", scen, num, jk[0] ? jk : "none", acted, needed,
                 pre_old ? "OLD" : pre_new ? "NEW" : "MIXED", rs);
            NUT_CHECK(rc2 == NU_OK && needed == 0, "nothing armed is left after the boot step (%s, needed %d)\n", nu_code_name(rc2), needed);
            NUT_CHECK(!acted || (term && !strncmp(rs, "finished", 8)), "when the boot step acted, the transaction is finished (journal %s, '%s')\n", jk, rs);
            NUT_CHECK(!acted || pre_old || pre_new, "when the boot step acted, the tree is wholly release 1 or wholly release 2\n");
            NUT_CHECK(acted || !strcmp(jk, "PLAN") || !strcmp(jk, "STAGED") || !strcmp(jk, "BACKED") || term || !jk[0], "when it did not act, only a planned, staged or backed-up transaction (or none) was there (%s)\n", jk);
            rc = nu_txn_recover(&e.env, &res);          /* what the service does later: the rest */
            mark("NUCUT-RECOVER %s %u rc=%s state=%d", scen, num, nu_code_name(rc), res.state);
            nu_txn_result_free(&res);
        }
        else if (sel_real)
        {
            /* the service does the recovery at this boot: wait for its record, never run the engine here before it */
            DWORD runs = 0, lx = 99, lms = 0, waited = 0;
            int ok;
            svc_diag("at the start of the second boot");
            ok = svc_wait(&runs, &lx, &lms, &waited);
            svc_diag("after the wait");
            if (!ok)
            {
                SC_HANDLE m2 = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), s2 = m2 ? OpenServiceW(m2, L"NitroUpdate", SERVICE_START | SERVICE_QUERY_STATUS) : NULL;
                BOOL st = s2 ? StartServiceW(s2, 0, NULL) : FALSE;
                mark("NUCUT-SVC diagnostic start by hand: %s (error %lu)", st ? "started" : "failed", (unsigned long)GetLastError());
                if (s2) CloseServiceHandle(s2);
                if (m2) CloseServiceHandle(m2);
                Sleep(5000);
                svc_diag("after a start by hand");
            }
            mark("NUCUT-SERVICE %s %u ran=%d runs=%lu exit=%lu service_ms=%lu waited_ms=%lu", scen, num, ok, (unsigned long)runs, (unsigned long)lx, (unsigned long)lms, (unsigned long)waited);
            NUT_CHECK(ok && lx == 0, "the service reconciled at boot and found nothing left (ran %d, exit %lu)\n", ok, (unsigned long)lx);
            memset(&res, 0, sizeof(res));
            rc = ok ? NU_OK : NU_E_FS;
        }
        else
        {
            rc = nu_txn_recover(&e.env, &res);
            mark("NUCUT-RECOVER %s %u rc=%s state=%d left=%u", scen, num, nu_code_name(rc), res.state, (unsigned)res.nleft);
            nu_txn_result_free(&res);
        }
        rc2 = nu_txn_recover(&e.env, &res);              /* a second run changes nothing */
        nu_txn_result_free(&res);
        tree_old = w32_is_tree(&e, 0);
        tree_new = w32_is_tree(&e, 1);
        seq = seq_of(&e);
        stage = stage_count(kind, root);
        rc3 = verify_bad(&e, &nbad);
        mark("NUCUT-RESULT %s %u tree=%s seq=%d stage=%d verify=%s bad=%u again=%s", scen, num, tree_old ? "OLD" : tree_new ? "NEW" : "MIXED", seq, stage,
             nu_code_name(rc3), (unsigned)nbad, nu_code_name(rc2));
        NUT_CHECK(rc == NU_OK && rc2 == NU_OK, "recovery finished (%s, then %s)\n", nu_code_name(rc), nu_code_name(rc2));
        NUT_CHECK(tree_old || tree_new, "the tree is wholly release 1 or wholly release 2\n");
        NUT_CHECK(stage == 0, "no staged file is left (%d)\n", stage);
        NUT_CHECK(rc3 == NU_OK && nbad == 0, "verify against the installed record finds nothing wrong (%s, bad %u)\n", nu_code_name(rc3), (unsigned)nbad);
        NUT_CHECK((tree_old && seq == 1) || (tree_new && seq == 2) || (is_rb && ((tree_old && seq == 1) || (tree_new && seq == 2))),
                  "the installed record agrees with the files (tree %s, seq %d)\n", tree_old ? "OLD" : "NEW", seq);
        wenv_close(&e);
    }
}

/* ---- the machine-wide engine lock ---- */
static DWORD run_prog(const WCHAR *exe, const WCHAR *args)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    WCHAR cmd[MAX_PATH * 2];
    DWORD code = 0xdead;

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    swprintf(cmd, L"\"%ls\" %ls", exe, args);
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return 0xbeef;
    WaitForSingleObject(pi.hProcess, 60000);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return code;
}

static void sys_cleanup(void);
static int engine_dir_exists(const WCHAR *sys);

/* ---- the record key of the service (a throwaway guest only) ---- */
static int key_owner_is_trusted(HKEY k)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    PSID owner = NULL, sy = NULL, ba = NULL;
    int ok = 0;

    if (GetSecurityInfo(k, SE_REGISTRY_KEY, OWNER_SECURITY_INFORMATION, &owner, NULL, NULL, NULL, &sd) == ERROR_SUCCESS && owner &&
        ConvertStringSidToSidA("S-1-5-18", &sy) && ConvertStringSidToSidA("S-1-5-32-544", &ba))
        ok = EqualSid(owner, sy) || EqualSid(owner, ba);
    if (sy) LocalFree(sy);
    if (ba) LocalFree(ba);
    if (sd) LocalFree(sd);
    return ok;
}

static void svc_start_and_wait(void)
{
    SC_HANDLE m = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), sv = m ? OpenServiceW(m, L"NitroUpdate", SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_STOP) : NULL;
    SERVICE_STATUS st;

    if (sv)
    {
        StartServiceW(sv, 0, NULL);
        for (int i = 0; i < 100; i++)
        {
            Sleep(100);
            if (QueryServiceStatus(sv, &st) && st.dwCurrentState == SERVICE_RUNNING)
                break;
        }
        Sleep(500);
        ControlService(sv, SERVICE_CONTROL_STOP, &st);
        for (int i = 0; i < 100 && QueryServiceStatus(sv, &st) && st.dwCurrentState != SERVICE_STOPPED; i++)
            Sleep(100);
        CloseServiceHandle(sv);
    }
    if (m) CloseServiceHandle(m);
}

/* the record of left-out components as the planner reads it from the registry; only on a system that has no record */
static void row_leftout(void)
{
    static const WCHAR base[] = L"SOFTWARE\\ReactOS\\Nitro\\Components";
    static const WCHAR games[] = L"SOFTWARE\\ReactOS\\Nitro\\Components\\games";
    nu_sysview *v;
    const nu_host *h;
    HKEY k;
    DWORD val = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, base, 0, KEY_READ, &k) == ERROR_SUCCESS)
    {
        RegCloseKey(k);
        printf("left-out row: this system has a component record, nothing done\n");
        return;
    }
    v = nu_sysview_open(NULL);
    NUT_CHECK(v != NULL, "open the system view\n");
    if (!v)
        return;
    h = nu_sysview_host(v);
    NUT_CHECK(h->is_left_out && !h->is_left_out(h->ctx, "system32/sol.exe"), "no record: nothing is left out\n");
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, games, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS)
    {
        NUT_CHECK(!h->is_left_out(h->ctx, "system32/sol.exe"), "a component without the value is installed\n");
        RegSetValueExW(k, L"Installed", 0, REG_DWORD, (const BYTE *)&val, sizeof(val));
        NUT_CHECK(h->is_left_out(h->ctx, "System32/sol.exe"), "Installed=0: its files are left out\n");
        NUT_CHECK(!h->is_left_out(h->ctx, "system32/calc.exe") && !h->is_left_out(h->ctx, "system32/ntdll.dll"), "other files are not\n");
        val = 1;
        RegSetValueExW(k, L"Installed", 0, REG_DWORD, (const BYTE *)&val, sizeof(val));
        NUT_CHECK(!h->is_left_out(h->ctx, "system32/sol.exe"), "Installed=1: nothing is left out\n");
        RegCloseKey(k);
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, games);
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, base);
    }
    else
        NUT_CHECK(0, "cannot make the record\n");
    nu_sysview_close(v);
}

static void row_svckey(void)
{
    WCHAR sys[MAX_PATH];
    HKEY k;
    HANDLE tok = NULL;
    TOKEN_PRIVILEGES tp;
    PSID bu = NULL;
    DWORD runs = 0, sz = sizeof(DWORD);
    BOOL wow = FALSE;

    IsWow64Process(GetCurrentProcess(), &wow);
    if (wow)
    {
        printf("svckey row: not run by a 32-bit program on a 64-bit system (the service program refuses there)\n");
        return;
    }
    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    if (engine_dir_exists(sys) || RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro\\Update", 0, KEY_READ, &k) == ERROR_SUCCESS)
    {
        NUT_CHECK(0, "refused to run on a system that has an engine directory or a record key (a throwaway guest only)\n");
        return;
    }
    NUT_CHECK(svc_install(), "register the service\n");
    /* 1. a key that somebody else owns, made before the service ran: it is not written */
    NUT_CHECK(RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro\\Update", 0, NULL, 0, KEY_READ | KEY_WRITE | WRITE_OWNER, NULL, &k, NULL) == ERROR_SUCCESS, "create the key first\n");
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok) && ConvertStringSidToSidA("S-1-5-32-545", &bu))
    {
        DWORD er;
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        LookupPrivilegeValueW(NULL, L"SeRestorePrivilege", &tp.Privileges[0].Luid);
        AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
        er = SetSecurityInfo(k, SE_REGISTRY_KEY, OWNER_SECURITY_INFORMATION, bu, NULL, NULL, NULL);
        NUT_CHECK(er == ERROR_SUCCESS, "give the key another owner (%lu)\n", (unsigned long)er);
    }
    RegCloseKey(k);
    svc_start_and_wait();
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro\\Update", 0, KEY_READ, &k) == ERROR_SUCCESS)
    {
        runs = 0;
        RegQueryValueExW(k, L"Runs", NULL, NULL, (LPBYTE)&runs, &sz);
        NUT_CHECK(runs == 0, "the service wrote nothing into a key that another owner made (Runs %lu)\n", (unsigned long)runs);
        RegCloseKey(k);
    }
    /* 2. no key: the service makes it with its own descriptor, owned by the system or the administrators, and writes */
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro\\Update");
    svc_start_and_wait();
    NUT_CHECK(RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro\\Update", 0, KEY_READ | READ_CONTROL, &k) == ERROR_SUCCESS, "the service made its key\n");
    if (k)
    {
        PSECURITY_DESCRIPTOR sd = NULL;
        LPSTR str = NULL;

        runs = 0; sz = sizeof(DWORD);
        RegQueryValueExW(k, L"Runs", NULL, NULL, (LPBYTE)&runs, &sz);
        NUT_CHECK(runs >= 1, "...and wrote its record (Runs %lu)\n", (unsigned long)runs);
        NUT_CHECK(key_owner_is_trusted(k), "...owned by the system or the administrators\n");
        if (GetSecurityInfo(k, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd) == ERROR_SUCCESS &&
            ConvertSecurityDescriptorToStringSecurityDescriptorA(sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &str, NULL))
        {
            printf("MEAS record key security: %s\n", str);
            NUT_CHECK(strstr(str, "D:P") && strstr(str, ";;;SY)") && strstr(str, ";;;BA)") && !strstr(str, ";;;WD") && !strstr(str, "KA;;;BU"), "an explicit protected list: the system and the administrators write, users read\n");
            LocalFree(str);
        }
        else
            NUT_CHECK(0, "the security of the key can be read\n");
        if (sd) LocalFree(sd);
        RegCloseKey(k);
    }
    if (bu) LocalFree(bu);
    if (tok) CloseHandle(tok);
    sys_cleanup();
}

/* the service tells the service manager, every few seconds, that a long first run still makes progress: the engine lock is held by this program for
 * longer than the checkpoint period, the service waits for it (ten seconds at most) in START_PENDING, and its checkpoint must rise meanwhile */
static void row_svcckpt(void)
{
    WCHAR sys[MAX_PATH];
    BOOL wow = FALSE;
    nu_w32fs *w = NULL;
    nu_fs *fs = NULL;
    nu_lock *l = NULL;
    SC_HANDLE m, sv;
    HKEY rk;
    SERVICE_STATUS_PROCESS ssp;
    DWORD need, first_cp = 0, last_cp = 0, max_cp = 0, pend_samples = 0, t0;
    int r;

    IsWow64Process(GetCurrentProcess(), &wow);
    if (wow)
    {
        printf("svcckpt row: not run by a 32-bit program on a 64-bit system (the service program refuses there)\n");
        return;
    }
    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    if (engine_dir_exists(sys) || RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro\\Update", 0, KEY_READ, &rk) == ERROR_SUCCESS)
    {
        NUT_CHECK(0, "refused to run on a system that has an engine directory or a record key (a throwaway guest only)\n");
        return;
    }
    NUT_CHECK(svc_install(), "register the service\n");
    NUT_CHECK(nu_fs_win32_open(sys, &w, &fs) == NU_OK, "open the system directory\n");
    if (!w)
        return;
    r = nu_lock_acquire(w, &l, 0, 1);
    NUT_CHECK(r == NU_LOCK_OK, "take the engine lock (%d)\n", r);
    m = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    sv = m ? OpenServiceW(m, L"NitroUpdate", SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_STOP) : NULL;
    NUT_CHECK(sv != NULL, "open the service\n");
    if (sv && r == NU_LOCK_OK)
    {
        StartServiceW(sv, 0, NULL);
        t0 = GetTickCount();
        while (GetTickCount() - t0 < 30000)
        {
            if (!QueryServiceStatusEx(sv, SC_STATUS_PROCESS_INFO, (LPBYTE)&ssp, sizeof(ssp), &need))
                break;
            if (ssp.dwCurrentState == SERVICE_START_PENDING)
            {
                if (!pend_samples)
                    first_cp = ssp.dwCheckPoint;
                pend_samples++;
                last_cp = ssp.dwCheckPoint;
                if (last_cp > max_cp)
                    max_cp = last_cp;
            }
            else if (ssp.dwCurrentState == SERVICE_RUNNING)
                break;
            Sleep(200);
        }
        printf("MEAS svcckpt: start-pending samples %lu, checkpoint first %lu last %lu, waited %lu ms, final state %lu\n", (unsigned long)pend_samples,
               (unsigned long)first_cp, (unsigned long)last_cp, (unsigned long)(GetTickCount() - t0), (unsigned long)ssp.dwCurrentState);
        NUT_CHECK(pend_samples > 10, "the service stayed in start-pending while the lock was held (%lu samples)\n", (unsigned long)pend_samples);
        NUT_CHECK(last_cp >= 2, "its checkpoint rose above the first one while it waited (%lu to %lu)\n", (unsigned long)first_cp, (unsigned long)last_cp);
        NUT_CHECK(ssp.dwCurrentState == SERVICE_RUNNING, "it gave up on the lock after its wait and runs (state %lu)\n", (unsigned long)ssp.dwCurrentState);
    }
    if (l)
        nu_lock_release(l);
    if (sv) CloseServiceHandle(sv);
    if (m) CloseServiceHandle(m);
    nu_fs_win32_close(w);
    sys_cleanup();
}

/* ---- a real standard-user account, made by this row in the guest only (a throwaway guest), with a random password that is never printed or kept, removed
 * at the end whatever happens: it tries to take the engine lock's place and the record key ---- */
typedef struct { LPWSTR name, password; DWORD age, priv; LPWSTR home, comment; DWORD flags; LPWSTR script; } nu_userinfo1;
typedef DWORD (WINAPI *nu_useradd_fn)(LPCWSTR, DWORD, LPBYTE, LPDWORD);
typedef DWORD (WINAPI *nu_userdel_fn)(LPCWSTR, LPCWSTR);
typedef DWORD (WINAPI *nu_usergetinfo_fn)(LPCWSTR, LPCWSTR, DWORD, LPBYTE *);
typedef BOOLEAN (WINAPI *nu_genrandom_fn)(PVOID, ULONG);
typedef DWORD (WINAPI *nu_bufferfree_fn)(LPVOID);

static void row_squat(void)
{
    static const WCHAR user[] = L"nutestsq";
    static const char alpha[] = "abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    WCHAR sys[MAX_PATH], lockp[MAX_PATH], other[MAX_PATH], pw[32];
    HMODULE na = LoadLibraryW(L"netapi32.dll"), adv = GetModuleHandleW(L"advapi32.dll");
    nu_useradd_fn add = na ? (nu_useradd_fn)GetProcAddress(na, "NetUserAdd") : NULL;
    nu_userdel_fn del = na ? (nu_userdel_fn)GetProcAddress(na, "NetUserDel") : NULL;
    nu_usergetinfo_fn get = na ? (nu_usergetinfo_fn)GetProcAddress(na, "NetUserGetInfo") : NULL;
    nu_genrandom_fn rnd = adv ? (nu_genrandom_fn)GetProcAddress(adv, "SystemFunction036") : NULL;
    nu_bufferfree_fn free_buf = na ? (nu_bufferfree_fn)GetProcAddress(na, "NetApiBufferFree") : NULL;
    LPBYTE nbuf = NULL;
    nu_userinfo1 ui;
    BYTE rb[32];
    DWORD perr = 0, na_rc, e1, e2, e3, e4, e5, e6;
    HANDLE tok = NULL, h;
    BOOL member = TRUE, made = FALSE;
    PSID ba = NULL;
    nu_w32fs *w = NULL;
    nu_fs *fs = NULL;
    nu_lock *l = NULL;
    HKEY rk;
    int r;

    NUT_CHECK(add && del && get && rnd, "the account functions are there\n");
    if (!(add && del && get && rnd))
        return;
    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    if (engine_dir_exists(sys) || RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro", 0, KEY_READ, &rk) == ERROR_SUCCESS)
    {
        NUT_CHECK(0, "refused to run on a system that has an engine directory or a Nitro key (a throwaway guest only)\n");
        return;
    }
    if (get(NULL, user, 1, &nbuf) == 0)
    {
        if (nbuf && free_buf) free_buf(nbuf);
        NUT_CHECK(0, "the account name of the row is already there: refused\n");
        return;
    }
    rnd(rb, sizeof(rb));
    for (int i = 0; i < 24; i++)
        pw[i] = alpha[rb[i] % (sizeof(alpha) - 1)];
    pw[0] = L'A'; pw[1] = L'z'; pw[2] = L'7'; pw[3] = L'#';                 /* complexity rules */
    pw[24] = 0;
    SecureZeroMemory(rb, sizeof(rb));                                       /* the bytes the password came from are not kept either */
    memset(&ui, 0, sizeof(ui));
    ui.name = (LPWSTR)user;
    ui.password = pw;
    ui.priv = 1;                                                            /* USER_PRIV_USER */
    ui.flags = 0x0001 | 0x10000;                                            /* UF_SCRIPT | UF_DONT_EXPIRE_PASSWD */
    na_rc = add(NULL, 1, (LPBYTE)&ui, &perr);
    made = na_rc == 0;
    NUT_CHECK(made, "make a standard account (status %lu)\n", (unsigned long)na_rc);
    if (made)
    {
        NUT_CHECK(nu_fs_win32_open(sys, &w, &fs) == NU_OK, "open the system directory\n");
        r = w ? nu_lock_acquire(w, &l, 0, 1) : NU_LOCK_ERROR;
        NUT_CHECK(r == NU_LOCK_OK, "take the engine lock (%d)\n", r);
        swprintf(lockp, L"%ls\\system32\\nitro\\lock", sys);
        swprintf(other, L"%ls\\system32\\nitro\\squat", sys);
        if (LogonUserW((LPWSTR)user, (LPWSTR)L".", pw, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &tok))
        {
            ConvertStringSidToSidA("S-1-5-32-544", &ba);
            CheckTokenMembership(tok, ba, &member);
            NUT_CHECK(!member, "the account is not an administrator\n");
            if (ImpersonateLoggedOnUser(tok))
            {
                h = CreateFileW(lockp, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
                e1 = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
                if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
                h = CreateFileW(other, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
                e2 = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
                if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); DeleteFileW(other); }
                e3 = DeleteFileW(lockp) ? 0 : GetLastError();
                e4 = MoveFileExW(lockp, other, 0) ? 0 : GetLastError();
                e5 = RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro", 0, NULL, 0, KEY_WRITE, NULL, &rk, NULL);
                if (e5 == ERROR_SUCCESS) RegCloseKey(rk);
                e6 = RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\NutestSq", 0, NULL, 0, KEY_WRITE, NULL, &rk, NULL);
                if (e6 == ERROR_SUCCESS) RegCloseKey(rk);
                RevertToSelf();
                printf("MEAS standard account: open lock %lu, create next to it %lu, delete lock %lu, rename lock %lu, create SOFTWARE\\Nitro %lu, create another key below SOFTWARE %lu\n",
                       (unsigned long)e1, (unsigned long)e2, (unsigned long)e3, (unsigned long)e4, (unsigned long)e5, (unsigned long)e6);
                RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\NutestSq");
                RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro");
                NUT_CHECK(e1 == ERROR_ACCESS_DENIED && e2 == ERROR_ACCESS_DENIED && e3 == ERROR_ACCESS_DENIED && e4 == ERROR_ACCESS_DENIED,
                          "the account can neither open, delete nor rename the lock, nor create a file next to it\n");
                NUT_CHECK(e5 == ERROR_ACCESS_DENIED, "the account cannot make the Nitro key below SOFTWARE\n");
            }
            else
                NUT_CHECK(0, "impersonate the account (%lu)\n", (unsigned long)GetLastError());
        }
        else
            NUT_CHECK(0, "log the account on (%lu)\n", (unsigned long)GetLastError());
    }
    if (tok) CloseHandle(tok);
    if (ba) LocalFree(ba);
    if (l) nu_lock_release(l);
    if (w) nu_fs_win32_close(w);
    if (made)
    {
        NUT_CHECK(del(NULL, user) == 0, "remove the account\n");
        nbuf = NULL;
        NUT_CHECK(get(NULL, user, 1, &nbuf) != 0, "the account is gone\n");
        if (nbuf && free_buf) free_buf(nbuf);
    }
    SecureZeroMemory(pw, sizeof(pw));
    sys_cleanup();
}

/* the path to the record key: SOFTWARE\Nitro and Update. A parent that somebody else owns, and a registry link in place of the last key, must not make the
 * service write anywhere; a clean system gets both keys with the explicit list */
static void set_key_owner(HKEY k, const char *sidstr)
{
    HANDLE tok = NULL;
    TOKEN_PRIVILEGES tp;
    PSID bu = NULL;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok) && ConvertStringSidToSidA(sidstr, &bu))
    {
        DWORD er;
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        LookupPrivilegeValueW(NULL, L"SeRestorePrivilege", &tp.Privileges[0].Luid);
        AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
        er = SetSecurityInfo(k, SE_REGISTRY_KEY, OWNER_SECURITY_INFORMATION, bu, NULL, NULL, NULL);
        NUT_CHECK(er == ERROR_SUCCESS, "give the key another owner (%lu)\n", (unsigned long)er);
    }
    if (bu) LocalFree(bu);
    if (tok) CloseHandle(tok);
}

static void set_key_owner_bu(HKEY k)
{
    set_key_owner(k, "S-1-5-32-545");
}

static int key_has_value(const WCHAR *path, const WCHAR *name)
{
    HKEY k;
    int has = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &k) == ERROR_SUCCESS)
    {
        has = RegQueryValueExW(k, name, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
        RegCloseKey(k);
    }
    return has;
}

static void row_svcpath(void)
{
    WCHAR sys[MAX_PATH];
    HKEY k, n = NULL, lk;
    BOOL wow = FALSE;
    LONG er;
    static const WCHAR target[] = L"\\Registry\\Machine\\SOFTWARE\\NutestDecoy";

    IsWow64Process(GetCurrentProcess(), &wow);
    if (wow)
    {
        printf("svcpath row: not run by a 32-bit program on a 64-bit system (the service program refuses there)\n");
        return;
    }
    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    if (engine_dir_exists(sys) || RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro", 0, KEY_READ, &k) == ERROR_SUCCESS)
    {
        NUT_CHECK(0, "refused to run on a system that has an engine directory or a Nitro key (a throwaway guest only)\n");
        return;
    }
    NUT_CHECK(svc_install(), "register the service\n");
    /* A. the Nitro key is owned by somebody else: nothing is made below it, nothing written */
    NUT_CHECK(RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro", 0, NULL, 0, KEY_READ | KEY_WRITE | WRITE_OWNER, NULL, &k, NULL) == ERROR_SUCCESS, "create the Nitro key first\n");
    set_key_owner_bu(k);
    RegCloseKey(k);
    svc_start_and_wait();
    NUT_CHECK(RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro\\Update", 0, KEY_READ, &k) != ERROR_SUCCESS, "the service made no key below a Nitro key that another owner made\n");
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro\\Update");
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro");
    /* B. a registry link in place of the record key, pointing at a key the administrators own: the target is not written */
    NUT_CHECK(RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\NutestDecoy", 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS, "make the decoy key\n");
    RegCloseKey(k);
    NUT_CHECK(RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro", 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &n, NULL) == ERROR_SUCCESS, "make the Nitro key\n");
    er = RegCreateKeyExW(n, L"Update", 0, NULL, REG_OPTION_CREATE_LINK, KEY_ALL_ACCESS | KEY_CREATE_LINK, NULL, &lk, NULL);
    NUT_CHECK(er == ERROR_SUCCESS, "make a registry link named Update (%ld)\n", (long)er);
    if (er == ERROR_SUCCESS)
    {
        er = RegSetValueExW(lk, L"SymbolicLinkValue", 0, REG_LINK, (const BYTE *)target, (DWORD)(wcslen(target) * sizeof(WCHAR)));
        NUT_CHECK(er == ERROR_SUCCESS, "point the link at the decoy (%ld)\n", (long)er);
        RegCloseKey(lk);
        /* the link key is owned by the administrators, so the owner check passes and only the link check can refuse it */
        if (RegOpenKeyExW(n, L"Update", REG_OPTION_OPEN_LINK, KEY_READ | WRITE_OWNER | READ_CONTROL, &lk) == ERROR_SUCCESS)
        {
            PSID own = NULL;
            PSECURITY_DESCRIPTOR osd = NULL;
            LPSTR os = NULL;
            HKEY wk;

            set_key_owner(lk, "S-1-5-32-544");
            if (GetSecurityInfo(lk, SE_REGISTRY_KEY, OWNER_SECURITY_INFORMATION, &own, NULL, NULL, NULL, &osd) == ERROR_SUCCESS && own &&
                ConvertSidToStringSidA(own, &os))
            {
                printf("MEAS link key owner: %s\n", os);
                NUT_CHECK(!strcmp(os, "S-1-5-32-544"), "the link key is owned by the administrators\n");
                LocalFree(os);
            }
            if (osd) LocalFree(osd);
            RegCloseKey(lk);
            /* can a value be written into a link key at all? (what the service would do without the check) */
            if (RegOpenKeyExW(n, L"Update", REG_OPTION_OPEN_LINK, KEY_SET_VALUE, &wk) == ERROR_SUCCESS)
            {
                DWORD one = 1;
                LONG we = RegSetValueExW(wk, L"NutestProbe", 0, REG_DWORD, (const BYTE *)&one, sizeof(one));

                printf("MEAS value write into a link key by the administrator: %ld\n", (long)we);
                RegDeleteValueW(wk, L"NutestProbe");
                RegCloseKey(wk);
            }
        }
        svc_start_and_wait();
        NUT_CHECK(!key_has_value(L"SOFTWARE\\NutestDecoy", L"Runs"), "the service wrote nothing into the key that the link points at\n");
        if (RegOpenKeyExW(n, L"Update", REG_OPTION_OPEN_LINK, KEY_READ, &lk) == ERROR_SUCCESS)
        {
            NUT_CHECK(RegQueryValueExW(lk, L"Runs", NULL, NULL, NULL, NULL) != ERROR_SUCCESS, "...nor into the link itself\n");
            RegCloseKey(lk);
        }
        if (RegOpenKeyExW(n, L"Update", REG_OPTION_OPEN_LINK, DELETE, &lk) == ERROR_SUCCESS)
        {
            NtDeleteKey(lk);
            RegCloseKey(lk);
        }
    }
    RegCloseKey(n);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro");
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\NutestDecoy");
    /* C. nothing there: the service makes both keys with the explicit list, owned by the system or the administrators */
    svc_start_and_wait();
    NUT_CHECK(RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro", 0, KEY_READ | READ_CONTROL, &k) == ERROR_SUCCESS, "the service made the Nitro key\n");
    if (k)
    {
        PSECURITY_DESCRIPTOR sd = NULL;
        LPSTR str = NULL;

        NUT_CHECK(key_owner_is_trusted(k), "...owned by the system or the administrators\n");
        if (GetSecurityInfo(k, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd) == ERROR_SUCCESS &&
            ConvertSecurityDescriptorToStringSecurityDescriptorA(sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &str, NULL))
        {
            printf("MEAS Nitro key security: %s\n", str);
            NUT_CHECK(strstr(str, "D:P") && strstr(str, ";;;SY)") && strstr(str, ";;;BA)") && !strstr(str, ";;;WD") && !strstr(str, "KA;;;BU"), "an explicit protected list on the Nitro key too\n");
            LocalFree(str);
        }
        if (sd) LocalFree(sd);
        RegCloseKey(k);
    }
    NUT_CHECK(key_has_value(L"SOFTWARE\\Nitro\\Update", L"Runs"), "...and the record is written below it\n");
    sys_cleanup();
}

/* ---- the engine lock: a file in the engine directory of the real system directory (a throwaway guest only) ---- */
static void sys_cleanup(void)
{
    WCHAR sys[MAX_PATH], p[MAX_PATH];
    SC_HANDLE m = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);

    if (m)
    {
        SC_HANDLE sv = OpenServiceW(m, L"NitroUpdate", SERVICE_ALL_ACCESS);
        if (sv)
        {
            SERVICE_STATUS st;
            ControlService(sv, SERVICE_CONTROL_STOP, &st);
            for (int i = 0; i < 100 && QueryServiceStatus(sv, &st) && st.dwCurrentState != SERVICE_STOPPED; i++)
                Sleep(100);
            DeleteService(sv);
            CloseServiceHandle(sv);
        }
        CloseServiceHandle(m);
    }
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro\\Update");
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Nitro");                    /* only when empty */
    if (GetSystemWindowsDirectoryW(sys, MAX_PATH))
    {
        boot_cleanup(sys);
        static const WCHAR *const files[] = { L"system32\\nutest-a.dll", L"system32\\nutest-b.dll", L"system32\\nutest-old.dll", L"system32\\nutest-same.dll", L"bin\\nutest-new.dll", L"system32\\nutest-canary.dll", L"bin\\nutest-canary2.dll" };

        for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
        {
            swprintf(p, L"%ls\\%ls", sys, files[i]);
            DeleteFileW(p);
            wcscat(p, L".nitro-new");
            DeleteFileW(p);
        }
        swprintf(p, L"%ls\\system32\\nitro", sys);
        rm_tree(p);
        swprintf(p, L"%ls\\bin", sys);
        RemoveDirectoryW(p);
    }
    RegFlushKey(HKEY_LOCAL_MACHINE);
}

static int engine_dir_exists(const WCHAR *sys)
{
    WCHAR p[MAX_PATH];

    swprintf(p, L"%ls\\system32\\nitro", sys);
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

static void row_lock(void)
{
    WCHAR self[MAX_PATH], upd[MAX_PATH], sys[MAX_PATH], lockp[MAX_PATH], *slash;
    nu_lock *l = NULL, *l2 = NULL;
    nu_w32fs *w = NULL;
    nu_fs *fs = NULL;
    int r;
    DWORD x;

    GetModuleFileNameW(NULL, self, MAX_PATH);
    wcscpy(upd, self);
    slash = wcsrchr(upd, L'\\');
    wcscpy(slash + 1, L"nitro-update.exe");
    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    if (engine_dir_exists(sys))
    {
        printf("lock row: the system directory has an engine directory already; this row runs on a throwaway guest only\n");
        NUT_CHECK(0, "refused to run on a system that has an engine directory\n");
        return;
    }
    swprintf(lockp, L"%ls\\system32\\nitro\\lock", sys);
    NUT_CHECK(nu_fs_win32_open(sys, &w, &fs) == NU_OK, "open the system directory\n");
    if (!w)
        return;
    r = nu_lock_acquire(w, &l2, 0, 0);
    NUT_CHECK(r == NU_LOCK_NONE && !l2 && !engine_dir_exists(sys), "no engine directory: no lock, nothing created (%d)\n", r);
    r = nu_lock_acquire(w, &l, 0, 1);
    NUT_CHECK(r == NU_LOCK_OK, "take the engine lock (%d)\n", r);
    x = run_prog(self, L"lockchild try");
    NUT_CHECK(x == NU_LOCK_BUSY, "another process cannot take it: busy (exit %lu)\n", (unsigned long)x);
    r = nu_lock_acquire(w, &l2, 0, 0);
    NUT_CHECK(r == NU_LOCK_BUSY, "nor can this process a second time (%d)\n", r);
    {
        BOOL wow = FALSE;
        IsWow64Process(GetCurrentProcess(), &wow);
        x = run_prog(upd, L"recover");
        NUT_CHECK(x == (wow ? 13u : 12u), "the update program says %s (exit %lu)\n", wow ? "it is not a native program here" : "another engine runs", (unsigned long)x);
    }
    /* a program that has no right to the directory cannot take the name, hold the lock or remove it. The squatter is a thread of this process with
     * a restricted token (the system and the administrators switched off, privileges removed): it is NOT a standard user account (a real
     * standard-user account is a separate row); it shows that the rights of the file, not the name, decide */
    {
        HANDLE tok = NULL, rtok = NULL, itok = NULL;
        PSID sy = NULL, ba = NULL;
        BOOL member = TRUE, have = FALSE;

        if (OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &tok) &&
            ConvertStringSidToSidA("S-1-5-18", &sy) && ConvertStringSidToSidA("S-1-5-32-544", &ba))
        {
            SID_AND_ATTRIBUTES dis[2];
            dis[0].Sid = sy; dis[0].Attributes = 0;
            dis[1].Sid = ba; dis[1].Attributes = 0;
            if (CreateRestrictedToken(tok, DISABLE_MAX_PRIVILEGE, 2, dis, 0, NULL, 0, NULL, &rtok) &&
                DuplicateTokenEx(rtok, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &itok))
                have = TRUE;
        }
        NUT_CHECK(have, "a restricted token for the squatter (%lu)\n", (unsigned long)GetLastError());
        if (have && SetThreadToken(NULL, itok))
        {
            HANDLE h;
            WCHAR other[MAX_PATH];
            DWORD e1, e2, e3, e4;

            CheckTokenMembership(itok, ba, &member);
            swprintf(other, L"%ls\\system32\\nitro\\squat", sys);
            h = CreateFileW(lockp, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
            e1 = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
            h = CreateFileW(other, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
            e2 = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
            if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); DeleteFileW(other); }
            e3 = DeleteFileW(lockp) ? 0 : GetLastError();
            e4 = MoveFileExW(lockp, other, 0) ? 0 : GetLastError();
            RevertToSelf();
            printf("MEAS squatter (restricted token, administrators member %d): open lock %lu, create other file %lu, delete lock %lu, rename lock %lu\n",
                   (int)member, (unsigned long)e1, (unsigned long)e2, (unsigned long)e3, (unsigned long)e4);
            NUT_CHECK(!member, "the squatter's token does not have the administrators\n");
            NUT_CHECK(e1 == ERROR_ACCESS_DENIED && e2 == ERROR_ACCESS_DENIED && e3 == ERROR_ACCESS_DENIED && e4 == ERROR_ACCESS_DENIED,
                      "the squatter can neither open, replace, delete nor rename the lock, nor create a file next to it\n");
        }
        if (itok) CloseHandle(itok);
        if (rtok) CloseHandle(rtok);
        if (tok) CloseHandle(tok);
        if (sy) LocalFree(sy);
        if (ba) LocalFree(ba);
    }
    nu_lock_release(l);
    x = run_prog(self, L"lockchild try");
    NUT_CHECK(x == NU_LOCK_OK, "after the release another process takes it (exit %lu)\n", (unsigned long)x);
    {
        /* an engine directory that anyone can write in is not one to put a lock in: the lock is refused, and nothing is created in it */
        PSECURITY_DESCRIPTOR sdw = NULL;
        PACL dacl = NULL;
        BOOL present = FALSE, def = FALSE;
        WCHAR eng[MAX_PATH], pre[MAX_PATH];

        swprintf(eng, L"%ls\\system32\\nitro", sys);
        swprintf(pre, L"%ls\\system32\\nitro\\lock", sys);
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;OICI;FA;;;WD)(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &sdw, NULL) &&
            GetSecurityDescriptorDacl(sdw, &present, &dacl, &def) &&
            SetNamedSecurityInfoW(eng, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL, dacl, NULL) == ERROR_SUCCESS)
        {
            DeleteFileW(pre);
            r = nu_lock_acquire(w, &l2, 0, 0);
            NUT_CHECK(r == NU_LOCK_ERROR && !l2, "an engine directory that Everyone can write in: no lock (%d)\n", r);
            NUT_CHECK(GetFileAttributesW(pre) == INVALID_FILE_ATTRIBUTES, "...and no lock file is created in it\n");
            if (l2) nu_lock_release(l2);
            l2 = NULL;
            LocalFree(sdw);
            sdw = NULL;
            if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &sdw, NULL) &&
                GetSecurityDescriptorDacl(sdw, &present, &dacl, &def))
                SetNamedSecurityInfoW(eng, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL, dacl, NULL);
        }
        else
            NUT_CHECK(0, "make the engine directory writable by Everyone for the row (%lu)\n", (unsigned long)GetLastError());
        if (sdw) LocalFree(sdw);
    }
    x = run_prog(self, L"lockchild die");
    NUT_CHECK(x == NU_LOCK_OK, "a holder that ends without releasing (exit %lu)\n", (unsigned long)x);
    r = nu_lock_acquire(w, &l2, 5000, 0);
    NUT_CHECK(r == NU_LOCK_OK, "its lock is handed on, not stuck (%d)\n", r);
    {
        PSECURITY_DESCRIPTOR sd = NULL;
        LPSTR str = NULL;

        if (GetNamedSecurityInfoW(lockp, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd) == ERROR_SUCCESS &&
            ConvertSecurityDescriptorToStringSecurityDescriptorA(sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &str, NULL))
        {
            printf("MEAS lock security: %s\n", str);
            NUT_CHECK(strstr(str, ";;;SY)") && strstr(str, ";;;BA)") && !strstr(str, ";;;WD") && !strstr(str, ";;;BU") && !strstr(str, ";;;AU"), "only the system and the administrators\n");
            LocalFree(str);
        }
        else
            NUT_CHECK(0, "the security of the lock file can be read (%lu)\n", (unsigned long)GetLastError());
        if (sd) LocalFree(sd);
    }
    nu_lock_release(l2);
    nu_fs_win32_close(w);
    sys_cleanup();
}

static int lockchild(const char *how)
{
    WCHAR sys[MAX_PATH];
    nu_w32fs *w = NULL;
    nu_fs *fs = NULL;
    nu_lock *l = NULL;
    int r;

    nu_fs_win32_test_allow_wow64 = 1;           /* the parent decides what the product answer is; this process only holds or takes the lock */
    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    if (nu_fs_win32_open(sys, &w, &fs))
        return NU_LOCK_ERROR;
    r = nu_lock_acquire(w, &l, 0, 0);
    if (r != NU_LOCK_OK)
        return r;
    if (!strcmp(how, "die"))
        ExitProcess(0);                 /* without a release */
    nu_lock_release(l);
    nu_fs_win32_close(w);
    return NU_LOCK_OK;
}

/* Starts a native program the way the session manager does (RtlCreateUserProcess, resume, wait). The status of the creation is printed: a Win32 program
 * cannot start a native image with CreateProcess. Returns the exit status, or 0xdead0000 | creation status low word when it could not be created. */
static DWORD run_native(const WCHAR *dospath, DWORD wait_ms)
{
    UNICODE_STRING nt, cmd;
    PRTL_USER_PROCESS_PARAMETERS pp = NULL;
    RTL_USER_PROCESS_INFORMATION pi;
    NTSTATUS st;
    DWORD code = 0xdead0001, w;

    if (!RtlDosPathNameToNtPathName_U(dospath, &nt, NULL, NULL))
        return 0xdead0002;
    RtlInitUnicodeString(&cmd, dospath);
    st = RtlCreateProcessParameters(&pp, &cmd, NULL, NULL, &cmd, NULL, NULL, NULL, NULL, NULL);
    if (!NT_SUCCESS(st))
        return 0xdead0003;
    memset(&pi, 0, sizeof(pi));
    pi.Size = sizeof(pi);
    st = RtlCreateUserProcess(&nt, OBJ_CASE_INSENSITIVE, pp, NULL, NULL, NULL, FALSE, NULL, NULL, &pi);
    if (!NT_SUCCESS(st))
    {
        printf("MEAS native: create %ls failed 0x%08lx\n", dospath, (unsigned long)st);
        return 0xdead0000 | (st & 0xffff);
    }
    printf("MEAS native: created, subsystem %u\n", (unsigned)pi.ImageInformation.SubSystemType);
    NtResumeThread(pi.ThreadHandle, NULL);
    w = WaitForSingleObject(pi.ProcessHandle, wait_ms);
    if (w == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.ProcessHandle, &code);
    else
        code = 0xdead0004;
    NtClose(pi.ThreadHandle);
    NtClose(pi.ProcessHandle);
    return code;
}

/* ---- the boot-time native step against hostile and damaged journals (a throwaway guest only) ---- */
typedef struct jrecs { char **b; size_t n; } jrecs;

static void jrecs_parse(const uint8_t *j, size_t jl, jrecs *r)
{
    size_t pos = 0;

    r->b = NULL; r->n = 0;
    while (pos < jl)
    {
        const uint8_t *nl = memchr(j + pos, '\n', jl - pos), *tab = NULL;
        size_t ll, bl;

        if (!nl) break;
        ll = (size_t)(nl - (j + pos));
        while (ll && j[pos + ll - 1] == ' ') ll--;
        for (size_t i = ll; i > 0; i--) if (j[pos + i - 1] == '\t') { tab = j + pos + i - 1; break; }
        if (!tab) break;
        bl = (size_t)(tab - (j + pos));
        r->b = realloc(r->b, (r->n + 1) * sizeof(char *));
        r->b[r->n] = malloc(bl + 1);
        memcpy(r->b[r->n], j + pos, bl);
        r->b[r->n][bl] = 0;
        r->n++;
        pos = (size_t)(nl - j) + 1;
    }
}

static void jrecs_free(jrecs *r) { for (size_t i = 0; i < r->n; i++) free(r->b[i]); free(r->b); }

/* the journal file of these bodies with a valid hash chain, each record padded to 4096 bytes as the engine writes it */
static uint8_t *jseal(char **bodies, const size_t *blen, size_t n, size_t *out_len)
{
    size_t cap = 1 << 16, len = 0;
    uint8_t *o = malloc(cap);
    char prev[65], hx[65];

    memset(prev, '0', 64); prev[64] = 0;
    for (size_t i = 0; i < n; i++)
    {
        nu_sha256 c;
        uint8_t h[32];
        size_t need = blen[i] + 1 + 64 + 1 + 4096;

        nu_sha256_init(&c); nu_sha256_update(&c, prev, 64); nu_sha256_update(&c, bodies[i], blen[i]); nu_sha256_final(&c, h);
        nu_hex(h, 32, hx);
        if (len + need > cap) { while (len + need > cap) cap *= 2; o = realloc(o, cap); }
        memcpy(o + len, bodies[i], blen[i]); len += blen[i];
        o[len++] = '\t';
        memcpy(o + len, hx, 64); len += 64;
        {
            size_t used = (len + 1) % 4096, pad = used ? 4096 - used : 0;
            memset(o + len, ' ', pad); len += pad;
        }
        o[len++] = '\n';
        memcpy(prev, hx, 65);
    }
    *out_len = len;
    return o;
}

static uint32_t g_jr = 88172645u;
static uint32_t jrnd(void) { g_jr ^= g_jr << 13; g_jr ^= g_jr >> 17; g_jr ^= g_jr << 5; return g_jr; }

static uint64_t file_fnv(const WCHAR *path)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    uint64_t x = 1469598103934665603ull;
    BYTE buf[4096];
    DWORD got;

    if (h == INVALID_HANDLE_VALUE)
        return 0;
    while (ReadFile(h, buf, sizeof(buf), &got, NULL) && got)
        for (DWORD i = 0; i < got; i++)
            x = (x ^ buf[i]) * 1099511628211ull;
    CloseHandle(h);
    return x;
}

static void put_file(const WCHAR *path, const void *data, size_t len)
{
    HANDLE h;
    DWORD put;

    DeleteFileW(path);
    h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return;
    for (size_t off = 0; off < len; off += put)
    {
        DWORD chunk = (DWORD)((len - off) > (1u << 20) ? (1u << 20) : (len - off));
        if (!WriteFile(h, (const BYTE *)data + off, chunk, &put, NULL) || !put)
            break;
    }
    FlushFileBuffers(h);
    CloseHandle(h);
}

static int disk_is(const WCHAR *path, const char *want)
{
    char got[128];
    DWORD n = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    int same;

    if (h == INVALID_HANDLE_VALUE)
        return 0;
    same = ReadFile(h, got, sizeof(got), &n, NULL) && n == strlen(want) && !memcmp(got, want, n);
    CloseHandle(h);
    return same;
}

/* The commands of the update program against a release that changes the kernel and has a newer update program: check and download say so,
 * apply installs the program alone and answers 16, and the apply after that gives the plain refusal. With the program in use the apply does not
 * claim that it is updated, and the next apply (what a restart allows) finishes it. */
static void row_engine_cmd(const WCHAR *root, const char *const *idp, size_t nids)
{
    static const char k_old[] = "the kernel of the image", p_old[] = "the update program of the image", p_new[] = "the update program of release 7";
    size_t plen = 0;
    uint8_t *pack = testdata("nitro-update-engine.nuv", &plen);
    nu_vecset set;
    const nu_vfile *pr;
    char *rootjson;
    nu_cmd_cfg cfg;
    int64_t now = 0;
    WCHAR kernel[MAX_PATH], prog[MAX_PATH];
    int busy, rc;

    printf("== cmd with a release that only a newer update program installs\n");
    NUT_CHECK(pack && nu_vec_unpack(pack, plen, &set) && set.n == 1, "the vector is read\n");
    if (!pack || set.n != 1)
        return;
    pr = nu_vec_find(&set.v[0], "pinned-root.json");
    rootjson = pr ? stub_root(pr, g_stub.port) : NULL;
    NUT_CHECK(rootjson && nu_parse_ts("2026-11-12T12:00:00Z", &now), "a root for the loopback mirror\n");
    if (!rootjson)
        return;
    g_stub.v = &set.v[0];
    memset(&cfg, 0, sizeof(cfg));
    cfg.root = (const uint8_t *)rootjson;
    cfg.root_len = strlen(rootjson);
    cfg.sysdir = root;
    cfg.say = cmd_collect;
    cfg.test_ids = idp;
    cfg.ntest_ids = nids;
    cfg.now = now;
    cfg.channel = "test";
    cfg.image_seq = 1;
    swprintf(kernel, L"%ls\\system32\\ntoskrnl.exe", root);
    swprintf(prog, L"%ls\\system32\\nitro-update.exe", root);

    for (busy = 0; busy < 2; busy++)
    {
        HANDLE hold = INVALID_HANDLE_VALUE;
        wenv e;

        if (layout_fresh('h', &e))
        {
            NUT_CHECK(0, "a fresh scratch root\n");
            break;
        }
        wenv_close(&e);
        put_file(kernel, k_old, strlen(k_old));
        put_file(prog, p_old, strlen(p_old));
        stub_set("", 0);

        rc = cmd_run(&cfg, 0, 0);
        NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "BOOT_CRITICAL") && strstr(g_cmd_out, "has a newer update program") &&
                  strstr(g_cmd_out, "restart the computer"), "check says it (exit %d: %s)\n", rc, g_cmd_out);
        rc = cmd_run(&cfg, 1, 0);
        NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "has a newer update program") && disk_is(prog, p_old),
                  "download says it and installs nothing (exit %d: %s)\n", rc, g_cmd_out);

        if (busy)
        {
            hold = CreateFileW(prog, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
            NUT_CHECK(hold != INVALID_HANDLE_VALUE, "the program is held\n");
        }
        rc = cmd_run(&cfg, 2, 0);
        NUT_CHECK(rc == NU_CMD_ENGINE_UPDATED && disk_is(kernel, k_old), "apply answers 16 and leaves the kernel (busy %d, exit %d: %s)\n", busy, rc, g_cmd_out);
        if (busy)
        {
            NUT_CHECK(disk_is(prog, p_old) && strstr(g_cmd_out, "not updated yet") && !strstr(g_cmd_out, "was updated"),
                      "a program in use is not said to be updated (%s)\n", g_cmd_out);
            if (hold != INVALID_HANDLE_VALUE)
                CloseHandle(hold);
        }
        else
            NUT_CHECK(disk_is(prog, p_new) && strstr(g_cmd_out, "the update engine was updated"), "the newer program is there (%s)\n", g_cmd_out);

        /* the next run, as after the restart */
        rc = cmd_run(&cfg, 2, 0);
        NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "BOOT_CRITICAL") && !strstr(g_cmd_out, "installing only") && disk_is(prog, p_new) &&
                  disk_is(kernel, k_old), "the second apply is the plain refusal (busy %d, exit %d: %s)\n", busy, rc, g_cmd_out);
        rc = cmd_run(&cfg, 4, 0);
        NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "only the update program is recorded"), "verify says what it looked at (exit %d: %s)\n", rc, g_cmd_out);
    }
    free(rootjson);
}

/* check on a system that never applied a release: its files are those its image put there and there is no record. The release is the one of the
 * left-out vector (2, two files). */
static void row_fresh_cmd(const WCHAR *root, const char *const *idp, size_t nids, int64_t now)
{
    size_t plen = 0;
    uint8_t *pack = testdata("nitro-update-leftout.nuv", &plen);
    nu_vecset set;
    const nu_vfile *pr;
    char *rootjson;
    nu_cmd_cfg cfg;
    wenv e;
    WCHAR hello[MAX_PATH], nitro[MAX_PATH], record[MAX_PATH];
    HANDLE hold;
    int rc;

    printf("== check on a system without a record\n");
    NUT_CHECK(pack && nu_vec_unpack(pack, plen, &set) && set.n == 1, "the vector is read\n");
    if (!pack || set.n != 1)
        return;
    pr = nu_vec_find(&set.v[0], "pinned-root.json");
    rootjson = pr ? stub_root(pr, g_stub.port) : NULL;
    rc = layout_fresh('h', &e);
    NUT_CHECK(rootjson && rc == NU_OK, "a root for the loopback mirror and a fresh scratch root\n");
    if (!rootjson || rc)
    {
        free(rootjson);
        return;
    }
    wenv_close(&e);
    g_stub.v = &set.v[0];
    stub_set("", 0);
    memset(&cfg, 0, sizeof(cfg));
    cfg.root = (const uint8_t *)rootjson;
    cfg.root_len = strlen(rootjson);
    cfg.sysdir = root;
    cfg.say = cmd_collect;
    cfg.test_ids = idp;
    cfg.ntest_ids = nids;
    cfg.now = now;
    cfg.channel = "test";
    cfg.image_seq = 1;
    swprintf(hello, L"%ls\\system32\\hello.txt", root);
    swprintf(nitro, L"%ls\\system32\\nitro", root);
    swprintf(record, L"%ls\\system32\\nitro\\installed.json", root);

    /* the files of release 2, then no trace of the program that put them there */
    rc = cmd_run(&cfg, 2, 0);
    NUT_CHECK(rc == NU_CMD_OK && GetFileAttributesW(hello) != INVALID_FILE_ATTRIBUTES, "release 2 is put there (exit %d: %s)\n", rc, g_cmd_out);
    rm_tree(nitro);

    cfg.image_seq = 2;
    rc = cmd_run(&cfg, 0, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "this system is up to date: 2") && !strstr(g_cmd_out, "is available"),
              "an image of the offered release, as installed: up to date (exit %d: %s)\n", rc, g_cmd_out);
    NUT_CHECK(GetFileAttributesW(record) == INVALID_FILE_ATTRIBUTES, "...and check wrote no record\n");

    cfg.image_seq = 1;
    rc = cmd_run(&cfg, 0, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "an update is available: 2") && !strstr(g_cmd_out, "up to date"),
              "an image of release 1, the channel at 2, no file differs: available (exit %d: %s)\n", rc, g_cmd_out);

    cfg.image_seq = 3;
    rc = cmd_run(&cfg, 0, 0);
    NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "RELEASE_OLDER") && !strstr(g_cmd_out, "up to date"),
              "an image newer than the channel: refused (exit %d: %s)\n", rc, g_cmd_out);

    put_file(hello, "changed", 7);
    cfg.image_seq = 2;
    rc = cmd_run(&cfg, 0, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "an update is available: 2") && !strstr(g_cmd_out, "up to date"),
              "the image's number and a file that differs: available (exit %d: %s)\n", rc, g_cmd_out);
    DeleteFileW(hello);
    cfg.image_seq = 1;
    rc = cmd_run(&cfg, 0, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "an update is available: 2") && !strstr(g_cmd_out, "up to date"),
              "an image of release 1, the channel at 2, a file missing: available (exit %d: %s)\n", rc, g_cmd_out);

    /* an apply that could not finish leaves no record either: that is not up to date */
    put_file(hello, "changed", 7);
    hold = CreateFileW(hello, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    NUT_CHECK(hold != INVALID_HANDLE_VALUE, "a file is held\n");
    rc = cmd_run(&cfg, 2, 0);
    NUT_CHECK(rc == NU_CMD_PENDING && GetFileAttributesW(record) == INVALID_FILE_ATTRIBUTES, "the apply waits for it (exit %d: %s)\n", rc, g_cmd_out);
    cfg.image_seq = 2;
    rc = cmd_run(&cfg, 0, 0);
    NUT_CHECK(rc == NU_CMD_FAILED && strstr(g_cmd_out, "not finished") && !strstr(g_cmd_out, "up to date"),
              "check with an unfinished update: refused (exit %d: %s)\n", rc, g_cmd_out);
    if (hold != INVALID_HANDLE_VALUE)
        CloseHandle(hold);

    /* the apply finishes it and records the release: up to date by the record */
    rc = cmd_run(&cfg, 2, 0);
    rc = cmd_run(&cfg, 0, 0);
    NUT_CHECK(rc == NU_CMD_OK && strstr(g_cmd_out, "this system is up to date: 2") && GetFileAttributesW(record) != INVALID_FILE_ATTRIBUTES,
              "with the record: up to date (exit %d: %s)\n", rc, g_cmd_out);

    rm_tree(nitro);
    free(rootjson);
}

/* a guest with release 1 and 2 applied through the real system directory, the canaries next to them; returns the journal of that (malloc'ed) */
static int jc_prep(uint8_t **J, size_t *JL)
{
    wenv e;
    int rc;
    static const char canary[] = "canary: a file the update does not own\r\n";
    WCHAR sys[MAX_PATH], p[MAX_PATH];

    select_set('n');
    rc = cut_prep('n', 1, &e);
    if (rc)
        return rc;
    *J = NULL; *JL = 0;
    rc = e.env.fs->read(e.env.fs->ctx, NU_P_JOURNAL, J, JL, NU_TXN_MAX_META);
    wenv_close(&e);
    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    swprintf(p, L"%ls\\system32\\nutest-canary.dll", sys);
    put_file(p, canary, sizeof(canary));
    swprintf(p, L"%ls\\bin\\nutest-canary2.dll", sys);
    put_file(p, canary, sizeof(canary));
    return rc;
}

static const char *const jc_names[] =
{
    "empty", "one newline", "one byte", "4096 zero bytes", "4096 spaces and a newline", "5000 characters without a newline", "random 8 KiB",
    "last record first byte flipped", "cut in the middle of the last record", "flipped byte in a middle record", "journal twice", "valid journal and a torn tail",
    "valid journal and a damaged line after it", "17 MiB file", "1 MiB line without a tab",
    "chain-valid: a brace", "chain-valid: PLAN with no files", "chain-valid: first record is ARMED", "chain-valid: PLAN is null", "chain-valid: 100000 nested arrays",
    "chain-valid: 1 MiB of digits", "chain-valid: prefix of 1 record", "chain-valid: prefix of 2 records", "chain-valid: prefix of 3 records", "chain-valid: prefix of 4 records",
    "chain-valid: prefix of 5 records", "chain-valid: prefix of 6 records", "chain-valid: prefix of 7 records",
    "chain-valid: body bytes mutated (a)", "chain-valid: body bytes mutated (b)", "chain-valid: body bytes mutated (c)", "chain-valid: body bytes mutated (d)",
    "chain-valid: body bytes mutated (e)", "chain-valid: body bytes mutated (f)", "chain-valid: body bytes mutated (g)", "chain-valid: body bytes mutated (h)",
    "chain-valid: destination ../../x", "chain-valid: destination C:/x", "chain-valid: destination is the journal", "chain-valid: destination /abs",
    "chain-valid: destination with a backslash", "chain-valid: destination with a colon stream", "chain-valid: 4000 records (16 MiB), the last ARMED",
};
#define JC_COUNT ((int)(sizeof(jc_names) / sizeof(jc_names[0])))

/* the journal number idx of the corpus, built from the real one (J) */
static uint8_t *jc_make(int idx, const uint8_t *J, size_t JL, size_t *outlen)
{
    jrecs r;
    uint8_t *o = NULL;
    size_t n;

    jrecs_parse(J, JL, &r);
    *outlen = 0;
    if (idx == 0) { o = malloc(1); *outlen = 0; }
    else if (idx == 1) { o = malloc(1); o[0] = '\n'; *outlen = 1; }
    else if (idx == 2) { o = malloc(1); o[0] = 'x'; *outlen = 1; }
    else if (idx == 3) { o = calloc(1, 4096); *outlen = 4096; }
    else if (idx == 4) { o = malloc(4096); memset(o, ' ', 4095); o[4095] = '\n'; *outlen = 4096; }
    else if (idx == 5) { o = malloc(5000); memset(o, 'A', 5000); *outlen = 5000; }
    else if (idx == 6) { o = malloc(8192); for (int i = 0; i < 8192; i++) o[i] = (uint8_t)jrnd(); *outlen = 8192; }
    else if (idx >= 7 && idx <= 14)
    {
        n = JL;
        if (idx == 13) n = 17u << 20;
        if (idx == 14) n = (1u << 20) + 2;
        o = malloc(n > JL ? n : JL);
        memcpy(o, J, JL);
        if (idx == 7) o[JL - 4096] ^= 0x20;
        if (idx == 8) n = JL - 2048;
        if (idx == 9) o[100] ^= 1;
        if (idx == 10) { o = realloc(o, JL * 2); memcpy(o + JL, J, JL); n = JL * 2; }
        if (idx == 11) { o = realloc(o, JL + 3000); memset(o + JL, 'z', 3000); n = JL + 3000; }
        if (idx == 12) { o = realloc(o, JL + 100); memset(o + JL, 'q', 99); o[JL + 99] = '\n'; n = JL + 100; }
        if (idx == 13) { memset(o, 0, n); memcpy(o, J, JL); }
        if (idx == 14) { memset(o, 'x', n); o[n - 1] = '\n'; }
        *outlen = n;
    }
    else
    {
        char **bodies = calloc((r.n > 7 ? r.n : 7) + 4001, sizeof(char *));
        size_t *bl = calloc((r.n > 7 ? r.n : 7) + 4001, sizeof(size_t));

        n = r.n;
        for (size_t i = 0; i < n; i++) { bodies[i] = strdup(r.b[i]); bl[i] = strlen(bodies[i]); }
        if (idx == 15) { for (size_t i = 0; i < n; i++) free(bodies[i]); n = 1; bodies[0] = strdup("{"); bl[0] = 1; }
        else if (idx == 16) { free(bodies[0]); bodies[0] = strdup("{\"t\":\"apply\",\"from\":1,\"to\":2,\"files\":[]}"); bl[0] = strlen(bodies[0]); }
        else if (idx == 17) { for (size_t i = 0; i < n; i++) free(bodies[i]); n = 1; bodies[0] = strdup("{\"k\":\"ARMED\"}"); bl[0] = strlen(bodies[0]); }
        else if (idx == 18) { free(bodies[0]); bodies[0] = strdup("null"); bl[0] = 4; }
        else if (idx == 19) { free(bodies[0]); bodies[0] = malloc(100001); memset(bodies[0], '[', 100000); bodies[0][100000] = 0; bl[0] = 100000; }
        else if (idx == 20) { free(bodies[0]); bodies[0] = malloc((1u << 20) + 1); memset(bodies[0], '7', 1u << 20); bodies[0][1u << 20] = 0; bl[0] = 1u << 20; }
        else if (idx >= 21 && idx <= 27) { size_t keep = (size_t)(idx - 20); if (keep < n) { for (size_t i = keep; i < n; i++) free(bodies[i]); n = keep; } }
        else if (idx >= 28 && idx <= 35)
        {
            size_t i = jrnd() % (n < 4 ? n : 4);
            for (size_t k = 4; k < n; k++) free(bodies[k]);
            if (n > 4) n = 4;                   /* ends in ARMED: the boot step has work */
            for (int m = 0; m < 3; m++)
                if (bl[i]) bodies[i][jrnd() % bl[i]] = "\"{}[],:\\0 -x"[jrnd() % 11];
        }
        else if (idx >= 36 && idx <= 41)
        {
            static const char *const dest[] = { "../../x", "C:/x", "system32/nitro/journal", "/abs/x", "system32\\\\nutest-a.dll", "system32/nutest-a.dll:s" };
            char *hit = strstr(bodies[0], "system32/nutest-a.dll");
            for (size_t k = 4; k < n; k++) free(bodies[k]);
            if (n > 4) n = 4;                   /* ends in ARMED: the boot step has work */
            if (hit)
            {
                size_t pre = (size_t)(hit - bodies[0]), old = strlen("system32/nutest-a.dll"), nl = strlen(dest[idx - 36]);
                char *nb = malloc(bl[0] - old + nl + 1);
                memcpy(nb, bodies[0], pre);
                memcpy(nb + pre, dest[idx - 36], nl);
                memcpy(nb + pre + nl, bodies[0] + pre + old, bl[0] - pre - old + 1);
                free(bodies[0]);
                bodies[0] = nb;
                bl[0] = strlen(nb);
            }
        }
        else if (idx == 42)
        {
            const char *body = "{\"k\":\"STAGED\",\"pad\":1}";
            size_t base = n;
            for (size_t i = 0; i < 3999; i++) { bodies[base + i] = strdup(body); bl[base + i] = strlen(body); }
            bodies[base + 3999] = strdup("{\"k\":\"ARMED\"}");
            bl[base + 3999] = strlen(bodies[base + 3999]);
            n = base + 4000;
        }
        o = jseal(bodies, bl, n, outlen);
        for (size_t i = 0; i < n; i++) free(bodies[i]);
        free(bodies); free(bl);
    }
    jrecs_free(&r);
    return o;
}

static void row_jcorpus(void)
{
    WCHAR self[MAX_PATH], boot[MAX_PATH], sys[MAX_PATH], jp[MAX_PATH], c1[MAX_PATH], c2[MAX_PATH], lastp[MAX_PATH], *slash;
    uint64_t h1, h2;
    unsigned worst = 0, timeouts = 0;

    GetModuleFileNameW(NULL, self, MAX_PATH);
    wcscpy(boot, self);
    slash = wcsrchr(boot, L'\\');
    wcscpy(slash + 1, L"nitro-bootrec.exe");
    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    if (engine_dir_exists(sys))
    {
        NUT_CHECK(0, "refused to run on a system that has an engine directory (a throwaway guest only)\n");
        return;
    }
    swprintf(jp, L"%ls\\system32\\nitro\\journal", sys);
    swprintf(lastp, L"%ls\\system32\\nitro\\bootrec.last", sys);
    swprintf(c1, L"%ls\\system32\\nutest-canary.dll", sys);
    swprintf(c2, L"%ls\\bin\\nutest-canary2.dll", sys);
    for (int i = 0; i < JC_COUNT; i++)
    {
        uint8_t *J = NULL, *data;
        size_t JL = 0, dl = 0;
        DWORD t0, ms, code;
        char res[120] = "";
        int rc = jc_prep(&J, &JL);

        if (rc || !J || JL < 4096)
        {
            NUT_CHECK(0, "prepare the machine for corpus entry %d (%s)\n", i, nu_code_name(rc));
            free(J);
            break;
        }
        data = jc_make(i, J, JL, &dl);
        put_file(jp, data, dl);
        free(data); free(J);
        h1 = file_fnv(c1); h2 = file_fnv(c2);
        t0 = GetTickCount();
        code = run_native(boot, 60000);
        ms = GetTickCount() - t0;
        {
            HANDLE f = CreateFileW(lastp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (f != INVALID_HANDLE_VALUE)
            {
                DWORD got = 0;
                ReadFile(f, res, sizeof(res) - 1, &got, NULL);
                res[got] = 0;
                for (char *c = res; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
                CloseHandle(f);
            }
        }
        printf("MEAS corpus %2d %-50s exit 0x%08lx %5lu ms  boot step: %s\n", i, jc_names[i], (unsigned long)code, (unsigned long)ms, res[0] ? res : "(nothing written)");
        if (ms > worst) worst = ms;
        if (code == 0x00000102 || code == 0xC0000102u) timeouts++;
        NUT_CHECK(code < 0xdead0000u || code > 0xdeadffffu, "entry %d (%s): the program ran and ended (0x%08lx)\n", i, jc_names[i], (unsigned long)code);
        NUT_CHECK(ms < 15000, "entry %d (%s): ended well inside the bound (%lu ms)\n", i, jc_names[i], (unsigned long)ms);
        NUT_CHECK(file_fnv(c1) == h1 && file_fnv(c2) == h2 && h1 && h2, "entry %d (%s): files that the update does not own are unchanged\n", i, jc_names[i]);
    }
    printf("MEAS corpus: %d journals, slowest %lu ms, ended by the time bound %u times\n", JC_COUNT, (unsigned long)worst, timeouts);
    sys_cleanup();
}

/* ---- boots of a real image that has the update program registered (built with a root; a throwaway image): a damaged journal, and what the boot step left ---- */
static uint32_t file_hash_of(const WCHAR *p)
{
    return (uint32_t)file_fnv(p);
}

static void img_paths(WCHAR *c1, WCHAR *c2, WCHAR *lastp, WCHAR *jp)
{
    WCHAR sys[MAX_PATH];

    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    _snwprintf(c1, MAX_PATH, L"%ls\\system32\\nutest-canary.dll", sys);
    _snwprintf(c2, MAX_PATH, L"%ls\\bin\\nutest-canary2.dll", sys);
    _snwprintf(lastp, MAX_PATH, L"%ls\\system32\\nitro\\bootrec.last", sys);
    _snwprintf(jp, MAX_PATH, L"%ls\\system32\\nitro\\journal", sys);
}

static void mode_imgdamage(int idx)
{
    WCHAR c1[MAX_PATH], c2[MAX_PATH], lastp[MAX_PATH], jp[MAX_PATH];
    uint8_t *J = NULL, *data;
    size_t JL = 0, dl = 0;
    int rc = jc_prep(&J, &JL);
    FILE *f;

    if (rc || !J || JL < 4096)
    {
        printf("MEAS imgdamage: prepare failed (%s)\n", nu_code_name(rc));
        free(J);
        return;
    }
    img_paths(c1, c2, lastp, jp);
    data = jc_make(idx, J, JL, &dl);
    put_file(jp, data, dl);
    free(data); free(J);
    f = fopen("C:\\harness\\out\\canary.txt", "w");
    if (f)
    {
        fprintf(f, "%08lx %08lx\n", (unsigned long)file_hash_of(c1), (unsigned long)file_hash_of(c2));
        fclose(f);
    }
    printf("MEAS imgdamage: journal %d (%s) written, canaries recorded\n", idx, jc_names[idx]);
}

static void mode_imgstat(void)
{
    WCHAR c1[MAX_PATH], c2[MAX_PATH], lastp[MAX_PATH], jp[MAX_PATH];
    char res[160] = "(nothing written)", want[40] = "";
    HANDLE h;
    FILETIME ft = { 0, 0 };
    DWORD cb = 0;
    WCHAR *lst = bootexec_get(&cb);
    char line[200] = "";
    FILE *f;

    img_paths(c1, c2, lastp, jp);
    h = CreateFileW(lastp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE)
    {
        DWORD got = 0;
        ReadFile(h, res, sizeof(res) - 1, &got, NULL);
        res[got] = 0;
        for (char *c = res; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
        GetFileTime(h, NULL, NULL, &ft);
        CloseHandle(h);
    }
    for (const WCHAR *q = lst; q && *q; q += wcslen(q) + 1)
        snprintf(line + strlen(line), sizeof(line) - strlen(line) - 1, "[%ls]", q);
    free(lst);
    f = fopen("C:\\harness\\out\\canary.txt", "r");
    if (f)
    {
        if (fgets(want, sizeof(want), f)) { for (char *c = want; *c; c++) if (*c == '\n' || *c == '\r') *c = 0; }
        fclose(f);
    }
    {
        char have[40];
        snprintf(have, sizeof(have), "%08lx %08lx", (unsigned long)file_hash_of(c1), (unsigned long)file_hash_of(c2));
        printf("MEAS imgstat: boot list %s; boot step: %s; its file time %08lx%08lx; canaries %s\n", line, res, (unsigned long)ft.dwHighDateTime, (unsigned long)ft.dwLowDateTime,
               !want[0] ? "(not recorded)" : strcmp(want, have) ? "CHANGED" : "unchanged");
    }
}

/* the access list of the engine directory: protected for the system and the administrators, or open for everyone to write in */
static int set_engine_dacl(const WCHAR *sys, int everyone)
{
    PSECURITY_DESCRIPTOR sdw = NULL;
    PACL dacl = NULL;
    BOOL present = FALSE, def = FALSE;
    WCHAR eng[MAX_PATH];
    int ok;

    swprintf(eng, L"%ls\\system32\\nitro", sys);
    ok = ConvertStringSecurityDescriptorToSecurityDescriptorW(everyone ? L"D:(A;OICI;FA;;;WD)(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)" : L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)",
                                                              SDDL_REVISION_1, &sdw, NULL) &&
         GetSecurityDescriptorDacl(sdw, &present, &dacl, &def) &&
         SetNamedSecurityInfoW(eng, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | (everyone ? UNPROTECTED_DACL_SECURITY_INFORMATION : PROTECTED_DACL_SECURITY_INFORMATION),
                               NULL, NULL, dacl, NULL) == ERROR_SUCCESS;
    if (sdw) LocalFree(sdw);
    return ok;
}

/* whether a short text file contains the words */
static int file_has(const WCHAR *path, const char *words)
{
    char buf[256];
    DWORD got = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);

    if (h == INVALID_HANDLE_VALUE)
        return 0;
    ReadFile(h, buf, sizeof(buf) - 1, &got, NULL);
    CloseHandle(h);
    buf[got] = 0;
    return strstr(buf, words) != NULL;
}

/* the backend counts what it does: the time bound of the step before the logon rests on it */
static void bound_counts(void)
{
    const WCHAR *dir = L"C:\\nuprog";
    size_t len = 40u << 20;
    uint8_t *data = calloc(1, len), h[32];
    nu_w32fs *w = NULL;
    nu_fs *fs = NULL;
    unsigned long before, written, hashed;
    uint64_t size = 0;
    int exists = 0, rc = NU_FS_ERR;

    CreateDirectoryW(dir, NULL);
    NUT_CHECK(data && nu_fs_win32_open(dir, &w, &fs) == NU_OK, "a scratch directory for the counting\n");
    if (!data || !fs)
    {
        free(data);
        return;
    }
    before = nu_fs_win32_progress();
    rc = fs->write_new(fs->ctx, "big", data, len);
    written = nu_fs_win32_progress() - before;
    NUT_CHECK(rc == NU_FS_OK && written >= 40 + 2, "40 MiB written: a mark per MiB and one per flush step (%d, %lu marks)\n", rc, written);
    before = nu_fs_win32_progress();
    rc = fs->hash(fs->ctx, "big", h, &exists, &size);
    hashed = nu_fs_win32_progress() - before;
    NUT_CHECK(rc == NU_FS_OK && hashed >= 40 + 1, "hashed: a mark per MiB and one at the end (%d, %lu marks)\n", rc, hashed);
    fs->remove(fs->ctx, "big");
    nu_fs_win32_close(w);
    RemoveDirectoryW(dir);
    free(data);
}

/* the time bound: a build of the program that hangs when it has work (test material only) must be ended by its own watchdog */
static void row_bootbound(void)
{
    WCHAR self[MAX_PATH], hang[MAX_PATH], sys[MAX_PATH], jp[MAX_PATH], *slash;
    uint8_t *J = NULL, *data;
    size_t JL = 0, dl = 0;
    DWORD t0, ms, code;
    int rc;

    GetModuleFileNameW(NULL, self, MAX_PATH);
    wcscpy(hang, self);
    slash = wcsrchr(hang, L'\\');
    wcscpy(slash + 1, L"nitro-bootrec-hangtest.exe");
    GetSystemWindowsDirectoryW(sys, MAX_PATH);
    if (engine_dir_exists(sys))
    {
        NUT_CHECK(0, "refused to run on a system that has an engine directory (a throwaway guest only)\n");
        return;
    }
    bound_counts();
    rc = jc_prep(&J, &JL);
    NUT_CHECK(!rc && J && JL >= 4096, "prepare the machine (%s)\n", nu_code_name(rc));
    if (!J)
        return;
    swprintf(jp, L"%ls\\system32\\nitro\\journal", sys);
    data = jc_make(25, J, JL, &dl);             /* a chain-valid journal that ends in ARMED: work for the boot step */
    put_file(jp, data, dl);
    free(data); free(J);
    t0 = GetTickCount();
    code = run_native(hang, 90000);
    ms = GetTickCount() - t0;
    printf("MEAS bound: a program that hangs when it has work: exit 0x%08lx after %lu ms\n", (unsigned long)code, (unsigned long)ms);
    NUT_CHECK(code == 0x00000102u, "the watchdog ended it with the timeout status (0x%08lx)\n", (unsigned long)code);
    NUT_CHECK(ms >= 29000 && ms <= 36000, "after about 30 seconds without progress (%lu ms)\n", (unsigned long)ms);
    /* the same journal, and a build whose time bound cannot be set: it does nothing and ends at once; the real program then finishes the work */
    {
        WCHAR nowd[MAX_PATH], real[MAX_PATH], lastp[MAX_PATH];
        uint64_t jh = file_fnv(jp);

        wcscpy(nowd, self);
        slash = wcsrchr(nowd, L'\\');
        wcscpy(slash + 1, L"nitro-bootrec-nowdtest.exe");
        wcscpy(real, self);
        slash = wcsrchr(real, L'\\');
        wcscpy(slash + 1, L"nitro-bootrec.exe");
        swprintf(lastp, L"%ls\\system32\\nitro\\bootrec.last", sys);
        /* three attempts that never finish, then the step leaves the transaction alone */
        code = run_native(hang, 90000);
        NUT_CHECK(code == 0x00000102u, "the second attempt is ended (0x%08lx)\n", (unsigned long)code);
        code = run_native(hang, 90000);
        NUT_CHECK(code == 0x00000102u, "the third attempt is ended (0x%08lx)\n", (unsigned long)code);
        t0 = GetTickCount();
        code = run_native(real, 60000);
        ms = GetTickCount() - t0;
        NUT_CHECK(code == 0 && ms < 5000 && file_fnv(jp) == jh, "the fourth boot does not try: it ends at once and the journal is as it was (0x%08lx, %lu ms)\n",
                  (unsigned long)code, (unsigned long)ms);
        NUT_CHECK(file_has(lastp, "started 3 ") && file_has(lastp, "pending files wait"), "and the record says why\n");
        DeleteFileW(lastp);
        t0 = GetTickCount();
        code = run_native(nowd, 60000);
        ms = GetTickCount() - t0;
        printf("MEAS bound: no time bound can be set: exit 0x%08lx after %lu ms\n", (unsigned long)code, (unsigned long)ms);
        NUT_CHECK(code == 0 && ms < 5000, "it ended at once, by itself (0x%08lx, %lu ms)\n", (unsigned long)code, (unsigned long)ms);
        NUT_CHECK(file_fnv(jp) == jh && GetFileAttributesW(lastp) == INVALID_FILE_ATTRIBUTES, "...and did nothing: the journal is as it was and no result file was written\n");
        code = run_native(real, 60000);
        NUT_CHECK(code == 0 && GetFileAttributesW(lastp) != INVALID_FILE_ATTRIBUTES, "the real program then finds the work and finishes it (0x%08lx)\n", (unsigned long)code);
    }
    /* an engine directory that everyone can write in: the boot step reads the journal, does not repair or finish anything and writes no result file */
    {
        WCHAR real[MAX_PATH], lastp[MAX_PATH];
        uint8_t *J2 = NULL, *d2, *d3;
        size_t JL2 = 0, dl2 = 0;
        uint64_t jh;

        wcscpy(real, self);
        slash = wcsrchr(real, L'\\');
        wcscpy(slash + 1, L"nitro-bootrec.exe");
        swprintf(lastp, L"%ls\\system32\\nitro\\bootrec.last", sys);
        rc = jc_prep(&J2, &JL2);
        NUT_CHECK(!rc && J2 && JL2 >= 4096, "prepare again (%s)\n", nu_code_name(rc));
        if (J2)
        {
            d2 = jc_make(25, J2, JL2, &dl2);             /* ends in ARMED */
            d3 = malloc(dl2 + 5);
            memcpy(d3, d2, dl2);
            memcpy(d3 + dl2, "{\"k\":", 5);            /* and a torn tail */
            put_file(jp, d3, dl2 + 5);
            free(d2); free(d3); free(J2);
            DeleteFileW(lastp);
            jh = file_fnv(jp);
            NUT_CHECK(set_engine_dacl(sys, 1), "open the engine directory to everyone for the row (%lu)\n", (unsigned long)GetLastError());
            code = run_native(real, 60000);
            NUT_CHECK(code == 0, "the boot step ended (0x%08lx)\n", (unsigned long)code);
            NUT_CHECK(file_fnv(jp) == jh, "untrusted engine directory: the journal is as it was, the torn tail is not repaired, nothing is finished\n");
            NUT_CHECK(GetFileAttributesW(lastp) == INVALID_FILE_ATTRIBUTES, "...and no result file was written\n");
            NUT_CHECK(set_engine_dacl(sys, 0), "close it again\n");
            code = run_native(real, 60000);
            NUT_CHECK(code == 0 && GetFileAttributesW(lastp) != INVALID_FILE_ATTRIBUTES && file_fnv(jp) != jh, "trusted again: the torn tail is dropped and the work is finished\n");
        }
    }
    sys_cleanup();
}

/* ================================================================ driver ================================================================ */
static void row_vols(void)
{
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; i++)
    {
        WCHAR root[4] = { (WCHAR)(L'A' + i), L':', L'\\', 0 };
        WCHAR name[64] = L"", fs[32] = L"";
        DWORD ser = 0, maxc = 0, flags = 0;
        if (!(mask & (1u << i)))
            continue;
        if (GetVolumeInformationW(root, name, 64, &ser, &maxc, &flags, fs, 32))
            printf("VOL %ls type %u fs '%ls' flags 0x%08lx\n", root, GetDriveTypeW(root), fs, (unsigned long)flags);
        else
            printf("VOL %ls type %u (no volume information: %lu)\n", root, GetDriveTypeW(root), (unsigned long)GetLastError());
    }
}

static int wait_mode(int argc, char **argv)
{
    WCHAR flag[MAX_PATH];
    if (argc < 3)
        return 2;
    MultiByteToWideChar(CP_ACP, 0, argv[2], -1, flag, MAX_PATH);
    wait_for_flag_loop(flag);
    return 0;
}

/* every scratch directory this program makes */
static void teardown(char kind)
{
    WCHAR p[MAX_PATH];

    rm_tree(ROOT_H);
    rm_tree(layout_root('p'));
    rm_tree(L"C:\\nuroot2");
    rm_tree(L"C:\\nutarget");
    RemoveDirectoryW(L"C:\\nujunc");            /* a junction, if one is left: removed itself, never walked */
    swprintf(p, L"%ls", STATE_DIR);
    rm_tree(p);
    if (is_sys(kind) && !getenv("NU_KEEP_IMAGE"))
        sys_cleanup();                          /* the service, its record, the files and the engine directory of a throwaway guest (not on an image that has them registered) */
}

/* "system32/drivers/<name>" of a loaded driver that is on the disk there, preferred the one named want; "" when there is none */
static void pick_loaded(const nu_host *h, const char *want, char *out, size_t cap)
{
    static char buf[1 << 20];
    RTL_PROCESS_MODULES *m = (void *)buf;
    uint8_t d[32];
    ULONG i, n;
    int ex;

    out[0] = 0;
    if (NtQuerySystemInformation(SystemModuleInformation, buf, sizeof(buf), &n) < 0)
        return;
    for (i = 0; i < m->NumberOfModules; i++)
    {
        const char *base = m->Modules[i].FullPathName + m->Modules[i].OffsetToFileName;
        char dest[320];
        size_t l = strlen(base);

        if (l < 5 || _stricmp(base + l - 4, ".sys"))
            continue;
        _snprintf(dest, sizeof(dest) - 1, "system32/drivers/%s", base);
        dest[sizeof(dest) - 1] = 0;
        _strlwr(dest);
        ex = 0;
        if (nu_dest_is_boot_critical_builtin(dest) || h->file_hash(h->ctx, dest, d, &ex) || !ex || (out[0] && _stricmp(base, want)))
            continue;
        _snprintf(out, cap - 1, "%s", dest);
        out[cap - 1] = 0;
    }
}

static int g_record_kind;                       /* what the installed record says: 0 nothing, 1 the bytes on the disk are a release's, 2 kept */
static const nu_host *g_real_host;
static int test_record(void *ctx, const char *dest, uint8_t out[32])
{
    int ex = 0;
    if (g_record_kind == 1)
        g_real_host->file_hash(g_real_host->ctx, dest, out, &ex);
    else
        memset(out, 0x5a, 32);
    return g_record_kind;
}

/* What this system has loaded is boot-critical on it, whatever a release calls the file. The Services key is an empty one, so only the loaded
 * images can answer. */
static void row_loaded_images(void)
{
    static const char key[] = "SOFTWARE\\NuTestNoServices";
    char loaded[320], lib[320];
    char absent[] = "system32/drivers/nu-not-loaded.sys";
    nu_release rel;
    nu_file f;
    nu_plan plan;
    nu_host host;
    const char *off = NULL;
    const nu_host *h;
    nu_sysview *v;
    HKEY k;
    int rc;

    if (RegCreateKeyExA(HKEY_LOCAL_MACHINE, key, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k, NULL) != ERROR_SUCCESS)
    {
        NUT_CHECK(0, "loaded images: the empty Services key is made\n");
        return;
    }
    RegCloseKey(k);
    v = nu_sysview_open(NULL);
    NUT_CHECK(v != NULL, "loaded images: the system is opened\n");
    if (!v)
        return;
    nu_sysview_test_services_key(v, key);
    h = g_real_host = nu_sysview_host(v);
    pick_loaded(h, "pciidex.sys", loaded, sizeof(loaded));
    NUT_CHECK(loaded[0] != 0, "loaded images: a loaded driver to try (%s)\n", loaded);
    pick_loaded(h, "pciidex.sys", lib, sizeof(lib));
    if (strstr(lib, "/pciidex.sys"))
        NUT_CHECK(h->is_boot_critical(h->ctx, lib) == 1, "loaded images: a library only a driver imports (pciidex.sys)\n");
    else
        printf("skip loaded images: pciidex.sys is not loaded on this machine\n");
    NUT_CHECK(h->is_boot_critical(h->ctx, "System32/Drivers/NTFSNG.SYS") == 1 || h->is_boot_critical(h->ctx, "system32/drivers/fastfat.sys") == 1
              || h->is_boot_critical(h->ctx, "system32/drivers/btrfs.sys") == 1, "loaded images: the file system driver of the system volume\n");
    NUT_CHECK(h->is_boot_critical(h->ctx, absent) == 0, "loaded images: a driver that is not loaded is not\n");
    NUT_CHECK(h->is_boot_critical(h->ctx, "system32/notepad.exe") == 0, "loaded images: a program is not\n");

    host = *h;
    host.recorded_hash = test_record;
    memset(&rel, 0, sizeof(rel));
    memset(&f, 0, sizeof(f));                   /* class "user", bytes nothing has */
    rel.files = &f;
    rel.nfiles = 1;
    f.dest = loaded;
    g_record_kind = 1;
    memset(&plan, 0, sizeof(plan));
    rc = nu_plan_delta(&rel, &host, &plan, &off);
    NUT_CHECK(rc == NU_E_BOOT_CRITICAL, "loaded images: a release that changes a loaded driver a release installed is refused (%d)\n", rc);
    nu_plan_free(&plan);
    for (g_record_kind = 0; g_record_kind <= 2; g_record_kind += 2)
    {
        memset(&plan, 0, sizeof(plan));
        rc = nu_plan_delta(&rel, &host, &plan, &off);
        NUT_CHECK(rc == NU_OK && plan.nforeign == 1 && plan.nchange == 0, "loaded images: a driver no release put there is left (record %d: %d)\n", g_record_kind, rc);
        nu_plan_free(&plan);
    }
    f.dest = absent;
    g_record_kind = 1;
    memset(&plan, 0, sizeof(plan));
    rc = nu_plan_delta(&rel, &host, &plan, &off);
    NUT_CHECK(rc == NU_OK && plan.nchange == 1, "loaded images: a driver that is not loaded is replaced (%d)\n", rc);
    nu_plan_free(&plan);
    nu_sysview_refresh(v);
    NUT_CHECK(h->is_boot_critical(h->ctx, loaded) == 1, "loaded images: the same answer after the list is read again\n");
    nu_sysview_close(v);
    RegDeleteKeyA(HKEY_LOCAL_MACHINE, key);
}

int main(int argc, char **argv)
{
    char kind = 'h';
    int a = 2;
    int first_boot = 0;

    if (argc < 2)
    {
        printf("nitroupdate_w32test: no mode given, nothing done\n");
        return 0;
    }
    if (!strcmp(argv[1], "wait"))
        return wait_mode(argc, argv);
    if (!strcmp(argv[1], "lockchild") && argc > 2)
        return lockchild(argv[2]);
    rels_init();
    nu_fs_win32_test_allow_wow64 = 1;           /* the scratch roots of this program are not redirected; row_wow asks the product answer */
    if (!strcmp(argv[1], "cut"))
    {
        char tmp[200];
        first_boot = !read_state(tmp, sizeof(tmp));
    }
    if (argc > 2 && (!strcmp(argv[2], "h") || !strcmp(argv[2], "p") || !strcmp(argv[2], "s") || !strcmp(argv[2], "n")))
    {
        kind = argv[2][0];
        a = 3;
    }
    if (!strcmp(argv[1], "vols"))
        row_vols();
    else if (!strcmp(argv[1], "meas"))
        row_meas(kind);
    else if (!strcmp(argv[1], "svckey"))
        row_svckey();
    else if (!strcmp(argv[1], "svcckpt"))
        row_svcckpt();
    else if (!strcmp(argv[1], "svcpath"))
        row_svcpath();
    else if (!strcmp(argv[1], "squat"))
        row_squat();
    else if (!strcmp(argv[1], "imgdamage") && argc > 2)
        mode_imgdamage(atoi(argv[2]));
    else if (!strcmp(argv[1], "imgstat"))
        mode_imgstat();
    else if (!strcmp(argv[1], "lock"))
        row_lock();
    else if (!strcmp(argv[1], "native") && argc > 2)
    {
        WCHAR w[MAX_PATH];
        MultiByteToWideChar(CP_ACP, 0, argv[2], -1, w, MAX_PATH);
        printf("MEAS native: exit 0x%08lx\n", (unsigned long)run_native(w, 60000));
    }
    else if (!strcmp(argv[1], "bootinstall"))
        printf("MEAS bootinstall: %s\n", boot_install() ? "installed" : "failed");
    else if (!strcmp(argv[1], "jcorpus"))
        row_jcorpus();
    else if (!strcmp(argv[1], "bootbound"))
        row_bootbound();
    else if (!strcmp(argv[1], "cache"))
        row_cache();
    else if (!strcmp(argv[1], "cmd"))
    {
        row_leftout();
        row_cmd();
        row_net(layout_root('h'));
        row_loaded_images();
    }
    else if (!strcmp(argv[1], "rights2"))
        row_rights2();
    else if (!strcmp(argv[1], "label"))
        row_label();
    else if (!strcmp(argv[1], "rights"))
        row_rights();
    else if (!strcmp(argv[1], "func"))
        row_func(kind);
    else if (!strcmp(argv[1], "fat") && argc > 2)
    {
        WCHAR d[8];
        MultiByteToWideChar(CP_ACP, 0, argv[2], -1, d, 8);
        row_fat(d);
    }
    else if (!strcmp(argv[1], "cut") && argc > a)
    {
        int trace = !strcmp(argv[a], "trace");
        const char *scen = trace ? argv[a + 1] : argv[a];
        unsigned num = (!trace && argc > a + 1) ? (unsigned)atoi(argv[a + 1]) : 0;
        if (trace && argc <= a + 1)
            return 2;
        row_cut(kind, scen, num, trace);
    }
    else
    {
        printf("unknown mode\n");
        return 2;
    }
    if (!first_boot)
        teardown(kind);                              /* a cut that stops at its first boot needs its scratch tree and state for the second */
    printf("W32TEST %s: %u checks, %u failures\n", argv[1], g_checks, g_fail);
    mark("W32TEST-DONE %s failures=%u", argv[1], g_fail);
    return g_fail ? 1 : 0;
}
