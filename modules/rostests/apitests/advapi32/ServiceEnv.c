/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         Test for service process environment block
 * PROGRAMMER:      Hermes Belusca-Maito
 */

#include "precomp.h"
#include <userenv.h>

#include "svchlp.h"

/*
 * A service of LocalService or NetworkService cannot report through the pipe of the tester (it gives those
 * accounts no access): the checks count their failures, and the service ends with that number as its
 * service-specific exit code, which the tester reads.
 */
static LONG ServiceFailures;

static void
service_checked(int cnd, const char *msg, ...)
{
    va_list valist;
    char buf[512];

    va_start(valist, msg);
    StringCbVPrintfA(buf, sizeof(buf), msg, valist);
    va_end(valist);

    if (!cnd)
        InterlockedIncrement(&ServiceFailures);
    (service_ok)(cnd, "%s", buf);
}
#define service_ok service_checked

/*
 * A LocalSystem service runs with LocalSystem's own profile in its environment.
 * Measured on Windows Server 2022: USERPROFILE C:\Windows\system32\config\systemprofile,
 * APPDATA and LOCALAPPDATA its AppData\Roaming and AppData\Local, TEMP and TMP %SystemRoot%\TEMP.
 */
static void
check_service_variable(PCWSTR Name, PCWSTR Expected)
{
    WCHAR Value[MAX_PATH], LongValue[MAX_PATH], LongExpected[MAX_PATH];
    DWORD dwSize = GetEnvironmentVariableW(Name, Value, ARRAYSIZE(Value));

    service_ok(dwSize != 0 && dwSize < ARRAYSIZE(Value), "%S not set (%lu)\n", Name, GetLastError());
    if (dwSize == 0 || dwSize >= ARRAYSIZE(Value))
        return;
    /* TEMP is kept in its short form */
    if (!GetLongPathNameW(Value, LongValue, ARRAYSIZE(LongValue)))
        StringCchCopyW(LongValue, ARRAYSIZE(LongValue), Value);
    if (!GetLongPathNameW(Expected, LongExpected, ARRAYSIZE(LongExpected)))
        StringCchCopyW(LongExpected, ARRAYSIZE(LongExpected), Expected);
    service_ok(_wcsicmp(LongValue, LongExpected) == 0, "%S is '%S', expected '%S'\n", Name, Value, Expected);
}

/* The account of the service: its user is one of the well-known SIDs */
static BOOL
service_runs_as(WELL_KNOWN_SID_TYPE Type)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    HANDLE hToken;
    DWORD dwSize;
    BOOL Result = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
        return FALSE;
    if (GetTokenInformation(hToken, TokenUser, Buffer, sizeof(Buffer), &dwSize))
        Result = IsWellKnownSid(((PTOKEN_USER)Buffer)->User.Sid, Type);
    CloseHandle(hToken);
    return Result;
}

/*
 * LocalService and NetworkService blocks (measured on Windows Server 2022): no HOMEDRIVE and HOMEPATH;
 * NetworkService is the computer as LocalSystem is: USERNAME is the computer name and a dollar sign,
 * USERDOMAIN the workgroup or domain name; LocalService stays LOCAL SERVICE of NT AUTHORITY.
 */
static void
check_service_account_variables(BOOL NetworkService)
{
    WCHAR Value[MAX_PATH] = L"";
    DWORD dwSize, dwLength = ARRAYSIZE(Value);

    service_ok(GetEnvironmentVariableW(L"HOMEDRIVE", Value, ARRAYSIZE(Value)) == 0,
               "HOMEDRIVE is set to '%S'\n", Value);
    Value[0] = UNICODE_NULL;
    service_ok(GetEnvironmentVariableW(L"HOMEPATH", Value, ARRAYSIZE(Value)) == 0,
               "HOMEPATH is set to '%S'\n", Value);
    Value[0] = UNICODE_NULL;

    if (NetworkService)
    {
        if (GetComputerNameW(Value, &dwLength))
        {
            StringCchCatW(Value, ARRAYSIZE(Value), L"$");
            check_service_variable(L"USERNAME", Value);
        }
        dwSize = GetEnvironmentVariableW(L"USERDOMAIN", Value, ARRAYSIZE(Value));
        service_ok(dwSize != 0 && dwSize < ARRAYSIZE(Value) && _wcsicmp(Value, L"NT AUTHORITY") != 0,
                   "USERDOMAIN is '%S'\n", dwSize ? Value : L"(none)");
    }
    else
    {
        check_service_variable(L"USERNAME", L"LOCAL SERVICE");
        check_service_variable(L"USERDOMAIN", L"NT AUTHORITY");
    }
}

