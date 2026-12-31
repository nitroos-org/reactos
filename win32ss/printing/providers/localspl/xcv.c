/*
 * PROJECT:     ReactOS Print Spooler Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Xcv* functions
 * COPYRIGHT:   Copyright 2020 ReactOS
 */

#include "precomp.h"

// The handle of the Print Monitor was opened with the rights that the caller of OpenPrinter was granted (see
// _LocalOpenXcvHandle): the Print Monitor checks them for the commands that change something.
static DWORD
_HandleAddPort(HANDLE hXcv, PBYTE pInputData, DWORD cbInputData, PDWORD pcbOutputNeeded, DWORD* pdwStatus)
{
    DWORD res = ERROR_INVALID_PARAMETER;
    PLOCAL_PRINT_MONITOR pPrintMonitor;
    PLOCAL_XCV_HANDLE pXcv;
    PLOCAL_HANDLE pHandle = (PLOCAL_HANDLE)hXcv;
    PWSTR pPortName = (PWSTR)pInputData;

    FIXME("LocalXcvAddPort : %s\n", debugstr_w( pPortName ) );

    // Check if this is a printer handle.
    if (pHandle->HandleType != HandleType_Xcv)
    {
        ERR("LocalXcvAddPort : Invalid XCV Handle\n");
        res = ERROR_INVALID_HANDLE;
        goto Cleanup;
    }

    pXcv = (PLOCAL_XCV_HANDLE)pHandle->pSpecificHandle;

    pPrintMonitor = pXcv->pPrintMonitor;
    if (!pPrintMonitor )
    {
        res = ERROR_INVALID_PARAMETER;
        goto Cleanup;
    }

    // Sanity checks
    if (!pInputData || !pcbOutputNeeded)
    {
        res = ERROR_INVALID_PARAMETER;
        goto Cleanup;
    }

    // This action can only happen at SERVER_ACCESS_ADMINISTER access level.
    if (!(pXcv->GrantedAccess & SERVER_ACCESS_ADMINISTER))
    {
        res = ERROR_ACCESS_DENIED;
        goto Cleanup;
    }

    // The handle keeps the monitor loaded.
    if ( pPrintMonitor->bIsLevel2 && ((PMONITOR2)pPrintMonitor->pMonitor)->pfnXcvDataPort )
    {
        res = ((PMONITOR2)pPrintMonitor->pMonitor)->pfnXcvDataPort(pXcv->hXcv, L"AddPort", pInputData, cbInputData, NULL, 0, pcbOutputNeeded);
    }
    else if ( !pPrintMonitor->bIsLevel2 && ((LPMONITOREX)pPrintMonitor->pMonitor)->Monitor.pfnXcvDataPort )
    {
        res = ((LPMONITOREX)pPrintMonitor->pMonitor)->Monitor.pfnXcvDataPort(pXcv->hXcv, L"AddPort", pInputData, cbInputData, NULL, 0, pcbOutputNeeded);
    }

    if ( res == ERROR_SUCCESS && !PortExists( pPortName ) )
    {
        CreatePortEntry( pPortName, pPrintMonitor );
    }

    FIXME("=> %u\n", res);

Cleanup:
    if (pdwStatus) *pdwStatus = res;
    return res;
}

