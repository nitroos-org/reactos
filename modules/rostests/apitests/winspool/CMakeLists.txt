
include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl
    ${CMAKE_CURRENT_BINARY_DIR})
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/winspool.idl)

list(APPEND SOURCE
    AbortPrinter.c
    CallerChecks.c
    ClientStructures.c
    ClosePrinter.c
    DeviceCapabilities.c
    DeletePrinter.c
    DeletedPrinter.c
    EnumPrinters.c
    EnumPrintProcessorDatatypes.c
    Forms.c
    GetDefaultPrinter.c
    GetPrinter.c
    GetPrinterData.c
    GetPrintProcessorDirectory.c
    IsValidDevmode.c
    OpenPrinter.c
    PortMonitorAccess.c
    PrinterDriverPackage.c
    PrinterDrivers.c
    PrinterPage.c
    PrintToFile.c
    ScheduleJob.c
    SpoolerTest.c
    StartDocPrinter.c
    StartDocThreads.c
    UploadPrinterDriverPackage.c
    XcvData.c
    XcvDataInput.c
    ${CMAKE_CURRENT_BINARY_DIR}/winspool_c.c
    testlist.c)

add_executable(winspool_apitest ${SOURCE})
target_link_libraries(winspool_apitest wine ${PSEH_LIB})
set_module_type(winspool_apitest win32cui)
add_importlibs(winspool_apitest winspool gdi32 user32 advapi32 netapi32 rpcrt4 msvcrt kernel32 ntdll)
add_rostests_file(TARGET winspool_apitest)
