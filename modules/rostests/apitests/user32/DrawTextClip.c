/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DrawText gives the DC its clip region back and keeps no region, also when the text cannot be drawn
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define ROUNDS 100

typedef enum
{
    FontUsual,
    FontDeleted,    /* deleted while the DC has it selected */
    FontKinds
} FONT_KIND;

static const char * const KindNames[FontKinds] = { "usual font", "deleted font" };

static const UINT TestFlags[] =
{
    0, DT_NOCLIP, DT_SINGLELINE, DT_WORDBREAK, DT_EXPANDTABS, DT_SINGLELINE | DT_VCENTER | DT_EXPANDTABS,
    DT_MODIFYSTRING | DT_END_ELLIPSIS | DT_SINGLELINE, DT_MODIFYSTRING | DT_EXPANDTABS, DT_CALCRECT
};

static DWORD GdiCount(void)
{
    GdiFlush();
    return GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
}

static INT Draw(HDC hdc, BOOL Ansi, UINT Flags)
{
    /* DT_MODIFYSTRING can write up to four characters behind the text */
    WCHAR Wide[32] = L"Abc def\tghi jkl";
    char Narrow[32] = "Abc def\tghi jkl";
    RECT rc = { 5, 7, 75, 107 };

    return Ansi ? DrawTextA(hdc, Narrow, -1, &rc, Flags) : DrawTextW(hdc, Wide, -1, &rc, Flags);
}

static void TestClip(FONT_KIND Kind, BOOL HasClip, BOOL Ansi, UINT Flags)
{
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbm = CreateBitmap(120, 120, 1, 32, NULL);
    HFONT hfont = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Arial");
    HRGN hrgn = CreateEllipticRgn(2, 2, 90, 110), hrgnNow = CreateRectRgn(0, 0, 0, 0);
    HGDIOBJ hbmOld, hfontOld;
    RECT rcBefore, rcNow;
    DWORD Before, After;
    char What[80];
    INT i, Ret;

    sprintf(What, "%s, flags 0x%x, %s, %s", Ansi ? "A" : "W", Flags, KindNames[Kind], HasClip ? "clipped" : "not clipped");
    ok(hdc && hbm && hfont && hrgn && hrgnNow, "%s: could not create the objects\n", What);
    hbmOld = SelectObject(hdc, hbm);
    hfontOld = SelectObject(hdc, hfont);
    if (Kind == FontDeleted)
        DeleteObject(hfont);
    if (HasClip)
        SelectClipRgn(hdc, hrgn);
    GetClipBox(hdc, &rcBefore);

    Before = GdiCount();
    for (i = 0; i < ROUNDS; i++)
        Draw(hdc, Ansi, Flags);
    After = GdiCount();
    ok(After == Before, "%s: %lu GDI objects before, %lu after %d calls\n", What, Before, After, ROUNDS);

    GetClipBox(hdc, &rcNow);
    ok(EqualRect(&rcNow, &rcBefore), "%s: clip box %s, before %s\n", What, wine_dbgstr_rect(&rcNow),
       wine_dbgstr_rect(&rcBefore));
    Ret = GetClipRgn(hdc, hrgnNow);
    ok(Ret == HasClip, "%s: GetClipRgn returned %d\n", What, Ret);
    if (Ret == 1 && HasClip)
        ok(EqualRgn(hrgnNow, hrgn), "%s: another clip region\n", What);

    SelectObject(hdc, hfontOld);
    SelectObject(hdc, hbmOld);
    DeleteDC(hdc);
    DeleteObject(hbm);
    DeleteObject(hrgn);
    DeleteObject(hrgnNow);
    if (Kind != FontDeleted)
        DeleteObject(hfont);
}

START_TEST(DrawTextClip)
{
    INT i, Kind, Variant;

    for (i = 0; i < _countof(TestFlags); i++)
    {
        for (Kind = 0; Kind < FontKinds; Kind++)
        {
            for (Variant = 0; Variant < 4; Variant++)
                TestClip(Kind, Variant & 1, Variant >> 1, TestFlags[i]);
        }
    }
}