static DWORD
_HandleDeletePort(HANDLE hXcv, PBYTE pInputData, DWORD cbInputData, PDWORD pcbOutputNeeded, DWORD* pdwStatus)
{
    DWORD res;
    PLOCAL_PRINT_MONITOR pPrintMonitor;
    PLOCAL_XCV_HANDLE pXcv;
    PLOCAL_PORT pPort = NULL;
    PLOCAL_HANDLE pHandle = (PLOCAL_HANDLE)hXcv;
    PWSTR pPortName = (PWSTR)pInputData;

    FIXME("LocalXcvDeletePort : %s\n", debugstr_w( pPortName ) );

    // Check if this is a printer handle.
    if (pHandle->HandleType != HandleType_Xcv)
    {
        ERR("LocalXcvDeletePort : Invalid XCV Handle\n");
        res = ERROR_INVALID_HANDLE;
        goto Cleanup;
    }

    pXcv = (PLOCAL_XCV_HANDLE)pHandle->pSpecificHandle;

    pPrintMonitor = pXcv->pPrintMonitor;
    if (!pPrintMonitor )
    {
        res = ERROR_INVALID_PARAMETER;
        goto Cleanup;
    }

    // Sanity checks
    if (!pInputData || !pcbOutputNeeded)
    {
        res = ERROR_INVALID_PARAMETER;
        goto Cleanup;
    }

    // This action can only happen at SERVER_ACCESS_ADMINISTER access level.
    if (!(pXcv->GrantedAccess & SERVER_ACCESS_ADMINISTER))
    {
        res = ERROR_ACCESS_DENIED;
        goto Cleanup;
    }

    // Nobody may use the port while the monitor deletes it, and it isn't deleted while somebody uses it.
    res = BeginDeletePort(pPortName, &pPort);
    if (res != ERROR_SUCCESS && res != ERROR_UNKNOWN_PORT)
        goto Cleanup;

    if (pPort && pPort->pPrintMonitor != pPrintMonitor)
    {
        // The port of another monitor
        EndDeletePort(pPort, FALSE);
        res = ERROR_INVALID_PARAMETER;
        goto Cleanup;
    }

    //
    //  Call back to monitor, update the Registry and Registry List.
    //
    res = ERROR_INVALID_PARAMETER;
    if ( pPrintMonitor->bIsLevel2 && ((PMONITOR2)pPrintMonitor->pMonitor)->pfnXcvDataPort )
    {
        res = ((PMONITOR2)pPrintMonitor->pMonitor)->pfnXcvDataPort(pXcv->hXcv, L"DeletePort", pInputData, cbInputData, NULL, 0, pcbOutputNeeded);
    }
    else if ( !pPrintMonitor->bIsLevel2 && ((LPMONITOREX)pPrintMonitor->pMonitor)->Monitor.pfnXcvDataPort )
    {
        res = ((LPMONITOREX)pPrintMonitor->pMonitor)->Monitor.pfnXcvDataPort(pXcv->hXcv, L"DeletePort", pInputData, cbInputData, NULL, 0, pcbOutputNeeded);
    }

    //
    //  Now remove Local Port data.
    //
    if (pPort)
        EndDeletePort(pPort, res == ERROR_SUCCESS);

    FIXME("=> %u\n", res);

Cleanup:
    if (pdwStatus) *pdwStatus = res;
    return res;
}

static BOOL
_LocalXcvData(HANDLE hXcv, const WCHAR* pszDataName, BYTE* pInputData, DWORD cbInputData, BYTE* pOutputData, DWORD cbOutputData, DWORD* pcbOutputNeeded, DWORD* pdwStatus)
{
    DWORD res;
    PLOCAL_PRINT_MONITOR pPrintMonitor;
    PLOCAL_XCV_HANDLE pXcv;
    PLOCAL_HANDLE pHandle = (PLOCAL_HANDLE)hXcv;

    FIXME("LocalXcvData(%p, %S, %p, %lu, %p, %lu, %p)\n", hXcv, pszDataName, pInputData, cbInputData, pOutputData, cbOutputData, pcbOutputNeeded);

    // Sanity checks
    if (!pszDataName)
    {
        res = ERROR_INVALID_PARAMETER;
        goto Cleanup;
    }

    // Call the appropriate handler for the requested data name.
    if (wcscmp(pszDataName, L"AddPort") == 0)
        return _HandleAddPort(hXcv, pInputData, cbInputData, pcbOutputNeeded, pdwStatus);

    if (wcscmp(pszDataName, L"DeletePort") == 0)
        return _HandleDeletePort(hXcv, pInputData, cbInputData, pcbOutputNeeded, pdwStatus);

    //
    // After the two Intercept Handlers, defer call back to Monitor.
    //

    // Check if this is a printer handle.
    if (pHandle->HandleType != HandleType_Xcv)
    {
        ERR("LocalXcvData : Invalid XCV Handle\n");
        res = ERROR_INVALID_HANDLE;
        goto Cleanup;
    }

    pXcv = (PLOCAL_XCV_HANDLE)pHandle->pSpecificHandle;

    pPrintMonitor = pXcv->pPrintMonitor;
    if (!pPrintMonitor )
    {
        res = ERROR_INVALID_PARAMETER;
        goto Cleanup;
    }

    // The handle keeps the monitor loaded.
    res = ERROR_INVALID_PARAMETER;
    if ( pPrintMonitor->bIsLevel2 && ((PMONITOR2)pPrintMonitor->pMonitor)->pfnXcvDataPort )
    {
        res = ((PMONITOR2)pPrintMonitor->pMonitor)->pfnXcvDataPort(pXcv->hXcv, pszDataName, pInputData, cbInputData, pOutputData, cbOutputData, pcbOutputNeeded);
    }
    else if ( !pPrintMonitor->bIsLevel2 && ((LPMONITOREX)pPrintMonitor->pMonitor)->Monitor.pfnXcvDataPort )
    {
        res = ((LPMONITOREX)pPrintMonitor->pMonitor)->Monitor.pfnXcvDataPort(pXcv->hXcv, pszDataName, pInputData, cbInputData, pOutputData, cbOutputData, pcbOutputNeeded);
    }

Cleanup:
    SetLastError(res);
    if (pdwStatus) *pdwStatus = res;
    return res;
}

