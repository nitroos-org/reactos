add_executable(hwreport hwreport.c hwreport.rc)
set_module_type(hwreport win32cui)
add_importlibs(hwreport setupapi advapi32 msvcrt kernel32)
add_cd_file(TARGET hwreport DESTINATION reactos/system32 FOR all)
