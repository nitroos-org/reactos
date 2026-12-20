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

START_TEST(paste_ros)
{
    HMODULE module = LoadLibraryA("riched20.dll");

    ok(module != NULL, "LoadLibraryA failed %lu\n", GetLastError());
    test_paste_bitmap();
}
