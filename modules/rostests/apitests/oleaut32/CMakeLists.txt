
add_executable(oleaut32_apitest SafeArraySize.c testlist.c)
set_module_type(oleaut32_apitest win32cui)
add_importlibs(oleaut32_apitest oleaut32 msvcrt kernel32)
add_rostests_file(TARGET oleaut32_apitest)
