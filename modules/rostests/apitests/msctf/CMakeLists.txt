
add_executable(msctf_apitest ActiveLanguageProfileSink.c testlist.c)
target_link_libraries(msctf_apitest uuid)
set_module_type(msctf_apitest win32cui)
add_importlibs(msctf_apitest ole32 msvcrt kernel32)
add_rostests_file(TARGET msctf_apitest)
