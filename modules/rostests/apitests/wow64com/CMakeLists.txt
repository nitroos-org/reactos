
add_idl_headers(wow64com_idlheader xbit.idl)
generate_idl_iids(xbit.idl)
add_typelib(xbit.idl)
set_source_files_properties(xbit.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/xbit.tlb)
include_directories(${CMAKE_CURRENT_BINARY_DIR})

list(APPEND SOURCE
    CrossBitness.c
    Registrations.c
    testlist.c
    ${CMAKE_CURRENT_BINARY_DIR}/xbit_i.c)

add_executable(wow64com_apitest ${SOURCE} xbit.rc)
set_module_type(wow64com_apitest win32cui)
target_link_libraries(wow64com_apitest uuid)
if(DLL_EXPORT_VERSION GREATER_EQUAL 0x600)
    target_compile_definitions(wow64com_apitest PRIVATE TEST_D3D11)
endif()
add_importlibs(wow64com_apitest oleaut32 shlwapi user32 ole32 advapi32 msvcrt kernel32)
add_dependencies(wow64com_apitest psdk wow64com_idlheader)
add_rostests_file(TARGET wow64com_apitest RENAME wow64com_apitest.exe)
