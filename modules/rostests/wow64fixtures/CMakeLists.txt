
# 32-bit programs that tests of the 64-bit system start (Wow64NtContinue). This directory is also built
# alone, without the rest of the test suite, by the 32-bit guest build of SysWOW64 (modules/CMakeLists.txt),
# which is how the program reaches \SysWOW64 of the image: see boot/bootdata/packages/syswow64.lst.
add_executable(wow64_ntcont wow64_ntcont.c)
set_module_type(wow64_ntcont win32cui ENTRYPOINT mainCRTStartup)
add_importlibs(wow64_ntcont kernel32)
# RENAME: the guest build matches the name against syswow64.lst, and a name taken from the target is only known at generation time
add_rostests_file(TARGET wow64_ntcont RENAME wow64_ntcont.exe)

# The fixtures of kernel32_apitest that the tests look for in \SysWOW64. A full i386 tree defines them in
# apitests/kernel32 (processed first); the guest build of SysWOW64, which has no test suite, defines them here.
if(SYSWOW64_GUEST AND NOT TARGET wow64_hello)
    set(K32TESTS ${CMAKE_CURRENT_SOURCE_DIR}/../apitests/kernel32)

    add_executable(wow64_hello ${K32TESTS}/wow64_hello.c)
    set_module_type(wow64_hello win32cui ENTRYPOINT mainCRTStartup)
    add_importlibs(wow64_hello kernel32 ntdll)
    add_rostests_file(TARGET wow64_hello RENAME wow64_hello.exe)

    add_executable(wow64_dbgbp ${K32TESTS}/wow64_dbgbp.c)
    set_module_type(wow64_dbgbp win32cui ENTRYPOINT mainCRTStartup)
    add_importlibs(wow64_dbgbp kernel32)
    add_rostests_file(TARGET wow64_dbgbp RENAME wow64_dbgbp.exe)

    add_executable(wow64_errors ${K32TESTS}/wow64_errors.c)
    set_module_type(wow64_errors win32cui ENTRYPOINT mainCRTStartup)
    add_importlibs(wow64_errors kernel32 ntdll)
    add_rostests_file(TARGET wow64_errors RENAME wow64_errors.exe)

    spec2def(wow64_local.dll ../apitests/kernel32/wow64_local.spec ADD_IMPORTLIB)
    add_library(wow64_local MODULE ${K32TESTS}/wow64_local.c ${CMAKE_CURRENT_BINARY_DIR}/wow64_local.def)
    set_module_type(wow64_local win32dll ENTRYPOINT 0)
    add_rostests_file(TARGET wow64_local RENAME wow64_local.dll)
    add_executable(wow64_localhello ${K32TESTS}/wow64_localhello.c)
    set_module_type(wow64_localhello win32cui ENTRYPOINT mainCRTStartup)
    add_importlibs(wow64_localhello wow64_local kernel32)
    add_rostests_file(TARGET wow64_localhello RENAME wow64_localhello.exe)

    add_executable(wow64_procnum ${K32TESTS}/wow64_procnum.c)
    set_module_type(wow64_procnum win32cui ENTRYPOINT mainCRTStartup)
    add_importlibs(wow64_procnum msvcrt kernel32)
    add_rostests_file(TARGET wow64_procnum RENAME wow64_procnum.exe)

    # loaded by DynamicTls of the 32-bit kernel32_wow64_apitest (kernel32_tlsdyn.dll)
    if(NOT TARGET tlsdyn)
        add_subdirectory(../apitests/kernel32/tlsdyn tlsdyn)
    endif()

    # loaded by Wow64Threads of the 32-bit kernel32_wow64_apitest
    spec2def(wow64_thread.dll ../apitests/kernel32/wow64_thread.spec ADD_IMPORTLIB)
    add_library(wow64_thread MODULE ${K32TESTS}/wow64_thread.c ${CMAKE_CURRENT_BINARY_DIR}/wow64_thread.def)
    set_module_type(wow64_thread win32dll ENTRYPOINT DllMain 12)
    add_importlibs(wow64_thread kernel32)
    add_rostests_file(TARGET wow64_thread RENAME wow64_thread.dll)
    # The activation DLL of combase_winetest roapi. The test's manifest names it as a file of the application, so
    # it is looked for next to the program: a 32-bit combase_winetest in SysWOW64 needs the 32-bit DLL there, the
    # 64-bit one of the image sits in the directory of the 64-bit test programs
    set(COMBASETESTS ${CMAKE_CURRENT_SOURCE_DIR}/../winetests/combase)
    spec2def(wine.combase.test.dll ../winetests/combase/wine.combase.test.spec)
    add_library(wine.combase.test MODULE ${COMBASETESTS}/wine.combase.test.c ${CMAKE_CURRENT_BINARY_DIR}/wine.combase.test.def)
    target_include_directories(wine.combase.test BEFORE PRIVATE ${REACTOS_SOURCE_DIR}/sdk/include/wine)
    target_compile_definitions(wine.combase.test PRIVATE __ROS_LONG64__ USE_WINE_TODOS)
    target_link_libraries(wine.combase.test wine)
    set_module_type(wine.combase.test win32dll IMAGEBASE default)
    add_importlibs(wine.combase.test combase msvcrt kernel32 ntdll)
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        target_compile_options(wine.combase.test PRIVATE -Wno-discarded-qualifiers)
    endif()
    add_rostests_file(TARGET wine.combase.test RENAME wine.combase.test.dll)
    # The 32-bit DLL custom actions of msi_apitest (CustomActionServer): a 32-bit package runs them in the 32-bit server
    spec2def(msi_cadir.dll ../apitests/msi/msi_cadir.spec)
    add_library(msi_cadir MODULE ../apitests/msi/msi_cadir.c ${CMAKE_CURRENT_BINARY_DIR}/msi_cadir.def)
    set_module_type(msi_cadir win32dll)
    add_importlibs(msi_cadir msi advapi32 msvcrt kernel32)
    add_rostests_file(TARGET msi_cadir RENAME msi_cadir.dll)
endif()
