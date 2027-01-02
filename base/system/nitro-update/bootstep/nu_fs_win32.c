/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Windows file system backend of the transaction core. Every path is opened relative to a directory handle
 *              that the engine holds, one component at a time, and no reparse point is ever followed: a directory or file
 *              that is a reparse point (junction, symbolic link, mount point) refuses the operation. Names are never
 *              concatenated into one path that the system could resolve again.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#define WIN32_NO_STATUS
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <ndk/ntndk.h>
#include <ntstatus.h>
#include <ntddstor.h>
#include "nu_txn.h"
#include "nu_fs_win32.h"
#include "nu_watch.h"

/* This file calls ntdll only (NtXxx and RtlXxx) and the C runtime memory and string functions: it is linked into the native program that runs
 * before the logon as well as into the Win32 ones. */
#define CloseHandle(h) NtClose(h)

#ifndef FILE_WRITE_TO_END_OF_FILE
#define FILE_WRITE_TO_END_OF_FILE 0xffffffff
#endif

/* FILE_NAMES_INFORMATION, which no header of the tree's user mode set carries */
typedef struct nu_names_info
{
    ULONG NextEntryOffset;
    ULONG FileIndex;
    ULONG FileNameLength;
    WCHAR FileName[1];
} nu_names_info;

struct nu_w32fs
{
    HANDLE root;            /* the system directory, opened without following a reparse point */
    WCHAR  drive[3];        /* "X:" when the system directory was given as a drive path, else empty: the volume the block size is asked of */
    int    reparse_aware;   /* the volume has reparse points: a failing tag query then refuses instead of passing */
    PSID   sid_sy, sid_ba, sid_bu, sid_ac, sid_ti, sid_co;     /* system, administrators, users, application packages, TrustedInstaller, CREATOR OWNER */
    PSECURITY_DESCRIPTOR sd_file;       /* every file this backend creates: protected, the system and the administrators only */
    PSECURITY_DESCRIPTOR sd_engine;     /* a directory below the engine directory (and the engine directory itself) */
    PSECURITY_DESCRIPTOR sd_dir;        /* any other directory this backend creates: administrators write, others read */
    PSECURITY_DESCRIPTOR sd_new;        /* a file that did not exist before the rename that gives it its name */
    nu_fs  iface;
};

#define MAXC 64             /* path components */

#ifdef NU_TEST_HOOKS
/* test builds only: lets a 32-bit test program run the backend on a scratch directory that WoW64 does not redirect */
int nu_fs_win32_test_allow_wow64;
/* test builds only: the file system name to report for the system volume, so that the answer to another file system can be run on NTFS */
const char *nu_fs_win32_test_fs_name;
#endif

void w32_remove_quiet(void *ctx, const char *path);

static volatile NTSTATUS g_last_status;         /* the status behind the most recent failure that is not "not found": for the log of a refusal */

LONG nu_fs_win32_last_status(void) { return g_last_status; }

static int map_status(NTSTATUS st)
{
    if (!NT_SUCCESS(st) && st != STATUS_OBJECT_NAME_NOT_FOUND && st != STATUS_OBJECT_PATH_NOT_FOUND && st != STATUS_NO_SUCH_FILE)
        g_last_status = st;
    switch (st)
    {
        case STATUS_SUCCESS: return NU_FS_OK;
        case STATUS_OBJECT_NAME_NOT_FOUND:
        case STATUS_OBJECT_PATH_NOT_FOUND:
        case STATUS_NO_SUCH_FILE: return NU_FS_NOENT;
        case STATUS_OBJECT_NAME_COLLISION: return NU_FS_EXISTS;
        case STATUS_SHARING_VIOLATION:
        case STATUS_USER_MAPPED_FILE:
        case STATUS_CANNOT_DELETE: return NU_FS_BUSY;
        case STATUS_DISK_FULL:
        case STATUS_QUOTA_EXCEEDED:
        case STATUS_DISK_QUOTA_EXCEEDED: return NU_FS_NOSPACE;
        default: return NU_FS_ERR;
    }
}

/* split "a/b/c" into components (in place copy); returns the count or -1 */
static int split(const char *path, char *buf, size_t cap, char *comp[MAXC])
{
    int n = 0;
    size_t len = strlen(path);

    if (len + 1 > cap)
        return -1;
    memcpy(buf, path, len + 1);
    for (char *p = buf; *p;)
    {
        if (n == MAXC)
            return -1;
        comp[n++] = p;
        while (*p && *p != '/')
            p++;
        if (*p == '/')
            *p++ = 0;
    }
    return n;
}

static int to_wide(const char *s, WCHAR *w, size_t cap)
{
    size_t i;
    for (i = 0; s[i]; i++)
    {
        if (i + 1 >= cap || (unsigned char)s[i] >= 0x80 || s[i] == '\\' || s[i] == ':')
            return 0;
        w[i] = (WCHAR)(unsigned char)s[i];
    }
    w[i] = 0;
    return 1;
}

/* sd: security descriptor for a file or directory that this call creates (NULL: inherit); info: receives IoStatus.Information (FILE_CREATED, ...) */
static NTSTATUS open_rel(HANDLE dir, const char *name, ACCESS_MASK access, ULONG disp, ULONG options, ULONG share, PSECURITY_DESCRIPTOR sd, ULONG *info, HANDLE *out)
{
    WCHAR wname[300];
    UNICODE_STRING us;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st;
    ULONG len;

    if (!to_wide(name, wname, 300))
        return STATUS_OBJECT_NAME_INVALID;
    len = (ULONG)wcslen(wname);
    us.Buffer = wname;
    us.Length = (USHORT)(len * sizeof(WCHAR));
    us.MaximumLength = us.Length + sizeof(WCHAR);
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE, dir, sd);
    iosb.Information = 0;
    st = NtCreateFile(out, access | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, share, disp,
                      options | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT, NULL, 0);
    if (info)
        *info = (ULONG)iosb.Information;
    return st;
}

/* 1 when the handle is a reparse point of any kind. On a volume that has reparse points a failing query counts as one (refuse); a volume without
 * them has none. */
