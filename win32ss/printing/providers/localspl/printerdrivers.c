/*
 * PROJECT:     ReactOS Local Spooler
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Functions for printer driver information
 * COPYRIGHT:   Copyright 2018 Mark Jansen (mark.jansen@reactos.org)
 *              Copyright 2020 Katayama Hirofumi MZ (katayama.hirofumi.mz@gmail.com)
 */

#include "precomp.h"
#include <strsafe.h>

typedef struct {
    WCHAR   src[MAX_PATH+MAX_PATH];
    WCHAR   dst[MAX_PATH+MAX_PATH];
    DWORD   srclen;
    DWORD   dstlen;
    DWORD   copyflags;
    BOOL    lazy;
} apd_data_t;

static const WCHAR backslashW[] = {'\\',0};
static const WCHAR configuration_fileW[] = {'C','o','n','f','i','g','u','r','a','t','i','o','n',' ','F','i','l','e',0};
static const WCHAR datatypeW[] = {'D','a','t','a','t','y','p','e',0};
static const WCHAR data_fileW[] = {'D','a','t','a',' ','F','i','l','e',0};
static const WCHAR dependent_filesW[] = {'D','e','p','e','n','d','e','n','t',' ','F','i','l','e','s',0};
static const WCHAR driverW[] = {'D','r','i','v','e','r',0};
static const WCHAR hardware_idW[] = {'H','a','r','d','w','a','r','e','I','D',0};
static const WCHAR manufacturerW[] = {'M','a','n','u','f','a','c','t','u','r','e','r',0};
static const WCHAR oem_urlW[] = {'O','E','M',' ','U','R','L',0};
static const WCHAR print_processorW[] = {'P','r','i','n','t',' ','P','r','o','c','e','s','s','o','r',0};
static const WCHAR providerW[] = {'P','r','o','v','i','d','e','r',0};
static const WCHAR emptyW[] = {0};
static const WCHAR fmt_driversW[] = { 'S','y','s','t','e','m','\\',
                                  'C','u', 'r','r','e','n','t','C','o','n','t','r','o','l','S','e','t','\\',
                                  'c','o','n','t','r','o','l','\\',
                                  'P','r','i','n','t','\\',
                                  'E','n','v','i','r','o','n','m','e','n','t','s','\\',
                                  '%','s','\\','D','r','i','v','e','r','s','%','s',0 };
static const WCHAR monitorW[] = {'M','o','n','i','t','o','r',0};
static const WCHAR previous_namesW[] = {'P','r','e','v','i','o','u','s',' ','N','a','m','e','s',0};

static const WCHAR versionW[] = {'V','e','r','s','i','o','n',0};

static const WCHAR spoolW[] = {'\\','s','p','o','o','l',0};
static const WCHAR driversW[] = {'\\','d','r','i','v','e','r','s','\\',0};
static const WCHAR ia64_envnameW[] = {'W','i','n','d','o','w','s',' ','I','A','6','4',0};
static const WCHAR ia64_subdirW[] = {'i','a','6','4',0};
static const WCHAR version3_regpathW[] = {'\\','V','e','r','s','i','o','n','-','3',0};
static const WCHAR version3_subdirW[] = {'\\','3',0};
static const WCHAR version0_regpathW[] = {'\\','V','e','r','s','i','o','n','-','0',0};
static const WCHAR version0_subdirW[] = {'\\','0',0};
static const WCHAR help_fileW[] = {'H','e','l','p',' ','F','i','l','e',0};
static const WCHAR x64_envnameW[] = {'W','i','n','d','o','w','s',' ','x','6','4',0};
static const WCHAR x64_subdirW[] = {'x','6','4',0};
static const WCHAR x86_envnameW[] = {'W','i','n','d','o','w','s',' ','N','T',' ','x','8','6',0};
static const WCHAR x86_subdirW[] = {'w','3','2','x','8','6',0};
static const WCHAR win40_envnameW[] = {'W','i','n','d','o','w','s',' ','4','.','0',0};
static const WCHAR win40_subdirW[] = {'w','i','n','4','0',0};

static PRINTENV_T env_ia64 =  {ia64_envnameW, ia64_subdirW, 3, version3_regpathW, version3_subdirW};

static PRINTENV_T env_x86 =   {x86_envnameW, x86_subdirW, 3, version3_regpathW, version3_subdirW};

static PRINTENV_T env_x64 =   {x64_envnameW, x64_subdirW, 3, version3_regpathW, version3_subdirW};

static PRINTENV_T env_win40 = {win40_envnameW, win40_subdirW, 0, version0_regpathW, version0_subdirW};

static PPRINTENV_T all_printenv[] = {&env_x86, &env_x64, &env_ia64, &env_win40};

static const DWORD di_sizeof[] = {0, sizeof(DRIVER_INFO_1W), sizeof(DRIVER_INFO_2W),
                                     sizeof(DRIVER_INFO_3W), sizeof(DRIVER_INFO_4W),
                                     sizeof(DRIVER_INFO_5W), sizeof(DRIVER_INFO_6W),
                                  0, sizeof(DRIVER_INFO_8W)};


static WCHAR wszScratchPad[MAX_PATH] = L"";
static WCHAR wszLocalSplFile[MAX_PATH] = L"";
static WCHAR wszPrintUiFile[MAX_PATH] = L"";
static WCHAR wszDriverPath[MAX_PATH] = L"";

BOOL
InitializePrinterDrivers(VOID)
{
    WCHAR szSysDir[MAX_PATH];
    DWORD cbBuf;

    if (wszLocalSplFile[0] && wszPrintUiFile[0])
        return TRUE;

    if (!GetSystemDirectoryW(szSysDir, _countof(szSysDir)))
    {
        ERR("GetSystemDirectoryW failed\n");
        return FALSE;
    }

    /* The provider name of a driver that is not registered. Its size is that of the pointer: it is cut short */
    StringCbCopyW(wszScratchPad, sizeof(wszPrintProviderInfo[1]), wszPrintProviderInfo[1]);

    StringCbCopyW(wszLocalSplFile, sizeof(wszLocalSplFile), szSysDir);
    StringCbCatW(wszLocalSplFile, sizeof(wszLocalSplFile), L"\\localspl.dll");

    StringCbCopyW(wszPrintUiFile, sizeof(wszPrintUiFile), szSysDir);
    StringCbCatW(wszPrintUiFile, sizeof(wszPrintUiFile), L"\\printui.dll");

    if (!LocalGetPrinterDriverDirectory(NULL, (PWSTR)wszCurrentEnvironment, 1, (PBYTE)szSysDir, (DWORD)sizeof(szSysDir), &cbBuf))
    {
        ERR("LocalGetPrinterDriverDirectory failed\n");
        return FALSE;
    }

    StringCbCopyW(wszDriverPath, sizeof(wszDriverPath), szSysDir);
    StringCbCatW(wszDriverPath, sizeof(wszDriverPath), version3_subdirW);
    StringCbCatW(wszDriverPath, sizeof(wszDriverPath), backslashW);

    // HAX! need to get it from the Reg Key L"Driver"!
    StringCbCatW(wszDriverPath, sizeof(wszDriverPath), L"UniDrv.dll");

    FIXME("DriverPath : %S\n",wszDriverPath);

    return TRUE;
}

