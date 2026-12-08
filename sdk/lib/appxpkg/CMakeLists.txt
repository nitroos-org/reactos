add_library(appxpkg STATIC appxpkg.c)
add_dependencies(appxpkg psdk)
target_include_directories(appxpkg INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(appxpkg zlib)
