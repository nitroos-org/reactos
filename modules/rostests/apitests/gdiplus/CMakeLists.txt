
list(APPEND SOURCE
    ConvertToEmfPlus.c
    EmfPlusPens.c
    EmfPlusPlayback.c
    EmfPlusRecords.c
    FillSmoothing.c
    NestedMetafile.c
    PixelOffset.c
    testlist.c)

add_executable(gdiplus_apitest ${SOURCE})
target_link_libraries(gdiplus_apitest wine)
set_module_type(gdiplus_apitest win32cui)
add_importlibs(gdiplus_apitest gdiplus user32 gdi32 msvcrt kernel32)
add_rostests_file(TARGET gdiplus_apitest)
