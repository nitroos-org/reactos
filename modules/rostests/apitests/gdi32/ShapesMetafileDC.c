/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Arc, ArcTo, AngleArc, Pie, Chord, Ellipse and RoundRect on the DC of an enhanced metafile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * Each call returns nonzero, Arc, Pie and Chord neither use nor update the current position, AngleArc leaves the current
 * position at the end point of the arc, ArcTo at the last pixel of the arc (for the end point at the top of the box of
 * this test: the pixel left of it, measured on Windows 10), and a metafile DC records the call with the points that the
 * caller gave.
 * The metafile DC has no surface to draw on, which does not make a call fail or leave an error behind.
 */

#define SENTINEL 0x5a5a1234

struct emf_found
{
    int nArc, nArcTo, nAngleArc, nPie, nChord, nEllipse, nRoundRect;
    EMRARC arc, arcto, pie, chord;
    EMRANGLEARC angle;
    EMRELLIPSE ellipse;
    EMRROUNDRECT round;
};

static int CALLBACK EmfProc(HDC hdc, HANDLETABLE *ht, const ENHMETARECORD *rec, int nObj, LPARAM lp)
{
    struct emf_found *f = (struct emf_found *)lp;

    switch (rec->iType)
    {
        case EMR_ARC: f->nArc++; f->arc = *(const EMRARC *)rec; break;
        case EMR_ARCTO: f->nArcTo++; f->arcto = *(const EMRARC *)rec; break;
        case EMR_PIE: f->nPie++; f->pie = *(const EMRARC *)rec; break;
        case EMR_CHORD: f->nChord++; f->chord = *(const EMRARC *)rec; break;
        case EMR_ANGLEARC: f->nAngleArc++; f->angle = *(const EMRANGLEARC *)rec; break;
        case EMR_ELLIPSE: f->nEllipse++; f->ellipse = *(const EMRELLIPSE *)rec; break;
        case EMR_ROUNDRECT: f->nRoundRect++; f->round = *(const EMRROUNDRECT *)rec; break;
    }
    return TRUE;
}

static void CheckCall(const char *name, const char *call, HDC hdc, BOOL ret, DWORD error, LONG ex, LONG ey)
{
    POINT pt = { 0xdeadbeef, 0xdeadbeef };
    BOOL got;

    ok(ret != FALSE, "%s: %s returned %d\n", name, call, ret);
    ok(error == SENTINEL, "%s: %s left error %lu, expected the earlier value\n", name, call, error);
    got = GetCurrentPositionEx(hdc, &pt);
    ok(got, "%s: GetCurrentPositionEx failed, error %lu\n", name, GetLastError());
    ok(pt.x == ex && pt.y == ey, "%s: position after %s is (%ld,%ld), expected (%ld,%ld)\n",
       name, call, pt.x, pt.y, ex, ey);
}

#define CALL(call, expr, ex, ey) \
    do { \
        BOOL r_; DWORD e_; \
        MoveToEx(hdc, 10, 10, NULL); \
        SetLastError(SENTINEL); \
        r_ = (BOOL)(expr); \
        e_ = GetLastError(); \
        CheckCall(name, call, hdc, r_, e_, ex, ey); \
    } while (0)

static void CheckArcRecord(const char *name, const char *rec, int count, const EMRARC *r,
                           LONG sx, LONG sy, LONG ex, LONG ey)
{
    ok(count == 1, "%s: %d %s records, expected 1\n", name, count, rec);
    if (count != 1)
        return;
    ok(r->rclBox.left == 5 && r->rclBox.top == 10 && r->rclBox.right == 104 && r->rclBox.bottom == 69,
       "%s: %s box (%ld,%ld,%ld,%ld), expected (5,10,104,69)\n", name, rec,
       r->rclBox.left, r->rclBox.top, r->rclBox.right, r->rclBox.bottom);
    ok(r->ptlStart.x == sx && r->ptlStart.y == sy, "%s: %s start (%ld,%ld), expected (%ld,%ld)\n", name, rec,
       r->ptlStart.x, r->ptlStart.y, sx, sy);
    ok(r->ptlEnd.x == ex && r->ptlEnd.y == ey, "%s: %s end (%ld,%ld), expected (%ld,%ld)\n", name, rec,
       r->ptlEnd.x, r->ptlEnd.y, ex, ey);
}

