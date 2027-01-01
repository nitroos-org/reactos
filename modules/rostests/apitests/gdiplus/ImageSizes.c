/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Image headers whose sizes do not fit in the buffer size are refused
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#define COBJMACROS
#include <objbase.h>
#include <wincodec.h>
#include <gdiplus.h>
#include <stdio.h>
#include <pseh/pseh2.h>
#include "imagefile.h"

/* Neither decoding path may hand out pixels of a header-only file with such a size */
static void Refused(IWICImagingFactory *Factory, const char *Name, const BYTE *File, DWORD Size)
{
    IStream *Stream = StreamOf(File, Size);
    IWICBitmapDecoder *Decoder = NULL;
    IWICBitmapFrameDecode *Frame = NULL;
    GpBitmap *Bitmap = NULL;
    BYTE Pixels[64];
    WICRect Rect = { 0, 0, 1, 1 };
    GpStatus Status;
    HRESULT hr;

    _SEH2_TRY
    {
        hr = IWICImagingFactory_CreateDecoderFromStream(Factory, Stream, NULL, WICDecodeMetadataCacheOnDemand, &Decoder);
        if (hr == S_OK)
            hr = IWICBitmapDecoder_GetFrame(Decoder, 0, &Frame);
        if (hr == S_OK)
            hr = IWICBitmapFrameDecode_CopyPixels(Frame, &Rect, sizeof(Pixels), sizeof(Pixels), Pixels);
        ok(FAILED(hr), "%s: decoded, %08lx\n", Name, hr);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ok(0, "%s: exception %08lx in WIC\n", Name, _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    if (Frame) IWICBitmapFrameDecode_Release(Frame);
    if (Decoder) IWICBitmapDecoder_Release(Decoder);
    IStream_Release(Stream);

    Stream = StreamOf(File, Size);
    _SEH2_TRY
    {
        Status = GdipCreateBitmapFromStream(Stream, &Bitmap);
        ok(Status != Ok, "%s: GDI+ made a bitmap\n", Name);
        if (Status == Ok)
            GdipDisposeImage((GpImage *)Bitmap);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ok(0, "%s: exception %08lx in GDI+\n", Name, _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    IStream_Release(Stream);
    ok(HeapValidate(GetProcessHeap(), 0, NULL), "%s: the heap is damaged\n", Name);
}

/* A TIFF of more than 4 GB in strips of 1 MB: each strip fits, the whole picture does not */
static void LargeTiff(IWICImagingFactory *Factory)
{
    enum { Width = 0x10000, Height = 0x10001, Rows = 16, Strips = (Height + Rows - 1) / Rows };
    static BYTE File[64 + Strips * 8], Pixels[Width];
    IWICBitmapDecoder *Decoder = NULL;
    IWICBitmapFrameDecode *Frame = NULL;
    WICRect Whole = { 0, 0, Width, Height };
    DWORD Offsets = 8 + 2 + 9 * 12 + 4, Counts = Offsets + Strips * 4, i;
    UINT FrameWidth = 0, FrameHeight = 0;
    IStream *Stream;
    BYTE *p = File;
    HRESULT hr;

    p = Put16(p, 0x4949);
    p = Put16(p, 42);
    p = Put32(p, 8);
    p = Put16(p, 9);
    p = PutTag(p, 256, 4, 1, Width);
    p = PutTag(p, 257, 4, 1, Height);
    p = PutTag(p, 258, 3, 1, 8);
    p = PutTag(p, 259, 3, 1, 1);
    p = PutTag(p, 262, 3, 1, 1);
    p = PutTag(p, 273, 4, Strips, Offsets);
    p = PutTag(p, 277, 3, 1, 1);
    p = PutTag(p, 278, 4, 1, Rows);
    p = PutTag(p, 279, 4, Strips, Counts);
    p = Put32(p, 0);
    for (i = 0; i < Strips; i++)
        p = Put32(p, 8);
    for (i = 0; i < Strips; i++)
        p = Put32(p, Width * Rows);

    Stream = StreamOf(File, (DWORD)(p - File));
    hr = IWICImagingFactory_CreateDecoderFromStream(Factory, Stream, NULL, WICDecodeMetadataCacheOnDemand, &Decoder);
    ok(hr == S_OK, "large tiff: decoder %08lx\n", hr);
    if (hr == S_OK)
        hr = IWICBitmapDecoder_GetFrame(Decoder, 0, &Frame);
    ok(hr == S_OK, "large tiff: frame %08lx\n", hr);
    if (hr == S_OK)
    {
        IWICBitmapFrameDecode_GetSize(Frame, &FrameWidth, &FrameHeight);
        ok(FrameWidth == Width && FrameHeight == Height, "large tiff: %ux%u\n", FrameWidth, FrameHeight);

        /* the size of the whole picture in 32 bits is that of one row */
        hr = IWICBitmapFrameDecode_CopyPixels(Frame, NULL, Width, sizeof(Pixels), Pixels);
        ok(hr == E_INVALIDARG, "large tiff, no rectangle: %08lx\n", hr);
        hr = IWICBitmapFrameDecode_CopyPixels(Frame, &Whole, Width, sizeof(Pixels), Pixels);
        ok(hr == E_INVALIDARG, "large tiff, whole rectangle: %08lx\n", hr);
    }
    if (Frame) IWICBitmapFrameDecode_Release(Frame);
    if (Decoder) IWICBitmapDecoder_Release(Decoder);
    IStream_Release(Stream);
    ok(HeapValidate(GetProcessHeap(), 0, NULL), "large tiff: the heap is damaged\n");
}

START_TEST(ImageSizes)
{
    /* the bytes of each pass 4 GB, most of them with a small remainder */
    static const struct { DWORD Width, Height; } Sizes[] =
    {
        { 0x10000, 0x10000 }, { 0x10001, 0x10000 }, { 0x40000001, 4 }, { 0x8001, 0x20000 }, { 3, 0x55555556 },
        { 0x20000001, 8 }
    };
    struct GdiplusStartupInput Input = { 1 };
    IWICImagingFactory *Factory = NULL;
    ULONG_PTR Token;
    static BYTE File[16384];
    char Name[64];
    IMAGEKIND Kind;
    DWORD Size, i;
    GpBitmap *Bitmap;
    BitmapData Data;
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 0x10000, 0x10000, 1, 32, BI_RGB } };
    BYTE Byte = 0;
    HRESULT hr;

    CoInitialize(NULL);
    hr = CoCreateInstance(&FactoryClass, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
                          (void **)&Factory);
    ok(hr == S_OK, "no imaging factory: %08lx\n", hr);
    GdiplusStartup(&Token, &Input, NULL);
    if (hr != S_OK)
        return;

    for (Kind = 0; Kind < ImageKinds; Kind++)
    {
        /* the icon and TGA headers hold no such numbers, they are below */
        if (Kind == IcoDib || Kind == Tga24)
            continue;
        for (i = 0; i < _countof(Sizes); i++)
        {
            sprintf(Name, "%s %lux%lu", ImageNames[Kind], Sizes[i].Width, Sizes[i].Height);
            Size = BuildImage(File, Kind, Sizes[i].Width, Sizes[i].Height, FALSE);
            Refused(Factory, Name, File, Size);
        }
    }
    for (i = 0; i < _countof(Sizes); i++)
    {
        sprintf(Name, "ico %lux%lu", Sizes[i].Width, Sizes[i].Height);
        Size = BuildImage(File, IcoDib, Sizes[i].Width, Sizes[i].Height, FALSE);
        Refused(Factory, Name, File, Size);
    }
    LargeTiff(Factory);

    Size = BuildImage(File, Tga24, 65535, 65535, FALSE);
    Refused(Factory, "tga 65535x65535", File, Size);
    Size = BuildImage(File, Tga24, 37838, 37838, FALSE);
    Refused(Factory, "tga 37838x37838", File, Size);

    Bitmap = NULL;
    ok(GdipCreateBitmapFromScan0(0x10000, 0x4000, 0, PixelFormat32bppARGB, NULL, &Bitmap) != Ok, "4 GB bitmap made\n");
    ok(GdipCreateBitmapFromScan0(0x10001, 0x10000, 0, PixelFormat32bppARGB, NULL, &Bitmap) != Ok, "16 GB bitmap made\n");
    ok(GdipCreateBitmapFromScan0(0x40000001, 4, 0, PixelFormat32bppARGB, NULL, &Bitmap) != Ok, "wide bitmap made\n");
    ok(GdipCreateBitmapFromGdiDib(&bmi, &Byte, &Bitmap) != Ok, "bitmap made of a 16 GB DIB\n");

    /* a narrow format that fits, locked in a wide one that does not */
    Bitmap = NULL;
    ok_int(GdipCreateBitmapFromScan0(0x20000001, 1, 0, PixelFormat1bppIndexed, NULL, &Bitmap), Ok);
    if (Bitmap)
    {
        ok(GdipBitmapLockBits(Bitmap, NULL, ImageLockModeRead, PixelFormat32bppARGB, &Data) != Ok, "locked\n");
        GdipDisposeImage((GpImage *)Bitmap);
    }
    ok(HeapValidate(GetProcessHeap(), 0, NULL), "the heap is damaged\n");

    IWICImagingFactory_Release(Factory);
    GdiplusShutdown(Token);
    CoUninitialize();
}
