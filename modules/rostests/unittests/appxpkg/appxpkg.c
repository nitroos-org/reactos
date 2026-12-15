/*
 * PROJECT:     NitroOS unit tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The package reader (sdk/lib/appxpkg): file names, path rules, duplicates, file table, manifest
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Every package and manifest is built here at run time (zip, block map with real SHA-256 block hashes); no binary
 * file is used. One row per refusal class, plus the packages and manifests that are taken.
 */

#include <apitest.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <wincrypt.h>
#include <zlib.h>
#include "appxpkg.h"

#define ARRAY(a) (sizeof(a) / sizeof((a)[0]))

static const WORD system_version[4] = { 10, 0, 19045, 0 };

/* ---- strings ---- */

static DWORD wlen(const WCHAR *s)
{
    DWORD n = 0;
    while (s[n]) n++;
    return n;
}

static const char *wdump(const WCHAR *s, DWORD len)
{
    static char buf[4][600];
    static int k;
    char *b = buf[k++ & 3];
    DWORD i, o = 0;

    for (i = 0; i < len && o < sizeof(buf[0]) - 8; i++)
    {
        if (s[i] >= 0x20 && s[i] < 0x7f) b[o++] = (char)s[i];
        else o += sprintf(b + o, "\\u%04x", s[i]);
    }
    b[o] = 0;
    return b;
}

/* ---- zip names to file names ---- */

static void test_part_names(void)
{
    static const struct { const char *zip; DWORD status; const WCHAR *path; } rows[] =
    {
        { "AppxManifest.xml", APPXPKG_OK, L"AppxManifest.xml" },
        { "dir/sub/file.txt", APPXPKG_OK, L"dir\\sub\\file.txt" },
        /* the rows below are the zip-name table measured on Windows 10: one hand-signed package per name */
        { "My%20File.txt", APPXPKG_OK, L"My File.txt" },
        { "%c3%a4.txt", APPXPKG_OK, L"\x00e4.txt" },
        { "caf%C3%A9.txt", APPXPKG_OK, L"caf\x00e9.txt" },
        { "caf%c3%a9.txt", APPXPKG_OK, L"caf\x00e9.txt" },
        { "%25.txt", APPXPKG_OK, L"%.txt" },
        { "a%2541.txt", APPXPKG_OK, L"a%41.txt" },                  /* decoded once */
        { "a%252Etxt", APPXPKG_OK, L"a%2Etxt" },
        { "a%23b", APPXPKG_OK, L"a#b" },
        { "a%5Bb%5Dc", APPXPKG_OK, L"a[b]c" },
        { "a%2Bb", APPXPKG_OK, L"a+b" },
        { "a%2bb", APPXPKG_OK, L"a+b" },
        { "a%21b", APPXPKG_OK, L"a!b" },
        { "a%7Fb", APPXPKG_OK, L"a\x7f" L"b" },
        { "a%7Bb%7Dc%5Ed%60e", APPXPKG_OK, L"a{b}c^d`e" },
        { "a%F4%8F%BF%BFb", APPXPKG_OK, L"a\xdbff\xdfff" L"b" },
        { "a%C2%80b", APPXPKG_OK, L"a\x0080" L"b" },
        { "a%EF%BB%BFb", APPXPKG_OK, L"a\xfeff" L"b" },
        { "a-b_c~d.txt", APPXPKG_OK, L"a-b_c~d.txt" },
        /* not a part name (ignored when the block map does not list it): an unreserved character escaped, '/', '\\' and NUL
         * escaped, a literal character that a part name does not have, a '%' without two hexadecimal digits */
        { "%41%62c", APPXPKG_E_NAME_CHARACTER },
        { "a%61b", APPXPKG_E_NAME_CHARACTER },
        { "a%30b", APPXPKG_E_NAME_CHARACTER },
        { "a%2Eb", APPXPKG_E_NAME_CHARACTER },
        { "a%2eb", APPXPKG_E_NAME_CHARACTER },
        { "a%2Db", APPXPKG_E_NAME_CHARACTER },
        { "a%5Fb", APPXPKG_E_NAME_CHARACTER },
        { "a%7Eb", APPXPKG_E_NAME_CHARACTER },
        { "a%00b", APPXPKG_E_NAME_CHARACTER },
        { "a b", APPXPKG_E_NAME_CHARACTER },
        { "a#b", APPXPKG_E_NAME_CHARACTER },
        { "a<b", APPXPKG_E_NAME_CHARACTER },
        { "a?b", APPXPKG_E_NAME_CHARACTER },
        { "a[b", APPXPKG_E_NAME_CHARACTER },
        { "a{b", APPXPKG_E_NAME_CHARACTER },
        { "a`b", APPXPKG_E_NAME_CHARACTER },
        { "a\"b", APPXPKG_E_NAME_CHARACTER },
        { "a\x7f" "b", APPXPKG_E_NAME_CHARACTER },
        { "a\x01" "b", APPXPKG_E_NAME_CHARACTER },
        { "\xc3\xa4.txt", APPXPKG_E_NAME_CHARACTER },               /* a literal e-acute (UTF-8) */
        { "a\xf0\x9f\x98\x80", APPXPKG_E_NAME_CHARACTER },           /* a literal emoji */
        { "dir\\file.txt", APPXPKG_E_NAME_SEPARATOR },
        { "dir%5Cfile.txt", APPXPKG_E_NAME_SEPARATOR },
        { "dir%5cfile.txt", APPXPKG_E_NAME_SEPARATOR },
        { "dir%2Ffile.txt", APPXPKG_E_NAME_SEPARATOR },
        { "dir%2ffile.txt", APPXPKG_E_NAME_SEPARATOR },
        { "a%", APPXPKG_E_NAME_ESCAPE },
        { "a%4", APPXPKG_E_NAME_ESCAPE },
        { "a%4g", APPXPKG_E_NAME_ESCAPE },
        { "a%zz", APPXPKG_E_NAME_ESCAPE },
        { "a%%41", APPXPKG_E_NAME_ESCAPE },
        { "a% 1", APPXPKG_E_NAME_ESCAPE },
        /* refused, listed or not: a literal sub-delimiter, and an escape whose bytes are not UTF-8 */
        { "a+b", APPXPKG_E_NAME_RESERVED },
        { "a!b", APPXPKG_E_NAME_RESERVED },
        { "a$b", APPXPKG_E_NAME_RESERVED },
        { "a&b", APPXPKG_E_NAME_RESERVED },
        { "a'b", APPXPKG_E_NAME_RESERVED },
        { "a(b)", APPXPKG_E_NAME_RESERVED },
        { "a*b", APPXPKG_E_NAME_RESERVED },
        { "a,b", APPXPKG_E_NAME_RESERVED },
        { "a;b", APPXPKG_E_NAME_RESERVED },
        { "a=b", APPXPKG_E_NAME_RESERVED },
        { "a:b", APPXPKG_E_NAME_RESERVED },
        { "a@b", APPXPKG_E_NAME_RESERVED },
        { "a+%zz", APPXPKG_E_NAME_RESERVED },                        /* not measured: the refused kind wins */
        { "a%zz+", APPXPKG_E_NAME_RESERVED },
        { "a b%C3", APPXPKG_E_NAME_ENCODING },
        { "a%C3", APPXPKG_E_NAME_ENCODING },
        { "a%C3%28", APPXPKG_E_NAME_ENCODING },
        { "a%80b", APPXPKG_E_NAME_ENCODING },
        { "a%FFb", APPXPKG_E_NAME_ENCODING },
        { "a%C0%AFb", APPXPKG_E_NAME_ENCODING },
        { "a%ED%A0%80b", APPXPKG_E_NAME_ENCODING },
        { "a%F4%90%80%80", APPXPKG_E_NAME_ENCODING },
        { "a%F8%88%80%80%80", APPXPKG_E_NAME_ENCODING },
        /* a zip name that is not UTF-8 itself: the package is corrupt (0x80073CF0) */
        { "a\xe4.txt", APPXPKG_E_NAME_RAW_ENCODING },
        { "a\x80" "b", APPXPKG_E_NAME_RAW_ENCODING },
        { "a\xff" "b", APPXPKG_E_NAME_RAW_ENCODING },
        { "a%C3\xa9", APPXPKG_E_NAME_RAW_ENCODING },                 /* a lead escaped, a lone continuation byte literal */
    };
    WCHAR out[300];
    DWORD i, len, status;

    for (i = 0; i < ARRAY(rows); i++)
    {
        len = 12345;
        status = appxpkg_part_to_path(rows[i].zip, strlen(rows[i].zip), out, &len);
        ok(status == rows[i].status, "%s: status %lu, expected %lu\n", rows[i].zip, status, rows[i].status);
        if (!status && rows[i].path)
            ok(len == wlen(rows[i].path) && !memcmp(out, rows[i].path, len * sizeof(WCHAR)) && !out[len],
               "%s: got %s\n", rows[i].zip, wdump(out, len));
    }

    /* a character outside the basic plane: a surrogate pair */
    status = appxpkg_part_to_path("%F0%9F%98%80", 12, out, &len);
    ok(!status && len == 2 && out[0] == 0xd83d && out[1] == 0xde00, "U+1F600: status %lu len %lu\n", status, len);
}

/* ---- path rules ---- */

static void check_path_len(const WCHAR *path, DWORD len, DWORD expected, int line)
{
    DWORD status = appxpkg_check_path(path, len);
    ok_(__FILE__, line)(status == expected, "'%s': status %lu, expected %lu\n", wdump(path, len), status, expected);
}
#define check_path(p, e) check_path_len(p, wlen(p), e, __LINE__)

