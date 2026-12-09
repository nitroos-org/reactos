/*
 * PROJECT:     NitroOS unit tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The path rules of the package reader against a real file system
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The files of a package will be created from names that appxpkg_check_path and appxpkg_check_unique take, below a
 * package directory, relative to a handle of it, never following a reparse point: every file with FILE_CREATE, and
 * every directory with FILE_CREATE the first time the package names it (only then opened). Every row is a set of
 * names the rules take; it is created that way in a directory of its own. The file system may refuse a create (a
 * name it does not take, or one it finds taken: a short (8.3) name, its own case folding): that refuses the package,
 * which is safe, and the row says which create failed. When every create succeeds, every file must be found under
 * its own name with its own content, through the handle and through a Win32 path (so no name is a device), and the
 * directory must hold nothing else (no stream, no other name). Each row is then made again with the directories
 * opened by FILE_OPEN_IF and what lands on the volume is traced: there a short name of a directory made before
 * ("PROGRA~1" for "Program Files") opens that directory, and two names of the package become one directory.
 * The directory is APPXPKG_TEST_DIR (for example the root of a FAT volume), else %TEMP%.
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <apitest.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>
#include <ntstatus.h>
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include "appxpkg.h"

#define MAX_NAMES 4
#define ROW_ENTRIES 64
#define NAME_UNITS (APPXPKG_MAX_PATH + 1)
#define FMT(buf, ...) swprintf(buf, sizeof(buf) / sizeof((buf)[0]), __VA_ARGS__)

struct fs_row
{
    const WCHAR *names[MAX_NAMES];
    const char *what;
};

static WCHAR row_dir[MAX_PATH];

static const char *dump(const WCHAR *s)
{
    static char buf[4][400];
    static int k;
    char *b = buf[k++ & 3];
    DWORD i, o = 0;

    for (i = 0; s[i] && o < sizeof(buf[0]) - 8; i++)
    {
        if (s[i] >= 0x20 && s[i] < 0x7f) b[o++] = (char)s[i];
        else o += sprintf(b + o, "\\u%04x", s[i]);
    }
    if (s[i]) o += sprintf(b + o, "...");
    b[o] = 0;
    return b;
}

static NTSTATUS open_relative(HANDLE root, const WCHAR *name, USHORT len, ACCESS_MASK access, ULONG disposition,
                              ULONG options, HANDLE *out)
{
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING us;
    IO_STATUS_BLOCK io;

    us.Buffer = (PWSTR)name;
    us.Length = us.MaximumLength = len * sizeof(WCHAR);
    InitializeObjectAttributes(&attr, &us, OBJ_CASE_INSENSITIVE, root, NULL);
    return NtCreateFile(out, access | SYNCHRONIZE, &attr, &io, NULL, FILE_ATTRIBUTE_NORMAL,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, disposition,
                        options | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT, NULL, 0);
}

/* The directories this extraction has created, by their upper-case names */
struct made_dirs
{
    WCHAR (*names)[NAME_UNITS];
    DWORD count;
};

/* As stage 1 has to: every directory of NAME is created with FILE_CREATE the first time the package names it and
 * only opened afterwards (a directory found on the volume that this extraction did not create, for example through
 * a short name of another directory, is a collision); then the file, with FILE_CREATE, holding NAME itself.
 * MADE NULL: the directories with FILE_OPEN_IF instead (what the rule prevents; observed, not required). */
static NTSTATUS create_as_deployment(HANDLE root, const WCHAR *name, struct made_dirs *made)
{
    DWORD len = wcslen(name), i, k, j;
    WCHAR folded[NAME_UNITS];
    HANDLE h;
    NTSTATUS status;
    IO_STATUS_BLOCK io;

    for (i = 0; i < len; i++)
    {
        ULONG disposition = FILE_OPEN_IF;

        if (name[i] != '\\') continue;
        if (made)
        {
            for (j = 0; j < i; j++) folded[j] = RtlUpcaseUnicodeChar(name[j]);
            folded[i] = 0;
            for (k = 0; k < made->count && wcscmp(made->names[k], folded); k++) ;
            disposition = k < made->count ? FILE_OPEN : FILE_CREATE;
            if (k == made->count && made->count < ROW_ENTRIES) wcscpy(made->names[made->count++], folded);
        }
        status = open_relative(root, name, (USHORT)i, FILE_LIST_DIRECTORY, disposition, FILE_DIRECTORY_FILE, &h);
        if (!NT_SUCCESS(status)) return status;
        NtClose(h);
    }
    status = open_relative(root, name, (USHORT)len, FILE_WRITE_DATA, FILE_CREATE, FILE_NON_DIRECTORY_FILE, &h);
    if (!NT_SUCCESS(status)) return status;
    status = NtWriteFile(h, NULL, NULL, NULL, &io, (PVOID)name, len * sizeof(WCHAR), NULL, NULL);
    NtClose(h);
    return status;
}

