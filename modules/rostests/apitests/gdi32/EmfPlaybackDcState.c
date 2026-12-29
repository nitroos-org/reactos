/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What playing or enumerating an enhanced metafile leaves on the destination DC
 */

#include "precomp.h"

enum
{
    CB_PLAY_ALL,        /* play every record */
    CB_SKIP_RESTORE,    /* play every record but the restores */
    CB_STOP_AFTER_SAVE, /* play up to the first save, then return FALSE */
    CB_OWN_SAVE,        /* play nothing, save the DC */
    CB_SET_STATE,       /* play nothing, change the DC */
    CB_POP              /* play nothing, restore one level */
};

typedef struct
{
    INT NextLevel;
    INT GraphicsMode;
    XFORM Xform;
    INT MapMode;
    POINT ViewportOrg;
    COLORREF TextColor;
    INT BkMode;
    HGDIOBJ Pen;
    RECT Clip;
} STATE;

typedef struct
{
    int Mode;
    int Index;
    int Saves;
    int Restores;
    STATE First;
} CONTEXT_DATA;

static HPEN g_Pen;

static INT NextLevel(HDC hdc)
{
    INT Level = SaveDC(hdc);

    RestoreDC(hdc, Level);
    return Level;
}

static void GetState(HDC hdc, STATE *State)
{
    ZeroMemory(State, sizeof(*State));
    State->NextLevel = NextLevel(hdc);
    State->GraphicsMode = GetGraphicsMode(hdc);
    GetWorldTransform(hdc, &State->Xform);
    State->MapMode = GetMapMode(hdc);
    GetViewportOrgEx(hdc, &State->ViewportOrg);
    State->TextColor = GetTextColor(hdc);
    State->BkMode = GetBkMode(hdc);
    State->Pen = GetCurrentObject(hdc, OBJ_PEN);
    GetClipBox(hdc, &State->Clip);
}

#define ok_state(a, b) ok_state_(__LINE__, a, b)
static void ok_state_(int Line, const STATE *Got, const STATE *Expected)
{
    ok_(__FILE__, Line)(Got->GraphicsMode == Expected->GraphicsMode, "graphics mode %d, expected %d\n",
                        Got->GraphicsMode, Expected->GraphicsMode);
    ok_(__FILE__, Line)(!memcmp(&Got->Xform, &Expected->Xform, sizeof(XFORM)),
                        "transform %f,%f,%f,%f, expected %f,%f,%f,%f\n",
                        Got->Xform.eM11, Got->Xform.eM22, Got->Xform.eDx, Got->Xform.eDy,
                        Expected->Xform.eM11, Expected->Xform.eM22, Expected->Xform.eDx, Expected->Xform.eDy);
    ok_(__FILE__, Line)(Got->MapMode == Expected->MapMode, "map mode %d\n", Got->MapMode);
    ok_(__FILE__, Line)(Got->ViewportOrg.x == Expected->ViewportOrg.x &&
                        Got->ViewportOrg.y == Expected->ViewportOrg.y,
                        "viewport origin %ld,%ld, expected %ld,%ld\n",
                        Got->ViewportOrg.x, Got->ViewportOrg.y,
                        Expected->ViewportOrg.x, Expected->ViewportOrg.y);
    ok_(__FILE__, Line)(Got->TextColor == Expected->TextColor, "text color %lx\n", Got->TextColor);
    ok_(__FILE__, Line)(Got->BkMode == Expected->BkMode, "background mode %d\n", Got->BkMode);
    ok_(__FILE__, Line)(Got->Pen == Expected->Pen, "pen %p, expected %p\n", Got->Pen, Expected->Pen);
    ok_(__FILE__, Line)(EqualRect(&Got->Clip, &Expected->Clip), "clip %s, expected %s\n",
                        wine_dbgstr_rect(&Got->Clip), wine_dbgstr_rect(&Expected->Clip));
}

