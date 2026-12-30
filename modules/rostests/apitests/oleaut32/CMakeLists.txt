
add_executable(oleaut32_apitest SafeArraySize.c VariantClearOrder.c testlist.c)
target_link_libraries(oleaut32_apitest uuid)
set_module_type(oleaut32_apitest win32cui)
add_importlibs(oleaut32_apitest oleaut32 msvcrt kernel32)
add_rostests_file(TARGET oleaut32_apitest)