static void
check_localsystem_profile_variables(void)
{
    WCHAR Profile[MAX_PATH], Expected[MAX_PATH];
    DWORD dwSize = ARRAYSIZE(Profile);
    HANDLE hToken;

    if (service_runs_as(WinLocalServiceSid))
    {
        check_service_account_variables(FALSE);
        return;
    }
    if (service_runs_as(WinNetworkServiceSid))
    {
        check_service_account_variables(TRUE);
        return;
    }

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
    {
        service_ok(FALSE, "OpenProcessToken failed: %lu\n", GetLastError());
        return;
    }
    if (!GetUserProfileDirectoryW(hToken, Profile, &dwSize))
    {
        service_ok(FALSE, "GetUserProfileDirectoryW failed: %lu\n", GetLastError());
        CloseHandle(hToken);
        return;
    }
    CloseHandle(hToken);

    check_service_variable(L"USERPROFILE", Profile);
    StringCchPrintfW(Expected, ARRAYSIZE(Expected), L"%s\\AppData\\Roaming", Profile);
    check_service_variable(L"APPDATA", Expected);
    StringCchPrintfW(Expected, ARRAYSIZE(Expected), L"%s\\AppData\\Local", Profile);
    check_service_variable(L"LOCALAPPDATA", Expected);
    ExpandEnvironmentStringsW(L"%SystemRoot%\\TEMP", Expected, ARRAYSIZE(Expected));
    check_service_variable(L"TEMP", Expected);
    check_service_variable(L"TMP", Expected);

    /* LocalSystem is the computer: USERNAME is the computer name and a dollar sign, USERDOMAIN the workgroup
     * or domain name (measured on Windows Server 2022) */
    dwSize = ARRAYSIZE(Profile);
    if (GetComputerNameW(Profile, &dwSize))
    {
        StringCchCatW(Profile, ARRAYSIZE(Profile), L"$");
        check_service_variable(L"USERNAME", Profile);
    }
    else
    {
        service_ok(FALSE, "GetComputerNameW failed: %lu\n", GetLastError());
    }
    dwSize = GetEnvironmentVariableW(L"USERDOMAIN", Expected, ARRAYSIZE(Expected));
    service_ok(dwSize != 0 && dwSize < ARRAYSIZE(Expected) && _wcsicmp(Expected, L"NT AUTHORITY") != 0,
               "USERDOMAIN is '%S'\n", dwSize ? Expected : L"(none)");
}


/*** Service part of the test ***/

static SERVICE_STATUS_HANDLE status_handle;

static void
report_service_status(DWORD dwCurrentState,
                      DWORD dwWin32ExitCode,
                      DWORD dwWaitHint)
{
    BOOL res;
    SERVICE_STATUS status;

    status.dwServiceType   = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState  = dwCurrentState;
    status.dwWin32ExitCode = dwWin32ExitCode;
    status.dwWaitHint      = dwWaitHint;

    status.dwServiceSpecificExitCode = 0;
    if (dwCurrentState == SERVICE_STOPPED && ServiceFailures != 0)
    {
        status.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
        status.dwServiceSpecificExitCode = ServiceFailures;
    }
    status.dwCheckPoint              = 0;

    if ( (dwCurrentState == SERVICE_START_PENDING) ||
         (dwCurrentState == SERVICE_STOP_PENDING)  ||
         (dwCurrentState == SERVICE_STOPPED) )
    {
        status.dwControlsAccepted = 0;
    }
    else
    {
        status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    }

#if 0
    if ( (dwCurrentState == SERVICE_RUNNING) || (dwCurrentState == SERVICE_STOPPED) )
        status.dwCheckPoint = 0;
    else
        status.dwCheckPoint = dwCheckPoint++;
#endif

    res = SetServiceStatus(status_handle, &status);
    service_ok(res, "SetServiceStatus(%d) failed: %lu\n", dwCurrentState, GetLastError());
}

static VOID WINAPI service_handler(DWORD ctrl)
{
    switch(ctrl)
    {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        report_service_status(SERVICE_STOP_PENDING, NO_ERROR, 0);
    default:
        report_service_status(SERVICE_RUNNING, NO_ERROR, 0);
    }
}

