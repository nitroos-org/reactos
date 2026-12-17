
#define STANDALONE
#include <apitest.h>

extern void func_wlanapi(void);
extern void func_WlanSvcCloseHandle(void);
extern void func_WlanSvcHandleLimit(void);
extern void func_WlanSvcUserLimit(void);

const struct test winetest_testlist[] =
{
    { "wlanapi", func_wlanapi },
    { "WlanSvcCloseHandle", func_WlanSvcCloseHandle },
    { "WlanSvcHandleLimit", func_WlanSvcHandleLimit },
    { "WlanSvcUserLimit", func_WlanSvcUserLimit },
    { 0, 0 }
};
