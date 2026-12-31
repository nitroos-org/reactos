
# The client side of rpcss's irpcss interface, for the raw calls of RpcssRevoke
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/wine ${CMAKE_CURRENT_BINARY_DIR})
add_rpc_files(client ${REACTOS_SOURCE_DIR}/dll/win32/combase/irpcss.idl)
# irpcss.idl includes these: the generated client stub is stale unless it depends on them too
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/irpcss_c.c ${CMAKE_CURRENT_BINARY_DIR}/irpcss_c.h
    APPEND
    DEPENDS ${REACTOS_SOURCE_DIR}/sdk/include/wine/irot.idl ${REACTOS_SOURCE_DIR}/sdk/include/wine/irpcss.idl)
# The client side of the DCOM launcher's service start, for DcomLaunch*
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/dcomlaunch.idl)

list(APPEND SOURCE
    ActivationFilter.c
    ApartmentEndpoint.c
    ApartmentWindowCalls.c
    ComAccessDescriptor.c
    DcomLaunchPermission.c
    InprocLoadFailure.c
    LocalServerStartup.c
    RoFailFast.c
    RotPerUser.c
    RpcssRegisterNull.c
    RpcssRegisterObject.c
    RpcssRevoke.c
    StubMethodNumber.c
    StubReleaseInCall.c
    WireHandles.c
    ${CMAKE_CURRENT_BINARY_DIR}/irpcss_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/dcomlaunch_c.c
    testlist.c)

add_executable(combase_apitest ${SOURCE})
target_link_libraries(combase_apitest wine uuid ${PSEH_LIB})
set_module_type(combase_apitest win32cui)
add_importlibs(combase_apitest ole32 advapi32 netapi32 user32 gdi32 rpcrt4 msvcrt kernel32 ntdll)
add_rostests_file(TARGET combase_apitest)
