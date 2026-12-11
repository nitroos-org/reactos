
# the service's side of the package worker: its token, job and pipe, and the reading of its records
add_library(appxhost STATIC records.c workerhost.c)
add_dependencies(appxhost psdk)
target_link_libraries(appxhost appxpkg)
target_include_directories(appxhost INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

add_subdirectory(worker)
