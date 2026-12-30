#define STANDALONE
#include <wine/test.h>

extern void func_SafeArraySize(void);

const struct test winetest_testlist[] =
{
    { "SafeArraySize", func_SafeArraySize },

    { 0, 0 }
};
