#define STANDALONE
#include <apitest.h>

extern void func_Limits(void);
extern void func_MalformedInput(void);
extern void func_Protocol(void);

const struct test winetest_testlist[] =
{
    { "Limits", func_Limits },
    { "MalformedInput", func_MalformedInput },
    { "Protocol", func_Protocol },
    { 0, 0 }
};