static int is_reparse(const struct nu_w32fs *fs, HANDLE h)
{
    FILE_ATTRIBUTE_TAG_INFORMATION ti;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st = NtQueryInformationFile(h, &iosb, &ti, sizeof(ti), FileAttributeTagInformation);
    if (!NT_SUCCESS(st))
    {
        g_last_status = st;
        return fs->reparse_aware;
    }
    if (ti.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
    {
        g_last_status = STATUS_REPARSE_POINT_ENCOUNTERED;
        return 1;
    }
    return 0;
}

#define SHARE_ALL (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)
#define DIR_BASE  (FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES)

static HANDLE dup_root(struct nu_w32fs *fs)
{
    HANDLE h = NULL;
    if (!NT_SUCCESS(NtDuplicateObject(NtCurrentProcess(), fs->root, NtCurrentProcess(), &h, 0, 0, DUPLICATE_SAME_ACCESS)))
        return NULL;
    return h;
}

/* Opens the directory 'path' ("" is the system directory itself, duplicated) without following a reparse point at any component. 'last' is the
 * access wanted on the final directory in addition to DIR_BASE. */
static int open_dir(struct nu_w32fs *fs, const char *path, ACCESS_MASK last, HANDLE *out)
{
    char buf[600], *comp[MAXC];
    int n = path[0] ? split(path, buf, sizeof(buf), comp) : 0;
    HANDLE cur, next;

    if (n < 0)
        return NU_FS_ERR;
    cur = dup_root(fs);
    if (!cur)
        return NU_FS_ERR;
    for (int i = 0; i < n; i++)
    {
        NTSTATUS st = open_rel(cur, comp[i], DIR_BASE | READ_CONTROL | (i == n - 1 ? last : 0), FILE_OPEN, FILE_DIRECTORY_FILE, SHARE_ALL, NULL, NULL, &next);
        CloseHandle(cur);
        if (!NT_SUCCESS(st))
            return map_status(st);
        if (is_reparse(fs, next))
        {
            CloseHandle(next);
            return NU_FS_ERR;
        }
        cur = next;
    }
    *out = cur;
    return NU_FS_OK;
}

/* Opens the directory that holds the last component of path. The caller closes *dir; *last points into buf at the final component. */
static int walk(struct nu_w32fs *fs, const char *path, char *buf, size_t cap, char **last, HANDLE *dir)
{
    char *comp[MAXC];
    int n = split(path, buf, cap, comp);
    HANDLE cur, next;

    if (n <= 0)
        return NU_FS_ERR;
    cur = dup_root(fs);
    if (!cur)
        return NU_FS_ERR;
    for (int i = 0; i < n - 1; i++)
    {
        NTSTATUS st = open_rel(cur, comp[i], DIR_BASE, FILE_OPEN, FILE_DIRECTORY_FILE, SHARE_ALL, NULL, NULL, &next);
        CloseHandle(cur);
        if (!NT_SUCCESS(st))
            return map_status(st);
        if (is_reparse(fs, next))
        {
            CloseHandle(next);
            return NU_FS_ERR;
        }
        cur = next;
    }
    *last = comp[n - 1];
    *dir = cur;
    return NU_FS_OK;
}

/* Moves whenever the backend got somewhere: a file hashed to its end, a rename, a removal or a flush done, and every further megabyte read or
 * written (one file can be as large as NU_MAX_FILE). The step before the logon watches it (see nu_watch.h); one thread writes it. */
static nu_progress g_progress;
static void (*g_on_progress)(void);

unsigned long nu_fs_win32_progress(void) { return g_progress.count; }
void nu_fs_win32_on_progress(void (*fn)(void)) { g_on_progress = fn; }

static void progress_told(void)
{
    if (g_on_progress)
        g_on_progress();
}

static void progress_step(void)
{
    nu_progress_step(&g_progress);
    progress_told();
}

static void progress_bytes(ULONG_PTR n)
{
    unsigned long before = g_progress.count;

    nu_progress_bytes(&g_progress, n);
    if (g_progress.count != before)
        progress_told();
}

static int flush_handle(HANDLE h)
{
    IO_STATUS_BLOCK iosb;
    NTSTATUS st = NtFlushBuffersFile(h, &iosb);
    if (!NT_SUCCESS(st))
        g_last_status = st;
    else
        progress_step();
    return NT_SUCCESS(st) ? NU_FS_OK : NU_FS_ERR;
}

/* Every file and directory this backend creates carries an explicit, protected ACL, so nothing it creates inherits an access right from the
 * directory it is created in. The engine's own directories and the files in them: the system and the administrators only. Other directories and
 * files that take the place of a system file: the same, plus read and execute for users and application packages. The descriptors are built
 * with the Rtl functions: one allocation holds the descriptor and its ACL; the SIDs belong to the backend. */
#define ACC_FULL  0x001f01ff            /* FILE_ALL_ACCESS */
#define ACC_RX    0x001200a9            /* read and execute */

typedef struct nu_sd { SECURITY_DESCRIPTOR sd; } nu_sd;

static PSID make_sid(UCHAR authority, UCHAR n, ULONG a, ULONG b, ULONG c, ULONG d, ULONG e, ULONG f)
{
    SID_IDENTIFIER_AUTHORITY ia = { { 0, 0, 0, 0, 0, authority } };
    PSID sid = NULL;

    if (!NT_SUCCESS(RtlAllocateAndInitializeSid(&ia, n, a, b, c, d, e, f, 0, 0, &sid)))
        return NULL;
    return sid;
}

static PSECURITY_DESCRIPTOR make_sd(const PSID *sids, const ACCESS_MASK *masks, int n, UCHAR flags)
{
    nu_sd *s = calloc(1, sizeof(*s) + 512);
    PACL acl;

    if (!s)
        return NULL;
    acl = (PACL)(s + 1);
    if (!NT_SUCCESS(RtlCreateSecurityDescriptor(&s->sd, SECURITY_DESCRIPTOR_REVISION)) || !NT_SUCCESS(RtlCreateAcl(acl, 512, ACL_REVISION)))
        goto bad;
    for (int i = 0; i < n; i++)
        if (!NT_SUCCESS(RtlAddAccessAllowedAceEx(acl, ACL_REVISION, flags, masks[i], sids[i])))
            goto bad;
    if (!NT_SUCCESS(RtlSetDaclSecurityDescriptor(&s->sd, TRUE, acl, FALSE)) ||
        !NT_SUCCESS(RtlSetControlSecurityDescriptor(&s->sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED)))
        goto bad;
    return &s->sd;
bad:
    free(s);
    return NULL;
}

static void free_sds(struct nu_w32fs *fs)
{
    free(fs->sd_file);
    free(fs->sd_engine);
    free(fs->sd_dir);
    free(fs->sd_new);
    if (fs->sid_sy) RtlFreeSid(fs->sid_sy);
    if (fs->sid_ba) RtlFreeSid(fs->sid_ba);
    if (fs->sid_bu) RtlFreeSid(fs->sid_bu);
    if (fs->sid_ac) RtlFreeSid(fs->sid_ac);
    if (fs->sid_ti) RtlFreeSid(fs->sid_ti);
    if (fs->sid_co) RtlFreeSid(fs->sid_co);
}

static int make_sds(struct nu_w32fs *fs)
{
    fs->sid_sy = make_sid(5, 1, 18, 0, 0, 0, 0, 0);
    fs->sid_ba = make_sid(5, 2, 32, 544, 0, 0, 0, 0);
    fs->sid_bu = make_sid(5, 2, 32, 545, 0, 0, 0, 0);
    fs->sid_ac = make_sid(15, 2, 2, 1, 0, 0, 0, 0);
    fs->sid_ti = make_sid(5, 6, 80, 956008885u, 3418522649u, 1831038044u, 1853292631u, 2271478464u);
    fs->sid_co = make_sid(3, 1, 0, 0, 0, 0, 0, 0);
    if (!fs->sid_sy || !fs->sid_ba || !fs->sid_bu || !fs->sid_ac || !fs->sid_ti || !fs->sid_co)
        return 0;
    {
        PSID sa[4] = { fs->sid_sy, fs->sid_ba, fs->sid_bu, fs->sid_ac };
        ACCESS_MASK ma[4] = { ACC_FULL, ACC_FULL, ACC_RX, ACC_RX };

        fs->sd_file = make_sd(sa, ma, 2, 0);
        fs->sd_engine = make_sd(sa, ma, 2, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE);
        fs->sd_dir = make_sd(sa, ma, 4, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE);
        fs->sd_new = make_sd(sa, ma, 4, 0);
    }
    return fs->sd_file && fs->sd_engine && fs->sd_dir && fs->sd_new;
}

static int is_engine_dir(char *comp[], int i)
{
    return i == 1 && comp[1] && !_stricmp(comp[1], "nitro") && (!_stricmp(comp[0], "system32") || !_stricmp(comp[0], "syswow64"));
}

/* A directory and its parents. What was created is durable when this returns: the directory that holds a created one is flushed. */
static int w_mkdirs(void *ctx, const char *path)
{
    struct nu_w32fs *fs = ctx;
    char buf[600], *comp[MAXC];
    int n = split(path, buf, sizeof(buf), comp);
    HANDLE cur;
    int in_engine = n >= 2 && is_engine_dir(comp, 1);

    if (n <= 0)
        return NU_FS_ERR;
    cur = dup_root(fs);
    if (!cur)
        return NU_FS_ERR;
    for (int i = 0; i < n; i++)
    {
        HANDLE next = NULL;
        ULONG info = 0;
        NTSTATUS st;
        PSECURITY_DESCRIPTOR use = (in_engine && i >= 1) ? fs->sd_engine : fs->sd_dir;

        st = open_rel(cur, comp[i], DIR_BASE | READ_CONTROL | FILE_ADD_SUBDIRECTORY, FILE_OPEN_IF, FILE_DIRECTORY_FILE, SHARE_ALL, use, &info, &next);
        if (!NT_SUCCESS(st))                                    /* an existing directory that this program may not add to */
            st = open_rel(cur, comp[i], DIR_BASE | READ_CONTROL, FILE_OPEN, FILE_DIRECTORY_FILE, SHARE_ALL, NULL, &info, &next);
        if (NT_SUCCESS(st) && info == FILE_CREATED && flush_handle(cur) != NU_FS_OK)
        {
            CloseHandle(next);
            st = STATUS_UNSUCCESSFUL;
        }
        CloseHandle(cur);
        if (!NT_SUCCESS(st))
            return map_status(st);
        if (is_reparse(fs, next))
        {
            CloseHandle(next);
            return NU_FS_ERR;
        }
        cur = next;
    }
    CloseHandle(cur);
    return NU_FS_OK;
}

/* every create, rename and remove in dir is on the medium when this returns. A directory handle needs write access for NtFlushBuffersFile
 * (FILE_ADD_FILE is the write right of a directory); this program holds that right in directories it may change anyway. */
static int w_flush_dir(void *ctx, const char *dir)
{
    HANDLE h;
    int r = open_dir(ctx, dir, FILE_ADD_FILE, &h);

    if (r)
        return r;
    r = flush_handle(h);
    CloseHandle(h);
    return r;
}

/* opens a regular file (not a directory, not a reparse point). The caller's access must include FILE_READ_ATTRIBUTES: the reparse check asks the handle. */
static int open_file(struct nu_w32fs *fs, const char *path, ACCESS_MASK access, ULONG disp, ULONG share, PSECURITY_DESCRIPTOR sd, HANDLE *h)
{
    char buf[600], *last;
    HANDLE dir;
    NTSTATUS st;
    int r = walk(fs, path, buf, sizeof(buf), &last, &dir);

    if (r)
        return r;
    st = open_rel(dir, last, access, disp, FILE_NON_DIRECTORY_FILE, share, sd, NULL, h);
    CloseHandle(dir);
    if (!NT_SUCCESS(st))
        return map_status(st);
    if (is_reparse(fs, *h))
    {
        CloseHandle(*h);
        *h = NULL;
        return NU_FS_ERR;
    }
    return NU_FS_OK;
}

static int file_size(HANDLE h, uint64_t *size)
{
    FILE_STANDARD_INFORMATION si;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st = NtQueryInformationFile(h, &iosb, &si, sizeof(si), FileStandardInformation);
    if (!NT_SUCCESS(st))
        return NU_FS_ERR;
    *size = (uint64_t)si.EndOfFile.QuadPart;
    return NU_FS_OK;
}

static int read_all(HANDLE h, uint8_t *buf, size_t len)
{
    size_t got = 0;
    while (got < len)
    {
        IO_STATUS_BLOCK iosb;
        ULONG chunk = (ULONG)((len - got) > (1u << 20) ? (1u << 20) : (len - got));
        NTSTATUS st = NtReadFile(h, NULL, NULL, NULL, &iosb, buf + got, chunk, NULL, NULL);
        if (!NT_SUCCESS(st) || !iosb.Information)
            return NU_FS_ERR;
        got += iosb.Information;
        progress_bytes(iosb.Information);
    }
    return NU_FS_OK;
}

static int w_read(void *ctx, const char *path, uint8_t **data, size_t *len, size_t maxlen)
{
    HANDLE h;
    uint64_t sz;
    uint8_t *buf;
    int r = open_file(ctx, path, FILE_READ_DATA | FILE_READ_ATTRIBUTES, FILE_OPEN, SHARE_ALL, NULL, &h);

    if (r)
        return r;
    r = file_size(h, &sz);
    if (!r && sz > maxlen)
        r = NU_FS_ERR;
    if (r) { CloseHandle(h); return r; }
    buf = malloc(sz ? (size_t)sz : 1);
    if (!buf) { CloseHandle(h); return NU_FS_ERR; }
    r = read_all(h, buf, (size_t)sz);
    CloseHandle(h);
    if (r) { free(buf); return r; }
    *data = buf;
    *len = (size_t)sz;
    return NU_FS_OK;
}

static int write_all(HANDLE h, const uint8_t *data, size_t len, int append)
{
    size_t done = 0;
    while (done < len)
    {
        IO_STATUS_BLOCK iosb;
        LARGE_INTEGER end;
        ULONG chunk = (ULONG)((len - done) > (1u << 20) ? (1u << 20) : (len - done));
        NTSTATUS st;

        end.LowPart = FILE_WRITE_TO_END_OF_FILE;
        end.HighPart = -1;
        st = NtWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)(data + done), chunk, append ? &end : NULL, NULL);
        if (!NT_SUCCESS(st))
            return map_status(st);
        if (!iosb.Information)
            return NU_FS_ERR;               /* a success that wrote nothing would loop for ever */
        done += iosb.Information;
        progress_bytes(iosb.Information);
        if (nu_flush_due(done - iosb.Information, done, len) && flush_handle(h) != NU_FS_OK)
            return NU_FS_ERR;
    }
    return NU_FS_OK;
}

