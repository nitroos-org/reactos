# two objects: a program that calls only the reader (appxsip.dll) links only appxpkg.c
add_library(appxpkg STATIC appxpkg.c deploy.c)
add_dependencies(appxpkg psdk)
target_include_directories(appxpkg INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(appxpkg zlib)

# the same reader without the CryptoAPI hash functions, for the program that supplies them (the package worker)
add_library(appxpkg_nohash STATIC appxpkg.c deploy.c)
add_dependencies(appxpkg_nohash psdk)
target_compile_definitions(appxpkg_nohash PRIVATE APPXPKG_EXTERNAL_HASHER=1)
target_include_directories(appxpkg_nohash INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(appxpkg_nohash zlib)
