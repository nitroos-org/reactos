
list(APPEND SOURCE
    nitroupdate.c
    nu_vecrun.c
    nu_fakefs.c
    testlist.c)

add_executable(nitroupdate_apitest ${SOURCE})
target_link_libraries(nitroupdate_apitest nitroupd_core wine)
set_module_type(nitroupdate_apitest win32cui)
add_importlibs(nitroupdate_apitest msvcrt kernel32)
add_rostests_file(TARGET nitroupdate_apitest)
# TEST MATERIAL: metadata signed with throwaway test keys (see the header of nitroupdate.c)
add_rostests_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/testdata/nitro-update-test-vectors.nuv SUBDIR testdata)
add_rostests_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/testdata/nitro-update-test-vectors-large.nuv.gz SUBDIR testdata)
add_rostests_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/testdata/nitro-update-test-key-ids.txt SUBDIR testdata)
add_rostests_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/testdata/nitro-update-leftout.nuv SUBDIR testdata)
add_rostests_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/testdata/nitro-update-regops.nuv SUBDIR testdata)
add_rostests_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/testdata/nitro-update-engine.nuv SUBDIR testdata)
add_rostests_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/testdata/nitro-update-spec.nuv SUBDIR testdata)

# Test driver of the transport, cache and delta planning (applies nothing); see the header of nitroupdate_tool.c
add_executable(nitroupdate_tool nitroupdate_tool.c)
target_link_libraries(nitroupdate_tool nitroupd_win32_test)
target_compile_definitions(nitroupdate_tool PRIVATE NU_TEST_HOOKS)
set_module_type(nitroupdate_tool win32cui)
add_importlibs(nitroupdate_tool wininet ntdll advapi32 msvcrt kernel32)
add_rostests_file(TARGET nitroupdate_tool)

# Driver of the update commands against a lab mirror (test key ids, root file from the command line, a stand-in for a power cut); see its header.
# Installed with the rostests only.
add_executable(nitroupdate_mirror nitroupdate_mirror.c)
target_link_libraries(nitroupdate_mirror nitroupd_win32_test)
target_compile_definitions(nitroupdate_mirror PRIVATE NU_TEST_HOOKS)
set_module_type(nitroupdate_mirror win32cui)
add_importlibs(nitroupdate_mirror wininet ntdll advapi32 msvcrt kernel32)
add_rostests_file(TARGET nitroupdate_mirror)

# The update engine through its Windows backend on a real volume (scratch roots only; run from the harness, see the header of nitroupdate_w32test.c)
add_executable(nitroupdate_w32test nitroupdate_w32test.c nu_vecrun.c)
target_link_libraries(nitroupdate_w32test nitroupd_win32_test)
target_compile_definitions(nitroupdate_w32test PRIVATE NU_TEST_HOOKS)
set_module_type(nitroupdate_w32test win32cui)
add_importlibs(nitroupdate_w32test wininet ws2_32 ntdll advapi32 msvcrt kernel32)
add_rostests_file(TARGET nitroupdate_w32test)

# The boot-time step of the update program with a hang built in (only where it has work), to show that its own time bound ends it. Test material:
# it is built from the same source as the program (base/system/nitro-update/bootstep/nu_bootrec.c) and never installed.
add_executable(nitro-bootrec-hangtest WIN32 ${REACTOS_SOURCE_DIR}/base/system/nitro-update/bootstep/nu_bootrec.c)
target_compile_definitions(nitro-bootrec-hangtest PRIVATE NU_BOOTREC_TEST_HANG)
set_module_type(nitro-bootrec-hangtest nativecui)
target_link_libraries(nitro-bootrec-hangtest nt nitroboot_fs)
add_importlibs(nitro-bootrec-hangtest ntdll)
add_rostests_file(TARGET nitro-bootrec-hangtest)

# The same program built so that its time bound cannot be set (the thread is not made): it must then do nothing at all.
add_executable(nitro-bootrec-nowdtest WIN32 ${REACTOS_SOURCE_DIR}/base/system/nitro-update/bootstep/nu_bootrec.c)
target_compile_definitions(nitro-bootrec-nowdtest PRIVATE NU_BOOTREC_TEST_NOWATCHDOG)
set_module_type(nitro-bootrec-nowdtest nativecui)
target_link_libraries(nitro-bootrec-nowdtest nt nitroboot_fs)
add_importlibs(nitro-bootrec-nowdtest ntdll)
add_rostests_file(TARGET nitro-bootrec-nowdtest)
