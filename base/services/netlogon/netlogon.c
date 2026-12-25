/*
 * PROJECT:     ReactOS NetLogon Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     NetLogon service RPC server
 * COPYRIGHT:   Eric Kohl 2019 <eric.kohl@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(netlogon);


/* GLOBALS ******************************************************************/

HINSTANCE hDllInstance;

static WCHAR ServiceName[] = L"netlogon";

static SERVICE_STATUS_HANDLE ServiceStatusHandle;
static SERVICE_STATUS ServiceStatus;


/* FUNCTIONS *****************************************************************/

static
VOID
UpdateServiceStatus(
    DWORD dwState,
    DWORD dwExitCode)
{
    ServiceStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    ServiceStatus.dwCurrentState = dwState;
    ServiceStatus.dwControlsAccepted = (dwState == SERVICE_RUNNING || dwState == SERVICE_PAUSED) ? SERVICE_ACCEPT_STOP : 0;
    ServiceStatus.dwWin32ExitCode = dwExitCode;
    ServiceStatus.dwServiceSpecificExitCode = 0;
    ServiceStatus.dwCheckPoint = 0;

    if (dwState == SERVICE_START_PENDING ||
        dwState == SERVICE_STOP_PENDING ||
        dwState == SERVICE_PAUSE_PENDING ||
        dwState == SERVICE_CONTINUE_PENDING)
        ServiceStatus.dwWaitHint = 10000;
    else
        ServiceStatus.dwWaitHint = 0;

    SetServiceStatus(ServiceStatusHandle,
                     &ServiceStatus);
}


static
DWORD
WINAPI
ServiceControlHandler(
    DWORD dwControl,
    DWORD dwEventType,
    LPVOID lpEventData,
    LPVOID lpContext)
{
    TRACE("ServiceControlHandler()\n");

    switch (dwControl)
    {
        case SERVICE_CONTROL_STOP:
            TRACE("  SERVICE_CONTROL_STOP received\n");
            UpdateServiceStatus(SERVICE_STOP_PENDING, ERROR_SUCCESS);
            /* The service lives in lsass.exe: only its interface goes, the LSA and SAM interfaces of the process
               keep listening */
            RpcServerUnregisterIf(logon_v1_0_s_ifspec, NULL, TRUE);
            UpdateServiceStatus(SERVICE_STOPPED, ERROR_SUCCESS);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_PAUSE:
            TRACE("  SERVICE_CONTROL_PAUSE received\n");
            UpdateServiceStatus(SERVICE_PAUSED, ERROR_SUCCESS);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_CONTINUE:
            TRACE("  SERVICE_CONTROL_CONTINUE received\n");
            UpdateServiceStatus(SERVICE_RUNNING, ERROR_SUCCESS);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_INTERROGATE:
            TRACE("  SERVICE_CONTROL_INTERROGATE received\n");
            SetServiceStatus(ServiceStatusHandle,
                             &ServiceStatus);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_SHUTDOWN:
            TRACE("  SERVICE_CONTROL_SHUTDOWN received\n");
            UpdateServiceStatus(SERVICE_STOPPED, ERROR_SUCCESS);
            return ERROR_SUCCESS;

        default :
            TRACE("  Control %lu received\n", dwControl);
            return ERROR_CALL_NOT_IMPLEMENTED;
    }
}


/* Whether the machine is in a domain: the primary domain has a SID then, a workgroup has none */
static
DWORD
IsDomainMember(
    _Out_ PBOOL pbMember)
{
    LSA_OBJECT_ATTRIBUTES ObjectAttributes = { sizeof(ObjectAttributes) };
    PPOLICY_PRIMARY_DOMAIN_INFO DomainInfo = NULL;
    LSA_HANDLE PolicyHandle;
    NTSTATUS Status;

    *pbMember = FALSE;

    Status = LsaOpenPolicy(NULL, &ObjectAttributes, POLICY_VIEW_LOCAL_INFORMATION, &PolicyHandle);
    if (Status != STATUS_SUCCESS)
        return LsaNtStatusToWinError(Status);

    Status = LsaQueryInformationPolicy(PolicyHandle, PolicyPrimaryDomainInformation, (PVOID*)&DomainInfo);
    LsaClose(PolicyHandle);
    if (Status != STATUS_SUCCESS)
        return LsaNtStatusToWinError(Status);

    *pbMember = (DomainInfo->Sid != NULL);
    LsaFreeMemory(DomainInfo);
    return ERROR_SUCCESS;
}


VOID WINAPI
NlNetlogonMain(
    _In_ INT ArgCount,
    _In_ PWSTR *ArgVector)
{
    DWORD dwError;
    BOOL bMember;

    UNREFERENCED_PARAMETER(ArgCount);
    UNREFERENCED_PARAMETER(ArgVector);

    TRACE("NlNetlogonMain(%d %p)\n", ArgCount, ArgVector);

    ServiceStatusHandle = RegisterServiceCtrlHandlerExW(ServiceName,
                                                        ServiceControlHandler,
                                                        NULL);
    if (!ServiceStatusHandle)
    {
        ERR("RegisterServiceCtrlHandlerExW() failed! (Error %lu)\n", GetLastError());
        return;
    }

    UpdateServiceStatus(SERVICE_START_PENDING, ERROR_SUCCESS);

    dwError = IsDomainMember(&bMember);
    if (dwError != ERROR_SUCCESS)
    {
        ERR("Service stopped (dwError: %lu)\n", dwError);
        UpdateServiceStatus(SERVICE_STOPPED, dwError);
        return;
    }

    /* Windows 10 in no domain: the start succeeds, and the service is stopped with the exit code 0 */
    if (!bMember)
    {
        TRACE("The machine is in no domain\n");
        UpdateServiceStatus(SERVICE_STOPPED, ERROR_SUCCESS);
        return;
    }

    /* The interface is there when the service runs, so that a stop always finds it */
    dwError = StartRpcServer();
    if (dwError != ERROR_SUCCESS)
    {
        ERR("Service stopped (dwError: %lu)\n", dwError);
        UpdateServiceStatus(SERVICE_STOPPED, dwError);
        return;
    }

    UpdateServiceStatus(SERVICE_RUNNING, ERROR_SUCCESS);
}


BOOL
WINAPI
DllMain(
    _In_ HINSTANCE hinstDLL,
    _In_ DWORD fdwReason,
    _In_ PVOID pvReserved)
{
    UNREFERENCED_PARAMETER(pvReserved);

    switch (fdwReason)
    {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hinstDLL);
            hDllInstance = hinstDLL;
            break;

        case DLL_PROCESS_DETACH:
            break;
    }

    return TRUE;
}

/* EOF */
