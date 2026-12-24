
spec2def(msdelta.dll msdelta.spec)

add_library(msdelta MODULE
    version.rc
    ${CMAKE_CURRENT_BINARY_DIR}/msdelta_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/msdelta.def)

set_module_type(msdelta win32dll ENTRYPOINT 0)
target_link_libraries(msdelta wine)
add_importlibs(msdelta msvcrt kernel32 ntdll)
add_cd_file(TARGET msdelta DESTINATION reactos/system32 FOR all)
