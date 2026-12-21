
add_executable(certutil_apitest addstore.c testlist.c)
target_link_libraries(certutil_apitest wine)
set_module_type(certutil_apitest win32cui)
add_importlibs(certutil_apitest crypt32 msvcrt kernel32)
add_rostests_file(TARGET certutil_apitest)