static int w_write_new(void *ctx, const char *path, const uint8_t *data, size_t len)
{
    HANDLE h;
    int r = open_file(ctx, path, FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES | FILE_READ_ATTRIBUTES, FILE_CREATE, 0, ((struct nu_w32fs *)ctx)->sd_file, &h);   /* exclusive: no sharing while it is written */

    if (r)
        return r;
    r = write_all(h, data, len, 0);
    CloseHandle(h);
    if (r)
        w32_remove_quiet(ctx, path);
    return r;
}

static int w_append(void *ctx, const char *path, const uint8_t *data, size_t len)
{
    HANDLE h;
    int r = open_file(ctx, path, FILE_APPEND_DATA | FILE_WRITE_ATTRIBUTES | FILE_READ_ATTRIBUTES, FILE_OPEN_IF, FILE_SHARE_READ, ((struct nu_w32fs *)ctx)->sd_file, &h);

    if (r)
        return r;
    r = write_all(h, data, len, 1);
    CloseHandle(h);
    return r;
}

static int w_flush(void *ctx, const char *path)
{
    HANDLE h;
    int r = open_file(ctx, path, FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_READ_ATTRIBUTES, FILE_OPEN, SHARE_ALL, NULL, &h);

    if (r)
        return r;
    r = flush_handle(h);
    CloseHandle(h);
    return r;
}

