/* Automatically generated file; DO NOT EDIT!! */

#define STANDALONE
#include <wine/test.h>

extern void func_mspatcha(void);
extern void func_pe32(void);
extern void func_pe32_code(void);
extern void func_pe32_rules(void);
extern void func_pe32_synth(void);
extern void func_window(void);

const struct test winetest_testlist[] =
{
    { "mspatcha", func_mspatcha },
    { "pe32", func_pe32 },
    { "pe32_code", func_pe32_code },
    { "pe32_rules", func_pe32_rules },
    { "pe32_synth", func_pe32_synth },
    { "window", func_window },
    { 0, 0 }
};
