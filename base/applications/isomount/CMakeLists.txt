
add_executable(isomount isomount.c isomount.rc)
set_module_type(isomount win32gui UNICODE)
add_importlibs(isomount virtdisk shell32 user32 msvcrt kernel32)
add_dependencies(isomount virtdisk)
add_cd_file(TARGET isomount DESTINATION reactos/system32 FOR all)
