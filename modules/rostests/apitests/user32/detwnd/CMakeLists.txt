
spec2def(user32_detwnd.dll detwnd.spec)
add_library(user32_detwnd MODULE
    detwnd.c
    ${CMAKE_CURRENT_BINARY_DIR}/user32_detwnd_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/user32_detwnd.def)
set_module_type(user32_detwnd win32dll)
add_importlibs(user32_detwnd user32 msvcrt kernel32)
add_rostests_file(TARGET user32_detwnd)