static void test_path_rules(void)
{
    static const WCHAR *const devices[] = { L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$", L"con", L"nUl" };
    static const WCHAR *const forms[][2] = { { L"", L"" }, { L"", L".txt" }, { L"", L".tar.gz" }, { L"", L" " },
                                             { L"", L"." }, { L"", L" .txt" }, { L"", L"  . " }, { L"dir\\", L"" },
                                             { L"dir\\", L".log" } };
    static const WCHAR reserved[] = { '<', '>', '"', '|', '?', '*', '/' };
    WCHAR buf[2100], name[16];
    DWORD i, k;

    /* taken */
    check_path(L"file.txt", APPXPKG_OK);
    check_path(L"dir\\sub\\file.txt", APPXPKG_OK);
    check_path(L"a.b\\c", APPXPKG_OK);
    check_path(L".hidden", APPXPKG_OK);
    check_path(L"a..b", APPXPKG_OK);
    check_path(L"con1.txt", APPXPKG_OK);
    check_path(L"COM10", APPXPKG_OK);
    check_path(L"LPT", APPXPKG_OK);
    check_path(L"console.txt", APPXPKG_OK);
    check_path(L"\x00c4rger\\\x65e5\x672c.txt", APPXPKG_OK);
    buf[0] = 0xd83d; buf[1] = 0xde00; buf[2] = 'x'; buf[3] = 0;
    check_path(buf, APPXPKG_OK);

    /* root, drive, device prefixes, streams */
    check_path(L"\\file.txt", APPXPKG_E_PATH_ABSOLUTE);
    check_path(L"\\\\?\\C:\\file.txt", APPXPKG_E_PATH_ABSOLUTE);
    check_path(L"\\\\.\\PhysicalDrive0", APPXPKG_E_PATH_ABSOLUTE);
    check_path(L"\\\\server\\share\\f", APPXPKG_E_PATH_ABSOLUTE);
    check_path(L"C:file.txt", APPXPKG_E_PATH_DRIVE);
    check_path(L"C:\\file.txt", APPXPKG_E_PATH_DRIVE);
    check_path(L"file.txt:stream", APPXPKG_E_PATH_STREAM);
    check_path(L"dir\\file:$DATA", APPXPKG_E_PATH_STREAM);
    check_path(L"ab:", APPXPKG_E_PATH_STREAM);

    /* segments */
    check_path(L"", APPXPKG_E_PATH_EMPTY_SEGMENT);
    check_path(L"a\\\\b", APPXPKG_E_PATH_EMPTY_SEGMENT);
    check_path(L"a\\", APPXPKG_E_PATH_EMPTY_SEGMENT);
    check_path(L"..", APPXPKG_E_PATH_DOT_SEGMENT);
    check_path(L".", APPXPKG_E_PATH_DOT_SEGMENT);
    check_path(L"a\\..\\..\\b", APPXPKG_E_PATH_DOT_SEGMENT);
    check_path(L"a\\.\\b", APPXPKG_E_PATH_DOT_SEGMENT);
    check_path(L"file.", APPXPKG_E_PATH_TRAILING);
    check_path(L"file ", APPXPKG_E_PATH_TRAILING);
    check_path(L"dir.\\file", APPXPKG_E_PATH_TRAILING);
    check_path(L"dir \\file", APPXPKG_E_PATH_TRAILING);
    check_path(L"...", APPXPKG_E_PATH_TRAILING);

    /* characters */
    for (i = 1; i < 0x20; i++)
    {
        buf[0] = 'a'; buf[1] = (WCHAR)i; buf[2] = 'b'; buf[3] = 0;
        check_path(buf, APPXPKG_E_PATH_CONTROL);
    }
    for (i = 0; i < ARRAY(reserved); i++)
    {
        buf[0] = 'a'; buf[1] = reserved[i]; buf[2] = 'b'; buf[3] = 0;
        check_path(buf, APPXPKG_E_PATH_RESERVED_CHAR);
    }
    buf[0] = 'a'; buf[1] = 0xd800; buf[2] = 'b'; buf[3] = 0;
    check_path(buf, APPXPKG_E_PATH_ENCODING);
    buf[0] = 'a'; buf[1] = 0xdc00; buf[2] = 0;
    check_path(buf, APPXPKG_E_PATH_ENCODING);
    buf[0] = 'a'; buf[1] = 0xd800; buf[2] = 0;
    check_path(buf, APPXPKG_E_PATH_ENCODING);

    /* DOS devices, with and without an extension, trailing spaces and dots, in a directory */
    for (i = 0; i < ARRAY(devices) + 2 * 12; i++)
    {
        if (i < ARRAY(devices)) wcscpy(name, devices[i]);
        else
        {
            static const WCHAR digits[] = { '0', '1', '5', '9', 0xb9, 0xb2, 0xb3, '0', '1', '4', '9', 0xb3 };
            k = i - ARRAY(devices);
            wcscpy(name, k < 12 ? L"COM" : L"lpt");
            name[3] = digits[k % 12];
            name[4] = 0;
        }
        for (k = 0; k < ARRAY(forms); k++)
        {
            wcscpy(buf, forms[k][0]);
            wcscat(buf, name);
            wcscat(buf, forms[k][1]);
            check_path(buf, APPXPKG_E_PATH_DEVICE);
        }
    }

    /* lengths: a segment of 255 units and a path of 2048 are taken, one more is not */
    for (i = 0; i < 256; i++) buf[i] = 'a' + i % 26;
    check_path_len(buf, 255, APPXPKG_OK, __LINE__);
    check_path_len(buf, 256, APPXPKG_E_PATH_SEGMENT_LENGTH, __LINE__);
    /* a surrogate pair counts two units: 253 + 2 is taken, 254 + 2 is not */
    buf[253] = 0xd83d; buf[254] = 0xde00;
    check_path_len(buf, 255, APPXPKG_OK, __LINE__);
    buf[253] = 'a'; buf[254] = 0xd83d; buf[255] = 0xde00;
    check_path_len(buf, 256, APPXPKG_E_PATH_SEGMENT_LENGTH, __LINE__);
    for (i = 0; i < 256; i++) buf[i] = 'a' + i % 26;
    for (i = 0; i < 2049; i++) buf[i] = (i % 200 == 199) ? '\\' : 'a' + i % 26;
    buf[2047] = 'z';
    check_path_len(buf, 2048, APPXPKG_OK, __LINE__);
    buf[2048] = 'z';
    check_path_len(buf, 2049, APPXPKG_E_PATH_LENGTH, __LINE__);
}

/* ---- duplicates ---- */

static DWORD unique(const WCHAR *const *names, DWORD count, DWORD *first, DWORD *second)
{
    struct appxpkg_path paths[8];
    DWORD i;

    for (i = 0; i < count; i++)
    {
        paths[i].path = names[i];
        paths[i].len = wlen(names[i]);
    }
    *first = *second = 99;
    return appxpkg_check_unique(paths, count, first, second);
}

static void test_duplicates(void)
{
    static const struct { const WCHAR *names[4]; DWORD count, status, first, second; } rows[] =
    {
        { { L"a.txt", L"b.txt", L"dir\\a.txt" }, 3, APPXPKG_OK },
        { { L"a.txt", L"A.TXT" }, 2, APPXPKG_E_DUPLICATE_NAME, 0, 1 },
        { { L"x", L"Dir\\File.txt", L"dir\\file.TXT" }, 3, APPXPKG_E_DUPLICATE_NAME, 1, 2 },
        /* not ASCII: U+00C4 and U+00E4 are one name for the file system */
        { { L"\x00c4.txt", L"\x00e4.txt" }, 2, APPXPKG_E_DUPLICATE_NAME, 0, 1 },
        { { L"\x0434\x0438\x0440\\a", L"\x0414\x0418\x0420\\A" }, 2, APPXPKG_E_DUPLICATE_NAME, 0, 1 },
        /* a file that is also a directory */
        { { L"a", L"a\\b" }, 2, APPXPKG_E_FILE_IS_DIRECTORY, 0, 1 },
        { { L"x\\a\\b\\c", L"y", L"X\\A" }, 3, APPXPKG_E_FILE_IS_DIRECTORY, 2, 0 },
        { { L"a!x", L"a\\b", L"a" }, 3, APPXPKG_E_FILE_IS_DIRECTORY, 2, 1 },
        /* names that sort between a file and the name below it in unit order (' ' and '.' are before '\') */
        { { L"a", L"a b", L"a.c", L"a\\c" }, 4, APPXPKG_E_FILE_IS_DIRECTORY, 0, 3 },
        { { L"a\\b\\c", L"a b", L"A" }, 3, APPXPKG_E_FILE_IS_DIRECTORY, 2, 0 },
        { { L"\x00c4", L"\x00e4\\x" }, 2, APPXPKG_E_FILE_IS_DIRECTORY, 0, 1 },
        { { L"a b\\c", L"a\\b", L"a.b" }, 3, APPXPKG_OK },
        /* different names */
        { { L"a", L"ab", L"a b", L"a.b" }, 4, APPXPKG_OK },
        { { L"ss", L"\x00df" }, 2, APPXPKG_OK },
        { { L"a\\b", L"ab\\c" }, 2, APPXPKG_OK },
    };
    DWORD i, status, first, second;

    for (i = 0; i < ARRAY(rows); i++)
    {
        status = unique(rows[i].names, rows[i].count, &first, &second);
        ok(status == rows[i].status, "row %lu: status %lu, expected %lu\n", i, status, rows[i].status);
        if (status && status == rows[i].status)
            ok(first == rows[i].first && second == rows[i].second, "row %lu: pair %lu %lu\n", i, first, second);
    }
}

/* ---- building packages ---- */

struct buf
{
    BYTE *d;
    DWORD n, cap;
};

static void add(struct buf *b, const void *p, DWORD n)
{
    if (b->n + n > b->cap)
    {
        b->cap = (b->n + n) * 2 + 256;
        b->d = realloc(b->d, b->cap);
    }
    memcpy(b->d + b->n, p, n);
    b->n += n;
}

static void addf(struct buf *b, const char *fmt, ...)
{
    char tmp[4096];
    va_list args;
    int n;

    va_start(args, fmt);
    n = vsprintf(tmp, fmt, args);
    va_end(args);
    add(b, tmp, n);
}

static void a16(struct buf *b, DWORD v) { BYTE x[2] = { (BYTE)v, (BYTE)(v >> 8) }; add(b, x, 2); }
static void a32(struct buf *b, DWORD v) { a16(b, v & 0xffff); a16(b, v >> 16); }

static const char *g_types;    /* the package builder's [Content_Types].xml (NULL: the default below) */

/* A part of a test package. MAP_NAME: its File in the block map (NULL: none; ZIP_NAME NULL: a File without an
 * entry). The deltas falsify one value of the File. */
struct part
{
    const char *zip_name;
    const BYTE *data;
    DWORD len;
    const char *map_name;
    int size_delta, lfh_delta, block_delta;
    BOOL bad_hash, no_size;
    const char *size_text;  /* the File's Size as written, instead of the computed one */
};

static void base64(const BYTE *p, DWORD n, char *out)
{
    static const char tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    DWORD i, o = 0;

    for (i = 0; i < n; i += 3)
    {
        DWORD v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        out[o++] = tab[v >> 18];
        out[o++] = tab[(v >> 12) & 63];
        out[o++] = i + 1 < n ? tab[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? tab[v & 63] : '=';
    }
    out[o] = 0;
}

static void map_file(struct buf *map, const struct part *p, const char *zip_name)
{
    DWORD blocks = (p->len + 65535) / 65536, i;
    LONG count = (LONG)blocks + p->block_delta;

    if (p->no_size) addf(map, "<File Name=\"%s\" LfhSize=\"%lu\">", p->map_name, 30 + (DWORD)strlen(zip_name));
    else if (p->size_text)
        addf(map, "<File Name=\"%s\" Size=\"%s\" LfhSize=\"%lu\">", p->map_name, p->size_text,
             (DWORD)(30 + strlen(zip_name ? zip_name : p->map_name)));
    else
        addf(map, "<File Name=\"%s\" Size=\"%lu\" LfhSize=\"%lu\">", p->map_name, p->len + p->size_delta,
             (DWORD)(30 + strlen(zip_name ? zip_name : p->map_name) + p->lfh_delta));
    for (i = 0; (LONG)i < count; i++)
    {
        BYTE hash[32];
        char b64[64];
        struct hasher h;
        DWORD off = min(i * 65536, p->len), n = min(65536, p->len - off);

        appxpkg_hasher_start(&h, CALG_SHA_256);
        appxpkg_hasher_add(&h, p->data + off, n);
        appxpkg_hasher_finish(&h, hash, 32);
        if (p->bad_hash) hash[0] ^= 1;
        base64(hash, 32, b64);
        if (p->bad_hash && i == 0) addf(map, "<Block Hash=\"%.43s\"/>", b64);
        else addf(map, "<Block Hash=\"%s\" Size=\"%lu\"/>", b64, n);
    }
    addf(map, "</File>");
}

static const char default_manifest[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n"
    "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\""
    " xmlns:uap=\"http://schemas.microsoft.com/appx/manifest/uap/windows10\""
    " xmlns:rescap=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities\""
    " IgnorableNamespaces=\"uap rescap\">"
    "<Identity Name=\"Test.App\" Publisher=\"CN=Test\" Version=\"1.2.3.4\" ProcessorArchitecture=\"x64\"/>"
    "<Properties><DisplayName>Test</DisplayName><PublisherDisplayName>Test</PublisherDisplayName>"
    "<Logo>Assets\\Logo.png</Logo></Properties>"
    "<Dependencies><TargetDeviceFamily Name=\"Windows.Desktop\" MinVersion=\"10.0.17763.0\" "
    "MaxVersionTested=\"10.0.19041.0\"/></Dependencies>"
    "<Resources><Resource Language=\"en-us\"/></Resources>"
    "<Capabilities><rescap:Capability Name=\"runFullTrust\"/></Capabilities>"
    "<Applications><Application Id=\"App\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
    "<uap:VisualElements DisplayName=\"Tool\" Description=\"d\" BackgroundColor=\"transparent\" "
    "Square150x150Logo=\"Assets\\Square150x150Logo.png\" Square44x44Logo=\"Assets\\Square44x44Logo.png\"/>"
    "</Application></Applications></Package>";

static const BYTE tool_exe[] = "MZ this is not a program";
static BYTE big[65536 + 1];

/* the payload of the packages that are taken, and every part of it in the block map */
static struct part payload[] =
{
    { "app/Tool.exe", tool_exe, sizeof(tool_exe), "app\\Tool.exe" },
    { "Assets/Logo.png", (const BYTE *)"png", 3, "Assets\\Logo.png" },
    { "My%20File.txt", (const BYTE *)"spaces", 6, "My File.txt" },
    { "%C3%84rger.txt", (const BYTE *)"umlaut", 6, "\xc3\x84rger.txt" },
    { "empty.dat", (const BYTE *)"", 0, "empty.dat" },
    { "data/one-block.bin", big, 65536, "data\\one-block.bin" },
    { "data/two-blocks.bin", big, 65537, "data\\two-blocks.bin" },
};

/* A package of the parts, with the manifest MANIFEST (NULL: the default) and its block map; FLAGS: 1 bundle */
static BYTE *build(const struct part *parts, DWORD count, const char *manifest, DWORD flags, DWORD *size)
{
    struct part all[24];
    struct buf zip = { 0 }, map = { 0 }, dir = { 0 };
    DWORD offsets[24], i, n = 0, map_index;
    static const char types[] = "<?xml version=\"1.0\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"txt\" ContentType=\"text/plain\"/><Default Extension=\"dat\" ContentType=\"application/x-dat\"/>"
        "<Default Extension=\"*\" ContentType=\"application/octet-stream\"/><Override PartName=\"/noext\" ContentType=\"application/x-noext\"/></Types>";
    const char *types_text = g_types ? g_types : types;
    static const char bundle_manifest[] = "<Bundle/>";

    if (!manifest) manifest = default_manifest;
    for (i = 0; i < count; i++) all[n++] = parts[i];
    memset(&all[n], 0, sizeof(all[n]));
    all[n].zip_name = "AppxManifest.xml";
    all[n].data = (const BYTE *)manifest;
    all[n].len = strlen(manifest);
    all[n++].map_name = "AppxManifest.xml";
    if (flags & 1)
    {
        memset(&all[n], 0, sizeof(all[n]));
        all[n].zip_name = "AppxMetadata/AppxBundleManifest.xml";
        all[n].data = (const BYTE *)bundle_manifest;
        all[n].len = sizeof(bundle_manifest) - 1;
        all[n++].map_name = "AppxMetadata\\AppxBundleManifest.xml";
    }

    addf(&map, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<BlockMap "
         "xmlns=\"http://schemas.microsoft.com/appx/2010/blockmap\" HashMethod=\"http://www.w3.org/2001/04/xmlenc#sha256\">");
    for (i = 0; i < n; i++)
        if (all[i].map_name) map_file(&map, &all[i], all[i].zip_name);
    addf(&map, "</BlockMap>");
    map_index = n;
    memset(&all[n], 0, sizeof(all[n]));
    all[n].zip_name = "AppxBlockMap.xml";
    all[n].data = map.d;
    all[n++].len = map.n;
    memset(&all[n], 0, sizeof(all[n]));
    all[n].zip_name = "[Content_Types].xml";
    all[n].data = (const BYTE *)types_text;
    all[n++].len = strlen(types_text);

    for (i = 0; i < n; i++)
    {
        DWORD crc, name_len;

        offsets[i] = zip.n;
        if (!all[i].zip_name) continue;
        crc = crc32(0, all[i].data, all[i].len);
        name_len = strlen(all[i].zip_name);
        add(&zip, "PK\3\4", 4); a16(&zip, 20); a16(&zip, 0); a16(&zip, 0); a32(&zip, 0); a32(&zip, crc);
        a32(&zip, all[i].len); a32(&zip, all[i].len); a16(&zip, name_len); a16(&zip, 0);
        add(&zip, all[i].zip_name, name_len);
        add(&zip, all[i].data, all[i].len);
        add(&dir, "PK\1\2", 4); a16(&dir, 20); a16(&dir, 20); a16(&dir, 0); a16(&dir, 0); a32(&dir, 0);
        a32(&dir, crc); a32(&dir, all[i].len); a32(&dir, all[i].len); a16(&dir, name_len); a16(&dir, 0);
        a16(&dir, 0); a16(&dir, 0); a16(&dir, 0); a32(&dir, 0); a32(&dir, offsets[i]);
        add(&dir, all[i].zip_name, name_len);
    }
    {
        DWORD dir_offset = zip.n, entries = 0;

        for (i = 0; i < n; i++) entries += all[i].zip_name != NULL;
        add(&zip, dir.d, dir.n);
        add(&zip, "PK\5\6", 4); a16(&zip, 0); a16(&zip, 0); a16(&zip, entries); a16(&zip, entries);
        a32(&zip, dir.n); a32(&zip, dir_offset); a16(&zip, 0);
    }
    (void)map_index;
    free(map.d);
    free(dir.d);
    *size = zip.n;
    return zip.d;
}

/* opens the package as the signature check does, then reads its file table */
static DWORD table_of(const struct part *parts, DWORD count, ULONGLONG max_size, BOOL *opened, struct package *pkg,
                      BYTE **data, struct appxpkg_table *table)
{
    struct source src;
    DWORD size, status;

    *data = build(parts, count, NULL, 0, &size);
    memset(&src, 0, sizeof(src));
    src.mem = *data;
    src.size = size;
    *opened = appxpkg_open_package(pkg, &src);
    if (!*opened) return APPXPKG_E_CONTAINER;
    status = appxpkg_read_table(pkg, max_size, table);
    return status;
}

static DWORD table_row(const struct part *parts, DWORD count, ULONGLONG max_size)
{
    struct appxpkg_table table;
    struct package pkg;
    BYTE *data;
    BOOL opened;
    DWORD status = table_of(parts, count, max_size, &opened, &pkg, &data, &table);

    if (!status) appxpkg_free_table(&table);
    if (opened) appxpkg_free_package(&pkg);
    free(data);
    return status;
}

static void test_table(void)
{
    struct part parts[16];
    struct appxpkg_table table;
    struct package pkg;
    const struct appxpkg_file *f;
    BYTE *data, hash[32];
    struct hasher h;
    BOOL opened;
    DWORD status, i, n;

    for (i = 0; i < sizeof(big); i++) big[i] = (BYTE)(i * 7 + (i >> 8));

    /* taken: every file with its name, sizes and blocks; the manifest is a File too */
    status = table_of(payload, ARRAY(payload), (ULONGLONG)1 << 40, &opened, &pkg, &data, &table);
    ok(opened, "the package is not opened\n");
    ok(status == APPXPKG_OK, "status %lu\n", status);
    if (!status)
    {
        ok(table.count == ARRAY(payload) + 1, "%lu files\n", table.count);
        ok(table.alg == CALG_SHA_256 && table.hash_len == 32, "alg %x len %lu\n", table.alg, table.hash_len);
        f = appxpkg_find_file(&table, L"MY FILE.TXT", 11);
        ok(f && f->size == 6 && f->blocks == 1 && pkg.entries[f->entry].name_len == 13, "My File.txt: %p\n", f);
        f = appxpkg_find_file(&table, L"\x00e4rger.txt", 9);
        ok(f != NULL, "the non-ASCII name is not found without case\n");
        f = appxpkg_find_file(&table, L"empty.dat", 9);
        ok(f && f->size == 0 && f->blocks == 0, "empty.dat: %p\n", f);
        f = appxpkg_find_file(&table, L"data\\one-block.bin", 18);
        ok(f && f->size == 65536 && f->blocks == 1, "one-block.bin: %p\n", f);
        f = appxpkg_find_file(&table, L"data\\two-blocks.bin", 19);
        ok(f && f->size == 65537 && f->blocks == 2 && f->lfh_size == 30 + 19, "two-blocks.bin: %p\n", f);
        if (f)
        {
            appxpkg_hasher_start(&h, CALG_SHA_256);
            appxpkg_hasher_add(&h, big + 65536, 1);
            appxpkg_hasher_finish(&h, hash, 32);
            ok(!memcmp(table.hashes + (f->first_block + 1) * 32, hash, 32), "the second block's hash differs\n");
        }
        f = appxpkg_find_file(&table, L"AppxManifest.xml", 16);
        ok(f && f->entry == (DWORD)pkg.manifest, "the manifest is not in the table\n");
        ok(appxpkg_find_file(&table, L"AppxBlockMap.xml", 16) == NULL, "the block map is in the table\n");
        ok(appxpkg_find_file(&table, L"app\\Tool", 8) == NULL, "a prefix is found\n");
        appxpkg_free_table(&table);
    }
    if (opened) appxpkg_free_package(&pkg);
    free(data);

    /* the largest size the caller takes */
    ok(table_row(payload, ARRAY(payload), 65536) == APPXPKG_E_TABLE_FILE_TOO_LARGE, "65536 limit not applied\n");
    ok(table_row(payload, ARRAY(payload), 65537) == APPXPKG_OK, "65537 limit refused\n");

#define ROW(expected, ...) do { struct part r_[] = { __VA_ARGS__ }; n = ARRAY(r_); memcpy(parts, r_, sizeof(r_)); \
    status = table_row(parts, n, (ULONGLONG)1 << 40); \
    ok(status == (expected), "line %d: status %lu, expected %lu\n", __LINE__, status, (DWORD)(expected)); } while (0)
#define P(zip, map) { zip, (const BYTE *)"data", 4, map }

    /* a zip entry without a File; a File without a zip entry */
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b.txt", NULL));
    ROW(APPXPKG_E_TABLE_NO_ENTRY, P("a.txt", "a.txt"), P(NULL, "b.txt"));
    /* the zip entry's decoded name has to be the File's name exactly */
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a%20b.txt", "a%20b.txt"));
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "A.txt"));

    /* zip entries that the block map does not list (rows A1 on Windows): ignored without an extraction when the content types give no type
     * for them, refused when they do; "[Content_Types]..." and AppxMetadata/ names are always ignored */
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b.old", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b.OLD", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("[Content_Types].old", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("dir/b.old", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("AppxBlockMap.old", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("[Content_Types].txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("[content_types]x.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("[Content_Types]/a.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("AppxMetadata/other.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("appxmetadata/other.txt", NULL));
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b.TXT", NULL));            /* the extension's Default, case does not matter */
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("dir/b.txt", NULL));
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b.dat", NULL));
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("noext", NULL));            /* an Override for the part name */
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("noext2", NULL));                        /* no Default, no Override */
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("AppxMetadataX/b.txt", NULL));
    /* rows A8 on Windows: a dot segment does not matter for an unlisted entry; it is ignored by the same rules, and nothing lands on the disk */
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("AppxMetadata/../x.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("./[Content_Types].old", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("sub/../unlisted.old", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("[Content_Types].old/../x.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("x[Content_Types].txt", NULL));      /* a literal [ is not a part name (measured): ignored */
    /* the zip-name table (Windows 10): an entry that is not a part name is ignored when unlisted (nothing lands), and a File cannot name it */
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b%41.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b%61.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b%30.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b%2Etxt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b%2etxt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b%2Fc.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b%5Cc.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b%00c.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b%.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b%4.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b%zz.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b c.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b#c.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b[c].txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b\xc3\xa9.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b\x7f.txt", NULL));
    ROW(APPXPKG_E_TABLE_NO_ENTRY, P("b%41.txt", "bA.txt"));
    ROW(APPXPKG_E_TABLE_NO_ENTRY, P("b%2Etxt", "b.txt"));
    ROW(APPXPKG_E_TABLE_NO_ENTRY, P("b c.txt", "b c.txt"));
    ROW(APPXPKG_E_TABLE_NO_ENTRY, P("b\xc3\xa9.txt", "b\xc3\xa9.txt"));
    /* a valid escape is listed under the decoded name, and an unlisted one is refused like any unlisted entry of a type */
    ROW(APPXPKG_OK, P("b%20c.txt", "b c.txt"));
    ROW(APPXPKG_OK, P("b%23c.txt", "b#c.txt"), P("b%2Bc.txt", "b+c.txt"), P("b%5Bc%5D.txt", "b[c].txt"));
    ROW(APPXPKG_OK, P("b%C3%A9.txt", "b\xc3\xa9.txt"), P("b%7F.txt", "b\x7f.txt"));
    ROW(APPXPKG_OK, P("b%2541.txt", "b%41.txt"));
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b%20c.txt", NULL));
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b%23c.txt", NULL));
    /* refused, listed or not: a literal sub-delimiter, an escape that is not UTF-8 */
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b+c.txt", NULL));
    ROW(APPXPKG_E_TABLE_NO_FILE, P("b+c.txt", "b+c.txt"));
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b%C3c.txt", NULL));
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b%80.txt", NULL));
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b%F4%90%80%80.txt", NULL));
    /* a zip name that is not UTF-8: the package is corrupt */
    ROW(APPXPKG_E_NAME_RAW_ENCODING, P("a.txt", "a.txt"), P("b\x80.txt", NULL));
    ROW(APPXPKG_E_NAME_RAW_ENCODING, P("a.txt", "a.txt"), P("b%C3\xa9.txt", NULL));
    /* a content-type Override that names an entry that is not a part name: 0x80073CF0 (a valid name is the normal refusal) */
    g_types = "<?xml version=\"1.0\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
              "<Default Extension=\"txt\" ContentType=\"x\"/><Override PartName=\"/b%2Etxt\" ContentType=\"x\"/>"
              "<Override PartName=\"/b%41.txt\" ContentType=\"x\"/><Override PartName=\"/b c.txt\" ContentType=\"x\"/>"
              "<Override PartName=\"/b%zz.txt\" ContentType=\"x\"/><Override PartName=\"/b%20c.txt\" ContentType=\"x\"/></Types>";
    ROW(APPXPKG_E_NAME_OVERRIDE, P("a.txt", "a.txt"), P("b%2Etxt", NULL));
    ROW(APPXPKG_E_NAME_OVERRIDE, P("a.txt", "a.txt"), P("B%2ETXT", NULL));
    ROW(APPXPKG_E_NAME_OVERRIDE, P("a.txt", "a.txt"), P("b%41.txt", NULL));
    ROW(APPXPKG_E_NAME_OVERRIDE, P("a.txt", "a.txt"), P("b c.txt", NULL));
    ROW(APPXPKG_E_NAME_OVERRIDE, P("a.txt", "a.txt"), P("b%zz.txt", NULL));
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b%20c.txt", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b%2Fc.txt", NULL));                      /* no Override for this one */
    g_types = NULL;
    /* a "*" default does not give a type; the old unlisted entry is refused again when a Default names its extension */
    g_types = "<?xml version=\"1.0\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"old\" ContentType=\"x\"/></Types>";
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b.old", NULL));
    ROW(APPXPKG_OK, P("a.txt", "a.txt"), P("b.txt", NULL));                         /* txt has no Default in this document */
    g_types = "<?xml version=\"1.0\"?><Types><Default Extension=\"txt\" ContentType=\"x\"/></Types>";   /* no namespace: not a content types document */
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b.old", NULL));
    g_types = "<?xml version=\"1.0\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"txt\"";
    ROW(APPXPKG_E_TABLE_NO_FILE, P("a.txt", "a.txt"), P("b.old", NULL));            /* unreadable content types: nothing is ignored by type */
    g_types = NULL;
    /* the block map names files with '\' only */
    ROW(APPXPKG_E_PATH_RESERVED_CHAR, P("dir/a.txt", "dir/a.txt"));
    /* sizes */
    { struct part r[] = { P("a.txt", "a.txt") }; r[0].size_delta = 1;
      ok(table_row(r, 1, (ULONGLONG)1 << 40) == APPXPKG_E_TABLE_SIZE, "Size + 1 taken\n");
      r[0].size_delta = 0; r[0].lfh_delta = 1;
      ok(table_row(r, 1, (ULONGLONG)1 << 40) == APPXPKG_E_TABLE_LFH_SIZE, "LfhSize + 1 taken\n");
      r[0].lfh_delta = -1;
      ok(table_row(r, 1, (ULONGLONG)1 << 40) == APPXPKG_E_TABLE_LFH_SIZE, "LfhSize - 1 taken\n");
      r[0].lfh_delta = 0; r[0].no_size = TRUE;
      ok(table_row(r, 1, (ULONGLONG)1 << 40) == APPXPKG_E_TABLE_ATTRIBUTE, "File without Size taken\n");
      r[0].no_size = FALSE; r[0].block_delta = 1;
      ok(table_row(r, 1, (ULONGLONG)1 << 40) == APPXPKG_E_TABLE_BLOCKS, "an extra Block taken\n");
      r[0].block_delta = -1;
      ok(table_row(r, 1, (ULONGLONG)1 << 40) == APPXPKG_E_TABLE_BLOCKS, "a missing Block taken\n");
      r[0].block_delta = 0; r[0].bad_hash = TRUE;
      ok(table_row(r, 1, (ULONGLONG)1 << 40) == APPXPKG_E_TABLE_BLOCKS, "a short Hash taken\n");
      /* a caller that allows any size still gets at most 2^40: a Size near 2^64 (2^64 - 16, which Size + 65535
       * wraps to a count of 0 blocks) is too large, with and without Blocks; 2^40 itself is not too large */
      r[0].bad_hash = FALSE;
      for (i = 0; i < 2; i++)
      {
          r[0].block_delta = i ? -1 : 0;
          r[0].size_text = "18446744073709551600";
          status = table_row(r, 1, ~(ULONGLONG)0);
          ok(status == APPXPKG_E_TABLE_FILE_TOO_LARGE, "Size 2^64-16 (blocks %d): status %lu\n", r[0].block_delta,
             status);
          r[0].size_text = "1099511627777";
          status = table_row(r, 1, ~(ULONGLONG)0);
          ok(status == APPXPKG_E_TABLE_FILE_TOO_LARGE, "Size 2^40+1 (blocks %d): status %lu\n", r[0].block_delta,
             status);
          r[0].size_text = "1099511627776";
          status = table_row(r, 1, ~(ULONGLONG)0);
          ok(status == APPXPKG_E_TABLE_BLOCKS, "Size 2^40 (blocks %d): status %lu\n", r[0].block_delta, status);
      }
      r[0].size_text = NULL; r[0].block_delta = 0; }
    /* a footprint name used as a payload file */
    ROW(APPXPKG_E_TABLE_FOOTPRINT, P("appxsignature.P7X", "appxsignature.P7X"));
    ROW(APPXPKG_E_TABLE_FOOTPRINT, P("AppxMetadata/codeintegrity.cat", "AppxMetadata\\codeintegrity.cat"));
    /* (next to the real block map and content types, the signature check refuses them already: ASCII case) */
    ROW(APPXPKG_E_CONTAINER, P("appxblockmap.xml", "appxblockmap.xml"));
    ROW(APPXPKG_E_CONTAINER, P("[content_types].XML", "[content_types].XML"));
    /* names: the path rules and the escapes of the zip names */
    ROW(APPXPKG_E_TABLE_NO_ENTRY, P("dir\\a.txt", "dir\\a.txt"));
    ROW(APPXPKG_E_TABLE_NO_ENTRY, P("dir%5Ca.txt", "dir\\a.txt"));
    ROW(APPXPKG_E_TABLE_NO_ENTRY, P("dir%2Fa.txt", "dir\\a.txt"));
    ROW(APPXPKG_E_TABLE_NO_ENTRY, P("a%zz.txt", "a%zz.txt"));
    ROW(APPXPKG_E_PATH_DOT_SEGMENT, P("dir/../a.txt", "dir\\..\\a.txt"));
    ROW(APPXPKG_E_PATH_DEVICE, P("dir/aux.txt", "dir\\aux.txt"));
    ROW(APPXPKG_E_PATH_STREAM, P("a.txt:s", "a.txt:s"));
    ROW(APPXPKG_E_PATH_ABSOLUTE, P("/a.txt", "\\a.txt"));
    /* the hostile names Windows refuses at open (row M36-44, 0x80080205): a leading "..", device names without
     * a directory and with an extension, a trailing dot, a trailing space */
    ROW(APPXPKG_E_PATH_DOT_SEGMENT, P("../x.txt", "..\\x.txt"));
    ROW(APPXPKG_E_PATH_DEVICE, P("nul", "nul"));
    ROW(APPXPKG_E_PATH_DEVICE, P("com1.dat", "com1.dat"));
    ROW(APPXPKG_E_PATH_DEVICE, P("CON.txt", "CON.txt"));
    ROW(APPXPKG_E_PATH_TRAILING, P("a.txt.", "a.txt."));
    ROW(APPXPKG_E_PATH_TRAILING, P("b.txt%20", "b.txt "));
    /* duplicates: without case beyond ASCII, only after decoding, a file that is a directory */
    ROW(APPXPKG_E_DUPLICATE_NAME, P("%C3%84.txt", "\xc3\x84.txt"), P("%C3%A4.txt", "\xc3\xa4.txt"));
    /* a%41.txt is not a part name: nothing is listed under it, and aA.txt (unlisted, txt has a Default) is refused */
    ROW(APPXPKG_E_TABLE_NO_FILE, P("aA.txt", NULL), P("b.txt", "b.txt"));
    ROW(APPXPKG_E_TABLE_NO_ENTRY, P("a%41.txt", "aA.txt"));
    ROW(APPXPKG_E_FILE_IS_DIRECTORY, P("a", "a"), P("a/b", "a\\b"));
    /* the signature check refuses names equal in ASCII case already: no table */
    ROW(APPXPKG_E_CONTAINER, P("a.txt", "a.txt"), P("A.TXT", "A.TXT"));
