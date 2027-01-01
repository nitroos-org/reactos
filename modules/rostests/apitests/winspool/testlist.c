/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Test list
 * COPYRIGHT:   Copyright 2015-2017 Colin Finck (colin@reactos.org)
 */

#define STANDALONE
#include <apitest.h>

extern void func_AbortPrinter(void);
extern void func_CallerChecks(void);
extern void func_ClientStructures(void);
extern void func_ClosePrinter(void);
extern void func_DeviceCapabilities(void);
extern void func_DeletePrinter(void);
extern void func_DeletedPrinter(void);
extern void func_EnumPrinters(void);
extern void func_EnumPrintProcessorDatatypes(void);
extern void func_Forms(void);
extern void func_GetDefaultPrinterA(void);
extern void func_GetDefaultPrinterW(void);
extern void func_GetPrinter(void);
extern void func_GetPrinterData(void);
extern void func_GetPrintProcessorDirectoryA(void);
extern void func_GetPrintProcessorDirectoryW(void);
extern void func_IsValidDevmodeA(void);
extern void func_IsValidDevmodeW(void);
extern void func_OpenPrinter(void);
extern void func_PortMonitorAccess(void);
extern void func_PrinterDriverPackage(void);
extern void func_PrinterDrivers(void);
extern void func_PrinterPage(void);
extern void func_PrintToFile(void);
extern void func_ScheduleJob(void);
extern void func_StartDocPrinter(void);
extern void func_StartDocThreads(void);
extern void func_UploadPrinterDriverPackage(void);
extern void func_XcvData(void);
extern void func_XcvDataInput(void);

const struct test winetest_testlist[] =
{
    { "AbortPrinter", func_AbortPrinter },
    { "CallerChecks", func_CallerChecks },
    { "ClientStructures", func_ClientStructures },
    { "ClosePrinter", func_ClosePrinter },
    { "DeviceCapabilities", func_DeviceCapabilities },
    { "DeletePrinter", func_DeletePrinter },
    { "DeletedPrinter", func_DeletedPrinter },
    { "EnumPrinters", func_EnumPrinters },
    { "EnumPrintProcessorDatatypes", func_EnumPrintProcessorDatatypes },
    { "Forms", func_Forms },
    { "GetDefaultPrinterA", func_GetDefaultPrinterA },
    { "GetDefaultPrinterW", func_GetDefaultPrinterW },
    { "GetPrinter", func_GetPrinter },
    { "GetPrinterData", func_GetPrinterData },
    { "GetPrintProcessorDirectoryA", func_GetPrintProcessorDirectoryA },
    { "GetPrintProcessorDirectoryW", func_GetPrintProcessorDirectoryW },
    { "IsValidDevmodeA", func_IsValidDevmodeA },
    { "IsValidDevmodeW", func_IsValidDevmodeW },
    { "OpenPrinter", func_OpenPrinter },
    { "PortMonitorAccess", func_PortMonitorAccess },
    { "PrinterDriverPackage", func_PrinterDriverPackage },
    { "PrinterDrivers", func_PrinterDrivers },
    { "PrinterPage", func_PrinterPage },
    { "PrintToFile", func_PrintToFile },
    { "ScheduleJob", func_ScheduleJob },
    { "StartDocPrinter", func_StartDocPrinter },
    { "StartDocThreads", func_StartDocThreads },
    { "UploadPrinterDriverPackage", func_UploadPrinterDriverPackage },
    { "XcvData", func_XcvData },
    { "XcvDataInput", func_XcvDataInput },

    { 0, 0 }
};