/* the content of NAME (opened relative to ROOT, or by the Win32 path when ROOT is NULL) is NAME */
static BOOL has_own_content(HANDLE root, const WCHAR *name)
{
    WCHAR buf[2100 + MAX_PATH], path[2100 + MAX_PATH];
    DWORD len = wcslen(name), got = 0;
    HANDLE h;
    BOOL ret;

    if (root)
    {
        IO_STATUS_BLOCK io;
        if (!NT_SUCCESS(open_relative(root, name, (USHORT)len, FILE_READ_DATA, FILE_OPEN, FILE_NON_DIRECTORY_FILE, &h)))
            return FALSE;
        ret = NT_SUCCESS(NtReadFile(h, NULL, NULL, NULL, &io, buf, sizeof(buf), NULL, NULL));
        got = (DWORD)io.Information;
        NtClose(h);
    }
    else
    {
        FMT(path,L"\\\\?\\%s\\%s", row_dir, name);
        h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) return FALSE;
        ret = GetFileType(h) == FILE_TYPE_DISK && ReadFile(h, buf, sizeof(buf), &got, NULL);
        CloseHandle(h);
        /* and the short Win32 form where it fits (no \\?\: devices and trailing characters are interpreted) */
        if (ret && wcslen(row_dir) + len + 2 < MAX_PATH)
        {
            WCHAR buf2[MAX_PATH];
            DWORD got2 = 0;

            FMT(path,L"%s\\%s", row_dir, name);
            h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
            if (h == INVALID_HANDLE_VALUE) return FALSE;
            ret = GetFileType(h) == FILE_TYPE_DISK && ReadFile(h, buf2, sizeof(buf2), &got2, NULL) && got2 == got &&
                  !memcmp(buf, buf2, got);
            CloseHandle(h);
        }
    }
    return ret && got == len * sizeof(WCHAR) && !memcmp(buf, name, got);
}

/* every entry below DIR (relative names, '\'-separated, upper case), with the streams of the files */
static void list_tree(const WCHAR *base, const WCHAR *rel, WCHAR (*out)[NAME_UNITS], DWORD *count, DWORD max)
{
    WCHAR pattern[2100 + MAX_PATH], sub[2100 + MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE f;

    FMT(pattern,L"\\\\?\\%s%s%s\\*", base, *rel ? L"\\" : L"", rel);
    if ((f = FindFirstFileW(pattern, &fd)) == INVALID_HANDLE_VALUE) return;
    do
    {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        FMT(sub,L"%s%s%s", rel, *rel ? L"\\" : L"", fd.cFileName);
        if (wcslen(sub) >= NAME_UNITS) sub[NAME_UNITS - 1] = 0;
        if (*count < max) wcscpy(out[(*count)++], sub);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) list_tree(base, sub, out, count, max);
        else
        {
            /* a file has its unnamed stream only */
            WIN32_FIND_STREAM_DATA sd;
            HANDLE s;
            WCHAR full[2100 + MAX_PATH];
            DWORD streams = 0;

            FMT(full,L"\\\\?\\%s\\%s", base, sub);
            if ((s = FindFirstStreamW(full, FindStreamInfoStandard, &sd, 0)) != INVALID_HANDLE_VALUE)
            {
                do streams++; while (FindNextStreamW(s, &sd));
                FindClose(s);
                ok(streams == 1, "%s has %lu streams\n", dump(sub), streams);
            }
        }
    }
    while (FindNextFileW(f, &fd));
    FindClose(f);
}

