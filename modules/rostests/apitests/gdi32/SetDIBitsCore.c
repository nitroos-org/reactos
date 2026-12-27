/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SetDIBits, SetDIBitsToDevice and StretchDIBits with a BITMAPCOREHEADER
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The colors begin behind the 12 bytes of the header, so any value may be where a BITMAPINFOHEADER has a compression
 * and color masks. The answers are those of Windows 10 (19045).
 */

#include "precomp.h"

#define CX 16
#define CY 16

static struct
{
    BITMAPCOREHEADER bmch;
    RGBTRIPLE Colors[256];
} s_Info;

static BYTE s_Source[CX * CY];

/* A gray ramp; at the place of a compression the value BI_BITFIELDS, at the place of the masks zero or the ramp */
static void MakeInfo(BOOL Compression, BOOL ZeroMasks)
{
    BYTE *pb = (BYTE *)&s_Info;
    UINT i;

    ZeroMemory(&s_Info, sizeof(s_Info));
    s_Info.bmch.bcSize = sizeof(s_Info.bmch);
    s_Info.bmch.bcWidth = CX;
    s_Info.bmch.bcHeight = CY;
    s_Info.bmch.bcPlanes = 1;
    s_Info.bmch.bcBitCount = 8;
    for (i = 0; i < 256; i++)
    {
        s_Info.Colors[i].rgbtBlue = s_Info.Colors[i].rgbtGreen = s_Info.Colors[i].rgbtRed = (BYTE)i;
        s_Source[i] = (BYTE)i;
    }
    if (Compression)
    {
        ZeroMemory(pb + 16, 4);
        pb[16] = BI_BITFIELDS;
    }
    if (ZeroMasks)
        ZeroMemory(pb + 40, 12);
}

START_TEST(SetDIBitsCore)
{
    static const char *Names[] = { "SetDIBits", "SetDIBitsToDevice", "StretchDIBits" };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX, CY, 1, 24, BI_RGB } };
    const BITMAPINFO *Info = (const BITMAPINFO *)&s_Info;
    UINT Variant, Call, i, Wrong;
    HGDIOBJ hOld = NULL;
    HBITMAP hbm;
    BYTE *Bits;
    HDC hdc;
    INT ret;

    for (Variant = 0; Variant < 3; Variant++)
    {
        MakeInfo(Variant != 0, Variant == 1);
        for (Call = 0; Call < _countof(Names); Call++)
        {
            hdc = CreateCompatibleDC(NULL);
            hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (PVOID *)&Bits, NULL, 0);
            ok(hdc && hbm, "no bitmap\n");
            if (hdc && hbm)
            {
                FillMemory(Bits, CX * CY * 3, 0x55);
                if (Call != 0)
                    hOld = SelectObject(hdc, hbm);
                if (Call == 0)
                    ret = SetDIBits(hdc, hbm, 0, CY, s_Source, Info, DIB_RGB_COLORS);
                else if (Call == 1)
                    ret = SetDIBitsToDevice(hdc, 0, 0, CX, CY, 0, 0, 0, CY, s_Source, Info, DIB_RGB_COLORS);
                else
                    ret = StretchDIBits(hdc, 0, 0, CX, CY, 0, 0, CX, CY, s_Source, Info, DIB_RGB_COLORS, SRCCOPY);
                GdiFlush();
                ok(ret == CY, "%s, table %u: returned %d\n", Names[Call], Variant, ret);
                for (i = Wrong = 0; i < CX * CY; i++)
                    Wrong += memcmp(Bits + 3 * i, &s_Info.Colors[i], 3) != 0;
                ok(Wrong == 0, "%s, table %u: %u pixels have another color\n", Names[Call], Variant, Wrong);
                if (Call != 0)
                    SelectObject(hdc, hOld);
            }
            DeleteObject(hbm);
            DeleteDC(hdc);
        }
    }
}
