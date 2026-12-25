#define STANDALONE
#include <apitest.h>

extern void func_ConvertToEmfPlus(void);
extern void func_FillSmoothing(void);
extern void func_PixelOffset(void);

const struct test winetest_testlist[] =
{
    { "ConvertToEmfPlus", func_ConvertToEmfPlus },
    { "FillSmoothing", func_FillSmoothing },
    { "PixelOffset", func_PixelOffset },
    { 0, 0 }
};
