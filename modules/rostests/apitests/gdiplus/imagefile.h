/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Small image files built in memory by the image decoding tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Every builder takes the width and height written into the header. With Full set the pixels follow,
 * without it the file stops where they would start.
 */

#pragma once

/* CLSID_WICImagingFactory, which no library of the tests defines */
static const GUID FactoryClass = { 0xcacaf262, 0x9370, 0x4615, { 0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a } };

typedef enum
{
    Bmp24, Bmp32, BmpRle8, BmpRle4, PngRgb, PngRgba, IcoDib, TiffRgb, DdsBc1, Tga24, ImageKinds
} IMAGEKIND;

static const char *ImageNames[ImageKinds] =
{
    "bmp 24", "bmp 32", "bmp rle8", "bmp rle4", "png rgb", "png rgba", "ico", "tiff", "dds", "tga"
};

static BYTE *Put8(BYTE *p, BYTE v) { *p++ = v; return p; }
static BYTE *Put16(BYTE *p, WORD v) { memcpy(p, &v, sizeof(v)); return p + sizeof(v); }
static BYTE *Put32(BYTE *p, DWORD v) { memcpy(p, &v, sizeof(v)); return p + sizeof(v); }
static BYTE *PutBE32(BYTE *p, DWORD v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
    return p + 4;
}

static BYTE Shade(DWORD x, DWORD y, DWORD c) { return (BYTE)(x * 7 + y * 13 + c * 31); }

