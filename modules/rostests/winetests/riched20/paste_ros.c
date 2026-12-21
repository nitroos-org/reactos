/*
 * PROJECT:     ReactOS RichEdit tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that a bitmap on the clipboard can be pasted into a rich edit control
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <stdarg.h>
#include <windows.h>
#include <ole2.h>
#include <richedit.h>
#include <richole.h>
#include <wine/test.h>

/* the class of the static picture handler */
static const CLSID static_dib = { 0x00000316, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

#define BITMAP_SIZE 16
#define BITMAP_RED  0x00ff0000

static void put_bitmap_on_clipboard(void)
{
    DWORD pixels[BITMAP_SIZE * BITMAP_SIZE];
    HBITMAP bitmap;
    BOOL ret;
    int i;

    for (i = 0; i < BITMAP_SIZE * BITMAP_SIZE; i++)
        pixels[i] = BITMAP_RED;

    bitmap = CreateBitmap(BITMAP_SIZE, BITMAP_SIZE, 1, 32, pixels);
    ok(bitmap != NULL, "CreateBitmap failed %lu\n", GetLastError());

    ret = OpenClipboard(NULL);
    ok(ret, "OpenClipboard failed %lu\n", GetLastError());
    EmptyClipboard();
    ok(SetClipboardData(CF_BITMAP, bitmap) != NULL, "SetClipboardData failed %lu\n", GetLastError());
    CloseClipboard();
}

static int count_red_pixels(HWND hwnd)
{
    HDC hdc = GetDC(hwnd);
    RECT rc;
    int x, y, count = 0;

    GetClientRect(hwnd, &rc);
    for (y = rc.top; y < rc.bottom; y++)
        for (x = rc.left; x < rc.right; x++)
            if (GetPixel(hdc, x, y) == RGB(255, 0, 0))
                count++;
    ReleaseDC(hwnd, hdc);
    return count;
}

static void flush_messages(void)
{
    MSG msg;
    DWORD start = GetTickCount();

    while (GetTickCount() - start < 300)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
}

static void test_paste_bitmap(void)
{
    IRichEditOle *reole = NULL;
    REOBJECT reobj = { sizeof(reobj) };
    HWND hwnd;
    LRESULT res;
    HRESULT hr;
    int retries;

    hr = OleInitialize(NULL);
    ok(hr == S_OK, "OleInitialize failed %#lx\n", hr);

    put_bitmap_on_clipboard();

    hwnd = CreateWindowExW(0, L"RichEdit20W", NULL, WS_POPUP | WS_VISIBLE | ES_MULTILINE,
                           0, 0, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowExW failed %lu\n", GetLastError());
    if (!hwnd)
        goto done;

    res = SendMessageW(hwnd, EM_CANPASTE, CF_BITMAP, 0);
    ok(res, "EM_CANPASTE(CF_BITMAP) returned %Id\n", res);

    res = SendMessageW(hwnd, EM_GETOLEINTERFACE, 0, (LPARAM)&reole);
    ok(res && reole, "EM_GETOLEINTERFACE failed\n");

    /* another program may have the clipboard open for a moment: try a few times */
    for (retries = 0; reole && retries < 7; retries++)
    {
        SendMessageW(hwnd, WM_PASTE, 0, 0);
        if (IRichEditOle_GetObjectCount(reole) > 0)
            break;
        Sleep(15);
    }

    if (reole)
    {
        LONG count = IRichEditOle_GetObjectCount(reole);

        ok(count == 1, "got %ld objects after pasting a bitmap\n", count);
        if (count > 0)
        {
            hr = IRichEditOle_GetObject(reole, 0, &reobj, REO_GETOBJ_POLEOBJ);
            ok(hr == S_OK, "IRichEditOle_GetObject failed %#lx\n", hr);
            if (hr == S_OK)
            {
                ok(reobj.sizel.cx > 0 && reobj.sizel.cy > 0, "the pasted object has the size %ldx%ld\n",
                   reobj.sizel.cx, reobj.sizel.cy);
                if (reobj.poleobj)
                    IOleObject_Release(reobj.poleobj);
            }
            flush_messages();
            ok(count_red_pixels(hwnd) > 0, "the pasted bitmap is not drawn\n");
        }
        IRichEditOle_Release(reole);
    }

    DestroyWindow(hwnd);
done:
    OpenClipboard(NULL);
    EmptyClipboard();
    CloseClipboard();
    OleUninitialize();
}


static LONG insert_queries;

static HRESULT WINAPI callback_QueryInterface(IRichEditOleCallback *iface, REFIID riid, void **obj)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IRichEditOleCallback))
    {
        *obj = iface;
        return S_OK;
    }
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI callback_AddRef(IRichEditOleCallback *iface)
{
    return 2;
}

