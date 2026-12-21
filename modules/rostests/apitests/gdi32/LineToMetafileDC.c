/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LineTo on the DC of an enhanced metafile and on the DC of a windows-format metafile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * The documented behaviour of LineTo: it returns nonzero, the current position is the end point afterwards (an enhanced
 * metafile DC keeps one; a windows-format one does not), and a metafile DC records the call. The metafile DC has no surface to draw on, which does not make the call fail.
 */

struct emf_found
{
    int nLineTo;
    int nMoveTo;
    POINTL ptLast;
    POINTL ptFirst;
};

static int CALLBACK EmfProc(HDC hdc, HANDLETABLE *ht, const ENHMETARECORD *rec, int nObj, LPARAM lp)
{
    struct emf_found *f = (struct emf_found *)lp;

    if (rec->iType == EMR_LINETO)
    {
        const EMRLINETO *lt = (const EMRLINETO *)rec;

        if (f->nLineTo == 0)
            f->ptFirst = lt->ptl;
        f->ptLast = lt->ptl;
        f->nLineTo++;
    }
    else if (rec->iType == EMR_MOVETOEX)
        f->nMoveTo++;
    return TRUE;
}

static void TestEnhMetafileDC(const char *name, HDC hdcRef)
{
    HDC hdc;
    HENHMETAFILE hemf;
    POINT pt;
    BOOL ret;
    struct emf_found found = { 0 };

    hdc = CreateEnhMetaFileW(hdcRef, NULL, NULL, NULL);
    ok(hdc != NULL, "%s: CreateEnhMetaFile failed, error %lu\n", name, GetLastError());
    if (!hdc)
        return;
    ok(GetObjectType(hdc) == OBJ_ENHMETADC, "%s: object type %lu\n", name, GetObjectType(hdc));

    ret = MoveToEx(hdc, 50, 152, NULL);
    ok(ret, "%s: MoveToEx failed, error %lu\n", name, GetLastError());

    SetLastError(0xdeadbeef);
    ret = LineTo(hdc, 53, 150);
    ok(ret != FALSE, "%s: LineTo returned %d, error %lu\n", name, ret, GetLastError());

    pt.x = pt.y = 0xdeadbeef;
    ret = GetCurrentPositionEx(hdc, &pt);
    ok(ret, "%s: GetCurrentPositionEx failed, error %lu\n", name, GetLastError());
    ok(pt.x == 53 && pt.y == 150, "%s: position after LineTo is (%ld,%ld), expected (53,150)\n", name, pt.x, pt.y);

    ret = LineTo(hdc, 60, 161);
    ok(ret != FALSE, "%s: second LineTo returned %d, error %lu\n", name, ret, GetLastError());
    GetCurrentPositionEx(hdc, &pt);
    ok(pt.x == 60 && pt.y == 161, "%s: position after second LineTo is (%ld,%ld), expected (60,161)\n", name, pt.x, pt.y);

    /* a null pen is still a successful call */
    SelectObject(hdc, GetStockObject(NULL_PEN));
    ret = LineTo(hdc, 70, 171);
    ok(ret != FALSE, "%s: LineTo with a null pen returned %d, error %lu\n", name, ret, GetLastError());
    GetCurrentPositionEx(hdc, &pt);
    ok(pt.x == 70 && pt.y == 171, "%s: position with a null pen is (%ld,%ld), expected (70,171)\n", name, pt.x, pt.y);

    hemf = CloseEnhMetaFile(hdc);
    ok(hemf != NULL, "%s: CloseEnhMetaFile failed, error %lu\n", name, GetLastError());
    if (!hemf)
        return;

    ret = EnumEnhMetaFile(NULL, hemf, EmfProc, &found, NULL);
    ok(ret, "%s: EnumEnhMetaFile failed, error %lu\n", name, GetLastError());
    ok(found.nMoveTo >= 1, "%s: no EMR_MOVETOEX record\n", name);
    ok(found.nLineTo == 3, "%s: %d EMR_LINETO records, expected 3\n", name, found.nLineTo);
    ok(found.ptFirst.x == 53 && found.ptFirst.y == 150, "%s: first record (%ld,%ld), expected (53,150)\n",
       name, found.ptFirst.x, found.ptFirst.y);
    ok(found.ptLast.x == 70 && found.ptLast.y == 171, "%s: last record (%ld,%ld), expected (70,171)\n",
       name, found.ptLast.x, found.ptLast.y);
    DeleteEnhMetaFile(hemf);
}

static void TestWinMetafileDC(void)
{
    HDC hdc;
    HMETAFILE hmf;
    BOOL ret;
    UINT size, pos, nLineTo = 0;
    BYTE *bits;
    WORD y = 0, x = 0;

    hdc = CreateMetaFileW(NULL);
    ok(hdc != NULL, "CreateMetaFile failed, error %lu\n", GetLastError());
    if (!hdc)
        return;
    ok(GetObjectType(hdc) == OBJ_METADC, "windows-format metafile: object type %lu\n", GetObjectType(hdc));

    ret = MoveToEx(hdc, 50, 152, NULL);
    ok(ret, "windows-format metafile: MoveToEx failed, error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = LineTo(hdc, 53, 150);
    ok(ret != FALSE, "windows-format metafile: LineTo returned %d, error %lu\n", ret, GetLastError());

    /* GetCurrentPositionEx fails on a windows-format metafile DC (the DC keeps no position), so only the record is read */

    hmf = CloseMetaFile(hdc);
    ok(hmf != NULL, "windows-format metafile: CloseMetaFile failed, error %lu\n", GetLastError());
    if (!hmf)
        return;

    size = GetMetaFileBitsEx(hmf, 0, NULL);
    ok(size > 0, "windows-format metafile: no bits\n");
    bits = HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
    if (bits && size && GetMetaFileBitsEx(hmf, size, bits) == size)
    {
        /* skip the header, then walk the records: META_LINETO is 0x0213 with y then x as parameters */
        for (pos = sizeof(METAHEADER); pos + sizeof(METARECORD) - sizeof(WORD) <= size; )
        {
            const METARECORD *rec = (const METARECORD *)(bits + pos);

            if (rec->rdSize < 3 || pos + rec->rdSize * 2 > size)
                break;
            if (rec->rdFunction == META_LINETO && rec->rdSize >= 5)
            {
                y = rec->rdParm[0];
                x = rec->rdParm[1];
                nLineTo++;
            }
            pos += rec->rdSize * 2;
        }
        ok(nLineTo == 1, "windows-format metafile: %u META_LINETO records, expected 1\n", nLineTo);
        ok(x == 53 && y == 150, "windows-format metafile: record (%u,%u), expected (53,150)\n", x, y);
    }
    HeapFree(GetProcessHeap(), 0, bits);
    DeleteMetaFile(hmf);
}

START_TEST(LineToMetafileDC)
{
    HDC hdcScreen = GetDC(NULL);
    HDC hdcIC = CreateICW(L"DISPLAY", NULL, NULL, NULL);

    TestEnhMetafileDC("reference DC NULL", NULL);
    TestEnhMetafileDC("reference DC screen", hdcScreen);
    ok(hdcIC != NULL, "CreateIC failed, error %lu\n", GetLastError());
    if (hdcIC)
        TestEnhMetafileDC("reference DC DISPLAY IC", hdcIC);
    TestWinMetafileDC();

    if (hdcIC)
        DeleteDC(hdcIC);
    ReleaseDC(NULL, hdcScreen);
}