/* Replace and delete both refuse a read-only file. Clears the attribute of the file at path (the new file brings its own attributes).
 * 1 when it was set and is cleared now. */
static int clear_readonly(struct nu_w32fs *fs, const char *path)
{
    HANDLE h;
    FILE_BASIC_INFORMATION bi;
    IO_STATUS_BLOCK iosb;
    int cleared = 0;

    if (open_file(fs, path, FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, FILE_OPEN, SHARE_ALL, NULL, &h))
        return 0;
    if (NT_SUCCESS(NtQueryInformationFile(h, &iosb, &bi, sizeof(bi), FileBasicInformation)) && (bi.FileAttributes & FILE_ATTRIBUTE_READONLY))
    {
        FILE_BASIC_INFORMATION nb;
        memset(&nb, 0, sizeof(nb));                     /* zero times: unchanged */
        nb.FileAttributes = (bi.FileAttributes & ~FILE_ATTRIBUTE_READONLY) ? (bi.FileAttributes & ~FILE_ATTRIBUTE_READONLY) : FILE_ATTRIBUTE_NORMAL;
        cleared = NT_SUCCESS(NtSetInformationFile(h, &iosb, &nb, sizeof(nb), FileBasicInformation));
    }
    CloseHandle(h);
    return cleared;
}

/* puts the read-only attribute back on the file at path (after a failed replace or delete that had cleared it) */
static void restore_readonly(struct nu_w32fs *fs, const char *path)
{
    HANDLE h;
    FILE_BASIC_INFORMATION bi;
    IO_STATUS_BLOCK iosb;

    if (open_file(fs, path, FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, FILE_OPEN, SHARE_ALL, NULL, &h))
        return;
    if (NT_SUCCESS(NtQueryInformationFile(h, &iosb, &bi, sizeof(bi), FileBasicInformation)))
    {
        FILE_BASIC_INFORMATION nb;
        memset(&nb, 0, sizeof(nb));
        nb.FileAttributes = (bi.FileAttributes == FILE_ATTRIBUTE_NORMAL ? 0 : bi.FileAttributes) | FILE_ATTRIBUTE_READONLY;
        NtSetInformationFile(h, &iosb, &nb, sizeof(nb), FileBasicInformation);
    }
    CloseHandle(h);
}

static int to_in_engine(const char *path)
{
    return (!_strnicmp(path, "system32/nitro/", 15) || !_strnicmp(path, "syswow64/nitro/", 15));
}

/* the security descriptor of h (the parts named by info), in a heap block the caller frees; the status when it cannot be had */
static NTSTATUS query_sd(HANDLE h, SECURITY_INFORMATION info, PSECURITY_DESCRIPTOR *out)
{
    ULONG have = 1024, need = 0;
    NTSTATUS st = STATUS_NO_MEMORY;

    for (int tries = 0; tries < 6; tries++)
    {
        PSECURITY_DESCRIPTOR sd = malloc(have);
        if (!sd)
            return STATUS_NO_MEMORY;
        st = NtQuerySecurityObject(h, info, sd, have, &need);
        if (NT_SUCCESS(st))
        {
            *out = sd;
            return st;
        }
        free(sd);
        if (st != STATUS_BUFFER_TOO_SMALL && st != STATUS_INFO_LENGTH_MISMATCH)
            break;
        have = need > have ? need : have * 2;
    }
    return st;
}

/* the owner, group and list of an open file as one self-relative block, and the flags that say whether the list is protected */
#define SD_PARTS (OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION)

static SECURITY_INFORMATION sd_apply_info(PSECURITY_DESCRIPTOR sd)
{
    SECURITY_DESCRIPTOR_CONTROL ctl = 0;
    ULONG rev;

    if (!NT_SUCCESS(RtlGetControlSecurityDescriptor(sd, &ctl, &rev)))
        ctl = 0;
    return SD_PARTS | ((ctl & SE_DACL_PROTECTED) ? PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION);
}

/* Setting an owner other than the caller needs the restore privilege; the update program runs as the system, which has it. The privilege is on only
 * for the one call that sets the rights (priv_on before, priv_off after, on the failure path too): nothing else this program does runs with it. A
 * token that does not hold it makes priv_on answer 0; the set is still tried (it works when the owner is one the caller may give) and its own answer
 * is the one that counts.
 * The privilege is switched on the process token: for that instant every thread of the process holds it, and two threads switching it at once could leave
 * it on. That cannot happen while all of the engine's file work runs under the engine lock (one thread at a time) and no other thread of the service
 * touches files; a service with worker threads that do file work must switch it on a thread token instead. */
static int priv_on(BOOLEAN *was)
{
    *was = FALSE;
    return NT_SUCCESS(RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, was));
}

static void priv_off(int on, BOOLEAN was)
{
    BOOLEAN dummy;

    if (on)
        RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, was, FALSE, &dummy);
}

/* the owner, group and list of sd onto the open file h, with the restore privilege on only around the call */
static NTSTATUS apply_sd(HANDLE h, PSECURITY_DESCRIPTOR sd)
{
    BOOLEAN was;
    int on = priv_on(&was);
    NTSTATUS st = NtSetSecurityObject(h, sd_apply_info(sd), sd);

    priv_off(on, was);
    return st;
}

/* The file that takes the place of another one gets the owner, the group and the access list (with its protected flag) of the one it replaces, read
 * through a handle opened below the directory handle that is held for the rename; a failed read or set stops the rename (never a silent fallback to
 * the rights the staged file has). A file that replaces nothing gets the rights of a new file (inside the engine directory: the ones it was created
 * with). h is the file that is renamed, td the directory that receives it. 1 on success. */
static int give_rights(struct nu_w32fs *fs, HANDLE h, HANDLE td, const char *tl, int engine_target)
{
    HANDLE t = NULL;
    NTSTATUS st = open_rel(td, tl, READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_OPEN, FILE_NON_DIRECTORY_FILE, SHARE_ALL, NULL, NULL, &t);

    if (st == STATUS_OBJECT_NAME_NOT_FOUND || st == STATUS_NO_SUCH_FILE)
    {
        if (engine_target)
            return 1;
        st = NtSetSecurityObject(h, DACL_SECURITY_INFORMATION, fs->sd_new);
        return NT_SUCCESS(st) ? 1 : (g_last_status = st, 0);
    }
    if (!NT_SUCCESS(st))
        return (g_last_status = st, 0);
    if (is_reparse(fs, t))
    {
        CloseHandle(t);
        return 0;
    }
    {
        PSECURITY_DESCRIPTOR sd = NULL;

        st = query_sd(t, SD_PARTS, &sd);
        CloseHandle(t);
        if (!NT_SUCCESS(st))
        {
            g_last_status = st;
            return 0;
        }
        st = apply_sd(h, sd);
        free(sd);
        if (!NT_SUCCESS(st))
            g_last_status = st;
        return NT_SUCCESS(st);
    }
}

