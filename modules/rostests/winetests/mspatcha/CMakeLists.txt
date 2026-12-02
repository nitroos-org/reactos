
add_definitions(-DUSE_WINE_TODOS)

list(APPEND SOURCE
    apply_patch.c
    testlist.c)

add_executable(mspatcha_winetest ${SOURCE} mspatcha.rc)
set_module_type(mspatcha_winetest win32cui)
add_importlibs(mspatcha_winetest msvcrt kernel32)
add_rostests_file(TARGET mspatcha_winetest)
