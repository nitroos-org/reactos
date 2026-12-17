
#define STANDALONE
#include <apitest.h>

extern void func_ConsoleWaits(void);
extern void func_Requests(void);

const struct test winetest_testlist[] =
{
    { "ConsoleWaits", func_ConsoleWaits },
    { "Requests", func_Requests },
    { 0, 0 }
};
