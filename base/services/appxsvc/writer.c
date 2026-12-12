/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The writer: a verified package, file by file, into its package directory
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Why it is written this way (DESIGN 2.2 step 6 and 7, 2.3.1, risk 3):
 *  - every directory and file is created RELATIVE to an open handle of its parent, one name at a time, with
 *    FILE_CREATE for a file and FILE_OPEN_IF for a directory, both with FILE_OPEN_REPARSE_POINT; every directory that is
 *    entered is asked for FILE_ATTRIBUTE_REPARSE_POINT on the open handle and refused if it is one;
 *  - the owner (SYSTEM) and, for the package directory, the DACL are part of the create call, so there is no moment at
 *    which an object exists with another owner or an open DACL;
 *  - the names are the table's, and the table's names are checked here again (appxpkg_check_path, appxpkg_check_unique),
 *    because the table came from a process that a hostile package may have taken over;
 *  - the finished directory is renamed into the package root in one call without replacing anything.
 */

#include <stdarg.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <wincrypt.h>
#include <sddl.h>
#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ntstatus.h>
#include <stdio.h>
#include "appxpkg.h"
#include "appxdeploy.h"

#define DIR_ACCESS      (DELETE | FILE_LIST_DIRECTORY | FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | FILE_TRAVERSE | \
                         FILE_READ_ATTRIBUTES | SYNCHRONIZE)
#define SHARE_ALL       (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)
#define MAX_DEPTH       1100            /* a path of 2048 units has at most 1024 segments */
#define METADATA_NAME   L"microsoft.system.package.metadata"
#define CONTENT_TYPES   L"[Content_Types].xml"

/* Package directory: owner SYSTEM, protected, inherited by everything below. FRFX = file generic read and execute.
 * S-1-15-2-1 is ALL APPLICATION PACKAGES.
 * Deleting opens with backup intent, so a caller with SeRestorePrivilege (SYSTEM, or a test) can delete it. */
#define SDDL_PACKAGE_DIR  L"O:SYD:P(A;OICI;FA;;;SY)(A;OICI;FRFX;;;BA)(A;OICI;FRFX;;;BU)(A;OICI;FRFX;;;S-1-15-2-1)"
/* The same with full control for the administrators, for env->test_administrators (see appxdeploy.h) */
#define SDDL_PACKAGE_TEST L"O:SYD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)(A;OICI;FRFX;;;S-1-15-2-1)"
/* everything below the package directory: the owner only, the DACL is inherited */
#define SDDL_OWNER_ONLY   L"O:SY"

struct appx_writer
{
    WCHAR full_name[256];
    WCHAR name[48];                     /* {guid}.dir */
    const struct appxrec_table *table;
    HANDLE root, staging, dir;
    PSECURITY_DESCRIPTOR dir_sd, owner_sd;
    DWORD next;                         /* the index the next file_begin must carry */
    HANDLE file;                        /* the open file, or NULL */
    BOOL skipped;                       /* the open file is one that is not written */
    ULONGLONG written;
    BOOL failed, committed;
};

/* ---- status and names ---- */

DWORD appx_error_from_status(LONG status)
{
    switch (status)
    {
        case STATUS_DISK_FULL:
        case STATUS_DISK_QUOTA_EXCEEDED:
        case STATUS_QUOTA_EXCEEDED:
            return ERROR_INSTALL_OUT_OF_DISK_SPACE;
        default:
            return RtlNtStatusToDosError(status);
    }
}

static BOOL is_name_char(WCHAR c)
{
    return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || c == L'.' || c == L'_' || c == L'-';
}

/* a package full name: letters, digits, '.', '_', '-', not starting with '.', at most 200 units */
static BOOL valid_full_name(const WCHAR *name)
{
    size_t len = name ? wcslen(name) : 0, i;

    if (len == 0 || len > 200 || name[0] == L'.') return FALSE;
    for (i = 0; i < len; i++)
        if (!is_name_char(name[i])) return FALSE;
    return TRUE;
}

