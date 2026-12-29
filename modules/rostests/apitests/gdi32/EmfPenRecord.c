/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The record of a pen written to an enhanced metafile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A pen of CreatePen is recorded as EMR_CREATEPEN, a pen of ExtCreatePen as EMR_EXTCREATEPEN. The record of the extended
 * pen has the same size for 32-bit and 64-bit programs, although the size of EXTLOGPEN differs.
 */

#include "precomp.h"

#define EXTPEN_RECORD_SIZE 56

static const struct
{
    const char *Name;
    BOOL Extended;
    DWORD Style;
    DWORD Width;
    DWORD Type;
    DWORD Size;
} Cases[] =
{
    { "ExtCreatePen, geometric, round", TRUE, PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND, 40, EMR_EXTCREATEPEN, EXTPEN_RECORD_SIZE },
    { "ExtCreatePen, geometric, flat and bevel", TRUE, PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_FLAT | PS_JOIN_BEVEL, 40, EMR_EXTCREATEPEN, EXTPEN_RECORD_SIZE },
    { "ExtCreatePen, geometric, square and miter", TRUE, PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_SQUARE | PS_JOIN_MITER, 40, EMR_EXTCREATEPEN, EXTPEN_RECORD_SIZE },
    { "ExtCreatePen, cosmetic, PS_DOT", TRUE, PS_COSMETIC | PS_DOT, 1, EMR_EXTCREATEPEN, EXTPEN_RECORD_SIZE },
    { "CreatePen, 40 wide", FALSE, PS_SOLID, 40, EMR_CREATEPEN, sizeof(EMRCREATEPEN) },
    { "CreatePen, 40 wide, PS_DASH", FALSE, PS_DASH, 40, EMR_CREATEPEN, sizeof(EMRCREATEPEN) },
    { "CreatePen, 1 wide, PS_DASH", FALSE, PS_DASH, 1, EMR_CREATEPEN, sizeof(EMRCREATEPEN) },
    { "CreatePen, 40 wide, PS_INSIDEFRAME", FALSE, PS_INSIDEFRAME, 40, EMR_CREATEPEN, sizeof(EMRCREATEPEN) },
};

struct FoundPens
{
    UINT Count;
    DWORD Type;
    DWORD Size;
};

static int CALLBACK FindPenRecord(HDC hdc, HANDLETABLE *pht, const ENHMETARECORD *pemr, int nHandles, LPARAM lParam)
{
    struct FoundPens *pFound = (struct FoundPens *)lParam;

    if (pemr->iType == EMR_CREATEPEN || pemr->iType == EMR_EXTCREATEPEN)
    {
        pFound->Count++;
        pFound->Type = pemr->iType;
        pFound->Size = pemr->nSize;
    }
    return 1;
}

START_TEST(EmfPenRecord)
{
    static const POINT Points[3] = { { 20, 10 }, { 700, 210 }, { 130, 440 } };
    LOGBRUSH lb = { BS_SOLID, RGB(0x10, 0x60, 0xE0), 0 };
    struct FoundPens Found;
    HENHMETAFILE hemf;
    HPEN hpen;
    HDC hdc;
    UINT i;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        if (Cases[i].Extended)
            hpen = ExtCreatePen(Cases[i].Style, Cases[i].Width, &lb, 0, NULL);
        else
            hpen = CreatePen(Cases[i].Style, Cases[i].Width, RGB(1, 2, 3));
        ok(hpen != NULL, "%s: no pen\n", Cases[i].Name);

        hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
        ok(hdc != NULL, "%s: CreateEnhMetaFileW failed\n", Cases[i].Name);
        if (!hdc)
        {
            DeleteObject(hpen);
            continue;
        }

        SelectObject(hdc, hpen);
        Polyline(hdc, Points, ARRAYSIZE(Points));
        hemf = CloseEnhMetaFile(hdc);
        ok(hemf != NULL, "%s: CloseEnhMetaFile failed\n", Cases[i].Name);

        ZeroMemory(&Found, sizeof(Found));
        EnumEnhMetaFile(NULL, hemf, FindPenRecord, &Found, NULL);
        ok(Found.Count == 1, "%s: %u pen records\n", Cases[i].Name, Found.Count);
        ok(Found.Type == Cases[i].Type, "%s: record %lu, expected %lu\n", Cases[i].Name, Found.Type, Cases[i].Type);
        ok(Found.Size == Cases[i].Size, "%s: size %lu, expected %lu\n", Cases[i].Name, Found.Size, Cases[i].Size);

        DeleteEnhMetaFile(hemf);
        DeleteObject(hpen);
    }
}
