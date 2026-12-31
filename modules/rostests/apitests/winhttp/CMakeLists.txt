
add_executable(winhttp_apitest WinHttpConnectionHeader.c WinHttpOpen.c WinHttpRequest.c WinHttpCloseStress.c WinHttpNetconnReaders.c WinHttpCloseBlocked.c WinHttpRedirect.c WinHttpCookies.c testlist.c)
target_link_libraries(winhttp_apitest wine uuid)
set_module_type(winhttp_apitest win32cui)
#add_delay_importlibs(winhttp_apitest winhttp)
add_importlibs(winhttp_apitest winhttp ws2_32 ole32 oleaut32 user32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET winhttp_apitest)

# the function WinHTTP judges a certificate chain with, from the header of the DLL
target_sources(winhttp_apitest PRIVATE WinHttpCertErrors.c)
target_include_directories(winhttp_apitest PRIVATE ${REACTOS_SOURCE_DIR}/dll/win32/winhttp)
add_importlibs(winhttp_apitest crypt32 advapi32)

target_sources(winhttp_apitest PRIVATE WinHttpRedirectLogon.c)
