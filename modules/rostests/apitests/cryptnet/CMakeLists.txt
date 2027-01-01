
add_executable(cryptnet_apitest CrlDistPoint.c OcspResponse.c testpki.c testlist.c)
target_link_libraries(cryptnet_apitest wine ${PSEH_LIB})
set_module_type(cryptnet_apitest win32cui)
add_importlibs(cryptnet_apitest crypt32 bcrypt advapi32 ws2_32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET cryptnet_apitest)