/* the rights of a file as text (the hex of the self-relative block), for the journal: what a rollback gives back to a file that is not there any more */
static int w_get_sd(void *ctx, const char *path, char *hex, size_t cap)
{
    struct nu_w32fs *fs = ctx;
    HANDLE h;
    PSECURITY_DESCRIPTOR sd = NULL;
    NTSTATUS st;
    ULONG len;
    int r = open_file(fs, path, READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_OPEN, SHARE_ALL, NULL, &h);

    if (r)
        return r;
    st = query_sd(h, SD_PARTS, &sd);
    CloseHandle(h);
    if (!NT_SUCCESS(st))
        return map_status(st);
    len = RtlLengthSecurityDescriptor(sd);
    if (len == 0 || (size_t)len * 2 + 1 > cap)
    {
        free(sd);
        g_last_status = STATUS_BUFFER_TOO_SMALL;
        return NU_FS_ERR;
    }
    for (ULONG i = 0; i < len; i++)
        sprintf(hex + 2 * i, "%02x", ((const BYTE *)sd)[i]);
    free(sd);
    return NU_FS_OK;
}

static int unhex_block(const char *hex, BYTE *out, size_t cap, ULONG *len)
{
    size_t n = strlen(hex);

    if (!n || (n & 1) || n / 2 > cap)
        return 0;
    for (size_t i = 0; i < n / 2; i++)
    {
        int v = 0;
        for (int k = 0; k < 2; k++)
        {
            char c = hex[2 * i + k];
            int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
            if (d < 0)
                return 0;
            v = v * 16 + d;
        }
        out[i] = (BYTE)v;
    }
    *len = (ULONG)(n / 2);
    return 1;
}

/* The text comes from a journal, so it is not believed: before anything is set it must be exactly one self-relative descriptor of the revision this
 * system knows, with every offset and length inside the block and no bytes after it, an owner and a group that are valid SIDs, a list that is a valid
 * ACL, and no audit list. What the block then does is what its owner and list say, to the one file the caller named. */
static int sd_block_ok(PSECURITY_DESCRIPTOR sd, ULONG len)
{
    SECURITY_DESCRIPTOR_CONTROL ctl = 0;
    ULONG rev = 0;
    PSID o = NULL, g = NULL;
    PACL acl = NULL;
    BOOLEAN present = FALSE, def = FALSE;

    if (len < sizeof(SECURITY_DESCRIPTOR_RELATIVE) || !RtlValidRelativeSecurityDescriptor(sd, len, SD_PARTS))
        return 0;
    if (!NT_SUCCESS(RtlGetControlSecurityDescriptor(sd, &ctl, &rev)) || rev != SECURITY_DESCRIPTOR_REVISION || !(ctl & SE_SELF_RELATIVE))
        return 0;
    if (!NT_SUCCESS(RtlGetOwnerSecurityDescriptor(sd, &o, &def)) || !o || !RtlValidSid(o))
        return 0;
    if (!NT_SUCCESS(RtlGetGroupSecurityDescriptor(sd, &g, &def)) || !g || !RtlValidSid(g))
        return 0;
    if (!NT_SUCCESS(RtlGetDaclSecurityDescriptor(sd, &present, &acl, &def)) || !present || !acl || !RtlValidAcl(acl))
        return 0;
    present = FALSE;
    if (!NT_SUCCESS(RtlGetSaclSecurityDescriptor(sd, &present, &acl, &def)) || present)
        return 0;
    return RtlLengthSecurityDescriptor(sd) == len;
}

static int w_set_sd(void *ctx, const char *path, const char *hex)
{
    struct nu_w32fs *fs = ctx;
    ULONG blkw[(1100 + 3) / 4];
    BYTE *blk = (BYTE *)blkw;
    ULONG len = 0;
    HANDLE h;
    NTSTATUS st;
    int r;

    if (!unhex_block(hex, blk, 1100, &len) || !sd_block_ok((PSECURITY_DESCRIPTOR)blk, len))
        return NU_FS_ERR;
    r = open_file(fs, path, WRITE_OWNER | WRITE_DAC | FILE_READ_ATTRIBUTES, FILE_OPEN, SHARE_ALL, NULL, &h);
    if (r)
        return r;
    st = apply_sd(h, (PSECURITY_DESCRIPTOR)blk);
    CloseHandle(h);
    return NT_SUCCESS(st) ? NU_FS_OK : map_status(st);
}

/* The file that is renamed is always one this program made (a staged file or one of its own records), so its owner can be given the rights that go
 * with it: the source is opened with write access to its owner and list, and when that is refused the rename is refused, never done with the rights
 * the file happens to have. With hex the file gets exactly that descriptor first (checked as a whole before anything is opened) and takes the place
 * of nothing: a name that is taken is an answer, not a replace. */
