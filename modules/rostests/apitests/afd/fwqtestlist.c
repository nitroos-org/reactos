#define STANDALONE
#include <apitest.h>

extern void func_fwasktime(void);
extern void func_fwleftover(void);
extern void func_fwlistenertoken(void);
extern void func_fwlistenerasked(void);
extern void func_fwmanyquestions(void);
extern void func_fwnames(void);
extern void func_fwprogramfile(void);
extern void func_fwsessionend(void);

const struct test winetest_testlist[] =
{
    { "fwasktime", func_fwasktime },
    { "fwleftover", func_fwleftover },
    { "fwlistenertoken", func_fwlistenertoken },
    { "fwlistenerasked", func_fwlistenerasked },
    { "fwmanyquestions", func_fwmanyquestions },
    { "fwnames", func_fwnames },
    { "fwprogramfile", func_fwprogramfile },
    { "fwsessionend", func_fwsessionend },
    { 0, 0 }
};
