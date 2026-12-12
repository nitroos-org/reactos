
add_executable(appxlogon main.c)
set_module_type(appxlogon win32gui UNICODE)
add_importlibs(appxlogon msvcrt kernel32)
add_cd_file(TARGET appxlogon DESTINATION reactos/system32 FOR all)
