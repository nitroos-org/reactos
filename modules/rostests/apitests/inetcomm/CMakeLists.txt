
list(APPEND SOURCE
    MimeMalformed.c
    MimeWellFormed.c
    testlist.c)

add_executable(inetcomm_apitest ${SOURCE})
set_module_type(inetcomm_apitest win32cui)
target_link_libraries(inetcomm_apitest uuid)
add_importlibs(inetcomm_apitest inetcomm ole32 msvcrt kernel32)
add_rostests_file(TARGET inetcomm_apitest)
