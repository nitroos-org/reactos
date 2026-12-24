
#define STANDALONE
#include <apitest.h>

extern void func_CloseThemeData(void);
extern void func_CompositedWindowClass(void);
extern void func_DrawThemeParentBackground(void);
extern void func_DrawThemeParentBackgroundEx(void);
extern void func_DrawThemeTextEx(void);
extern void func_GetThemeParseErrorInfo(void);
extern void func_IsCompositionActive(void);
extern void func_NcDestroy(void);
extern void func_NonClientPaint(void);
extern void func_OpenThemeDataEx(void);
extern void func_Ordinals(void);
extern void func_PanningFeedback(void);
extern void func_SetThemeAppProperties(void);
extern void func_SetWindowTheme(void);
extern void func_ThemeChildProcess(void);
extern void func_ThemeRegion(void);
extern void func_VisualStyles(void);

const struct test winetest_testlist[] =
{
    { "CloseThemeData", func_CloseThemeData },
    { "CompositedWindowClass", func_CompositedWindowClass },
    { "DrawThemeParentBackground", func_DrawThemeParentBackground },
    { "DrawThemeParentBackgroundEx", func_DrawThemeParentBackgroundEx },
    { "DrawThemeTextEx", func_DrawThemeTextEx },
    { "GetThemeParseErrorInfo", func_GetThemeParseErrorInfo },
    { "IsCompositionActive", func_IsCompositionActive },
    { "NcDestroy", func_NcDestroy },
    { "NonClientPaint", func_NonClientPaint },
    { "OpenThemeDataEx", func_OpenThemeDataEx },
    { "Ordinals", func_Ordinals },
    { "PanningFeedback", func_PanningFeedback },
    { "SetWindowTheme", func_SetWindowTheme },
    { "SetThemeAppProperties", func_SetThemeAppProperties },
    { "ThemeChildProcess", func_ThemeChildProcess },
    { "ThemeRegion", func_ThemeRegion },
    { "VisualStyles", func_VisualStyles },
    { 0, 0 }
};