static ULONG WINAPI callback_Release(IRichEditOleCallback *iface)
{
    return 1;
}

static HRESULT WINAPI callback_GetNewStorage(IRichEditOleCallback *iface, LPSTORAGE *storage)
{
    ILockBytes *lock_bytes;
    HRESULT hr;

    hr = CreateILockBytesOnHGlobal(NULL, TRUE, &lock_bytes);
    if (FAILED(hr))
        return hr;
    hr = StgCreateDocfileOnILockBytes(lock_bytes, STGM_READWRITE | STGM_SHARE_EXCLUSIVE | STGM_CREATE, 0, storage);
    ILockBytes_Release(lock_bytes);
    return hr;
}

static HRESULT WINAPI callback_GetInPlaceContext(IRichEditOleCallback *iface, LPOLEINPLACEFRAME *frame,
                                                 LPOLEINPLACEUIWINDOW *doc, LPOLEINPLACEFRAMEINFO info)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI callback_ShowContainerUI(IRichEditOleCallback *iface, BOOL show)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI callback_QueryInsertObject(IRichEditOleCallback *iface, LPCLSID clsid, LPSTORAGE storage,
                                                 LONG cp)
{
    insert_queries++;
    return S_OK;
}

static HRESULT WINAPI callback_DeleteObject(IRichEditOleCallback *iface, LPOLEOBJECT object)
{
    return S_OK;
}

static HRESULT WINAPI callback_QueryAcceptData(IRichEditOleCallback *iface, LPDATAOBJECT data, CLIPFORMAT *format,
                                               DWORD reco, BOOL really, HGLOBAL metafile)
{
    return S_OK;
}

static HRESULT WINAPI callback_ContextSensitiveHelp(IRichEditOleCallback *iface, BOOL enter)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI callback_GetClipboardData(IRichEditOleCallback *iface, CHARRANGE *range, DWORD reco,
                                                LPDATAOBJECT *data)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI callback_GetDragDropEffect(IRichEditOleCallback *iface, BOOL drag, DWORD keys, LPDWORD effect)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI callback_GetContextMenu(IRichEditOleCallback *iface, WORD type, LPOLEOBJECT object,
                                              CHARRANGE *range, HMENU *menu)
{
    return E_NOTIMPL;
}

static IRichEditOleCallbackVtbl callback_vtbl =
{
    callback_QueryInterface,
    callback_AddRef,
    callback_Release,
    callback_GetNewStorage,
    callback_GetInPlaceContext,
    callback_ShowContainerUI,
    callback_QueryInsertObject,
    callback_DeleteObject,
    callback_QueryAcceptData,
    callback_ContextSensitiveHelp,
    callback_GetClipboardData,
    callback_GetDragDropEffect,
    callback_GetContextMenu
};

static IRichEditOleCallback callback = { &callback_vtbl };

static void put_text_and_bitmap_on_clipboard(void)
{
    DWORD pixels[BITMAP_SIZE * BITMAP_SIZE];
    HBITMAP bitmap;
    HGLOBAL mem;
    WCHAR *text;
    int i;

    for (i = 0; i < BITMAP_SIZE * BITMAP_SIZE; i++)
        pixels[i] = BITMAP_RED;
    bitmap = CreateBitmap(BITMAP_SIZE, BITMAP_SIZE, 1, 32, pixels);

    mem = GlobalAlloc(GMEM_MOVEABLE, sizeof(L"hello text"));
    text = GlobalLock(mem);
    lstrcpyW(text, L"hello text");
    GlobalUnlock(mem);

    ok(OpenClipboard(NULL), "OpenClipboard failed %lu\n", GetLastError());
    EmptyClipboard();
    ok(SetClipboardData(CF_UNICODETEXT, mem) != NULL, "SetClipboardData(text) failed %lu\n", GetLastError());
    ok(SetClipboardData(CF_BITMAP, bitmap) != NULL, "SetClipboardData(bitmap) failed %lu\n", GetLastError());
    CloseClipboard();
}

/* A 16x16 bitmap pasted at 96 dpi is one object of 423x423 in .01 mm, held by the static picture handler;
 * when the clipboard has text too, only the bitmap is pasted. */
