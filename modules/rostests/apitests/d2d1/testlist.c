
#define STANDALONE
#include <wine/test.h>

extern void func_d2d1_present(void);
extern void func_d2d1_cannotdraw(void);
extern void func_d2d1_combine(void);
extern void func_d2d1_wictarget(void);
extern void func_d2d1_effects(void);
extern void func_d2d1_effect_render(void);
extern void func_d2d1_fillbatch(void);
extern void func_d2d1_shapebatch(void);
extern void func_d2d1_svg(void);
extern void func_d2d1_svgdraw(void);
extern void func_d2d1_textcache(void);
extern void func_d2d1_opaquefill(void);
extern void func_d2d1_textatlas(void);
extern void func_d2d1_textpaths(void);
extern void func_d2d1_bitmaptarget(void);
extern void func_d2d1_colourfill(void);
extern void func_d2d1_surfacedc(void);
extern void func_d2d1_flush(void);

const struct test winetest_testlist[] =
{
    { "d2d1_present", func_d2d1_present },
    { "d2d1_cannotdraw", func_d2d1_cannotdraw },
    { "d2d1_combine", func_d2d1_combine },
    { "d2d1_wictarget", func_d2d1_wictarget },
    { "d2d1_effects", func_d2d1_effects },
    { "d2d1_effect_render", func_d2d1_effect_render },
    { "d2d1_fillbatch", func_d2d1_fillbatch },
    { "d2d1_shapebatch", func_d2d1_shapebatch },
    { "d2d1_svg", func_d2d1_svg },
    { "d2d1_svgdraw", func_d2d1_svgdraw },
    { "d2d1_textcache", func_d2d1_textcache },
    { "d2d1_opaquefill", func_d2d1_opaquefill },
    { "d2d1_textatlas", func_d2d1_textatlas },
    { "d2d1_textpaths", func_d2d1_textpaths },
    { "d2d1_bitmaptarget", func_d2d1_bitmaptarget },
    { "d2d1_colourfill", func_d2d1_colourfill },
    { "d2d1_surfacedc", func_d2d1_surfacedc },
    { "d2d1_flush", func_d2d1_flush },

    { 0, 0 }
};