#undef ROW
#undef P

    /* a bundle is not read as a package */
    {
        struct source src;
        DWORD size;

        data = build(payload, 1, NULL, 1, &size);
        memset(&src, 0, sizeof(src));
        src.mem = data;
        src.size = size;
        opened = appxpkg_open_package(&pkg, &src);
        ok(opened, "the bundle is not opened\n");
        if (opened)
        {
            ok(appxpkg_read_table(&pkg, (ULONGLONG)1 << 40, &table) == APPXPKG_E_BUNDLE, "a bundle's table read\n");
            appxpkg_free_package(&pkg);
        }
        free(data);
    }
}

/* ---- the manifest ---- */

/* the default manifest with FROM replaced by TO (each at most once; NULL: unchanged) */
static char *manifest_with(const char *from, const char *to, const char *from2, const char *to2)
{
    char *m = malloc(sizeof(default_manifest) + (to ? strlen(to) : 0) + (to2 ? strlen(to2) : 0) + 1), *p;

    strcpy(m, default_manifest);
    if (from && (p = strstr(m, from)))
    {
        memmove(p + strlen(to), p + strlen(from), strlen(p + strlen(from)) + 1);
        memcpy(p, to, strlen(to));
    }
    else if (from) ok(0, "'%s' not in the manifest\n", from);
    if (from2 && (p = strstr(m, from2)))
    {
        memmove(p + strlen(to2), p + strlen(from2), strlen(p + strlen(from2)) + 1);
        memcpy(p, to2, strlen(to2));
    }
    else if (from2) ok(0, "'%s' not in the manifest\n", from2);
    return m;
}

