
spec2def(unidrvui.dll unidrvui.spec)

list(APPEND SOURCE
    unidrvui.c
    ${CMAKE_CURRENT_BINARY_DIR}/unidrvui.def)

add_library(unidrvui MODULE ${SOURCE} unidrvui.rc)
set_module_type(unidrvui win32dll UNICODE)
add_importlibs(unidrvui winspool msvcrt kernel32 ntdll)

# winspool loads the configuration library from the driver directory of its own environment
if(ARCH STREQUAL "amd64")
    add_cd_file(TARGET unidrvui DESTINATION reactos/system32/spool/drivers/x64/3 FOR all)
else()
    add_cd_file(TARGET unidrvui DESTINATION reactos/system32/spool/drivers/w32x86/3 FOR all)
endif()
