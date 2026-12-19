
add_definitions(-DWINETEST_USE_DBGSTR_LONGLONG -D_ATL_NO_EXCEPTIONS)

add_subdirectory(testsnap)

list(APPEND SOURCE
    MmcHeader.c
    MmcHeaderCpp.cpp
    MmcLib.cpp
    fakeconsole.cpp
    fakeconsole.h
    tvec.h)

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

add_executable(mmc_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE})

target_link_libraries(mmc_apitest mmcsnapin atl_classes mmc_uuids uuid wine cpprt)
set_module_type(mmc_apitest win32cui)
add_importlibs(mmc_apitest atl ole32 oleaut32 advapi32 user32 gdi32 msvcrt kernel32)
add_dependencies(mmc_apitest psdk mmctestsnap)
add_rostests_file(TARGET mmc_apitest)
