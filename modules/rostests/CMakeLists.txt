
start_module_group(rostests)

if(NOT MSVC)
    add_link_options("-Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/test-section.lds")
endif()

add_definitions(-DHAVE_APITEST)

if(MSVC_IDE)
    add_definitions(-DWINETEST_MSVC_IDE_FORMATTING)
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    add_compile_options("-Wno-misleading-indentation") # Cause by todo_wine, etc.
endif()

add_subdirectory(apitests)
#add_subdirectory(dibtests)
add_subdirectory(drivers)
#add_subdirectory(dxtest)
add_subdirectory(kmtests)
#add_subdirectory(regtests)
add_subdirectory(rosautotest)
add_subdirectory(rosdev)
add_subdirectory(tests)
add_subdirectory(unittests)
add_subdirectory(win32)
add_subdirectory(winetestlib)
add_subdirectory(winetests)
if(ARCH STREQUAL "i386")
    add_subdirectory(wow64fixtures)
endif()


## Extra files needed for the various tests can be added into the "testdata" subdirectory.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/testdata/)
    file(GLOB_RECURSE TESTDATA_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/testdata/ ${CMAKE_CURRENT_SOURCE_DIR}/testdata/*)
    foreach(item ${TESTDATA_FILES})
        # a file in a subdirectory (testdata/old) stays there: files of the same name must not share a target
        get_filename_component(item_dir ${item} DIRECTORY)
        if(item_dir)
            add_rostests_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/testdata/${item} SUBDIR testdata/${item_dir})
        else()
            add_rostests_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/testdata/${item} SUBDIR testdata)
        endif()
    endforeach(item)
endif()

end_module_group()
