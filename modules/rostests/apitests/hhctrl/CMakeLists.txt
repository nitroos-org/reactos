
add_definitions(-D_DLL -D__USE_CRTIMP)
add_executable(hhctrl_apitest LongPaths.c testlist.c)
target_link_libraries(hhctrl_apitest wine uuid)
set_module_type(hhctrl_apitest win32cui)
add_importlibs(hhctrl_apitest user32 ole32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET hhctrl_apitest)
