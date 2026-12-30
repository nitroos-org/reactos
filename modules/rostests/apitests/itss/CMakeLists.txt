
add_definitions(-D_DLL -D__USE_CRTIMP)
add_executable(itss_apitest ChmLengths.c UrlPaths.c testlist.c)
target_link_libraries(itss_apitest wine uuid)
set_module_type(itss_apitest win32cui)
add_importlibs(itss_apitest user32 ole32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET itss_apitest)