static DWORD Crc32(const BYTE *p, DWORD n)
{
    DWORD crc = ~0u, i;

    while (n--)
    {
        crc ^= *p++;
        for (i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
    }
    return ~crc;
}

static BYTE *PutChunk(BYTE *p, const char *Type, const BYTE *Data, DWORD Size)
{
    BYTE *Start = p + 4;

    p = PutBE32(p, Size);
    memcpy(p, Type, 4);
    if (Size)
        memcpy(p + 4, Data, Size);
    p += 4 + Size;
    return PutBE32(p, Crc32(Start, Size + 4));
}

static DWORD BuildPng(BYTE *File, DWORD Width, DWORD Height, DWORD Channels, BOOL Full)
{
    BYTE *p = File, *z, Header[13] = { 0 }, Data[2048];
    DWORD x, y, c, RawSize = 0, a = 1, b = 0;

    memcpy(p, "\x89PNG\r\n\x1a\n", 8);
    p += 8;
    PutBE32(Header, Width);
    PutBE32(Header + 4, Height);
    Header[8] = 8;
    Header[9] = (Channels == 4) ? 6 : 2;
    p = PutChunk(p, "IHDR", Header, sizeof(Header));

    /* a zlib stream of one stored block */
    z = Data + 7;
    if (Full)
    {
        for (y = 0; y < Height; y++)
        {
            z[RawSize++] = 0; /* no filter */
            for (x = 0; x < Width; x++)
                for (c = 0; c < Channels; c++)
                    z[RawSize++] = Shade(x, y, c);
        }
    }
    for (x = 0; x < RawSize; x++)
    {
        a = (a + z[x]) % 65521;
        b = (b + a) % 65521;
    }
    Data[0] = 0x78;
    Data[1] = 0x01;
    Data[2] = 1;
    Put16(Data + 3, (WORD)RawSize);
    Put16(Data + 5, (WORD)~RawSize);
    PutBE32(z + RawSize, (b << 16) | a);
    p = PutChunk(p, "IDAT", Data, 7 + RawSize + 4);
    p = PutChunk(p, "IEND", NULL, 0);
    return (DWORD)(p - File);
}

static BYTE *PutInfoHeader(BYTE *p, DWORD Width, DWORD Height, WORD Bpp, DWORD Compression, DWORD Colors)
{
    p = Put32(p, 40);
    p = Put32(p, Width);
    p = Put32(p, Height);
    p = Put16(p, 1);
    p = Put16(p, Bpp);
    p = Put32(p, Compression);
    p = Put32(p, 0);
    p = Put32(p, 0);
    p = Put32(p, 0);
    p = Put32(p, Colors);
    return Put32(p, 0);
}

static DWORD BuildBmp(BYTE *File, DWORD Width, DWORD Height, WORD Bpp, DWORD Compression, BOOL Full)
{
    DWORD Colors = (Bpp <= 8) ? (1 << Bpp) : 0, x, y, i;
    BYTE *p = File + 14, *Bits;

    p = PutInfoHeader(p, Width, Height, Bpp, Compression, Colors);
    for (i = 0; i < Colors; i++)
        p = Put32(p, i * 0x070503);
    Bits = p;
    if (Full)
    {
        for (y = 0; y < Height; y++)
        {
            if (Compression)
            {
                for (x = 0; x < Width; x += 4)
                {
                    p = Put8(p, 4);
                    p = Put8(p, (BYTE)(Bpp == 8 ? x + y : (((x / 4) & 15) << 4) | (y & 15)));
                }
                p = Put16(p, 0); /* end of line */
            }
            else
            {
                BYTE *Row = p;
                for (x = 0; x < Width * (Bpp / 8); x++)
                    p = Put8(p, Shade(x, y, 0));
                while ((p - Row) & 3)
                    p = Put8(p, 0);
            }
        }
        if (Compression)
            p = Put16(p, 0x0100); /* end of bitmap */
    }
    File[0] = 'B';
    File[1] = 'M';
    Put32(File + 2, (DWORD)(p - File));
    Put32(File + 6, 0);
    Put32(File + 10, (DWORD)(Bits - File));
    return (DWORD)(p - File);
}

static DWORD BuildIco(BYTE *File, DWORD Width, DWORD Height, BOOL Full)
{
    BYTE *p = File, *Image = File + 22;
    DWORD x, y;

    p = Put16(p, 0);
    p = Put16(p, 1);
    p = Put16(p, 1);
    p = Put8(p, (BYTE)Width);
    p = Put8(p, (BYTE)Height);
    p = Put16(p, 0);
    p = Put16(p, 1);
    p = Put16(p, 32);
    p = PutInfoHeader(Image, Width, Height * 2, 32, 0, 0);
    if (Full)
    {
        for (y = 0; y < Height; y++)
            for (x = 0; x < Width; x++)
                p = Put32(p, 0xFF000000 | (Shade(x, y, 0) << 8) | Shade(x, y, 1));
        for (y = 0; y < Height * ((Width + 31) / 32); y++)
            p = Put32(p, 0);
    }
    Put32(File + 14, (DWORD)(p - Image));
    Put32(File + 18, 22);
    return (DWORD)(p - File);
}

static BYTE *PutTag(BYTE *p, WORD Tag, WORD Type, DWORD Count, DWORD Value)
{
    p = Put16(p, Tag);
    p = Put16(p, Type);
    p = Put32(p, Count);
    return Put32(p, Value);
}

static DWORD BuildTiff(BYTE *File, DWORD Width, DWORD Height, BOOL Full)
{
    BYTE *p = File;
    DWORD x, y, DataAt = 8 + 2 + 9 * 12 + 4 + 6;

    p = Put16(p, 0x4949);
    p = Put16(p, 42);
    p = Put32(p, 8);
    p = Put16(p, 9);
    p = PutTag(p, 256, 4, 1, Width);
    p = PutTag(p, 257, 4, 1, Height);
    p = PutTag(p, 258, 3, 3, DataAt - 6);
    p = PutTag(p, 259, 3, 1, 1);
    p = PutTag(p, 262, 3, 1, 2);
    p = PutTag(p, 273, 4, 1, DataAt);
    p = PutTag(p, 277, 3, 1, 3);
    p = PutTag(p, 278, 4, 1, Height);
    p = PutTag(p, 279, 4, 1, Full ? Width * Height * 3 : 16);
    p = Put32(p, 0);
    p = Put16(p, 8);
    p = Put16(p, 8);
    p = Put16(p, 8);
    if (Full)
    {
        for (y = 0; y < Height; y++)
            for (x = 0; x < Width * 3; x++)
                p = Put8(p, Shade(x, y, 0));
    }
    else
    {
        memset(p, 0, 16);
        p += 16;
    }
    return (DWORD)(p - File);
}

static DWORD BuildDds(BYTE *File, DWORD Width, DWORD Height, BOOL Full)
{
    BYTE *p = File;
    DWORD i;

    memset(File, 0, 128);
    memcpy(File, "DDS ", 4);
    Put32(File + 4, 124);
    Put32(File + 8, 0x1007);
    Put32(File + 12, Height);
    Put32(File + 16, Width);
    Put32(File + 76, 32);
    Put32(File + 80, 4);
    memcpy(File + 84, "DXT1", 4);
    Put32(File + 108, 0x1000);
    p += 128;
    if (Full)
    {
        for (i = 0; i < ((Width + 3) / 4) * ((Height + 3) / 4); i++)
        {
            p = Put16(p, (WORD)(0xF800 - i * 33));
            p = Put16(p, 0x001F);
            p = Put32(p, 0x1B1B1B1B);
        }
    }
    return (DWORD)(p - File);
}

static DWORD BuildTga(BYTE *File, DWORD Width, DWORD Height, BOOL Full)
{
    BYTE *p = File;
    DWORD x, y;

    memset(File, 0, 18);
    File[2] = 2; /* true color */
    Put16(File + 12, (WORD)Width);
    Put16(File + 14, (WORD)Height);
    File[16] = 24;
    p += 18;
    if (Full)
    {
        for (y = 0; y < Height; y++)
            for (x = 0; x < Width * 3; x++)
                p = Put8(p, Shade(x, y, 0));
    }
    /* the footer of the second version names the format */
    p = Put32(p, 0);
    p = Put32(p, 0);
    memcpy(p, "TRUEVISION-XFILE.", 18);
    p += 18;
    return (DWORD)(p - File);
}

/* The buffer must hold 4096 bytes */
static DWORD BuildImage(BYTE *File, IMAGEKIND Kind, DWORD Width, DWORD Height, BOOL Full)
{
    switch (Kind)
    {
        case Bmp24: return BuildBmp(File, Width, Height, 24, 0, Full);
        case Bmp32: return BuildBmp(File, Width, Height, 32, 0, Full);
        case BmpRle8: return BuildBmp(File, Width, Height, 8, 1, Full);
        case BmpRle4: return BuildBmp(File, Width, Height, 4, 2, Full);
        case PngRgb: return BuildPng(File, Width, Height, 3, Full);
        case PngRgba: return BuildPng(File, Width, Height, 4, Full);
        case IcoDib: return BuildIco(File, Width, Height, Full);
        case TiffRgb: return BuildTiff(File, Width, Height, Full);
        case DdsBc1: return BuildDds(File, Width, Height, Full);
        default: return BuildTga(File, Width, Height, Full);
    }
}

static IStream *StreamOf(const BYTE *Data, DWORD Size)
{
    IStream *Stream = NULL;
    LARGE_INTEGER Zero = {{ 0 }};

    if (CreateStreamOnHGlobal(NULL, TRUE, &Stream) != S_OK)
        return NULL;
    IStream_Write(Stream, Data, Size, NULL);
    IStream_Seek(Stream, Zero, STREAM_SEEK_SET, NULL);
    return Stream;
}

/* inline: not every file that includes this uses it */
static inline DWORD HashOf(const BYTE *Data, DWORD Size)
{
    DWORD Hash = 2166136261u;

    while (Size--)
        Hash = (Hash ^ *Data++) * 16777619u;
    return Hash;
}
