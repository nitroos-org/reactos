
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers)

list(APPEND SOURCE
    Limits.c
    Protocol.c
    MalformedInput.c
    Stress.c
    utils.c)

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

add_executable(condrv_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE})

add_pch(condrv_apitest precomp.h "${PCH_SKIP_SOURCE}")
target_link_libraries(condrv_apitest wine ${PSEH_LIB})
set_module_type(condrv_apitest win32cui)
add_importlibs(condrv_apitest advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET condrv_apitest)
