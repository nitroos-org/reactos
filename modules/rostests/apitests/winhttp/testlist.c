
#define STANDALONE
#include <apitest.h>

extern void func_WinHttpOpen(void);
extern void func_WinHttpRequest(void);
extern void func_WinHttpCloseStress(void);
extern void func_WinHttpNetconnReaders(void);

const struct test winetest_testlist[] =
{
    { "WinHttpOpen", func_WinHttpOpen },
    { "WinHttpRequest", func_WinHttpRequest },
    { "WinHttpCloseStress", func_WinHttpCloseStress },
    { "WinHttpNetconnReaders", func_WinHttpNetconnReaders },

    { 0, 0 }
};
