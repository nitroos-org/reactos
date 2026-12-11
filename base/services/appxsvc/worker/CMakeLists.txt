
add_executable(appxwork main.c worker.c hasher.c)
set_module_type(appxwork win32cui)
target_link_libraries(appxwork appxpkg_nohash symcrypt zlib)
# no user32 and nothing that needs it (crypt32, the CryptoAPI): the worker runs on a restricted token without access
# to the window station
add_importlibs(appxwork msvcrt kernel32 ntdll)
add_cd_file(TARGET appxwork DESTINATION reactos/system32 FOR all)
