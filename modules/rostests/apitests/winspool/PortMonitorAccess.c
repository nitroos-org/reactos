/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Who may add and delete ports and port monitors, and when one that is in use may go
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "SpoolerTest.h"

#define LOCAL_MONITOR       L"Local Port"
#define SCRATCH_MONITOR     L"PortMonitorAccess apitest monitor"
#define SCRATCH_PORT        L"C:\\PortMonitorAccess-apitest.prn"
#define NULL_PORT           L"NUL:"
#define SCRATCH_PRINTER     L"PortMonitorAccess apitest printer"

BOOL WINAPI AddPortExW(LPWSTR, DWORD, LPBYTE, LPWSTR);

static HANDLE
OpenXcv(PCWSTR pwszObject, ACCESS_MASK Access)
{
    HANDLE hXcv = NULL;
    PRINTER_DEFAULTSW Defaults = { NULL, NULL, Access };

    SetLastError(0xDEADBEEF);
    return OpenPrinterW((PWSTR)pwszObject, &hXcv, &Defaults) ? hXcv : NULL;
}

/* The status of a command that takes a port name */
static DWORD
PortCommand(HANDLE hXcv, PCWSTR pwszCommand, PCWSTR pwszPort)
{
    DWORD cbNeeded = 0;
    DWORD dwStatus = 0xDEADBEEF;

    if (!XcvDataW(hXcv, pwszCommand, (PBYTE)pwszPort, (lstrlenW(pwszPort) + 1) * sizeof(WCHAR), NULL, 0, &cbNeeded, &dwStatus))
        ok(FALSE, "XcvDataW(%ls) failed with error %lu\n", pwszCommand, GetLastError());

    return dwStatus;
}

static BOOL
PortExists(HANDLE hXcv, PCWSTR pwszPort)
{
    BOOL bExists = FALSE;
    DWORD cbNeeded = 0;
    DWORD dwStatus = 0xDEADBEEF;

    ok(XcvDataW(hXcv, L"PortExists", (PBYTE)pwszPort, (lstrlenW(pwszPort) + 1) * sizeof(WCHAR),
                (PBYTE)&bExists, sizeof(bExists), &cbNeeded, &dwStatus),
       "PortExists failed with error %lu\n", GetLastError());
    ok(dwStatus == ERROR_SUCCESS, "PortExists: status %lu\n", dwStatus);
    return bExists;
}

static DWORD
CountMonitors(PCWSTR pwszMonitor)
{
    DWORD cbNeeded = 0, cFound = 0, cReturned = 0, i;
    PMONITOR_INFO_1W pMonitors;

    EnumMonitorsW(NULL, 1, NULL, 0, &cbNeeded, &cReturned);
    pMonitors = HeapAlloc(GetProcessHeap(), 0, cbNeeded + 1);
    if (pMonitors && EnumMonitorsW(NULL, 1, (PBYTE)pMonitors, cbNeeded, &cbNeeded, &cReturned))
    {
        for (i = 0; i < cReturned; i++)
            cFound += !lstrcmpiW(pMonitors[i].pName, pwszMonitor);
    }
    if (pMonitors)
        HeapFree(GetProcessHeap(), 0, pMonitors);

    return cFound;
}

