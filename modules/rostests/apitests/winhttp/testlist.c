
#define STANDALONE
#include <apitest.h>

extern void func_WinHttpConnectionHeader(void);
extern void func_WinHttpRedirectLogon(void);
extern void func_WinHttpOpen(void);
extern void func_WinHttpRequest(void);
extern void func_WinHttpCloseStress(void);
extern void func_WinHttpNetconnReaders(void);
extern void func_WinHttpCloseBlocked(void);
extern void func_WinHttpCloseBlockedWebSocket(void);
extern void func_WinHttpCertErrors(void);
extern void func_WinHttpRedirect(void);
extern void func_WinHttpCookies(void);

const struct test winetest_testlist[] =
{
    { "WinHttpConnectionHeader", func_WinHttpConnectionHeader },
    { "WinHttpRedirectLogon", func_WinHttpRedirectLogon },
    { "WinHttpOpen", func_WinHttpOpen },
    { "WinHttpRequest", func_WinHttpRequest },
    { "WinHttpCloseStress", func_WinHttpCloseStress },
    { "WinHttpNetconnReaders", func_WinHttpNetconnReaders },
    { "WinHttpCloseBlocked", func_WinHttpCloseBlocked },
    { "WinHttpCloseBlockedWebSocket", func_WinHttpCloseBlockedWebSocket },
    { "WinHttpCertErrors", func_WinHttpCertErrors },
    { "WinHttpRedirect", func_WinHttpRedirect },
    { "WinHttpCookies", func_WinHttpCookies },

    { 0, 0 }
};
