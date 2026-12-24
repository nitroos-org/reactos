/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for imagelist
 * COPYRIGHT:   Copyright 2024 Whindmar Saksit <whindsaks@proton.me>
 */

#include "wine/test.h"
#include <stdio.h>
#include <windows.h>
#include <commctrl.h>
#include <comctl32_undoc.h>

#define WinVerMajor() LOBYTE(GetVersion())

#define ILC_COLORMASK 0xfe
#define IL_IMGSIZE 16

static BOOL IL_IsValid(HIMAGELIST himl)
{
    int w = -42, h;
    if (!himl || IsBadReadPtr(himl, sizeof(void*)))
        return FALSE;
    return ImageList_GetIconSize(himl, &w, &h) && w != -42;
}

static HRESULT IL_Destroy(HIMAGELIST himl)
{
    if (himl && !IL_IsValid(himl))
        return E_INVALIDARG;
    return ImageList_Destroy(himl) ? S_OK : S_FALSE;
}

static inline HIMAGELIST IL_Create(UINT flags)
{
    return ImageList_Create(IL_IMGSIZE, IL_IMGSIZE, flags, 1, 0);
}

static UINT IL_CalculateOtherBpp(UINT ilc)
{
    UINT bpp = (ilc & ILC_COLORMASK) == ILC_COLOR32 ? ILC_COLOR16 : ILC_COLOR32;
    return (ilc & ~ILC_COLORMASK) | bpp;
}

static BOOL IL_AddImagesForTest(HIMAGELIST himl)
{
    int idx = -1;
    HINSTANCE hInst = LoadLibraryW(L"USER32");
    if (!hInst)
        return FALSE;
    HICON hIco = (HICON)LoadImage(hInst, MAKEINTRESOURCE(100),
                                  IMAGE_ICON, IL_IMGSIZE, IL_IMGSIZE, 0);
    if (hIco)
    {
        idx = ImageList_AddIcon(himl, hIco);
        DestroyIcon(hIco);
    }
    FreeLibrary(hInst);
    return idx != -1;
}

static void Test_SystemIL(void)
{
    const UINT flags = ILC_COLOR16 | ILC_MASK;
    HIMAGELIST himl;

    himl = IL_Create(flags);
    ok(IL_Destroy(himl) == S_OK && !IL_IsValid(himl), "Can destroy normal\n");

    /* You can (sometimes) destroy a system imagelist!
     * On Win9x it destroys it for all processes according to
     * https://sporks.space/2021/09/18/notes-on-the-system-image-list/ and
     * https://www.catch22.net/tuts/win32/system-image-list/
     */
    himl = IL_Create(flags | ILC_SYSTEM);
    if (WinVerMajor() >= 6)
        ok(IL_Destroy(himl) == S_FALSE && IL_IsValid(himl), "Can't destroy system\n");
    else
        ok(IL_Destroy(himl) == S_OK && !IL_IsValid(himl), "Can destroy system\n");
}

static void Test_Flags(void)
{
    const UINT flags = ILC_COLOR16 | ILC_MASK;
    UINT flagsIn, flagsOut;
    HIMAGELIST himl;

    himl = IL_Create(flagsIn = flags);
    flagsOut = ImageList_GetFlags(himl);
    if (himl ? TRUE : (skip("Could not initialize\n"), FALSE))
    {
        ok((flagsOut & ILC_COLORMASK) == (flagsIn & ILC_COLORMASK), "ILC_COLOR\n");
        ok(!(flagsOut & ILC_SYSTEM), "!ILC_SYSTEM\n");

        ok(IL_AddImagesForTest(himl), "Initialize\n");
        flagsIn = IL_CalculateOtherBpp(flagsIn);
        ok(ImageList_SetFlags(himl, flagsIn), "Can change BPP\n");
        ok(ImageList_GetImageCount(himl) == 0, "SetFlags deletes all images\n");

        ok(IL_AddImagesForTest(himl), "Initialize\n");
        ok(ImageList_SetFlags(himl, ImageList_GetFlags(himl)), "Can set same flags\n");
        if (WinVerMajor() >= 6)
        {
            ok(ImageList_GetImageCount(himl) != 0, "SetFlags does not delete with same flags\n");
            ok(ImageList_SetFlags(himl, flagsIn ^ ILC_SYSTEM), "Can change ILC_SYSTEM\n");
        }
        else
        {
            ok(ImageList_GetImageCount(himl) == 0, "SetFlags deletes all images even with same flags\n");
            ok(!ImageList_SetFlags(himl, flagsIn ^ ILC_SYSTEM), "Can't change ILC_SYSTEM\n");
        }

        IL_Destroy(himl);
    }

    himl = IL_Create(flagsIn = flags | ILC_SYSTEM);
    flagsOut = ImageList_GetFlags(himl);
    if (himl ? TRUE : (skip("Could not initialize\n"), FALSE))
    {
        ok((flagsOut & ILC_SYSTEM), "ILC_SYSTEM\n"); /* Flag is not hidden */

        ok(IL_AddImagesForTest(himl), "Initialize\n");

        flagsIn = IL_CalculateOtherBpp(flagsIn);
        ok(ImageList_SetFlags(himl, flagsIn), "Can change BPP\n");
        ok(ImageList_GetImageCount(himl) == 0, "SetFlags deletes all images\n");

        ok(IL_AddImagesForTest(himl), "Initialize\n");
        ok(ImageList_SetFlags(himl, ImageList_GetFlags(himl)), "Can set same flags\n");
        if (WinVerMajor() >= 6)
        {
            ok(ImageList_SetFlags(himl, flagsIn ^ ILC_SYSTEM), "Can change ILC_SYSTEM\n");
        }
        else
        {
            ok(!ImageList_SetFlags(himl, flagsIn ^ ILC_SYSTEM), "Can't change ILC_SYSTEM\n");
        }

        IL_Destroy(himl);
    }
}

