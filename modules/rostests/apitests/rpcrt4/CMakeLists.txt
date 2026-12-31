
include_directories(${CMAKE_CURRENT_BINARY_DIR})
set(OLD_IDL_FLAGS ${IDL_FLAGS})
set(IDL_FLAGS ${IDL_FLAGS} -Oif --prefix-client=)
# the client side of the endpoint map, for the requests of EpmNoObject
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/wine/epm.idl)
add_rpc_files(client interface_access.idl)
add_rpc_files(client ntlm_auth.idl)
add_rpc_files(client primitive_handle.idl)
add_rpc_files(client reply_counts.idl)
set(IDL_FLAGS ${OLD_IDL_FLAGS})
set(IDL_FLAGS ${IDL_FLAGS} --prefix-client= --prefix-server=s_)
add_rpc_files(client generic_handle.idl)
add_rpc_files(server generic_handle.idl)
add_rpc_files(client appcontainer_client.idl)
add_rpc_files(server appcontainer_client.idl)
add_rpc_files(client call_attributes.idl)
add_rpc_files(server call_attributes.idl)
add_rpc_files(client corr_check.idl)
add_rpc_files(server corr_check.idl)
add_rpc_files(client full_pointer_ids.idl)
add_rpc_files(server full_pointer_ids.idl)
set(IDL_FLAGS ${OLD_IDL_FLAGS})

list(APPEND SOURCE
    AppContainerClient.c
    appcontainer_client_srv.c
    autolisten.c
    BindAgreement.c
    BindingCopy.c
    BindServerBounds.c
    CallAttributes.c
    call_attributes_srv.c
    ClientFragmentSize.c
    conn_reuse.c
    AnsiBindingNoEndpoint.c
    corr_check_srv.c
    CorrelationCheck.c
    CredentialsNoMemory.c
    EpmNoObject.c
    EpmRegistrant.c
    EpmRegistrantEnds.c
    ExplicitCredentials.c
    FirstConnectBusy.c
    FragmentHeaders.c
    full_pointer_ids_srv.c
    FullPointerIds.c
    generic_handle.c
    generic_handle_srv.c
    GetBufferFailure.c
    IdentifyLevelClient.c
    ImpersonateClientGone.c
    HttpCredentialsBinding.c
    ImpersonateClientLevel.c
    ImpersonateClientPipe.c
    InqAuthInfoRows.c
    interface_access.c
    negotiate_auth.c
    ntlm_auth.c
    PacketProtection.c
    PartialBinding.c
    PduAuthLenBounds.c
    primitive_handle.c
    FirstPipeInstance.c
    RefusedPipeClient.c
    ReplyCounts.c
    RestrictedServerPipe.c
    SendReceiveFailure.c
    SetAuthInfoRows.c
    RpcHttpShortRead.c
    BindAckBounds.c
    TcpBindWire.c
    TcpNoAuth.c
    TowerEndpointLength.c
    ${CMAKE_CURRENT_BINARY_DIR}/appcontainer_client_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/appcontainer_client_s.c
    ${CMAKE_CURRENT_BINARY_DIR}/call_attributes_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/call_attributes_s.c
    ${CMAKE_CURRENT_BINARY_DIR}/corr_check_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/corr_check_s.c
    ${CMAKE_CURRENT_BINARY_DIR}/full_pointer_ids_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/full_pointer_ids_s.c
    ${CMAKE_CURRENT_BINARY_DIR}/generic_handle_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/generic_handle_s.c
    ${CMAKE_CURRENT_BINARY_DIR}/epm_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/interface_access_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/ntlm_auth_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/primitive_handle_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/reply_counts_c.c)

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

add_executable(rpcrt4_apitest
    ${SOURCE}
    testlist.c)

set_module_type(rpcrt4_apitest win32cui)
target_link_libraries(rpcrt4_apitest ${PSEH_LIB})
target_link_libraries(rpcrt4_apitest ${PSEH_LIB})
add_importlibs(rpcrt4_apitest rpcrt4 psapi ws2_32 advapi32 netapi32 secur32 userenv msvcrt kernel32 ntdll)
add_rostests_file(TARGET rpcrt4_apitest)