static void TestEnhMetafileDC(const char *name, HDC hdcRef)
{
    HDC hdc;
    HENHMETAFILE hemf;
    BOOL ret;
    struct emf_found found;

    memset(&found, 0, sizeof(found));
    hdc = CreateEnhMetaFileW(hdcRef, NULL, NULL, NULL);
    ok(hdc != NULL, "%s: CreateEnhMetaFile failed, error %lu\n", name, GetLastError());
    if (!hdc)
        return;

    /* the box (5,10)-(105,70) has its centre at (55,40); (105,40) and (55,10) lie on the ellipse */
    CALL("Arc", Arc(hdc, 5, 10, 105, 70, 105, 40, 55, 10), 10, 10);
    CALL("ArcTo", ArcTo(hdc, 5, 10, 105, 70, 105, 40, 55, 10), 54, 10);
    CALL("AngleArc", AngleArc(hdc, 30, 30, 20, 0.0f, 90.0f), 30, 10);
    CALL("Pie", Pie(hdc, 5, 10, 105, 70, 105, 40, 55, 10), 10, 10);
    CALL("Chord", Chord(hdc, 5, 10, 105, 70, 105, 40, 55, 10), 10, 10);
    CALL("Ellipse", Ellipse(hdc, 5, 10, 105, 70), 10, 10);
    CALL("RoundRect", RoundRect(hdc, 5, 10, 105, 70, 20, 16), 10, 10);

    /* a null pen and a null brush draw nothing and still succeed */
    SelectObject(hdc, GetStockObject(NULL_PEN));
    SelectObject(hdc, GetStockObject(NULL_BRUSH));
    CALL("Ellipse with a null pen", Ellipse(hdc, 5, 10, 105, 70), 10, 10);
    CALL("RoundRect with a null pen", RoundRect(hdc, 5, 10, 105, 70, 20, 16), 10, 10);
    CALL("Pie with a null pen", Pie(hdc, 5, 10, 105, 70, 105, 40, 55, 10), 10, 10);

    hemf = CloseEnhMetaFile(hdc);
    ok(hemf != NULL, "%s: CloseEnhMetaFile failed, error %lu\n", name, GetLastError());
    if (!hemf)
        return;

    ret = EnumEnhMetaFile(NULL, hemf, EmfProc, &found, NULL);
    ok(ret, "%s: EnumEnhMetaFile failed, error %lu\n", name, GetLastError());

    CheckArcRecord(name, "EMR_ARC", found.nArc, &found.arc, 105, 40, 55, 10);
    CheckArcRecord(name, "EMR_ARCTO", found.nArcTo, &found.arcto, 105, 40, 55, 10);
    ok(found.nPie == 2, "%s: %d EMR_PIE records, expected 2\n", name, found.nPie);
    CheckArcRecord(name, "EMR_CHORD", found.nChord, &found.chord, 105, 40, 55, 10);

    ok(found.nAngleArc == 1, "%s: %d EMR_ANGLEARC records, expected 1\n", name, found.nAngleArc);
    if (found.nAngleArc == 1)
    {
        ok(found.angle.ptlCenter.x == 30 && found.angle.ptlCenter.y == 30 && found.angle.nRadius == 20 &&
           found.angle.eStartAngle == 0.0f && found.angle.eSweepAngle == 90.0f,
           "%s: EMR_ANGLEARC centre (%ld,%ld) radius %lu start %f sweep %f\n", name,
           found.angle.ptlCenter.x, found.angle.ptlCenter.y, found.angle.nRadius,
           found.angle.eStartAngle, found.angle.eSweepAngle);
    }

    ok(found.nEllipse == 2, "%s: %d EMR_ELLIPSE records, expected 2\n", name, found.nEllipse);
    if (found.nEllipse == 2)
    {
        ok(found.ellipse.rclBox.left == 5 && found.ellipse.rclBox.top == 10 &&
           found.ellipse.rclBox.right == 104 && found.ellipse.rclBox.bottom == 69,
           "%s: EMR_ELLIPSE box (%ld,%ld,%ld,%ld), expected (5,10,104,69)\n", name,
           found.ellipse.rclBox.left, found.ellipse.rclBox.top, found.ellipse.rclBox.right, found.ellipse.rclBox.bottom);
    }

    ok(found.nRoundRect == 2, "%s: %d EMR_ROUNDRECT records, expected 2\n", name, found.nRoundRect);
    if (found.nRoundRect == 2)
    {
        ok(found.round.rclBox.left == 5 && found.round.rclBox.top == 10 &&
           found.round.rclBox.right == 104 && found.round.rclBox.bottom == 69 &&
           found.round.szlCorner.cx == 20 && found.round.szlCorner.cy == 16,
           "%s: EMR_ROUNDRECT box (%ld,%ld,%ld,%ld) corner (%ld,%ld)\n", name,
           found.round.rclBox.left, found.round.rclBox.top, found.round.rclBox.right, found.round.rclBox.bottom,
           found.round.szlCorner.cx, found.round.szlCorner.cy);
    }
    DeleteEnhMetaFile(hemf);
}

START_TEST(ShapesMetafileDC)
{
    HDC hdcScreen = GetDC(NULL);
    HDC hdcIC = CreateICW(L"DISPLAY", NULL, NULL, NULL);

    TestEnhMetafileDC("reference DC NULL", NULL);
    TestEnhMetafileDC("reference DC screen", hdcScreen);
    ok(hdcIC != NULL, "CreateIC failed, error %lu\n", GetLastError());
    if (hdcIC)
        TestEnhMetafileDC("reference DC DISPLAY IC", hdcIC);

    if (hdcIC)
        DeleteDC(hdcIC);
    ReleaseDC(NULL, hdcScreen);
}
