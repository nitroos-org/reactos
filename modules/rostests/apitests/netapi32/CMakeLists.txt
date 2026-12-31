
# The client side of the account database's interface, for the raw request of SamSetPasswordClass
include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl
    ${CMAKE_CURRENT_BINARY_DIR})
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/sam.idl)
set_source_files_properties(SamSetPasswordClassRpc.c ${CMAKE_CURRENT_BINARY_DIR}/sam_c.c PROPERTIES COMPILE_DEFINITIONS __WINESRC__)

# The client sides of the Server service's and the security authority's interfaces, for NetrShareAdd and
# LsarSetInformationTrustedDomain; SamrConnect5 uses the one of the account database
add_rpc_files(client
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/srvsvc.idl
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/lsa.idl)

list(APPEND SOURCE
    DavPaths.c
    DsRoleGetPrimaryDomainInformation.c
    LsarSetInformationTrustedDomain.c
    NetApiLeak.c
    NetCallsWithoutData.c
    NetDisplay.c
    NetDisplayCollation.c
    NetEnum.c
    NetlogonServiceStart.c
    NetGetAadJoinInformation.c
    NetJoinDomainWorkgroup.c
    NetWkstaSetInfoNull.c
    NetLocalGroup.c
    NetLocalGroupServiceMember.c
    NetLocalGroupUnknownMember.c
    NetScheduleJob.c
    NetServerGetInfo.c
    NetShare.c
    NetUserFlags.c
    NetUserPassword.c
    NetrShareAdd.c
    NetWkstaReadAccess.c
    NetWkstaSetInfoAccess.c
    NetWkstaUserGetInfo.c
    NetlogonStopped.c
    SamAccessCheck.c
    SamGetAliasMembership.c
    SamRequestChecks.c
    SamRequestRefusals.c
    SamLongNames.c
    SamrConnect5.c
    SamSetPasswordClass.c
    SamSetPasswordClassLeftover.c
    SamSetPasswordClassRpc.c
    SamStringBounds.c
    ${CMAKE_CURRENT_BINARY_DIR}/sam_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/srvsvc_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/lsa_c.c
    testlist.c)

add_executable(netapi32_apitest ${SOURCE})
target_link_libraries(netapi32_apitest wine ${PSEH_LIB})
set_module_type(netapi32_apitest win32cui)
add_importlibs(netapi32_apitest netapi32 advapi32 secur32 rpcrt4 msvcrt kernel32 ntdll)
add_rostests_file(TARGET netapi32_apitest)
