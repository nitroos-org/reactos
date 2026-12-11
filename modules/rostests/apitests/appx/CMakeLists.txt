
list(APPEND SOURCE
    appxbuild.c
    appxlib.c
    appxtests.c
    testlist.c)

add_executable(appx_apitest ${SOURCE})
target_link_libraries(appx_apitest wine uuid)
set_module_type(appx_apitest win32cui)
add_importlibs(appx_apitest ole32 advapi32 crypt32 netapi32 userenv msvcrt kernel32 ntdll)
add_rostests_file(TARGET appx_apitest)