static const struct appxpkg_table *manifest_table;

/* OUT (optional) keeps the manifest; then *BUFFER receives its bytes, which the caller frees after it */
static DWORD manifest_row(const char *from, const char *to, const char *from2, const char *to2,
                          struct appxpkg_manifest *out, char **buffer)
{
    char *m = manifest_with(from, to, from2, to2);
    struct appxpkg_manifest local;
    DWORD status;

    status = appxpkg_parse_manifest(m, strlen(m), manifest_table, system_version, out ? out : &local);
    if (!status && !out) appxpkg_free_manifest(&local);
    if (!out || status) free(m);
    else *buffer = m;
    return status;
}

/* N copies of UNIT, in a static buffer */
static const char *repeat(const char *unit, DWORD n)
{
    static char buf[20000];
    DWORD i, len = strlen(unit);

    for (i = 0; i < n && (i + 1) * len < sizeof(buf); i++) memcpy(buf + i * len, unit, len);
    buf[i * len] = 0;
    return buf;
}

static BOOL str_is(struct appxpkg_string s, const char *t)
{
    return s.len == strlen(t) && !memcmp(s.text, t, s.len);
}

static void test_manifest(void)
{
    static const char app[] = "<Application Id=\"App\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">";
    static const char exts[] =
        "<Application Id=\"App\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
        "<Extensions><uap:Extension Category=\"windows.protocol\"><uap:Protocol Name=\"Test-App+x.y\"/></uap:Extension>"
        "<uap5:Extension xmlns:uap5=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/5\" "
        "Category=\"windows.appExecutionAlias\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
        "<uap5:AppExecutionAlias><uap5:ExecutionAlias Alias=\"tool.exe\"/></uap5:AppExecutionAlias></uap5:Extension>"
        "<uap:Extension Category=\"windows.fileTypeAssociation\"><uap:FileTypeAssociation Name=\"tooldoc\">"
        "<uap:SupportedFileTypes><uap:FileType>.tdoc</uap:FileType><uap:FileType ContentType=\"x\"> .tdx </uap:FileType>"
        "</uap:SupportedFileTypes></uap:FileTypeAssociation></uap:Extension>"
        "<uap:Extension Category=\"windows.startupTask\"><uap:StartupTask TaskId=\"ToolStart\" Enabled=\"false\"/>"
        "</uap:Extension></Extensions>";
    struct appxpkg_table table;
    struct appxpkg_manifest m;
    struct package pkg;
    BYTE *data;
    BOOL opened;
    DWORD status, i;
    char *many, *p;

    status = table_of(payload, ARRAY(payload), (ULONGLONG)1 << 40, &opened, &pkg, &data, &table);
    ok(!status, "no table: %lu\n", status);
    if (status) return;
    manifest_table = &table;

    /* the manifest of the package, read from it */
    status = appxpkg_read_manifest(&pkg, &table, system_version, &m);
    ok(status == APPXPKG_OK, "status %lu\n", status);
    if (!status)
    {
        ok(str_is(m.name, "Test.App") && str_is(m.publisher, "CN=Test") && !m.resource_id.len, "identity\n");
        ok(m.version[0] == 1 && m.version[1] == 2 && m.version[2] == 3 && m.version[3] == 4, "version\n");
        ok(m.architecture == APPXPKG_ARCH_X64, "architecture %lu\n", m.architecture);
        ok(str_is(m.display_name, "Test") && str_is(m.publisher_display_name, "Test") &&
           str_is(m.logo, "Assets\\Logo.png"), "properties\n");
        ok(m.min_version[0] == 10 && m.min_version[2] == 17763, "min version %u.%u.%u.%u\n", m.min_version[0],
           m.min_version[1], m.min_version[2], m.min_version[3]);
        ok(m.full_trust_capability && m.capabilities == 1, "capabilities %lu\n", m.capabilities);
        ok(m.application_count == 1 && str_is(m.applications[0].id, "App") &&
           str_is(m.applications[0].executable, "app\\Tool.exe") && str_is(m.applications[0].display_name, "Tool") &&
           m.applications[0].file == appxpkg_find_file(&table, L"app\\tool.exe", 12), "application\n");
        ok(m.extension_count == 0, "%lu extensions\n", m.extension_count);
        appxpkg_free_manifest(&m);
    }

    /* an alias whose Executable is not usable (not a file of the package, no .exe, a bad path) is taken, without a target: no
     * alias file is made for it (R69 H16: not a new refusal) */
    {
        static const char *const bad[] = { "app\\Missing.exe", "app\\a.txt", "..\\Tool.exe", "" };
        char text[1024];
        DWORD k;

        for (k = 0; k < ARRAY(bad); k++)
        {
            _snprintf(text, sizeof(text),
                "<Application Id=\"App\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\"><Extensions>"
                "<uap5:Extension xmlns:uap5=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/5\" "
                "Category=\"windows.appExecutionAlias\" Executable=\"%s\" EntryPoint=\"Windows.FullTrustApplication\">"
                "<uap5:AppExecutionAlias><uap5:ExecutionAlias Alias=\"tool.exe\"/></uap5:AppExecutionAlias></uap5:Extension></Extensions>",
                bad[k]);
            status = manifest_row(app, text, NULL, NULL, &m, &p);
            ok(status == APPXPKG_OK, "alias target '%s': status %lu\n", bad[k], status);
            if (!status)
            {
                ok(m.extension_count == 1 && m.extensions[0].kind == APPXPKG_EXTENSION_ALIAS && str_is(m.extensions[0].name, "tool.exe") &&
                   !m.extensions[0].value.len, "alias target '%s': %lu extensions, value length %lu\n", bad[k], m.extension_count,
                   m.extension_count ? m.extensions[0].value.len : 0);
                appxpkg_free_manifest(&m);
                free(p);
            }
        }
    }

    /* the extensions stage 1 records */
    status = manifest_row(app, exts, NULL, NULL, &m, &p);
    ok(status == APPXPKG_OK, "extensions: status %lu\n", status);
    if (!status)
    {
        ok(m.extension_count == 6, "%lu extensions\n", m.extension_count);
        if (m.extension_count == 6)
        {
            ok(m.extensions[0].kind == APPXPKG_EXTENSION_PROTOCOL && str_is(m.extensions[0].name, "test-app+x.y"),
               "protocol %.*s\n", (int)m.extensions[0].name.len, m.extensions[0].name.text);
            ok(m.extensions[1].kind == APPXPKG_EXTENSION_ALIAS && str_is(m.extensions[1].name, "tool.exe") &&
               str_is(m.extensions[1].value, "app\\Tool.exe"), "alias\n");
            ok(m.extensions[2].kind == APPXPKG_EXTENSION_FILE_TYPES && str_is(m.extensions[2].name, "tooldoc"), "fta\n");
            ok(m.extensions[3].kind == APPXPKG_EXTENSION_FILE_TYPE && str_is(m.extensions[3].name, ".tdoc"), "type\n");
            ok(m.extensions[4].kind == APPXPKG_EXTENSION_FILE_TYPE && str_is(m.extensions[4].name, ".tdx"), "type 2\n");
            ok(m.extensions[5].kind == APPXPKG_EXTENSION_STARTUP_TASK && str_is(m.extensions[5].name, "ToolStart") &&
               !(m.extensions[5].flags & APPXPKG_EXT_ENABLED), "startup task\n");
            ok(m.extensions[0].application == 0 && m.extensions[5].application == 0, "application index\n");
        }
        appxpkg_free_manifest(&m);
        free(p);
    }

#define M(expected, from, to) do { status = manifest_row(from, to, NULL, NULL, NULL, NULL); \
    ok(status == (expected), "line %d: status %lu, expected %lu\n", __LINE__, status, (DWORD)(expected)); } while (0)
