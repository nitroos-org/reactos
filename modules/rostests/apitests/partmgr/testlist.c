#define STANDALONE
#include <apitest.h>

extern void func_GptVolumes(void);
extern void func_ExtendVolume(void);
extern void func_GrowPartition(void);
extern void func_MbrIfsAtZero(void);
extern void func_MbrLayoutReadBack(void);
extern void func_PartitionBounds(void);
extern void func_StorDeviceNumber(void);
extern void func_SetLayoutFailure(void);
extern void func_SuperFloppyRefusal(void);
extern void func_VolumeOffline(void);

const struct test winetest_testlist[] =
{
    { "GptVolumes", func_GptVolumes },
    { "ExtendVolume", func_ExtendVolume },
    { "GrowPartition", func_GrowPartition },
    { "MbrIfsAtZero", func_MbrIfsAtZero },
    { "MbrLayoutReadBack", func_MbrLayoutReadBack },
    { "PartitionBounds", func_PartitionBounds },
    { "StorDeviceNumber", func_StorDeviceNumber },
    { "SetLayoutFailure", func_SetLayoutFailure },
    { "SuperFloppyRefusal", func_SuperFloppyRefusal },
    { "VolumeOffline", func_VolumeOffline },
    { 0, 0 }
};
