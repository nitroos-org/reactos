/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Icon, cursor and NE files built by the icon extraction tests
 */

#pragma once

#define ICONDATA_OFFSET 22 /* one directory entry */

typedef struct _ICONSPEC
{
    WORD Type;      /* 1 icon, 2 cursor */
    WORD Bpp;
    BOOL Core;      /* BITMAPCOREHEADER */
    int SizeImage;  /* 0: biSizeImage 0, 1: both bitmaps, 2: the color bitmap only */
    BOOL NoMask;    /* the file ends behind the color bitmap */
} ICONSPEC;

static void Set16(BYTE *p, WORD v) { memcpy(p, &v, sizeof(v)); }
static void Set32(BYTE *p, DWORD v) { memcpy(p, &v, sizeof(v)); }

/* A 16x16 image: red everywhere, the left half transparent. Returns the bytes of header, colors and bitmaps */
static DWORD BuildImage(BYTE *p, const ICONSPEC *Spec)
{
    DWORD Header = Spec->Core ? sizeof(BITMAPCOREHEADER) : sizeof(BITMAPINFOHEADER);
    DWORD Colors = Spec->Bpp <= 8 ? (1 << Spec->Bpp) : 0;
    DWORD Entry = Spec->Core ? sizeof(RGBTRIPLE) : sizeof(RGBQUAD);
    DWORD Stride = ((16 * Spec->Bpp + 31) / 32) * 4;
    DWORD Xor = Stride * 16, And = 4 * 16;
    BYTE *Bits = p + Header + Colors * Entry, *Mask = Bits + Xor;
    DWORD x, y;

    if (Spec->Core)
    {
        Set32(p, Header);
        Set16(p + 4, 16);
        Set16(p + 6, 32);
        Set16(p + 8, 1);
        Set16(p + 10, Spec->Bpp);
    }
    else
    {
        Set32(p, Header);
        Set32(p + 4, 16);
        Set32(p + 8, 32);
        Set16(p + 12, 1);
        Set16(p + 14, Spec->Bpp);
        Set32(p + 20, Spec->SizeImage == 0 ? 0 : Spec->SizeImage == 1 ? Xor + And : Xor);
    }
    if (Colors)
        p[Header + Entry + 2] = 0xFF; /* color 1 is red */

    for (y = 0; y < 16; y++)
    {
        for (x = 0; x < 16; x++)
        {
            BYTE *Row = Bits + y * Stride;
            switch (Spec->Bpp)
            {
                case 1: Row[x / 8] = 0xFF; break;
                case 4: Row[x / 2] = 0x11; break;
                case 8: Row[x] = 1; break;
                case 16: Set16(Row + x * 2, 0x7C00); break;
                case 24: Row[x * 3 + 2] = 0xFF; break;
                case 32: Row[x * 4 + 2] = 0xFF; break;
            }
        }
        if (!Spec->NoMask)
            Mask[y * 4] = 0xFF;
    }

    return Header + Colors * Entry + Xor + (Spec->NoMask ? 0 : And);
}

/* An .ico or .cur file with one image; the buffer must hold 2048 bytes */
static DWORD BuildIconFile(BYTE *File, const ICONSPEC *Spec)
{
    DWORD Size;

    memset(File, 0, 2048);
    Size = BuildImage(File + ICONDATA_OFFSET, Spec);
    Set16(File + 2, Spec->Type);
    Set16(File + 4, 1);
    File[6] = 16;
    File[7] = 16;
    Set16(File + 10, Spec->Type == 1 ? 1 : 3);         /* planes, or hotspot x */
    Set16(File + 12, Spec->Type == 1 ? Spec->Bpp : 4); /* bits, or hotspot y */
    Set32(File + 14, Size);
    Set32(File + 18, ICONDATA_OFFSET);
    return ICONDATA_OFFSET + Size;
}

#define NE_HEADER_AT    64
#define NE_TABLE_AT     128
#define NE_GROUP_AT     256
#define NE_ICON_AT      512
#define NE_GROUP_NAME   (NE_TABLE_AT + 2 + 8 + 12 + 8) /* NE_NAMEINFO of the group */
#define NE_ICON_NAME    (NE_TABLE_AT + 2 + 8)          /* NE_NAMEINFO of the image */

/* A 16-bit module with one icon group of one 8bpp image; the image ends the file and
 * stops short of the alignment unit its length is rounded up to */
static DWORD BuildNeFile(BYTE *File)
{
    static const ICONSPEC Spec = { 1, 8, FALSE, 0, FALSE };
    DWORD Size;
    BYTE *p;

    memset(File, 0, 2048);
    Set16(File, IMAGE_DOS_SIGNATURE);
    Set32(File + 60, NE_HEADER_AT);
    Set16(File + NE_HEADER_AT, IMAGE_OS2_SIGNATURE);
    Set16(File + NE_HEADER_AT + 36, NE_TABLE_AT - NE_HEADER_AT);       /* ne_rsrctab */
    Set16(File + NE_HEADER_AT + 38, NE_TABLE_AT - NE_HEADER_AT + 64);  /* ne_restab */

    Size = BuildImage(File + NE_ICON_AT, &Spec);

    p = File + NE_TABLE_AT;
    Set16(p, 4); /* alignment shift */
    Set16(p + 2, 0x8000 | 3); /* RT_ICON */
    Set16(p + 4, 1);
    Set16(File + NE_ICON_NAME, NE_ICON_AT >> 4);
    Set16(File + NE_ICON_NAME + 2, (Size + 15) >> 4);
    Set16(File + NE_ICON_NAME + 6, 0x8001);
    Set16(File + NE_GROUP_NAME - 8, 0x8000 | 14); /* RT_GROUP_ICON */
    Set16(File + NE_GROUP_NAME - 6, 1);
    Set16(File + NE_GROUP_NAME, NE_GROUP_AT >> 4);
    Set16(File + NE_GROUP_NAME + 2, 2);
    Set16(File + NE_GROUP_NAME + 6, 0x8001);

    p = File + NE_GROUP_AT;
    Set16(p + 2, 1);
    Set16(p + 4, 1);
    p[6] = 16;
    p[7] = 16;
    Set16(p + 10, 1);
    Set16(p + 12, 8);
    Set32(p + 14, Size);
    Set16(p + 18, 1); /* image id */

    return NE_ICON_AT + Size;
}

static BOOL WriteTestFile(const WCHAR *Path, const void *Data, DWORD Size)
{
    DWORD Written = 0;
    HANDLE File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(File, Data, Size, &Written, NULL);
    CloseHandle(File);
    return Written == Size;
}