// Local Constants
static DWORD dwDriverInfo1Offsets[] = {
    FIELD_OFFSET(DRIVER_INFO_1W, pName),
    MAXDWORD
};

static DWORD dwDriverInfo2Offsets[] = {
    FIELD_OFFSET(DRIVER_INFO_2W, pName),
    FIELD_OFFSET(DRIVER_INFO_2W, pEnvironment),
    FIELD_OFFSET(DRIVER_INFO_2W, pDriverPath),
    FIELD_OFFSET(DRIVER_INFO_2W, pDataFile),
    FIELD_OFFSET(DRIVER_INFO_2W, pConfigFile),
    MAXDWORD
};

static DWORD dwDriverInfo3Offsets[] = {
    FIELD_OFFSET(DRIVER_INFO_3W, pName),
    FIELD_OFFSET(DRIVER_INFO_3W, pEnvironment),
    FIELD_OFFSET(DRIVER_INFO_3W, pDriverPath),
    FIELD_OFFSET(DRIVER_INFO_3W, pDataFile),
    FIELD_OFFSET(DRIVER_INFO_3W, pConfigFile),
    FIELD_OFFSET(DRIVER_INFO_3W, pHelpFile),
    FIELD_OFFSET(DRIVER_INFO_3W, pDependentFiles),
    FIELD_OFFSET(DRIVER_INFO_3W, pMonitorName),
    FIELD_OFFSET(DRIVER_INFO_3W, pDefaultDataType),
    MAXDWORD
};

static DWORD dwDriverInfo4Offsets[] = {
    FIELD_OFFSET(DRIVER_INFO_4W, pName),
    FIELD_OFFSET(DRIVER_INFO_4W, pEnvironment),
    FIELD_OFFSET(DRIVER_INFO_4W, pDriverPath),
    FIELD_OFFSET(DRIVER_INFO_4W, pDataFile),
    FIELD_OFFSET(DRIVER_INFO_4W, pConfigFile),
    FIELD_OFFSET(DRIVER_INFO_4W, pHelpFile),
    FIELD_OFFSET(DRIVER_INFO_4W, pDependentFiles),
    FIELD_OFFSET(DRIVER_INFO_4W, pMonitorName),
    FIELD_OFFSET(DRIVER_INFO_4W, pDefaultDataType),
    FIELD_OFFSET(DRIVER_INFO_4W, pszzPreviousNames),
    MAXDWORD
};

static DWORD dwDriverInfo5Offsets[] = {
    FIELD_OFFSET(DRIVER_INFO_5W, pName),
    FIELD_OFFSET(DRIVER_INFO_5W, pEnvironment),
    FIELD_OFFSET(DRIVER_INFO_5W, pDriverPath),
    FIELD_OFFSET(DRIVER_INFO_5W, pDataFile),
    FIELD_OFFSET(DRIVER_INFO_5W, pConfigFile),
    MAXDWORD
};

static DWORD dwDriverInfo6Offsets[] = {
    FIELD_OFFSET(DRIVER_INFO_6W, pName),
    FIELD_OFFSET(DRIVER_INFO_6W, pEnvironment),
    FIELD_OFFSET(DRIVER_INFO_6W, pDriverPath),
    FIELD_OFFSET(DRIVER_INFO_6W, pDataFile),
    FIELD_OFFSET(DRIVER_INFO_6W, pConfigFile),
    FIELD_OFFSET(DRIVER_INFO_6W, pHelpFile),
    FIELD_OFFSET(DRIVER_INFO_6W, pDependentFiles),
    FIELD_OFFSET(DRIVER_INFO_6W, pMonitorName),
    FIELD_OFFSET(DRIVER_INFO_6W, pDefaultDataType),
    FIELD_OFFSET(DRIVER_INFO_6W, pszzPreviousNames),
    FIELD_OFFSET(DRIVER_INFO_6W, pszMfgName),
    FIELD_OFFSET(DRIVER_INFO_6W, pszOEMUrl),
    FIELD_OFFSET(DRIVER_INFO_6W, pszHardwareID),
    FIELD_OFFSET(DRIVER_INFO_6W, pszProvider),
    MAXDWORD
};

static DWORD dwDriverInfo8Offsets[] = {
    FIELD_OFFSET(DRIVER_INFO_8W, pName),
    FIELD_OFFSET(DRIVER_INFO_8W, pEnvironment),
    FIELD_OFFSET(DRIVER_INFO_8W, pDriverPath),
    FIELD_OFFSET(DRIVER_INFO_8W, pDataFile),
    FIELD_OFFSET(DRIVER_INFO_8W, pConfigFile),
    FIELD_OFFSET(DRIVER_INFO_8W, pHelpFile),
    FIELD_OFFSET(DRIVER_INFO_8W, pDependentFiles),
    FIELD_OFFSET(DRIVER_INFO_8W, pMonitorName),
    FIELD_OFFSET(DRIVER_INFO_8W, pDefaultDataType),
    FIELD_OFFSET(DRIVER_INFO_8W, pszzPreviousNames),
    FIELD_OFFSET(DRIVER_INFO_8W, pszMfgName),
    FIELD_OFFSET(DRIVER_INFO_8W, pszOEMUrl),
    FIELD_OFFSET(DRIVER_INFO_8W, pszHardwareID),
    FIELD_OFFSET(DRIVER_INFO_8W, pszProvider),
    FIELD_OFFSET(DRIVER_INFO_8W, pszPrintProcessor),
    FIELD_OFFSET(DRIVER_INFO_8W, pszVendorSetup),
    FIELD_OFFSET(DRIVER_INFO_8W, pszzColorProfiles),
    FIELD_OFFSET(DRIVER_INFO_8W, pszInfPath),
    FIELD_OFFSET(DRIVER_INFO_8W, pszzCoreDriverDependencies),
    MAXDWORD
};

static void
ToMultiSz(LPWSTR pString)
{
    while (*pString)
    {
        if (*pString == '|')
            *pString = '\0';
        pString++;
    }
}

/* The strings of a driver in the order of the members of DRIVER_INFO_8W. The structure of every other level holds a
   leading part of them */
enum
{
    DriverName, DriverEnvironment, DriverPath, DriverDataFile, DriverConfigFile, DriverHelpFile, DriverDependentFiles,
    DriverMonitor, DriverDataType, DriverPreviousNames, DriverManufacturer, DriverOemUrl, DriverHardwareId,
    DriverProvider, DriverPrintProcessor, DriverVendorSetup, DriverColorProfiles, DriverInfPath,
    DriverCoreDependencies, DriverStringCount
};

typedef struct
{
    DWORD cVersion;
    PCWSTR String[DriverStringCount];   /* Lists are separated and terminated by '|' until they are packed */
    PWSTR Owned[DriverStringCount];     /* The strings to free */
} LOCAL_DRIVER, *PLOCAL_DRIVER;