/* one component of a path the service builds (a package directory name, a staging name) */
static BOOL valid_component(const WCHAR *name)
{
    size_t len = name ? wcslen(name) : 0, i;

    if (len == 0 || len > 255) return FALSE;
    if (!wcscmp(name, L".") || !wcscmp(name, L"..")) return FALSE;
    for (i = 0; i < len; i++)
        if (name[i] == L'\\' || name[i] == L'/' || name[i] == L':' || name[i] < 0x20) return FALSE;
    return TRUE;
}

static void init_name(UNICODE_STRING *s, const WCHAR *text, SIZE_T units)
{
    s->Buffer = (PWSTR)text;
    s->Length = (USHORT)(units * sizeof(WCHAR));
    s->MaximumLength = s->Length;
}

/* ---- open handles ---- */

static NTSTATUS check_not_reparse(HANDLE h)
{
    IO_STATUS_BLOCK iosb;
    FILE_ATTRIBUTE_TAG_INFORMATION info;
    NTSTATUS status = NtQueryInformationFile(h, &iosb, &info, sizeof(info), FileAttributeTagInformation);

    if (!NT_SUCCESS(status)) return status;
    if (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return STATUS_REPARSE_POINT_NOT_RESOLVED;
    return STATUS_SUCCESS;
}

/* Opens or creates the NAME below PARENT (NULL: NAME is an NT path). DISPOSITION: FILE_OPEN, FILE_OPEN_IF, FILE_CREATE.
 * OPTIONS: FILE_DIRECTORY_FILE or FILE_NON_DIRECTORY_FILE or 0 (either), plus whatever else. SD: the owner (and DACL)
 * of an object this call creates, or NULL. The handle of a directory is never a reparse point. */
static NTSTATUS open_at_share(HANDLE parent, const UNICODE_STRING *name, ACCESS_MASK access, ULONG share, ULONG disposition,
                              ULONG options, PSECURITY_DESCRIPTOR sd, HANDLE *out)
{
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    NTSTATUS status;
    UNICODE_STRING n = *name;

    InitializeObjectAttributes(&oa, &n, OBJ_CASE_INSENSITIVE, parent, sd);
    status = NtCreateFile(out, access, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, share, disposition,
                          options | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(status)) return status;
    if (options & FILE_DIRECTORY_FILE)
    {
        status = check_not_reparse(*out);
        if (!NT_SUCCESS(status))
        {
            NtClose(*out);
            *out = NULL;
        }
    }
    return status;
}

static NTSTATUS open_at(HANDLE parent, const UNICODE_STRING *name, ACCESS_MASK access, ULONG disposition, ULONG options,
                        PSECURITY_DESCRIPTOR sd, HANDLE *out)
{
    return open_at_share(parent, name, access, SHARE_ALL, disposition, options, sd, out);
}

static NTSTATUS open_dos_dir(const WCHAR *dos, ACCESS_MASK access, HANDLE *out)
{
    UNICODE_STRING nt;
    NTSTATUS status;

    if (!RtlDosPathNameToNtPathName_U(dos, &nt, NULL, NULL)) return STATUS_OBJECT_PATH_NOT_FOUND;
    status = open_at(NULL, &nt, access, FILE_OPEN, FILE_DIRECTORY_FILE, NULL, out);
    RtlFreeUnicodeString(&nt);
    return status;
}

/* ---- deleting ---- */

static NTSTATUS delete_entry(HANDLE parent, const WCHAR *name, SIZE_T units, DWORD depth);

/* deletes everything in the directory DIR (an open handle), not DIR */
static NTSTATUS delete_children(HANDLE dir, DWORD depth)
{
    IO_STATUS_BLOCK iosb;
    BYTE *buffer;
    NTSTATUS status = STATUS_SUCCESS;

    if (depth > MAX_DEPTH) return STATUS_NAME_TOO_LONG;
    buffer = HeapAlloc(GetProcessHeap(), 0, 16 * 1024);
    if (!buffer) return STATUS_NO_MEMORY;
    for (;;)
    {
        FILE_DIRECTORY_INFORMATION *info;
        DWORD removed = 0, seen = 0;

        /* each pass starts the scan again: entries deleted below do not disturb it */
        status = NtQueryDirectoryFile(dir, NULL, NULL, NULL, &iosb, buffer, 16 * 1024, FileDirectoryInformation, FALSE, NULL, TRUE);
        if (status == STATUS_NO_MORE_FILES || status == STATUS_NO_SUCH_FILE) { status = STATUS_SUCCESS; break; }
        if (!NT_SUCCESS(status)) break;
        for (info = (FILE_DIRECTORY_INFORMATION *)buffer;;)
        {
            SIZE_T units = info->FileNameLength / sizeof(WCHAR);
            BOOL dots = (units == 1 && info->FileName[0] == L'.') || (units == 2 && info->FileName[0] == L'.' && info->FileName[1] == L'.');

            if (!dots)
            {
                seen++;
                status = delete_entry(dir, info->FileName, units, depth + 1);
                if (status == STATUS_OBJECT_NAME_NOT_FOUND) status = STATUS_SUCCESS;     /* listed, gone: not counted, so a scan that only finds such names ends */
                else if (!NT_SUCCESS(status)) goto done;
                else removed++;
            }
            if (!info->NextEntryOffset) break;
            info = (FILE_DIRECTORY_INFORMATION *)((BYTE *)info + info->NextEntryOffset);
        }
        if (!seen) { status = STATUS_SUCCESS; break; }     /* only "." and ".." were left */
        if (!removed) { status = STATUS_UNSUCCESSFUL; break; }
    }
done:
    HeapFree(GetProcessHeap(), 0, buffer);
    return status;
}

static NTSTATUS delete_entry(HANDLE parent, const WCHAR *name, SIZE_T units, DWORD depth)
{
    UNICODE_STRING n;
    HANDLE h = NULL;
    IO_STATUS_BLOCK iosb;
    FILE_ATTRIBUTE_TAG_INFORMATION tag;
    FILE_DISPOSITION_INFORMATION disp;
    NTSTATUS status;

    init_name(&n, name, units);
    status = open_at(parent, &n, DELETE | FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, FILE_OPEN_FOR_BACKUP_INTENT, NULL, &h);
    if (!NT_SUCCESS(status)) return status;             /* STATUS_OBJECT_NAME_NOT_FOUND included: the callers decide */
    status = NtQueryInformationFile(h, &iosb, &tag, sizeof(tag), FileAttributeTagInformation);
    if (NT_SUCCESS(status) && (tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        status = delete_children(h, depth);
    /* a reparse point (a junction, a symbolic link) is deleted as itself: it was opened with FILE_OPEN_REPARSE_POINT */
    if (NT_SUCCESS(status))
    {
        disp.DeleteFile = TRUE;
        status = NtSetInformationFile(h, &iosb, &disp, sizeof(disp), FileDispositionInformation);
    }
    NtClose(h);
    return status;
}

DWORD appx_delete_tree(const WCHAR *parent, const WCHAR *name)
{
    HANDLE dir;
    NTSTATUS status;

    if (!parent || !valid_component(name)) return ERROR_INVALID_PARAMETER;
    status = open_dos_dir(parent, DELETE | FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &dir);
    if (!NT_SUCCESS(status)) return status == STATUS_OBJECT_NAME_NOT_FOUND || status == STATUS_OBJECT_PATH_NOT_FOUND ? ERROR_SUCCESS : appx_error_from_status(status);
    status = delete_entry(dir, name, wcslen(name), 0);
    NtClose(dir);
    if (status == STATUS_OBJECT_NAME_NOT_FOUND) return ERROR_SUCCESS;
    return NT_SUCCESS(status) ? ERROR_SUCCESS : appx_error_from_status(status);
}

DWORD appx_staging_clean(const struct appx_env *env)
{
    HANDLE dir;
    NTSTATUS status;

    if (!env || !env->staging) return ERROR_INVALID_PARAMETER;
    status = open_dos_dir(env->staging, DELETE | FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &dir);
    if (!NT_SUCCESS(status)) return status == STATUS_OBJECT_NAME_NOT_FOUND ? ERROR_SUCCESS : appx_error_from_status(status);
    status = delete_children(dir, 0);
    NtClose(dir);
    return NT_SUCCESS(status) ? ERROR_SUCCESS : appx_error_from_status(status);
}

/* ---- the writer ---- */

static void guid_dir_name(const GUID *id, WCHAR *name)
{
    _snwprintf(name, 48, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}.dir", id->Data1, id->Data2, id->Data3, id->Data4[0],
               id->Data4[1], id->Data4[2], id->Data4[3], id->Data4[4], id->Data4[5], id->Data4[6], id->Data4[7]);
    name[47] = 0;
}

/* STAGING must be a path directly below ROOT: ROOT, a backslash, one component */
static BOOL staging_below_root(const WCHAR *root, const WCHAR *staging)
{
    size_t rl = wcslen(root), sl = wcslen(staging);

    while (rl > 3 && root[rl - 1] == L'\\') rl--;
    if (sl <= rl + 1 || _wcsnicmp(root, staging, rl) || staging[rl] != L'\\') return FALSE;
    return valid_component(staging + rl + 1);
}

static BOOL is_footprint_skipped(const struct appxrec_file *file)
{
    return file->kind == APPXW_KIND_FOOTPRINT && file->path_len == (sizeof(CONTENT_TYPES) / sizeof(WCHAR)) - 1 &&
           !_wcsicmp(file->path, CONTENT_TYPES);
}

static void close_handle(HANDLE *h)
{
    if (*h) { NtClose(*h); *h = NULL; }
}

static void free_writer(struct appx_writer *w)
{
    close_handle(&w->file);
    close_handle(&w->dir);
    close_handle(&w->staging);
    close_handle(&w->root);
    if (w->dir_sd) LocalFree(w->dir_sd);
    if (w->owner_sd) LocalFree(w->owner_sd);
    HeapFree(GetProcessHeap(), 0, w);
}

/* PATH's first segment is microsoft.system.package.metadata (any case): the directory belongs to the system, the
 * package may put nothing into it */
static BOOL is_metadata_path(const WCHAR *path, DWORD len)
{
    const DWORD units = (sizeof(METADATA_NAME) / sizeof(WCHAR)) - 1;

    return len >= units && (len == units || path[units] == L'\\') && !_wcsnicmp(path, METADATA_NAME, units);
}

static DWORD table_check(const struct appxrec_table *table)
{
    struct appxpkg_path *paths;
    DWORD i, status;

    if (!table || (table->count && !table->files) || table->count > APPXW_MAX_FILES) return ERROR_INSTALL_INVALID_PACKAGE;
    if (!table->count) return ERROR_INSTALL_INVALID_PACKAGE;
    paths = HeapAlloc(GetProcessHeap(), 0, sizeof(*paths) * table->count);
    if (!paths) return ERROR_OUTOFMEMORY;
    for (i = 0; i < table->count; i++)
    {
        const struct appxrec_file *f = &table->files[i];

        if (!f->path || f->size > APPXW_MAX_FILE_SIZE || (f->kind != APPXW_KIND_PAYLOAD && f->kind != APPXW_KIND_FOOTPRINT) ||
            appxpkg_check_path(f->path, f->path_len) != APPXPKG_OK ||
            /* the name the writer itself puts into the package directory, as a file or as a directory of a file */
            is_metadata_path(f->path, f->path_len))
        {
            HeapFree(GetProcessHeap(), 0, paths);
            return ERROR_INSTALL_INVALID_PACKAGE;
        }
        paths[i].path = f->path;
        paths[i].len = f->path_len;
    }
    status = appxpkg_check_unique(paths, table->count, NULL, NULL);
    HeapFree(GetProcessHeap(), 0, paths);
    return status == APPXPKG_OK ? ERROR_SUCCESS : ERROR_INSTALL_INVALID_PACKAGE;
}

DWORD appx_writer_begin(const struct appx_env *env, const GUID *operation, const WCHAR *full_name,
                        const struct appxrec_table *table, struct appx_writer **out)
{
    struct appx_writer *w;
    UNICODE_STRING n;
    NTSTATUS status;
    DWORD error;

    *out = NULL;
    if (!env || !env->root || !env->staging || !operation || !valid_full_name(full_name) || !staging_below_root(env->root, env->staging))
        return ERROR_INVALID_PARAMETER;
    error = table_check(table);
    if (error) return error;
    w = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*w));
    if (!w) return ERROR_OUTOFMEMORY;
    w->table = table;
    wcscpy(w->full_name, full_name);
    guid_dir_name(operation, w->name);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(env->test_administrators ? SDDL_PACKAGE_TEST : SDDL_PACKAGE_DIR, SDDL_REVISION_1, &w->dir_sd, NULL) ||
        !ConvertStringSecurityDescriptorToSecurityDescriptorW(SDDL_OWNER_ONLY, SDDL_REVISION_1, &w->owner_sd, NULL))
    {
        error = GetLastError();
        free_writer(w);
        return error;
    }
    /* the package root and the staging directory: not reparse points */
    status = open_dos_dir(env->root, FILE_LIST_DIRECTORY | FILE_ADD_SUBDIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &w->root);
    if (NT_SUCCESS(status))
        status = open_dos_dir(env->staging, FILE_LIST_DIRECTORY | FILE_ADD_SUBDIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &w->staging);
    if (NT_SUCCESS(status))
    {
        init_name(&n, w->name, wcslen(w->name));
        /* the final owner and DACL, in the create call; FILE_CREATE: a directory that is already there is an error */
        status = open_at(w->staging, &n, DIR_ACCESS, FILE_CREATE, FILE_DIRECTORY_FILE, w->dir_sd, &w->dir);
    }
    if (!NT_SUCCESS(status))
    {
        error = appx_error_from_status(status);
        free_writer(w);
        return error;
    }
    *out = w;
    return ERROR_SUCCESS;
}

