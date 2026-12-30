#define STANDALONE
#include <apitest.h>

extern void func_ChmLengths(void);
extern void func_UrlPaths(void);

const struct test winetest_testlist[] =
{
    { "ChmLengths", func_ChmLengths },
    { "UrlPaths", func_UrlPaths },

    { 0, 0 }
};
