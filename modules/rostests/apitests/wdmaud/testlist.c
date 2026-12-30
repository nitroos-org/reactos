#define STANDALONE
#include <apitest.h>

extern void func_wellformed(void);
extern void func_refused(void);

const struct test winetest_testlist[] =
{
    { "wellformed", func_wellformed },
    { "refused", func_refused },
    { 0, 0 }
};
