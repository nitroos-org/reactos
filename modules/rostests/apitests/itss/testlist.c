#define STANDALONE
#include <apitest.h>

extern void func_ChmLengths(void);

const struct test winetest_testlist[] =
{
    { "ChmLengths", func_ChmLengths },

    { 0, 0 }
};