static void WINAPI
service_main(DWORD dwArgc, LPWSTR* lpszArgv)
{
    // SERVICE_STATUS_HANDLE status_handle;
    LPWSTR lpEnvironment, lpEnvStr;
    DWORD dwSize;
    PTEB Teb;

    UNREFERENCED_PARAMETER(dwArgc);
    UNREFERENCED_PARAMETER(lpszArgv);

    /* Register our service for control (lpszArgv[0] holds the service name) */
    status_handle = RegisterServiceCtrlHandlerW(lpszArgv[0], service_handler);
    service_ok(status_handle != NULL, "RegisterServiceCtrlHandler failed: %lu\n", GetLastError());
    if (!status_handle)
        return;

    /* Report SERVICE_RUNNING status */
    report_service_status(SERVICE_RUNNING, NO_ERROR, 4000);

    /* Display our current environment for informative purposes */
    lpEnvironment = GetEnvironmentStringsW();
    lpEnvStr = lpEnvironment;
    while (*lpEnvStr)
    {
        service_trace("%S\n", lpEnvStr);
        lpEnvStr += wcslen(lpEnvStr) + 1;
    }
    FreeEnvironmentStringsW(lpEnvironment);

    /* Check the presence of the user-related environment variables */
    dwSize = GetEnvironmentVariableW(L"ALLUSERSPROFILE", NULL, 0);
    service_ok(dwSize != 0, "ALLUSERSPROFILE envvar not found, or GetEnvironmentVariableW failed: %lu\n", GetLastError());
    dwSize = GetEnvironmentVariableW(L"USERPROFILE", NULL, 0);
    service_ok(dwSize != 0, "USERPROFILE envvar not found, or GetEnvironmentVariableW failed: %lu\n", GetLastError());
#if 0 // May not always exist
    dwSize = GetEnvironmentVariableW(L"USERNAME", NULL, 0);
    service_ok(dwSize != 0, "USERNAME envvar not found, or GetEnvironmentVariableW failed: %lu\n", GetLastError());
#endif
    check_localsystem_profile_variables();

    Teb = NtCurrentTeb();
    service_ok(Teb->SubProcessTag != 0, "SubProcessTag is not defined!\n");
    if (Teb->SubProcessTag != 0)
    {
        ULONG (NTAPI *_I_QueryTagInformation)(PVOID, DWORD, PVOID) = (PVOID)GetProcAddress(GetModuleHandle("advapi32.dll"), "I_QueryTagInformation");
        if (_I_QueryTagInformation != NULL)
        {
            /* IN/OUT parameter structure for I_QueryTagInformation() function
             * See: https://wj32.org/wp/2010/03/30/howto-use-i_querytaginformation/
             * See: https://github.com/processhacker/processhacker/blob/master/phnt/include/subprocesstag.h
             */
            struct
            {
                ULONG ProcessId;
                PVOID ServiceTag;
                ULONG TagType;
                PWSTR Buffer;
            } ServiceQuery;

            /* Set our input parameters */
            ServiceQuery.ProcessId = GetCurrentProcessId();
            ServiceQuery.ServiceTag = Teb->SubProcessTag;
            ServiceQuery.TagType = 0;
            ServiceQuery.Buffer = NULL;
            /* Call ADVAPI32 to query the correctness of our tag */
            _I_QueryTagInformation(NULL, 1, &ServiceQuery);

            /* If buffer is not NULL, call succeed */
            if (ServiceQuery.Buffer != NULL)
            {
                /* It should match our service name */
                service_ok(wcscmp(lpszArgv[0], ServiceQuery.Buffer) == 0, "Mismatching info: %S - %S\n", lpszArgv[0], ServiceQuery.Buffer);
                service_ok(ServiceQuery.TagType == 1, "Invalid tag type: %x\n", ServiceQuery.TagType);
                LocalFree(ServiceQuery.Buffer);
            }
        }
    }

    /* Work is done */
    report_service_status(SERVICE_STOPPED, NO_ERROR, 0);
}

static BOOL start_service(PCSTR service_nameA, PCWSTR service_nameW)
{
    BOOL res;

    SERVICE_TABLE_ENTRYW servtbl[] =
    {
        { (PWSTR)service_nameW, service_main },
        { NULL, NULL }
    };

    res = StartServiceCtrlDispatcherW(servtbl);
    service_ok(res, "StartServiceCtrlDispatcherW failed: %lu\n", GetLastError());
    return res;
}


/*** Tester part of the test ***/

