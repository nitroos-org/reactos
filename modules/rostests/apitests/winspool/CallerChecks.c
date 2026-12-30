/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test what the spooler accepts from a caller: print server settings, the jobs of others, DevModes, and
 *              calls without the information they announce
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/* For the names of the print server settings (SPLREG_*) */
#define UNICODE

#include "SpoolerTest.h"
#include <lm.h>
#include <winspool_c.h>
#include <pseh/pseh2.h>

#define SCRATCH_PRINTER L"CallerChecks apitest printer"
#define SCRATCH_USER    L"splcalltest"
#define SCRATCH_PWD     L"Spl-Caller-Test-2026!"
#define DRIVER_EXTRA    40

/* What the client stubs need */

handle_t __RPC_USER
WINSPOOL_HANDLE_bind(WINSPOOL_HANDLE pwszName)
{
    handle_t hBinding = NULL;
    RPC_WSTR pwszBinding;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, (RPC_WSTR)L"spoolss", NULL, &pwszBinding) != RPC_S_OK)
        return NULL;

    RpcBindingFromStringBindingW(pwszBinding, &hBinding);
    RpcStringFreeW(&pwszBinding);
    return hBinding;
}

void __RPC_USER
WINSPOOL_HANDLE_unbind(WINSPOOL_HANDLE pwszName, handle_t hBinding)
{
    RpcBindingFree(&hBinding);
}

void __RPC_FAR* __RPC_USER
midl_user_allocate(SIZE_T cb)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cb);
}

void __RPC_USER
midl_user_free(void __RPC_FAR* p)
{
    HeapFree(GetProcessHeap(), 0, p);
}

#define RPC_CALL(Status, Call)                      \
    _SEH2_TRY                                       \
    {                                               \
        Status = Call;                              \
    }                                               \
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)         \
    {                                               \
        Status = _SEH2_GetExceptionCode();          \
    }                                               \
    _SEH2_END

/* Print server settings */

static void
TestSettings(BOOL bAdministrator)
{
    BYTE Beep[sizeof(DWORD)];
    DWORD cbDirectory = 0, cbNeeded, dwError, dwType = 0xDEADBEEF;
    HANDLE hServer;
    WCHAR wszDirectory[MAX_PATH] = L"", wszNow[MAX_PATH] = L"", wszLong[MAX_PATH + 10];
    const DWORD dwExpected = bAdministrator ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
    const DWORD dwRefused = bAdministrator ? ERROR_INVALID_PARAMETER : ERROR_ACCESS_DENIED;

    if (!OpenPrinterW(NULL, &hServer, NULL))
    {
        ok(FALSE, "OpenPrinterW failed with error %lu\n", GetLastError());
        return;
    }

    /* Everybody may read them */
    dwError = GetPrinterDataExW(hServer, NULL, SPLREG_DEFAULT_SPOOL_DIRECTORY, &dwType, (PBYTE)wszDirectory,
                                sizeof(wszDirectory), &cbDirectory);
    ok(dwError == ERROR_SUCCESS, "GetPrinterDataExW: error %lu\n", dwError);
    ok(dwType == REG_SZ, "Type %lu\n", dwType);
    if (dwError == ERROR_SUCCESS)
    {
        dwError = SetPrinterDataExW(hServer, NULL, SPLREG_DEFAULT_SPOOL_DIRECTORY, REG_SZ, (PBYTE)wszDirectory, cbDirectory);
        ok(dwError == dwExpected, "The same spool directory: error %lu\n", dwError);

        /* Not a string, an empty one, and one that leaves no room for the names of the files */
        dwError = SetPrinterDataExW(hServer, NULL, SPLREG_DEFAULT_SPOOL_DIRECTORY, REG_DWORD, (PBYTE)&dwType, sizeof(dwType));
        ok(dwError == dwRefused, "A number as spool directory: error %lu\n", dwError);
        dwError = SetPrinterDataExW(hServer, NULL, SPLREG_DEFAULT_SPOOL_DIRECTORY, REG_SZ, (PBYTE)L"", sizeof(WCHAR));
        ok(dwError == dwRefused, "An empty spool directory: error %lu\n", dwError);

        for (cbNeeded = 0; cbNeeded < _countof(wszLong) - 1; cbNeeded++)
            wszLong[cbNeeded] = L'x';
        wszLong[cbNeeded] = 0;
        CopyMemory(wszLong, L"C:\\", 3 * sizeof(WCHAR));
        dwError = SetPrinterDataExW(hServer, NULL, SPLREG_DEFAULT_SPOOL_DIRECTORY, REG_SZ, (PBYTE)wszLong, sizeof(wszLong));
        ok(dwError == dwRefused, "A long spool directory: error %lu\n", dwError);

        dwError = GetPrinterDataExW(hServer, NULL, SPLREG_DEFAULT_SPOOL_DIRECTORY, &dwType, (PBYTE)wszNow, sizeof(wszNow), &cbNeeded);
        ok(dwError == ERROR_SUCCESS, "GetPrinterDataExW: error %lu\n", dwError);
        ok(!lstrcmpW(wszNow, wszDirectory), "The spool directory changed from %ls to %ls\n", wszDirectory, wszNow);
    }

    dwError = GetPrinterDataExW(hServer, NULL, SPLREG_BEEP_ENABLED, &dwType, Beep, sizeof(Beep), &cbNeeded);
    if (dwError == ERROR_SUCCESS)
    {
        dwError = SetPrinterDataExW(hServer, NULL, SPLREG_BEEP_ENABLED, dwType, Beep, cbNeeded);
        ok(dwError == dwExpected, "BeepEnabled: error %lu\n", dwError);
    }

    /* This one is in another key */
    dwError = GetPrinterDataExW(hServer, NULL, SPLREG_EVENT_LOG, &dwType, Beep, sizeof(Beep), &cbNeeded);
    if (dwError == ERROR_SUCCESS)
    {
        dwError = SetPrinterDataExW(hServer, NULL, SPLREG_EVENT_LOG, dwType, Beep, cbNeeded);
        ok(dwError == dwExpected, "EventLog: error %lu\n", dwError);
    }

    ClosePrinter(hServer);
}

