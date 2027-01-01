
#define STANDALONE
#include <apitest.h>

extern void func_AdapterName(void);
extern void func_ClientPackets(void);
extern void func_RpcRead(void);
extern void func_ServiceRestart(void);

const struct test winetest_testlist[] =
{
    { "AdapterName", func_AdapterName },
    { "ClientPackets", func_ClientPackets },
    { "RpcRead", func_RpcRead },
    { "ServiceRestart", func_ServiceRestart },
    { 0, 0 }
};
