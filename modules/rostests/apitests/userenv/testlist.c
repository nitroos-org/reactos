
#define STANDALONE
#include <apitest.h>

extern void func_AppContainerProfile(void);
extern void func_AppContainerRegisterSid(void);
extern void func_CreateEnvironmentBlockNull(void);
extern void func_DeleteProfile(void);
extern void func_DeriveAppContainerSid(void);
extern void func_GetProfileDirs(void);
extern void func_LegacyProfileJunctions(void);
extern void func_LoadUserProfile(void);
extern void func_NetworkCatalogUpgrade(void);
extern void func_ProfileSecurity(void);
extern void func_ProfileTakeover(void);
extern void func_ProgramDataSecurity(void);
extern void func_ProgramFilesSecurity(void);
extern void func_ProgramFilesRepairSwap(void);
extern void func_ServiceProfiles(void);
extern void func_SystemProfileSecurity(void);

const struct test winetest_testlist[] =
{
    { "AppContainerProfile", func_AppContainerProfile },
    { "AppContainerRegisterSid", func_AppContainerRegisterSid },
    { "CreateEnvironmentBlockNull", func_CreateEnvironmentBlockNull },
    { "DeleteProfile", func_DeleteProfile },
    { "DeriveAppContainerSid", func_DeriveAppContainerSid },
    { "GetProfileDirs", func_GetProfileDirs },
    { "LegacyProfileJunctions", func_LegacyProfileJunctions },
    { "LoadUserProfile", func_LoadUserProfile },
    { "NetworkCatalogUpgrade", func_NetworkCatalogUpgrade },
    { "ProfileSecurity", func_ProfileSecurity },
    { "ProfileTakeover", func_ProfileTakeover },
    { "ProgramDataSecurity", func_ProgramDataSecurity },
    { "ProgramFilesSecurity", func_ProgramFilesSecurity },
    { "ProgramFilesRepairSwap", func_ProgramFilesRepairSwap },
    { "ServiceProfiles", func_ServiceProfiles },
    { "SystemProfileSecurity", func_SystemProfileSecurity },
    { 0, 0 }
};
