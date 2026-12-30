#define STANDALONE
#include <wine/test.h>

extern void func_SafeArraySize(void);
extern void func_VariantClearOrder(void);

const struct test winetest_testlist[] =
{
    { "SafeArraySize", func_SafeArraySize },
    { "VariantClearOrder", func_VariantClearOrder },

    { 0, 0 }
};
