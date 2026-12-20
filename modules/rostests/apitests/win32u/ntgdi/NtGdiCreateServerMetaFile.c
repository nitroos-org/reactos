/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     NtGdiCreateServerMetaFile: a metafile bigger than the limit is refused, and a small one
 *              reads back as it was given.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "../win32nt.h"

#define TYPE_EMF 'XEFM'
#define AT_LIMIT ((ULONG)40959952)
#define OVER_LIMIT (AT_LIMIT + 4)

START_TEST(NtGdiCreateServerMetaFile)
{
    BYTE Data[64], Back[64];
    DWORD iType, mm, xExt, yExt;
    HANDLE hmo;
    ULONG ret;
    PBYTE pBig;
    int i;

    if (!is_reactos())
    {
        skip("Server metafiles of ReactOS only\n");
        return;
    }

    for (i = 0; i < sizeof(Data); i++)
        Data[i] = (BYTE)(i * 3 + 1);

    /* A small metafile reads back as given */
    hmo = NtGdiCreateServerMetaFile(TYPE_EMF, sizeof(Data), Data, 7, 11, 13);
    ok(hmo != NULL, "NtGdiCreateServerMetaFile() failed\n");
    if (hmo)
    {
        ret = NtGdiGetServerMetaFileBits(hmo, 0, NULL, NULL, NULL, NULL, NULL);
        ok_long(ret, sizeof(Data));
        ZeroMemory(Back, sizeof(Back));
        ret = NtGdiGetServerMetaFileBits(hmo, sizeof(Back), Back, &iType, &mm, &xExt, &yExt);
        ok_long(ret, sizeof(Data));
        ok(memcmp(Data, Back, sizeof(Data)) == 0, "the data came back different\n");
        ok_long(iType, TYPE_EMF);
        ok_long(mm, 7);
        ok_long(xExt, 11);
        ok_long(yExt, 13);
    }

    /* A size that is zero, or over the limit, is refused */
    hmo = NtGdiCreateServerMetaFile(TYPE_EMF, 0, Data, 0, 0, 0);
    ok(hmo == NULL, "a zero size gave a handle\n");

    /* The limit is the largest enhanced metafile SetClipboardData accepts on Windows 10 (measured): 40,959,952
       bytes is made, 4 more is refused. Only 64-bit builds try it: the buffers are large for a 32-bit process. */
    if (sizeof(PVOID) < 8)
    {
        skip("The size limit is tried on 64-bit builds only\n");
        return;
    }
    pBig = VirtualAlloc(NULL, OVER_LIMIT, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!pBig)
    {
        skip("no memory for the over-limit buffer\n");
        return;
    }
    hmo = NtGdiCreateServerMetaFile(TYPE_EMF, OVER_LIMIT, pBig, 0, 0, 0);
    ok(hmo == NULL, "a metafile over the limit gave a handle\n");
    hmo = NtGdiCreateServerMetaFile(TYPE_EMF, AT_LIMIT, pBig, 0, 0, 0);
    ok(hmo != NULL, "a metafile of the largest size gave no handle\n");
    if (hmo)
    {
        ret = NtGdiGetServerMetaFileBits(hmo, 0, NULL, NULL, NULL, NULL, NULL);
        ok_long(ret, AT_LIMIT);
    }
    VirtualFree(pBig, 0, MEM_RELEASE);

    /* and the system still makes one after the refusal */
    hmo = NtGdiCreateServerMetaFile(TYPE_EMF, sizeof(Data), Data, 0, 0, 0);
    ok(hmo != NULL, "no metafile after the refusal\n");
}
