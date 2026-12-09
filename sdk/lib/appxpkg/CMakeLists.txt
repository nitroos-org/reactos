# two objects: a program that calls only the reader (appxsip.dll) links only appxpkg.c
add_library(appxpkg STATIC appxpkg.c deploy.c)
add_dependencies(appxpkg psdk)
target_include_directories(appxpkg INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(appxpkg zlib)
