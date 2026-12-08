add_executable(profnotice profnotice.c profnotice.rc)
set_module_type(profnotice win32gui UNICODE)
add_importlibs(profnotice user32 advapi32 msvcrt kernel32)
add_cd_file(TARGET profnotice DESTINATION reactos/system32 FOR all)
