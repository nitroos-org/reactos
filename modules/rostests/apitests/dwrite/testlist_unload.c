#define STANDALONE
#include <wine/test.h>

extern void func_dwrite_unload(void);

const struct test winetest_testlist[] =
{
    { "dwrite_unload", func_dwrite_unload },

    { 0, 0 }
};
