/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The record of a font written to an enhanced metafile holds no leftovers of the stack
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Selecting a font into the DC of an enhanced metafile writes an EMR_EXTCREATEFONTINDIRECTW record. gdi32 built that record
 * on its stack and set only some of the fields, so the full name and the style (and the padding) of the record carried
 * whatever the stack held: the same program wrote different record bytes from run to run. Windows writes zeros there.
 * The test dirties the stack right before the font is selected, then looks at the fields that are not set from the font.
 */

#include "precomp.h"

#include <stddef.h>

static DECLSPEC_NOINLINE void DirtyStack(void)
{
    volatile BYTE buf[16384];
    UINT i;

    for (i = 0; i < sizeof(buf); i++)
        buf[i] = 0xA5;
}

static const EMREXTCREATEFONTINDIRECTW *FindFontRecord(const BYTE *pb, UINT cb)
{
    const BYTE *p = pb + ((const ENHMETAHEADER *)pb)->nSize;

    while (p + sizeof(EMR) <= pb + cb)
    {
        const EMR *pemr = (const EMR *)p;

        if (pemr->nSize < sizeof(EMR) || p + pemr->nSize > pb + cb)
            break;
        if (pemr->iType == EMR_EXTCREATEFONTINDIRECTW)
            return (const EMREXTCREATEFONTINDIRECTW *)pemr;
        p += pemr->nSize;
    }
    return NULL;
}

START_TEST(EmfFontRecord)
{
    LOGFONTW lf = { 0 };
    HFONT hfont;
    HDC hdc;
    HENHMETAFILE hemf;
    UINT cb, i, cBad;
    BYTE *pb;
    const EMREXTCREATEFONTINDIRECTW *pemr;
    int round;

    lf.lfHeight = -13;
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy(lf.lfFaceName, L"Arial");
    hfont = CreateFontIndirectW(&lf);
    ok(hfont != NULL, "CreateFontIndirectW failed\n");

    for (round = 0; round < 3; round++)
    {
        hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
        ok(hdc != NULL, "CreateEnhMetaFileW failed\n");
        if (!hdc)
            break;

        DirtyStack();
        SelectObject(hdc, hfont);
        hemf = CloseEnhMetaFile(hdc);
        ok(hemf != NULL, "CloseEnhMetaFile failed\n");
        if (!hemf)
            break;

        cb = GetEnhMetaFileBits(hemf, 0, NULL);
        pb = HeapAlloc(GetProcessHeap(), 0, cb);
        ok(pb != NULL && GetEnhMetaFileBits(hemf, cb, pb) == cb, "GetEnhMetaFileBits failed\n");
        pemr = pb ? FindFontRecord(pb, cb) : NULL;
        ok(pemr != NULL, "no EMR_EXTCREATEFONTINDIRECTW record in the metafile\n");
        if (pemr)
        {
            cBad = 0;
            for (i = 1; i < ARRAYSIZE(pemr->elfw.elfFullName); i++)
                if (pemr->elfw.elfFullName[i] != 0)
                    cBad++;
            ok(cBad == 0, "round %d: %u characters of elfFullName after the first are not zero\n", round, cBad);

            cBad = 0;
            for (i = 1; i < ARRAYSIZE(pemr->elfw.elfStyle); i++)
                if (pemr->elfw.elfStyle[i] != 0)
                    cBad++;
            ok(cBad == 0, "round %d: %u characters of elfStyle after the first are not zero\n", round, cBad);

            /* Whatever lies between the end of the structure and the size the record claims */
            cBad = 0;
            for (i = sizeof(*pemr); i < pemr->emr.nSize; i++)
                if (((const BYTE *)pemr)[i] != 0)
                    cBad++;
            ok(cBad == 0, "round %d: %u padding bytes of the record are not zero\n", round, cBad);
        }
        HeapFree(GetProcessHeap(), 0, pb);
        DeleteEnhMetaFile(hemf);
    }
    DeleteObject(hfont);
}
