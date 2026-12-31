
list(APPEND SOURCE
    AbortPrinter.c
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
    UploadPrinterDriverPackage.c
    XcvData.c
    XcvDataInput.c
    testlist.c)

add_executable(winspool_apitest ${SOURCE})
target_link_libraries(winspool_apitest wine ${PSEH_LIB})
set_module_type(winspool_apitest win32cui)
add_importlibs(winspool_apitest winspool gdi32 user32 advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET winspool_apitest)
