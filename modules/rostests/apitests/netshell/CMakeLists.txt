
add_executable(netshell_apitest ConnectionAttributes.c ConnectionItems.c NcIsValidConnectionName.c testlist.c)
target_link_libraries(netshell_apitest uuid)
set_module_type(netshell_apitest win32cui)
add_importlibs(netshell_apitest shell32 shlwapi ole32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET netshell_apitest)