/* A solid green icon with an opaque mask, with or without an alpha channel in its colour bitmap */
static HICON IL_CreateGreenIcon(BOOL Alpha)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), IL_IMGSIZE, -IL_IMGSIZE, 1, 32, BI_RGB } };
    static const BYTE MaskBits[IL_IMGSIZE * 2];
    ICONINFO ii = { TRUE, 0, 0 };
    DWORD *Bits;
    HICON hIcon;
    int i;

    ii.hbmColor = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void**)&Bits, NULL, 0);
    ii.hbmMask = CreateBitmap(IL_IMGSIZE, IL_IMGSIZE, 1, 1, MaskBits);
    if (!ii.hbmColor || !ii.hbmMask)
        return NULL;
    for (i = 0; i < IL_IMGSIZE * IL_IMGSIZE; i++)
        Bits[i] = Alpha ? 0xFF00FF00 : 0x0000FF00;
    hIcon = CreateIconIndirect(&ii);
    DeleteObject(ii.hbmColor);
    DeleteObject(ii.hbmMask);
    return hIcon;
}

/* The colour in the middle of an image drawn over blue */
static COLORREF IL_DrawnColor(HIMAGELIST himl, int Index)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), IL_IMGSIZE, -IL_IMGSIZE, 1, 32, BI_RGB } };
    RECT rc = { 0, 0, IL_IMGSIZE, IL_IMGSIZE };
    HDC hdc = CreateCompatibleDC(NULL);
    HBRUSH Brush = CreateSolidBrush(RGB(0, 0, 255));
    HBITMAP hbm, hbmOld;
    COLORREF Color;
    void *Bits;

    hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &Bits, NULL, 0);
    hbmOld = SelectObject(hdc, hbm);
    FillRect(hdc, &rc, Brush);
    ImageList_Draw(himl, Index, hdc, 0, 0, ILD_TRANSPARENT);
    Color = GetPixel(hdc, IL_IMGSIZE / 2, IL_IMGSIZE / 2);
    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteObject(Brush);
    DeleteDC(hdc);
    return Color;
}

#define ok_green(himl, index) do { \
    COLORREF Drawn_ = IL_DrawnColor(himl, index); \
    ok(Drawn_ == RGB(0, 255, 0), "Image %d was drawn as 0x%06lx\n", (int)(index), Drawn_); \
} while (0)

/* Images with and without alpha stay visible when they change places in a list */
static void Test_AlphaFollowsImage(void)
{
    HICON hAlpha = IL_CreateGreenIcon(TRUE), hPlain = IL_CreateGreenIcon(FALSE);
    HIMAGELIST himl;
    int i;

    ok(hAlpha && hPlain, "No icons\n");
    if (!hAlpha || !hPlain)
        return;

    /* Removing an image moves the ones behind it */
    himl = IL_Create(ILC_COLOR32 | ILC_MASK);
    for (i = 0; i < 6; i++)
        ok_int(ImageList_AddIcon(himl, (i & 1) ? hPlain : hAlpha), i);
    for (i = 0; i < 6; i++)
        ok_green(himl, i);
    ok_int(ImageList_Remove(himl, 0), TRUE);
    for (i = 0; i < 5; i++)
        ok_green(himl, i);
    ok_int(ImageList_Remove(himl, 1), TRUE);
    for (i = 0; i < 4; i++)
        ok_green(himl, i);
    ImageList_Destroy(himl);

    /* A slot gets another image */
    himl = IL_Create(ILC_COLOR32 | ILC_MASK);
    ok_int(ImageList_AddIcon(himl, hAlpha), 0);
    ok_int(ImageList_ReplaceIcon(himl, 0, hPlain), 0);
    ok_green(himl, 0);
    ok_int(ImageList_ReplaceIcon(himl, 0, hAlpha), 0);
    ok_green(himl, 0);

    /* A slot that was emptied is used again */
    ok_int(ImageList_Remove(himl, 0), TRUE);
    ok_int(ImageList_AddIcon(himl, hPlain), 0);
    ok_green(himl, 0);

    /* Images are swapped and copied */
    ok_int(ImageList_AddIcon(himl, hAlpha), 1);
    ok_int(ImageList_Copy(himl, 0, himl, 1, ILCF_SWAP), TRUE);
    ok_green(himl, 0);
    ok_green(himl, 1);
    ok_int(ImageList_Copy(himl, 1, himl, 0, ILCF_MOVE), TRUE);
    ok_green(himl, 1);
    ImageList_Destroy(himl);

    DestroyIcon(hAlpha);
    DestroyIcon(hPlain);
}

START_TEST(ImageListApi)
{
    InitCommonControls();
    Test_SystemIL();
    Test_Flags();
    Test_AlphaFollowsImage();
}
