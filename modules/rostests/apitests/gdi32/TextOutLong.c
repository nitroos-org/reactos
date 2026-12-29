/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TextOutA, ExtTextOutA and ExtTextOutW with long texts
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows 10 (19045) draws up to 65535 characters, each at its place, and refuses more; the three calls give the same
 * picture.
 */

#include "precomp.h"

#define WIDTH   540000 /* 65535 characters of the fixed font, 8 pixels each */
#define HEIGHT  16
#define MAXLEN  70000

static DWORD *s_Bits, *s_Expected;
static char s_TextA[MAXLEN];
static WCHAR s_TextW[MAXLEN];

static INT LastColumn(void)
{
    INT x, y, Last = -1;

    for (y = 0; y < HEIGHT; y++)
        for (x = WIDTH - 1; x > Last; x--)
            if ((s_Bits[y * WIDTH + x] & 0xFFFFFF) != 0xFFFFFF)
                Last = x;
    return Last;
}

static BOOL Draw(HDC hdc, UINT Call, UINT cch)
{
    BOOL ret;

    FillMemory(s_Bits, WIDTH * HEIGHT * sizeof(DWORD), 0xFF);
    if (Call == 0)
        ret = ExtTextOutW(hdc, 0, 0, 0, NULL, s_TextW, cch, NULL);
    else if (Call == 1)
        ret = ExtTextOutA(hdc, 0, 0, 0, NULL, s_TextA, cch, NULL);
    else
        ret = TextOutA(hdc, 0, 0, s_TextA, cch);
    GdiFlush();
    return ret;
}

START_TEST(TextOutLong)
{
    static const char *Names[] = { "ExtTextOutW", "ExtTextOutA", "TextOutA" };
    static const UINT Drawn[] = { 1, 1000, 32766, 32767, 32768, 40000, 65535 };
    static const UINT Refused[] = { 65536, 70000 };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), WIDTH, -HEIGHT, 1, 32, BI_RGB } };
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (PVOID *)&s_Bits, NULL, 0);
    HGDIOBJ hOld;
    TEXTMETRICW tm;
    UINT i, Call;
    INT Last;
    BOOL ret;

    s_Expected = HeapAlloc(GetProcessHeap(), 0, WIDTH * HEIGHT * sizeof(DWORD));
    ok(hdc && hbm && s_Expected, "no memory\n");
    if (hdc && hbm && s_Expected)
    {
        for (i = 0; i < MAXLEN; i++)
        {
            s_TextA[i] = 'A';
            s_TextW[i] = L'A';
        }
        hOld = SelectObject(hdc, hbm);
        SelectObject(hdc, GetStockObject(SYSTEM_FIXED_FONT));
        GetTextMetricsW(hdc, &tm);

        for (i = 0; i < _countof(Drawn); i++)
        {
            for (Call = 0; Call < _countof(Names); Call++)
            {
                ret = Draw(hdc, Call, Drawn[i]);
                ok(ret == TRUE, "%s, %u characters: returned %d\n", Names[Call], Drawn[i], ret);
                if (Call != 0)
                {
                    ok(!memcmp(s_Bits, s_Expected, WIDTH * HEIGHT * sizeof(DWORD)), "%s, %u characters: not the text\n",
                       Names[Call], Drawn[i]);
                    continue;
                }
                CopyMemory(s_Expected, s_Bits, WIDTH * HEIGHT * sizeof(DWORD));
                Last = LastColumn();
                /* The fixed font has 8 pixels for a character */
                ok(Last >= (INT)(Drawn[i] - 1) * 8 && Last < (INT)Drawn[i] * 8, "%u characters end at %d\n", Drawn[i],
                   Last);
            }
        }
        for (i = 0; i < _countof(Refused); i++)
        {
            for (Call = 0; Call < _countof(Names); Call++)
            {
                ret = Draw(hdc, Call, Refused[i]);
                ok(ret == FALSE, "%s, %u characters: returned %d\n", Names[Call], Refused[i], ret);
                Last = LastColumn();
                ok(Last == -1, "%s, %u characters: drawn up to %d\n", Names[Call], Refused[i], Last);
            }
        }
        SelectObject(hdc, hOld);
    }
    if (s_Expected)
        HeapFree(GetProcessHeap(), 0, s_Expected);
    DeleteObject(hbm);
    DeleteDC(hdc);
}