static void test_paste_bitmap_object(BOOL with_text)
{
    IRichEditOle *reole = NULL;
    REOBJECT reobj = { sizeof(reobj) };
    HWND hwnd;
    LRESULT res;
    HRESULT hr;
    HDC hdc;
    int dpi, retries;
    WCHAR buffer[64] = L"";

    hr = OleInitialize(NULL);
    ok(hr == S_OK, "OleInitialize failed %#lx\n", hr);

    if (with_text)
        put_text_and_bitmap_on_clipboard();
    else
        put_bitmap_on_clipboard();

    hwnd = CreateWindowExW(0, L"RichEdit20W", NULL, WS_POPUP | WS_VISIBLE | ES_MULTILINE,
                           0, 0, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowExW failed %lu\n", GetLastError());
    if (!hwnd)
        goto done;

    SendMessageW(hwnd, EM_SETOLECALLBACK, 0, (LPARAM)&callback);
    insert_queries = 0;

    res = SendMessageW(hwnd, EM_CANPASTE, CF_BITMAP, 0);
    ok(res, "EM_CANPASTE(CF_BITMAP) returned %Id\n", res);
    res = SendMessageW(hwnd, EM_CANPASTE, 0, 0);
    ok(res, "EM_CANPASTE(0) returned %Id\n", res);
    res = SendMessageW(hwnd, EM_CANPASTE, CF_DIB, 0);
    ok(res, "EM_CANPASTE(CF_DIB) returned %Id\n", res);

    res = SendMessageW(hwnd, EM_GETOLEINTERFACE, 0, (LPARAM)&reole);
    ok(res && reole, "EM_GETOLEINTERFACE failed\n");

    for (retries = 0; reole && retries < 7; retries++)
    {
        SendMessageW(hwnd, WM_PASTE, 0, 0);
        if (IRichEditOle_GetObjectCount(reole) > 0)
            break;
        Sleep(15);
    }

    hdc = GetDC(NULL);
    dpi = GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(NULL, hdc);

    if (reole)
    {
        ok(IRichEditOle_GetObjectCount(reole) == 1, "got %ld objects\n", IRichEditOle_GetObjectCount(reole));
        hr = IRichEditOle_GetObject(reole, 0, &reobj, REO_GETOBJ_POLEOBJ);
        ok(hr == S_OK, "IRichEditOle_GetObject failed %#lx\n", hr);
        if (hr == S_OK)
        {
            CLSID clsid;

            if (dpi == 96)
                ok(reobj.sizel.cx == 423 && reobj.sizel.cy == 423, "the object has the size %ldx%ld\n",
                   reobj.sizel.cx, reobj.sizel.cy);
            ok(IsEqualCLSID(&reobj.clsid, &static_dib), "REOBJECT clsid %08lx-%04x\n", reobj.clsid.Data1, reobj.clsid.Data2);
            if (reobj.poleobj)
            {
                memset(&clsid, 0, sizeof(clsid));
                hr = IOleObject_GetUserClassID(reobj.poleobj, &clsid);
                ok(hr == S_OK, "GetUserClassID failed %#lx\n", hr);
                ok(IsEqualCLSID(&clsid, &static_dib), "object clsid %08lx-%04x\n", clsid.Data1, clsid.Data2);
                IOleObject_Release(reobj.poleobj);
            }
        }
        ok(insert_queries == 1, "QueryInsertObject was called %ld times\n", insert_queries);
        IRichEditOle_Release(reole);
    }

    GetWindowTextW(hwnd, buffer, ARRAY_SIZE(buffer));
    ok(!wcsstr(buffer, L"hello"), "the text was pasted with the bitmap: %s\n", wine_dbgstr_w(buffer));

    DestroyWindow(hwnd);
done:
    OpenClipboard(NULL);
    EmptyClipboard();
    CloseClipboard();
    OleUninitialize();
}

static void test_clipboard_dib(void)
{
    IDataObject *data = NULL;
    FORMATETC fmt = { CF_DIB, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM med;
    HRESULT hr;

    hr = OleInitialize(NULL);
    ok(hr == S_OK, "OleInitialize failed %#lx\n", hr);

    put_bitmap_on_clipboard();
    hr = OleGetClipboard(&data);
    ok(hr == S_OK, "OleGetClipboard failed %#lx\n", hr);
    if (hr == S_OK)
    {
        memset(&med, 0, sizeof(med));
        hr = IDataObject_GetData(data, &fmt, &med);
        ok(hr == S_OK, "GetData(CF_DIB) failed %#lx\n", hr);
        if (hr == S_OK)
            ReleaseStgMedium(&med);
        IDataObject_Release(data);
    }

    OpenClipboard(NULL);
    EmptyClipboard();
    CloseClipboard();
    OleUninitialize();
}

START_TEST(paste_ros)
{
    HMODULE module = LoadLibraryA("riched20.dll");

    ok(module != NULL, "LoadLibraryA failed %lu\n", GetLastError());
    test_paste_bitmap();
    test_paste_bitmap_object(FALSE);
    test_paste_bitmap_object(TRUE);
    test_clipboard_dib();
}
