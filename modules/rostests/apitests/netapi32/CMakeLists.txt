
list(APPEND SOURCE
    DavPaths.c
    DsRoleGetPrimaryDomainInformation.c
    NetApiLeak.c
    NetDisplay.c
    NetDisplayCollation.c
    NetEnum.c
    NetGetAadJoinInformation.c
    NetJoinDomainWorkgroup.c
    NetLocalGroup.c
    NetLocalGroupServiceMember.c
    NetLocalGroupUnknownMember.c
    NetScheduleJob.c
    NetServerGetInfo.c
    NetShare.c
    NetUserFlags.c
    NetUserPassword.c
    NetWkstaReadAccess.c
    NetWkstaSetInfoAccess.c
    NetWkstaUserGetInfo.c
    SamAccessCheck.c
    testlist.c)

add_executable(netapi32_apitest ${SOURCE})
target_link_libraries(netapi32_apitest wine ${PSEH_LIB})
set_module_type(netapi32_apitest win32cui)
add_importlibs(netapi32_apitest netapi32 advapi32 secur32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET netapi32_apitest)