#define M2(expected, from, to, from2, to2) do { status = manifest_row(from, to, from2, to2, NULL, NULL); \
    ok(status == (expected), "line %d: status %lu, expected %lu\n", __LINE__, status, (DWORD)(expected)); } while (0)

    /* taken: the desktop runtime behaviour, a medium trust level, Universal, x86 and neutral, a resource id, text
     * split by a comment, references */
    /* packagedClassicApp needs a newer Windows (measured: refused with the "newer version" answer, row P08v) */
    M2(APPXPKG_E_MANIFEST_MIN_VERSION, "EntryPoint=\"Windows.FullTrustApplication\"",
       "xmlns:uap10=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/10\" uap10:RuntimeBehavior=\"packagedClassicApp\" "
       "uap10:TrustLevel=\"mediumIL\"", NULL, NULL);
    M2(APPXPKG_OK, "EntryPoint=\"Windows.FullTrustApplication\"",
       "xmlns:uap10=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/10\" uap10:RuntimeBehavior=\"win32App\" "
       "uap10:TrustLevel=\"mediumIL\"", NULL, NULL);
    M(APPXPKG_OK, "EntryPoint=\"Windows.FullTrustApplication\"",
      "xmlns:u=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/10\" u:RuntimeBehavior=\"win32App\"");
    M(APPXPKG_OK, "Windows.Desktop", "Windows.Universal");
    M(APPXPKG_OK, "ProcessorArchitecture=\"x64\"", "ProcessorArchitecture=\"x86\"");
    M(APPXPKG_OK, " ProcessorArchitecture=\"x64\"", " ResourceId=\"res-1.x\"");
    M(APPXPKG_OK, "<DisplayName>Test</DisplayName>", "<DisplayName>Te<!-- c -->st &amp; &#x41;</DisplayName>");
    M(APPXPKG_OK, "<DisplayName>Test</DisplayName>", "<DisplayName>ms-resource:AppName</DisplayName>");
    M(APPXPKG_OK, "<Properties>", "<Properties><Framework>false</Framework><ResourcePackage> 0 </ResourcePackage>");
    M(APPXPKG_OK, "Executable=\"app\\Tool.exe\"", "Executable=\"APP\\tool.EXE\"");
    M(APPXPKG_OK, "MinVersion=\"10.0.17763.0\"", "MinVersion=\"10.0.19045.0\"");

    /* not a manifest the reader takes */
    M(APPXPKG_E_MANIFEST_XML, "</Package>", "</Packag>");
    M(APPXPKG_E_MANIFEST_XML, "<Resources>", "<!DOCTYPE x><Resources>");
    M(APPXPKG_E_MANIFEST_XML, "<DisplayName>Test", "<DisplayName>Test]]>");
    M(APPXPKG_E_MANIFEST_XML, "<DisplayName>Test", "<DisplayName>Test&bad;");
    M(APPXPKG_E_MANIFEST_ROOT, "foundation/windows10\" xmlns:uap", "foundation/windows11\" xmlns:uap");
    M(APPXPKG_E_MANIFEST_ROOT, "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\"",
      "<Package xmlns=\"http://schemas.microsoft.com/appx/2010/manifest\"");
    /* identity */
    M(APPXPKG_E_MANIFEST_IDENTITY, "Version=\"1.2.3.4\"", "Version=\"1.2.3\"");
    M(APPXPKG_E_MANIFEST_IDENTITY, "Version=\"1.2.3.4\"", "Version=\"1.2.3.65536\"");
    M(APPXPKG_E_MANIFEST_IDENTITY, "Version=\"1.2.3.4\"", "Version=\"1.02.3.4\"");
    M(APPXPKG_E_MANIFEST_IDENTITY, "Name=\"Test.App\"", "Name=\"Te\"");
    M(APPXPKG_E_MANIFEST_IDENTITY, "Name=\"Test.App\"", "Name=\"Test_App\"");
    M(APPXPKG_E_MANIFEST_IDENTITY, "Publisher=\"CN=Test\"", "Publisher=\"\"");
    /* the key names of the Publisher are the canonical spellings (measured on Windows 10: cn=, o=, c=, POSTALCODE=, DESCRIPTION=, Street= and
     * an unquoted '=' in a value are an invalid manifest, 0x80080204 for an elevated caller; PostalCode=, Description=, STREET= and a quoted '='
     * install) */
    M(APPXPKG_OK, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, O=Org, C=US\"");
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"cn=Test, o=Org, c=US\"");
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, o=Org\"");
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, oid.2.5.4.15=x\"");
    M(APPXPKG_OK, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, PostalCode=12345, C=US\"");
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, POSTALCODE=12345, C=US\"");
    M(APPXPKG_OK, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, STREET=Main 1, C=US\"");
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, Street=Main 1, C=US\"");
    M(APPXPKG_OK, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, Description=desc, C=US\"");
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, DESCRIPTION=desc, C=US\"");
    M(APPXPKG_OK, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, POBox=1, Phone=2, X21Address=3, dnQualifier=q, SERIALNUMBER=4\"");
    M(APPXPKG_OK, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, SN=a, G=b, I=c, T=d, S=e, L=f, OU=g, E=h, DC=i\"");
    M(APPXPKG_OK, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, OID.2.5.4.15=lower, OID.1.3.6.1.4.1.311.60.2.1.3=XX\"");
    /* the aliases of crypt32's table are not measured and not taken (VERIFY ON ORACLE) */
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, ST=State\"");
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, Email=a@b\"");
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, OID.=x\"");
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, OID.2..5=x\"");
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, X=y\"");
    M(APPXPKG_OK, "Publisher=\"CN=Test\"", "Publisher=\"CN=&quot;a, b=c&quot; , O=lower value, OID.2.5.4.15=lower\"");
    M(APPXPKG_OK, "Publisher=\"CN=Test\"", "Publisher=\"CN=&quot;a=b&quot;, O=x, C=US\"");
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"CN=a=b, O=x, C=US\"");
    /* A backslash does not escape a separator (neither in the string reader of crypt32 nor here): "O=Foo\, inc" is a value "Foo\" and a
     * component " inc" that has no key, which is refused as an invalid manifest. Intended; what Windows does with it is VERIFY ON ORACLE. */
    M(APPXPKG_E_MANIFEST_PUBLISHER_KEY, "Publisher=\"CN=Test\"", "Publisher=\"CN=Test, O=Foo\\, inc\"");
    M(APPXPKG_E_MANIFEST_IDENTITY, "ProcessorArchitecture=\"x64\"", "ProcessorArchitecture=\"X64\"");
    M(APPXPKG_E_MANIFEST_IDENTITY, "<Properties>", "<Identity Name=\"Other\" Publisher=\"CN=x\" Version=\"1.0.0.0\"/><Properties>");
    M(APPXPKG_E_MANIFEST_IDENTITY, "<Identity Name", "<Identityx Name");
    M(APPXPKG_E_MANIFEST_ARCHITECTURE, "ProcessorArchitecture=\"x64\"", "ProcessorArchitecture=\"arm64\"");
    M(APPXPKG_E_MANIFEST_ARCHITECTURE, "ProcessorArchitecture=\"x64\"", "ProcessorArchitecture=\"arm\"");
    /* properties */
    M(APPXPKG_E_MANIFEST_FRAMEWORK, "<Properties>", "<Properties><Framework>true</Framework>");
    M(APPXPKG_E_MANIFEST_RESOURCE_PACKAGE, "<Properties>", "<Properties><ResourcePackage>1</ResourcePackage>");
    M(APPXPKG_E_MANIFEST_PROPERTIES, "<DisplayName>Test</DisplayName>", "");
    M(APPXPKG_E_MANIFEST_PROPERTIES, "<DisplayName>Test</DisplayName>", "<DisplayName> </DisplayName>");
    M(APPXPKG_E_MANIFEST_PROPERTIES, "<Properties>", "<Properties><Framework>yes</Framework>");
    M(APPXPKG_E_MANIFEST_LOGO, "<Logo>Assets\\Logo.png</Logo>", "<Logo>..\\Logo.png</Logo>");
    M(APPXPKG_E_MANIFEST_LOGO, "Square44x44Logo=\"Assets\\Square44x44Logo.png\"", "Square44x44Logo=\"C:\\x.png\"");
    /* dependencies */
    M(APPXPKG_E_MANIFEST_DEPENDENCY, "</Dependencies>", "<PackageDependency Name=\"Microsoft.VCLibs.140.00\" "
      "MinVersion=\"14.0.0.0\" Publisher=\"CN=Microsoft Corporation\"/></Dependencies>");
    M(APPXPKG_E_MANIFEST_MIN_VERSION, "MinVersion=\"10.0.17763.0\"", "MinVersion=\"10.0.22000.0\"");
    /* P08i (measured): both versions with a part above 65535 */
    M(APPXPKG_E_MANIFEST_MIN_VERSION, "MinVersion=\"10.0.17763.0\" MaxVersionTested=\"10.0.19041.0\"", "MinVersion=\"10.0.99999.0\" MaxVersionTested=\"10.0.99999.0\"");
    M(APPXPKG_E_MANIFEST_MIN_VERSION, "MinVersion=\"10.0.17763.0\" MaxVersionTested=\"10.0.19041.0\"", "MinVersion=\"10.0.65536.0\" MaxVersionTested=\"10.0.65536.0\"");
    /* not measured, still refused: six digits, a negative or signed part */
    M(APPXPKG_E_MANIFEST_DEVICE_FAMILY, "MinVersion=\"10.0.17763.0\" MaxVersionTested=\"10.0.19041.0\"", "MinVersion=\"10.0.100000.0\" MaxVersionTested=\"10.0.100000.0\"");
    M(APPXPKG_E_MANIFEST_DEVICE_FAMILY, "MinVersion=\"10.0.17763.0\" MaxVersionTested=\"10.0.19041.0\"", "MinVersion=\"10.0.-1.0\" MaxVersionTested=\"10.0.19041.0\"");
    M(APPXPKG_E_MANIFEST_DEVICE_FAMILY, "Windows.Desktop", "Windows.Xbox");
    M(APPXPKG_E_MANIFEST_DEVICE_FAMILY, "MinVersion=\"10.0.17763.0\"", "MinVersion=\"10.0\"");
    /* applications */
    M(APPXPKG_E_MANIFEST_EXECUTABLE_MISSING, "Executable=\"app\\Tool.exe\"", "Executable=\"app\\Other.exe\"");
    M(APPXPKG_E_MANIFEST_EXECUTABLE_MISSING, "Executable=\"app\\Tool.exe\"", "Executable=\"Tool.exe\"");
    M(APPXPKG_E_MANIFEST_EXECUTABLE, "Executable=\"app\\Tool.exe\"", "Executable=\"..\\Tool.exe\"");
    M(APPXPKG_E_MANIFEST_EXECUTABLE, "Executable=\"app\\Tool.exe\"", "Executable=\"C:\\Windows\\notepad.exe\"");
    M(APPXPKG_E_MANIFEST_EXECUTABLE, "Executable=\"app\\Tool.exe\"", "Executable=\"Assets\\Logo.png\"");
    M(APPXPKG_E_MANIFEST_APPLICATION, "Executable=\"app\\Tool.exe\" ", "");
    M(APPXPKG_E_MANIFEST_APPLICATION, "Id=\"App\"", "Id=\"1App\"");
    M(APPXPKG_E_MANIFEST_APPLICATION, "</Application>", "</Application><Application Id=\"app\" "
      "Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\"/>");
    M(APPXPKG_OK, "EntryPoint=\"Windows.FullTrustApplication\"", "EntryPoint=\"Tool.App\"");
    M(APPXPKG_E_MANIFEST_UWP, "EntryPoint=\"Windows.FullTrustApplication\"", "");
    M(APPXPKG_E_MANIFEST_UWP, "EntryPoint=\"Windows.FullTrustApplication\"",
      "xmlns:uap10=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/10\" uap10:RuntimeBehavior=\"windowsApp\"");
    M(APPXPKG_E_MANIFEST_APPCONTAINER, "EntryPoint=\"Windows.FullTrustApplication\"",
      "EntryPoint=\"Windows.FullTrustApplication\" xmlns:uap10=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/10\" "
      "uap10:TrustLevel=\"appContainer\"");
    M(APPXPKG_E_MANIFEST_FULL_TRUST, "<rescap:Capability Name=\"runFullTrust\"/>", "<Capability Name=\"internetClient\"/>");
    /* extensions */
    M(APPXPKG_OK, app, "<Application Id=\"App\" Executable=\"app\\Tool.exe\" "
      "EntryPoint=\"Windows.FullTrustApplication\"><Extensions><uap:Extension Category=\"windows.protocol\">"
      "<uap:Protocol Name=\"HTTP\"/></uap:Extension></Extensions>");
    M(APPXPKG_OK, app, "<Application Id=\"App\" Executable=\"app\\Tool.exe\" "
      "EntryPoint=\"Windows.FullTrustApplication\"><Extensions><uap:Extension Category=\"windows.protocol\">"
      "<uap:Protocol Name=\"ms-settings\"/></uap:Extension></Extensions>");
    M(APPXPKG_E_MANIFEST_PROTOCOL, app, "<Application Id=\"App\" Executable=\"app\\Tool.exe\" "
      "EntryPoint=\"Windows.FullTrustApplication\"><Extensions><uap:Extension Category=\"windows.protocol\">"
      "<uap:Protocol Name=\"1abc\"/></uap:Extension></Extensions>");
    M(APPXPKG_E_MANIFEST_PROTOCOL, app, "<Application Id=\"App\" Executable=\"app\\Tool.exe\" "
      "EntryPoint=\"Windows.FullTrustApplication\"><Extensions><uap:Extension Category=\"windows.protocol\">"
      "<uap:Protocol Name=\"a:b\"/></uap:Extension></Extensions>");
    M(APPXPKG_E_MANIFEST_EXTENSION, app, "<Application Id=\"App\" Executable=\"app\\Tool.exe\" "
      "EntryPoint=\"Windows.FullTrustApplication\"><Extensions><uap:Extension Category=\"windows.appExecutionAlias\">"
      "<uap:AppExecutionAlias><uap:ExecutionAlias Alias=\"dir\\tool.exe\"/></uap:AppExecutionAlias></uap:Extension>"
      "</Extensions>");
    M(APPXPKG_E_MANIFEST_EXTENSION, app, "<Application Id=\"App\" Executable=\"app\\Tool.exe\" "
      "EntryPoint=\"Windows.FullTrustApplication\"><Extensions><uap:Extension/></Extensions>");
    /* an element inside a text value: its text would not be in the value read */
    M(APPXPKG_E_MANIFEST_PROPERTIES, "<DisplayName>Test</DisplayName>",
      "<DisplayName>Te<x:b xmlns:x=\"urn:x\">HIDDEN</x:b>st</DisplayName>");
    M(APPXPKG_E_MANIFEST_PROPERTIES, "<Logo>Assets\\Logo.png</Logo>", "<Logo>Assets\\<b/>Logo.png</Logo>");
    M(APPXPKG_E_MANIFEST_EXTENSION, app, "<Application Id=\"App\" Executable=\"app\\Tool.exe\" "
      "EntryPoint=\"Windows.FullTrustApplication\"><Extensions><uap:Extension Category=\"windows.fileTypeAssociation\">"
      "<uap:FileTypeAssociation Name=\"tooldoc\"><uap:SupportedFileTypes><uap:FileType>.a<x/>b</uap:FileType>"
      "</uap:SupportedFileTypes></uap:FileTypeAssociation></uap:Extension></Extensions>");
    /* file types and association names become registry keys: no key separator, no control character */
    {
        static const char *const types[] = { ".x\\shell\\open\\command", ".a/b", ".a\tb", ".a:b", ".a|b" };
        static const char *const names[] = { "a\\b", "a/b", "a&#9;b", "a*b" };
        char row[600];

        for (i = 0; i < ARRAY(types) + ARRAY(names) + 1; i++)
        {
            sprintf(row, "<Application Id=\"App\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
                    "<Extensions><uap:Extension Category=\"windows.fileTypeAssociation\"><uap:FileTypeAssociation "
                    "Name=\"%s\"><uap:SupportedFileTypes><uap:FileType>%s</uap:FileType></uap:SupportedFileTypes>"
                    "</uap:FileTypeAssociation></uap:Extension></Extensions>",
                    i >= ARRAY(types) && i < ARRAY(types) + ARRAY(names) ? names[i - ARRAY(types)] : "tooldoc",
                    i < ARRAY(types) ? types[i] : ".tar.gz");
            status = manifest_row(app, row, NULL, NULL, NULL, NULL);
            ok(status == (i < ARRAY(types) + ARRAY(names) ? APPXPKG_E_MANIFEST_EXTENSION : APPXPKG_OK),
               "file type row %lu: status %lu\n", i, status);
        }
    }
    /* limits */
    many = malloc(110 * 120 + sizeof(default_manifest));
    p = many + sprintf(many, "<Applications>");
    for (i = 0; i < APPXPKG_MAX_APPLICATIONS + 1; i++)
        p += sprintf(p, "<Application Id=\"A%lu\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\"/>", i);
    p += sprintf(p, "</Applications></Package>");
    M(APPXPKG_E_MANIFEST_LIMIT, "<Applications><Application Id=\"App\" Executable=\"app\\Tool.exe\" "
      "EntryPoint=\"Windows.FullTrustApplication\"><uap:VisualElements DisplayName=\"Tool\" Description=\"d\" "
      "BackgroundColor=\"transparent\" Square150x150Logo=\"Assets\\Square150x150Logo.png\" "
      "Square44x44Logo=\"Assets\\Square44x44Logo.png\"/></Application></Applications></Package>", many);
    free(many);

    /* the deepest element the walker reports: an empty one at depth 32 (the root is at 0) is taken and changes
     * nothing that was read before it; one level more, or a start tag there, is refused */
    many = malloc(64 * 16 + 200);
    for (i = 0; i < 3; i++)
    {
        DWORD k, levels = i == 2 ? 32 : 31;

        p = many;
        for (k = 0; k < levels; k++) p += sprintf(p, "<w%lu>", k);
        p += sprintf(p, i == 1 ? "<deep></deep>" : "<deep/>");
        for (k = levels; k-- > 0;) p += sprintf(p, "</w%lu>", k);
        sprintf(p, "</Package>");
        status = manifest_row("</Package>", many, NULL, NULL, NULL, NULL);
        ok(status == (i ? APPXPKG_E_MANIFEST_XML : APPXPKG_OK), "depth row %lu: status %lu\n", i, status);
    }
    p = many;
    for (i = 0; i < 31; i++) p += sprintf(p, "<w%lu>", i);
    p += sprintf(p, "<deep/>");
    for (i = 31; i-- > 0;) p += sprintf(p, "</w%lu>", i);
    sprintf(p, "<Identity Name=\"Second\" Publisher=\"CN=x\" Version=\"2.0.0.0\"/></Package>");
    M(APPXPKG_E_MANIFEST_IDENTITY, "</Package>", many);
    free(many);

    /* every limit at its boundary: the last value taken and the first refused (lengths in characters: a two-byte
     * UTF-8 character counts once) */
    many = malloc(200000);
    for (i = 0; i < 2; i++)
    {
        DWORD k;

        sprintf(many, "Name=\"%s\"", repeat("a", 50 + i));
        M(i ? APPXPKG_E_MANIFEST_IDENTITY : APPXPKG_OK, "Name=\"Test.App\"", many);
        sprintf(many, "Publisher=\"CN=%s\"", repeat("\xc3\xa4", 8192 - 3 + i));
        M(i ? APPXPKG_E_MANIFEST_IDENTITY : APPXPKG_OK, "Publisher=\"CN=Test\"", many);
        sprintf(many, " ResourceId=\"%s\"/>", repeat("r", 30 + i));
        M(i ? APPXPKG_E_MANIFEST_IDENTITY : APPXPKG_OK, "/><Properties>", strcat(many, "<Properties>"));
        sprintf(many, "Id=\"%s\"", repeat("A", 64 + i));
        M(i ? APPXPKG_E_MANIFEST_APPLICATION : APPXPKG_OK, "Id=\"App\"", many);
        sprintf(many, "<DisplayName>%s</DisplayName>", repeat("\xc3\xa4", 256 + i));
        M(i ? APPXPKG_E_MANIFEST_PROPERTIES : APPXPKG_OK, "<DisplayName>Test</DisplayName>", many);
        sprintf(many, "DisplayName=\"%s\"", repeat("\xc3\xa4", 256 + i));
        M(i ? APPXPKG_E_MANIFEST_LIMIT : APPXPKG_OK, "DisplayName=\"Tool\"", many);
        /* a protocol of 39 characters and of 40, of 2 and of 1 */
        for (k = 0; k < 2; k++)
        {
            sprintf(many, "<Application Id=\"App\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
                    "<Extensions><uap:Extension Category=\"windows.protocol\"><uap:Protocol Name=\"%s\"/></uap:Extension>"
                    "</Extensions>", repeat("p", k ? 2 - i : 39 + i));
            M(i ? APPXPKG_E_MANIFEST_PROTOCOL : APPXPKG_OK, app, many);
        }
        /* a file type of 64 characters and an association name of 100, and one more each */
        for (k = 0; k < 2; k++)
        {
            char type[80];

            sprintf(type, ".%s", repeat("t", k ? 63 : 63 + i));
            sprintf(many, "<Application Id=\"App\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
                    "<Extensions><uap:Extension Category=\"windows.fileTypeAssociation\"><uap:FileTypeAssociation "
                    "Name=\"%s\"><uap:SupportedFileTypes><uap:FileType>%s</uap:FileType></uap:SupportedFileTypes>"
                    "</uap:FileTypeAssociation></uap:Extension></Extensions>", repeat("n", k ? 100 + i : 100), type);
            M(i ? APPXPKG_E_MANIFEST_EXTENSION : APPXPKG_OK, app, many);
        }
        /* 1000 extensions and 1001, 1000 capabilities and 1001 (one is runFullTrust) */
        p = many + sprintf(many, "%s<Extensions>", app);
        for (k = 0; k < APPXPKG_MAX_EXTENSIONS + i; k++)
            p += sprintf(p, "<uap:Extension Category=\"windows.startupTask\"><uap:StartupTask TaskId=\"t%lu\"/></uap:Extension>", k);
        sprintf(p, "</Extensions>");
        M(i ? APPXPKG_E_MANIFEST_LIMIT : APPXPKG_OK, app, many);
        p = many + sprintf(many, "<Capabilities><rescap:Capability Name=\"runFullTrust\"/>");
        for (k = 1; k < APPXPKG_MAX_CAPABILITIES + i; k++) p += sprintf(p, "<Capability Name=\"internetClient\"/>");
        sprintf(p, "</Capabilities>");
        M(i ? APPXPKG_E_MANIFEST_LIMIT : APPXPKG_OK, "<Capabilities><rescap:Capability Name=\"runFullTrust\"/></Capabilities>",
          many);
        /* 100 applications (the limit is refused at 101 above) */
        if (!i)
        {
            p = many + sprintf(many, "<Applications>");
            for (k = 0; k < APPXPKG_MAX_APPLICATIONS; k++)
                p += sprintf(p, "<Application Id=\"A%lu\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\"/>", k);
            sprintf(p, "</Applications></Package>");
            M(APPXPKG_OK, "<Applications><Application Id=\"App\" Executable=\"app\\Tool.exe\" "
              "EntryPoint=\"Windows.FullTrustApplication\"><uap:VisualElements DisplayName=\"Tool\" Description=\"d\" "
              "BackgroundColor=\"transparent\" Square150x150Logo=\"Assets\\Square150x150Logo.png\" "
              "Square44x44Logo=\"Assets\\Square44x44Logo.png\"/></Application></Applications></Package>", many);
        }
        /* 64 attributes on an element (the walker's cap for any document) and 65: the root has 4 */
        p = many + sprintf(many, " IgnorableNamespaces=\"uap rescap\"");
        for (k = 0; k < 60 + i; k++) p += sprintf(p, " a%lu=\"v\"", k);
        M(i ? APPXPKG_E_MANIFEST_XML : APPXPKG_OK, " IgnorableNamespaces=\"uap rescap\"", many);
    }
    free(many);
