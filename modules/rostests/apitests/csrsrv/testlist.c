
#define STANDALONE
#include <apitest.h>

extern void func_ConsoleWaits(void);
extern void func_FailedRegistration(void);
extern void func_ForeignDatagram(void);
extern void func_HardErrorAnswers(void);
extern void func_HardErrorBox(void);
extern void func_HardErrorStrings(void);
extern void func_Requests(void);
extern void func_ShortRequest(void);
extern void func_ShortWait(void);

const struct test winetest_testlist[] =
{
    { "ConsoleWaits", func_ConsoleWaits },
    { "FailedRegistration", func_FailedRegistration },
    { "ForeignDatagram", func_ForeignDatagram },
    { "HardErrorAnswers", func_HardErrorAnswers },
    { "HardErrorBox", func_HardErrorBox },
    { "HardErrorStrings", func_HardErrorStrings },
    { "Requests", func_Requests },
    { "ShortRequest", func_ShortRequest },
    { "ShortWait", func_ShortWait },
    { 0, 0 }
};
