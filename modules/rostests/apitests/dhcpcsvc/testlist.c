
#define STANDALONE
#include <apitest.h>

extern void func_AdapterName(void);
extern void func_RpcRead(void);

const struct test winetest_testlist[] =
{
    { "AdapterName", func_AdapterName },
    { "RpcRead", func_RpcRead },
    { 0, 0 }
};