static int rename_core(void *ctx, const char *from, const char *to, const char *hex)
{
    struct nu_w32fs *fs = ctx;
    char fb[600], tb[600], *fl, *tl;
    HANDLE fd, td, h;
    NTSTATUS st;
    int r;
    union { FILE_RENAME_INFORMATION ri; BYTE raw[sizeof(FILE_RENAME_INFORMATION) + 300 * sizeof(WCHAR)]; } u;
    WCHAR wl[300];
    ULONG rlen;
    IO_STATUS_BLOCK iosb;
    ULONG blkw[(1100 + 3) / 4];
    BYTE *blk = (BYTE *)blkw;
    ULONG blen = 0;

    if (hex && (!unhex_block(hex, blk, 1100, &blen) || !sd_block_ok((PSECURITY_DESCRIPTOR)blk, blen)))
        return NU_FS_ERR;
    r = walk(fs, from, fb, sizeof(fb), &fl, &fd);
    if (r) return r;
    r = walk(fs, to, tb, sizeof(tb), &tl, &td);
    if (r) { CloseHandle(fd); return r; }
    st = open_rel(fd, fl, DELETE | FILE_READ_ATTRIBUTES | WRITE_DAC | WRITE_OWNER, FILE_OPEN, FILE_NON_DIRECTORY_FILE, SHARE_ALL, NULL, NULL, &h);
    CloseHandle(fd);
    if (!NT_SUCCESS(st)) { CloseHandle(td); return map_status(st); }
    if (is_reparse(fs, h) || !to_wide(tl, wl, 300))
    {
        CloseHandle(h); CloseHandle(td);
        return NU_FS_ERR;
    }
    if (hex)
    {
        st = apply_sd(h, (PSECURITY_DESCRIPTOR)blk);
        if (!NT_SUCCESS(st))
            g_last_status = st;
    }
    else
        st = give_rights(fs, h, td, tl, to_in_engine(to)) ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    if (!NT_SUCCESS(st))
    {
        CloseHandle(h); CloseHandle(td);
        return NU_FS_ERR;
    }
    memset(&u, 0, sizeof(u));
    u.ri.ReplaceIfExists = hex ? FALSE : TRUE;
    u.ri.RootDirectory = td;
    u.ri.FileNameLength = (ULONG)(wcslen(wl) * sizeof(WCHAR));
    memcpy(u.ri.FileName, wl, u.ri.FileNameLength);
    rlen = (ULONG)(FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + u.ri.FileNameLength);
    if (rlen < sizeof(FILE_RENAME_INFORMATION))
        rlen = sizeof(FILE_RENAME_INFORMATION);   /* a one character name is shorter than the structure, which the system refuses */
    st = NtSetInformationFile(h, &iosb, &u.ri, rlen, FileRenameInformation);
    if (!hex && (st == STATUS_ACCESS_DENIED || st == STATUS_CANNOT_DELETE) && clear_readonly(fs, to))
    {
        st = NtSetInformationFile(h, &iosb, &u.ri, rlen, FileRenameInformation);
        if (!NT_SUCCESS(st))
            restore_readonly(fs, to);
    }
    if (st == STATUS_ACCESS_DENIED)
    {
        /* a program that runs the target answers like a refusal by the ACL. Only the first is "in use": when the target can be opened for delete,
         * the ACL allows the replace and something holds the file; when that open fails with a sharing violation, a program holds the file
         * open without delete sharing (win32k does so for every font it has loaded) and it is just as much in use: the boot step finishes the
         * replace before any such program runs. When the open is refused for any other reason (the ACL), it is a refusal.
         * This relies on the file system checking the ACL before the share mode (NTFS does): were the order the other way round, an ACL-refused target
         * that is also held would be deferred here and refused at the boot step, which fails closed (error, rollback), one boot later. */
        HANDLE probe = NULL;
        NTSTATUS ps = open_rel(td, tl, DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, FILE_NON_DIRECTORY_FILE, SHARE_ALL, NULL, NULL, &probe);
        int busy = NT_SUCCESS(ps) || ps == STATUS_SHARING_VIOLATION;
        if (NT_SUCCESS(ps))
            CloseHandle(probe);
        else if (!busy)
            g_last_status = st;
        CloseHandle(h);
        CloseHandle(td);
        return busy ? NU_FS_BUSY : NU_FS_ERR;
    }
    CloseHandle(h);
    CloseHandle(td);
    if (st == STATUS_SHARING_VIOLATION || st == STATUS_USER_MAPPED_FILE)
        return NU_FS_BUSY;
    if (NT_SUCCESS(st))
        progress_step();
    return map_status(st);
}

static int w_sd_valid(void *ctx, const char *hex)
{
    ULONG blkw[(1100 + 3) / 4];
    BYTE *blk = (BYTE *)blkw;
    ULONG len = 0;

    (void)ctx;
    return unhex_block(hex, blk, 1100, &len) && sd_block_ok((PSECURITY_DESCRIPTOR)blk, len);
}

static int w_rename(void *ctx, const char *from, const char *to)
{
    return rename_core(ctx, from, to, NULL);
}

static int w_rename_sd(void *ctx, const char *from, const char *to, const char *hex)
{
    return rename_core(ctx, from, to, hex);
}

static int w_remove(void *ctx, const char *path)
{
    HANDLE h;
    IO_STATUS_BLOCK iosb;
    FILE_DISPOSITION_INFORMATION di;
    NTSTATUS st;
    int r = open_file(ctx, path, DELETE | FILE_READ_ATTRIBUTES, FILE_OPEN, SHARE_ALL, NULL, &h);

    if (r)
        return r;
    di.DeleteFile = TRUE;
    st = NtSetInformationFile(h, &iosb, &di, sizeof(di), FileDispositionInformation);
    if ((st == STATUS_ACCESS_DENIED || st == STATUS_CANNOT_DELETE) && clear_readonly(ctx, path))
    {
        st = NtSetInformationFile(h, &iosb, &di, sizeof(di), FileDispositionInformation);
        if (!NT_SUCCESS(st))
            restore_readonly(ctx, path);
    }
    CloseHandle(h);
    if (st == STATUS_ACCESS_DENIED || st == STATUS_CANNOT_DELETE)
        return NU_FS_BUSY;      /* the file opened for delete, so the ACL allows it: a program runs it or maps it */
    if (NT_SUCCESS(st))
        progress_step();
    return map_status(st);
}

void w32_remove_quiet(void *ctx, const char *path) { w_remove(ctx, path); }

static int w_hash(void *ctx, const char *path, uint8_t out[32], int *exists, uint64_t *size)
{
    HANDLE h;
    nu_sha256 c;
    uint64_t sz, left;
    uint8_t *buf;
    int r = open_file(ctx, path, FILE_READ_DATA | FILE_READ_ATTRIBUTES, FILE_OPEN, SHARE_ALL, NULL, &h);

    if (r == NU_FS_NOENT)
    {
        *exists = 0;
        *size = 0;
        return NU_FS_OK;
    }
    if (r)
        return r;
    r = file_size(h, &sz);
    if (r) { CloseHandle(h); return r; }
    buf = malloc(1 << 16);
    if (!buf) { CloseHandle(h); return NU_FS_ERR; }
    nu_sha256_init(&c);
    for (left = sz; left;)
    {
        IO_STATUS_BLOCK iosb;
        ULONG chunk = left > (1 << 16) ? (ULONG)(1 << 16) : (ULONG)left;
        NTSTATUS st = NtReadFile(h, NULL, NULL, NULL, &iosb, buf, chunk, NULL, NULL);
        if (!NT_SUCCESS(st) || !iosb.Information)
        {
            free(buf);
            CloseHandle(h);
            return NU_FS_ERR;                       /* a read error while hashing is an I/O failure, never "different" */
        }
        nu_sha256_update(&c, buf, iosb.Information);
        left -= iosb.Information;
        progress_bytes(iosb.Information);
    }
    free(buf);
    CloseHandle(h);
    nu_sha256_final(&c, out);
    progress_step();
    *exists = 1;
    *size = sz;
    return NU_FS_OK;
}

static int w_list(void *ctx, const char *dir, int (*cb)(void *, const char *), void *cbctx)
{
    HANDLE cur;
    IO_STATUS_BLOCK iosb;
    BYTE *info;
    BOOLEAN first = TRUE;
    NTSTATUS st;
    int r = open_dir(ctx, dir, 0, &cur);

    if (r)
        return r;
    info = malloc(8192);
    if (!info)
    {
        CloseHandle(cur);
        return NU_FS_ERR;
    }
    for (;;)
    {
        nu_names_info *fi;
        st = NtQueryDirectoryFile(cur, NULL, NULL, NULL, &iosb, info, 8192, FileNamesInformation, FALSE, NULL, first);
        first = FALSE;
        if (st == STATUS_NO_MORE_FILES)
            break;
        if (!NT_SUCCESS(st))
        {
            free(info);
            CloseHandle(cur);
            return NU_FS_ERR;
        }
        fi = (nu_names_info *)info;
        for (;;)
        {
            char name[300];
            ULONG nl = fi->FileNameLength / sizeof(WCHAR), k;
            int ok = nl < sizeof(name);
            for (k = 0; ok && k < nl; k++)
            {
                if (fi->FileName[k] >= 0x80) ok = 0;
                else name[k] = (char)fi->FileName[k];
            }
            if (ok)
            {
                name[nl] = 0;
                if (strcmp(name, ".") && strcmp(name, ".."))
                    cb(cbctx, name);
            }
            if (!fi->NextEntryOffset)
                break;
            fi = (nu_names_info *)((BYTE *)fi + fi->NextEntryOffset);
        }
    }
    free(info);
    CloseHandle(cur);
    return NU_FS_OK;
}