static int CALLBACK PlayProc(HDC hdc, HANDLETABLE *Table, const ENHMETARECORD *Record, int Count, LPARAM Param)
{
    CONTEXT_DATA *Data = (CONTEXT_DATA *)Param;
    BOOL IsSave = Record->iType == EMR_SAVEDC, IsRestore = Record->iType == EMR_RESTOREDC;

    if (Data->Index++ == 0)
    {
        GetState(hdc, &Data->First);
        if (Data->Mode == CB_OWN_SAVE)
            SaveDC(hdc);
        if (Data->Mode == CB_SET_STATE)
        {
            SetTextColor(hdc, RGB(255, 0, 0));
            SetBkMode(hdc, TRANSPARENT);
            SelectObject(hdc, g_Pen);
            SetViewportOrgEx(hdc, 3, 4, NULL);
            IntersectClipRect(hdc, 0, 0, 20, 20);
        }
        if (Data->Mode == CB_POP)
            ok(RestoreDC(hdc, -1), "RestoreDC failed\n");
    }

    if (Data->Mode > CB_STOP_AFTER_SAVE || (Data->Mode == CB_SKIP_RESTORE && IsRestore))
        return 1;

    ok(PlayEnhMetaFileRecord(hdc, Table, Record, Count) || !(IsSave || IsRestore),
       "record %lu failed\n", Record->iType);
    if (IsSave)
    {
        ok_int(NextLevel(hdc), Data->First.NextLevel + 1);
        if (Data->Mode == CB_STOP_AFTER_SAVE)
            return 0;
    }
    if (IsRestore)
        ok_int(NextLevel(hdc), Data->First.NextLevel);
    return 1;
}

static int CALLBACK CountProc(HDC hdc, HANDLETABLE *Table, const ENHMETARECORD *Record, int Count, LPARAM Param)
{
    CONTEXT_DATA *Data = (CONTEXT_DATA *)Param;

    if (Record->iType == EMR_SAVEDC)
        Data->Saves++;
    if (Record->iType == EMR_RESTOREDC)
        Data->Restores++;
    return 1;
}

/* A metafile with Saves calls of SaveDC, each followed by changes, then Restores calls of RestoreDC(-1) */
static HENHMETAFILE MakeMetaFile(int Saves, int Restores)
{
    RECT Frame = { 0, 0, 2000, 2000 };
    HDC hdc = CreateEnhMetaFileW(NULL, NULL, &Frame, NULL);
    XFORM Xform = { 1, 0, 0, 1, 5, 6 };
    int i;

    SetGraphicsMode(hdc, GM_ADVANCED);
    for (i = 0; i < Saves; i++)
    {
        SaveDC(hdc);
        ModifyWorldTransform(hdc, &Xform, MWT_LEFTMULTIPLY);
        SetTextColor(hdc, RGB(0, 0, 255));
    }
    Rectangle(hdc, 1, 1, 10, 10);
    for (i = 0; i < Restores; i++)
        RestoreDC(hdc, -1);
    return CloseEnhMetaFile(hdc);
}

/*
 * The DC has one save of the caller's own. Mode < 0 plays the metafile with PlayEnhMetaFile,
 * the other modes enumerate it.
 */