static void delete_tree(const WCHAR *dir)
{
    WCHAR pattern[2100 + MAX_PATH], sub[2100 + MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE f;

    FMT(pattern,L"\\\\?\\%s\\*", dir);
    if ((f = FindFirstFileW(pattern, &fd)) != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            FMT(sub,L"%s\\%s", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) delete_tree(sub);
            else
            {
                FMT(pattern,L"\\\\?\\%s", sub);
                DeleteFileW(pattern);
            }
        }
        while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    FMT(pattern,L"\\\\?\\%s", dir);
    RemoveDirectoryW(pattern);
}

static void upcase(WCHAR *s)
{
    for (; *s; s++) *s = RtlUpcaseUnicodeChar(*s);
}

static void run_row(const WCHAR *base, DWORD index, const struct fs_row *row)
{
    struct appxpkg_path paths[MAX_NAMES];
    WCHAR (*found)[NAME_UNITS] = malloc(ROW_ENTRIES * sizeof(*found));
    WCHAR (*expected)[NAME_UNITS] = malloc(ROW_ENTRIES * sizeof(*expected));
    DWORD count = 0, n = 0, expected_count = 0, i, j, k, first, second;
    NTSTATUS status[MAX_NAMES];
    struct made_dirs made;
    BOOL all = TRUE;
    HANDLE root;

    for (n = 0; n < MAX_NAMES && row->names[n]; n++)
    {
        paths[n].path = row->names[n];
        paths[n].len = wcslen(row->names[n]);
        ok(appxpkg_check_path(paths[n].path, paths[n].len) == APPXPKG_OK, "row %lu: %s refused by the rules\n", index,
           dump(row->names[n]));
    }
    ok(appxpkg_check_unique(paths, n, &first, &second) == APPXPKG_OK, "row %lu: refused as one name\n", index);

    made.names = malloc(ROW_ENTRIES * sizeof(*made.names));
    made.count = 0;
    FMT(row_dir,L"%s\\appxpkg-fs-%lu-%lu", base, GetCurrentProcessId(), index);
    if (!CreateDirectoryW(row_dir, NULL))
    {
        skip("row %lu: no directory %s (%lu)\n", index, dump(row_dir), GetLastError());
        free(found);
        free(expected);
        free(made.names);
        return;
    }
    root = CreateFileW(row_dir, FILE_LIST_DIRECTORY | FILE_TRAVERSE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(root != INVALID_HANDLE_VALUE, "row %lu: cannot open the directory\n", index);
    for (i = 0; i < n; i++)
    {
        status[i] = create_as_deployment(root, row->names[i], &made);
        if (!NT_SUCCESS(status[i])) all = FALSE;
        trace("row %lu (%s): %s -> 0x%08lx\n", index, row->what, dump(row->names[i]), status[i]);
    }
    if (all)
    {
        /* every file under its own name, by the handle and by Win32 paths */
        for (i = 0; i < n; i++)
        {
            ok(has_own_content(root, row->names[i]), "row %lu: %s does not hold its own content (handle)\n", index,
               dump(row->names[i]));
            ok(has_own_content(NULL, row->names[i]), "row %lu: %s does not hold its own content (Win32 path)\n", index,
               dump(row->names[i]));
        }
        /* nothing else: the entries are the names and their directories, without case */
        for (i = 0; i < n; i++)
        {
            WCHAR prefix[NAME_UNITS];
            DWORD len = wcslen(row->names[i]);

            for (j = 0; j <= len; j++)
            {
                if (j < len && row->names[i][j] != '\\') continue;
                memcpy(prefix, row->names[i], j * sizeof(WCHAR));
                prefix[j] = 0;
                upcase(prefix);
                for (k = 0; k < expected_count && wcscmp(expected[k], prefix); k++) ;
                if (k == expected_count && expected_count < ROW_ENTRIES) wcscpy(expected[expected_count++], prefix);
            }
        }
        list_tree(row_dir, L"", found, &count, ROW_ENTRIES);
        for (i = 0; i < count; i++)
        {
            upcase(found[i]);
            for (k = 0; k < expected_count && wcscmp(expected[k], found[i]); k++) ;
            ok(k < expected_count, "row %lu (%s): %s is in the directory but is no name of the package\n", index,
               row->what, dump(found[i]));
        }
        ok(count == expected_count, "row %lu (%s): %lu entries, %lu expected\n", index, row->what, count, expected_count);
    }
    else trace("row %lu (%s): a create failed: the package would be refused\n", index, row->what);
    if (root != INVALID_HANDLE_VALUE) CloseHandle(root);
    delete_tree(row_dir);

    /* what opening the directories with FILE_OPEN_IF would have done (an observation for the record) */
    if (CreateDirectoryW(row_dir, NULL))
    {
        root = CreateFileW(row_dir, FILE_LIST_DIRECTORY | FILE_TRAVERSE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
        for (i = 0; i < n && root != INVALID_HANDLE_VALUE; i++)
            trace("row %lu with FILE_OPEN_IF: %s -> 0x%08lx\n", index, dump(row->names[i]),
                  create_as_deployment(root, row->names[i], NULL));
        count = 0;
        list_tree(row_dir, L"", found, &count, ROW_ENTRIES);
        for (i = 0; i < count; i++) trace("row %lu with FILE_OPEN_IF: on the volume: %s\n", index, dump(found[i]));
        if (root != INVALID_HANDLE_VALUE) CloseHandle(root);
        delete_tree(row_dir);
    }
    free(found);
    free(expected);
    free(made.names);
}

START_TEST(fsnames)
{
    static WCHAR deep[2100], wide[300];
    static const struct fs_row rows[] =
    {
        /* short (8.3) names: a long name, then a name that is its short alias; the other order; a directory */
        { { L"longfilename.txt", L"LONGFI~1.TXT" }, "short alias after its long name" },
        { { L"LONGFI~1.TXT", L"longfilename.txt" }, "short alias before its long name" },
        { { L"Program Files\\a.exe", L"PROGRA~1\\b.exe" }, "directory reached through its short alias" },
        { { L"Program Files\\a.exe", L"PROGRA~1" }, "file named like a directory's short alias" },
        { { L"a+b,c;d=e[f].txt", L"AB_CD_~1.TXT" }, "characters a short name cannot hold" },
        /* case: the rules fold with the NLS table; the file system with its own */
        { { L"\x03c2", L"\x03c3" }, "final sigma and sigma" },
        { { L"\x0131", L"I", L"\x0130" }, "dotless and dotted i" },
        { { L"\x212a", L"k" }, "Kelvin sign and k" },
        { { L"\x212a\\a", L"k\\b", L"\x0130\\c", L"I\\d" }, "directories folded apart by the rules" },
        { { L"\x01c5", L"\x01c4" }, "title case digraph" },
        { { L"\x00df", L"SS", L"\x1e9e" }, "sharp s" },
        { { L"\xff23\xff2f\xff2e", L"\xff41" }, "full-width CON and a" },
        /* no normalisation: composed and decomposed e acute are two names */
        { { L"\x00e9.txt", L"e\x0301.txt" }, "composed and decomposed" },
        /* not devices for the rules: are they files for Win32? */
        { { L"CLOCK$", L"COM10", L"LPT10.txt", L"CONIN" }, "names close to devices" },
        { { L"CON\x00a0", L"NUL\x3000.txt", L"a\x3002", L"b\x2024" }, "device and dot look-alikes" },
        /* leading spaces and dots, DEL, other characters */
        { { L" a", L".a", L"a\x007f", L"x\\ y\\.z" }, "leading space and dot, DEL" },
        /* names of NTFS metadata files, below the volume's root */
        { { L"$MFT", L"$Extend\\$Quota", L"$I30", L"$Bitmap" }, "NTFS metadata names" },
        { { deep }, "2048 units, segments of 200" },
        { { wide }, "a segment of 255 units of surrogate pairs" },
    };
    WCHAR base[MAX_PATH];
    DWORD i;

    if (!GetEnvironmentVariableW(L"APPXPKG_TEST_DIR", base, MAX_PATH)) GetTempPathW(MAX_PATH, base);
    i = wcslen(base);
    while (i && base[i - 1] == '\\') base[--i] = 0;
    {
        WCHAR root[8] = { base[0], ':', '\\', 0 }, fs[32] = { 0 };
        DWORD flags = 0;

        GetVolumeInformationW(root, NULL, 0, NULL, NULL, &flags, fs, 32);
        trace("directory %s, file system %s, flags 0x%lx\n", dump(base), dump(fs), flags);
    }

    for (i = 0; i < 2048; i++) deep[i] = (i % 201 == 200) ? '\\' : 'a' + i % 26;
    deep[2047] = 'z';
    deep[2048] = 0;
    for (i = 0; i < 254; i += 2) { wide[i] = 0xd83d; wide[i + 1] = 0xde00 + i / 2 % 64; }
    wide[254] = 'x';
    wide[255] = 0;

    for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) run_row(base, i, &rows[i]);
}