static int w_free_space(void *ctx, uint64_t *bytes)
{
    struct nu_w32fs *fs = ctx;
    FILE_FS_SIZE_INFORMATION si;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st = NtQueryVolumeInformationFile(fs->root, &iosb, &si, sizeof(si), FileFsSizeInformation);

    if (!NT_SUCCESS(st))
        return NU_FS_ERR;
    *bytes = (uint64_t)si.AvailableAllocationUnits.QuadPart * si.SectorsPerAllocationUnit * si.BytesPerSector;
    return NU_FS_OK;
}

/* The unit the medium writes at once: the larger of the logical and the physical sector size of the device that holds the volume. The volume is
 * opened without any data access (the query needs none). When the answer cannot be had the engine refuses to apply. */
static int w_block_size(void *ctx, uint32_t *bytes)
{
    struct nu_w32fs *fs = ctx;
    WCHAR nt[16];
    UNICODE_STRING us;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE vol;
    NTSTATUS st;
    STORAGE_PROPERTY_QUERY q;
    STORAGE_ACCESS_ALIGNMENT_DESCRIPTOR ad;
    uint32_t b;

    if (!fs->drive[0])
        return NU_FS_ERR;
    wcscpy(nt, L"\\??\\");
    wcscat(nt, fs->drive);
    us.Buffer = nt;
    us.Length = (USHORT)(wcslen(nt) * sizeof(WCHAR));
    us.MaximumLength = us.Length + sizeof(WCHAR);
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE, NULL, NULL);
    st = NtCreateFile(&vol, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, SHARE_ALL, FILE_OPEN,
                      FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(st))
        return NU_FS_ERR;
    memset(&q, 0, sizeof(q));
    memset(&ad, 0, sizeof(ad));
    q.PropertyId = StorageAccessAlignmentProperty;
    q.QueryType = PropertyStandardQuery;
    st = NtDeviceIoControlFile(vol, NULL, NULL, NULL, &iosb, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), &ad, sizeof(ad));
    CloseHandle(vol);
    if (!NT_SUCCESS(st) || iosb.Information < sizeof(ad))
        return NU_FS_ERR;
    b = ad.BytesPerLogicalSector > ad.BytesPerPhysicalSector ? ad.BytesPerLogicalSector : ad.BytesPerPhysicalSector;
    if (!b)
        return NU_FS_ERR;
    *bytes = b;
    return NU_FS_OK;
}

/* ---- is a directory writable by anyone who is not an administrator? ---- */
static int sid_trusted(const struct nu_w32fs *fs, PSID sid)
{
    return RtlEqualSid(sid, fs->sid_sy) || RtlEqualSid(sid, fs->sid_ba) || RtlEqualSid(sid, fs->sid_ti);
}

#define WRITE_BITS (FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_ATTRIBUTES)

/* CREATOR OWNER only: it is on the system directories; CREATOR GROUP is not */
static int sid_creator(const struct nu_w32fs *fs, PSID sid)
{
    return RtlEqualSid(sid, fs->sid_co);
}

/* the deny types: access denied, object, callback and callback object */
static int ace_is_deny(BYTE type)
{
    return type == ACCESS_DENIED_ACE_TYPE || type == 6 || type == 10 || type == 12;
}

static int handle_trusted(const struct nu_w32fs *fs, HANDLE cur)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    PACL dacl = NULL;
    PSID owner = NULL;
    BOOLEAN present = FALSE, defaulted = FALSE;
    int trusted = 1;

    if (!NT_SUCCESS(query_sd(cur, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &sd)))
        return NU_FS_ERR;                               /* cannot read the ACL: not trusted, the caller refuses */
    if (!NT_SUCCESS(RtlGetOwnerSecurityDescriptor(sd, &owner, &defaulted)) || !NT_SUCCESS(RtlGetDaclSecurityDescriptor(sd, &present, &dacl, &defaulted)))
    {
        free(sd);
        return NU_FS_ERR;
    }
    if (!owner || !sid_trusted(fs, owner))
        trusted = 0;
    if (!present || !dacl)
        trusted = 0;                                    /* no DACL = everyone has full access */
    else
    {
        for (DWORD i = 0; i < dacl->AceCount; i++)
        {
            ACE_HEADER *h;
            ACCESS_ALLOWED_ACE *a;
            if (!NT_SUCCESS(RtlGetAce(dacl, i, (PVOID *)&h)))
            {
                trusted = 0;
                break;
            }
            if (ace_is_deny(h->AceType))
                continue;                               /* a deny ace can only make the answer stricter, so ignoring it is safe */
            if (h->AceType != ACCESS_ALLOWED_ACE_TYPE)
            {
                trusted = 0;                            /* an allow ace of a kind this code does not evaluate (object, callback, compound) */
                break;
            }
            a = (ACCESS_ALLOWED_ACE *)h;
            if (!(a->Mask & WRITE_BITS))
                continue;
            if (h->AceFlags & INHERIT_ONLY_ACE)
            {
                /* it does not apply to this directory but to every file and directory created in it */
                if (!(h->AceFlags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)))
                    continue;                           /* inherits nowhere */
                if (sid_creator(fs, (PSID)&a->SidStart))
                    continue;                           /* resolves to whoever creates the object: the engine itself */
            }
            if (!sid_trusted(fs, (PSID)&a->SidStart))
            {
                trusted = 0;
                break;
            }
        }
    }
    free(sd);
    return trusted ? NU_FS_OK : NU_FS_UNTRUSTED;
}

/* 1 when the volume of h is NTFS and keeps ACLs on disk: only then an ACL says who can write. Anything else (FAT, an unknown file system, an
 * answer that cannot be read) is not trusted. */
static int volume_has_acls(HANDLE h)
{
    union { FILE_FS_ATTRIBUTE_INFORMATION fi; BYTE raw[sizeof(FILE_FS_ATTRIBUTE_INFORMATION) + 64 * sizeof(WCHAR)]; } u;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st = NtQueryVolumeInformationFile(h, &iosb, &u, sizeof(u), FileFsAttributeInformation);

    if (!NT_SUCCESS(st))
        return 0;
    if (u.fi.FileSystemNameLength != 4 * sizeof(WCHAR) || _wcsnicmp(u.fi.FileSystemName, L"NTFS", 4))
        return 0;
    if (!(u.fi.FileSystemAttributes & FILE_PERSISTENT_ACLS))
        return 0;
    {
        /* a network redirector reports the file system of the server and the accounts of another machine: never trusted. Removable media is allowed
         * (a system on a USB disk is a system); the ACL check applies to it like to any other volume. */
        FILE_FS_DEVICE_INFORMATION di;
        st = NtQueryVolumeInformationFile(h, &iosb, &di, sizeof(di), FileFsDeviceInformation);
        if (!NT_SUCCESS(st) || (di.Characteristics & FILE_REMOTE_DEVICE) || di.DeviceType == FILE_DEVICE_NETWORK_FILE_SYSTEM)
            return 0;
    }
    return 1;
}

