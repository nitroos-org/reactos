
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)
add_rpc_files(server ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/appxsvc.idl)

# the service's side of the package worker: its token, job and pipe, and the reading of its records
add_library(appxhost STATIC records.c workerhost.c manifesttie.c publisher.c)
add_dependencies(appxhost psdk)
target_link_libraries(appxhost appxpkg)
target_include_directories(appxhost INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

# the writer: a verified package into its package directory, registration and removal (what the service does with it)
add_library(appxdeploy STATIC writer.c pkgstore.c deployops.c addop.c provision.c find.c extras.c quota.c)
add_dependencies(appxdeploy psdk appxcore)
target_link_libraries(appxdeploy appxpkg appxcore appxhost)
target_include_directories(appxdeploy PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_include_directories(appxdeploy INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

# the USER part (decision E): registration in the user's own hive and Start menu, run in the user's own process by the client and the
# per-logon child, never by the service (which therefore links no shell32/ole32)
add_library(appxuser STATIC userreg.c)
add_dependencies(appxuser psdk appxcore)
target_link_libraries(appxuser appxdeploy appxpkg appxcore)
target_include_directories(appxuser INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

# who calls, the queue of operations, the registry store with its journal (and the RPC server stubs)
add_library(appxcore STATIC caller.c queue.c store.c ${CMAKE_CURRENT_BINARY_DIR}/appxsvc_s.c)
add_dependencies(appxcore psdk)
target_include_directories(appxcore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})

add_executable(appxsvc appxsvc.c rpcserver.c stage.c)
set_module_type(appxsvc win32cui UNICODE)
target_link_libraries(appxsvc appxcore appxhost appxdeploy uuid)
add_dependencies(appxsvc appxcore)
add_importlibs(appxsvc wintrust crypt32 advapi32 rpcrt4 ole32 oleaut32 msvcrt kernel32 ntdll)
add_cd_file(TARGET appxsvc DESTINATION reactos/system32 FOR all)

add_subdirectory(worker)
add_subdirectory(logon)
