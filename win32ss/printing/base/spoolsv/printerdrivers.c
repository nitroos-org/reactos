/*
 * PROJECT:     ReactOS Print Spooler Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Functions related to Printer Drivers
 * COPYRIGHT:   Copyright 2015 Colin Finck (colin@reactos.org)
 */

#include "precomp.h"
#include "marshalling/printerdrivers.h"

/**
 * @name _GetMultiString
 *
 * Takes a list of strings from a container. The Spooler reads it up to its double terminator, which therefore has to
 * lie within the characters that RPC received.
 *
 * @param ppwszzOutput
 * Receives the list, or NULL if it is absent or empty.
 */
static BOOL
_GetMultiString(WCHAR* pwszzInput, DWORD cchInput, PWSTR* ppwszzOutput)
{
    DWORD i;

    *ppwszzOutput = NULL;
    if (!pwszzInput || !cchInput || !*pwszzInput)
        return TRUE;

    for (i = 1; i < cchInput; i++)
    {
        if (!pwszzInput[i - 1] && !pwszzInput[i])
        {
            *ppwszzOutput = pwszzInput;
            return TRUE;
        }
    }

    return FALSE;
}

/**
 * @name _GetDriverInfo
 *
 * Fills the driver information of the public API from a container. The strings remain those of the container.
 *
 * @param pOutput
 * Receives the information. Every lower level is the beginning of level 8.
 */
static DWORD
_GetDriverInfo(WINSPOOL_DRIVER_CONTAINER* pDriverContainer, PDRIVER_INFO_8W pOutput)
{
    ZeroMemory(pOutput, sizeof(DRIVER_INFO_8W));

    // Level 1 has only a name and cannot be added.
    if (pDriverContainer->Level != 2 && pDriverContainer->Level != 3 && pDriverContainer->Level != 4 &&
        pDriverContainer->Level != 6 && pDriverContainer->Level != 8)
    {
        return ERROR_INVALID_LEVEL;
    }

    // DriverInfo is a union of pointers, so checking one of them checks the information of any level.
    if (!pDriverContainer->DriverInfo.Level2)
        return ERROR_INVALID_PARAMETER;

    switch (pDriverContainer->Level)
    {
        case 8:
        {
            WINSPOOL_DRIVER_INFO_8* pdi = pDriverContainer->DriverInfo.Level8;

            if (!_GetMultiString(pdi->pszzColorProfiles, pdi->cchColorProfiles, &pOutput->pszzColorProfiles) ||
                !_GetMultiString(pdi->pszzCoreDriverDependencies, pdi->cchCoreDependencies, &pOutput->pszzCoreDriverDependencies))
            {
                return ERROR_INVALID_PARAMETER;
            }

            pOutput->pszPrintProcessor           = pdi->pPrintProcessor;
            pOutput->pszVendorSetup              = pdi->pVendorSetup;
            pOutput->pszInfPath                  = pdi->pInfPath;
            pOutput->ftMinInboxDriverVerDate     = pdi->ftMinInboxDriverVerDate;
            pOutput->dwlMinInboxDriverVerVersion = pdi->dwlMinInboxDriverVerVersion;
        }
        // Fall through
        case 6:
        {
            WINSPOOL_DRIVER_INFO_6* pdi = pDriverContainer->DriverInfo.Level6;

            pOutput->pszMfgName       = pdi->pMfgName;
            pOutput->pszOEMUrl        = pdi->pOEMUrl;
            pOutput->pszHardwareID    = pdi->pHardwareID;
            pOutput->pszProvider      = pdi->pProvider;
            pOutput->ftDriverDate     = pdi->ftDriverDate;
            pOutput->dwlDriverVersion = pdi->dwlDriverVersion;
        }
        // Fall through
        case 4:
        {
            WINSPOOL_DRIVER_INFO_4* pdi = pDriverContainer->DriverInfo.Level4;

            if (!_GetMultiString(pdi->pszzPreviousNames, pdi->cchPreviousNames, &pOutput->pszzPreviousNames))
                return ERROR_INVALID_PARAMETER;
        }
        // Fall through
        case 3:
        {
            WINSPOOL_DRIVER_INFO_3* pdi = pDriverContainer->DriverInfo.Level3;

            if (!_GetMultiString(pdi->pDependentFiles, pdi->cchDependentFiles, &pOutput->pDependentFiles))
                return ERROR_INVALID_PARAMETER;

            pOutput->pHelpFile        = pdi->pHelpFile;
            pOutput->pMonitorName     = pdi->pMonitorName;
            pOutput->pDefaultDataType = pdi->pDefaultDataType;
        }
        // Fall through
        case 2:
        {
            WINSPOOL_DRIVER_INFO_2* pdi = pDriverContainer->DriverInfo.Level2;

            pOutput->pName        = pdi->pName;
            pOutput->pEnvironment = pdi->pEnvironment;
            pOutput->pDriverPath  = pdi->pDriverPath;
            pOutput->pDataFile    = pdi->pDataFile;
            pOutput->pConfigFile  = pdi->pConfigFile;
        }
    }

    return ERROR_SUCCESS;
}

