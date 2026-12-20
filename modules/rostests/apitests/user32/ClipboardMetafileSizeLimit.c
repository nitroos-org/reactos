/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The largest enhanced metafile SetClipboardData accepts is 40,959,952 bytes (measured on Windows 10).
 *              Four bytes more fail with NULL and no error code, before the clipboard is looked at, and the
 *              metafile stays the caller's.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define MAX_BYTES 40959952

/* An enhanced metafile with a comment record of cbComment bytes */
static HENHMETAFILE MakeEmfWithComment(UINT cbComment)
{
    HDC hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    HENHMETAFILE hemf;
    PBYTE pData;

    pData = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbComment);
    if (!pData)
    {
        DeleteEnhMetaFile(CloseEnhMetaFile(hdc));
        return NULL;
    }
    Rectangle(hdc, 0, 0, 10, 10);
    GdiComment(hdc, cbComment, pData);
    HeapFree(GetProcessHeap(), 0, pData);
    hemf = CloseEnhMetaFile(hdc);
    return hemf;
}

/* An enhanced metafile of exactly cbTotal bytes: what the records around the comment take is measured first */
static HENHMETAFILE MakeEmfOfSize(UINT cbTotal)
{
    HENHMETAFILE hemfProbe = MakeEmfWithComment(4096);
    UINT cbOverhead;

    if (!hemfProbe)
        return NULL;
    cbOverhead = GetEnhMetaFileBits(hemfProbe, 0, NULL) - 4096;
    DeleteEnhMetaFile(hemfProbe);
    return MakeEmfWithComment(cbTotal - cbOverhead);
}

START_TEST(ClipboardMetafileSizeLimit)
{
    HENHMETAFILE hemf, hemfBig;
    HANDLE hRet, hGet;
    UINT cb;
    DWORD dwError;

    if (sizeof(PVOID) < 8)
    {
        skip("The size limit is tried on 64-bit builds only\n");
        return;
    }

    /* Over the limit with the clipboard closed: no error code, the clipboard is not looked at */
    hemfBig = MakeEmfOfSize(MAX_BYTES + 4);
    if (!hemfBig)
    {
        skip("no memory for the metafile\n");
        return;
    }
    cb = GetEnhMetaFileBits(hemfBig, 0, NULL);
    ok_int(cb, MAX_BYTES + 4);
    SetLastError(NO_ERROR);
    hRet = SetClipboardData(CF_ENHMETAFILE, hemfBig);
    dwError = GetLastError();
    ok(hRet == NULL, "SetClipboardData over the limit returned %p\n", hRet);
    ok_long(dwError, NO_ERROR);
    ok(GetEnhMetaFileBits(hemfBig, 0, NULL) == MAX_BYTES + 4, "the metafile was taken\n");

    /* the same with the clipboard open */
    ok(OpenClipboard(NULL), "OpenClipboard failed %lu\n", GetLastError());
    EmptyClipboard();
    SetLastError(NO_ERROR);
    hRet = SetClipboardData(CF_ENHMETAFILE, hemfBig);
    dwError = GetLastError();
    ok(hRet == NULL, "SetClipboardData over the limit returned %p\n", hRet);
    ok_long(dwError, NO_ERROR);
    ok(GetEnhMetaFileBits(hemfBig, 0, NULL) == MAX_BYTES + 4, "the metafile was taken\n");
    DeleteEnhMetaFile(hemfBig);

    /* the largest size is accepted and reads back whole */
    hemf = MakeEmfOfSize(MAX_BYTES);
    if (hemf)
    {
        cb = GetEnhMetaFileBits(hemf, 0, NULL);
        ok_int(cb, MAX_BYTES);
        hRet = SetClipboardData(CF_ENHMETAFILE, hemf);
        ok(hRet == hemf, "SetClipboardData at the limit returned %p, not %p (error %lu)\n", hRet, hemf, GetLastError());
        hGet = GetClipboardData(CF_ENHMETAFILE);
        ok(hGet != NULL, "GetClipboardData failed %lu\n", GetLastError());
        if (hGet)
            ok_int(GetEnhMetaFileBits(hGet, 0, NULL), MAX_BYTES);
    }
    EmptyClipboard();
    CloseClipboard();
}