static const DWORD* const DriverInfoOffsets[] = {
    NULL, dwDriverInfo1Offsets, dwDriverInfo2Offsets, dwDriverInfo3Offsets, dwDriverInfo4Offsets,
    dwDriverInfo5Offsets, dwDriverInfo6Offsets, NULL, dwDriverInfo8Offsets
};

static const DWORD DriverInfoStrings[] = { 0, 1, 5, 9, 10, 5, 14, 0, 19 };

static void
FreeLocalDriver(PLOCAL_DRIVER pDriver)
{
    DWORD n;

    for (n = 0; n < DriverStringCount; ++n)
    {
        if (pDriver->Owned[n])
            HeapFree(GetProcessHeap(), 0, pDriver->Owned[n]);
    }
}

/* The data of a value, followed by two zero characters. NULL if there is no such value or it has another type */
static PWSTR
QueryDriverValue(HKEY hKey, PCWSTR pwszValue, DWORD dwExpectedType)
{
    DWORD cbData = 0;
    DWORD dwType;
    PWSTR pwszData;

    if (RegQueryValueExW(hKey, pwszValue, NULL, &dwType, NULL, &cbData) != ERROR_SUCCESS || dwType != dwExpectedType)
        return NULL;

    pwszData = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbData + 3 * sizeof(WCHAR));
    if (!pwszData)
        return NULL;

    if (RegQueryValueExW(hKey, pwszValue, NULL, NULL, (PBYTE)pwszData, &cbData) != ERROR_SUCCESS)
    {
        HeapFree(GetProcessHeap(), 0, pwszData);
        return NULL;
    }

    return pwszData;
}

/* TRUE if every name is that of a file in the driver directory, without a path of its own */
static BOOL
AreBareNames(PCWSTR pwszNames)
{
    PCWSTR p;

    for (p = pwszNames; *p; p += wcslen(p) + 1)
    {
        if (wcspbrk(p, L"\\/:|"))
            return FALSE;
    }

    return TRUE;
}

/* The names of a multiple string value, each with pwszDirectory in front, separated and terminated by '|' */
static PWSTR
JoinDriverNames(PCWSTR pwszNames, PCWSTR pwszDirectory)
{
    size_t cchDirectory = pwszDirectory ? wcslen(pwszDirectory) : 0;
    size_t cchResult = 1;
    PCWSTR p;
    PWSTR pwszResult, q;

    for (p = pwszNames; *p; p += wcslen(p) + 1)
        cchResult += cchDirectory + wcslen(p) + 1;

    pwszResult = HeapAlloc(GetProcessHeap(), 0, cchResult * sizeof(WCHAR));
    if (!pwszResult)
        return NULL;

    q = pwszResult;
    for (p = pwszNames; *p; p += wcslen(p) + 1)
    {
        if (pwszDirectory)
        {
            wcscpy(q, pwszDirectory);
            q += cchDirectory;
        }

        wcscpy(q, p);
        q += wcslen(p);
        *q++ = L'|';
    }
    *q = 0;

    return pwszResult;
}

/* The directory the files of an environment's drivers are in, with a backslash at its end */
static BOOL
GetDriverFileDirectory(const PRINTENV_T* env, PWSTR pwszDirectory, size_t cchDirectory)
{
    WCHAR wszSystemDirectory[MAX_PATH];

    if (!GetSystemDirectoryW(wszSystemDirectory, _countof(wszSystemDirectory)))
        return FALSE;

    return SUCCEEDED(StringCchPrintfW(pwszDirectory, cchDirectory, L"%ls\\spool\\drivers\\%ls%ls\\",
                                      wszSystemDirectory, env->subdir, env->versionsubdir));
}

/* Opens the key that lists the drivers registered for an environment */
static HKEY
OpenDriverList(const PRINTENV_T* env)
{
    WCHAR wszKey[MAX_PATH];
    HKEY hKey;

    if (FAILED(StringCchPrintfW(wszKey, _countof(wszKey), fmt_driversW, env->envname, env->versionregpath)))
        return NULL;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, wszKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return NULL;

    return hKey;
}

/* The first printer that uses a driver, NULL if there is none */
static PLOCAL_PRINTER
FindDriverPrinter(PCWSTR pwszName)
{
    PSKIPLIST_NODE pNode;

    for (pNode = PrinterList.Head.Next[0]; pNode; pNode = pNode->Next[0])
    {
        PLOCAL_PRINTER pPrinter = (PLOCAL_PRINTER)pNode->Element;

        if (_wcsicmp(pPrinter->pwszPrinterDriver, pwszName) == 0)
            return pPrinter;
    }

    return NULL;
}

/* The driver as registered for the environment. FALSE if there is no registration that names the driver and the
   configuration file, or if it names a file in another way than by its name in the driver directory.
   A value that is there and empty gives no string. Monitor, data type and print processor values that are not there
   are those of pPrinter, a printer that uses the driver, or none without one */