DWORD
_RpcAddPrinterDriver(WINSPOOL_HANDLE pName, WINSPOOL_DRIVER_CONTAINER* pDriverContainer)
{
    DRIVER_INFO_8W DriverInfo;
    DWORD dwErrorCode;

    dwErrorCode = _GetDriverInfo(pDriverContainer, &DriverInfo);
    if (dwErrorCode != ERROR_SUCCESS)
        return dwErrorCode;

    dwErrorCode = RpcImpersonateClient(NULL);
    if (dwErrorCode != ERROR_SUCCESS)
    {
        ERR("RpcImpersonateClient failed with error %lu!\n", dwErrorCode);
        return dwErrorCode;
    }

    if (!AddPrinterDriverW( pName, pDriverContainer->Level, (PBYTE)&DriverInfo ))
        dwErrorCode = GetLastError();

    RpcRevertToSelf();
    return dwErrorCode;
}

DWORD
_RpcAddPrinterDriverEx(WINSPOOL_HANDLE pName, WINSPOOL_DRIVER_CONTAINER* pDriverContainer, DWORD dwFileCopyFlags)
{
    DRIVER_INFO_8W DriverInfo;
    DWORD dwErrorCode;

    dwErrorCode = _GetDriverInfo(pDriverContainer, &DriverInfo);
    if (dwErrorCode != ERROR_SUCCESS)
        return dwErrorCode;

    dwErrorCode = RpcImpersonateClient(NULL);
    if (dwErrorCode != ERROR_SUCCESS)
    {
        ERR("RpcImpersonateClient failed with error %lu!\n", dwErrorCode);
        return dwErrorCode;
    }

    if (!AddPrinterDriverExW( pName, pDriverContainer->Level, (PBYTE)&DriverInfo, dwFileCopyFlags ))
        dwErrorCode = GetLastError();

    RpcRevertToSelf();
    return dwErrorCode;
}

DWORD
_RpcDeletePrinterDriver(WINSPOOL_HANDLE pName, WCHAR* pEnvironment, WCHAR* pDriverName)
{
    DWORD dwErrorCode;

    dwErrorCode = RpcImpersonateClient(NULL);
    if (dwErrorCode != ERROR_SUCCESS)
    {
        ERR("RpcImpersonateClient failed with error %lu!\n", dwErrorCode);
        return dwErrorCode;
    }

    if (!DeletePrinterDriverW(pName, pEnvironment, pDriverName))
        dwErrorCode = GetLastError();

    RpcRevertToSelf();
    return dwErrorCode;
}

DWORD
_RpcDeletePrinterDriverEx(WINSPOOL_HANDLE pName, WCHAR* pEnvironment, WCHAR* pDriverName, DWORD dwDeleteFlag, DWORD dwVersionNum)
{
    DWORD dwErrorCode;

    dwErrorCode = RpcImpersonateClient(NULL);
    if (dwErrorCode != ERROR_SUCCESS)
    {
        ERR("RpcImpersonateClient failed with error %lu!\n", dwErrorCode);
        return dwErrorCode;
    }

    if (!DeletePrinterDriverExW(pName, pEnvironment, pDriverName, dwDeleteFlag, dwVersionNum))
        dwErrorCode = GetLastError();

    RpcRevertToSelf();
    return dwErrorCode;
}