const WCHAR *appx_writer_name(const struct appx_writer *w)
{
    return w->name;
}

static BOOL fail(struct appx_writer *w, DWORD error, DWORD *error_code)
{
    w->failed = TRUE;
    close_handle(&w->file);
    if (error_code) *error_code = error;
    return FALSE;
}

/* creates the directories of the file's path below the package directory, then the file itself */
static NTSTATUS create_file(struct appx_writer *w, const struct appxrec_file *f, HANDLE *file)
{
    const WCHAR *p = f->path, *end = f->path + f->path_len;
    HANDLE parent = w->dir, next = NULL;
    NTSTATUS status = STATUS_SUCCESS;
    BOOL own = FALSE;

    for (;;)
    {
        const WCHAR *seg = p;
        UNICODE_STRING n;

        while (p < end && *p != L'\\') p++;
        init_name(&n, seg, p - seg);
        if (p == end)
        {
            /* the file: it must not exist, nothing is followed, nobody else may open it while it is written */
            status = open_at_share(parent, &n, GENERIC_WRITE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, 0, FILE_CREATE,
                                   FILE_NON_DIRECTORY_FILE | FILE_SEQUENTIAL_ONLY, w->owner_sd, &next);
            if (NT_SUCCESS(status)) *file = next;
            break;
        }
        status = open_at(parent, &n, DIR_ACCESS, FILE_OPEN_IF, FILE_DIRECTORY_FILE, w->owner_sd, &next);
        if (!NT_SUCCESS(status)) break;
        if (own) NtClose(parent);
        parent = next;
        own = TRUE;
        p++;
    }
    if (own) NtClose(parent);
    return status;
}

