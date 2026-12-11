remove_definitions(-D_WIN32_WINNT=0x502)
add_definitions(-D_WIN32_WINNT=0x601 -D__WINESRC__)

spec2def(windows.web.dll windows.web.spec)

list(APPEND SOURCE
    main.c
    http_async.c
    http_buffer.c
    http_client.c
    http_headers.c
    http_msgs.c
    http_req.c
    json_array.c
    json_error.c
    json_object.c
    json_value.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.web_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.web.def)

add_library(windows.web MODULE ${SOURCE})
set_module_type(windows.web win32dll UNICODE ENTRYPOINT 0)
target_link_libraries(windows.web uuid wine zlib)
add_importlibs(windows.web combase winhttp msvcrt kernel32 ntdll)
add_dependencies(windows.web psdk)
add_cd_file(TARGET windows.web DESTINATION reactos/system32 FOR all)
