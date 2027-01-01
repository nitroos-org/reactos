#define STANDALONE
#include <wine/test.h>

extern void func_BstrSizeLimit(void);
extern void func_SafeArraySize(void);
extern void func_UnmarshalVector(void);
extern void func_VariantClearOrder(void);

const struct test winetest_testlist[] =
{
    { "BstrSizeLimit", func_BstrSizeLimit },
    { "SafeArraySize", func_SafeArraySize },
    { "UnmarshalVector", func_UnmarshalVector },
    { "VariantClearOrder", func_VariantClearOrder },

    { 0, 0 }
};
