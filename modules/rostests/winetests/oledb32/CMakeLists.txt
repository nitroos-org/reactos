
add_definitions(-DUSE_WINE_TODOS)

list(APPEND SOURCE
    convert.c
    database.c
    limits.c
    marshal.c
    testlist.c)

add_executable(oledb32_winetest ${SOURCE})
set_module_type(oledb32_winetest win32cui)
target_link_libraries(oledb32_winetest uuid)
add_importlibs(oledb32_winetest oleaut32 ole32 user32 gdi32 advapi32 msvcrt kernel32)
add_rostests_file(TARGET oledb32_winetest)
