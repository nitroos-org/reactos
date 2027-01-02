/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     DirectWrite has the same fonts as GDI under the family names programs ask for: a text measured with
 *              one of the two has the width the other one draws
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <windows.h>
#include <dwrite.h>
#include <stdio.h>

#include "wine/test.h"

static IDWriteFactory *factory;
static IDWriteFontCollection *collection;

static float layout_width(const WCHAR *family, DWRITE_FONT_WEIGHT weight, int size, const WCHAR *text)
{
    DWRITE_TEXT_METRICS metrics = { 0 };
    IDWriteTextFormat *format;
    IDWriteTextLayout *layout;
    HRESULT hr;

    hr = IDWriteFactory_CreateTextFormat(factory, family, NULL, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, (float)size, L"en-us", &format);
    ok(hr == S_OK, "CreateTextFormat failed, hr %#lx.\n", hr);
    if (FAILED(hr))
        return 0.0f;
    hr = IDWriteFactory_CreateGdiCompatibleTextLayout(factory, text, lstrlenW(text), format, 10000.0f, 1000.0f,
            1.0f, NULL, FALSE, &layout);
    ok(hr == S_OK, "CreateGdiCompatibleTextLayout failed, hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IDWriteTextLayout_GetMetrics(layout, &metrics);
        ok(hr == S_OK, "GetMetrics failed, hr %#lx.\n", hr);
        IDWriteTextLayout_Release(layout);
    }
    IDWriteTextFormat_Release(format);
    return metrics.widthIncludingTrailingWhitespace;
}

static LONG gdi_width(HDC hdc, const WCHAR *family, int weight, int size, const WCHAR *text)
{
    HFONT font = CreateFontW(-size, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, family);
    HGDIOBJ old = SelectObject(hdc, font);
    SIZE extent = { 0 };
    BOOL ret;

    ret = GetTextExtentPoint32W(hdc, text, lstrlenW(text), &extent);
    ok(ret, "GetTextExtentPoint32W failed.\n");
    SelectObject(hdc, old);
    DeleteObject(font);
    return extent.cx;
}

/* The font file has this family name itself */
static BOOL is_own_font(IDWriteFont *font, const WCHAR *name)
{
    IDWriteLocalizedStrings *names;
    WCHAR buffer[64] = { 0 };
    BOOL exists = FALSE;
    HRESULT hr;

    hr = IDWriteFont_GetInformationalStrings(font, DWRITE_INFORMATIONAL_STRING_WIN32_FAMILY_NAMES, &names, &exists);
    ok(hr == S_OK, "GetInformationalStrings failed, hr %#lx.\n", hr);
    if (FAILED(hr) || !exists)
        return FALSE;
    IDWriteLocalizedStrings_GetString(names, 0, buffer, ARRAY_SIZE(buffer));
    IDWriteLocalizedStrings_Release(names);
    return !lstrcmpiW(buffer, name);
}

static void test_family(HDC hdc, const WCHAR *name)
{
    /* Digits and spaces: no kerning between them */
    static const WCHAR text[] = L"1 2 3 4 5 6 7 8 9 0 11 1";
    static const int weights[] = { FW_NORMAL, FW_BOLD };
    IDWriteFontFamily *family;
    IDWriteLocalizedStrings *names;
    WCHAR buffer[64] = { 0 };
    IDWriteFont *font;
    BOOL exists = FALSE, own = FALSE;
    UINT32 index = ~0u;
    int size, i;
    HRESULT hr;

    hr = IDWriteFontCollection_FindFamilyName(collection, name, &index, &exists);
    ok(hr == S_OK, "FindFamilyName failed, hr %#lx.\n", hr);
    ok(exists, "%s is not in the system collection.\n", wine_dbgstr_w(name));
    if (!exists)
        return;

    hr = IDWriteFontCollection_GetFontFamily(collection, index, &family);
    ok(hr == S_OK, "GetFontFamily failed, hr %#lx.\n", hr);
    hr = IDWriteFontFamily_GetFamilyNames(family, &names);
    ok(hr == S_OK, "GetFamilyNames failed, hr %#lx.\n", hr);
    IDWriteLocalizedStrings_GetString(names, 0, buffer, ARRAY_SIZE(buffer));
    ok(!lstrcmpiW(buffer, name), "The family of %s has the name %s.\n", wine_dbgstr_w(name), wine_dbgstr_w(buffer));
    IDWriteLocalizedStrings_Release(names);

    for (i = 0; i < ARRAY_SIZE(weights); ++i)
    {
        hr = IDWriteFontFamily_GetFirstMatchingFont(family, weights[i], DWRITE_FONT_STRETCH_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, &font);
        ok(hr == S_OK, "GetFirstMatchingFont failed, hr %#lx.\n", hr);
        if (FAILED(hr))
            continue;
        ok(IDWriteFont_GetWeight(font) == weights[i], "%s: weight %d for %d.\n", wine_dbgstr_w(name),
                IDWriteFont_GetWeight(font), weights[i]);
        if (weights[i] == FW_NORMAL)
            own = is_own_font(font, name);
        IDWriteFont_Release(font);
    }
    IDWriteFontFamily_Release(family);

    if (own)
    {
        skip("%s is installed, there is no stand-in to test.\n", wine_dbgstr_w(name));
        return;
    }

    for (size = 11; size <= 24; ++size)
    {
        float width = layout_width(name, DWRITE_FONT_WEIGHT_NORMAL, size, text);
        LONG expected = gdi_width(hdc, name, FW_NORMAL, size, text);

        ok(width == (float)expected, "%s, size %d: layout %d/100, GDI %ld.\n", wine_dbgstr_w(name), size,
                (int)(width * 100.0f), expected);
    }
}

