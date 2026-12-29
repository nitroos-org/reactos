
include_directories(${REACTOS_SOURCE_DIR}/modules/rostests/apitests/include)

add_executable(libtirpc_unittest
    CutReply.c
    ReservedPort.c
    SharedConnection.c
    testlist.c)

# As for the library
if(NOT CMAKE_C_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(libtirpc_unittest PRIVATE "-w")
endif()

set_module_type(libtirpc_unittest win32cui)
target_link_libraries(libtirpc_unittest oldnames)
add_importlibs(libtirpc_unittest libtirpc ws2_32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET libtirpc_unittest)
