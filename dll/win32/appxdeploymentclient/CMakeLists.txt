
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/appxsvc.idl)

spec2def(appxdeploymentclient.dll appxdeploymentclient.spec)

list(APPEND SOURCE
    main.c
    appservice.c
    deploy.c
    ${CMAKE_CURRENT_BINARY_DIR}/appxsvc_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/appxdeploymentclient_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/appxdeploymentclient.def)

add_library(appxdeploymentclient MODULE ${SOURCE})
set_module_type(appxdeploymentclient win32dll UNICODE ENTRYPOINT DllMain 12)
target_link_libraries(appxdeploymentclient uuid wine appxuser ${PSEH_LIB})
add_importlibs(appxdeploymentclient combase ole32 oleaut32 rpcrt4 advapi32 shell32 crypt32 msvcrt kernel32 ntdll)
add_dependencies(appxdeploymentclient psdk)
add_cd_file(TARGET appxdeploymentclient DESTINATION reactos/system32 FOR all)
