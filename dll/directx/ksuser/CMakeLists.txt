
spec2def(ksuser.dll ksuser.spec ADD_IMPORTLIB)

include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs/sound)

add_library(ksuser MODULE
    ksuser.c
    ksuser.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ksuser.def)

set_module_type(ksuser win32dll)
add_importlibs(ksuser advapi32 msvcrt kernel32 ntdll)
add_dependencies(ksuser bugcodes)
add_cd_file(TARGET ksuser DESTINATION reactos/system32 FOR all)
