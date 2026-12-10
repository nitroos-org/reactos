
# 32-bit programs that tests of the 64-bit system start (Wow64NtContinue). This directory is also built
# alone, without the rest of the test suite, by the 32-bit guest build of SysWOW64 (modules/CMakeLists.txt),
# which is how the program reaches \SysWOW64 of the image: see boot/bootdata/packages/syswow64.lst.
add_executable(wow64_ntcont wow64_ntcont.c)
set_module_type(wow64_ntcont win32cui ENTRYPOINT mainCRTStartup)
add_importlibs(wow64_ntcont kernel32)
# RENAME: the guest build matches the name against syswow64.lst, and a name taken from the target is only known at generation time
add_rostests_file(TARGET wow64_ntcont RENAME wow64_ntcont.exe)
