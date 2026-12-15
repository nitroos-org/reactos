#define STANDALONE
#include <apitest.h>

extern void func_output(void);
extern void func_reparsepoint(void);

const struct test winetest_testlist[] =
{
    { "output", func_output },
    { "reparsepoint", func_reparsepoint },
    { 0, 0 }
};