BOOL appx_writer_file_begin(void *context, DWORD index, DWORD *error_code)
{
    struct appx_writer *w = context;
    const struct appxrec_file *f;
    NTSTATUS status;

    if (w->failed || w->committed || w->file || w->skipped) return fail(w, ERROR_INSTALL_FAILED, error_code);
    if (index != w->next || index >= w->table->count) return fail(w, ERROR_INSTALL_FAILED, error_code);
    f = &w->table->files[index];
    w->written = 0;
    if (is_footprint_skipped(f))
    {
        w->skipped = TRUE;
        return TRUE;
    }
    status = create_file(w, f, &w->file);
    if (!NT_SUCCESS(status))
    {
        DWORD error = appx_error_from_status(status);

        /* a name that is in the way (a reparse point, a file where a directory goes, a name taken) is the package's
         * fault, a full disk is the disk's */
        if (status == STATUS_OBJECT_NAME_COLLISION || status == STATUS_NOT_A_DIRECTORY || status == STATUS_REPARSE_POINT_NOT_RESOLVED ||
            status == STATUS_OBJECT_NAME_INVALID)
            error = ERROR_INSTALL_FAILED;
        return fail(w, error, error_code);
    }
    return TRUE;
}

BOOL appx_writer_data(void *context, DWORD index, const BYTE *data, DWORD length, DWORD *error_code)
{
    struct appx_writer *w = context;
    const struct appxrec_file *f;
    IO_STATUS_BLOCK iosb;
    NTSTATUS status;

    if (w->failed || w->committed || index != w->next || index >= w->table->count || (!w->file && !w->skipped))
        return fail(w, ERROR_INSTALL_FAILED, error_code);
    f = &w->table->files[index];
    /* never more than the table says */
    if (length > APPXW_MAX_DATA || (ULONGLONG)length > f->size - w->written) return fail(w, ERROR_INSTALL_FAILED, error_code);
    if (w->file && length)
    {
        status = NtWriteFile(w->file, NULL, NULL, NULL, &iosb, (PVOID)data, length, NULL, NULL);
        if (!NT_SUCCESS(status) || iosb.Information != length) return fail(w, NT_SUCCESS(status) ? ERROR_INSTALL_FAILED : appx_error_from_status(status), error_code);
    }
    w->written += length;
    return TRUE;
}

