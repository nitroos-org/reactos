#define STANDALONE
#include <apitest.h>

extern void func_DnscacheHandles(void);
extern void func_DnsCache(void);
extern void func_DnsQuery(void);
extern void func_DnsQueryConfig(void);
extern void func_DnsQueryId(void);
extern void func_DnsQueryAaaa(void);
extern void func_DnsQueryChain(void);
extern void func_DnsQueryMany(void);
extern void func_DnsQueryReply(void);
extern void func_DnsQueryTypes(void);
extern void func_DnsRecordFields(void);
extern void func_HostsFile(void);

const struct test winetest_testlist[] =
{
    { "DnscacheHandles", func_DnscacheHandles },
    { "DnsCache", func_DnsCache },
    { "DnsQuery", func_DnsQuery },
    { "DnsQueryConfig", func_DnsQueryConfig },
    { "DnsQueryId", func_DnsQueryId },
    { "DnsQueryAaaa", func_DnsQueryAaaa },
    { "DnsQueryChain", func_DnsQueryChain },
    { "DnsQueryMany", func_DnsQueryMany },
    { "DnsQueryReply", func_DnsQueryReply },
    { "DnsQueryTypes", func_DnsQueryTypes },
    { "DnsRecordFields", func_DnsRecordFields },
    { "HostsFile", func_HostsFile },
    { 0, 0 }
};
