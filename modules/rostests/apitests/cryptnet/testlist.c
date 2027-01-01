#define STANDALONE
#include <apitest.h>

extern void func_CrlDistPoint(void);
extern void func_OcspResponse(void);

const struct test winetest_testlist[] =
{
    { "CrlDistPoint", func_CrlDistPoint },
    { "OcspResponse", func_OcspResponse },
    { 0, 0 }
};
