
list(APPEND SOURCE
    AppxDeploy.c
    AppxWriter.c
    testlist.c)

add_executable(appxdeploy_apitest ${SOURCE})
set_module_type(appxdeploy_apitest win32cui)
target_link_libraries(appxdeploy_apitest appxdeploy appxcore appxpkg zlib uuid ${PSEH_LIB})
add_importlibs(appxdeploy_apitest advapi32 rpcrt4 ole32 oleaut32 shell32 msvcrt kernel32 ntdll)
add_dependencies(appxdeploy_apitest appxcore)
add_rostests_file(TARGET appxdeploy_apitest)
