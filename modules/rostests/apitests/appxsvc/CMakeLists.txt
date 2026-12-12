
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/appxsvc.idl)

list(APPEND SOURCE
    AppxCaller.c
    AppxQueue.c
    AppxRecords.c
    AppxService.c
    AppxStage.c
    AppxStore.c
    AppxWorker.c
    pkgbuild.c
    testlist.c
    ${CMAKE_CURRENT_BINARY_DIR}/appxsvc_c.c)

add_executable(appxsvc_apitest ${SOURCE})
set_module_type(appxsvc_apitest win32cui)
target_link_libraries(appxsvc_apitest appxcore appxhost appxpkg zlib ${PSEH_LIB})
add_importlibs(appxsvc_apitest crypt32 netapi32 advapi32 rpcrt4 ole32 oleaut32 virtdisk msvcrt kernel32 ntdll)
add_dependencies(appxsvc_apitest appxwork appxsvc appxsvc_badworker)
add_rostests_file(TARGET appxsvc_apitest)

# a worker that misbehaves, for the tests
add_executable(appxsvc_badworker badworker.c)
set_module_type(appxsvc_badworker win32cui)
add_importlibs(appxsvc_badworker msvcrt kernel32)
add_rostests_file(TARGET appxsvc_badworker)