/* Programs look this family up for its color glyphs: it is there with color tables, or not at all */
static void test_color_family(void)
{
    IDWriteFontFamily *family;
    IDWriteFontFace *face;
    BOOL exists = FALSE;
    IDWriteFont *font;
    const void *data;
    void *context;
    UINT32 index, size;
    HRESULT hr;

    hr = IDWriteFontCollection_FindFamilyName(collection, L"Segoe UI Emoji", &index, &exists);
    ok(hr == S_OK, "FindFamilyName failed, hr %#lx.\n", hr);
    if (!exists)
        return;

    hr = IDWriteFontCollection_GetFontFamily(collection, index, &family);
    ok(hr == S_OK, "GetFontFamily failed, hr %#lx.\n", hr);
    hr = IDWriteFontFamily_GetFirstMatchingFont(family, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, &font);
    ok(hr == S_OK, "GetFirstMatchingFont failed, hr %#lx.\n", hr);
    hr = IDWriteFont_CreateFontFace(font, &face);
    ok(hr == S_OK, "CreateFontFace failed, hr %#lx.\n", hr);
    exists = FALSE;
    hr = IDWriteFontFace_TryGetFontTable(face, DWRITE_MAKE_OPENTYPE_TAG('C','P','A','L'), &data, &size, &context, &exists);
    ok(hr == S_OK, "TryGetFontTable failed, hr %#lx.\n", hr);
    ok(exists, "The family has no color palette.\n");
    if (exists)
        IDWriteFontFace_ReleaseFontTable(face, context);
    IDWriteFontFace_Release(face);
    IDWriteFont_Release(font);
    IDWriteFontFamily_Release(family);
}

/* Programs look these families up for their icons: they are there with all of them, or not at all */
static void test_icon_family(const WCHAR *name)
{
    /* The menu button, settings, search */
    static const UINT32 icons[] = { 0xe700, 0xe713, 0xe721 };
    IDWriteFontFamily *family;
    BOOL exists = FALSE;
    IDWriteFont *font;
    UINT32 index, i;
    HRESULT hr;

    hr = IDWriteFontCollection_FindFamilyName(collection, name, &index, &exists);
    ok(hr == S_OK, "FindFamilyName failed, hr %#lx.\n", hr);
    if (!exists)
        return;

    hr = IDWriteFontCollection_GetFontFamily(collection, index, &family);
    ok(hr == S_OK, "GetFontFamily failed, hr %#lx.\n", hr);
    hr = IDWriteFontFamily_GetFirstMatchingFont(family, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, &font);
    ok(hr == S_OK, "GetFirstMatchingFont failed, hr %#lx.\n", hr);
    for (i = 0; i < ARRAY_SIZE(icons); ++i)
    {
        exists = FALSE;
        hr = IDWriteFont_HasCharacter(font, icons[i], &exists);
        ok(hr == S_OK, "HasCharacter failed, hr %#lx.\n", hr);
        ok(exists, "%s has no icon %#x.\n", wine_dbgstr_w(name), icons[i]);
    }
    IDWriteFont_Release(font);
    IDWriteFontFamily_Release(family);
}

START_TEST(dwrite_standins)
{
    static const WCHAR *const names[] = { L"Segoe UI", L"Calibri", L"Cambria", L"Consolas" };
    /* DirectWrite has no bitmap fonts */
    static const WCHAR *const bitmap_names[] = { L"Courier", L"Fixedsys", L"MS Sans Serif", L"System", L"Terminal" };
    HDC hdc = CreateCompatibleDC(NULL);
    BOOL exists = TRUE;
    UINT32 index, i;
    HRESULT hr;

    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, &IID_IDWriteFactory, (IUnknown **)&factory);
    ok(hr == S_OK, "DWriteCreateFactory failed, hr %#lx.\n", hr);
    if (FAILED(hr))
        return;
    hr = IDWriteFactory_GetSystemFontCollection(factory, &collection, FALSE);
    ok(hr == S_OK, "GetSystemFontCollection failed, hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        for (i = 0; i < ARRAY_SIZE(names); ++i)
            test_family(hdc, names[i]);
        test_color_family();
        test_icon_family(L"Segoe MDL2 Assets");
        test_icon_family(L"Segoe Fluent Icons");

        for (i = 0; i < ARRAY_SIZE(bitmap_names); ++i)
        {
            exists = TRUE;
            hr = IDWriteFontCollection_FindFamilyName(collection, bitmap_names[i], &index, &exists);
            ok(hr == S_OK, "FindFamilyName failed, hr %#lx.\n", hr);
            ok(!exists, "%s is in the system collection.\n", wine_dbgstr_w(bitmap_names[i]));
        }

        /* A name nobody knows is not there */
        hr = IDWriteFontCollection_FindFamilyName(collection, L"No Such Font Family", &index, &exists);
        ok(hr == S_OK, "FindFamilyName failed, hr %#lx.\n", hr);
        ok(!exists, "An unknown family was found.\n");
        IDWriteFontCollection_Release(collection);
    }
    IDWriteFactory_Release(factory);
    DeleteDC(hdc);
}
