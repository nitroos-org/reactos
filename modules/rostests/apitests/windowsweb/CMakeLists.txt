list(APPEND SOURCE
    windowsweb.c
    http.c
    http_review.c
    http_rows_review.c
    testlist.c)

add_executable(windowsweb_apitest ${SOURCE})
target_link_libraries(windowsweb_apitest wine uuid)
set_module_type(windowsweb_apitest win32cui)
add_importlibs(windowsweb_apitest combase ws2_32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET windowsweb_apitest)
