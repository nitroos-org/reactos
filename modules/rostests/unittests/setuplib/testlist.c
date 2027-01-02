#define STANDALONE
#include <apitest.h>

extern void func_AutounattendParse(void);
extern void func_BootEntryIdentity(void);
extern void func_ClearUpdateDirectory(void);
extern void func_CompanyNameText(void);
extern void func_ComponentsList(void);
extern void func_FreeLdrIniUpdate(void);
extern void func_FreeSpaceOnDisk(void);
extern void func_GptLayout(void);
extern void func_IsValidInstallDirectory(void);
extern void func_KeylessEntries(void);
extern void func_MbrHomeEntries(void);
extern void func_PreferredPartition(void);
extern void func_RecognizeInstall(void);
extern void func_UnattendParse(void);
extern void func_UpgradeTarget(void);

const struct test winetest_testlist[] =
{
    { "AutounattendParse", func_AutounattendParse },
    { "BootEntryIdentity", func_BootEntryIdentity },
    { "ClearUpdateDirectory", func_ClearUpdateDirectory },
    { "CompanyNameText", func_CompanyNameText },
    { "ComponentsList", func_ComponentsList },
    { "FreeLdrIniUpdate", func_FreeLdrIniUpdate },
    { "FreeSpaceOnDisk", func_FreeSpaceOnDisk },
    { "GptLayout", func_GptLayout },
    { "IsValidInstallDirectory", func_IsValidInstallDirectory },
    { "KeylessEntries", func_KeylessEntries },
    { "MbrHomeEntries", func_MbrHomeEntries },
    { "PreferredPartition", func_PreferredPartition },
    { "RecognizeInstall", func_RecognizeInstall },
    { "UnattendParse", func_UnattendParse },
    { "UpgradeTarget", func_UpgradeTarget },
    { 0, 0 }
};
