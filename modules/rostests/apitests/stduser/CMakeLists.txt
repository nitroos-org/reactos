
add_executable(stduser_test stduser_test.c)
set_module_type(stduser_test win32cui)
add_importlibs(stduser_test shell32 advapi32 user32 msvcrt kernel32)
add_rostests_file(TARGET stduser_test)
