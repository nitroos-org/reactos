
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

# Test driver of the transport, cache and delta planning (applies nothing); see the header of nitroupdate_tool.c
add_executable(nitroupdate_tool nitroupdate_tool.c)
target_link_libraries(nitroupdate_tool nitroupd_win32_test)
target_compile_definitions(nitroupdate_tool PRIVATE NU_TEST_HOOKS)
set_module_type(nitroupdate_tool win32cui)
add_importlibs(nitroupdate_tool wininet advapi32 msvcrt kernel32)
add_rostests_file(TARGET nitroupdate_tool)

# The update engine through its Windows backend on a real volume (scratch roots only; run from the harness, see the header of nitroupdate_w32test.c)
add_executable(nitroupdate_w32test nitroupdate_w32test.c)
target_link_libraries(nitroupdate_w32test nitroupd_win32_test)
set_module_type(nitroupdate_w32test win32cui)
add_importlibs(nitroupdate_w32test ntdll advapi32 msvcrt kernel32)
add_rostests_file(TARGET nitroupdate_w32test)
