
list(APPEND SOURCE
    AppxWriter.c
    testlist.c)

add_executable(appxdeploy_apitest ${SOURCE})
set_module_type(appxdeploy_apitest win32cui)
target_link_libraries(appxdeploy_apitest appxdeploy appxpkg zlib ${PSEH_LIB})
add_importlibs(appxdeploy_apitest advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET appxdeploy_apitest)
