
add_executable(ks_apitest ks.c testlist.c precomp.h)
set_module_type(ks_apitest win32cui)
target_link_libraries(ks_apitest wine ${PSEH_LIB})
add_importlibs(ks_apitest setupapi advapi32 msvcrt kernel32 ntdll)
add_pch(ks_apitest precomp.h testlist.c)
add_rostests_file(TARGET ks_apitest)
