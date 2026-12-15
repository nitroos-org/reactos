
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/appxsvc.idl)

list(APPEND SOURCE
    AppxCaller.c
    AppxEndpoint.c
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
target_link_libraries(appxsvc_apitest appxcore appxhost appxpkg uuid zlib ${PSEH_LIB})
add_importlibs(appxsvc_apitest crypt32 netapi32 advapi32 rpcrt4 ole32 oleaut32 shell32 user32 virtdisk msvcrt kernel32 ntdll)
add_dependencies(appxsvc_apitest appxwork appxsvc appxsvc_badworker appxsvc_lyingworker)
add_rostests_file(TARGET appxsvc_apitest)

# the package worker built to lie about the manifest it read (row AppxLyingWorker): never installed, the test swaps it in for appxwork.exe
add_executable(appxsvc_lyingworker
    ${REACTOS_SOURCE_DIR}/base/services/appxsvc/worker/main.c
    ${REACTOS_SOURCE_DIR}/base/services/appxsvc/worker/worker.c
    ${REACTOS_SOURCE_DIR}/base/services/appxsvc/worker/hasher.c)
target_compile_definitions(appxsvc_lyingworker PRIVATE APPXWORK_LIE=1)
set_module_type(appxsvc_lyingworker win32cui)
target_link_libraries(appxsvc_lyingworker appxpkg_nohash symcrypt zlib)
add_importlibs(appxsvc_lyingworker msvcrt kernel32 ntdll)
add_rostests_file(TARGET appxsvc_lyingworker)

# a worker that misbehaves, for the tests
add_executable(appxsvc_badworker badworker.c)
set_module_type(appxsvc_badworker win32cui)
add_importlibs(appxsvc_badworker msvcrt kernel32)
add_rostests_file(TARGET appxsvc_badworker)
