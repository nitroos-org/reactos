
spec2def(windows.security.enterprisedata.dll windows.security.enterprisedata.spec)

list(APPEND SOURCE
    main.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.security.enterprisedata_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.security.enterprisedata.def)

add_library(windows.security.enterprisedata MODULE ${SOURCE})
set_module_type(windows.security.enterprisedata win32dll UNICODE ENTRYPOINT DllMain 12)
target_link_libraries(windows.security.enterprisedata uuid wine)
add_importlibs(windows.security.enterprisedata combase ole32 msvcrt kernel32 ntdll)
add_dependencies(windows.security.enterprisedata psdk)
add_cd_file(TARGET windows.security.enterprisedata DESTINATION reactos/system32 FOR all)
