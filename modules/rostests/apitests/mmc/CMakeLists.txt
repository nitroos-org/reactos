
add_definitions(-DWINETEST_USE_DBGSTR_LONGLONG)

list(APPEND SOURCE
    MmcHeader.c
    MmcHeaderCpp.cpp)

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

add_executable(mmc_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE})

target_link_libraries(mmc_apitest mmc_uuids uuid wine cpprt)
set_module_type(mmc_apitest win32cui)
add_importlibs(mmc_apitest ole32 oleaut32 advapi32 user32 msvcrt kernel32)
add_dependencies(mmc_apitest psdk)
add_rostests_file(TARGET mmc_apitest)
