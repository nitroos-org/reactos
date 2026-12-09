
spec2def(appxsip.dll appxsip.spec)

list(APPEND SOURCE
    main.c
    ${CMAKE_CURRENT_BINARY_DIR}/appxsip.def)

add_library(appxsip MODULE ${SOURCE})
set_module_type(appxsip win32dll)
target_link_libraries(appxsip appxpkg wine zlib)
add_importlibs(appxsip crypt32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET appxsip DESTINATION reactos/system32 FOR all)
