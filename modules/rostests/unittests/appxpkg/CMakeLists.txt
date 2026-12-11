include_directories(${REACTOS_SOURCE_DIR}/modules/rostests/apitests/include)

add_executable(appxpkg_unittest
    appxpkg.c
    container.c
    fsnames.c
    fuzz.c
    testlist.c)

set_module_type(appxpkg_unittest win32cui)
target_link_libraries(appxpkg_unittest appxpkg zlib)
add_importlibs(appxpkg_unittest advapi32 psapi msvcrt kernel32 ntdll)
add_rostests_file(TARGET appxpkg_unittest)
