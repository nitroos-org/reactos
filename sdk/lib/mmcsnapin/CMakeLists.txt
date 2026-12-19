
add_definitions(-D_ATL_NO_EXCEPTIONS)

list(APPEND SOURCE
    classfactory.cpp
    dataobject.cpp
    menutable.cpp
    registration.cpp
    snapinabout.cpp
    mmcsnapin.h)

add_library(mmcsnapin STATIC ${SOURCE})
target_include_directories(mmcsnapin INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(mmcsnapin uuid mmc_uuids cpprt)
add_dependencies(mmcsnapin psdk)
