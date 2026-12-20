/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SetClipboardData of a metafile with the clipboard closed returns NULL with error
 *              ERROR_CLIPBOARD_NOT_OPEN and leaves the GDI object count of the process unchanged
 *              (measured on Windows 10).
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

START_TEST(ClipboardMetafileRefused)
{
    HDC hdc;
    HENHMETAFILE hemf;
    HMETAFILE hmf;
    HGLOBAL hPict;
    METAFILEPICT *pPict;
    HANDLE hRet;
    DWORD dwBefore, dwAfter, dwError;
    UINT i;

    hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    Rectangle(hdc, 0, 0, 10, 10);
    hemf = CloseEnhMetaFile(hdc);
    ok(hemf != NULL, "CloseEnhMetaFile failed %lu\n", GetLastError());

    hdc = CreateMetaFileW(NULL);
    Rectangle(hdc, 0, 0, 10, 10);
    hmf = CloseMetaFile(hdc);
    ok(hmf != NULL, "CloseMetaFile failed %lu\n", GetLastError());

    hPict = GlobalAlloc(GMEM_MOVEABLE, sizeof(METAFILEPICT));
    pPict = hPict ? GlobalLock(hPict) : NULL;
    if (!hemf || !hmf || !pPict)
    {
        skip("no metafiles\n");
        return;
    }
    pPict->mm = MM_ANISOTROPIC;
    pPict->xExt = 10;
    pPict->yExt = 10;
    pPict->hMF = hmf;
    GlobalUnlock(hPict);

    dwBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);

    for (i = 0; i < 4; i++)
    {
        SetLastError(NO_ERROR);
        hRet = SetClipboardData(CF_ENHMETAFILE, hemf);
        dwError = GetLastError();
        ok(hRet == NULL, "SetClipboardData(CF_ENHMETAFILE) with the clipboard closed returned %p\n", hRet);
        ok_long(dwError, ERROR_CLIPBOARD_NOT_OPEN);

        hRet = SetClipboardData(CF_METAFILEPICT, hPict);
        ok(hRet == NULL, "SetClipboardData(CF_METAFILEPICT) with the clipboard closed returned %p\n", hRet);
    }

    dwAfter = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    ok(dwAfter == dwBefore, "GDI objects %lu after the refused calls, %lu before\n", dwAfter, dwBefore);

    ok(GetEnhMetaFileBits(hemf, 0, NULL) != 0, "the enhanced metafile was taken\n");
    DeleteEnhMetaFile(hemf);
    DeleteMetaFile(hmf);
    GlobalFree(hPict);
}
