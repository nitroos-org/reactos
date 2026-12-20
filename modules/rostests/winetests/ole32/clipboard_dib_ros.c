/*
 * PROJECT:     ReactOS ole32 tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test that the OLE clipboard data object serves the device independent bitmap formats
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#define CONST_VTABLE

#include <stdarg.h>
#include <stdio.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "objbase.h"

#include "wine/test.h"

#define DIB_SIZE 4

static HGLOBAL make_dib(void)
{
    BITMAPINFOHEADER *bih;
    DWORD *pixels;
    HGLOBAL mem;
    int i;

    mem = GlobalAlloc(GMEM_MOVEABLE, sizeof(*bih) + DIB_SIZE * DIB_SIZE * 4);
    ok(mem != NULL, "GlobalAlloc failed %lu\n", GetLastError());
    bih = GlobalLock(mem);
    memset(bih, 0, sizeof(*bih));
    bih->biSize = sizeof(*bih);
    bih->biWidth = DIB_SIZE;
    bih->biHeight = DIB_SIZE;
    bih->biPlanes = 1;
    bih->biBitCount = 32;
    bih->biCompression = BI_RGB;
    pixels = (DWORD *)(bih + 1);
    for (i = 0; i < DIB_SIZE * DIB_SIZE; i++)
        pixels[i] = 0x00102030;
    GlobalUnlock(mem);
    return mem;
}

static void put_on_clipboard(UINT format, HANDLE handle)
{
    BOOL ret;

    ret = OpenClipboard(NULL);
    ok(ret, "OpenClipboard failed %lu\n", GetLastError());
    EmptyClipboard();
    ok(SetClipboardData(format, handle) != NULL, "SetClipboardData(%u) failed %lu\n", format, GetLastError());
    CloseClipboard();
}

static void check_dib_format(IDataObject *data, UINT format, DWORD min_header, const char *name)
{
    FORMATETC fmt = { format, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    IEnumFORMATETC *enum_fmt;
    STGMEDIUM med;
    FORMATETC listed;
    BOOL found = FALSE;
    HRESULT hr;

    hr = IDataObject_QueryGetData(data, &fmt);
    ok(hr == S_OK, "%s: QueryGetData returned %#lx\n", name, hr);

    memset(&med, 0, sizeof(med));
    hr = IDataObject_GetData(data, &fmt, &med);
    ok(hr == S_OK, "%s: GetData returned %#lx\n", name, hr);
    if (hr == S_OK)
    {
        ok(med.tymed == TYMED_HGLOBAL, "%s: got tymed %#lx\n", name, med.tymed);
        if (med.tymed == TYMED_HGLOBAL)
        {
            SIZE_T size = GlobalSize(med.hGlobal);
            BITMAPINFOHEADER *bih = GlobalLock(med.hGlobal);

            ok(size >= min_header + DIB_SIZE * DIB_SIZE * 4, "%s: size %Iu\n", name, size);
            ok(bih && bih->biSize >= sizeof(BITMAPINFOHEADER), "%s: bad header\n", name);
            if (bih)
            {
                ok(bih->biWidth == DIB_SIZE && bih->biHeight == DIB_SIZE, "%s: size %ldx%ld\n", name,
                   bih->biWidth, bih->biHeight);
                GlobalUnlock(med.hGlobal);
            }
        }
        ReleaseStgMedium(&med);
    }

    hr = IDataObject_EnumFormatEtc(data, DATADIR_GET, &enum_fmt);
    ok(hr == S_OK, "EnumFormatEtc returned %#lx\n", hr);
    if (hr == S_OK)
    {
        while (IEnumFORMATETC_Next(enum_fmt, 1, &listed, NULL) == S_OK)
        {
            if (listed.cfFormat != format) continue;
            found = TRUE;
            ok(listed.tymed & TYMED_HGLOBAL, "%s: listed with tymed %#lx\n", name, listed.tymed);
        }
        ok(found, "%s: not listed\n", name);
        IEnumFORMATETC_Release(enum_fmt);
    }
}

static void test_dib(void)
{
    IDataObject *data;
    HBITMAP bitmap;
    DWORD pixels[DIB_SIZE * DIB_SIZE];
    HRESULT hr;
    int i;

    hr = OleInitialize(NULL);
    ok(hr == S_OK, "OleInitialize failed %#lx\n", hr);

    /* only CF_DIB on the clipboard: it and the formats the system makes from it */
    put_on_clipboard(CF_DIB, make_dib());
    hr = OleGetClipboard(&data);
    ok(hr == S_OK, "OleGetClipboard returned %#lx\n", hr);
    if (hr == S_OK)
    {
        check_dib_format(data, CF_DIB, sizeof(BITMAPINFOHEADER), "CF_DIB");
        check_dib_format(data, CF_DIBV5, sizeof(BITMAPINFOHEADER), "CF_DIBV5 from CF_DIB");
        IDataObject_Release(data);
    }

    /* only CF_BITMAP on the clipboard: the DIB formats are made by the system */
    for (i = 0; i < DIB_SIZE * DIB_SIZE; i++) pixels[i] = 0x00102030;
    bitmap = CreateBitmap(DIB_SIZE, DIB_SIZE, 1, 32, pixels);
    ok(bitmap != NULL, "CreateBitmap failed %lu\n", GetLastError());
    put_on_clipboard(CF_BITMAP, bitmap);
    hr = OleGetClipboard(&data);
    ok(hr == S_OK, "OleGetClipboard returned %#lx\n", hr);
    if (hr == S_OK)
    {
        check_dib_format(data, CF_DIB, sizeof(BITMAPINFOHEADER), "CF_DIB from CF_BITMAP");
        check_dib_format(data, CF_DIBV5, sizeof(BITMAPINFOHEADER), "CF_DIBV5 from CF_BITMAP");
        IDataObject_Release(data);
    }

    OpenClipboard(NULL);
    EmptyClipboard();
    CloseClipboard();
    OleUninitialize();
}

START_TEST(clipboard_dib_ros)
{
    test_dib();
}