static void
my_test_server(PCSTR service_nameA,
               PCWSTR service_nameW,
               void *param)
{
    BOOL res;
    SC_HANDLE hSC = NULL;
    SC_HANDLE hService = NULL;
    SERVICE_STATUS ServiceStatus;

    /* Open the SCM */
    hSC = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!hSC)
    {
        skip("OpenSCManagerW failed with error %lu!\n", GetLastError());
        return;
    }

    /* Create ourselves as a service running in the account of the test: the default LocalSystem
     * account (param NULL), or the account named by param */
    hService = register_service_exW(hSC, L"ServiceEnv", service_nameW, NULL,
                                    SERVICE_ALL_ACCESS,
                                    param ? SERVICE_WIN32_OWN_PROCESS
                                          : SERVICE_WIN32_OWN_PROCESS | SERVICE_INTERACTIVE_PROCESS,
                                    SERVICE_DEMAND_START,
                                    SERVICE_ERROR_IGNORE,
                                    NULL, NULL, NULL,
                                    param, NULL);
    if (!hService)
    {
        skip("CreateServiceW failed with error %lu!\n", GetLastError());
        goto Cleanup;
    }

    /* Start it */
    if (!StartServiceW(hService, 0, NULL))
    {
        skip("StartServiceW failed with error %lu!\n", GetLastError());
        goto Cleanup;
    }

    /* Wait for the service to stop by itself */
    do
    {
        Sleep(100);
        ZeroMemory(&ServiceStatus, sizeof(ServiceStatus));
        res = QueryServiceStatus(hService, &ServiceStatus);
    } while (res && ServiceStatus.dwCurrentState != SERVICE_STOPPED);
    ok(res, "QueryServiceStatus failed: %lu\n", GetLastError());
    ok(ServiceStatus.dwCurrentState == SERVICE_STOPPED, "ServiceStatus.dwCurrentState = %lx\n", ServiceStatus.dwCurrentState);
    ok(ServiceStatus.dwWin32ExitCode == NO_ERROR, "the service reported %lu failed checks (exit code %lu)\n",
       ServiceStatus.dwServiceSpecificExitCode, ServiceStatus.dwWin32ExitCode);

    /* Be sure the service is really stopped */
    res = ControlService(hService, SERVICE_CONTROL_STOP, &ServiceStatus);
    if (!res && ServiceStatus.dwCurrentState != SERVICE_STOPPED &&
        ServiceStatus.dwCurrentState != SERVICE_STOP_PENDING &&
        GetLastError() != ERROR_SERVICE_NOT_ACTIVE)
    {
        skip("ControlService failed with error %lu!\n", GetLastError());
        goto Cleanup;
    }

    /* A service that could not reach the pipe leaves the pipe thread waiting for a client: be that client */
    if (param)
    {
        HANDLE hPipe;
        WCHAR PipeName[100];

        StringCbPrintfW(PipeName, sizeof(PipeName), L"\\\\.\\pipe\\%ls_pipe", service_nameW);
        hPipe = CreateFileW(PipeName, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hPipe != INVALID_HANDLE_VALUE)
            CloseHandle(hPipe);
    }

#if 0
    trace("Service stopped. Going to restart it...\n");

    /* Now change the service configuration to make it start under the NetworkService account */
    if (!ChangeServiceConfigW(hService,
                              SERVICE_NO_CHANGE,
                              SERVICE_NO_CHANGE,
                              SERVICE_NO_CHANGE,
                              NULL, NULL, NULL, NULL,
                              L"NT AUTHORITY\\NetworkService", L"",
                              NULL))
    {
        skip("ChangeServiceConfigW failed with error %lu!\n", GetLastError());
        goto Cleanup;
    }

    /* Start it */
    if (!StartServiceW(hService, 0, NULL))
    {
        skip("StartServiceW failed with error %lu!\n", GetLastError());
        goto Cleanup;
    }

    /* Wait for the service to stop by itself */
    do
    {
        Sleep(100);
        ZeroMemory(&ServiceStatus, sizeof(ServiceStatus));
        res = QueryServiceStatus(hService, &ServiceStatus);
    } while (res && ServiceStatus.dwCurrentState != SERVICE_STOPPED);
    ok(res, "QueryServiceStatus failed: %lu\n", GetLastError());
    ok(ServiceStatus.dwCurrentState == SERVICE_STOPPED, "ServiceStatus.dwCurrentState = %lx\n", ServiceStatus.dwCurrentState);

    /* Be sure the service is really stopped */
    res = ControlService(hService, SERVICE_CONTROL_STOP, &ServiceStatus);
    if (!res && ServiceStatus.dwCurrentState != SERVICE_STOPPED &&
        ServiceStatus.dwCurrentState != SERVICE_STOP_PENDING &&
        GetLastError() != ERROR_SERVICE_NOT_ACTIVE)
    {
        skip("ControlService failed with error %lu!\n", GetLastError());
        goto Cleanup;
    }
#endif

Cleanup:
    if (hService)
    {
        res = DeleteService(hService);
        ok(res, "DeleteService failed: %lu\n", GetLastError());
        CloseServiceHandle(hService);
    }

    if (hSC)
        CloseServiceHandle(hSC);
}

START_TEST(ServiceEnv)
{
    int argc;
    char** argv;
    PTEB Teb;

    /* Check whether this test is started as a separated service process */
    argc = winetest_get_mainargs(&argv);
    if (argc >= 3)
    {
        service_process(start_service, argc, argv);
        return;
    }

    Teb = NtCurrentTeb();
    ok(Teb->SubProcessTag == 0, "SubProcessTag is defined: %p\n", Teb->SubProcessTag);

    /* We are started as the real test: a service of LocalSystem, of LocalService and of NetworkService */
    test_runner(my_test_server, NULL);
    test_runner(my_test_server, L"NT AUTHORITY\\LocalService");
    test_runner(my_test_server, L"NT AUTHORITY\\NetworkService");
    // trace("Returned from test_runner\n");
}
