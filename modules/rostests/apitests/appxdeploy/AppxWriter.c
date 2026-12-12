/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The writer of the deployment service: DESIGN 2.2 step 6-8 and 2.3.1 (rows D7, S1 of the design, the
 *              package directory's owner and DACL, reparse points, hostile names)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The writer is called here the way the service calls it: with a table (the worker's, here made by the test) and the
 * records' bytes in order. The test runs as an administrator and gives the writer an environment of its own (a
 * directory below %TEMP%), with test_administrators: the package directory gives the administrators full control instead of
 * read so that this administrator can write into it and delete it. Owner, protection and inheritance are the service's.
 */

#include <apitest.h>
#include <winioctl.h>
#include <sddl.h>
#include <aclapi.h>
#include "appxdeploy.h"

#define FULL_NAME   L"Orm5.WriterTest_1.0.0.0_x64__0123456789abc"

static WCHAR g_base[MAX_PATH], g_root[MAX_PATH], g_staging[MAX_PATH], g_outside[MAX_PATH];
static struct appx_env g_env;
static int g_guid_n;

static GUID next_guid(void)
{
    GUID g;

    memset(&g, 0, sizeof(g));
    g.Data1 = GetCurrentProcessId();
    g.Data2 = (WORD)(++g_guid_n);
    return g;
}

static void enable_privilege(const WCHAR *name)
{
    HANDLE token;
    TOKEN_PRIVILEGES tp;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token)) return;
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, name, &tp.Privileges[0].Luid)) AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL);
    CloseHandle(token);
}

static void make_dir(const WCHAR *path)
{
    BOOL r = CreateDirectoryW(path, NULL);

    ok(r || GetLastError() == ERROR_ALREADY_EXISTS, "CreateDirectory(%ls): %lu\n", path, GetLastError());
}

static BOOL setup(void)
{
    WCHAR temp[MAX_PATH];

    enable_privilege(L"SeRestorePrivilege");
    enable_privilege(L"SeTakeOwnershipPrivilege");
    GetTempPathW(MAX_PATH, temp);
    _snwprintf(g_base, MAX_PATH, L"%lsappxdeploy-%lu", temp, GetCurrentProcessId());
    _snwprintf(g_root, MAX_PATH, L"%ls\\root", g_base);
    _snwprintf(g_staging, MAX_PATH, L"%ls\\.nitro-staging", g_root);
    _snwprintf(g_outside, MAX_PATH, L"%ls\\outside", g_base);
    make_dir(g_base);
    make_dir(g_root);
    make_dir(g_staging);
    make_dir(g_outside);
    g_env.root = g_root;
    g_env.staging = g_staging;
    g_env.store = NULL;
    g_env.test_administrators = TRUE;
    return GetFileAttributesW(g_staging) != INVALID_FILE_ATTRIBUTES;
}

static void cleanup(void)
{
    WCHAR parent[MAX_PATH];
    const WCHAR *slash;

    if (!g_base[0]) return;
    slash = wcsrchr(g_base, L'\\');
    if (!slash) return;
    wcsncpy(parent, g_base, slash - g_base);
    parent[slash - g_base] = 0;
    appx_delete_tree(parent, slash + 1);
}

