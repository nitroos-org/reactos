
add_executable(oleaut32_apitest BstrSizeLimit.c SafeArraySize.c VariantClearOrder.c UnmarshalVector.c testlist.c)
target_link_libraries(oleaut32_apitest uuid ${PSEH_LIB})
set_module_type(oleaut32_apitest win32cui)
add_importlibs(oleaut32_apitest oleaut32 rpcrt4 msvcrt kernel32)
add_rostests_file(TARGET oleaut32_apitest)
