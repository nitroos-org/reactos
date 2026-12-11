
list(APPEND SOURCE
    AppxRecords.c
    AppxWorker.c
    pkgbuild.c
    testlist.c)

add_executable(appxsvc_apitest ${SOURCE})
set_module_type(appxsvc_apitest win32cui)
target_link_libraries(appxsvc_apitest appxhost appxpkg zlib)
add_importlibs(appxsvc_apitest advapi32 msvcrt kernel32 ntdll)
add_dependencies(appxsvc_apitest appxwork appxsvc_badworker)
add_rostests_file(TARGET appxsvc_apitest)

# a worker that misbehaves, for the tests
add_executable(appxsvc_badworker badworker.c)
set_module_type(appxsvc_badworker win32cui)
add_importlibs(appxsvc_badworker msvcrt kernel32)
add_rostests_file(TARGET appxsvc_badworker)
