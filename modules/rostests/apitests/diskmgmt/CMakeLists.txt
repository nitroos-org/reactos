
include_directories(${REACTOS_SOURCE_DIR}/base/applications/mscutils/diskmgmt)

list(APPEND SOURCE
    DiskModel.c
    DiskLayout.c
    DiskOps.c
    DiskView.c)

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

add_executable(diskmgmt_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE})

target_link_libraries(diskmgmt_apitest diskmgmt_ui diskmgmt_core wine ${PSEH_LIB})
set_module_type(diskmgmt_apitest win32cui)
add_importlibs(diskmgmt_apitest user32 gdi32 comctl32 shell32 shlwapi ole32 advapi32 netapi32 rpcrt4 msvcrt kernel32)
add_rostests_file(TARGET diskmgmt_apitest)