/* Jobs */

static PJOB_INFO_1W
ReadJob(HANDLE hPrinter, DWORD dwJobId)
{
    static union
    {
        JOB_INFO_1W Info;
        BYTE Buffer[4096];
    }
    Job;
    DWORD cbNeeded;

    ZeroMemory(&Job, sizeof(Job));
    if (GetJobW(hPrinter, dwJobId, 1, Job.Buffer, sizeof(Job.Buffer), &cbNeeded))
        return &Job.Info;

    ok(FALSE, "GetJobW(%lu) failed with error %lu\n", dwJobId, GetLastError());
    return NULL;
}

static DWORD
StartJob(HANDLE hPrinter)
{
    DOC_INFO_1W DocInfo = { (PWSTR)L"CallerChecks", NULL, (PWSTR)L"RAW" };
    DWORD dwJobId;

    dwJobId = StartDocPrinterW(hPrinter, 1, (PBYTE)&DocInfo);
    ok(dwJobId != 0, "StartDocPrinterW failed with error %lu\n", GetLastError());
    return dwJobId;
}

/* The user that submitted the job, without administrator rights */
static void
TestOwner(DWORD dwJobId)
{
    BOOL bResult;
    HANDLE hPrinter;
    PJOB_INFO_1W pJob;
    WCHAR wszUser[UNLEN + 1];

    ok(!IsAdministrator(), "The part runs as an administrator\n");
    if (!OpenPrinterW((PWSTR)SCRATCH_PRINTER, &hPrinter, NULL))
    {
        ok(FALSE, "OpenPrinterW failed with error %lu\n", GetLastError());
        return;
    }

    pJob = ReadJob(hPrinter, dwJobId);
    if (pJob)
    {
        StringCchCopyW(wszUser, _countof(wszUser), pJob->pUserName);
        pJob->pDocument = (PWSTR)L"Another document";
        pJob->pUserName = (PWSTR)L"Somebody";
        SetLastError(0xDEADBEEF);
        bResult = SetJobW(hPrinter, dwJobId, 1, (PBYTE)pJob, 0);
        ok(bResult, "SetJobW failed with error %lu\n", GetLastError());

        pJob = ReadJob(hPrinter, dwJobId);
        if (pJob)
        {
            ok(!lstrcmpW(pJob->pDocument, L"Another document"), "Document %ls\n", pJob->pDocument);
            ok(!lstrcmpW(pJob->pUserName, wszUser), "User %ls instead of %ls\n", pJob->pUserName, wszUser);
        }
    }

    /* Only the port monitor reports the end */
    SetLastError(0xDEADBEEF);
    bResult = SetJobW(hPrinter, dwJobId, 0, NULL, JOB_CONTROL_SENT_TO_PRINTER);
    ok(!bResult, "SetJobW(JOB_CONTROL_SENT_TO_PRINTER) succeeded\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "SetJobW(JOB_CONTROL_SENT_TO_PRINTER): error %lu\n", GetLastError());
    ReadJob(hPrinter, dwJobId);

    ClosePrinter(hPrinter);
}

/* Another user. This process has not called the spooler before, so its first call is already made as that user. */
static void
TestOtherUser(DWORD dwJobId)
{
    BOOL bResult;
    DWORD dwOwnJobId;
    HANDLE hOwn, hPrinter, hToken;
    PJOB_INFO_1W pJob;

    if (!LogonUserW(SCRATCH_USER, L".", SCRATCH_PWD, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &hToken))
    {
        skip("LogonUserW failed with error %lu\n", GetLastError());
        return;
    }
    if (!ImpersonateLoggedOnUser(hToken))
    {
        skip("ImpersonateLoggedOnUser failed with error %lu\n", GetLastError());
        CloseHandle(hToken);
        return;
    }

    if (!OpenPrinterW((PWSTR)SCRATCH_PRINTER, &hPrinter, NULL))
    {
        ok(FALSE, "OpenPrinterW failed with error %lu\n", GetLastError());
        goto Cleanup;
    }

    /* The spooler sees this user, and lets it change its own job */
    if (!OpenPrinterW((PWSTR)SCRATCH_PRINTER, &hOwn, NULL))
    {
        ok(FALSE, "OpenPrinterW failed with error %lu\n", GetLastError());
        ClosePrinter(hPrinter);
        goto Cleanup;
    }
    dwOwnJobId = StartJob(hOwn);
    if (dwOwnJobId)
    {
        pJob = ReadJob(hOwn, dwOwnJobId);
        ok(pJob && !lstrcmpiW(pJob->pUserName, SCRATCH_USER), "The job is one of %ls\n", pJob ? pJob->pUserName : NULL);
        SetLastError(0xDEADBEEF);
        bResult = SetJobW(hPrinter, dwOwnJobId, 0, NULL, JOB_CONTROL_DELETE);
        ok(bResult, "SetJobW(JOB_CONTROL_DELETE) of the own job failed with error %lu\n", GetLastError());
        AbortPrinter(hOwn);
    }
    ClosePrinter(hOwn);

    /* The job of the other user can be read and not be changed */
    pJob = ReadJob(hPrinter, dwJobId);
    if (pJob)
    {
        ok(lstrcmpiW(pJob->pUserName, SCRATCH_USER) != 0, "The job is one of this user\n");
        pJob->pDocument = (PWSTR)L"Changed";
        SetLastError(0xDEADBEEF);
        bResult = SetJobW(hPrinter, dwJobId, 1, (PBYTE)pJob, 0);
        ok(!bResult, "SetJobW of another user's job succeeded\n");
        ok(GetLastError() == ERROR_ACCESS_DENIED, "SetJobW of another user's job: error %lu\n", GetLastError());
    }

    SetLastError(0xDEADBEEF);
    bResult = SetJobW(hPrinter, dwJobId, 0, NULL, JOB_CONTROL_DELETE);
    ok(!bResult, "SetJobW(JOB_CONTROL_DELETE) of another user's job succeeded\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "SetJobW(JOB_CONTROL_DELETE) of another user's job: error %lu\n", GetLastError());

    pJob = ReadJob(hPrinter, dwJobId);
    if (pJob)
    {
        ok(!lstrcmpW(pJob->pDocument, L"CallerChecks"), "Document %ls\n", pJob->pDocument);
        ok(!(pJob->Status & JOB_STATUS_DELETING), "The job is being deleted\n");
    }
    ClosePrinter(hPrinter);

Cleanup:
    RevertToSelf();
    CloseHandle(hToken);
}

static void
TestJobs(void)
{
    CHAR szJobId[16];
    DWORD dwJobId, dwError;
    HANDLE hPrinter;
    USER_INFO_1 User = { 0 };

    if (!OpenPrinterW((PWSTR)SCRATCH_PRINTER, &hPrinter, NULL))
    {
        ok(FALSE, "OpenPrinterW failed with error %lu\n", GetLastError());
        return;
    }

    dwJobId = StartJob(hPrinter);
    if (!dwJobId)
    {
        ClosePrinter(hPrinter);
        return;
    }
    StringCchPrintfA(szJobId, _countof(szJobId), "%lu", dwJobId);

    NetUserDel(NULL, SCRATCH_USER);
    User.usri1_name = (PWSTR)SCRATCH_USER;
    User.usri1_password = (PWSTR)SCRATCH_PWD;
    User.usri1_priv = USER_PRIV_USER;
    User.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    dwError = NetUserAdd(NULL, 1, (PBYTE)&User, NULL);
    if (dwError == NERR_Success)
    {
        RunAsSelf("CallerChecks", "otheruser", szJobId);
        NetUserDel(NULL, SCRATCH_USER);
    }
    else
    {
        skip("NetUserAdd failed with error %lu\n", dwError);
    }

    RunAsStandardUser("CallerChecks", "owner", szJobId);

    ok(AbortPrinter(hPrinter), "AbortPrinter failed with error %lu\n", GetLastError());
    ClosePrinter(hPrinter);
}

/* DevModes */

static void
TestDevMode(void)
{
    BYTE Buffer[8192];
    DWORD cbNeeded, dwJobId, i;
    HANDLE hPrinter;
    PDEVMODEW pDevMode;
    PJOB_INFO_2W pJob = (PJOB_INFO_2W)Buffer;
    PRINTER_DEFAULTSW Defaults = { NULL, NULL, PRINTER_ACCESS_USE };

    pDevMode = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DEVMODEW) + DRIVER_EXTRA);
    if (!pDevMode)
        return;
    StringCchCopyW(pDevMode->dmDeviceName, _countof(pDevMode->dmDeviceName), L"CallerChecks");
    pDevMode->dmSpecVersion = DM_SPECVERSION;
    pDevMode->dmSize = sizeof(DEVMODEW);
    pDevMode->dmDriverExtra = DRIVER_EXTRA;
    pDevMode->dmFields = DM_COPIES;
    pDevMode->dmCopies = 3;
    for (i = 0; i < DRIVER_EXTRA; i++)
        ((PBYTE)(pDevMode + 1))[i] = (BYTE)(i + 1);
    Defaults.pDevMode = pDevMode;

    /* The jobs of the handle get all of it */
    SetLastError(0xDEADBEEF);
    if (OpenPrinterW((PWSTR)SCRATCH_PRINTER, &hPrinter, &Defaults))
    {
        dwJobId = StartJob(hPrinter);
        if (dwJobId)
        {
            if (GetJobW(hPrinter, dwJobId, 2, Buffer, sizeof(Buffer), &cbNeeded))
            {
                ok(pJob->pDevMode && pJob->pDevMode->dmSize == sizeof(DEVMODEW) &&
                   pJob->pDevMode->dmDriverExtra == DRIVER_EXTRA &&
                   !memcmp(pJob->pDevMode, pDevMode, sizeof(DEVMODEW) + DRIVER_EXTRA),
                   "The job has another DevMode\n");
            }
            else
            {
                ok(FALSE, "GetJobW failed with error %lu\n", GetLastError());
            }
            AbortPrinter(hPrinter);
        }
        ClosePrinter(hPrinter);
    }
    else
    {
        ok(FALSE, "OpenPrinterW failed with error %lu\n", GetLastError());
    }

    /* A zeroed DevMode is like none: the jobs get the one of the printer */
    ZeroMemory(pDevMode, sizeof(DEVMODEW) + DRIVER_EXTRA);
    SetLastError(0xDEADBEEF);
    if (OpenPrinterW((PWSTR)SCRATCH_PRINTER, &hPrinter, &Defaults))
    {
        dwJobId = StartJob(hPrinter);
        if (dwJobId)
        {
            if (GetJobW(hPrinter, dwJobId, 2, Buffer, sizeof(Buffer), &cbNeeded))
            {
                ok(pJob->pDevMode && pJob->pDevMode->dmSize >= FIELD_OFFSET(DEVMODEW, dmFields) + sizeof(DWORD),
                   "The job has no DevMode\n");
            }
            else
            {
                ok(FALSE, "GetJobW failed with error %lu\n", GetLastError());
            }
            AbortPrinter(hPrinter);
        }
        ClosePrinter(hPrinter);
    }
    else
    {
        ok(FALSE, "OpenPrinterW with a zeroed DevMode: error %lu\n", GetLastError());
    }

    /* A DevMode that ends before its fields */
    pDevMode->dmSize = FIELD_OFFSET(DEVMODEW, dmFields);
    pDevMode->dmDriverExtra = 0;
    SetLastError(0xDEADBEEF);
    if (OpenPrinterW((PWSTR)SCRATCH_PRINTER, &hPrinter, &Defaults))
    {
        ok(FALSE, "OpenPrinterW accepted a short DevMode\n");
        ClosePrinter(hPrinter);
    }
    else
    {
        ok(GetLastError() == ERROR_INVALID_PARAMETER, "OpenPrinterW with a short DevMode: error %lu\n", GetLastError());
    }

    HeapFree(GetProcessHeap(), 0, pDevMode);
}

