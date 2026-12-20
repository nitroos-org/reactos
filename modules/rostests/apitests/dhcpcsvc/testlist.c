
#define STANDALONE
#include <apitest.h>

extern void func_AdapterName(void);
extern void func_ClientPackets(void);
extern void func_RpcRead(void);

const struct test winetest_testlist[] =
{
    { "AdapterName", func_AdapterName },
    { "ClientPackets", func_ClientPackets },
    { "RpcRead", func_RpcRead },
    { 0, 0 }
};