/* the number of entries in a directory (not "." and "..") */
static int count_entries(const WCHAR *dir)
{
    WCHAR pattern[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int n = 0;

    _snwprintf(pattern, MAX_PATH, L"%ls\\*", dir);
    h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    do
    {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) n++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}

static BOOL exists(const WCHAR *dir, const WCHAR *rel)
{
    WCHAR p[MAX_PATH * 2];

    _snwprintf(p, _countof(p), L"%ls\\%ls", dir, rel);
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

/* ---- a table and its bytes ---- */

#define MAX_FILES 16
struct spec
{
    const WCHAR *path;
    DWORD kind;
    ULONGLONG size;
};

static struct appxrec_file g_files[MAX_FILES];
static struct appxrec_table g_table;

static void make_table(const struct spec *specs, DWORD count)
{
    DWORD i;

    memset(g_files, 0, sizeof(g_files));
    for (i = 0; i < count; i++)
    {
        g_files[i].kind = specs[i].kind;
        g_files[i].size = specs[i].size;
        g_files[i].path = (WCHAR *)specs[i].path;
        g_files[i].path_len = (DWORD)wcslen(specs[i].path);
        g_table.total += specs[i].size;
    }
    g_table.files = g_files;
    g_table.count = count;
}

/* byte K of file I */
static BYTE pattern(DWORD i, ULONGLONG k)
{
    return (BYTE)(i * 31 + k * 7 + (k >> 8));
}

static BOOL write_file(struct appx_writer *w, DWORD i, ULONGLONG size)
{
    BYTE buf[APPXW_MAX_DATA];
    ULONGLONG done = 0;
    DWORD error = 0, n, k;

    if (!appx_writer_file_begin(w, i, &error)) return FALSE;
    while (done < size)
    {
        n = size - done > sizeof(buf) ? (DWORD)sizeof(buf) : (DWORD)(size - done);
        for (k = 0; k < n; k++) buf[k] = pattern(i, done + k);
        if (!appx_writer_data(w, i, buf, n, &error)) return FALSE;
        done += n;
    }
    return appx_writer_file_end(w, i, &error);
}

static BOOL content_ok(const WCHAR *dir, const WCHAR *rel, DWORD i, ULONGLONG size)
{
    WCHAR p[MAX_PATH * 2];
    HANDLE h;
    BYTE buf[4096];
    ULONGLONG done = 0;
    DWORD got, k;

    _snwprintf(p, _countof(p), L"%ls\\%ls", dir, rel);
    h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    while (ReadFile(h, buf, sizeof(buf), &got, NULL) && got)
    {
        for (k = 0; k < got; k++)
            if (buf[k] != pattern(i, done + k)) { CloseHandle(h); return FALSE; }
        done += got;
    }
    CloseHandle(h);
    return done == size;
}

/* ---- the security of what was made ---- */

static BOOL has_ace(PACL acl, PCWSTR sid_text, ACCESS_MASK mask_min, ACCESS_MASK mask_forbidden)
{
    PSID sid;
    ACL_SIZE_INFORMATION info;
    DWORD i;
    BOOL found = FALSE;

    if (!ConvertStringSidToSidW(sid_text, &sid)) return FALSE;
    GetAclInformation(acl, &info, sizeof(info), AclSizeInformation);
    for (i = 0; i < info.AceCount; i++)
    {
        ACCESS_ALLOWED_ACE *ace;

        if (!GetAce(acl, i, (PVOID *)&ace) || ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) continue;
        if (!EqualSid((PSID)&ace->SidStart, sid)) continue;
        if ((ace->Mask & mask_min) == mask_min && !(ace->Mask & mask_forbidden)) found = TRUE;
    }
    LocalFree(sid);
    return found;
}

#define WRITE_RIGHTS (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES | DELETE | WRITE_DAC | WRITE_OWNER)

static void check_security(const WCHAR *path, BOOL directory, const char *what)
{
    PSECURITY_DESCRIPTOR sd;
    PSID owner;
    PACL dacl;
    DWORD error;
    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD revision;
    LPWSTR owner_text = NULL;

    error = GetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, NULL, &dacl, NULL, &sd);
    ok(error == ERROR_SUCCESS, "%s: GetNamedSecurityInfo %lu\n", what, error);
    if (error) return;
    ConvertSidToStringSidW(owner, &owner_text);
    ok(owner_text && !wcscmp(owner_text, L"S-1-5-18"), "%s: owner is %ls, not SYSTEM\n", what, owner_text ? owner_text : L"?");
    if (owner_text) LocalFree(owner_text);
    ok(dacl != NULL, "%s: no DACL\n", what);
    if (dacl)
    {
        GetSecurityDescriptorControl(sd, &control, &revision);
        if (directory && !strcmp(what, "package directory")) ok(control & SE_DACL_PROTECTED, "%s: the DACL is not protected\n", what);
        ok(has_ace(dacl, L"S-1-5-18", FILE_ALL_ACCESS, 0), "%s: SYSTEM has no full control\n", what);
        ok(has_ace(dacl, L"S-1-5-32-544", FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, 0), "%s: Administrators cannot read and execute\n", what);
        ok(has_ace(dacl, L"S-1-5-32-545", FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, WRITE_RIGHTS), "%s: Users: no read and execute, or a write right\n", what);
        ok(has_ace(dacl, L"S-1-15-2-1", FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, WRITE_RIGHTS), "%s: ALL APPLICATION PACKAGES: no read and execute, or a write right\n", what);
        ok(!has_ace(dacl, L"S-1-1-0", 1, 0), "%s: Everyone has an entry\n", what);
    }
    LocalFree(sd);
}

/* ---- a junction, made the way mklink /j does ---- */

typedef struct
{
    DWORD ReparseTag;
    WORD ReparseDataLength;
    WORD Reserved;
    WORD SubstituteNameOffset, SubstituteNameLength, PrintNameOffset, PrintNameLength;
    WCHAR PathBuffer[1];
} MOUNT_POINT_BUFFER;

static BOOL make_junction(const WCHAR *link, const WCHAR *target)
{
    BYTE buf[2048];
    MOUNT_POINT_BUFFER *r = (MOUNT_POINT_BUFFER *)buf;
    WCHAR sub[MAX_PATH + 8];
    HANDLE h;
    DWORD got;
    WORD sublen;
    BOOL ok_;

    if (!CreateDirectoryW(link, NULL)) return FALSE;
    _snwprintf(sub, _countof(sub), L"\\??\\%ls", target);
    sublen = (WORD)(wcslen(sub) * sizeof(WCHAR));
    memset(buf, 0, sizeof(buf));
    r->ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
    r->SubstituteNameOffset = 0;
    r->SubstituteNameLength = sublen;
    r->PrintNameOffset = sublen + sizeof(WCHAR);
    r->PrintNameLength = 0;
    memcpy(r->PathBuffer, sub, sublen);
    r->ReparseDataLength = (WORD)(8 + sublen + 2 * sizeof(WCHAR));
    h = CreateFileW(link, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) { RemoveDirectoryW(link); return FALSE; }
    ok_ = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buf, FIELD_OFFSET(MOUNT_POINT_BUFFER, PathBuffer) + sublen + 2 * sizeof(WCHAR), NULL, 0, &got, NULL);
    CloseHandle(h);
    if (!ok_) RemoveDirectoryW(link);
    return ok_;
}

