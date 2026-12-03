add_definitions(-DUSE_WINE_TODOS -D__WINESRC__)

list(APPEND SOURCE
    web.c
    testlist.c)

add_executable(windows.web_winetest ${SOURCE})
set_module_type(windows.web_winetest win32cui)
add_importlibs(windows.web_winetest combase msvcrt kernel32)
add_rostests_file(TARGET windows.web_winetest)
