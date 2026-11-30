
remove_definitions(-D_WIN32_WINNT=0x502)
add_definitions(
    -D_WIN32_WINNT=0x602
    -DNTDDI_VERSION=0x06020000) # NTDDI_WIN8, as storport

add_library(storest MODULE storest.c)
set_module_type(storest kernelmodedriver)
add_importlibs(storest storport ntoskrnl hal)
add_rostests_file(TARGET storest)

# The same miniport with two units on an adapter that takes one request at a time
add_library(storest2 MODULE storest.c)
target_compile_definitions(storest2 PRIVATE STOREST_TWO_UNITS)
set_module_type(storest2 kernelmodedriver)
add_importlibs(storest2 storport ntoskrnl hal)
add_rostests_file(TARGET storest2)