/* ---- the rows ---- */

static void test_basic(void)
{
    static const struct spec specs[] =
    {
        { L"AppxManifest.xml", APPXW_KIND_PAYLOAD, 100 },
        { L"data\\sub\\a.bin", APPXW_KIND_PAYLOAD, 150000 },
        { L"data\\sub\\empty.txt", APPXW_KIND_PAYLOAD, 0 },
        { L"[Content_Types].xml", APPXW_KIND_FOOTPRINT, 10 },
        { L"AppxBlockMap.xml", APPXW_KIND_FOOTPRINT, 20 },
        { L"AppxMetadata\\CodeIntegrity.cat", APPXW_KIND_FOOTPRINT, 5 },
    };
    struct appx_writer *w = NULL;
    GUID id = next_guid();
    WCHAR dir[MAX_PATH], p[MAX_PATH * 2];
    DWORD error, i;

    make_table(specs, _countof(specs));
    error = appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(error == ERROR_SUCCESS, "basic: begin %lu\n", error);
    if (error) return;
    ok(count_entries(g_staging) == 1, "basic: the staging directory holds %d entries after begin, expected 1\n", count_entries(g_staging));
    for (i = 0; i < _countof(specs); i++)
        ok(write_file(w, i, specs[i].size), "basic: writing file %lu failed\n", i);
    error = appx_writer_commit(w);
    ok(error == ERROR_SUCCESS, "basic: commit %lu\n", error);
    appx_writer_abort(w);   /* after a commit this only frees */
    _snwprintf(dir, MAX_PATH, L"%ls\\%ls", g_root, FULL_NAME);
    ok(content_ok(dir, L"AppxManifest.xml", 0, 100), "basic: AppxManifest.xml differs\n");
    ok(content_ok(dir, L"data\\sub\\a.bin", 1, 150000), "basic: data\\sub\\a.bin differs\n");
    ok(content_ok(dir, L"data\\sub\\empty.txt", 2, 0), "basic: the empty file differs\n");
    ok(!exists(dir, L"[Content_Types].xml"), "basic: [Content_Types].xml was written\n");
    ok(exists(dir, L"AppxBlockMap.xml"), "basic: AppxBlockMap.xml is missing\n");
    ok(exists(dir, L"AppxMetadata\\CodeIntegrity.cat"), "basic: CodeIntegrity.cat is missing\n");
    _snwprintf(p, _countof(p), L"%ls\\microsoft.system.package.metadata", dir);
    ok((GetFileAttributesW(p) & FILE_ATTRIBUTE_DIRECTORY) && count_entries(p) == 0, "basic: no empty microsoft.system.package.metadata directory\n");
    ok(count_entries(g_staging) == 0, "basic: the staging directory holds %d entries after the commit\n", count_entries(g_staging));
    check_security(dir, TRUE, "package directory");
    _snwprintf(p, _countof(p), L"%ls\\data", dir);
    check_security(p, TRUE, "package subdirectory");
    _snwprintf(p, _countof(p), L"%ls\\data\\sub\\a.bin", dir);
    check_security(p, FALSE, "package file");
    /* the same package full name again: refused, nothing changes (a second writer, the same table) */
    id = next_guid();
    error = appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(error == ERROR_SUCCESS, "collision: begin %lu\n", error);
    if (!error)
    {
        for (i = 0; i < _countof(specs); i++) write_file(w, i, specs[i].size);
        error = appx_writer_commit(w);
        ok(error == ERROR_ALREADY_EXISTS, "collision: commit gave %lu, expected ERROR_ALREADY_EXISTS\n", error);
        appx_writer_abort(w);
        ok(count_entries(g_staging) == 0, "collision: the staging directory holds %d entries after abort\n", count_entries(g_staging));
        ok(content_ok(dir, L"data\\sub\\a.bin", 1, 150000), "collision: the installed package changed\n");
    }
    appx_delete_tree(g_root, FULL_NAME);
}

