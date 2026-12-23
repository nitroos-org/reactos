
list(APPEND SOURCE
    CloseThemeData.c
    CompositedWindowClass.c
    DrawThemeParentBackground.c
    DrawThemeParentBackgroundEx.c
    DrawThemeTextEx.c
    GetThemeParseErrorInfo.c
    IsCompositionActive.c
    NcDestroy.c
    NonClientPaint.c
    OpenThemeDataEx.c
    Ordinals.c
    PanningFeedback.c
    SetWindowTheme.c
    SetThemeAppProperties.c
    ThemeChildProcess.c
    ThemeRegion.c
    VisualStyles.c
    ../include/msgtrace.c
    testlist.c)

add_executable(uxtheme_apitest ${SOURCE})
target_link_libraries(uxtheme_apitest wine ${PSEH_LIB})
set_module_type(uxtheme_apitest win32cui)
add_importlibs(uxtheme_apitest uxtheme comctl32 user32 gdi32 shlwapi msvcrt kernel32)
add_rostests_file(TARGET uxtheme_apitest)