static BOOL
LoadRegisteredDriver(const PRINTENV_T* env, PCWSTR pwszName, PLOCAL_PRINTER pPrinter, PLOCAL_DRIVER pDriver)
{
    static const struct
    {
        DWORD Index;
        PCWSTR pwszValue;
        DWORD dwType;
        BOOL bFile;
    }
    Values[] =
    {
        { DriverPath, driverW, REG_SZ, TRUE },
        { DriverDataFile, data_fileW, REG_SZ, TRUE },
        { DriverConfigFile, configuration_fileW, REG_SZ, TRUE },
        { DriverHelpFile, help_fileW, REG_SZ, TRUE },
        { DriverDependentFiles, dependent_filesW, REG_MULTI_SZ, TRUE },
        { DriverMonitor, monitorW, REG_SZ, FALSE },
        { DriverDataType, datatypeW, REG_SZ, FALSE },
        { DriverPreviousNames, previous_namesW, REG_MULTI_SZ, FALSE },
        { DriverManufacturer, manufacturerW, REG_SZ, FALSE },
        { DriverOemUrl, oem_urlW, REG_SZ, FALSE },
        { DriverHardwareId, hardware_idW, REG_SZ, FALSE },
        { DriverProvider, providerW, REG_SZ, FALSE },
        { DriverPrintProcessor, print_processorW, REG_SZ, FALSE },
    };
    BOOL Present[DriverStringCount] = { FALSE };
    WCHAR wszDirectory[MAX_PATH];
    HKEY hList, hKey;
    DWORD cbVersion = sizeof(pDriver->cVersion);
    DWORD dwType, n;
    LONG lStatus;
    BOOL bUsable = TRUE;

    ZeroMemory(pDriver, sizeof(*pDriver));

    if (!pwszName || !pwszName[0] || !GetDriverFileDirectory(env, wszDirectory, _countof(wszDirectory)))
        return FALSE;

    hList = OpenDriverList(env);
    if (!hList)
        return FALSE;

    lStatus = RegOpenKeyExW(hList, pwszName, 0, KEY_READ, &hKey);
    RegCloseKey(hList);
    if (lStatus != ERROR_SUCCESS)
        return FALSE;

    if (RegQueryValueExW(hKey, versionW, NULL, &dwType, (PBYTE)&pDriver->cVersion, &cbVersion) != ERROR_SUCCESS ||
        dwType != REG_DWORD)
    {
        pDriver->cVersion = env->driverversion;
    }

    for (n = 0; n < _countof(Values) && bUsable; ++n)
    {
        DWORD i = Values[n].Index;
        PWSTR pwszData = QueryDriverValue(hKey, Values[n].pwszValue, Values[n].dwType);

        if (!pwszData)
        {
            /* A file named with a value of another type */
            if (Values[n].bFile && RegQueryValueExW(hKey, Values[n].pwszValue, NULL, NULL, NULL, NULL) == ERROR_SUCCESS)
                bUsable = FALSE;
            continue;
        }

        Present[i] = TRUE;

        if (Values[n].bFile && !AreBareNames(pwszData))
        {
            bUsable = FALSE;
        }
        else if (pwszData[0])
        {
            if (Values[n].dwType == REG_MULTI_SZ)
            {
                pDriver->Owned[i] = JoinDriverNames(pwszData, Values[n].bFile ? wszDirectory : NULL);
            }
            else if (Values[n].bFile)
            {
                size_t cch = wcslen(wszDirectory) + wcslen(pwszData) + 1;

                pDriver->Owned[i] = HeapAlloc(GetProcessHeap(), 0, cch * sizeof(WCHAR));
                if (pDriver->Owned[i])
                    StringCchPrintfW(pDriver->Owned[i], cch, L"%ls%ls", wszDirectory, pwszData);
            }
            else
            {
                pDriver->Owned[i] = pwszData;
                pwszData = NULL;
            }
            pDriver->String[i] = pDriver->Owned[i];
        }

        if (pwszData)
            HeapFree(GetProcessHeap(), 0, pwszData);
    }

    RegCloseKey(hKey);

    if (!bUsable || !pDriver->String[DriverPath] || !pDriver->String[DriverConfigFile])
    {
        FreeLocalDriver(pDriver);
        return FALSE;
    }

    pDriver->Owned[DriverName] = AllocSplStr(pwszName);
    pDriver->String[DriverName] = pDriver->Owned[DriverName];
    pDriver->String[DriverEnvironment] = env->envname;
    if (!Present[DriverHelpFile])
        pDriver->String[DriverHelpFile] = L"";
    if (!Present[DriverDependentFiles])
        pDriver->String[DriverDependentFiles] = L"";
    if (!Present[DriverProvider])
        pDriver->String[DriverProvider] = wszScratchPad;
    if (pPrinter)
    {
        if (!Present[DriverMonitor] && pPrinter->pPort && pPrinter->pPort->pPrintMonitor)
            pDriver->String[DriverMonitor] = pPrinter->pPort->pPrintMonitor->pwszName;
        if (!Present[DriverDataType])
            pDriver->String[DriverDataType] = pPrinter->pwszDefaultDatatype;
        if (!Present[DriverPrintProcessor] && pPrinter->pPrintProcessor)
            pDriver->String[DriverPrintProcessor] = pPrinter->pPrintProcessor->pwszName;
    }

    if (!pDriver->String[DriverName])
    {
        FreeLocalDriver(pDriver);
        return FALSE;
    }

    return TRUE;
}

/* What is returned for the driver of a printer that has no registration */
static void
LoadUnregisteredDriver(PLOCAL_PRINTER pPrinter, PLOCAL_DRIVER pDriver)
{
    ZeroMemory(pDriver, sizeof(*pDriver));
    pDriver->cVersion = 3;
    pDriver->String[DriverName] = pPrinter->pwszPrinterDriver;
    pDriver->String[DriverEnvironment] = wszCurrentEnvironment;
    pDriver->String[DriverPath] = wszDriverPath;
    pDriver->String[DriverDataFile] = wszLocalSplFile;
    pDriver->String[DriverConfigFile] = wszPrintUiFile;
    pDriver->String[DriverHelpFile] = L"";
    pDriver->String[DriverDependentFiles] = L"localspl.dll|printui.dll|";
    if (pPrinter->pPort && pPrinter->pPort->pPrintMonitor)
        pDriver->String[DriverMonitor] = pPrinter->pPort->pPrintMonitor->pwszName;
    pDriver->String[DriverDataType] = pPrinter->pwszDefaultDatatype;
    pDriver->String[DriverProvider] = wszScratchPad;
    if (pPrinter->pPrintProcessor)
        pDriver->String[DriverPrintProcessor] = pPrinter->pPrintProcessor->pwszName;
}

/* Adds the size of the structure and its strings to pcbNeeded, or, with ppDriverInfo, writes them */
static void
PackLocalDriver(PLOCAL_DRIVER pDriver, DWORD Level, PBYTE* ppDriverInfo, PBYTE* ppDriverInfoEnd, PDWORD pcbNeeded)
{
    PCWSTR pwszStrings[DriverStringCount];
    DWORD Count = DriverInfoStrings[Level];
    DWORD n;

    if (!ppDriverInfo)
    {
        for (n = 0; n < Count; ++n)
        {
            if (pDriver->String[n])
                *pcbNeeded += (wcslen(pDriver->String[n]) + 1) * sizeof(WCHAR);
        }

        *pcbNeeded += di_sizeof[Level];
        return;
    }

    ZeroMemory(*ppDriverInfo, di_sizeof[Level]);

    if (Level > 1)
        ((PDRIVER_INFO_2W)*ppDriverInfo)->cVersion = pDriver->cVersion;

    if (Level == 5)
    {
        /* Number of times the configuration and the driver file have been upgraded since the last spooler start */
        ((PDRIVER_INFO_5W)*ppDriverInfo)->dwConfigVersion = 1;
        ((PDRIVER_INFO_5W)*ppDriverInfo)->dwDriverVersion = 1;
    }

    CopyMemory(pwszStrings, pDriver->String, sizeof(pwszStrings));
    *ppDriverInfoEnd = PackStrings(pwszStrings, *ppDriverInfo, DriverInfoOffsets[Level], *ppDriverInfoEnd);

    if (Level == 3 || Level == 4 || Level == 6 || Level == 8)
    {
        PDRIVER_INFO_4W pInfo = (PDRIVER_INFO_4W)*ppDriverInfo;

        if (pInfo->pDependentFiles)
            ToMultiSz(pInfo->pDependentFiles);
        if (Level != 3 && pInfo->pszzPreviousNames)
            ToMultiSz(pInfo->pszzPreviousNames);
    }

    *ppDriverInfo += di_sizeof[Level];
}

/* The environment a caller asks for; NULL for one that is not known */
static const PRINTENV_T*
FindDriverEnvironment(PCWSTR pwszEnvironment)
{
    if (!pwszEnvironment || !pwszEnvironment[0])
        pwszEnvironment = wszCurrentEnvironment;

    return validate_envW(pwszEnvironment);
}