#undef M
#undef M2

    appxpkg_free_table(&table);
    appxpkg_free_package(&pkg);
    free(data);
}

/* ---- the shapes of a real desktop installer's manifest (stage 1): written here, the element shapes of the measured
 * inventory (P21), not a copy of any vendor file ---- */

static const char shapes_manifest[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n"
    "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\""
    " xmlns:uap=\"http://schemas.microsoft.com/appx/manifest/uap/windows10\""
    " xmlns:uap3=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/3\""
    " xmlns:uap5=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/5\""
    " xmlns:uap10=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/10\""
    " xmlns:desktop=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10\""
    " xmlns:desktop2=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10/2\""
    " xmlns:desktop6=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10/6\""
    " xmlns:virtualization=\"http://schemas.microsoft.com/appx/manifest/virtualization/windows10\""
    " xmlns:rescap=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities\""
    " IgnorableNamespaces=\"uap uap3 uap5 uap10 desktop desktop2 desktop6 virtualization rescap\">"
    "<Identity Name=\"Example.Shapes\" Version=\"2.3.4.0\" ProcessorArchitecture=\"x64\""
    " Publisher=\"CN=Example Corp, O=Example Corp, L=Town, S=State, C=US, SERIALNUMBER=1234567,"
    " OID.2.5.4.15=Private Organization, OID.1.3.6.1.4.1.311.60.2.1.3=US\"/>"
    "<Properties><DisplayName>Shapes</DisplayName><PublisherDisplayName>Example</PublisherDisplayName>"
    "<Logo>Assets\\Logo.png</Logo><desktop6:RegistryWriteVirtualization>disabled</desktop6:RegistryWriteVirtualization>"
    "<virtualization:RegistryWriteVirtualization><virtualization:ExcludedKeys>"
    "<virtualization:ExcludedKey>HKEY_CURRENT_USER\\Software\\Example</virtualization:ExcludedKey>"
    "</virtualization:ExcludedKeys></virtualization:RegistryWriteVirtualization></Properties>"
    "<Dependencies><TargetDeviceFamily Name=\"Windows.Desktop\" MinVersion=\"10.0.19041.0\""
    " MaxVersionTested=\"10.0.22621.0\"/></Dependencies>"
    "<Resources><Resource Language=\"en-us\"/></Resources>"
    "<Capabilities><rescap:Capability Name=\"runFullTrust\"/><rescap:Capability Name=\"localSystemServices\"/>"
    "<rescap:Capability Name=\"packagedServices\"/><rescap:Capability Name=\"unvirtualizedResources\"/>"
    "<Capability Name=\"internetClient\"/></Capabilities>"
    "<Applications>"
    "<Application Id=\"Main\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
    "<uap:VisualElements DisplayName=\"Main\" Description=\"d\" BackgroundColor=\"transparent\""
    " Square150x150Logo=\"Assets\\Logo.png\" Square44x44Logo=\"Assets\\Logo.png\"/>"
    "<Extensions>"
    "<uap5:Extension Category=\"windows.startupTask\"><uap5:StartupTask TaskId=\"MainStartup\" Enabled=\"false\""
    " DisplayName=\"Main\"/></uap5:Extension>"
    "<uap:Extension Category=\"windows.protocol\"><uap:Protocol Name=\"example-shapes\" Parameters=\"-- &quot;%1&quot;\"/>"
    "</uap:Extension>"
    "<uap3:Extension Category=\"windows.appExecutionAlias\" Executable=\"app\\Tool.exe\""
    " EntryPoint=\"Windows.FullTrustApplication\"><uap3:AppExecutionAlias><desktop:ExecutionAlias Alias=\"shapes.exe\"/>"
    "</uap3:AppExecutionAlias></uap3:Extension>"
    "<desktop6:Extension Category=\"windows.service\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
    "<desktop6:Service Name=\"ExampleShapesSvc\" StartupType=\"auto\" StartAccount=\"localSystem\">"
    "<desktop6:CustomTriggers><desktop6:CustomTrigger Type=\"etw\" Id=\"x\"><desktop6:Data Type=\"string\""
    " Value=\"\\pipe\\example\"/></desktop6:CustomTrigger></desktop6:CustomTriggers></desktop6:Service>"
    "</desktop6:Extension>"
    "</Extensions></Application>"
    "<Application Id=\"Helper1\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
    "<uap:VisualElements DisplayName=\"H1\" Description=\"d\" BackgroundColor=\"transparent\" AppListEntry=\"none\""
    " Square150x150Logo=\"Assets\\Logo.png\" Square44x44Logo=\"Assets\\Logo.png\"/></Application>"
    "<Application Id=\"Helper2\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
    "<uap:VisualElements DisplayName=\"H2\" Description=\"d\" BackgroundColor=\"transparent\" AppListEntry=\"none\""
    " Square150x150Logo=\"Assets\\Logo.png\" Square44x44Logo=\"Assets\\Logo.png\"/></Application>"
    "<Application Id=\"Win1\" Executable=\"app\\Tool.exe\" uap10:RuntimeBehavior=\"win32App\" uap10:TrustLevel=\"mediumIL\">"
    "<uap:VisualElements DisplayName=\"W1\" Description=\"d\" BackgroundColor=\"transparent\" AppListEntry=\"none\""
    " Square150x150Logo=\"Assets\\Logo.png\" Square44x44Logo=\"Assets\\Logo.png\"/></Application>"
    "<Application Id=\"Win2\" Executable=\"app\\Tool.exe\" uap10:RuntimeBehavior=\"win32App\" uap10:TrustLevel=\"mediumIL\">"
    "<uap:VisualElements DisplayName=\"W2\" Description=\"d\" BackgroundColor=\"transparent\" AppListEntry=\"none\""
    " Square150x150Logo=\"Assets\\Logo.png\" Square44x44Logo=\"Assets\\Logo.png\"/></Application>"
    "</Applications>"
    "<Extensions>"
    "<desktop2:Extension Category=\"windows.firewallRules\"><desktop2:FirewallRules Executable=\"app\\Tool.exe\">"
    "<desktop2:Rule Direction=\"out\" IPProtocol=\"TCP\" Profile=\"all\"/></desktop2:FirewallRules></desktop2:Extension>"
    "<desktop2:Extension Category=\"windows.firewallRules\"><desktop2:FirewallRules Executable=\"APP\\tool.exe\">"
    "<desktop2:Rule Direction=\"in\" IPProtocol=\"UDP\" Profile=\"domain private\" LocalPortMin=\"5000\" LocalPortMax=\"5010\""
    " RemotePortMin=\"6000\" RemotePortMax=\"6001\"/>"
    "</desktop2:FirewallRules></desktop2:Extension>"
    "</Extensions></Package>";

/* the shapes manifest with FROM replaced by TO */
static DWORD shapes_row(const char *from, const char *to)
{
    char *m = malloc(sizeof(shapes_manifest) + strlen(to) + 1), *p;
    struct appxpkg_manifest out;
    DWORD status;

    p = strstr(shapes_manifest, from);
    ok(p != NULL, "'%s' is not in the shapes manifest\n", from);
    if (!p) { free(m); return 999; }
    sprintf(m, "%.*s%s%s", (int)(p - shapes_manifest), shapes_manifest, to, p + strlen(from));
    status = appxpkg_parse_manifest(m, strlen(m), manifest_table, system_version, &out);
    if (!status) appxpkg_free_manifest(&out);
    free(m);
    return status;
}

static void test_manifest_shapes(void)
{
    struct appxpkg_table table;
    struct appxpkg_manifest m;
    struct package pkg;
    BYTE *data;
    BOOL opened;
    DWORD status, i, rules = 0;
    char *copy;

    status = table_of(payload, ARRAY(payload), (ULONGLONG)1 << 40, &opened, &pkg, &data, &table);
    ok(!status, "no table: %lu\n", status);
    if (status) return;
    manifest_table = &table;

    copy = malloc(sizeof(shapes_manifest));
    memcpy(copy, shapes_manifest, sizeof(shapes_manifest));
    status = appxpkg_parse_manifest(copy, sizeof(shapes_manifest) - 1, &table, system_version, &m);
    ok(status == APPXPKG_OK, "the shapes manifest: status %lu\n", status);
    if (!status)
    {
        ok(m.application_count == 5, "%lu applications\n", m.application_count);
        if (m.application_count == 5)
        {
            ok(m.applications[0].kind == APPXPKG_APP_FULL_TRUST && m.applications[0].app_list_entry, "Main\n");
            ok(m.applications[1].kind == APPXPKG_APP_FULL_TRUST && !m.applications[1].app_list_entry, "Helper1\n");
            ok(m.applications[3].kind == APPXPKG_APP_WIN32 && !m.applications[3].app_list_entry &&
               m.applications[3].file == appxpkg_find_file(&table, L"app\\Tool.exe", 12), "Win1\n");
            ok(m.applications[4].kind == APPXPKG_APP_WIN32, "Win2\n");
        }
        ok(m.capability_set == (APPXPKG_CAP_RUN_FULL_TRUST | APPXPKG_CAP_LOCAL_SYSTEM_SERVICES | APPXPKG_CAP_PACKAGED_SERVICES |
                                APPXPKG_CAP_UNVIRTUALIZED_RESOURCES | APPXPKG_CAP_INTERNET_CLIENT),
           "capabilities 0x%lx\n", m.capability_set);
        ok(m.needs_elevation, "a service package does not need elevation\n");
        ok(m.extension_count == 6, "%lu extensions\n", m.extension_count);
        for (i = 0; i < m.extension_count; i++)
        {
            const struct appxpkg_extension *e = &m.extensions[i];

            switch (e->kind)
            {
            case APPXPKG_EXTENSION_STARTUP_TASK:
                ok(str_is(e->name, "MainStartup") && !(e->flags & APPXPKG_EXT_ENABLED) && e->application == 0, "task\n");
                break;
            case APPXPKG_EXTENSION_PROTOCOL:
                ok(str_is(e->name, "example-shapes") && e->application == 0, "protocol\n");
                break;
            case APPXPKG_EXTENSION_ALIAS:
                ok(str_is(e->name, "shapes.exe") && str_is(e->value, "app\\Tool.exe") && e->application == 0, "alias\n");
                break;
            case APPXPKG_EXTENSION_SERVICE:
                ok(str_is(e->name, "ExampleShapesSvc") && str_is(e->value, "app\\Tool.exe") &&
                   e->flags == (APPXPKG_SVC_START_AUTO | APPXPKG_SVC_LOCAL_SYSTEM) && e->application == 0,
                   "service flags 0x%lx\n", e->flags);
                break;
            case APPXPKG_EXTENSION_FIREWALL_RULE:
                ok(e->application == APPXPKG_PACKAGE_LEVEL, "firewall rule of application %lu\n", e->application);
                if (rules++ == 0)
                    ok(str_is(e->name, "app\\Tool.exe") && e->flags == (APPXPKG_FW_OUT | APPXPKG_FW_TCP | APPXPKG_FW_DOMAIN |
                       APPXPKG_FW_PRIVATE | APPXPKG_FW_PUBLIC) && e->port_min == 0 && e->port_max == 65535 &&
                       e->remote_min == 0 && e->remote_max == 65535,
                       "rule 1 flags 0x%lx ports %u-%u remote %u-%u\n", e->flags, e->port_min, e->port_max,
                       e->remote_min, e->remote_max);
                else
                    ok(e->flags == (APPXPKG_FW_IN | APPXPKG_FW_UDP | APPXPKG_FW_DOMAIN | APPXPKG_FW_PRIVATE) &&
                       e->port_min == 5000 && e->port_max == 5010 && e->remote_min == 6000 && e->remote_max == 6001,
                       "rule 2 flags 0x%lx ports %u-%u remote %u-%u\n", e->flags, e->port_min, e->port_max,
                       e->remote_min, e->remote_max);
                break;
            default:
                ok(0, "extension %lu of kind %lu\n", i, e->kind);
            }
        }
        ok(rules == 2, "%lu firewall rules\n", rules);
        appxpkg_free_manifest(&m);
    }
    else free(copy);

#define SH(expected, from, to) do { status = shapes_row(from, to); \
    ok(status == (expected), "line %d: status %lu, expected %lu\n", __LINE__, status, (DWORD)(expected)); } while (0)
    /* capabilities: only the handled ones */
    SH(APPXPKG_E_MANIFEST_CAPABILITY, "<Capability Name=\"internetClient\"/>", "<Capability Name=\"webcam\"/>");
    SH(APPXPKG_E_MANIFEST_CAPABILITY, "<Capability Name=\"internetClient\"/>", "<DeviceCapability Name=\"microphone\"/>");
    SH(APPXPKG_E_MANIFEST_CAPABILITY, "<Capability Name=\"internetClient\"/>", "<uap:Capability Name=\"documentsLibrary\"/>");
    SH(APPXPKG_E_MANIFEST_CAPABILITY, "<Capability Name=\"internetClient\"/>", "<rescap:Capability Name=\"internetClient\"/>");
    SH(APPXPKG_E_MANIFEST_CAPABILITY, "<Capability Name=\"internetClient\"/>", "<Capability Name=\"runFullTrust\"/>");
    SH(APPXPKG_OK, "<Capability Name=\"internetClient\"/>",
      "<Capability Name=\"internetClientServer\"/><Capability Name=\"privateNetworkClientServer\"/>");
    /* extension categories: only the handled ones, at application and package level */
    SH(APPXPKG_E_MANIFEST_EXTENSION_UNKNOWN, "<uap5:Extension Category=\"windows.startupTask\">",
      "<uap:Extension Category=\"windows.shareTarget\"/><uap5:Extension Category=\"windows.startupTask\">");
    SH(APPXPKG_E_MANIFEST_EXTENSION_UNKNOWN, "<desktop2:Extension Category=\"windows.firewallRules\">",
      "<desktop2:Extension Category=\"windows.comServer\"/><desktop2:Extension Category=\"windows.firewallRules\">");
    SH(APPXPKG_E_MANIFEST_EXTENSION_UNKNOWN, "</Extensions></Application>",
      "<desktop2:Extension Category=\"windows.firewallRules\"/></Extensions></Application>");
    SH(APPXPKG_E_MANIFEST_EXTENSION_UNKNOWN, "<desktop2:Extension Category=\"windows.firewallRules\">",
      "<uap:Extension Category=\"windows.protocol\"/><desktop2:Extension Category=\"windows.firewallRules\">");
    /* the service */
    SH(APPXPKG_E_MANIFEST_SERVICE, "StartAccount=\"localSystem\"", "StartAccount=\"user\"");
    SH(APPXPKG_E_MANIFEST_SERVICE, "StartupType=\"auto\"", "StartupType=\"boot\"");
    SH(APPXPKG_E_MANIFEST_SERVICE, "Name=\"ExampleShapesSvc\"", "Name=\"Example\\Svc\"");
    SH(APPXPKG_E_MANIFEST_SERVICE, "Name=\"ExampleShapesSvc\"", "Name=\"\"");
    SH(APPXPKG_E_MANIFEST_SERVICE, " StartupType=\"auto\"", "");
    SH(APPXPKG_E_MANIFEST_SERVICE, "Category=\"windows.service\" Executable=\"app\\Tool.exe\"",
      "Category=\"windows.service\" Executable=\"app\\Missing.exe\"");
    SH(APPXPKG_E_MANIFEST_SERVICE, "Category=\"windows.service\" Executable=\"app\\Tool.exe\"",
      "Category=\"windows.service\" Executable=\"Assets\\Logo.png\"");
    SH(APPXPKG_E_MANIFEST_SERVICE, "Category=\"windows.service\" Executable=\"app\\Tool.exe\"",
      "Category=\"windows.service\" Executable=\"..\\app\\Tool.exe\"");
    SH(APPXPKG_E_MANIFEST_SERVICE, "Category=\"windows.service\" Executable=\"app\\Tool.exe\"", "Category=\"windows.service\"");
    SH(APPXPKG_E_MANIFEST_SERVICE, "</desktop6:Service>",
      "</desktop6:Service><desktop6:Service Name=\"Two\" StartupType=\"manual\" StartAccount=\"localService\"/>");
    /* a service extension without its Service element */
    status = manifest_row("</Application>", "<Extensions><desktop6:Extension "
                          "xmlns:desktop6=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10/6\" "
                          "Category=\"windows.service\" Executable=\"app\\Tool.exe\"/></Extensions></Application>",
                          NULL, NULL, NULL, NULL);
    ok(status == APPXPKG_E_MANIFEST_SERVICE, "service without Service: status %lu\n", status);
    SH(APPXPKG_OK, "StartupType=\"auto\" StartAccount=\"localSystem\"", "StartupType=\"manual\" StartAccount=\"networkService\"");
    /* the firewall rules */
    SH(APPXPKG_E_MANIFEST_FIREWALL, "Direction=\"out\"", "Direction=\"both\"");
    SH(APPXPKG_E_MANIFEST_FIREWALL, "IPProtocol=\"TCP\"", "IPProtocol=\"ICMPv4\"");
    SH(APPXPKG_E_MANIFEST_FIREWALL, "Profile=\"all\"", "Profile=\"home\"");
    SH(APPXPKG_E_MANIFEST_FIREWALL, "Profile=\"all\"", "Profile=\"\"");
    SH(APPXPKG_E_MANIFEST_FIREWALL, "LocalPortMin=\"5000\"", "LocalPortMin=\"70000\"");
    SH(APPXPKG_E_MANIFEST_FIREWALL, "LocalPortMin=\"5000\"", "LocalPortMin=\"6000\"");
    SH(APPXPKG_E_MANIFEST_FIREWALL, "<desktop2:FirewallRules Executable=\"app\\Tool.exe\">",
      "<desktop2:FirewallRules Executable=\"app\\Missing.exe\">");
    SH(APPXPKG_E_MANIFEST_FIREWALL, "<desktop2:FirewallRules Executable=\"app\\Tool.exe\">", "<desktop2:FirewallRules>");
    SH(APPXPKG_E_MANIFEST_FIREWALL, "<desktop2:Rule Direction=\"out\" IPProtocol=\"TCP\" Profile=\"all\"/>", "");
    /* the startup task */
    SH(APPXPKG_E_MANIFEST_EXTENSION, "TaskId=\"MainStartup\"", "TaskId=\"\"");
    SH(APPXPKG_E_MANIFEST_EXTENSION, "Enabled=\"false\"", "Enabled=\"maybe\"");
    /* a TaskId is a key name, once per package */
    SH(APPXPKG_E_MANIFEST_EXTENSION, "TaskId=\"MainStartup\"", "TaskId=\"Main\\Startup\"");
    SH(APPXPKG_E_MANIFEST_EXTENSION, "TaskId=\"MainStartup\"", "TaskId=\"..\\..\\Run\"");
    SH(APPXPKG_E_MANIFEST_EXTENSION, "TaskId=\"MainStartup\"", "TaskId=\"Main:Startup\"");
    SH(APPXPKG_E_MANIFEST_EXTENSION, "DisplayName=\"Main\"/></uap5:Extension>",
      "DisplayName=\"Main\"/></uap5:Extension><uap5:Extension Category=\"windows.startupTask\">"
      "<uap5:StartupTask TaskId=\"MAINSTARTUP\"/></uap5:Extension>");
    SH(APPXPKG_OK, "DisplayName=\"Main\"/></uap5:Extension>",
      "DisplayName=\"Main\"/></uap5:Extension><uap5:Extension Category=\"windows.startupTask\">"
      "<uap5:StartupTask TaskId=\"OtherStartup\"/></uap5:Extension>");
    /* a service needs packagedServices (measured, M36-42: S2 without the service capabilities is refused, S3 with
     * packagedServices alone and a localService account completes) */
    SH(APPXPKG_E_MANIFEST_SERVICE_CAPABILITY, "<rescap:Capability Name=\"localSystemServices\"/>"
      "<rescap:Capability Name=\"packagedServices\"/>", "");
    SH(APPXPKG_E_MANIFEST_SERVICE_CAPABILITY, "<rescap:Capability Name=\"packagedServices\"/>", "");
    /* a localSystem service with packagedServices alone: taken today; whether Windows also wants localSystemServices
     * for it is not measured (VERIFY ON ORACLE) */
    SH(APPXPKG_OK, "<rescap:Capability Name=\"localSystemServices\"/>", "");
    ok(appxpkg_refusal_hresult(APPXPKG_E_MANIFEST_SERVICE_CAPABILITY, FALSE) == (HRESULT)0x80080204 &&
       appxpkg_refusal_hresult(APPXPKG_E_MANIFEST_SERVICE_CAPABILITY, TRUE) == (HRESULT)0x80080204,
       "service capability answer\n");
    /* a service name once per package, without case */
    SH(APPXPKG_E_MANIFEST_SERVICE, "</desktop6:Extension>",
      "</desktop6:Extension><desktop6:Extension Category=\"windows.service\" Executable=\"app\\Tool.exe\">"
      "<desktop6:Service Name=\"exampleshapessvc\" StartupType=\"manual\" StartAccount=\"localService\"/>"
      "</desktop6:Extension>");
    SH(APPXPKG_OK, "</desktop6:Extension>",
      "</desktop6:Extension><desktop6:Extension Category=\"windows.service\" Executable=\"app\\Tool.exe\">"
      "<desktop6:Service Name=\"ExampleShapesSvc2\" StartupType=\"manual\" StartAccount=\"localService\"/>"
      "</desktop6:Extension>");
    /* a win32App with a full-trust EntryPoint is a full-trust application */
    SH(APPXPKG_OK, "<Application Id=\"Win2\" Executable=\"app\\Tool.exe\"",
      "<Application Id=\"Win2\" Executable=\"app\\Tool.exe\" EntryPoint=\"Windows.FullTrustApplication\"");
#undef SH

    /* elevation: what needs it, and the default package does not */
    {
        struct appxpkg_manifest d;
        char *def = manifest_with(NULL, "", NULL, NULL);

        status = appxpkg_parse_manifest(def, strlen(def), &table, system_version, &d);
        ok(status == APPXPKG_OK && !d.needs_elevation && d.capability_set == APPXPKG_CAP_RUN_FULL_TRUST,
           "default package: status %lu elevation %d\n", status, status ? -1 : d.needs_elevation);
        if (!status) appxpkg_free_manifest(&d);
        free(def);
    }

    /* the measured answers */
    ok(appxpkg_refusal_hresult(APPXPKG_E_MANIFEST_MIN_VERSION, FALSE) == (HRESULT)0x80080204 &&
       appxpkg_refusal_hresult(APPXPKG_E_MANIFEST_MIN_VERSION, TRUE) == (HRESULT)0x80080204, "min version\n");
    ok(appxpkg_refusal_hresult(APPXPKG_E_MANIFEST_ARCHITECTURE, FALSE) == (HRESULT)0x80073D19 &&
       appxpkg_refusal_hresult(APPXPKG_E_MANIFEST_ARCHITECTURE, TRUE) == (HRESULT)0x80073D10, "architecture\n");
    ok(appxpkg_refusal_hresult(APPXPKG_E_MANIFEST_DEPENDENCY, FALSE) == (HRESULT)0x80073D19 &&
       appxpkg_refusal_hresult(APPXPKG_E_MANIFEST_DEPENDENCY, TRUE) == (HRESULT)0x80073CF3, "dependency\n");
    ok(appxpkg_refusal_hresult(APPXPKG_E_MANIFEST_SERVICE, TRUE) == S_OK, "an unmeasured refusal has an answer\n");

    manifest_table = NULL;
    appxpkg_free_table(&table);
    appxpkg_free_package(&pkg);
    free(data);
}

START_TEST(appxpkg)
{
    test_part_names();
    test_path_rules();
    test_duplicates();
    test_table();
    test_manifest();
    test_manifest_shapes();
}