static void TestPlayback(HENHMETAFILE hmf, int Mode, BOOL Advanced)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 100, -100, 1, 32, BI_RGB } };
    XFORM Outer = { 1, 0, 0, 1, 7, 9 }, Inner = { 1, 0, 0, 1, 11, 13 };
    RECT rc = { 10, 20, 90, 100 };
    CONTEXT_DATA Data = { 0 };
    STATE Saved, Before, After, Restored;
    HBITMAP hbm;
    void *Bits;
    HDC hdc;
    BOOL Ret;

    winetest_push_context("mode %d, %s", Mode, Advanced ? "advanced" : "compatible");

    hdc = CreateCompatibleDC(NULL);
    hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &Bits, NULL, 0);
    SelectObject(hdc, hbm);
    SelectObject(hdc, GetStockObject(BLACK_PEN));
    if (Advanced)
    {
        SetGraphicsMode(hdc, GM_ADVANCED);
        SetWorldTransform(hdc, &Outer);
    }
    else
    {
        SetViewportOrgEx(hdc, 7, 9, NULL);
    }
    GetState(hdc, &Saved);
    SaveDC(hdc);
    if (Advanced)
        SetWorldTransform(hdc, &Inner);
    else
        SetViewportOrgEx(hdc, 11, 13, NULL);
    GetState(hdc, &Before);

    Data.Mode = Mode;
    if (Mode < 0)
        Ret = PlayEnhMetaFile(hdc, hmf, &rc);
    else
        Ret = EnumEnhMetaFile(hdc, hmf, PlayProc, &Data, &rc);
    GetState(hdc, &After);

    if (Mode == CB_STOP_AFTER_SAVE || Mode == CB_POP)
        ok(!Ret, "playback succeeded\n");
    else
        ok(Ret, "playback failed\n");

    /* the records and the callback see one level more than the caller has */
    if (Mode >= 0)
        ok_int(Data.First.NextLevel, Before.NextLevel + 1);

    if (Mode == CB_SKIP_RESTORE || Mode == CB_OWN_SAVE)
    {
        /* one level is restored: the one left open remains */
        ok_int(After.NextLevel, Before.NextLevel + 1);
        ok_state(&After, &Data.First);
    }
    else if (Mode == CB_POP)
    {
        /* the callback took the level of the playback, so the caller's own one goes */
        ok_int(After.NextLevel, Before.NextLevel - 1);
        ok_state(&After, &Saved);
    }
    else
    {
        ok_int(After.NextLevel, Before.NextLevel);
        ok_state(&After, &Before);
    }

    Ret = RestoreDC(hdc, -1);
    GetState(hdc, &Restored);
    if (Mode == CB_POP)
    {
        ok(!Ret, "RestoreDC succeeded\n");
        ok_state(&Restored, &Saved);
    }
    else if (Mode == CB_SKIP_RESTORE || Mode == CB_OWN_SAVE)
    {
        ok(Ret, "RestoreDC failed\n");
        ok_state(&Restored, &Before);
    }
    else
    {
        ok(Ret, "RestoreDC failed\n");
        ok_state(&Restored, &Saved);
    }

    DeleteDC(hdc);
    DeleteObject(hbm);
    winetest_pop_context();
}

typedef struct
{
    int Levels;
    int Index;
    BOOL Continue;
} POP_DATA;

/* restore Levels levels at the first record, then stop or play on */
static int CALLBACK PopProc(HDC hdc, HANDLETABLE *Table, const ENHMETARECORD *Record, int Count, LPARAM Param)
{
    POP_DATA *Data = (POP_DATA *)Param;

    if (Data->Index++ == 0)
    {
        ok(RestoreDC(hdc, -Data->Levels), "RestoreDC failed\n");
        return Data->Continue;
    }
    PlayEnhMetaFileRecord(hdc, Table, Record, Count);
    return 1;
}

/* A DC with two saves of the caller's own, and a callback that removes some of the saved levels */
static void TestPopLevels(HENHMETAFILE hmf, int Levels, BOOL Continue, int Removed, LONG x, LONG y)
{
    RECT rc = { 0, 0, 99, 99 };
    POP_DATA Data = { Levels, 0, Continue };
    HDC hdc = CreateCompatibleDC(NULL);
    POINT Origin;
    INT Before;

    winetest_push_context("pop %d, %s", Levels, Continue ? "go on" : "stop");

    SetViewportOrgEx(hdc, 7, 9, NULL);
    SaveDC(hdc);
    SetViewportOrgEx(hdc, 11, 13, NULL);
    SaveDC(hdc);
    SetViewportOrgEx(hdc, 15, 17, NULL);
    Before = NextLevel(hdc);

    ok(!EnumEnhMetaFile(hdc, hmf, PopProc, &Data, &rc), "enumeration succeeded\n");
    ok_int(NextLevel(hdc), Before - Removed);
    GetViewportOrgEx(hdc, &Origin);
    ok(Origin.x == x && Origin.y == y, "viewport origin %ld,%ld\n", Origin.x, Origin.y);

    DeleteDC(hdc);
    winetest_pop_context();
}

typedef struct
{
    int Count;
    LONG Relative[4];
} RESTORE_DATA;