BOOL WINAPI LocalGetPrinterDriver(HANDLE hPrinter, LPWSTR pEnvironment, DWORD Level, LPBYTE pDriverInfo, DWORD cbBuf, LPDWORD pcbNeeded)
{
    DWORD dwErrorCode;
    PBYTE pEnd;
    PLOCAL_HANDLE pHandle;
    PLOCAL_PRINTER_HANDLE pPrinterHandle;
    const PRINTENV_T* env;
    LOCAL_DRIVER Driver;

    TRACE("LocalGetPrinterDriver(%p, %S, %lu, %p, %lu, %p)\n", hPrinter, pEnvironment, Level, pDriverInfo, cbBuf, pcbNeeded);

    // Check if this is a printer handle.
    pHandle = (PLOCAL_HANDLE)hPrinter;
    if (pHandle->HandleType != HandleType_Printer)
    {
        dwErrorCode = ERROR_INVALID_HANDLE;
        goto Cleanup;
    }

    pPrinterHandle = (PLOCAL_PRINTER_HANDLE)pHandle->pSpecificHandle;

    // Only support 8 levels and not 7
    if (Level < 1 || Level == 7 || Level > 8)
    {
        // The caller supplied an invalid level.
        dwErrorCode = ERROR_INVALID_LEVEL;
        goto Cleanup;
    }

    env = FindDriverEnvironment(pEnvironment);
    if (!env ||
        !LoadRegisteredDriver(env, pPrinterHandle->pPrinter->pwszPrinterDriver, pPrinterHandle->pPrinter, &Driver))
        LoadUnregisteredDriver(pPrinterHandle->pPrinter, &Driver);

    // Count the required buffer size.
    *pcbNeeded = 0;
    PackLocalDriver(&Driver, Level, NULL, NULL, pcbNeeded);

    // Check if the supplied buffer is large enough.
    if (cbBuf < *pcbNeeded)
    {
        ERR("Insuffisient Buffer size\n");
        dwErrorCode = ERROR_INSUFFICIENT_BUFFER;
    }
    else
    {
        // Copy over the information.
        pEnd = &pDriverInfo[*pcbNeeded];
        PackLocalDriver(&Driver, Level, &pDriverInfo, &pEnd, NULL);
        dwErrorCode = ERROR_SUCCESS;
    }

    FreeLocalDriver(&Driver);

Cleanup:
    SetLastError(dwErrorCode);
    return (dwErrorCode == ERROR_SUCCESS);
}

BOOL WINAPI LocalGetPrinterDriverEx(
    HANDLE hPrinter,
    LPWSTR pEnvironment,
    DWORD Level,
    LPBYTE pDriverInfo,
    DWORD cbBuf,
    LPDWORD pcbNeeded,
    DWORD dwClientMajorVersion,
    DWORD dwClientMinorVersion,
    PDWORD pdwServerMajorVersion,
    PDWORD pdwServerMinorVersion )
{
    FIXME("LocalGetPrinterDriverEx(%p, %lu, %lu, %p, %lu, %p, %lu, %lu, %p, %p)\n", hPrinter, pEnvironment, Level, pDriverInfo, cbBuf, pcbNeeded, dwClientMajorVersion, dwClientMinorVersion, pdwServerMajorVersion, pdwServerMinorVersion);
    //// HACK-plement
    return LocalGetPrinterDriver( hPrinter, pEnvironment, Level, pDriverInfo, cbBuf, pcbNeeded );
}

/* A list of drivers that grows as needed */
static PLOCAL_DRIVER
AddToDriverList(PLOCAL_DRIVER* ppDrivers, DWORD* pcDrivers, DWORD* pcAllocated)
{
    if (*pcDrivers == *pcAllocated)
    {
        DWORD cNew = *pcAllocated + 8;
        PLOCAL_DRIVER pNew;

        if (*ppDrivers)
            pNew = HeapReAlloc(GetProcessHeap(), 0, *ppDrivers, cNew * sizeof(LOCAL_DRIVER));
        else
            pNew = HeapAlloc(GetProcessHeap(), 0, cNew * sizeof(LOCAL_DRIVER));

        if (!pNew)
            return NULL;

        *ppDrivers = pNew;
        *pcAllocated = cNew;
    }

    return &(*ppDrivers)[(*pcDrivers)++];
}