void nu_fs_win32_fs_name(nu_w32fs *fs, char *name, size_t cap)
{
    union { FILE_FS_ATTRIBUTE_INFORMATION fi; BYTE raw[sizeof(FILE_FS_ATTRIBUTE_INFORMATION) + 64 * sizeof(WCHAR)]; } u;
    IO_STATUS_BLOCK iosb;
    size_t n = 0;

#ifdef NU_TEST_HOOKS
    if (nu_fs_win32_test_fs_name)
    {
        _snprintf(name, cap - 1, "%s", nu_fs_win32_test_fs_name);
        name[cap - 1] = 0;
        return;
    }
#endif
    if (NT_SUCCESS(NtQueryVolumeInformationFile(fs->root, &iosb, &u, sizeof(u), FileFsAttributeInformation)))
    {
        size_t len = u.fi.FileSystemNameLength / sizeof(WCHAR);
        for (size_t i = 0; i < len && n + 1 < cap; i++)
            if (u.fi.FileSystemName[i] >= 0x20 && u.fi.FileSystemName[i] < 0x7f)
                name[n++] = (char)u.fi.FileSystemName[i];
    }
    name[n] = 0;
    if (!n)
        _snprintf(name, cap, "unknown");
}

static int w_dir_trusted(void *ctx, const char *dir)
{
    struct nu_w32fs *fs = ctx;
    HANDLE cur;
    int r = open_dir(fs, dir, 0, &cur);

    if (r)
        return r;
    if (!volume_has_acls(cur))
        r = NU_FS_UNTRUSTED;
    else
        r = handle_trusted(fs, cur);
    CloseHandle(cur);
    return r;
}

int nu_fs_win32_lock_try(nu_w32fs *fs, int create, void **h)
{
    int r = w_dir_trusted(fs, NU_P_ENGINE);

    if (r == NU_FS_NOENT && create)
    {
        r = w_mkdirs(fs, NU_P_ENGINE);
        if (!r)
            r = w_dir_trusted(fs, NU_P_ENGINE);
    }
    if (r == NU_FS_NOENT)
        return NU_FS_NOENT;
    if (r)
        return r == NU_FS_UNTRUSTED ? r : NU_FS_ERR;
    /* no sharing: a second open of the file is refused while this one is open */
    return open_file(fs, NU_P_ENGINE "/lock", FILE_WRITE_DATA | FILE_READ_ATTRIBUTES, FILE_OPEN_IF, 0, fs->sd_file, h);
}

static int volume_reparse_aware(HANDLE h)
{
    union { FILE_FS_ATTRIBUTE_INFORMATION fi; BYTE raw[sizeof(FILE_FS_ATTRIBUTE_INFORMATION) + 64 * sizeof(WCHAR)]; } u;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st = NtQueryVolumeInformationFile(h, &iosb, &u, sizeof(u), FileFsAttributeInformation);

    if (!NT_SUCCESS(st))
        return 1;                                       /* unknown: the stricter reading */
    return (u.fi.FileSystemAttributes & FILE_SUPPORTS_REPARSE_POINTS) != 0;
}

/* ntpath: the system directory as an NT path ("\\??\\C:\\Windows", "\\SystemRoot"); drive: "X:" or NULL, the volume the block size is asked of */
static int open_impl(const WCHAR *ntpath, const WCHAR *drive, nu_w32fs **out, nu_fs **iface)
{
    struct nu_w32fs *fs = calloc(1, sizeof(*fs));
    WCHAR nt[600];
    UNICODE_STRING us;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st;

    if (!fs)
        return NU_E_NOMEM;
    {
        /* Under WoW64 the system opens of a path below the system directory are rewritten: system32 becomes SysWOW64, and this backend would trust
         * and change the wrong directory. It never runs there. */
        PVOID wow = NULL;
        int refuse = !NT_SUCCESS(NtQueryInformationProcess(NtCurrentProcess(), ProcessWow64Information, &wow, sizeof(wow), NULL)) || wow;
#ifdef NU_TEST_HOOKS
        if (nu_fs_win32_test_allow_wow64)
            refuse = 0;
#endif
        if (refuse)
        {
            g_last_status = STATUS_NOT_SUPPORTED;
            free(fs);
            return NU_E_FS;
        }
    }
    if (!make_sds(fs) || wcslen(ntpath) + 1 > 600)
    {
        free_sds(fs);
        free(fs);
        return NU_E_FS;
    }
    wcscpy(nt, ntpath);
    if (drive && drive[0] && drive[1] == L':')
    {
        fs->drive[0] = drive[0];
        fs->drive[1] = L':';
    }
    us.Buffer = nt;
    us.Length = (USHORT)(wcslen(nt) * sizeof(WCHAR));
    us.MaximumLength = us.Length + sizeof(WCHAR);
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE, NULL, NULL);
    st = NtCreateFile(&fs->root, DIR_BASE | FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | READ_CONTROL | SYNCHRONIZE,
                      &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, SHARE_ALL, FILE_OPEN, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT, NULL, 0);
    if (!NT_SUCCESS(st))
    {
        /* a directory this program cannot write in (a verify of a read-only view): open it for reading; flush_dir and the writes then fail */
        st = NtCreateFile(&fs->root, DIR_BASE | READ_CONTROL | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, SHARE_ALL, FILE_OPEN,
                          FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT, NULL, 0);
    }
    if (!NT_SUCCESS(st))
    {
        free_sds(fs);
        free(fs);
        return NU_E_FS;
    }
    fs->reparse_aware = volume_reparse_aware(fs->root);
    if (is_reparse(fs, fs->root))
    {
        CloseHandle(fs->root);
        free_sds(fs);
        free(fs);
        return NU_E_FS;
    }
    fs->iface.ctx = fs;
    fs->iface.read = w_read;
    fs->iface.write_new = w_write_new;
    fs->iface.append = w_append;
    fs->iface.flush = w_flush;
    fs->iface.flush_dir = w_flush_dir;
    fs->iface.rename = w_rename;
    fs->iface.rename_sd = w_rename_sd;
    fs->iface.sd_valid = w_sd_valid;
    fs->iface.get_sd = w_get_sd;
    fs->iface.set_sd = w_set_sd;
    fs->iface.remove = w_remove;
    fs->iface.hash = w_hash;
    fs->iface.mkdirs = w_mkdirs;
    fs->iface.list = w_list;
    fs->iface.free_space = w_free_space;
    fs->iface.dir_trusted = w_dir_trusted;
    fs->iface.block_size = w_block_size;
    *out = fs;
    *iface = &fs->iface;
    return NU_OK;
}

void nu_fs_win32_close(nu_w32fs *fs)
{
    if (!fs)
        return;
    CloseHandle(fs->root);
    free_sds(fs);
    free(fs);
}

int nu_fs_win32_open(const WCHAR *sysdir, nu_w32fs **out, nu_fs **iface)
{
    WCHAR nt[600];

    if (wcslen(sysdir) + 5 > 600)
        return NU_E_FS;
    wcscpy(nt, L"\\??\\");
    wcscat(nt, sysdir);
    return open_impl(nt, sysdir, out, iface);
}

int nu_fs_win32_open_nt(const WCHAR *ntpath, nu_w32fs **out, nu_fs **iface)
{
    return open_impl(ntpath, NULL, out, iface);
}
