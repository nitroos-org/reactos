
list(APPEND SOURCE
    RtfMalformed.c
    RtfWellFormed.c
    testlist.c)

add_executable(riched20_apitest ${SOURCE})
set_module_type(riched20_apitest win32cui)
target_link_libraries(riched20_apitest uuid)
add_importlibs(riched20_apitest ole32 user32 gdi32 msvcrt kernel32)
add_rostests_file(TARGET riched20_apitest)