static void test_order_and_sizes(void)
{
    static const struct spec specs[] =
    {
        { L"a.txt", APPXW_KIND_PAYLOAD, 10 },
        { L"b.txt", APPXW_KIND_PAYLOAD, 10 },
    };
    BYTE data[64] = { 0 };
    struct appx_writer *w;
    GUID id;
    DWORD error, e2;

    make_table(specs, _countof(specs));

    /* a file out of order */
    id = next_guid();
    error = appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(error == ERROR_SUCCESS, "order: begin %lu\n", error);
    if (!error)
    {
        ok(!appx_writer_file_begin(w, 1, &e2) && e2 == ERROR_INSTALL_FAILED, "order: file 1 first was accepted (%lu)\n", e2);
        ok(!appx_writer_file_begin(w, 0, &e2), "order: a failed writer took another file\n");
        appx_writer_abort(w);
        ok(count_entries(g_staging) == 0, "order: staging holds %d after abort\n", count_entries(g_staging));
    }
    /* D7: more data than the table's size */
    id = next_guid();
    appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(appx_writer_file_begin(w, 0, &e2), "D7: file_begin\n");
    ok(appx_writer_data(w, 0, data, 8, &e2), "D7: 8 of 10 bytes\n");
    ok(!appx_writer_data(w, 0, data, 3, &e2) && e2 == ERROR_INSTALL_FAILED, "D7: 11 of 10 bytes were accepted (%lu)\n", e2);
    ok(!appx_writer_data(w, 0, data, 1, &e2), "D7: a failed writer took more data\n");
    appx_writer_abort(w);
    ok(count_entries(g_staging) == 0, "D7: staging holds %d after abort\n", count_entries(g_staging));
    /* fewer bytes than the table's size */
    id = next_guid();
    appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    appx_writer_file_begin(w, 0, &e2);
    appx_writer_data(w, 0, data, 9, &e2);
    ok(!appx_writer_file_end(w, 0, &e2) && e2 == ERROR_INSTALL_FAILED, "short: 9 of 10 bytes were accepted at the end (%lu)\n", e2);
    appx_writer_abort(w);
    ok(count_entries(g_staging) == 0, "short: staging holds %d after abort\n", count_entries(g_staging));
    /* data of another index, data before file_begin, a record of 64 KB + 1 */
    id = next_guid();
    appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(!appx_writer_data(w, 0, data, 1, &e2), "data before file_begin was accepted\n");
    appx_writer_abort(w);
    /* commit before every file was written, and after a failure */
    id = next_guid();
    appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(write_file(w, 0, 10), "commit-early: file 0\n");
    error = appx_writer_commit(w);
    ok(error == ERROR_INSTALL_FAILED, "commit with a file missing gave %lu\n", error);
    ok(!exists(g_root, FULL_NAME), "a package directory exists after a refused commit\n");
    appx_writer_abort(w);
    ok(count_entries(g_staging) == 0, "commit-early: staging holds %d after abort\n", count_entries(g_staging));
    /* abort in the middle of a file */
    id = next_guid();
    appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    appx_writer_file_begin(w, 0, &e2);
    appx_writer_data(w, 0, data, 4, &e2);
    appx_writer_abort(w);
    ok(count_entries(g_staging) == 0, "abort in a file: staging holds %d\n", count_entries(g_staging));
}

