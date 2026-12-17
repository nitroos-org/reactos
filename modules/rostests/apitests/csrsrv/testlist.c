
#define STANDALONE
#include <apitest.h>

extern void func_Requests(void);

const struct test winetest_testlist[] =
{
    { "Requests", func_Requests },
    { 0, 0 }
};
