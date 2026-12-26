
#define STANDALONE
#include <apitest.h>

extern void func_ConsoleWaits(void);
extern void func_HardErrorBox(void);
extern void func_Requests(void);
extern void func_ShortRequest(void);
extern void func_ShortWait(void);

const struct test winetest_testlist[] =
{
    { "ConsoleWaits", func_ConsoleWaits },
    { "HardErrorBox", func_HardErrorBox },
    { "Requests", func_Requests },
    { "ShortRequest", func_ShortRequest },
    { "ShortWait", func_ShortWait },
    { 0, 0 }
};
