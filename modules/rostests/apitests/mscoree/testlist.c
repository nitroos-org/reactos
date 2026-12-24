#define STANDALONE
#include <apitest.h>

extern void func_RuntimeInfo(void);

const struct test winetest_testlist[] =
{
    { "RuntimeInfo", func_RuntimeInfo },
    { 0, 0 }
};
