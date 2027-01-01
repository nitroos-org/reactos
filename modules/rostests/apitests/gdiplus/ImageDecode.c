/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Well-formed images decoded through WIC and GDI+. The traced lines are compared between builds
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
#include "imagefile.h"

static void DecodeWic(IWICImagingFactory *Factory, const char *Name, const BYTE *File, DWORD Size)
{
    IStream *Stream = StreamOf(File, Size);
    IWICBitmapDecoder *Decoder = NULL;
    IWICBitmapFrameDecode *Frame = NULL;
    IWICBitmap *Bitmap = NULL;
    static BYTE Pixels[256 * 256];
    UINT Width = 0, Height = 0;
    HRESULT hr, hrCopy = E_FAIL, hrCache = E_FAIL;

    hr = IWICImagingFactory_CreateDecoderFromStream(Factory, Stream, NULL, WICDecodeMetadataCacheOnDemand, &Decoder);
    if (hr == S_OK)
        hr = IWICBitmapDecoder_GetFrame(Decoder, 0, &Frame);
    if (hr == S_OK)
        hr = IWICBitmapFrameDecode_GetSize(Frame, &Width, &Height);
    memset(Pixels, 0, sizeof(Pixels));
    if (hr == S_OK)
        hrCopy = IWICBitmapFrameDecode_CopyPixels(Frame, NULL, 256, sizeof(Pixels), Pixels);
    if (hr == S_OK)
        hrCache = IWICImagingFactory_CreateBitmapFromSource(Factory, (IWICBitmapSource *)Frame,
                                                            WICBitmapCacheOnLoad, &Bitmap);
    ok(hr == S_OK && hrCopy == S_OK, "%s: hr %08lx copy %08lx\n", Name, hr, hrCopy);
    trace("%s wic: %08lx %ux%u copy %08lx cache %08lx pixels %08lx\n",
          Name, hr, Width, Height, hrCopy, hrCache, HashOf(Pixels, sizeof(Pixels)));
    if (Bitmap) IWICBitmap_Release(Bitmap);
    if (Frame) IWICBitmapFrameDecode_Release(Frame);
    if (Decoder) IWICBitmapDecoder_Release(Decoder);
    IStream_Release(Stream);
}

static void DecodeGdip(const char *Name, const BYTE *File, DWORD Size)
{
    IStream *Stream = StreamOf(File, Size);
    GpBitmap *Bitmap = NULL;
    BitmapData Data = { 0 };
    DWORD Hash = 0, y;
    GpStatus Status, Lock = GenericError;

    Status = GdipCreateBitmapFromStream(Stream, &Bitmap);
    if (Status == Ok)
    {
        Lock = GdipBitmapLockBits(Bitmap, NULL, ImageLockModeRead, PixelFormat32bppARGB, &Data);
        if (Lock == Ok)
        {
            for (y = 0; y < Data.Height; y++)
                Hash ^= HashOf((BYTE *)Data.Scan0 + (INT)y * Data.Stride, Data.Width * 4) + y;
            GdipBitmapUnlockBits(Bitmap, &Data);
        }
        GdipDisposeImage((GpImage *)Bitmap);
    }
    trace("%s gdip: %d lock %d %ux%u pixels %08lx\n", Name, Status, Lock, Data.Width, Data.Height, Hash);
    IStream_Release(Stream);
}

START_TEST(ImageDecode)
{
    static const struct { DWORD Width, Height; } Sizes[] = { { 1, 1 }, { 5, 3 }, { 16, 16 }, { 31, 9 } };
    struct GdiplusStartupInput Input = { 1 };
    IWICImagingFactory *Factory = NULL;
    ULONG_PTR Token;
    static BYTE File[16384];
    char Name[64];
    IMAGEKIND Kind;
    DWORD Size, i;
    GpBitmap *Bitmap;
    BitmapData Data;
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
        for (i = 0; i < _countof(Sizes); i++)
        {
            /* the run length and icon builders work in steps of four and more */
            if ((Kind == BmpRle8 || Kind == BmpRle4) && (Sizes[i].Width % 4))
                continue;
            sprintf(Name, "%s %lux%lu", ImageNames[Kind], Sizes[i].Width, Sizes[i].Height);
            Size = BuildImage(File, Kind, Sizes[i].Width, Sizes[i].Height, TRUE);
            DecodeWic(Factory, Name, File, Size);
            DecodeGdip(Name, File, Size);
        }
    }

    /* bitmaps GDI+ allocates itself: large, but they fit */
    Bitmap = NULL;
    ok_int(GdipCreateBitmapFromScan0(4000, 4000, 0, PixelFormat32bppARGB, NULL, &Bitmap), Ok);
    if (Bitmap)
        GdipDisposeImage((GpImage *)Bitmap);
    Bitmap = NULL;
    ok_int(GdipCreateBitmapFromScan0(1000001, 3, 0, PixelFormat1bppIndexed, NULL, &Bitmap), Ok);
    if (Bitmap)
    {
        ok_int(GdipBitmapLockBits(Bitmap, NULL, ImageLockModeRead, PixelFormat32bppARGB, &Data), Ok);
        ok_int(Data.Stride, 4000004);
        GdipBitmapUnlockBits(Bitmap, &Data);
        GdipDisposeImage((GpImage *)Bitmap);
    }

    IWICImagingFactory_Release(Factory);
    GdiplusShutdown(Token);
    CoUninitialize();
}
