#define STANDALONE
#include <apitest.h>

extern void func_LongPaths(void);

const struct test winetest_testlist[] =
{
    { "LongPaths", func_LongPaths },

    { 0, 0 }
};
