
list(APPEND SOURCE
    InkObjects.c
    InkRenderer.c
    testlist.c)

add_executable(inkobj_apitest ${SOURCE} guid.c)
set_module_type(inkobj_apitest win32cui)
target_link_libraries(inkobj_apitest uuid)
add_importlibs(inkobj_apitest oleaut32 ole32 gdi32 user32 msvcrt kernel32)
add_rostests_file(TARGET inkobj_apitest)
