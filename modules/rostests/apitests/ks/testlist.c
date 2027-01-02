#define STANDALONE
#include <apitest.h>

extern void func_cancel(void);
extern void func_concurrent(void);
extern void func_killed(void);
extern void func_wellformed(void);
extern void func_refused(void);

const struct test winetest_testlist[] =
{
    { "cancel", func_cancel },
    { "concurrent", func_concurrent },
    { "killed", func_killed },
    { "wellformed", func_wellformed },
    { "refused", func_refused },
    { 0, 0 }
};
