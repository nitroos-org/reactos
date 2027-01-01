
#define STANDALONE
#include <apitest.h>

extern void func_BtrfsRequests(void);
extern void func_DriverAccess(void);
extern void func_OpenValidation(void);
extern void func_DamagedIso(void);
extern void func_FatBootSector(void);
extern void func_AttachDetach(void);
extern void func_MountCycles(void);
extern void func_ShellEject(void);
extern void func_ShellEjectOwner(void);
extern void func_ShellEjectOwnerSecond(void);
extern void func_DriveRemoval(void);
extern void func_UdfDescriptors(void);
extern void func_UdfRemoval(void);
extern void func_UdfVolumeLabel(void);
extern void func_UdfRemount(void);
extern void func_DriveSecurity(void);
extern void func_UdfRequests(void);
extern void func_DeviceChange(void);
extern void func_DeviceChangeStuckWindow(void);
extern void func_DvdKeyRequests(void);

const struct test winetest_testlist[] =
{
    { "BtrfsRequests", func_BtrfsRequests },
    { "DriverAccess", func_DriverAccess },
    { "OpenValidation", func_OpenValidation },
    { "DamagedIso", func_DamagedIso },
    { "FatBootSector", func_FatBootSector },
    { "AttachDetach", func_AttachDetach },
    { "MountCycles", func_MountCycles },
    { "ShellEject", func_ShellEject },
    { "ShellEjectOwner", func_ShellEjectOwner },
    { "ShellEjectOwnerSecond", func_ShellEjectOwnerSecond },
    { "DriveRemoval", func_DriveRemoval },
    { "UdfDescriptors", func_UdfDescriptors },
    { "UdfRemoval", func_UdfRemoval },
    { "UdfVolumeLabel", func_UdfVolumeLabel },
    { "UdfRemount", func_UdfRemount },
    { "DriveSecurity", func_DriveSecurity },
    { "UdfRequests", func_UdfRequests },
    { "DeviceChange", func_DeviceChange },
    { "DeviceChangeStuckWindow", func_DeviceChangeStuckWindow },
    { "DvdKeyRequests", func_DvdKeyRequests },
    { 0, 0 }
};
