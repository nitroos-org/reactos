#define STANDALONE
#include <wine/test.h>

extern void func_ActiveLanguageProfileSink(void);

const struct test winetest_testlist[] =
{
    { "ActiveLanguageProfileSink", func_ActiveLanguageProfileSink },

    { 0, 0 }
};
