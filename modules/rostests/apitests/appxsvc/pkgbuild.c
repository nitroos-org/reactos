/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Builds app packages for the deployment tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wincrypt.h>
#include <zlib.h>
#include "pkgbuild.h"

const char pk_default_manifest[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n"
    "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\""
    " xmlns:uap=\"http://schemas.microsoft.com/appx/manifest/uap/windows10\""
    " xmlns:rescap=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities\""
    " IgnorableNamespaces=\"uap rescap\">"
    "<Identity Name=\"Test.App\" Publisher=\"CN=Test\" Version=\"1.2.3.4\" ProcessorArchitecture=\"" PKG_ARCH "\"/>"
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

static void sha256(const BYTE *p, DWORD n, BYTE *out)
{
    HCRYPTPROV prov;
    HCRYPTHASH hash;
    DWORD len = 32;

    CryptAcquireContextW(&prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT);
    CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash);
    if (n) CryptHashData(hash, p, n, 0);
    CryptGetHashParam(hash, HP_HASHVAL, out, &len, 0);
    CryptDestroyHash(hash);
    CryptReleaseContext(prov, 0);
}

static void map_file(struct buf *map, const struct pk_part *p)
{
    DWORD blocks = (p->len + 65535) / 65536, i;

    addf(map, "<File Name=\"%s\" Size=\"%lu\" LfhSize=\"%lu\">", p->map_name, p->len, (DWORD)(30 + strlen(p->zip_name)));
    for (i = 0; i < blocks; i++)
    {
        BYTE hash[32];
        char b64[64];
        DWORD off = min(i * 65536, p->len), n = min(65536, p->len - off);

        sha256(p->data + off, n, hash);
        base64(hash, 32, b64);
        addf(map, "<Block Hash=\"%s\" Size=\"%lu\"/>", b64, n);
    }
    addf(map, "</File>");
}

const char *pk_content_types;

BYTE *pk_build(const struct pk_part *parts, DWORD count, const char *manifest, DWORD *size)
{
    struct pk_part *all = calloc(count + 8, sizeof(*all));
    struct buf zip = { 0 }, map = { 0 }, dir = { 0 };
    DWORD *offsets = calloc(count + 8, sizeof(*offsets)), i, n = 0, dir_offset;
    static const char types[] = "<?xml version=\"1.0\"?><Types/>";

    if (!manifest) manifest = pk_default_manifest;
    for (i = 0; i < count; i++) all[n++] = parts[i];
    memset(&all[n], 0, sizeof(all[n]));
    all[n].zip_name = "AppxManifest.xml";
    all[n].data = (const BYTE *)manifest;
    all[n].len = (DWORD)strlen(manifest);
    all[n++].map_name = "AppxManifest.xml";

    addf(&map, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<BlockMap "
         "xmlns=\"http://schemas.microsoft.com/appx/2010/blockmap\" HashMethod=\"http://www.w3.org/2001/04/xmlenc#sha256\">");
    for (i = 0; i < n; i++)
        if (all[i].map_name) map_file(&map, &all[i]);
    addf(&map, "</BlockMap>");
    memset(&all[n], 0, sizeof(all[n]));
    all[n].zip_name = "AppxBlockMap.xml";
    all[n].data = map.d;
    all[n++].len = map.n;
    memset(&all[n], 0, sizeof(all[n]));
    all[n].zip_name = "[Content_Types].xml";
    all[n].data = (const BYTE *)(pk_content_types ? pk_content_types : types);
    all[n++].len = pk_content_types ? (DWORD)strlen(pk_content_types) : sizeof(types) - 1;

    for (i = 0; i < n; i++)
    {
        DWORD crc, name_len, csize = all[i].len, method = 0;
        BYTE *stored = NULL, *packed = NULL;
        const BYTE *data = all[i].data;

        offsets[i] = zip.n;
        if (all[i].tamper && all[i].len)
        {
            stored = malloc(all[i].len);
            memcpy(stored, all[i].data, all[i].len);
            stored[0] ^= 0x55;
            data = stored;
        }
        crc = crc32(0, data, all[i].len);
        if (all[i].deflate && all[i].len)
        {
            z_stream z;

            memset(&z, 0, sizeof(z));
            packed = malloc(deflateBound(&z, all[i].len) + 64);
            if (deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK)
            {
                z.next_in = (Bytef *)data;
                z.avail_in = all[i].len;
                z.next_out = packed;
                z.avail_out = deflateBound(&z, all[i].len) + 64;
                if (deflate(&z, Z_FINISH) == Z_STREAM_END)
                {
                    csize = z.total_out;
                    method = 8;
                }
                deflateEnd(&z);
            }
        }
        name_len = (DWORD)strlen(all[i].zip_name);
        add(&zip, "PK\3\4", 4); a16(&zip, 20); a16(&zip, 0); a16(&zip, method); a32(&zip, 0); a32(&zip, crc);
        a32(&zip, csize); a32(&zip, all[i].len); a16(&zip, name_len); a16(&zip, 0);
        add(&zip, all[i].zip_name, name_len);
        add(&zip, method ? packed : data, csize);
        add(&dir, "PK\1\2", 4); a16(&dir, 20); a16(&dir, 20); a16(&dir, 0); a16(&dir, method); a32(&dir, 0);
        a32(&dir, crc); a32(&dir, csize); a32(&dir, all[i].len); a16(&dir, name_len); a16(&dir, 0);
        a16(&dir, 0); a16(&dir, 0); a16(&dir, 0); a32(&dir, 0); a32(&dir, offsets[i]);
        add(&dir, all[i].zip_name, name_len);
        free(stored);
        free(packed);
    }
    dir_offset = zip.n;
    add(&zip, dir.d, dir.n);
    add(&zip, "PK\5\6", 4); a16(&zip, 0); a16(&zip, 0); a16(&zip, n); a16(&zip, n);
    a32(&zip, dir.n); a32(&zip, dir_offset); a16(&zip, 0);
    free(map.d);
    free(dir.d);
    free(all);
    free(offsets);
    *size = zip.n;
    return zip.d;
}

HANDLE pk_open(const BYTE *data, DWORD size, WCHAR *path)
{
    static int counter;
    HANDLE file;
    DWORD written;

    GetModuleFileNameW(NULL, path, MAX_PATH);
    _snwprintf(wcsrchr(path, L'\\'), 40, L"\\appxsvc-test-%lu-%d.msix", GetCurrentProcessId(), ++counter);
    file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    if (!WriteFile(file, data, size, &written, NULL) || written != size)
    {
        CloseHandle(file);
        DeleteFileW(path);
        return NULL;
    }
    SetFilePointer(file, 0, NULL, FILE_BEGIN);
    return file;
}
