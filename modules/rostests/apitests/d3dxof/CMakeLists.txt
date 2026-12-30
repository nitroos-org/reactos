
add_definitions(-D_DLL -D__USE_CRTIMP)
add_executable(d3dxof_apitest ModelFile.c MsZip.c testlist.c)
target_link_libraries(d3dxof_apitest wine dxguid uuid)
set_module_type(d3dxof_apitest win32cui)
add_importlibs(d3dxof_apitest msvcrt kernel32 ntdll)
add_rostests_file(TARGET d3dxof_apitest)
