
remove_definitions(-D_WIN32_WINNT=0x502)
add_definitions(-D_WIN32_WINNT=0x600)

spec2def(oledb32.dll oledb32.spec)

list(APPEND SOURCE
    convert.c
    datainit.c
    dslocator.c
    errorinfo.c
    main.c
    rowpos.c)

add_library(oledb32 MODULE
    ${SOURCE}
    oledb32.rc
    version.rc
    ${CMAKE_CURRENT_BINARY_DIR}/oledb32_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/oledb32.def)

set_module_type(oledb32 win32dll)
add_idl_reg_scripts(oledb32 registry oledb32_classes.idl)
add_idl_reg_scripts(oledb32 regtypelib oledb32_typelib.idl)
target_link_libraries(oledb32 uuid wine wine_dll_canunload wine_dll_register oldnames)
add_importlibs(oledb32 oleaut32 ole32 comctl32 user32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET oledb32 DESTINATION reactos/system32 FOR all)
set_wine_module_FIXME(oledb32) # CORE-5743: No ARRAY_SIZE and CONST_VTABLE
