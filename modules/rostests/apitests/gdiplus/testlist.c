#define STANDALONE
#include <apitest.h>

extern void func_PixelOffset(void);

const struct test winetest_testlist[] =
{
    { "PixelOffset", func_PixelOffset },
    { 0, 0 }
};
