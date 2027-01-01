#define STANDALONE
#include <wine/test.h>

extern void func_dwrite_glyph_leak(void);
extern void func_dwrite_cmap_race(void);
extern void func_dwrite_face_race(void);
extern void func_dwrite_fallback_symbols(void);
extern void func_dwrite_glyph_extent(void);
extern void func_dwrite_standins(void);

const struct test winetest_testlist[] =
{
    { "dwrite_glyph_leak", func_dwrite_glyph_leak },
    { "dwrite_cmap_race", func_dwrite_cmap_race },
    { "dwrite_face_race", func_dwrite_face_race },
    { "dwrite_fallback_symbols", func_dwrite_fallback_symbols },
    { "dwrite_glyph_extent", func_dwrite_glyph_extent },
    { "dwrite_standins", func_dwrite_standins },

    { 0, 0 }
};