BOOL appx_writer_file_end(void *context, DWORD index, DWORD *error_code)
{
    struct appx_writer *w = context;
    const struct appxrec_file *f;
    IO_STATUS_BLOCK iosb;
    NTSTATUS status;

    if (w->failed || w->committed || index != w->next || index >= w->table->count || (!w->file && !w->skipped))
        return fail(w, ERROR_INSTALL_FAILED, error_code);
    f = &w->table->files[index];
    if (w->written != f->size) return fail(w, ERROR_INSTALL_FAILED, error_code);
    if (w->file)
    {
        status = NtFlushBuffersFile(w->file, &iosb);
        if (!NT_SUCCESS(status)) return fail(w, appx_error_from_status(status), error_code);
        close_handle(&w->file);
    }
    w->skipped = FALSE;
    w->next++;
    return TRUE;
}

/* closes what the writer holds and leaves what it made (the tests' "crash") */
void appx_writer_abandon(struct appx_writer *w)
{
    if (w) free_writer(w);
}

DWORD appx_writer_commit(struct appx_writer *w)
{
    UNICODE_STRING n;
    HANDLE meta = NULL;
    IO_STATUS_BLOCK iosb;
    FILE_RENAME_INFORMATION *info;
    SIZE_T units = wcslen(w->full_name), size;
    NTSTATUS status;

    if (w->failed || w->committed || w->file || w->skipped || w->next != w->table->count) return ERROR_INSTALL_FAILED;
    /* Windows' own empty folder next to the files (P02) */
    init_name(&n, METADATA_NAME, (sizeof(METADATA_NAME) / sizeof(WCHAR)) - 1);
    status = open_at(w->dir, &n, DIR_ACCESS, FILE_OPEN_IF, FILE_DIRECTORY_FILE, w->owner_sd, &meta);
    if (!NT_SUCCESS(status)) return appx_error_from_status(status);
    NtClose(meta);
    size = FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + units * sizeof(WCHAR);
    info = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
    if (!info) return ERROR_OUTOFMEMORY;
    info->ReplaceIfExists = FALSE;
    info->RootDirectory = w->root;
    info->FileNameLength = (ULONG)(units * sizeof(WCHAR));
    memcpy(info->FileName, w->full_name, units * sizeof(WCHAR));
    status = NtSetInformationFile(w->dir, &iosb, info, (ULONG)size, FileRenameInformation);
    HeapFree(GetProcessHeap(), 0, info);
    if (status == STATUS_OBJECT_NAME_COLLISION) return ERROR_ALREADY_EXISTS;
    if (!NT_SUCCESS(status)) return appx_error_from_status(status);
    w->committed = TRUE;
    return ERROR_SUCCESS;
}

