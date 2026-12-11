
spec2def(user32_ghook.dll ghook.spec)
add_library(user32_ghook MODULE
    ghook.c
    ${CMAKE_CURRENT_BINARY_DIR}/user32_ghook_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/user32_ghook.def)
set_module_type(user32_ghook win32dll)
add_importlibs(user32_ghook user32 msvcrt kernel32)
add_rostests_file(TARGET user32_ghook)

# The same procedures in a second DLL: a test tells the hooks of two programs apart by the DLL they came from
spec2def(user32_ghook2.dll ghook.spec)
add_library(user32_ghook2 MODULE
    ghook.c
    ${CMAKE_CURRENT_BINARY_DIR}/user32_ghook2_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/user32_ghook2.def)
set_module_type(user32_ghook2 win32dll)
add_importlibs(user32_ghook2 user32 msvcrt kernel32)
add_rostests_file(TARGET user32_ghook2)
