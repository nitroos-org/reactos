/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A smoothed glyph covers the pixel columns of its natural outline: nothing fits it across to another
 *              width than the one its advance is made for
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <windows.h>
#include <dwrite_2.h>
#include <math.h>

#include "wine/test.h"

static IDWriteFontFace *create_face(IDWriteFactory2 *factory, const WCHAR *name, DWRITE_FONT_WEIGHT weight)
{
    IDWriteFontCollection *collection;
    IDWriteFontFamily *family;
    IDWriteFontFace *face = NULL;
    IDWriteFont *font;
    BOOL exists = FALSE;
    UINT32 index;

    if (FAILED(IDWriteFactory2_GetSystemFontCollection(factory, &collection, FALSE)))
        return NULL;
    IDWriteFontCollection_FindFamilyName(collection, name, &index, &exists);
    if (exists && SUCCEEDED(IDWriteFontCollection_GetFontFamily(collection, index, &family)))
    {
        if (SUCCEEDED(IDWriteFontFamily_GetFirstMatchingFont(family, weight, DWRITE_FONT_STRETCH_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, &font)))
        {
            if (IDWriteFont_GetWeight(font) == weight && !IDWriteFont_GetSimulations(font))
                IDWriteFont_CreateFontFace(font, &face);
            IDWriteFont_Release(font);
        }
        IDWriteFontFamily_Release(family);
    }
    IDWriteFontCollection_Release(collection);
    return face;
}

static void test_face(IDWriteFactory2 *factory, const WCHAR *name, DWRITE_FONT_WEIGHT weight)
{
    static const struct
    {
        DWRITE_RENDERING_MODE rendering;
        DWRITE_MEASURING_MODE measuring;
        DWRITE_TEXT_ANTIALIAS_MODE aa;
        const char *name;
    }
    modes[] =
    {
        { DWRITE_RENDERING_MODE_GDI_CLASSIC, DWRITE_MEASURING_MODE_GDI_CLASSIC, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, "GDI classic" },
        { DWRITE_RENDERING_MODE_GDI_NATURAL, DWRITE_MEASURING_MODE_GDI_NATURAL, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, "GDI natural" },
        { DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, DWRITE_MEASURING_MODE_NATURAL, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, "natural" },
    };
    static const WCHAR text[] = L"HomeInsertDesignClipboardTransitionsParagraphFontStylesEditingViewReview0123456789";
    static const DWRITE_MATRIX identity = { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
    DWRITE_FONT_METRICS metrics;
    IDWriteFontFace *face;
    unsigned int i, mode;
    int size;

    if (!(face = create_face(factory, name, weight)))
    {
        skip("%s %d is not installed.\n", wine_dbgstr_w(name), weight);
        return;
    }
    IDWriteFontFace_GetMetrics(face, &metrics);

    for (mode = 0; mode < ARRAY_SIZE(modes); ++mode)
    {
        for (size = 9; size <= 24; ++size)
        {
            unsigned int wrong = 0;
            double worst = 0.0;
            WCHAR letter = 0;

            for (i = 0; text[i]; ++i)
            {
                double scale = (double)size / metrics.designUnitsPerEm, left, right, error;
                IDWriteGlyphRunAnalysis *analysis;
                DWRITE_GLYPH_METRICS gm;
                UINT32 codepoint = text[i];
                DWRITE_GLYPH_RUN run;
                float advance = 0.0f;
                UINT16 glyph;
                RECT bounds;
                HRESULT hr;

                IDWriteFontFace_GetGlyphIndices(face, &codepoint, 1, &glyph);
                hr = IDWriteFontFace_GetDesignGlyphMetrics(face, &glyph, 1, &gm, FALSE);
                ok(hr == S_OK, "Got hr %#lx.\n", hr);

                memset(&run, 0, sizeof(run));
                run.fontFace = face;
                run.fontEmSize = (float)size;
                run.glyphCount = 1;
                run.glyphIndices = &glyph;
                run.glyphAdvances = &advance;
                hr = IDWriteFactory2_CreateGlyphRunAnalysis(factory, &run, &identity, modes[mode].rendering,
                        modes[mode].measuring, DWRITE_GRID_FIT_MODE_DEFAULT, modes[mode].aa, 0.0f, 0.0f, &analysis);
                ok(hr == S_OK, "Got hr %#lx.\n", hr);
                if (FAILED(hr))
                    continue;
                hr = IDWriteGlyphRunAnalysis_GetAlphaTextureBounds(analysis, DWRITE_TEXTURE_ALIASED_1x1, &bounds);
                ok(hr == S_OK, "Got hr %#lx.\n", hr);
                IDWriteGlyphRunAnalysis_Release(analysis);

                /* How far the outline sticks out of the columns, or stays more than a whole one inside of them. Coordinates
                   are in 64ths of a pixel, so a little is allowed. */
                left = gm.leftSideBearing * scale;
                right = ((int)gm.advanceWidth - gm.rightSideBearing) * scale;
                error = max(max(bounds.left - left, left - bounds.left - 1.0), max(right - bounds.right, bounds.right - right - 1.0));
                if (error > 0.05)
                {
                    wrong++;
                    if (error > worst)
                    {
                        worst = error;
                        letter = text[i];
                    }
                }
            }
            ok(!wrong, "%s %d, %s, size %d: %u of %u letters, worst is %s by %d/100 pixel.\n", wine_dbgstr_w(name), weight,
                    modes[mode].name, size, wrong, lstrlenW(text), wine_dbgstr_wn(&letter, 1), (int)(worst * 100.0));
        }
    }
    IDWriteFontFace_Release(face);
}

START_TEST(dwrite_glyph_extent)
{
    IDWriteFactory2 *factory;
    HRESULT hr;

    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory2, (IUnknown **)&factory);
    if (FAILED(hr))
    {
        win_skip("IDWriteFactory2 is not available, hr %#lx.\n", hr);
        return;
    }

    /* Without instructions for small sizes */
    test_face(factory, L"Selawik", DWRITE_FONT_WEIGHT_NORMAL);
    test_face(factory, L"Selawik", DWRITE_FONT_WEIGHT_BOLD);
    /* With instructions */
    test_face(factory, L"Carlito", DWRITE_FONT_WEIGHT_NORMAL);

    IDWriteFactory2_Release(factory);
}
