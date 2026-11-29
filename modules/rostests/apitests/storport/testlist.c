#define STANDALONE
#include <apitest.h>

extern void func_StorportRoutines(void);
extern void func_StorportFdoBlocked(void);

const struct test winetest_testlist[] =
{
    { "StorportFdoBlocked", func_StorportFdoBlocked },
    { "StorportRoutines", func_StorportRoutines },
};