static void test_hostile_tables(void)
{
    static const WCHAR *bad[] =
    {
        L"..\\x.txt", L"a\\..\\x.txt", L"\\x.txt", L"C:\\x.txt", L"a:b", L"a\\b:s", L"CON", L"nul.txt", L"a\\com1.dat", L"a.", L"a ", L"a\\\\b",
        L"a\\", L"", L"x?", L"x*y", L"x|y", L"x\"y", L"x<y", L"microsoft.system.package.metadata", L"Microsoft.System.Package.Metadata",
        L"microsoft.system.package.metadata\\x.dat", L"MICROSOFT.SYSTEM.PACKAGE.METADATA\\a\\b.dll",
    };
    static const WCHAR *bad_names[] = { L"", L"..", L".", L".hidden", L"a\\b", L"a/b", L"a b", L"x:y", L"Orm5.Test_1.0.0.0_x64__0123456789abc\\" };
    struct spec s[2];
    struct appx_writer *w = NULL;
    GUID id;
    WCHAR big[3000];
    DWORD error, i;

    for (i = 0; i < _countof(bad); i++)
    {
        s[0].path = bad[i]; s[0].kind = APPXW_KIND_PAYLOAD; s[0].size = 1;
        make_table(s, 1);
        id = next_guid();
        error = appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
        ok(error == ERROR_INSTALL_INVALID_PACKAGE, "hostile table: name \"%ls\" gave %lu, expected ERROR_INSTALL_INVALID_PACKAGE\n", bad[i], error);
        if (!error) appx_writer_abort(w);
    }
    /* a path of 2049 units, a segment of 256 */
    for (i = 0; i < 2049; i++) big[i] = L'a' + (i % 3 == 2 ? 0 : 0), big[i] = (i % 200 == 199) ? L'\\' : L'a';
    big[2049] = 0;
    s[0].path = big; s[0].kind = APPXW_KIND_PAYLOAD; s[0].size = 1;
    make_table(s, 1);
    id = next_guid();
    error = appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(error == ERROR_INSTALL_INVALID_PACKAGE, "hostile table: a path of 2049 units gave %lu\n", error);
    if (!error) appx_writer_abort(w);
    /* duplicates without case, file and directory with one name, kind and size out of range */
    s[0].path = L"a.txt"; s[0].kind = APPXW_KIND_PAYLOAD; s[0].size = 1;
    s[1].path = L"A.TXT"; s[1].kind = APPXW_KIND_PAYLOAD; s[1].size = 1;
    make_table(s, 2);
    id = next_guid();
    error = appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(error == ERROR_INSTALL_INVALID_PACKAGE, "hostile table: a duplicate without case gave %lu\n", error);
    if (!error) appx_writer_abort(w);
    s[0].path = L"a"; s[1].path = L"a\\b";
    make_table(s, 2);
    id = next_guid();
    error = appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(error == ERROR_INSTALL_INVALID_PACKAGE, "hostile table: a file that is a directory too gave %lu\n", error);
    if (!error) appx_writer_abort(w);
    s[0].path = L"a.txt"; s[0].kind = 7;
    make_table(s, 1);
    id = next_guid();
    error = appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(error == ERROR_INSTALL_INVALID_PACKAGE, "hostile table: a kind of 7 gave %lu\n", error);
    if (!error) appx_writer_abort(w);
    s[0].kind = APPXW_KIND_PAYLOAD; s[0].size = APPXW_MAX_FILE_SIZE + 1;
    make_table(s, 1);
    id = next_guid();
    error = appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(error == ERROR_INSTALL_INVALID_PACKAGE, "hostile table: a size above 2^40 gave %lu\n", error);
    if (!error) appx_writer_abort(w);
    g_table.count = 0;
    id = next_guid();
    error = appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(error == ERROR_INSTALL_INVALID_PACKAGE, "hostile table: an empty table gave %lu\n", error);
    if (!error) appx_writer_abort(w);
    /* full names that are not one file name */
    s[0].path = L"a.txt"; s[0].size = 1;
    make_table(s, 1);
    for (i = 0; i < _countof(bad_names); i++)
    {
        id = next_guid();
        error = appx_writer_begin(&g_env, &id, bad_names[i], &g_table, &w);
        ok(error == ERROR_INVALID_PARAMETER, "full name \"%ls\" gave %lu, expected ERROR_INVALID_PARAMETER\n", bad_names[i], error);
        if (!error) appx_writer_abort(w);
    }
    /* a staging directory that is not a child of the root */
    {
        struct appx_env e = g_env;
        e.staging = g_outside;
        make_table(s, 1);
        id = next_guid();
        error = appx_writer_begin(&e, &id, FULL_NAME, &g_table, &w);
        ok(error == ERROR_INVALID_PARAMETER, "a staging directory outside the root gave %lu\n", error);
        if (!error) appx_writer_abort(w);
        ok(count_entries(g_outside) == 0, "something was created in the outside directory\n");
    }
    ok(count_entries(g_staging) == 0, "hostile tables left %d entries in staging\n", count_entries(g_staging));
}