DWORD
_RpcEnumPrinterDrivers(WINSPOOL_HANDLE pName, WCHAR* pEnvironment, DWORD Level, BYTE* pDrivers, DWORD cbBuf, DWORD* pcbNeeded, DWORD* pcReturned)
{
    DWORD dwErrorCode;
    PBYTE pPrinterDriversEnumAligned;

    dwErrorCode = RpcImpersonateClient(NULL);
    if (dwErrorCode != ERROR_SUCCESS)
    {
        ERR("RpcImpersonateClient failed with error %lu!\n", dwErrorCode);
        return dwErrorCode;
    }

    pPrinterDriversEnumAligned = AlignRpcPtr(pDrivers, &cbBuf);

    if (EnumPrinterDriversW(pName, pEnvironment, Level, pPrinterDriversEnumAligned, cbBuf, pcbNeeded, pcReturned))
    {
        // Replace absolute pointer addresses in the output by relative offsets.
        ASSERT(Level <= 6 || Level == 8);
        MarshallDownStructuresArray(pPrinterDriversEnumAligned, *pcReturned, pPrinterDriverMarshalling[Level]->pInfo, pPrinterDriverMarshalling[Level]->cbStructureSize, TRUE);
    }
    else
    {
        dwErrorCode = GetLastError();
    }

    RpcRevertToSelf();
    UndoAlignRpcPtr(pDrivers, pPrinterDriversEnumAligned, cbBuf, pcbNeeded);

    return dwErrorCode;
}

DWORD
_RpcGetPrinterDriver(WINSPOOL_PRINTER_HANDLE hPrinter, WCHAR* pEnvironment, DWORD Level, BYTE* pDriver, DWORD cbBuf, DWORD* pcbNeeded)
{
    DWORD dwErrorCode;
    PBYTE pDriverAligned;

    TRACE("_RpcGetPrinterDriver(%p, %lu, %lu, %p, %lu, %p)\n", hPrinter, pEnvironment, Level, pDriver, cbBuf, pcbNeeded);

    dwErrorCode = RpcImpersonateClient(NULL);
    if (dwErrorCode != ERROR_SUCCESS)
    {
        ERR("RpcImpersonateClient failed with error %lu!\n", dwErrorCode);
        return dwErrorCode;
    }

    pDriverAligned = AlignRpcPtr(pDriver, &cbBuf);

    if (GetPrinterDriverW(hPrinter, pEnvironment, Level, pDriverAligned, cbBuf, pcbNeeded))
    {
        // Replace relative offset addresses in the output by absolute pointers.
        ASSERT(Level <= 6 || Level == 8);
        MarshallDownStructure(pDriverAligned, pPrinterDriverMarshalling[Level]->pInfo, pPrinterDriverMarshalling[Level]->cbStructureSize, TRUE);
    }
    else
    {
        dwErrorCode = GetLastError();
    }

    RpcRevertToSelf();
    UndoAlignRpcPtr(pDriver, pDriverAligned, cbBuf, pcbNeeded);

    return dwErrorCode;
}

