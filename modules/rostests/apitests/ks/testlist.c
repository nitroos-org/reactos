#define STANDALONE
#include <apitest.h>

extern void func_concurrent(void);
extern void func_wellformed(void);
extern void func_refused(void);

const struct test winetest_testlist[] =
{
    { "concurrent", func_concurrent },
    { "wellformed", func_wellformed },
    { "refused", func_refused },
    { 0, 0 }
};
