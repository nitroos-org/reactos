
spec2def(virtdisk.dll virtdisk.spec ADD_IMPORTLIB)

include_directories(${REACTOS_SOURCE_DIR}/drivers/storage/vcdrom)

add_library(virtdisk MODULE
    virtdisk.c
    virtdisk.rc
    ${CMAKE_CURRENT_BINARY_DIR}/virtdisk.def)

set_module_type(virtdisk win32dll UNICODE)
add_importlibs(virtdisk advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET virtdisk DESTINATION reactos/system32 FOR all)
