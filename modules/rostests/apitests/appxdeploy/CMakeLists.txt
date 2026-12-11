
list(APPEND SOURCE
    AppxDeploy.c
    AppxWriter.c
    testlist.c)

add_executable(appxdeploy_apitest ${SOURCE})
set_module_type(appxdeploy_apitest win32cui)
target_link_libraries(appxdeploy_apitest appxuser appxdeploy appxcore appxpkg zlib uuid ${PSEH_LIB})
add_importlibs(appxdeploy_apitest advapi32 netapi32 rpcrt4 ole32 oleaut32 shell32 msvcrt kernel32 ntdll)
add_dependencies(appxdeploy_apitest appxcore)
add_rostests_file(TARGET appxdeploy_apitest)

# a real service image for the package-service row (D5): the tests copy it into a test package as app.exe
add_executable(appxdeploy_svctest svctest.c)
set_module_type(appxdeploy_svctest win32cui UNICODE)
add_importlibs(appxdeploy_svctest advapi32 msvcrt kernel32)
add_rostests_file(TARGET appxdeploy_svctest)
