/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for reading well-formed RTF text
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static HBITMAP GetPicture(HWND Window, STGMEDIUM *Medium)
{
    FORMATETC Format = { CF_BITMAP, NULL, DVASPECT_CONTENT, -1, TYMED_GDI };
    IRichEditOle *Ole = NULL;
    IDataObject *Data;
    REOBJECT Object;
    HRESULT hr;

    memset(Medium, 0, sizeof(*Medium));
    SendMessageW(Window, EM_GETOLEINTERFACE, 0, (LPARAM)&Ole);
    if (!Ole)
        return NULL;
    memset(&Object, 0, sizeof(Object));
    Object.cbStruct = sizeof(Object);
    hr = IRichEditOle_GetObject(Ole, 0, &Object, REO_GETOBJ_POLEOBJ);
    ok(hr == S_OK, "GetObject: 0x%08lx\n", hr);
    if (hr == S_OK && Object.poleobj)
    {
        hr = IOleObject_QueryInterface(Object.poleobj, &IID_IDataObject, (void **)&Data);
        ok(hr == S_OK, "QueryInterface: 0x%08lx\n", hr);
        if (hr == S_OK)
        {
            hr = IDataObject_GetData(Data, &Format, Medium);
            ok(hr == S_OK, "GetData: 0x%08lx\n", hr);
            IDataObject_Release(Data);
        }
        IOleObject_Release(Object.poleobj);
    }
    IRichEditOle_Release(Ole);
    return Medium->hBitmap;
}

static void TestPicture(HWND Window)
{
    STGMEDIUM Medium;
    SMALLDIB Dib;
    HBITMAP Bitmap;
    HGDIOBJ Old;
    HDC Dc;

    InitDib(&Dib);
    StreamPicture(Window, &Dib, sizeof(Dib));
    ok(CountObjects(Window) == 1, "%ld objects\n", CountObjects(Window));
    Bitmap = GetPicture(Window, &Medium);
    ok(Bitmap != NULL, "No bitmap\n");
    if (!Bitmap)
        return;
    Dc = CreateCompatibleDC(NULL);
    Old = SelectObject(Dc, Bitmap);
    ok(GetPixel(Dc, 0, 1) == RGB(255, 0, 0), "First pixel: 0x%06lx\n", GetPixel(Dc, 0, 1));
    ok(GetPixel(Dc, 1, 1) == RGB(0, 255, 0), "Second pixel: 0x%06lx\n", GetPixel(Dc, 1, 1));
    ok(GetPixel(Dc, 0, 0) == RGB(0, 0, 255), "Third pixel: 0x%06lx\n", GetPixel(Dc, 0, 0));
    ok(GetPixel(Dc, 1, 0) == RGB(255, 255, 255), "Last pixel: 0x%06lx\n", GetPixel(Dc, 1, 0));
    SelectObject(Dc, Old);
    DeleteDC(Dc);
    ReleaseStgMedium(&Medium);
}

START_TEST(RtfWellFormed)
{
    HWND Window;

    OleInitialize(NULL);
    Window = CreateControl();
    if (!Window)
        return;
    TestControlWord(Window, 3);
    TestControlWord(Window, 100);
    TestControlWord(Window, 1000);
    TestParameter(Window, 9, FALSE);
    TestParameter(Window, 9, TRUE);
    TestFontName(Window, 5);
    TestFontName(Window, 31);
    TestFontName(Window, 1000);
    TestStyleName(Window, 31);
    TestStyleName(Window, 1000);
    TestGroups(Window, 1);
    TestGroups(Window, 30);
    TestPicture(Window);
    DestroyWindow(Window);
    OleUninitialize();
}
