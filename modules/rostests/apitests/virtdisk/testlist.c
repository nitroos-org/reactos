
#define STANDALONE
#include <apitest.h>

extern void func_DriverAccess(void);
extern void func_OpenValidation(void);
extern void func_DamagedIso(void);
extern void func_AttachDetach(void);
extern void func_MountCycles(void);
extern void func_ShellEject(void);
extern void func_DriveRemoval(void);
extern void func_UdfRemoval(void);
extern void func_UdfRemount(void);
extern void func_DriveSecurity(void);

const struct test winetest_testlist[] =
{
    { "DriverAccess", func_DriverAccess },
    { "OpenValidation", func_OpenValidation },
    { "DamagedIso", func_DamagedIso },
    { "AttachDetach", func_AttachDetach },
    { "MountCycles", func_MountCycles },
    { "ShellEject", func_ShellEject },
    { "DriveRemoval", func_DriveRemoval },
    { "UdfRemoval", func_UdfRemoval },
    { "UdfRemount", func_UdfRemount },
    { "DriveSecurity", func_DriveSecurity },
    { 0, 0 }
};