// TRUE for the commands of the port monitor that read their input as a port name or a number in text.
static BOOL
_IsStringCommand(const WCHAR* pszDataName)
{
    static const PCWSTR s_StringCommands[] = {
        L"AddPort", L"DeletePort", L"PortExists", L"PortIsValid", L"ConfigureLPTPortCommandOK", L"GetDefaultCommConfig"
    };
    DWORD i;

    for (i = 0; i < _countof(s_StringCommands); i++)
    {
        if (wcscmp(pszDataName, s_StringCommands[i]) == 0)
            return TRUE;
    }

    return FALSE;
}

BOOL WINAPI
LocalXcvData(HANDLE hXcv, const WCHAR* pszDataName, BYTE* pInputData, DWORD cbInputData, BYTE* pOutputData, DWORD cbOutputData, DWORD* pcbOutputNeeded, DWORD* pdwStatus)
{
    PWSTR pwszCopy;
    DWORD cch, i;
    BOOL bRet;

    if (pszDataName && pInputData && _IsStringCommand(pszDataName))
    {
        // A name is read up to its terminator: one that has none inside cbInputData is used as a terminated copy
        // of the characters that were received, so it is answered like any other name.
        cch = cbInputData / sizeof(WCHAR);
        for (i = 0; i < cch; i++)
        {
            if (((const WCHAR*)pInputData)[i] == UNICODE_NULL)
                break;
        }

        if (i == cch)
        {
            pwszCopy = DllAllocSplMem((cch + 1) * sizeof(WCHAR));
            if (!pwszCopy)
            {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                if (pdwStatus) *pdwStatus = ERROR_NOT_ENOUGH_MEMORY;
                return ERROR_NOT_ENOUGH_MEMORY;
            }

            CopyMemory(pwszCopy, pInputData, cch * sizeof(WCHAR));
            pwszCopy[cch] = UNICODE_NULL;
            bRet = _LocalXcvData(hXcv, pszDataName, (BYTE*)pwszCopy, (cch + 1) * sizeof(WCHAR), pOutputData, cbOutputData, pcbOutputNeeded, pdwStatus);
            DllFreeSplMem(pwszCopy);
            return bRet;
        }
    }
    else if (pszDataName && wcscmp(pszDataName, L"SetDefaultCommConfig") == 0)
    {
        // The handler hands dwSize bytes of the COMMCONFIG on: they must have been received.
        if (!pInputData || cbInputData < FIELD_OFFSET(COMMCONFIG, wcProviderData) ||
            ((const COMMCONFIG*)pInputData)->dwSize > cbInputData)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            if (pdwStatus) *pdwStatus = ERROR_INVALID_PARAMETER;
            return ERROR_INVALID_PARAMETER;
        }
    }

    return _LocalXcvData(hXcv, pszDataName, pInputData, cbInputData, pOutputData, cbOutputData, pcbOutputNeeded, pdwStatus);
}