/* S1: a junction (and a directory where a file goes, and a file where a directory goes) in the way */
static void test_reparse_points(void)
{
    static const struct spec specs[] =
    {
        { L"data\\x.txt", APPXW_KIND_PAYLOAD, 4 },
        { L"top.txt", APPXW_KIND_PAYLOAD, 4 },
    };
    struct appx_writer *w;
    GUID id;
    WCHAR link[MAX_PATH * 2], outfile[MAX_PATH * 2];
    DWORD error, e2;
    BYTE data[4] = { 1, 2, 3, 4 };

    make_table(specs, _countof(specs));
    /* the directory "data" is a junction to the outside directory */
    id = next_guid();
    error = appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(error == ERROR_SUCCESS, "junction: begin %lu\n", error);
    if (error) return;
    _snwprintf(link, _countof(link), L"%ls\\%ls\\data", g_staging, appx_writer_name(w));
    if (!make_junction(link, g_outside))
    {
        skip("junction: this file system makes no junctions (%lu)\n", GetLastError());
        appx_writer_abort(w);
        return;
    }
    ok(!appx_writer_file_begin(w, 0, &e2), "junction: a file below a junction was created\n");
    _snwprintf(outfile, _countof(outfile), L"%ls\\x.txt", g_outside);
    ok(GetFileAttributesW(outfile) == INVALID_FILE_ATTRIBUTES, "junction: a file was written through the junction\n");
    ok(count_entries(g_outside) == 0, "junction: the outside directory holds %d entries\n", count_entries(g_outside));
    ok(e2 == ERROR_INSTALL_FAILED, "junction: error %lu, expected ERROR_INSTALL_FAILED\n", e2);
    ok(!appx_writer_data(w, 0, data, 4, &e2), "junction: data was taken after the failure\n");
    appx_writer_abort(w);
    ok(count_entries(g_staging) == 0, "junction: staging holds %d entries after abort\n", count_entries(g_staging));
    ok(GetFileAttributesW(g_outside) != INVALID_FILE_ATTRIBUTES, "junction: abort deleted the junction's target directory\n");
    ok(count_entries(g_outside) == 0, "junction: abort changed the outside directory\n");

    /* a junction the abort has to delete, with content on the other side: that content must stay */
    _snwprintf(outfile, _countof(outfile), L"%ls\\keep.txt", g_outside);
    {
        HANDLE h = CreateFileW(outfile, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        ok(h != INVALID_HANDLE_VALUE, "keep.txt: %lu\n", GetLastError());
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    id = next_guid();
    error = appx_writer_begin(&g_env, &id, FULL_NAME, &g_table, &w);
    ok(error == ERROR_SUCCESS, "junction 2: begin %lu\n", error);
    if (!error)
    {
        _snwprintf(link, _countof(link), L"%ls\\%ls\\data", g_staging, appx_writer_name(w));
        if (make_junction(link, g_outside))
        {
            write_file(w, 1 - 1, 4);        /* fails: below the junction */
            appx_writer_abort(w);
            ok(GetFileAttributesW(outfile) != INVALID_FILE_ATTRIBUTES, "junction 2: abort followed the junction and deleted keep.txt\n");
            ok(count_entries(g_staging) == 0, "junction 2: staging holds %d entries\n", count_entries(g_staging));
        }
        else appx_writer_abort(w);
    }
    DeleteFileW(outfile);
    /* appx_delete_tree on a tree with a junction in it */
    {
        WCHAR t[MAX_PATH * 2];
        HANDLE h;

        _snwprintf(outfile, _countof(outfile), L"%ls\\keep2.txt", g_outside);
        h = CreateFileW(outfile, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        _snwprintf(t, _countof(t), L"%ls\\tree", g_root);
        make_dir(t);
        _snwprintf(link, _countof(link), L"%ls\\tree\\j", g_root);
        if (make_junction(link, g_outside))
        {
            error = appx_delete_tree(g_root, L"tree");
            ok(error == ERROR_SUCCESS, "delete_tree with a junction: %lu\n", error);
            ok(GetFileAttributesW(t) == INVALID_FILE_ATTRIBUTES, "delete_tree: the tree is still there\n");
            ok(GetFileAttributesW(outfile) != INVALID_FILE_ATTRIBUTES, "delete_tree followed the junction and deleted keep2.txt\n");
        }
        else
            appx_delete_tree(g_root, L"tree");
        DeleteFileW(outfile);
    }
}

static void test_delete(void)
{
    WCHAR p[MAX_PATH * 2];
    HANDLE h;
    DWORD error, i;
    static const WCHAR *bad[] = { L"", L".", L"..", L"a\\b", L"a/b", L"x:y" };

    _snwprintf(p, _countof(p), L"%ls\\t1", g_root);
    make_dir(p);
    _snwprintf(p, _countof(p), L"%ls\\t1\\a", g_root);
    make_dir(p);
    _snwprintf(p, _countof(p), L"%ls\\t1\\a\\b", g_root);
    make_dir(p);
    _snwprintf(p, _countof(p), L"%ls\\t1\\a\\b\\f.txt", g_root);
    h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    error = appx_delete_tree(g_root, L"t1");
    ok(error == ERROR_SUCCESS, "delete_tree: %lu\n", error);
    _snwprintf(p, _countof(p), L"%ls\\t1", g_root);
    ok(GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES, "delete_tree: the tree is still there\n");
    ok(appx_delete_tree(g_root, L"not-there") == ERROR_SUCCESS, "delete_tree of a missing name failed\n");
    for (i = 0; i < _countof(bad); i++)
        ok(appx_delete_tree(g_root, bad[i]) == ERROR_INVALID_PARAMETER, "delete_tree accepted the name \"%ls\"\n", bad[i]);
    ok(GetFileAttributesW(g_root) != INVALID_FILE_ATTRIBUTES, "delete_tree deleted the root\n");

    /* the staging directory is emptied and stays */
    _snwprintf(p, _countof(p), L"%ls\\leftover", g_staging);
    make_dir(p);
    _snwprintf(p, _countof(p), L"%ls\\leftover\\f.txt", g_staging);
    h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    _snwprintf(p, _countof(p), L"%ls\\leftover.msix", g_staging);
    h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    error = appx_staging_clean(&g_env);
    ok(error == ERROR_SUCCESS, "staging_clean: %lu\n", error);
    ok(count_entries(g_staging) == 0, "staging_clean left %d entries\n", count_entries(g_staging));
    ok(GetFileAttributesW(g_staging) != INVALID_FILE_ATTRIBUTES, "staging_clean removed the staging directory\n");
}

static void test_status_mapping(void)
{
    ok(appx_error_from_status((LONG)0xC000007F) == ERROR_INSTALL_OUT_OF_DISK_SPACE, "STATUS_DISK_FULL maps to %lu\n", appx_error_from_status((LONG)0xC000007F));
    ok(appx_error_from_status((LONG)0xC0000802) == ERROR_INSTALL_OUT_OF_DISK_SPACE, "STATUS_DISK_QUOTA_EXCEEDED maps to %lu\n", appx_error_from_status((LONG)0xC0000802));
    ok(appx_error_from_status((LONG)0xC0000022) == ERROR_ACCESS_DENIED, "STATUS_ACCESS_DENIED maps to %lu\n", appx_error_from_status((LONG)0xC0000022));
}

START_TEST(AppxWriter)
{
    if (!setup())
    {
        skip("no test directory\n");
        cleanup();
        return;
    }
    test_status_mapping();
    test_basic();
    test_order_and_sizes();
    test_hostile_tables();
    test_reparse_points();
    test_delete();
    cleanup();
}
