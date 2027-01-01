#define STANDALONE
#include <apitest.h>

extern void func_ConvertToEmfPlus(void);
extern void func_EmfPlusPens(void);
extern void func_EmfPlusPlayback(void);
extern void func_EmfPlusRecords(void);
extern void func_FillSmoothing(void);
extern void func_ImageDecode(void);
extern void func_ImageSizes(void);
extern void func_NestedMetafile(void);
extern void func_PixelOffset(void);
extern void func_ScaledImageEdge(void);

const struct test winetest_testlist[] =
{
    { "ConvertToEmfPlus", func_ConvertToEmfPlus },
    { "EmfPlusPens", func_EmfPlusPens },
    { "EmfPlusPlayback", func_EmfPlusPlayback },
    { "EmfPlusRecords", func_EmfPlusRecords },
    { "FillSmoothing", func_FillSmoothing },
    { "ImageDecode", func_ImageDecode },
    { "ImageSizes", func_ImageSizes },
    { "NestedMetafile", func_NestedMetafile },
    { "PixelOffset", func_PixelOffset },
    { "ScaledImageEdge", func_ScaledImageEdge },
    { 0, 0 }
};
