
add_executable(cfgmgr32_apitest SwDevice.c testlist.c)
target_link_libraries(cfgmgr32_apitest wine)
set_module_type(cfgmgr32_apitest win32cui)
add_importlibs(cfgmgr32_apitest msvcrt kernel32 ntdll)
add_rostests_file(TARGET cfgmgr32_apitest)
