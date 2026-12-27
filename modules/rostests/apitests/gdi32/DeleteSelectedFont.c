/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A font that is deleted while a DC has it selected
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The font stays usable, in the DC and by its handle, until the last DC or saved DC state lets go of it. Deleting it again
 * succeeds until then. It cannot be selected any more. All answers are those of Windows 10.
 */

#include "precomp.h"

#define WIDTH  160
#define HEIGHT 60
#define ROUNDS 10000

typedef struct
{
    HDC hdc;
    HBITMAP hbm;
    HGDIOBJ hbmOld;
    DWORD *Bits;
} CANVAS;

typedef struct
{
    TEXTMETRICW tm;
    WCHAR Face[LF_FACESIZE];
    SIZE Extent;
    DWORD Bits[WIDTH * HEIGHT];
} PICTURE;

static HFONT s_hStock;
static PICTURE s_Mine, s_Stock, s_Now;

/* With a DIB section gdi32 selects a font by a system call, else by a command in the batch */
static BOOL CreateCanvas(CANVAS *Canvas, BOOL DibSection)
{
    BITMAPINFO bmi;

    ZeroMemory(Canvas, sizeof(*Canvas));
    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = WIDTH;
    bmi.bmiHeader.biHeight = -HEIGHT;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    Canvas->hdc = CreateCompatibleDC(NULL);
    if (DibSection)
        Canvas->hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)&Canvas->Bits, NULL, 0);
    else
        Canvas->hbm = CreateBitmap(WIDTH, HEIGHT, 1, 32, NULL);
    ok(Canvas->hdc && Canvas->hbm, "no DC or bitmap\n");
    if (!Canvas->hdc || !Canvas->hbm)
        return FALSE;
    Canvas->hbmOld = SelectObject(Canvas->hdc, Canvas->hbm);
    return TRUE;
}

static void DeleteCanvas(CANVAS *Canvas)
{
    if (Canvas->hdc)
        ok(DeleteDC(Canvas->hdc), "DeleteDC failed\n");
    if (Canvas->hbm)
        ok(DeleteObject(Canvas->hbm), "the bitmap is not deleted\n");
    ZeroMemory(Canvas, sizeof(*Canvas));
}

