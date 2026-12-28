/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test DrawText after the selected font was deleted, and on a metafile DC
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <winnls.h>

#define TEST_TEXT L"Abc def\tghi jkl"

static const UINT g_Flags[] =
{
    0, DT_CALCRECT, DT_SINGLELINE, DT_CALCRECT | DT_SINGLELINE, DT_WORDBREAK, DT_CALCRECT | DT_WORDBREAK,
    DT_EXPANDTABS, DT_CALCRECT | DT_EXPANDTABS, DT_SINGLELINE | DT_VCENTER, DT_END_ELLIPSIS | DT_SINGLELINE
};

/* Leaves a pattern where the next call gets its stack frames */
static DECLSPEC_NOINLINE VOID
ScrubStack(DWORD Pattern)
{
    volatile DWORD Stack[4096];
    ULONG i;

    for (i = 0; i < _countof(Stack); i++)
        Stack[i] = Pattern;
}

/* The first flag sets of g_Flags are the ones measured on Windows 10 */
#define MEASURED_FLAGS 6

typedef enum
{
    FontStock,
    FontSelected,           /* our own font, selected */
    FontDeletedSelected     /* the same, deleted while it is selected */
} FONT_STATE;

static HFONT g_hFont;

static HDC
CreateTestDC(FONT_STATE State)
{
    HDC hdc = CreateCompatibleDC(NULL);

    ok(hdc != NULL, "CreateCompatibleDC failed\n");
    if (State != FontStock)
    {
        g_hFont = CreateFontW(-32, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Arial");
        ok(g_hFont != NULL, "CreateFontW failed\n");
        SelectObject(hdc, g_hFont);
        if (State == FontDeletedSelected)
            DeleteObject(g_hFont);
    }
    return hdc;
}

static VOID
DeleteTestDC(HDC hdc, FONT_STATE State)
{
    DeleteDC(hdc);
    if (State == FontSelected)
        DeleteObject(g_hFont);
}

static INT
CallDrawText(HDC hdc, BOOL bAnsi, UINT Flags, PRECT prc, DWORD Pattern)
{
    WCHAR Wide[] = TEST_TEXT;
    char Narrow[] = "Abc def\tghi jkl";

    SetRect(prc, 5, 7, 75, 107);
    ScrubStack(Pattern);
    if (bAnsi)
        return DrawTextA(hdc, Narrow, -1, prc, Flags);
    return DrawTextW(hdc, Wide, -1, prc, Flags);
}

typedef struct
{
    int cText;
    int cClip;
} RECORDS;

static int CALLBACK
CountRecords(HDC hdc, HANDLETABLE *pTable, METARECORD *pRecord, int cObjects, LPARAM lParam)
{
    RECORDS *pRecords = (RECORDS *)lParam;

    if (pRecord->rdFunction == META_EXTTEXTOUT || pRecord->rdFunction == META_TEXTOUT)
        pRecords->cText++;
    if (pRecord->rdFunction == META_INTERSECTCLIPRECT)
        pRecords->cClip++;
    return 1;
}

/* Lines measured on Windows 10 */
static VOID
Test_MetafileDC(VOID)
{
    static const UINT Flags[] = { 0, DT_CALCRECT, DT_SINGLELINE, DT_CALCRECT | DT_SINGLELINE };
    static const char *Text[] = { "Abc", "A&bc", "Abc\ndef" };
    WCHAR Wide[16];
    char Narrow[16];
    RECORDS Records;
    RECT rc, rcExpected;
    HMETAFILE hmf;
    HDC hdc;
    INT i, j, bAnsi, Ret;
    DWORD Error;

    for (bAnsi = 0; bAnsi < 2; bAnsi++)
    {
        for (i = 0; i < _countof(Text); i++)
        {
            for (j = 0; j < _countof(Flags); j++)
            {
                strcpy(Narrow, Text[i]);
                MultiByteToWideChar(CP_ACP, 0, Text[i], -1, Wide, _countof(Wide));

                hdc = CreateMetaFileW(NULL);
                ok(hdc != NULL, "CreateMetaFileW failed\n");
                SetRect(&rc, 5, 7, 75, 107);
                SetLastError(0xdeadbeef);
                if (bAnsi)
                    Ret = DrawTextA(hdc, Narrow, -1, &rc, Flags[j]);
                else
                    Ret = DrawTextW(hdc, Wide, -1, &rc, Flags[j]);
                Error = GetLastError();
                hmf = CloseMetaFile(hdc);
                ok(hmf != NULL, "CloseMetaFile failed\n");

                ZeroMemory(&Records, sizeof(Records));
                EnumMetaFile(NULL, hmf, CountRecords, (LPARAM)&Records);
                DeleteMetaFile(hmf);

                SetRect(&rcExpected, 5, 7, 75, 107);
                if (Flags[j] & DT_CALCRECT)
                    SetRect(&rcExpected, 5, 7, 5, 7);
                ok(Ret == 1 && Error == ERROR_SUCCESS, "%d %d 0x%x: Ret = %d, error %lu\n",
                   bAnsi, i, Flags[j], Ret, Error);
                ok(EqualRect(&rc, &rcExpected), "%d %d 0x%x: rc = %s\n",
                   bAnsi, i, Flags[j], wine_dbgstr_rect(&rc));
                ok(Records.cText == 0 && Records.cClip == 1, "%d %d 0x%x: %d text, %d clip records\n",
                   bAnsi, i, Flags[j], Records.cText, Records.cClip);
            }
        }
    }
}

/* Not measured on Windows: these calls keep returning 0 and leave the rectangle as given */
static VOID
Test_MetafileDCOtherCalls(VOID)
{
    static const struct
    {
        UINT Flags;
        int iTabLength, iLeftMargin, iRightMargin;
        UINT uiLengthDrawn;
    } Calls[] =
    {
        { DT_SINGLELINE | DT_WORDBREAK },
        { DT_CALCRECT | DT_SINGLELINE | DT_WORDBREAK },
        { 0, 4 },
        { 0, 0, 2 },
        { 0, 0, 0, 3 },
        { 0, 0, 0, 0, 9 },
        { DT_CALCRECT, 0, 2, 3 }
    };
    DRAWTEXTPARAMS Params;
    RECORDS Records;
    RECT rc, rcExpected;
    HMETAFILE hmf;
    HDC hdc;
    INT i, Ret;

    for (i = 0; i < _countof(Calls); i++)
    {
        WCHAR Text[] = L"Abc";

        ZeroMemory(&Params, sizeof(Params));
        Params.cbSize = sizeof(Params);
        Params.iTabLength = Calls[i].iTabLength;
        Params.iLeftMargin = Calls[i].iLeftMargin;
        Params.iRightMargin = Calls[i].iRightMargin;
        Params.uiLengthDrawn = Calls[i].uiLengthDrawn;

        hdc = CreateMetaFileW(NULL);
        ok(hdc != NULL, "CreateMetaFileW failed\n");
        SetRect(&rc, 5, 7, 75, 107);
        Ret = DrawTextExW(hdc, Text, -1, &rc, Calls[i].Flags, &Params);
        hmf = CloseMetaFile(hdc);
        ok(hmf != NULL, "CloseMetaFile failed\n");

        ZeroMemory(&Records, sizeof(Records));
        EnumMetaFile(NULL, hmf, CountRecords, (LPARAM)&Records);
        DeleteMetaFile(hmf);

        SetRect(&rcExpected, 5, 7, 75, 107);
        ok(Ret == 0, "%d: Ret = %d\n", i, Ret);
        ok(EqualRect(&rc, &rcExpected), "%d: rc = %s\n", i, wine_dbgstr_rect(&rc));
        /* With DT_CALCRECT nothing is drawn */
        ok((Records.cText != 0) == !(Calls[i].Flags & DT_CALCRECT), "%d: %d text records\n",
           i, Records.cText);
    }
}

START_TEST(DrawTextNoFont)
{
    HDC hdc;
    RECT rc, rcFirst, rcLive;
    INT i, j, bAnsi, Ret, RetFirst, RetLive, cDifferent;

    for (bAnsi = 0; bAnsi < 2; bAnsi++)
    {
        /* Control: the stock font */
        hdc = CreateTestDC(FontStock);
        Ret = CallDrawText(hdc, bAnsi, DT_CALCRECT | DT_SINGLELINE, &rc, 0x11111111);
        ok(Ret > 0 && Ret < 100, "Ret = %d\n", Ret);
        ok(rc.left == 5 && rc.top == 7 && rc.right > 5 && rc.bottom == 7 + Ret,
           "rc = %s, Ret = %d\n", wine_dbgstr_rect(&rc), Ret);
        DeleteTestDC(hdc, FontStock);

        /* The selected font was deleted: the results must not depend on what was on the stack */
        for (i = 0; i < _countof(g_Flags); i++)
        {
            hdc = CreateTestDC(FontSelected);
            RetLive = CallDrawText(hdc, bAnsi, g_Flags[i], &rcLive, 0x11111111);
            DeleteTestDC(hdc, FontSelected);

            cDifferent = 0;
            RetFirst = 0;
            SetRectEmpty(&rcFirst);
            for (j = 0; j < 20; j++)
            {
                hdc = CreateTestDC(FontDeletedSelected);
                Ret = CallDrawText(hdc, bAnsi, g_Flags[i], &rc, (j & 1) ? 0x22222222 : 0x11111111);
                DeleteTestDC(hdc, FontDeletedSelected);
                if (j == 0)
                {
                    RetFirst = Ret;
                    rcFirst = rc;
                }
                else if (Ret != RetFirst || !EqualRect(&rc, &rcFirst))
                {
                    cDifferent++;
                }
            }
            ok(cDifferent == 0, "%s flags 0x%x: %d of 19 calls differ from the first (Ret = %d, rc = %s)\n",
               bAnsi ? "A" : "W", g_Flags[i], cDifferent, RetFirst, wine_dbgstr_rect(&rcFirst));

            /* Windows 10 keeps a selected font usable after DeleteObject: the same results as before */
            if (i < MEASURED_FLAGS)
            {
                todo_ros
                ok(RetFirst == RetLive && EqualRect(&rcFirst, &rcLive),
                   "%s flags 0x%x: Ret = %d, rc = %s, expected %d, %s\n", bAnsi ? "A" : "W", g_Flags[i],
                   RetFirst, wine_dbgstr_rect(&rcFirst), RetLive, wine_dbgstr_rect(&rcLive));
            }
        }
    }

    Test_MetafileDC();
    Test_MetafileDCOtherCalls();
}
