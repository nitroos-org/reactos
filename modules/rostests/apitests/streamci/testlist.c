#define STANDALONE
#include <apitest.h>

extern void func_SoftwareBus(void);

const struct test winetest_testlist[] =
{
    { "SoftwareBus", func_SoftwareBus },
    { 0, 0 }
};
