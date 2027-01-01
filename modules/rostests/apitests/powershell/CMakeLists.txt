
add_executable(powershell_apitest launcher.c testlist.c)
target_link_libraries(powershell_apitest wine ${PSEH_LIB})
set_module_type(powershell_apitest win32cui)
add_importlibs(powershell_apitest advapi32 msvcrt kernel32)
add_rostests_file(TARGET powershell_apitest)

add_executable(powershell_standin standin.c)
set_module_type(powershell_standin win32cui UNICODE)
add_importlibs(powershell_standin msvcrt kernel32)
add_rostests_file(TARGET powershell_standin SUBDIR testdata)
add_dependencies(powershell_apitest powershell_standin)
