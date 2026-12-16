# The client side of the WLAN service's interface, for the raw calls of WlanSvcCloseHandle
include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl
    ${CMAKE_CURRENT_BINARY_DIR})
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/wlansvc.idl)

add_executable(wlanapi_apitest
    WlanSvcCloseHandle.c
    WlanSvcHandleLimit.c
    WlanSvcRaw.c
    WlanSvcUserLimit.c
    wlanapi.c
    testlist.c
    ${CMAKE_CURRENT_BINARY_DIR}/wlansvc_c.c)
target_link_libraries(wlanapi_apitest ${PSEH_LIB})
set_module_type(wlanapi_apitest win32cui)
add_importlibs(wlanapi_apitest wlanapi netapi32 advapi32 rpcrt4 msvcrt kernel32)
add_rostests_file(TARGET wlanapi_apitest)
