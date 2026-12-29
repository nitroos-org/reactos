#define STANDALONE
#include <apitest.h>

extern void func_NtpClient(void);
extern void func_NtpReply(void);

const struct test winetest_testlist[] =
{
    { "NtpClient", func_NtpClient },
    { "NtpReply", func_NtpReply },
    { 0, 0 }
};
