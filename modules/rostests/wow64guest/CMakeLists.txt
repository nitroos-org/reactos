
# The programs named wow64 of the apitests, built by the 32-bit guest build of SysWOW64 (modules/CMakeLists.txt), which
# has no test suite: the settings of modules/rostests/CMakeLists.txt that these programs need (the test list is gathered
# by the linker script from the sections of the tests) and the include directory of the apitests.
start_module_group(rostests)

add_link_options("-Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/../test-section.lds")
add_definitions(-DHAVE_APITEST)
add_compile_options("-Wno-misleading-indentation")
include_directories(../apitests/include)

add_subdirectory(../apitests/wow64 apitests-wow64)
add_subdirectory(../apitests/wow64com apitests-wow64com)
