
#define STANDALONE
#include <apitest.h>

extern void func_WinHttpOpen(void);
extern void func_WinHttpRequest(void);
extern void func_WinHttpCloseStress(void);
extern void func_WinHttpNetconnReaders(void);
extern void func_WinHttpCloseBlocked(void);
extern void func_WinHttpCloseBlockedWebSocket(void);
extern void func_WinHttpCertErrors(void);

const struct test winetest_testlist[] =
{
    { "WinHttpOpen", func_WinHttpOpen },
    { "WinHttpRequest", func_WinHttpRequest },
    { "WinHttpCloseStress", func_WinHttpCloseStress },
    { "WinHttpNetconnReaders", func_WinHttpNetconnReaders },
    { "WinHttpCloseBlocked", func_WinHttpCloseBlocked },
    { "WinHttpCloseBlockedWebSocket", func_WinHttpCloseBlockedWebSocket },
    { "WinHttpCertErrors", func_WinHttpCertErrors },

    { 0, 0 }
};