static DWORD
OpenWithContainer(PDEVMODEW pDevMode, DWORD cbBuf)
{
    DWORD dwError;
    WINSPOOL_DEVMODE_CONTAINER Container = { cbBuf, (PBYTE)pDevMode };
    WINSPOOL_PRINTER_HANDLE hPrinter = NULL;

    RPC_CALL(dwError, _RpcOpenPrinter((WINSPOOL_HANDLE)SCRATCH_PRINTER, &hPrinter, NULL, &Container, PRINTER_ACCESS_USE));
    if (dwError == ERROR_SUCCESS && hPrinter)
    {
        DWORD dwCloseError;
        RPC_CALL(dwCloseError, _RpcClosePrinter(&hPrinter));
        ok(dwCloseError == ERROR_SUCCESS, "_RpcClosePrinter: error %lu\n", dwCloseError);
    }

    return dwError;
}

/* The sizes in a DevMode have to match the bytes that come with it, and announced information has to be there */
static void
TestContainers(void)
{
    static const WCHAR wszNoDoubleTerminator[] = { L'a', L'.', L'd', L'l', L'l', 0, L'b' };

    DWORD dwError;
    WINSPOOL_DEVMODE_CONTAINER NoDevMode = { 0, NULL };
    WINSPOOL_DOC_INFO_CONTAINER Doc = { 1, { NULL } };
    WINSPOOL_DRIVER_CONTAINER Driver = { 3, { NULL } };
    WINSPOOL_DRIVER_INFO_3 DriverInfo = { 0 };
    WINSPOOL_FORM_CONTAINER Form = { 1, { NULL } };
    WINSPOOL_JOB_CONTAINER Job = { 1, { NULL } };
    WINSPOOL_MONITOR_CONTAINER Monitor = { 2, { NULL } };
    WINSPOOL_PORT_CONTAINER Port = { 1, { NULL } };
    WINSPOOL_PORT_VAR_CONTAINER PortVar = { 0, NULL };
    WINSPOOL_PRINTER_HANDLE hPrinter = NULL;
    DWORD dwJobId = 0;
    struct
    {
        DEVMODEW DevMode;
        BYTE Extra[DRIVER_EXTRA];
    }
    Large;

    ZeroMemory(&Large, sizeof(Large));
    Large.DevMode.dmSpecVersion = DM_SPECVERSION;
    Large.DevMode.dmSize = sizeof(DEVMODEW);

    dwError = OpenWithContainer(&Large.DevMode, sizeof(DEVMODEW));
    ok(dwError == ERROR_SUCCESS, "All of the DevMode: error %lu\n", dwError);
    dwError = OpenWithContainer(&Large.DevMode, sizeof(DEVMODEW) + DRIVER_EXTRA);
    ok(dwError == ERROR_SUCCESS, "More than the DevMode: error %lu\n", dwError);
    dwError = OpenWithContainer(NULL, 0);
    ok(dwError == ERROR_SUCCESS, "No DevMode: error %lu\n", dwError);
    dwError = OpenWithContainer(&Large.DevMode, sizeof(DEVMODEW) - 4);
    ok(dwError == ERROR_INVALID_PARAMETER, "Less than the DevMode: error %lu\n", dwError);
    dwError = OpenWithContainer(&Large.DevMode, 4);
    ok(dwError == ERROR_INVALID_PARAMETER, "4 bytes of the DevMode: error %lu\n", dwError);
    Large.DevMode.dmDriverExtra = DRIVER_EXTRA;
    dwError = OpenWithContainer(&Large.DevMode, sizeof(DEVMODEW) + DRIVER_EXTRA);
    ok(dwError == ERROR_SUCCESS, "The DevMode with its driver data: error %lu\n", dwError);
    dwError = OpenWithContainer(&Large.DevMode, sizeof(DEVMODEW));
    ok(dwError == ERROR_INVALID_PARAMETER, "The DevMode without its driver data: error %lu\n", dwError);
    ZeroMemory(&Large, sizeof(Large));
    dwError = OpenWithContainer(&Large.DevMode, sizeof(DEVMODEW));
    ok(dwError == ERROR_SUCCESS, "A zeroed DevMode: error %lu\n", dwError);

    RPC_CALL(dwError, _RpcOpenPrinter((WINSPOOL_HANDLE)SCRATCH_PRINTER, &hPrinter, NULL, &NoDevMode, PRINTER_ACCESS_USE));
    ok(dwError == ERROR_SUCCESS, "_RpcOpenPrinter: error %lu\n", dwError);
    if (dwError == ERROR_SUCCESS)
    {
        RPC_CALL(dwError, _RpcAddForm(hPrinter, &Form));
        ok(dwError == ERROR_INVALID_PARAMETER, "_RpcAddForm: error %lu\n", dwError);
        RPC_CALL(dwError, _RpcSetForm(hPrinter, (WCHAR*)L"Letter", &Form));
        ok(dwError == ERROR_INVALID_PARAMETER, "_RpcSetForm: error %lu\n", dwError);
        RPC_CALL(dwError, _RpcStartDocPrinter(hPrinter, &Doc, &dwJobId));
        ok(dwError == ERROR_INVALID_PARAMETER, "_RpcStartDocPrinter: error %lu\n", dwError);
        RPC_CALL(dwError, _RpcSetJob(hPrinter, 1, &Job, 0));
        ok(dwError == ERROR_INVALID_PARAMETER, "_RpcSetJob: error %lu\n", dwError);
        RPC_CALL(dwError, _RpcClosePrinter(&hPrinter));
        ok(dwError == ERROR_SUCCESS, "_RpcClosePrinter: error %lu\n", dwError);
    }

    RPC_CALL(dwError, _RpcAddMonitor(NULL, &Monitor));
    ok(dwError == ERROR_INVALID_PARAMETER, "_RpcAddMonitor: error %lu\n", dwError);
    RPC_CALL(dwError, _RpcAddPortEx(NULL, &Port, &PortVar, (WCHAR*)L"Local Port"));
    ok(dwError == ERROR_INVALID_PARAMETER, "_RpcAddPortEx: error %lu\n", dwError);
    RPC_CALL(dwError, _RpcAddPrinterDriver(NULL, &Driver));
    ok(dwError == ERROR_INVALID_PARAMETER, "_RpcAddPrinterDriver: error %lu\n", dwError);
    RPC_CALL(dwError, _RpcAddPrinterDriverEx(NULL, &Driver, APD_COPY_ALL_FILES));
    ok(dwError == ERROR_INVALID_PARAMETER, "_RpcAddPrinterDriverEx: error %lu\n", dwError);

    /* A list of files that does not end within its characters */
    DriverInfo.pName = (WCHAR*)L"CallerChecks apitest driver";
    DriverInfo.pDriverPath = DriverInfo.pDataFile = DriverInfo.pConfigFile = (WCHAR*)L"apitest_none.dll";
    DriverInfo.pDependentFiles = (WCHAR*)wszNoDoubleTerminator;
    DriverInfo.cchDependentFiles = _countof(wszNoDoubleTerminator);
    Driver.DriverInfo.Level3 = &DriverInfo;
    RPC_CALL(dwError, _RpcAddPrinterDriverEx(NULL, &Driver, APD_COPY_ALL_FILES));
    ok(dwError == ERROR_INVALID_PARAMETER, "_RpcAddPrinterDriverEx without a double terminator: error %lu\n", dwError);

    /* The spooler still answers */
    ok(IsPortListed(L"LPT1:"), "LPT1: is not listed\n");
}

START_TEST(CallerChecks)
{
    HANDLE hPrinter;
    PCSTR pszArgument;
    PCSTR pszPart = GetTestPart(&pszArgument);

    if (pszPart)
    {
        if (!strcmp(pszPart, "settings"))
            TestSettings(FALSE);
        else if (!strcmp(pszPart, "owner"))
            TestOwner(strtoul(pszArgument, NULL, 10));
        else if (!strcmp(pszPart, "otheruser"))
            TestOtherUser(strtoul(pszArgument, NULL, 10));
        return;
    }

    if (!is_reactos() || !IsAdministrator())
    {
        skip("The test writes print server settings and calls the spooler of ReactOS directly\n");
        return;
    }

    TestSettings(TRUE);
    RunAsStandardUser("CallerChecks", "settings", "-");

    hPrinter = AddScratchPrinter(SCRATCH_PRINTER, L"FILE:");
    if (!hPrinter)
        return;

    TestDevMode();
    TestContainers();
    TestJobs();
    DeleteScratchPrinter(hPrinter);
}
