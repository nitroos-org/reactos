#define STANDALONE
#include <apitest.h>

extern void func_ModelFile(void);
extern void func_MsZip(void);

const struct test winetest_testlist[] =
{
    { "ModelFile", func_ModelFile },
    { "MsZip", func_MsZip },

    { 0, 0 }
};