static HFONT CreateMine(void)
{
    HFONT hFont = CreateFontW(-32, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Arial");

    ok(hFont != NULL, "no font\n");
    return hFont;
}

static LONG GdiCount(void)
{
    GdiFlush();
    return GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
}

static void GetPicture(CANVAS *Canvas, PICTURE *Picture)
{
    BITMAPINFO bmi;

    ZeroMemory(Picture, sizeof(*Picture));
    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = WIDTH;
    bmi.bmiHeader.biHeight = -HEIGHT;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;

    GetTextMetricsW(Canvas->hdc, &Picture->tm);
    GetTextFaceW(Canvas->hdc, _countof(Picture->Face), Picture->Face);
    GetTextExtentPoint32W(Canvas->hdc, L"HgM", 3, &Picture->Extent);
    PatBlt(Canvas->hdc, 0, 0, WIDTH, HEIGHT, WHITENESS);
    TextOutW(Canvas->hdc, 4, 4, L"HgM", 3);
    if (Canvas->Bits)
    {
        GdiFlush();
        CopyMemory(Picture->Bits, Canvas->Bits, sizeof(Picture->Bits));
    }
    else
    {
        GetDIBits(Canvas->hdc, Canvas->hbm, 0, HEIGHT, Picture->Bits, &bmi, DIB_RGB_COLORS);
    }
}

/* The DC has our font, or the stock font: what it says and draws is what that font gives when nothing is deleted */
#define CheckDC(What, Canvas, Font, Expected) CheckDC_(__LINE__, What, Canvas, Font, Expected)
static void CheckDC_(int Line, const char *What, CANVAS *Canvas, HFONT hFont, const PICTURE *Expected)
{
    HGDIOBJ hCurrent = GetCurrentObject(Canvas->hdc, OBJ_FONT);
    UINT i, Different = 0;

    ok_(__FILE__, Line)(hCurrent == hFont, "%s: the DC has the font %p, not %p\n", What, hCurrent, hFont);
    GetPicture(Canvas, &s_Now);
    ok_(__FILE__, Line)(!memcmp(&s_Now.tm, &Expected->tm, sizeof(s_Now.tm)), "%s: height %ld, not %ld\n", What,
                        s_Now.tm.tmHeight, Expected->tm.tmHeight);
    ok_(__FILE__, Line)(!lstrcmpW(s_Now.Face, Expected->Face), "%s: face '%ls', not '%ls'\n", What, s_Now.Face, Expected->Face);
    ok_(__FILE__, Line)(s_Now.Extent.cx == Expected->Extent.cx && s_Now.Extent.cy == Expected->Extent.cy,
                        "%s: extent %ldx%ld, not %ldx%ld\n", What, s_Now.Extent.cx, s_Now.Extent.cy, Expected->Extent.cx,
                        Expected->Extent.cy);
    for (i = 0; i < _countof(s_Now.Bits); i++)
        Different += (s_Now.Bits[i] & 0xFFFFFF) != (Expected->Bits[i] & 0xFFFFFF);
    ok_(__FILE__, Line)(Different == 0, "%s: %u pixels are different\n", What, Different);
}

#define CheckHandle(What, hFont, Usable) CheckHandle_(__LINE__, What, hFont, Usable)
static void CheckHandle_(int Line, const char *What, HFONT hFont, BOOL Usable)
{
    LOGFONTW lf;
    int Size;

    ZeroMemory(&lf, sizeof(lf));
    Size = GetObjectW(hFont, sizeof(lf), &lf);
    ok_(__FILE__, Line)(Size == (Usable ? sizeof(lf) : 0), "%s: GetObject returned %d\n", What, Size);
    if (Usable)
    {
        ok_(__FILE__, Line)(GetObjectType(hFont) == OBJ_FONT, "%s: no font any more\n", What);
        ok_(__FILE__, Line)(lf.lfHeight == -32 && !lstrcmpW(lf.lfFaceName, L"Arial"), "%s: height %ld, face '%ls'\n", What,
                            lf.lfHeight, lf.lfFaceName);
    }
}

#define CheckDelete(What, hFont, Expected) CheckDelete_(__LINE__, What, hFont, Expected)
static void CheckDelete_(int Line, const char *What, HFONT hFont, BOOL Expected)
{
    BOOL Ret = DeleteObject(hFont);

    ok_(__FILE__, Line)(!Ret == !Expected, "%s: DeleteObject returned %d\n", What, Ret);
}

#define CheckSelect(What, hdc, hFont, hExpected) CheckSelect_(__LINE__, What, hdc, hFont, hExpected)
static void CheckSelect_(int Line, const char *What, HDC hdc, HFONT hFont, HGDIOBJ hExpected)
{
    HGDIOBJ hOld = SelectObject(hdc, hFont);

    ok_(__FILE__, Line)(hOld == hExpected, "%s: SelectObject returned %p, not %p\n", What, hOld, hExpected);
}

static void TestOneDC(BOOL DibSection)
{
    CANVAS A;
    HFONT hFont;
    LONG Count;

    if (!CreateCanvas(&A, DibSection))
        return;
    CheckDC("new DC", &A, s_hStock, &s_Stock);

    hFont = CreateMine();
    CheckSelect("select", A.hdc, hFont, s_hStock);
    Count = GdiCount();
    CheckDelete("delete", hFont, TRUE);
    ok(GdiCount() == Count, "the font counts no more: %ld objects, before %ld\n", GdiCount(), Count);
    CheckHandle("deleted", hFont, TRUE);
    CheckDC("deleted", &A, hFont, &s_Mine);
    CheckDelete("delete again", hFont, TRUE);
    CheckHandle("deleted twice", hFont, TRUE);
    CheckDC("deleted twice", &A, hFont, &s_Mine);
    CheckSelect("select again", A.hdc, hFont, NULL);
    CheckDC("selected again", &A, hFont, &s_Mine);

    CheckSelect("deselect", A.hdc, s_hStock, hFont);
    ok(GdiCount() == Count - 1, "%ld objects after the deselect, before %ld\n", GdiCount(), Count);
    CheckHandle("deselected", hFont, FALSE);
    CheckDC("deselected", &A, s_hStock, &s_Stock);
    CheckSelect("select after the deselect", A.hdc, hFont, NULL);
    CheckDC("after that", &A, s_hStock, &s_Stock);
    CheckDelete("delete after the deselect", hFont, FALSE);

    /* The same with another scale: the font has to be made in another size after the delete */
    hFont = CreateMine();
    CheckSelect("select the second", A.hdc, hFont, s_hStock);
    CheckDelete("delete the second", hFont, TRUE);
    SetMapMode(A.hdc, MM_ANISOTROPIC);
    SetWindowExtEx(A.hdc, 2, 2, NULL);
    GetPicture(&A, &s_Now);
    ok(s_Now.tm.tmHeight >= 34 && s_Now.tm.tmHeight <= 38, "half the size: height %ld\n", s_Now.tm.tmHeight);
    ok(memcmp(s_Now.Bits, s_Mine.Bits, sizeof(s_Now.Bits)), "half the size: the same pixels\n");
    SetMapMode(A.hdc, MM_TEXT);
    CheckDC("full size again", &A, hFont, &s_Mine);
    CheckSelect("deselect the second", A.hdc, s_hStock, hFont);
    CheckHandle("the second, deselected", hFont, FALSE);

    /* Not selected any more: gone at once */
    hFont = CreateMine();
    CheckSelect("select the third", A.hdc, hFont, s_hStock);
    CheckSelect("deselect the third", A.hdc, s_hStock, hFont);
    CheckDelete("delete the third", hFont, TRUE);
    CheckHandle("the third, deleted", hFont, FALSE);
    CheckDelete("delete the third again", hFont, FALSE);
    DeleteCanvas(&A);
}

static void TestTwoDCs(BOOL DibSection)
{
    CANVAS A, B;
    HFONT hFont;

    if (!CreateCanvas(&A, DibSection) || !CreateCanvas(&B, DibSection))
        return;

    /* A deleted font is not selected into a second DC */
    hFont = CreateMine();
    CheckSelect("first DC", A.hdc, hFont, s_hStock);
    CheckDelete("delete", hFont, TRUE);
    CheckSelect("second DC", B.hdc, hFont, NULL);
    CheckDC("second DC", &B, s_hStock, &s_Stock);
    CheckDC("first DC", &A, hFont, &s_Mine);
    CheckSelect("first DC, deselect", A.hdc, s_hStock, hFont);
    CheckHandle("deselected", hFont, FALSE);

    /* Both have it: the last one counts */
    hFont = CreateMine();
    CheckSelect("first DC", A.hdc, hFont, s_hStock);
    CheckSelect("second DC", B.hdc, hFont, s_hStock);
    CheckDelete("delete", hFont, TRUE);
    CheckDC("both, first DC", &A, hFont, &s_Mine);
    CheckDC("both, second DC", &B, hFont, &s_Mine);
    CheckSelect("first DC, deselect", A.hdc, s_hStock, hFont);
    CheckHandle("the second DC has it", hFont, TRUE);
    CheckDC("the second DC has it", &B, hFont, &s_Mine);
    CheckDelete("delete again", hFont, TRUE);
    CheckDC("the second DC has it, deleted again", &B, hFont, &s_Mine);
    CheckSelect("second DC, deselect", B.hdc, s_hStock, hFont);
    CheckHandle("both deselected", hFont, FALSE);
    CheckDelete("delete after that", hFont, FALSE);

    /* The DC goes */
    hFont = CreateMine();
    CheckSelect("first DC", A.hdc, hFont, s_hStock);
    CheckDelete("delete", hFont, TRUE);
    CheckHandle("deleted", hFont, TRUE);
    DeleteCanvas(&A);
    CheckHandle("the DC is deleted", hFont, FALSE);
    CheckDelete("delete after the DC", hFont, FALSE);
    DeleteCanvas(&B);
}

static void TestSavedStates(BOOL DibSection)
{
    CANVAS A;
    HFONT hFont;

    if (!CreateCanvas(&A, DibSection))
        return;

    /* Only a saved state has it */
    hFont = CreateMine();
    CheckSelect("select", A.hdc, hFont, s_hStock);
    ok(SaveDC(A.hdc) == 1, "SaveDC failed\n");
    CheckSelect("deselect", A.hdc, s_hStock, hFont);
    CheckDelete("delete", hFont, TRUE);
    CheckHandle("saved", hFont, TRUE);
    ok(RestoreDC(A.hdc, -1), "RestoreDC failed\n");
    CheckDC("restored", &A, hFont, &s_Mine);
    CheckHandle("restored", hFont, TRUE);
    CheckSelect("deselect the restored one", A.hdc, s_hStock, hFont);
    CheckHandle("deselected", hFont, FALSE);

    /* The DC and a saved state have it */
    hFont = CreateMine();
    CheckSelect("select", A.hdc, hFont, s_hStock);
    ok(SaveDC(A.hdc) == 1, "SaveDC failed\n");
    CheckDelete("delete", hFont, TRUE);
    CheckSelect("deselect", A.hdc, s_hStock, hFont);
    CheckHandle("the saved state has it", hFont, TRUE);
    ok(RestoreDC(A.hdc, -1), "RestoreDC failed\n");
    CheckDC("restored", &A, hFont, &s_Mine);
    CheckSelect("deselect the restored one", A.hdc, s_hStock, hFont);
    CheckHandle("deselected", hFont, FALSE);
    DeleteCanvas(&A);
}

static void TestCount(BOOL DibSection)
{
    LONG Before = GdiCount(), After;
    CANVAS A;
    HFONT hFont;
    int i, Deleted = 0, Selected = 0;

    if (!CreateCanvas(&A, DibSection))
        return;
    for (i = 0; i < ROUNDS; i++)
    {
        hFont = CreateFontW(-32, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET, 0, 0, 0, 0, L"Arial");
        Selected += SelectObject(A.hdc, hFont) == s_hStock;
        Deleted += DeleteObject(hFont) != 0;
        if (i % 10 == 0)
        {
            SaveDC(A.hdc);
            SelectObject(A.hdc, s_hStock);
            RestoreDC(A.hdc, -1);
        }
        SelectObject(A.hdc, s_hStock);
    }
    DeleteCanvas(&A);
    After = GdiCount();
    ok(Selected == ROUNDS && Deleted == ROUNDS, "%d fonts selected, %d deleted, of %d\n", Selected, Deleted, ROUNDS);
    ok(After == Before, "%ld GDI objects before, %ld after %d rounds\n", Before, After, ROUNDS);
}

/* The process ends while a DC and a saved state still have a deleted font: the kernel frees all of it (a debug build
   asserts when something is left, or is freed twice) */
static void LeaveOneBehind(void)
{
    HDC hdc = CreateCompatibleDC(NULL);
    HFONT hFont = CreateMine();

    CheckSelect("left behind", hdc, hFont, s_hStock);
    ok(SaveDC(hdc) == 1, "SaveDC failed\n");
    CheckDelete("left behind", hFont, TRUE);
    CheckHandle("left behind", hFont, TRUE);
}

START_TEST(DeleteSelectedFont)
{
    CANVAS A;
    HFONT hFont;
    int DibSection;

    s_hStock = GetStockObject(SYSTEM_FONT);
    if (!CreateCanvas(&A, TRUE))
        return;
    GetPicture(&A, &s_Stock);
    hFont = CreateMine();
    SelectObject(A.hdc, hFont);
    GetPicture(&A, &s_Mine);
    SelectObject(A.hdc, s_hStock);
    DeleteObject(hFont);
    DeleteCanvas(&A);
    ok(s_Mine.tm.tmHeight != s_Stock.tm.tmHeight && memcmp(s_Mine.Bits, s_Stock.Bits, sizeof(s_Mine.Bits)),
       "the two fonts cannot be told apart\n");

    for (DibSection = 0; DibSection < 2; DibSection++)
    {
        TestOneDC(DibSection);
        TestTwoDCs(DibSection);
        TestSavedStates(DibSection);
        TestCount(DibSection);
    }
    LeaveOneBehind();
}