BOOL WINAPI
LocalEnumPrinterDrivers(PWSTR pName, PWSTR pEnvironment, DWORD Level, PBYTE pDriverInfo, DWORD cbBuf, PDWORD pcbNeeded, PDWORD pcReturned)
{
    DWORD dwErrorCode;
    PSKIPLIST_NODE pNode;
    PBYTE pEnd;
    PLOCAL_PRINTER pPrinter;
    PLOCAL_DRIVER pDrivers = NULL;
    PLOCAL_DRIVER pDriver;
    DWORD cDrivers = 0, cAllocated = 0;
    const PRINTENV_T* env;
    HKEY hList = NULL;
    WCHAR wszName[MAX_PATH];
    DWORD cchName, i;

    TRACE("LocalEnumPrinterDrivers(%S, %S, %lu, %p, %lu, %p, %p)\n", pName, pEnvironment, Level, pDriverInfo, cbBuf, pcbNeeded, pcReturned);

    // Only support 8 levels and not 7
    if (Level < 1 || Level == 7 || Level > 8)
    {
        // The caller supplied an invalid level.
        dwErrorCode = ERROR_INVALID_LEVEL;
        goto Cleanup;
    }

    // The drivers registered for the environment.
    env = FindDriverEnvironment(pEnvironment);
    if (env)
        hList = OpenDriverList(env);

    for (i = 0; hList; i++)
    {
        LOCAL_DRIVER Driver;

        cchName = _countof(wszName);
        if (RegEnumKeyExW(hList, i, wszName, &cchName, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;

        if (!LoadRegisteredDriver(env, wszName, FindDriverPrinter(wszName), &Driver))
            continue;

        pDriver = AddToDriverList(&pDrivers, &cDrivers, &cAllocated);
        if (!pDriver)
        {
            FreeLocalDriver(&Driver);
            dwErrorCode = ERROR_NOT_ENOUGH_MEMORY;
            goto Cleanup;
        }
        *pDriver = Driver;
    }

    // The drivers of the printers that have no registration.
    for (pNode = PrinterList.Head.Next[0]; pNode; pNode = pNode->Next[0])
    {
        LOCAL_DRIVER Driver;

        pPrinter = (PLOCAL_PRINTER)pNode->Element;

        if (env && LoadRegisteredDriver(env, pPrinter->pwszPrinterDriver, NULL, &Driver))
        {
            FreeLocalDriver(&Driver);
            continue;
        }

        pDriver = AddToDriverList(&pDrivers, &cDrivers, &cAllocated);
        if (!pDriver)
        {
            dwErrorCode = ERROR_NOT_ENOUGH_MEMORY;
            goto Cleanup;
        }
        LoadUnregisteredDriver(pPrinter, pDriver);
    }

    // Count the required buffer size.
    *pcbNeeded = 0;
    for (i = 0; i < cDrivers; i++)
        PackLocalDriver(&pDrivers[i], Level, NULL, NULL, pcbNeeded);

    // Check if the supplied buffer is large enough.
    if (cbBuf < *pcbNeeded)
    {
        dwErrorCode = ERROR_INSUFFICIENT_BUFFER;
        goto Cleanup;
    }

    // Copy over the driver information.
    pEnd = &pDriverInfo[*pcbNeeded];
    for (i = 0; i < cDrivers; i++)
    {
        PackLocalDriver(&pDrivers[i], Level, &pDriverInfo, &pEnd, NULL);
        (*pcReturned)++;
    }

    dwErrorCode = ERROR_SUCCESS;

Cleanup:
    if (hList)
        RegCloseKey(hList);
    for (i = 0; i < cDrivers; i++)
        FreeLocalDriver(&pDrivers[i]);
    if (pDrivers)
        HeapFree(GetProcessHeap(), 0, pDrivers);

    SetLastError(dwErrorCode);
    return (dwErrorCode == ERROR_SUCCESS);
}

/******************************************************************
 * Return the number of bytes for an multi_sz string.
 * The result includes all \0s
 * (specifically the extra \0, that is needed as multi_sz terminator).
 */
static int multi_sz_lenW(const WCHAR *str)
{
    const WCHAR *ptr = str;
    if (!str) return 0;
    do
    {
        ptr += lstrlenW(ptr) + 1;
    } while (*ptr);

    return (ptr - str + 1) * sizeof(WCHAR);
}


/******************************************************************
 * validate_envW [internal]
 *
 * validate the user-supplied printing-environment
 *
 * PARAMS
 *  env  [I] PTR to Environment-String or NULL
 *
 * RETURNS
 *  Success:  PTR to printenv_t
 *  Failure:  NULL and ERROR_INVALID_ENVIRONMENT
 *
 * NOTES
 *  An empty string is handled the same way as NULL.
 *
 */
PPRINTENV_T validate_envW(LPCWSTR env)
{
    PPRINTENV_T result = NULL;
    unsigned int i;

    TRACE("(%s)\n", debugstr_w(env));
    if (env && env[0])
    {
        for (i = 0; i < ARRAYSIZE(all_printenv); i++)
        {
            if (lstrcmpiW(env, all_printenv[i]->envname) == 0)
            {
                result = all_printenv[i];
                break;
            }
        }
        if (result == NULL)
        {
            FIXME("unsupported Environment: %s\n", debugstr_w(env));
            SetLastError(ERROR_INVALID_ENVIRONMENT);
        }
        /* on win9x, only "Windows 4.0" is allowed, but we ignore this */
    }
    else
    {
        result = (GetVersion() & 0x80000000) ? &env_win40 : &env_x86;
    }

    TRACE("=> using %p: %s\n", result, debugstr_w(result ? result->envname : NULL));
    return result;
}

/*****************************************************************************
 * open_driver_reg [internal]
 *
 * opens the registry for the printer drivers depending on the given input
 * variable pEnvironment
 *
 * RETURNS:
 *    Success: the opened hkey
 *    Failure: NULL
 */
HKEY open_driver_reg(LPCWSTR pEnvironment)
{
    HKEY  retval = NULL;
    LPWSTR buffer;
    const PRINTENV_T * env;

    TRACE("(%s)\n", debugstr_w(pEnvironment));

    env = validate_envW(pEnvironment);
    if (!env) return NULL;

    buffer = HeapAlloc(GetProcessHeap(), 0, sizeof(fmt_driversW) +
                (lstrlenW(env->envname) + lstrlenW(env->versionregpath)) * sizeof(WCHAR));

    if (buffer)
    {
        wsprintfW(buffer, fmt_driversW, env->envname, env->versionregpath);
        RegCreateKeyW(HKEY_LOCAL_MACHINE, buffer, &retval);
        HeapFree(GetProcessHeap(), 0, buffer);
    }
    return retval;
}


/******************************************************************************
 * LocalGetPrintProcessorDirectory [exported through PRINTPROVIDOR]
 *
 * Return the PATH for the Print-Processors
 *
 * PARAMS
 *  pName        [I] Servername or NULL (this computer)
 *  pEnvironment [I] Printing-Environment or NULL (Default)
 *  level        [I] Structure-Level (must be 1)
 *  pPPInfo      [O] PTR to Buffer that receives the Result
 *  cbBuf        [I] Size of Buffer at pPPInfo
 *  pcbNeeded    [O] PTR to DWORD that receives the size in Bytes used / required for pPPInfo
 *
 * RETURNS
 *  Success: TRUE
 *  Failure: FALSE and in pcbNeeded the Bytes required for pPPInfo, if cbBuf is too small
 *
 *  Native Values returned in pPPInfo on Success for this computer:
 *| NT(Windows x64):    "%winsysdir%\\spool\\PRTPROCS\\x64"
 *| NT(Windows NT x86): "%winsysdir%\\spool\\PRTPROCS\\w32x86"
 *| NT(Windows 4.0):    "%winsysdir%\\spool\\PRTPROCS\\win40"
 *
 *  "%winsysdir%" is the Value from GetSystemDirectoryW()
 *
 */
BOOL WINAPI LocalGetPrinterDriverDirectory(PWSTR pName, PWSTR pEnvironment, DWORD Level, PBYTE pDriverDirectory, DWORD cbBuf, PDWORD pcbNeeded)
{
    DWORD needed;
    const PRINTENV_T * env = NULL;
    WCHAR * const dir = (WCHAR *)pDriverDirectory;

    FIXME("LocalGetPrinterDriverDirectory(%S, %S, %lu, %p, %lu, %p)\n", pName, pEnvironment, Level, pDriverDirectory, cbBuf, pcbNeeded);

    if (pName != NULL && pName[0])
    {
        FIXME("server %s not supported\n", debugstr_w(pName));
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    env = validate_envW(pEnvironment);
    if (!env) return FALSE;  /* pEnvironment invalid or unsupported */

    /* GetSystemDirectoryW returns number of WCHAR including the '\0' */
    needed = GetSystemDirectoryW(NULL, 0);
    /* add the Size for the Subdirectories */
    needed += lstrlenW(spoolW);
    needed += lstrlenW(driversW);
    needed += lstrlenW(env->subdir);
    needed *= sizeof(WCHAR);  /* return-value is size in Bytes */

    *pcbNeeded = needed;

    if (needed > cbBuf)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    if (dir == NULL)
    {
        /* ERROR_INVALID_USER_BUFFER is NT, ERROR_INVALID_PARAMETER is win9x */
        SetLastError(ERROR_INVALID_USER_BUFFER);
        return FALSE;
    }

    GetSystemDirectoryW( dir, cbBuf / sizeof(WCHAR) );
    /* add the Subdirectories */
    lstrcatW( dir, spoolW );
    CreateDirectoryW( dir, NULL );
    lstrcatW( dir, driversW );
    CreateDirectoryW( dir, NULL );
    lstrcatW( dir, env->subdir );
    CreateDirectoryW( dir, NULL );

    FIXME( "=> %s\n", debugstr_w( dir ) );
    return TRUE;
}

/******************************************************************
 *  apd_copyfile [internal]
 *
 * Copy a file from the driverdirectory to the versioned directory
 *
 * RETURNS
 *  Success: TRUE
 *  Failure: FALSE
 *
 */
static BOOL apd_copyfile( WCHAR *pathname, WCHAR *file_part, apd_data_t *apd )
{
    WCHAR *srcname;
    BOOL res;

    apd->src[apd->srclen] = '\0';
    apd->dst[apd->dstlen] = '\0';

    if (!pathname || !pathname[0]) {
        /* nothing to copy */
        return TRUE;
    }

    if (apd->srclen + lstrlenW(file_part) >= ARRAYSIZE(apd->src) ||
        apd->dstlen + lstrlenW(file_part) >= ARRAYSIZE(apd->dst))
    {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }

    if (apd->copyflags & APD_COPY_FROM_DIRECTORY)
        srcname = pathname;
    else
    {
        srcname = apd->src;
        lstrcatW( srcname, file_part );
    }
    lstrcatW( apd->dst, file_part );

    FIXME("%s => %s\n", debugstr_w(srcname), debugstr_w(apd->dst));

    /* FIXME: handle APD_COPY_NEW_FILES */
    res = CopyFileW(srcname, apd->dst, FALSE);
    FIXME("got %d with %u\n", res, GetLastError());

    return apd->lazy || res;
}

/******************************************************************
 * driver_load [internal]
 *
 * load a driver user interface dll
 *
 * On failure, NULL is returned
 *
 */

static HMODULE driver_load(const PRINTENV_T * env, LPWSTR dllname)
{
    WCHAR fullname[MAX_PATH];
    HMODULE hui;
    DWORD len;

    FIXME("(%p, %s)\n", env, debugstr_w(dllname));

    if (lstrlenW(env->versionsubdir) + 1 + lstrlenW(dllname) + 1 >= ARRAYSIZE(fullname))
    {
        SetLastError(ERROR_BUFFER_OVERFLOW);
        return NULL;
    }

    /* build the driverdir */
    len = sizeof(fullname) - (lstrlenW(env->versionsubdir) + 1 + lstrlenW(dllname) + 1) * sizeof(WCHAR);

    if (!LocalGetPrinterDriverDirectory(NULL, (LPWSTR) env->envname, 1, (LPBYTE) fullname, len, &len))
    {
        /* Should never fail */
        SetLastError(ERROR_BUFFER_OVERFLOW);
        return NULL;
    }

    lstrcatW(fullname, env->versionsubdir);
    lstrcatW(fullname, backslashW);
    lstrcatW(fullname, dllname);

    hui = LoadLibraryW(fullname);
    FIXME("%p: LoadLibrary(%s) %d\n", hui, debugstr_w(fullname), GetLastError());

    return hui;
}

static inline WCHAR *get_file_part( WCHAR *name )
{
    WCHAR *ptr = wcsrchr( name, '\\' );
    if (ptr) return ptr + 1;
    return name;
}

/******************************************************************************
 *  myAddPrinterDriverEx [internal]
 *
 * Install a Printer Driver with the Option to upgrade / downgrade the Files
 * and a special mode with lazy error checking.
 *
 */
BOOL myAddPrinterDriverEx(DWORD level, LPBYTE pDriverInfo, DWORD dwFileCopyFlags, BOOL lazy)
{
    const PRINTENV_T *env;
    apd_data_t apd;
    DRIVER_INFO_8W di;
    BOOL    (WINAPI *pDrvDriverEvent)(DWORD, DWORD, LPBYTE, LPARAM);
    HMODULE hui;
    WCHAR *file;
    HKEY    hroot;
    HKEY    hdrv;
    DWORD   disposition;
    DWORD   len;
    LONG    lres;
    BOOL    res;

    /* we need to set all entries in the Registry, independent from the Level of
       DRIVER_INFO, that the caller supplied */

    ZeroMemory(&di, sizeof(di));
    if (pDriverInfo && (level < ARRAYSIZE(di_sizeof)))
    {
        memcpy(&di, pDriverInfo, di_sizeof[level]);
    }

    /* dump the most used infos */
    FIXME("%p: .cVersion    : 0x%x/%d\n", pDriverInfo, di.cVersion, di.cVersion);
    FIXME("%p: .pName       : %s\n", di.pName, debugstr_w(di.pName));
    FIXME("%p: .pEnvironment: %s\n", di.pEnvironment, debugstr_w(di.pEnvironment));
    FIXME("%p: .pDriverPath : %s\n", di.pDriverPath, debugstr_w(di.pDriverPath));
    FIXME("%p: .pDataFile   : %s\n", di.pDataFile, debugstr_w(di.pDataFile));
    FIXME("%p: .pConfigFile : %s\n", di.pConfigFile, debugstr_w(di.pConfigFile));
    FIXME("%p: .pHelpFile   : %s\n", di.pHelpFile, debugstr_w(di.pHelpFile));
    /* dump only the first of the additional Files */
    FIXME("%p: .pDependentFiles: %s\n", di.pDependentFiles, debugstr_w(di.pDependentFiles));


    /* check environment */
    env = validate_envW(di.pEnvironment);
    if (env == NULL) return FALSE;        /* ERROR_INVALID_ENVIRONMENT */

    lres = CheckServerAccess(SERVER_ACCESS_ADMINISTER);
    if (lres != ERROR_SUCCESS)
    {
        SetLastError(lres);
        return FALSE;
    }

    /* these are required at every level */
    if (!di.pName || !di.pName[0] || !di.pDriverPath || !di.pDataFile || !di.pConfigFile)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* fill the copy-data / get the driverdir */
    len = sizeof(apd.src) - sizeof(version3_subdirW) - sizeof(WCHAR);
    if (!LocalGetPrinterDriverDirectory(NULL, (LPWSTR) env->envname, 1, (LPBYTE) apd.src, len, &len))
    {
        /* Should never fail */
        return FALSE;
    }
    memcpy(apd.dst, apd.src, len);
    lstrcatW(apd.src, backslashW);
    apd.srclen = lstrlenW(apd.src);
    lstrcatW(apd.dst, env->versionsubdir);
    lstrcatW(apd.dst, backslashW);
    apd.dstlen = lstrlenW(apd.dst);
    apd.copyflags = dwFileCopyFlags;
    apd.lazy = lazy;
    CreateDirectoryW(apd.src, NULL);
    CreateDirectoryW(apd.dst, NULL);

    hroot = open_driver_reg(env->envname);
    if (!hroot)
    {
        ERR("Can't create Drivers key\n");
        return FALSE;
    }

    /* Fill the Registry for the Driver */
    if ((lres = RegCreateKeyExW(hroot, di.pName, 0, NULL, REG_OPTION_NON_VOLATILE,
                                KEY_WRITE | KEY_QUERY_VALUE, NULL,
                                &hdrv, &disposition)) != ERROR_SUCCESS)
    {
        ERR("can't create driver %s: %u\n", debugstr_w(di.pName), lres);
        RegCloseKey(hroot);
        SetLastError(lres);
        return FALSE;
    }
    RegCloseKey(hroot);

    /* Verified with the Adobe PS Driver, that w2k does not use di.Version */
    RegSetValueExW(hdrv, versionW, 0, REG_DWORD, (const BYTE*) &env->driverversion,
                   sizeof(DWORD));

    file = get_file_part( di.pDriverPath );
    RegSetValueExW( hdrv, driverW, 0, REG_SZ, (LPBYTE)file, (lstrlenW( file ) + 1) * sizeof(WCHAR) );
    apd_copyfile( di.pDriverPath, file, &apd );

    file = get_file_part( di.pDataFile );
    RegSetValueExW( hdrv, data_fileW, 0, REG_SZ, (LPBYTE)file, (lstrlenW( file ) + 1) * sizeof(WCHAR) );
    apd_copyfile( di.pDataFile, file, &apd );

    file = get_file_part( di.pConfigFile );
    RegSetValueExW( hdrv, configuration_fileW, 0, REG_SZ, (LPBYTE)file, (lstrlenW( file ) + 1) * sizeof(WCHAR) );
    apd_copyfile( di.pConfigFile, file, &apd );

    /* settings for level 3 */
    if (di.pHelpFile)
    {
        file = get_file_part( di.pHelpFile );
        RegSetValueExW( hdrv, help_fileW, 0, REG_SZ, (LPBYTE)file, (lstrlenW( file ) + 1) * sizeof(WCHAR) );
        apd_copyfile( di.pHelpFile, file, &apd );
    }
    else
        RegSetValueExW( hdrv, help_fileW, 0, REG_SZ, (const BYTE*)emptyW, sizeof(emptyW) );

    if (di.pDependentFiles && *di.pDependentFiles)
    {
        WCHAR *reg, *reg_ptr, *in_ptr;
        reg = reg_ptr = HeapAlloc( GetProcessHeap(), 0, multi_sz_lenW( di.pDependentFiles ) );

        for (in_ptr = di.pDependentFiles; *in_ptr; in_ptr += lstrlenW( in_ptr ) + 1)
        {
            file = get_file_part( in_ptr );
            len = lstrlenW( file ) + 1;
            memcpy( reg_ptr, file, len * sizeof(WCHAR) );
            reg_ptr += len;
            apd_copyfile( in_ptr, file, &apd );
        }
        *reg_ptr = 0;

        RegSetValueExW( hdrv, dependent_filesW, 0, REG_MULTI_SZ, (LPBYTE)reg, (reg_ptr - reg + 1) * sizeof(WCHAR) );
        HeapFree( GetProcessHeap(), 0, reg );
    }
    else
        RegSetValueExW(hdrv, dependent_filesW, 0, REG_MULTI_SZ, (const BYTE*)emptyW, sizeof(emptyW));

    /* The language-Monitor was already copied by the caller to "%SystemRoot%\system32" */
    if (di.pMonitorName)
        RegSetValueExW(hdrv, monitorW, 0, REG_SZ, (LPBYTE) di.pMonitorName,
                       (lstrlenW(di.pMonitorName)+1)* sizeof(WCHAR));
    else
        RegSetValueExW(hdrv, monitorW, 0, REG_SZ, (const BYTE*)emptyW, sizeof(emptyW));

    if (di.pDefaultDataType)
        RegSetValueExW(hdrv, datatypeW, 0, REG_SZ, (LPBYTE) di.pDefaultDataType,
                       (lstrlenW(di.pDefaultDataType)+1)* sizeof(WCHAR));
    else
        RegSetValueExW(hdrv, datatypeW, 0, REG_SZ, (const BYTE*)emptyW, sizeof(emptyW));

    /* settings for level 4 */
    if (di.pszzPreviousNames)
        RegSetValueExW(hdrv, previous_namesW, 0, REG_MULTI_SZ, (LPBYTE) di.pszzPreviousNames,
                       multi_sz_lenW(di.pszzPreviousNames));
    else
        RegSetValueExW(hdrv, previous_namesW, 0, REG_MULTI_SZ, (const BYTE*)emptyW, sizeof(emptyW));

    if (level > 5) FIXME("level %u for Driver %s is incomplete\n", level, debugstr_w(di.pName));

    RegCloseKey(hdrv);

    //
    // Locate driver and send the event.
    //

    hui = driver_load(env, di.pConfigFile);

    pDrvDriverEvent = (void *)GetProcAddress(hui, "DrvDriverEvent");

    if (hui && pDrvDriverEvent)
    {
        /* Support for DrvDriverEvent is optional */
        TRACE("DRIVER_EVENT_INITIALIZE for %s (%s)\n", debugstr_w(di.pName), debugstr_w(di.pConfigFile));
        /* MSDN: level for DRIVER_INFO is 1 to 3 */
        res = pDrvDriverEvent(DRIVER_EVENT_INITIALIZE, 3, (LPBYTE) &di, 0);
        TRACE("got %d from DRIVER_EVENT_INITIALIZE\n", res);
    }
    FreeLibrary(hui);

    FIXME("=> TRUE with %u\n", GetLastError());
    return TRUE;
}

/******************************************************************************
 * AddPrinterDriverEx [exported through PRINTPROVIDOR]
 *
 * Install a Printer Driver with the Option to upgrade / downgrade the Files
 *
 * PARAMS
 *  pName           [I] Servername or NULL (local Computer)
 *  level           [I] Level for the supplied DRIVER_INFO_*W struct
 *  pDriverInfo     [I] PTR to DRIVER_INFO_*W struct with the Driver Parameter
 *  dwFileCopyFlags [I] How to Copy / Upgrade / Downgrade the needed Files
 *
 * RESULTS
 *  Success: TRUE
 *  Failure: FALSE
 *
 */
BOOL WINAPI LocalAddPrinterDriverEx(LPWSTR pName, DWORD level, LPBYTE pDriverInfo, DWORD dwFileCopyFlags)
{
    LONG lres;

    TRACE("(%s, %d, %p, 0x%x)\n", debugstr_w(pName), level, pDriverInfo, dwFileCopyFlags);

    lres = copy_servername_from_name(pName, NULL);

    if (lres)
    {
        FIXME("server %s not supported\n", debugstr_w(pName));
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    if ((dwFileCopyFlags & ~APD_COPY_FROM_DIRECTORY) != APD_COPY_ALL_FILES)
    {
        TRACE("Flags 0x%x ignored (using APD_COPY_ALL_FILES)\n", dwFileCopyFlags & ~APD_COPY_FROM_DIRECTORY);
    }

    return myAddPrinterDriverEx(level, pDriverInfo, dwFileCopyFlags, TRUE);
}

BOOL WINAPI LocalAddPrinterDriver(LPWSTR pName, DWORD level, LPBYTE pDriverInfo)
{
    LONG lres;

    TRACE("(%s, %d, %p, 0x%x)\n", debugstr_w(pName), level, pDriverInfo);

    lres = copy_servername_from_name(pName, NULL);

    if (lres)
    {
        FIXME("server %s not supported\n", debugstr_w(pName));
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    // Should be APD_COPY_NEW_FILES. Cheap wine.

    return myAddPrinterDriverEx(level, pDriverInfo, APD_COPY_NEW_FILES, TRUE);
}
