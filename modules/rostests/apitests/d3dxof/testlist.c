#define STANDALONE
#include <apitest.h>

extern void func_MsZip(void);

const struct test winetest_testlist[] =
{
    { "MsZip", func_MsZip },

    { 0, 0 }
};