BOOL WINAPI YGetPrinterDriver2(
    HANDLE hPrinter,
    LPWSTR pEnvironment,
    DWORD Level,
    LPBYTE pDriver,
    DWORD cbBuf,
    LPDWORD pcbNeeded,
    DWORD dwClientMajorVersion,
    DWORD dwClientMinorVersion,
    PDWORD pdwServerMajorVersion,
    PDWORD pdwServerMinorVersion,
    BOOL bRPC )                    // Seems that all Y fuctions have this.
{
    DWORD dwErrorCode;
    PBYTE pDriverAligned;

    FIXME("_Rpc(Y)GetPrinterDriver2(%p, %lu, %lu, %p, %lu, %p, %lu, %lu, %p, %p)\n", hPrinter, pEnvironment, Level, pDriver, cbBuf, pcbNeeded, dwClientMajorVersion, dwClientMinorVersion, pdwServerMajorVersion, pdwServerMinorVersion);

    if ( bRPC )
    {
        dwErrorCode = RpcImpersonateClient(NULL);
        if (dwErrorCode != ERROR_SUCCESS)
        {
            ERR("RpcImpersonateClient failed with error %lu!\n", dwErrorCode);
            return dwErrorCode;
        }
    }

    pDriverAligned = AlignRpcPtr(pDriver, &cbBuf);

    if (GetPrinterDriverExW(hPrinter, pEnvironment, Level, pDriverAligned, cbBuf, pcbNeeded, dwClientMajorVersion, dwClientMinorVersion, pdwServerMajorVersion, pdwServerMinorVersion))
    {
        // Replace relative offset addresses in the output by absolute pointers.
        ASSERT(Level <= 6 || Level == 8);
        MarshallDownStructure(pDriverAligned, pPrinterDriverMarshalling[Level]->pInfo, pPrinterDriverMarshalling[Level]->cbStructureSize, TRUE);
    }
    else
    {
        dwErrorCode = GetLastError();
    }

    if ( bRPC ) RpcRevertToSelf();
    UndoAlignRpcPtr(pDriver, pDriverAligned, cbBuf, pcbNeeded);

    return dwErrorCode;
}

DWORD
_RpcGetPrinterDriver2(WINSPOOL_PRINTER_HANDLE hPrinter, WCHAR* pEnvironment, DWORD Level, BYTE* pDriver, DWORD cbBuf, DWORD* pcbNeeded, DWORD dwClientMajorVersion, DWORD dwClientMinorVersion, DWORD* pdwServerMaxVersion, DWORD* pdwServerMinVersion)
{
    DWORD dwErrorCode;
    PBYTE pDriverAligned;

    FIXME("_RpcGetPrinterDriver2(%p, %lu, %lu, %p, %lu, %p, %lu, %lu, %p, %p)\n", hPrinter, pEnvironment, Level, pDriver, cbBuf, pcbNeeded, dwClientMajorVersion, dwClientMinorVersion, pdwServerMaxVersion, pdwServerMinVersion);

    dwErrorCode = RpcImpersonateClient(NULL);
    if (dwErrorCode != ERROR_SUCCESS)
    {
        ERR("RpcImpersonateClient failed with error %lu!\n", dwErrorCode);
        return dwErrorCode;
    }

    pDriverAligned = AlignRpcPtr(pDriver, &cbBuf);

    if (GetPrinterDriverExW(hPrinter, pEnvironment, Level, pDriverAligned, cbBuf, pcbNeeded, dwClientMajorVersion, dwClientMinorVersion, pdwServerMaxVersion, pdwServerMinVersion))
    {
        // Replace relative offset addresses in the output by absolute pointers.
        ASSERT(Level <= 6 || Level == 8);
        MarshallDownStructure(pDriverAligned, pPrinterDriverMarshalling[Level]->pInfo, pPrinterDriverMarshalling[Level]->cbStructureSize, TRUE);
    }
    else
    {
        dwErrorCode = GetLastError();
    }

    RpcRevertToSelf();
    UndoAlignRpcPtr(pDriver, pDriverAligned, cbBuf, pcbNeeded);

    return dwErrorCode;
}

DWORD
_RpcGetPrinterDriverDirectory(WINSPOOL_HANDLE pName, WCHAR* pEnvironment, DWORD Level, BYTE* pDriverDirectory, DWORD cbBuf, DWORD* pcbNeeded)
{
    DWORD dwErrorCode;

    dwErrorCode = RpcImpersonateClient(NULL);
    if (dwErrorCode != ERROR_SUCCESS)
    {
        ERR("RpcImpersonateClient failed with error %lu!\n", dwErrorCode);
        return dwErrorCode;
    }

    if (!GetPrinterDriverDirectoryW(pName, pEnvironment, Level, pDriverDirectory, cbBuf, pcbNeeded))
        dwErrorCode = GetLastError();

    RpcRevertToSelf();
    return dwErrorCode;
}
