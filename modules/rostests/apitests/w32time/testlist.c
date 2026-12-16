#define STANDALONE
#include <apitest.h>

extern void func_NtpReply(void);

const struct test winetest_testlist[] =
{
    { "NtpReply", func_NtpReply },
    { 0, 0 }
};
