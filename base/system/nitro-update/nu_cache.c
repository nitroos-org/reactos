/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Verification of a blob that sits in the download cache
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include "nu_win.h"

int nu_cache_verify_blob(const nu_file *f, const WCHAR *cache_dir)
{
    WCHAR path[MAX_PATH];
    char hex[65];
    size_t dl = wcslen(cache_dir);
    HANDLE h, m;
    LARGE_INTEGER sz;
    const uint8_t *p;
    int rc;

    if (dl + 6 + 64 + 2 >= MAX_PATH)
        return NU_E_MISSING;
    nu_hex(f->blob_sha256, 32, hex);
    wcscpy(path, cache_dir);
    if (dl && path[dl - 1] != L'\\')
        path[dl++] = L'\\';
    wcscpy(path + dl, L"blobs\\");
    dl += 6;
    for (int i = 0; i < 64; i++)
        path[dl + i] = (WCHAR)hex[i];
    path[dl + 64] = 0;

    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return NU_E_MISSING;
    if (!GetFileSizeEx(h, &sz) || (uint64_t)sz.QuadPart != f->blob_size)
    {
        CloseHandle(h);
        return NU_E_BLOB_SIZE;
    }
    if (sz.QuadPart == 0)
    {
        CloseHandle(h);
        return nu_verify_blob(f, (const uint8_t *)"", 0, NULL, NULL);
    }
    m = CreateFileMappingW(h, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!m)
    {
        CloseHandle(h);
        return NU_E_NOMEM;
    }
    p = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
    if (!p)
    {
        CloseHandle(m);
        CloseHandle(h);
        return NU_E_NOMEM;
    }
    rc = nu_verify_blob(f, p, (size_t)sz.QuadPart, NULL, NULL);
    UnmapViewOfFile(p);
    CloseHandle(m);
    CloseHandle(h);
    return rc;
}
