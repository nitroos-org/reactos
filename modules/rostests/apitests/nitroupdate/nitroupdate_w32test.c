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

/* the tree's msvcrt has the old swprintf (no size argument): the sized one is _snwprintf */
#undef swprintf
#define swprintf(buf, ...) _snwprintf(buf, sizeof(buf) / sizeof((buf)[0]) - 1, __VA_ARGS__)

extern int nu_fs_win32_test_allow_wow64;      /* exists in the test library only */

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

static void cfs_init(cfs *c, nu_fs *real)
{
    memset(c, 0, sizeof(*c));
    c->real = *real;
    c->iface.ctx = c;
    c->iface.read = c_read; c->iface.write_new = c_write_new; c->iface.append = c_append; c->iface.flush = c_flush;
    c->iface.flush_dir = c_flush_dir; c->iface.rename = c_rename; c->iface.remove = c_remove; c->iface.hash = c_hash;
    c->iface.mkdirs = c_mkdirs; c->iface.list = c_list; c->iface.free_space = c_free; c->iface.dir_trusted = c_trusted;
    c->iface.block_size = c_block;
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

static const WCHAR *layout_root(char kind)
{
    if (kind == 's')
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

    if (kind == 's')
    {
        /* the real system directory: only what this program put there goes away, then the engine directory */
        static const WCHAR *const files[] = { L"system32\\nutest-a.dll", L"system32\\nutest-b.dll", L"system32\\nutest-old.dll", L"system32\\nutest-same.dll", L"bin\\nutest-new.dll" };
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
    sel_real = kind == 's';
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
    if (GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd) != ERROR_SUCCESS)
    {
        snprintf(out, cap, "(cannot read)");
        return;
    }
    if (ConvertSecurityDescriptorToStringSecurityDescriptorA(sd, SDDL_REVISION_1, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &s, NULL))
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
    if (kind != 's')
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
        if (sel_real && !svc_install()) { mark("NUCUT-ERR service not installed (%lu)", (unsigned long)GetLastError()); return; }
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
        if (sel_real)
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
        static const WCHAR *const files[] = { L"system32\\nutest-a.dll", L"system32\\nutest-b.dll", L"system32\\nutest-old.dll", L"system32\\nutest-same.dll", L"bin\\nutest-new.dll" };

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
     * a restricted token (the system and the administrators switched off, privileges removed): it is NOT a standard user account (that row needs
     * an account, which the operator creates); it shows that the files rights, not the name, decide */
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
    if (kind == 's')
        sys_cleanup();                          /* the service, its record, the files and the engine directory of a throwaway guest */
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
    if (argc > 2 && (!strcmp(argv[2], "h") || !strcmp(argv[2], "p") || !strcmp(argv[2], "s")))
    {
        kind = argv[2][0];
        a = 3;
    }
    if (!strcmp(argv[1], "vols"))
        row_vols();
    else if (!strcmp(argv[1], "meas"))
        row_meas(kind);
    else if (!strcmp(argv[1], "lock"))
        row_lock();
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
