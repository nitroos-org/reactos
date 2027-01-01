
list(APPEND SOURCE
    ConvertToEmfPlus.c
    EmfPlusPens.c
    EmfPlusPlayback.c
    EmfPlusRecords.c
    FillSmoothing.c
    ImageDecode.c
    ImageSizes.c
    NestedMetafile.c
    PixelOffset.c
    ScaledImageEdge.c
    testlist.c)

add_executable(gdiplus_apitest ${SOURCE})
target_link_libraries(gdiplus_apitest wine uuid ${PSEH_LIB})
set_module_type(gdiplus_apitest win32cui)
add_importlibs(gdiplus_apitest gdiplus windowscodecs ole32 user32 gdi32 msvcrt kernel32)
add_rostests_file(TARGET gdiplus_apitest)
