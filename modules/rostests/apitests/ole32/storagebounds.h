/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Helpers for the compound file bounds rows: build a valid
 *              docfile with StgCreateDocfileOnILockBytes, then change one field
 */

#pragma once

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>

#define SB_SECTOR           512
#define SB_HDR_SHIFT        0x1E
#define SB_HDR_MINISHIFT    0x20
#define SB_HDR_MINIFAT      0x3C
#define SB_HDR_DIFAT_START  0x44
#define SB_HDR_DIFAT_COUNT  0x48
#define SB_HDR_DIFAT        0x4C

#define SB_DE_NAMELEN       0x40
#define SB_DE_TYPE          0x42
#define SB_DE_LEFT          0x44
#define SB_DE_CHILD         0x4C
#define SB_DE_START         0x74
#define SB_DE_SIZE          0x78

typedef void (*sb_fill_t)(IStorage *stg);

static inline ILockBytes *sb_make(sb_fill_t fill)
{
    ILockBytes *lb = NULL;
    IStorage *stg = NULL;
    HRESULT hr;

    hr = CreateILockBytesOnHGlobal(NULL, TRUE, &lb);
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return NULL;
    hr = StgCreateDocfileOnILockBytes(lb, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &stg);
    ok_hr(hr, S_OK);
    if (FAILED(hr))
    {
        ILockBytes_Release(lb);
        return NULL;
    }
    if (fill)
        fill(stg);
    IStorage_Commit(stg, STGC_DEFAULT);
    IStorage_Release(stg);
    return lb;
}

static inline void sb_add_stream(IStorage *stg, const WCHAR *name, ULONG size, BYTE value)
{
    IStream *stm = NULL;
    BYTE buf[512];
    ULONG done, chunk;
    HRESULT hr;

    hr = IStorage_CreateStream(stg, name, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stm);
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return;
    memset(buf, value, sizeof(buf));
    for (done = 0; done < size; done += chunk)
    {
        chunk = min(size - done, sizeof(buf));
        IStream_Write(stm, buf, chunk, NULL);
    }
    IStream_Release(stm);
}

/* The bytes of the file; GlobalUnlock with sb_unlock. */
static inline BYTE *sb_lock(ILockBytes *lb, SIZE_T *size)
{
    HGLOBAL h = NULL;

    if (FAILED(GetHGlobalFromILockBytes(lb, &h)) || !h)
        return NULL;
    *size = GlobalSize(h);
    return GlobalLock(h);
}

static inline void sb_unlock(ILockBytes *lb)
{
    HGLOBAL h = NULL;

    if (SUCCEEDED(GetHGlobalFromILockBytes(lb, &h)) && h)
        GlobalUnlock(h);
}

static inline DWORD sb_get32(const BYTE *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((DWORD)p[3] << 24);
}

static inline void sb_put32(BYTE *p, DWORD v)
{
    p[0] = (BYTE)v;
    p[1] = (BYTE)(v >> 8);
    p[2] = (BYTE)(v >> 16);
    p[3] = (BYTE)(v >> 24);
}

/* Directory entry of a named element: entries are 128 bytes, sector aligned. */
static inline BYTE *sb_find_entry(BYTE *data, SIZE_T size, const WCHAR *name)
{
    SIZE_T off, len = (wcslen(name) + 1) * sizeof(WCHAR);

    for (off = SB_SECTOR; off + 128 <= size; off += 128)
    {
        if (data[off + SB_DE_NAMELEN] == len && data[off + SB_DE_NAMELEN + 1] == 0 &&
            !memcmp(data + off, name, len))
            return data + off;
    }
    return NULL;
}

/* Sector n of the file. */
static inline BYTE *sb_sector(BYTE *data, SIZE_T size, DWORD n)
{
    if (((SIZE_T)n + 2) * SB_SECTOR > size)
        return NULL;
    return data + ((SIZE_T)n + 1) * SB_SECTOR;
}

static inline IStorage *sb_open(ILockBytes *lb, DWORD mode, HRESULT *phr)
{
    IStorage *stg = NULL;

    *phr = StgOpenStorageOnILockBytes(lb, NULL, mode | STGM_SHARE_EXCLUSIVE, NULL, 0, &stg);
    return SUCCEEDED(*phr) ? stg : NULL;
}

/* Property set streams: read the whole stream, let the caller patch it, write it back. */
static inline BOOL sb_patch_propset(IStorage *stg, REFFMTID fmtid, BOOL (*patch)(BYTE *data, ULONG size))
{
    WCHAR name[CCH_MAX_PROPSTG_NAME + 1];
    IStream *stm = NULL;
    STATSTG st;
    LARGE_INTEGER zero;
    BYTE *data;
    ULONG got = 0;
    BOOL ret = FALSE;

    if (FAILED(FmtIdToPropStgName(fmtid, name)))
        return FALSE;
    if (FAILED(IStorage_OpenStream(stg, name, NULL, STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &stm)))
        return FALSE;
    if (SUCCEEDED(IStream_Stat(stm, &st, STATFLAG_NONAME)) && st.cbSize.QuadPart &&
        (data = HeapAlloc(GetProcessHeap(), 0, st.cbSize.LowPart)))
    {
        zero.QuadPart = 0;
        IStream_Seek(stm, zero, STREAM_SEEK_SET, NULL);
        if (SUCCEEDED(IStream_Read(stm, data, st.cbSize.LowPart, &got)) && got == st.cbSize.LowPart &&
            patch(data, got))
        {
            IStream_Seek(stm, zero, STREAM_SEEK_SET, NULL);
            ret = SUCCEEDED(IStream_Write(stm, data, got, NULL));
        }
        HeapFree(GetProcessHeap(), 0, data);
    }
    IStream_Release(stm);
    return ret;
}

/* Offset of a byte pattern in a buffer, or -1. */
static inline LONG sb_find(const BYTE *data, ULONG size, const void *pat, ULONG len)
{
    ULONG i;

    for (i = 0; i + len <= size; i++)
        if (!memcmp(data + i, pat, len))
            return (LONG)i;
    return -1;
}

static const FMTID sb_fmtid = {0x6b7c2f1e, 0x4d33, 0x4a60, {0x9a, 0x51, 0x2e, 0x07, 0x5c, 0x3d, 0x81, 0x14}};

static inline IPropertyStorage *sb_create_propset(IStorage *stg, DWORD flags)
{
    IPropertySetStorage *pss = NULL;
    IPropertyStorage *ps = NULL;

    if (FAILED(IStorage_QueryInterface(stg, &IID_IPropertySetStorage, (void **)&pss)))
        return NULL;
    IPropertySetStorage_Create(pss, &sb_fmtid, NULL, flags,
                               STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, &ps);
    IPropertySetStorage_Release(pss);
    return ps;
}

static inline HRESULT sb_open_propset(IStorage *stg, IPropertyStorage **ps)
{
    IPropertySetStorage *pss = NULL;
    HRESULT hr;

    *ps = NULL;
    hr = IStorage_QueryInterface(stg, &IID_IPropertySetStorage, (void **)&pss);
    if (FAILED(hr))
        return hr;
    hr = IPropertySetStorage_Open(pss, &sb_fmtid, STGM_READWRITE | STGM_SHARE_EXCLUSIVE, ps);
    IPropertySetStorage_Release(pss);
    return hr;
}