static int CALLBACK RestoreProc(HDC hdc, HANDLETABLE *Table, const ENHMETARECORD *Record, int Count, LPARAM Param)
{
    RESTORE_DATA *Data = (RESTORE_DATA *)Param;

    if (Record->iType == EMR_RESTOREDC && Data->Count < 4)
        Data->Relative[Data->Count++] = ((const EMRRESTOREDC *)Record)->iRelative;
    return 1;
}

/* one restore record closes all the saves that are still open */
static void TestRecordedRestores(int Saves, int Restores, int Count, LONG First, LONG Second)
{
    HENHMETAFILE hmf = MakeMetaFile(Saves, Restores);
    RESTORE_DATA Data = { 0 };

    ok(EnumEnhMetaFile(NULL, hmf, RestoreProc, &Data, NULL), "enumeration failed\n");
    ok_int(Data.Count, Count);
    ok_long(Data.Relative[0], First);
    ok_long(Data.Relative[1], Second);
    DeleteEnhMetaFile(hmf);
}

/* the current position a metafile moves is put back */
static void TestCurrentPosition(void)
{
    RECT Frame = { 0, 0, 2000, 2000 }, rc = { 0, 0, 99, 99 };
    HDC hdc = CreateEnhMetaFileW(NULL, NULL, &Frame, NULL);
    HENHMETAFILE hmf;
    POINT Position;

    MoveToEx(hdc, 50, 60, NULL);
    LineTo(hdc, 70, 80);
    hmf = CloseEnhMetaFile(hdc);

    hdc = CreateCompatibleDC(NULL);
    MoveToEx(hdc, 3, 4, NULL);
    ok(PlayEnhMetaFile(hdc, hmf, &rc), "playback failed\n");
    GetCurrentPositionEx(hdc, &Position);
    ok(Position.x == 3 && Position.y == 4, "current position %ld,%ld\n", Position.x, Position.y);
    DeleteDC(hdc);
    DeleteEnhMetaFile(hmf);
}

START_TEST(EmfPlaybackDcState)
{
    HENHMETAFILE Balanced, Unbalanced, Unbalanced2;
    CONTEXT_DATA Data = { 0 };
    int Advanced, Mode;

    g_Pen = CreatePen(PS_SOLID, 1, RGB(0, 255, 0));
    Balanced = MakeMetaFile(1, 1);
    Unbalanced = MakeMetaFile(1, 0);
    Unbalanced2 = MakeMetaFile(2, 0);
    ok(Balanced && Unbalanced && Unbalanced2, "no metafile\n");

    /* the recording closes the saves that are still open */
    ok(EnumEnhMetaFile(NULL, Unbalanced, CountProc, &Data, NULL), "enumeration failed\n");
    ok_int(Data.Saves, 1);
    ok_int(Data.Restores, 1);
    TestRecordedRestores(2, 0, 1, -2, 0);
    TestRecordedRestores(3, 0, 1, -3, 0);
    TestRecordedRestores(3, 1, 2, -1, -2);

    TestCurrentPosition();

    TestPopLevels(Balanced, 1, FALSE, 1, 11, 13);
    TestPopLevels(Balanced, 2, FALSE, 2, 7, 9);
    TestPopLevels(Balanced, 3, FALSE, 2, 7, 9);
    TestPopLevels(Balanced, 2, TRUE, 2, 7, 9);
    TestPopLevels(Balanced, 3, TRUE, 2, 7, 9);

    for (Advanced = 0; Advanced <= 1; Advanced++)
    {
        TestPlayback(Balanced, -1, Advanced);
        TestPlayback(Unbalanced, -1, Advanced);
        TestPlayback(Unbalanced2, -1, Advanced);
        TestPlayback(Unbalanced, CB_PLAY_ALL, Advanced);
        for (Mode = CB_PLAY_ALL; Mode <= CB_POP; Mode++)
            TestPlayback(Balanced, Mode, Advanced);
    }

    DeleteEnhMetaFile(Balanced);
    DeleteEnhMetaFile(Unbalanced);
    DeleteEnhMetaFile(Unbalanced2);
    DeleteObject(g_Pen);
}