/* A user without administrator rights sees the ports and the monitors and changes none of them */
static void
TestStandardUser(void)
{
    BOOL bResult;
    HANDLE hXcv;
    MONITOR_INFO_2W Monitor = { (PWSTR)SCRATCH_MONITOR, NULL, (PWSTR)L"localmon.dll" };
    PORT_INFO_1W Port = { (PWSTR)SCRATCH_PORT L"2" };

    ok(!IsAdministrator(), "The part runs as an administrator\n");

    ok(IsPortListed(L"LPT1:"), "LPT1: is not listed\n");
    ok(IsPortListed(SCRATCH_PORT), "The port of the test is not listed\n");
    ok(CountMonitors(LOCAL_MONITOR) == 1, "%lu local monitors\n", CountMonitors(LOCAL_MONITOR));

    hXcv = OpenXcv(L",XcvMonitor " LOCAL_MONITOR, SERVER_ACCESS_ADMINISTER);
    ok(!hXcv, "The monitor was opened with SERVER_ACCESS_ADMINISTER\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "SERVER_ACCESS_ADMINISTER: error %lu\n", GetLastError());
    if (hXcv)
        ClosePrinter(hXcv);

    hXcv = OpenXcv(L",XcvMonitor " LOCAL_MONITOR, SERVER_ACCESS_ENUMERATE);
    ok(hXcv != NULL, "The monitor was not opened with SERVER_ACCESS_ENUMERATE, error %lu\n", GetLastError());
    if (hXcv)
    {
        DWORD dwStatus;

        ok(PortExists(hXcv, SCRATCH_PORT), "The port of the test does not exist\n");
        dwStatus = PortCommand(hXcv, L"AddPort", SCRATCH_PORT L"2");
        ok(dwStatus == ERROR_ACCESS_DENIED, "AddPort: status %lu\n", dwStatus);
        dwStatus = PortCommand(hXcv, L"DeletePort", SCRATCH_PORT);
        ok(dwStatus == ERROR_ACCESS_DENIED, "DeletePort: status %lu\n", dwStatus);
        ClosePrinter(hXcv);
    }

    SetLastError(0xDEADBEEF);
    bResult = AddPortExW(NULL, 1, (PBYTE)&Port, (PWSTR)LOCAL_MONITOR);
    ok(!bResult, "AddPortExW succeeded\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "AddPortExW: error %lu\n", GetLastError());

    SetLastError(0xDEADBEEF);
    bResult = AddMonitorW(NULL, 2, (PBYTE)&Monitor);
    ok(!bResult, "AddMonitorW succeeded\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "AddMonitorW: error %lu\n", GetLastError());

    SetLastError(0xDEADBEEF);
    bResult = DeleteMonitorW(NULL, NULL, (PWSTR)LOCAL_MONITOR);
    ok(!bResult, "DeleteMonitorW succeeded\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "DeleteMonitorW: error %lu\n", GetLastError());

    ok(IsPortListed(SCRATCH_PORT), "The port of the test is gone\n");
    ok(!IsPortListed(SCRATCH_PORT L"2"), "A port was added\n");
    ok(CountMonitors(LOCAL_MONITOR) == 1, "%lu local monitors\n", CountMonitors(LOCAL_MONITOR));
}

/* Prints a document through the port of the printer; pwszFile is where it arrives, NULL for the port that drops it */
static void
TestPrint(HANDLE hPrinter, PCWSTR pwszFile)
{
    static const CHAR szText[] = "Printed through the port\r\n";

    BYTE Buffer[4096];
    CHAR szRead[sizeof(szText) + 1];
    DOC_INFO_1W DocInfo = { (PWSTR)L"PortMonitorAccess", NULL, (PWSTR)L"RAW" };
    DWORD cbDone = 0, cJobs = 1, i;
    HANDLE hFile;

    ok(StartDocPrinterW(hPrinter, 1, (PBYTE)&DocInfo) != 0, "StartDocPrinterW failed with error %lu\n", GetLastError());
    ok(WritePrinter(hPrinter, (PVOID)szText, sizeof(szText) - 1, &cbDone) && cbDone == sizeof(szText) - 1,
       "WritePrinter wrote %lu bytes, error %lu\n", cbDone, GetLastError());
    ok(EndDocPrinter(hPrinter), "EndDocPrinter failed with error %lu\n", GetLastError());

    /* The job leaves the queue when it is printed */
    for (i = 0; i < 100 && cJobs; i++)
    {
        if (i)
            Sleep(100);
        if (!EnumJobsW(hPrinter, 0, 8, 1, Buffer, sizeof(Buffer), &cbDone, &cJobs))
        {
            ok(FALSE, "EnumJobsW failed with error %lu\n", GetLastError());
            return;
        }
    }
    ok(!cJobs, "The job is not printed\n");

    if (!pwszFile)
        return;

    hFile = CreateFileW(pwszFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "%ls was not written, error %lu\n", pwszFile, GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return;

    ok(ReadFile(hFile, szRead, sizeof(szRead), &cbDone, NULL), "ReadFile failed with error %lu\n", GetLastError());
    ok(cbDone == sizeof(szText) - 1 && !memcmp(szRead, szText, sizeof(szText) - 1), "%lu other bytes arrived\n", cbDone);
    CloseHandle(hFile);
    DeleteFileW(pwszFile);
}

/* Deletes a port that a job may have used until now */
static DWORD
DeleteIdlePort(HANDLE hXcv, PCWSTR pwszPort)
{
    DWORD dwStatus, i;

    for (i = 0; i < 50; i++)
    {
        dwStatus = PortCommand(hXcv, L"DeletePort", pwszPort);
        if (dwStatus != ERROR_BUSY)
            break;
        Sleep(100);
    }

    return dwStatus;
}

static void
TestPort(void)
{
    BOOL bResult;
    DWORD dwStatus;
    HANDLE hPort, hPrinter, hXcv;
    PORT_INFO_1W Port = { (PWSTR)SCRATCH_PORT };

    hXcv = OpenXcv(L",XcvMonitor " LOCAL_MONITOR, SERVER_ACCESS_ADMINISTER);
    ok(hXcv != NULL, "The monitor was not opened with SERVER_ACCESS_ADMINISTER, error %lu\n", GetLastError());
    if (!hXcv)
        return;

    if (PortExists(hXcv, SCRATCH_PORT))
        PortCommand(hXcv, L"DeletePort", SCRATCH_PORT);

    dwStatus = PortCommand(hXcv, L"AddPort", SCRATCH_PORT);
    ok(dwStatus == ERROR_SUCCESS, "AddPort: status %lu\n", dwStatus);
    ok(PortExists(hXcv, SCRATCH_PORT), "The added port does not exist\n");
    ok(IsPortListed(SCRATCH_PORT), "The added port is not listed\n");

    RunAsStandardUser("PortMonitorAccess", "standard", "-");

    /* The port of a printer cannot be deleted, nor can the monitor that has it */
    hPrinter = AddScratchPrinter(SCRATCH_PRINTER, SCRATCH_PORT);
    if (hPrinter)
    {
        dwStatus = PortCommand(hXcv, L"DeletePort", SCRATCH_PORT);
        ok(dwStatus == ERROR_BUSY, "DeletePort of a used port: status %lu\n", dwStatus);
        ok(IsPortListed(SCRATCH_PORT), "The used port is gone\n");

        SetLastError(0xDEADBEEF);
        bResult = DeleteMonitorW(NULL, NULL, (PWSTR)LOCAL_MONITOR);
        ok(!bResult, "DeleteMonitorW of a used monitor succeeded\n");
        ok(GetLastError() == ERROR_PRINT_MONITOR_IN_USE, "DeleteMonitorW of a used monitor: error %lu\n", GetLastError());
        ok(CountMonitors(LOCAL_MONITOR) == 1, "The used monitor is gone\n");
        ok(IsPortListed(SCRATCH_PORT), "The port of the used monitor is gone\n");

        TestPrint(hPrinter, SCRATCH_PORT);
        DeleteScratchPrinter(hPrinter);
    }

    dwStatus = DeleteIdlePort(hXcv, SCRATCH_PORT);
    ok(dwStatus == ERROR_SUCCESS, "DeletePort: status %lu\n", dwStatus);
    ok(!PortExists(hXcv, SCRATCH_PORT), "The deleted port exists\n");
    ok(!IsPortListed(SCRATCH_PORT), "The deleted port is listed\n");

    dwStatus = PortCommand(hXcv, L"DeletePort", SCRATCH_PORT);
    ok(dwStatus != ERROR_SUCCESS, "A deleted port was deleted again\n");

    hPort = OpenXcv(L",XcvPort " SCRATCH_PORT, SERVER_ACCESS_ENUMERATE);
    ok(!hPort, "The deleted port was opened\n");
    if (hPort)
        ClosePrinter(hPort);

    /* The other way to add one */
    SetLastError(0xDEADBEEF);
    bResult = AddPortExW(NULL, 1, (PBYTE)&Port, (PWSTR)LOCAL_MONITOR);
    ok(bResult, "AddPortExW failed with error %lu\n", GetLastError());
    ok(IsPortListed(SCRATCH_PORT), "The port of AddPortExW is not listed\n");
    dwStatus = PortCommand(hXcv, L"DeletePort", SCRATCH_PORT);
    ok(dwStatus == ERROR_SUCCESS, "DeletePort: status %lu\n", dwStatus);
    ok(!IsPortListed(SCRATCH_PORT), "The deleted port is listed\n");

    /* The port that drops what is printed */
    if (!PortExists(hXcv, NULL_PORT))
    {
        dwStatus = PortCommand(hXcv, L"AddPort", NULL_PORT);
        ok(dwStatus == ERROR_SUCCESS, "AddPort: status %lu\n", dwStatus);
        hPrinter = AddScratchPrinter(SCRATCH_PRINTER, NULL_PORT);
        if (hPrinter)
        {
            TestPrint(hPrinter, NULL);
            DeleteScratchPrinter(hPrinter);
        }
        dwStatus = DeleteIdlePort(hXcv, NULL_PORT);
        ok(dwStatus == ERROR_SUCCESS, "DeletePort: status %lu\n", dwStatus);
    }

    ok(ClosePrinter(hXcv), "ClosePrinter failed with error %lu\n", GetLastError());
}

static void
TestMonitor(void)
{
    BOOL bResult;
    HANDLE hXcv;
    MONITOR_INFO_2W Monitor = { (PWSTR)SCRATCH_MONITOR, NULL, (PWSTR)L"localmon.dll" };

    SetLastError(0xDEADBEEF);
    bResult = DeleteMonitorW(NULL, NULL, (PWSTR)SCRATCH_MONITOR);
    ok(!bResult, "DeleteMonitorW of an unknown monitor succeeded\n");
    ok(GetLastError() == ERROR_UNKNOWN_PRINT_MONITOR, "DeleteMonitorW of an unknown monitor: error %lu\n", GetLastError());

    SetLastError(0xDEADBEEF);
    bResult = AddMonitorW(NULL, 2, (PBYTE)&Monitor);
    ok(bResult, "AddMonitorW failed with error %lu\n", GetLastError());
    if (!bResult)
        return;
    ok(CountMonitors(SCRATCH_MONITOR) == 1, "The added monitor is listed %lu times\n", CountMonitors(SCRATCH_MONITOR));

    /* A handle keeps the monitor loaded; it is still no longer listed */
    hXcv = OpenXcv(L",XcvMonitor " SCRATCH_MONITOR, SERVER_ACCESS_ENUMERATE);
    ok(hXcv != NULL, "The added monitor was not opened, error %lu\n", GetLastError());

    SetLastError(0xDEADBEEF);
    bResult = DeleteMonitorW(NULL, NULL, (PWSTR)SCRATCH_MONITOR);
    ok(bResult, "DeleteMonitorW failed with error %lu\n", GetLastError());
    ok(CountMonitors(SCRATCH_MONITOR) == 0, "The deleted monitor is listed\n");

    if (hXcv)
    {
        PortExists(hXcv, SCRATCH_PORT);
        ok(ClosePrinter(hXcv), "ClosePrinter failed with error %lu\n", GetLastError());
    }

    hXcv = OpenXcv(L",XcvMonitor " SCRATCH_MONITOR, SERVER_ACCESS_ENUMERATE);
    ok(!hXcv, "The deleted monitor was opened\n");
    if (hXcv)
        ClosePrinter(hXcv);

    /* The other monitor is as before */
    ok(CountMonitors(LOCAL_MONITOR) == 1, "%lu local monitors\n", CountMonitors(LOCAL_MONITOR));
    ok(IsPortListed(L"LPT1:"), "LPT1: is not listed\n");
}

START_TEST(PortMonitorAccess)
{
    PCSTR pszArgument;

    if (GetTestPart(&pszArgument))
    {
        TestStandardUser();
        return;
    }

    if (!is_reactos() || !IsAdministrator())
    {
        skip("The test changes the ports and monitors of the machine\n");
        return;
    }

    TestPort();
    TestMonitor();
}
