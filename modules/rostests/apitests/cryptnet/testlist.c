#define STANDALONE
#include <apitest.h>

extern void func_OcspResponse(void);

const struct test winetest_testlist[] =
{
    { "OcspResponse", func_OcspResponse },
    { 0, 0 }
};
