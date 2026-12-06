/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS net command
 * FILE:            base/applications/network/net/cmdStop.c
 * PURPOSE:
 *
 * PROGRAMMERS:     Magnus Olsen (greatlord@reactos.org)
 */

#include "net.h"

/*
 * NET STOP service /Y: stop the active services that depend on the service
 * first (without /Y they keep it from stopping). A dependent that depends on
 * others is stopped after its own dependents. Returns an error code.
 */
static DWORD
StopDependentServices(SC_HANDLE hManager, SC_HANDLE hService, UINT uDepth)
{
    LPENUM_SERVICE_STATUSW pDependents = NULL;
    DWORD cbNeeded = 0, cServices = 0, i;
    DWORD dwError = ERROR_SUCCESS;

    /* A chain of dependencies is short and never loops */
    if (uDepth > 8)
        return ERROR_SUCCESS;

    if (EnumDependentServicesW(hService, SERVICE_ACTIVE, NULL, 0, &cbNeeded, &cServices))
        return ERROR_SUCCESS;   /* No active dependent service */
    if (GetLastError() != ERROR_MORE_DATA)
        return GetLastError();

    pDependents = HeapAlloc(GetProcessHeap(), 0, cbNeeded);
    if (pDependents == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    if (!EnumDependentServicesW(hService, SERVICE_ACTIVE, pDependents, cbNeeded, &cbNeeded, &cServices))
    {
        dwError = GetLastError();
        goto done;
    }

    for (i = 0; i < cServices; i++)
    {
        SC_HANDLE hDependent;
        SERVICE_STATUS ServiceStatus;
        DWORD dwStartTick;

        hDependent = OpenServiceW(hManager,
                                  pDependents[i].lpServiceName,
                                  SERVICE_STOP | SERVICE_QUERY_STATUS | SERVICE_ENUMERATE_DEPENDENTS);
        if (hDependent == NULL)
        {
            dwError = GetLastError();
            break;
        }

        dwError = StopDependentServices(hManager, hDependent, uDepth + 1);
        if (dwError == ERROR_SUCCESS)
        {
            PrintMessageStringV(3527, pDependents[i].lpDisplayName);
            if (!ControlService(hDependent, SERVICE_CONTROL_STOP, &ServiceStatus) &&
                GetLastError() != ERROR_SERVICE_NOT_ACTIVE)
            {
                dwError = GetLastError();
                ConPuts(StdOut, L"\n");
            }
            else
            {
                dwStartTick = GetTickCount();
                while (QueryServiceStatus(hDependent, &ServiceStatus) &&
                       ServiceStatus.dwCurrentState != SERVICE_STOPPED &&
                       GetTickCount() - dwStartTick < 30000)
                {
                    ConPuts(StdOut, L".");
                    Sleep(500);
                }
                ConPuts(StdOut, L"\n");
                if (ServiceStatus.dwCurrentState == SERVICE_STOPPED)
                {
                    PrintMessageStringV(3529, pDependents[i].lpDisplayName);
                    ConPuts(StdOut, L"\n");
                }
                else
                {
                    PrintMessageStringV(3528, pDependents[i].lpDisplayName);
                    ConPuts(StdOut, L"\n");
                    dwError = ERROR_SERVICE_REQUEST_TIMEOUT;
                }
            }
        }

        CloseServiceHandle(hDependent);
        if (dwError != ERROR_SUCCESS)
            break;
    }

done:
    HeapFree(GetProcessHeap(), 0, pDependents);
    return dwError;
}

INT cmdStop(INT argc, WCHAR **argv)
{
    SC_HANDLE hManager = NULL;
    SC_HANDLE hService = NULL;
    SERVICE_STATUS ServiceStatus;
    SERVICE_STATUS_PROCESS Status;
    PCWSTR pszServiceName = NULL;
    WCHAR szKeyName[257];
    PWSTR pszDisplayName = NULL;
    DWORD dwSize, dwCheckPoint, dwWait, dwStartTick;
    DWORD dwAccess = SERVICE_STOP | SERVICE_QUERY_STATUS;
    DWORD dwError = ERROR_SUCCESS;
    BOOL bStopDependents = FALSE;
    INT nError = 0;
    INT i;

    for (i = 2; i < argc; i++)
    {
        if (_wcsicmp(argv[i], L"/help") == 0)
        {
            PrintMessageString(4381);
            ConPuts(StdOut, L"\n");
            PrintNetMessage(MSG_STOP_SYNTAX);
            PrintNetMessage(MSG_STOP_HELP);
            return 1;
        }
        else if ((_wcsicmp(argv[i], L"/y") == 0) || (_wcsicmp(argv[i], L"/yes") == 0))
        {
            /* Stop the services that depend on it too, without asking */
            bStopDependents = TRUE;
        }
        else if (pszServiceName == NULL)
        {
            pszServiceName = argv[i];
        }
        else
        {
            pszServiceName = NULL;
            break;
        }
    }

    if (pszServiceName == NULL)
    {
        PrintMessageString(4381);
        ConPuts(StdOut, L"\n");
        PrintNetMessage(MSG_STOP_SYNTAX);
        return 1;
    }

    hManager = OpenSCManagerW(NULL,
                              SERVICES_ACTIVE_DATABASE,
                              SC_MANAGER_CONNECT);
    if (hManager == NULL)
    {
        dwError = GetLastError();
        nError = 1;
        goto done;
    }

    if (bStopDependents)
        dwAccess |= SERVICE_ENUMERATE_DEPENDENTS;

    hService = OpenServiceW(hManager, pszServiceName, dwAccess);
    if (hService == NULL && GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST)
    {
        /* The service may be named by its display name (NET STOP WORKSTATION) */
        dwSize = ARRAYSIZE(szKeyName);
        if (GetServiceKeyNameW(hManager, pszServiceName, szKeyName, &dwSize))
        {
            pszServiceName = szKeyName;
            hService = OpenServiceW(hManager, pszServiceName, dwAccess);
        }
        else if (GetLastError() == ERROR_INSUFFICIENT_BUFFER)
        {
            /* Longer than any key name: not a name of an installed service */
            SetLastError(ERROR_SERVICE_DOES_NOT_EXIST);
        }
    }
    if (hService == NULL)
    {
        dwError = GetLastError();
        nError = 1;
        goto done;
    }

    if (bStopDependents)
    {
        dwError = StopDependentServices(hManager, hService, 0);
        if (dwError != ERROR_SUCCESS)
        {
            nError = 1;
            goto done;
        }
    }

    if (!ControlService(hService, SERVICE_CONTROL_STOP, &ServiceStatus))
    {
        dwError = GetLastError();
        nError = 1;
        goto done;
    }

    dwSize = 0;
    GetServiceDisplayNameW(hManager, pszServiceName, NULL, &dwSize);
    pszDisplayName = HeapAlloc(GetProcessHeap(), 0, (dwSize + 1) * sizeof(WCHAR));
    if (pszDisplayName != NULL)
    {
        dwSize++;
        if (!GetServiceDisplayNameW(hManager, pszServiceName, pszDisplayName, &dwSize))
        {
            HeapFree(GetProcessHeap(), 0, pszDisplayName);
            pszDisplayName = NULL;
        }
    }

    PrintMessageStringV(3527, pszDisplayName ? pszDisplayName : pszServiceName);

    /* Wait until the service has stopped, as long as it makes progress (its wait hint allows) */
    dwStartTick = GetTickCount();
    dwCheckPoint = 0;
    for (;;)
    {
        ConPuts(StdOut, L".");

        if (!QueryServiceStatusEx(hService, SC_STATUS_PROCESS_INFO, (LPBYTE)&Status,
                                  sizeof(Status), &dwSize))
        {
            dwError = GetLastError();
            ConPuts(StdOut, L"\n");
            nError = 1;
            goto done;
        }

        if (Status.dwCurrentState == SERVICE_STOPPED)
            break;

        if (Status.dwCheckPoint != dwCheckPoint)
        {
            dwCheckPoint = Status.dwCheckPoint;
            dwStartTick = GetTickCount();
        }
        else if (GetTickCount() - dwStartTick > max(Status.dwWaitHint, 30000))
        {
            break;
        }

        dwWait = Status.dwWaitHint / 10;
        Sleep(min(max(dwWait, 250), 1000));
    }
    ConPuts(StdOut, L"\n");

    if (Status.dwCurrentState == SERVICE_STOPPED)
    {
        PrintMessageStringV(3529, pszDisplayName ? pszDisplayName : pszServiceName);
        ConPuts(StdOut, L"\n");
    }
    else
    {
        PrintMessageStringV(3528, pszDisplayName ? pszDisplayName : pszServiceName);
        ConPuts(StdOut, L"\n");
        PrintErrorMessage(NERR_ServiceCtlTimeout);
        nError = 2;
    }

done:
    if (pszDisplayName != NULL)
        HeapFree(GetProcessHeap(), 0, pszDisplayName);

    if (hService != NULL)
        CloseServiceHandle(hService);

    if (hManager != NULL)
        CloseServiceHandle(hManager);

    if (dwError == ERROR_SERVICE_DOES_NOT_EXIST)
        dwError = NERR_BadServiceName;

    if (dwError != ERROR_SUCCESS)
    {
        PrintErrorMessage(dwError);
        nError = 2;
    }

    return nError;
}
