
include_directories(${REACTOS_SOURCE_DIR}/base/applications/mscutils/diskmgmt
                    ${REACTOS_SOURCE_DIR}/base/applications/mscutils/diskmgmt/snapin)

list(APPEND SOURCE
    DmSnapin.cpp)

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

add_executable(dmsnapin_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE})

target_link_libraries(dmsnapin_apitest mmc_uuids uuid wine cpprt)
set_module_type(dmsnapin_apitest win32cui)
add_importlibs(dmsnapin_apitest user32 gdi32 ole32 oleaut32 advapi32 msvcrt kernel32)
add_dependencies(dmsnapin_apitest psdk dmsnapin)
add_rostests_file(TARGET dmsnapin_apitest)
