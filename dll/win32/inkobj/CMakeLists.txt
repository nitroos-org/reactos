
spec2def(inkobj.dll inkobj.spec)
add_idl_headers(inkobj_idlheader inkobj_classes.idl)

list(APPEND SOURCE
    ink.cpp
    inkobj.cpp
    objects.cpp
    renderer.cpp)

add_library(inkobj MODULE
    ${SOURCE}
    guid.c
    inkobj.rc
    ${CMAKE_CURRENT_BINARY_DIR}/inkobj_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/inkobj.def)

add_dependencies(inkobj inkobj_idlheader)
set_module_type(inkobj win32dll)
add_idl_reg_scripts(inkobj registry inkobj_classes.idl)
target_link_libraries(inkobj cpprt uuid wine wine_dll_register)
add_importlibs(inkobj ole32 oleaut32 msimg32 gdi32 user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET inkobj DESTINATION reactos/system32 FOR all)
