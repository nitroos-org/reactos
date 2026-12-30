#define STANDALONE
#include <apitest.h>

extern void func_ConnectionAttributes(void);
extern void func_ConnectionItems(void);
extern void func_NcIsValidConnectionName(void);

const struct test winetest_testlist[] =
{
    { "ConnectionAttributes", func_ConnectionAttributes },
    { "ConnectionItems", func_ConnectionItems },
    { "NcIsValidConnectionName", func_NcIsValidConnectionName },
    { 0, 0 }
};