void appx_writer_abort(struct appx_writer *w)
{
    if (!w) return;
    if (!w->committed && w->dir)
    {
        /* what the writer made, and only that: the staging directory's own child, by name */
        close_handle(&w->file);
        close_handle(&w->dir);
        if (w->staging) delete_entry(w->staging, w->name, wcslen(w->name), 0);
    }
    free_writer(w);
}

/* ---- what removal needs of the same handles ---- */

BOOL appx_valid_name(const WCHAR *name)
{
    return valid_full_name(name);
}

/* Renames <root>\FULL_NAME to <staging>\{ID}.del in one call that replaces nothing. The directory is opened by handle
 * below the root's handle, as a directory that is not a reparse point; a running image below it may stop the rename on
 * some file systems (NTFS refuses a directory rename with an open file below it; the caller then deletes in place) and
 * always stops a delete. ERROR_FILE_NOT_FOUND: no such package directory; any other error: it stays where
 * it is and the caller deletes in place. */
DWORD appx_dir_retire(const struct appx_env *env, const WCHAR *full_name, const GUID *id, WCHAR name_out[48])
{
    UNICODE_STRING n;
    HANDLE root = NULL, staging = NULL, dir = NULL;
    IO_STATUS_BLOCK iosb;
    FILE_RENAME_INFORMATION *info;
    WCHAR del[48];
    SIZE_T units, size;
    NTSTATUS status;
    DWORD error;

    if (!env || !env->root || !env->staging || !id || !valid_full_name(full_name) || !staging_below_root(env->root, env->staging))
        return ERROR_INVALID_PARAMETER;
    guid_dir_name(id, del);
    wcscpy(del + 38, L".del");              /* "{guid}" is 38 units */
    status = open_dos_dir(env->root, FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &root);
    if (NT_SUCCESS(status))
        status = open_dos_dir(env->staging, FILE_LIST_DIRECTORY | FILE_ADD_SUBDIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &staging);
    if (NT_SUCCESS(status))
    {
        init_name(&n, full_name, wcslen(full_name));
        status = open_at(root, &n, DELETE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN, FILE_DIRECTORY_FILE | FILE_OPEN_FOR_BACKUP_INTENT, NULL, &dir);
    }
    if (status == STATUS_OBJECT_NAME_NOT_FOUND) error = ERROR_FILE_NOT_FOUND;
    else if (!NT_SUCCESS(status)) error = appx_error_from_status(status);
    else
    {
        units = wcslen(del);
        size = FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + units * sizeof(WCHAR);
        info = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
        if (!info) error = ERROR_OUTOFMEMORY;
        else
        {
            info->ReplaceIfExists = FALSE;
            info->RootDirectory = staging;
            info->FileNameLength = (ULONG)(units * sizeof(WCHAR));
            memcpy(info->FileName, del, units * sizeof(WCHAR));
            status = NtSetInformationFile(dir, &iosb, info, (ULONG)size, FileRenameInformation);
            HeapFree(GetProcessHeap(), 0, info);
            error = NT_SUCCESS(status) ? ERROR_SUCCESS : appx_error_from_status(status);
            if (NT_SUCCESS(status) && name_out) wcscpy(name_out, del);
        }
    }
    close_handle(&dir);
    close_handle(&staging);
    close_handle(&root);
    return error;
}
