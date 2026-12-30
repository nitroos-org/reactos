/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Installing an interface on the software device bus needs the privilege to load drivers
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <winioctl.h>
#include <setupapi.h>
#include <lm.h>
#include <stdio.h>
#include <swenum.h>

static const GUID SWBusGuid = {STATIC_BUSID_SoftwareDeviceEnumerator};

/* A device nobody has a driver for */
static const GUID TestDevice = {0x5d6a3c10, 0x3b0e, 0x4c57, {0x9a, 0x21, 0x60, 0x4e, 0x0c, 0x77, 0x18, 0x01}};
#define TEST_DEVICE_KEY L"SYSTEM\\CurrentControlSet\\Services\\swenum\\Devices\\{5D6A3C10-3B0E-4C57-9A21-604E0C771801}"

/* The system audio device, as wdmaudio.inf installs it */
#define SYSAUDIO_KEY L"SYSTEM\\CurrentControlSet\\Control\\DeviceClasses\\{A7C7A5B1-5AF3-11D1-9CED-00A024BF0407}"
#define SYSAUDIO_COMMAND L"{A7C7A5B0-5AF3-11D1-9CED-00A024BF0407},{9B365890-165F-11D0-A195-0020AFD156E4},{A7C7A5B1-5AF3-11D1-9CED-00A024BF0407}"

#define TEST_USER L"swbustest"
#define TEST_PASSWORD L"Sw-Bus.Test-1"

typedef struct
{
    SWENUM_INSTALL_INTERFACE Install;
    WCHAR Room[16];
} INSTALL_REQUEST;

static BOOL GetBusPath(WCHAR *pszPath, DWORD cchPath)
{
    struct { SP_DEVICE_INTERFACE_DETAIL_DATA_W Detail; WCHAR Room[MAX_PATH]; } Buffer;
    SP_DEVICE_INTERFACE_DATA Data = { sizeof(Data) };
    HDEVINFO hDevInfo = SetupDiGetClassDevsW(&SWBusGuid, NULL, NULL, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
    BOOL ret = FALSE;

    if (hDevInfo == INVALID_HANDLE_VALUE)
        return FALSE;
    Buffer.Detail.cbSize = sizeof(Buffer.Detail);
    if (SetupDiEnumDeviceInterfaces(hDevInfo, NULL, &SWBusGuid, 0, &Data) &&
        SetupDiGetDeviceInterfaceDetailW(hDevInfo, &Data, &Buffer.Detail, sizeof(Buffer), NULL, NULL))
    {
        lstrcpynW(pszPath, Buffer.Detail.DevicePath, cchPath);
        ret = TRUE;
    }
    SetupDiDestroyDeviceInfoList(hDevInfo);
    return ret;
}

static BOOL KeyExists(LPCWSTR pszKey)
{
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, pszKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(hKey);
    return TRUE;
}

/* Changes the privilege in the token of the process, returns what it was before */
static BOOL SetPrivilege(BOOL bEnable)
{
    TOKEN_PRIVILEGES New, Old;
    DWORD cb;
    HANDLE hToken;
    BOOL bOld = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken))
        return FALSE;
    New.PrivilegeCount = 1;
    New.Privileges[0].Attributes = bEnable ? SE_PRIVILEGE_ENABLED : 0;
    LookupPrivilegeValueW(NULL, L"SeLoadDriverPrivilege", &New.Privileges[0].Luid);
    ZeroMemory(&Old, sizeof(Old));
    if (AdjustTokenPrivileges(hToken, FALSE, &New, sizeof(Old), &Old, &cb))
        bOld = Old.PrivilegeCount ? (Old.Privileges[0].Attributes & SE_PRIVILEGE_ENABLED) != 0 : bEnable;
    CloseHandle(hToken);
    return bOld;
}

static DWORD Install(HANDLE hBus, const void *pRequest, DWORD cbRequest)
{
    DWORD cb = 0;

    if (DeviceIoControl(hBus, IOCTL_SWENUM_INSTALL_INTERFACE, (PVOID)pRequest, cbRequest, NULL, 0, &cb, NULL))
        return ERROR_SUCCESS;
    return GetLastError();
}

static void InitRequest(INSTALL_REQUEST *pRequest)
{
    ZeroMemory(pRequest, sizeof(*pRequest));
    pRequest->Install.DeviceId = TestDevice;
    pRequest->Install.InterfaceId = TestDevice;
    lstrcpyW(pRequest->Install.ReferenceString, L"TEST");
}

/* A user of the group of standard users */
static void Test_StandardUser(LPCWSTR pszBus)
{
    USER_INFO_1 Info;
    INSTALL_REQUEST Request;
    HANDLE hToken, hBus;
    NET_API_STATUS Status;
    DWORD Error;

    ZeroMemory(&Info, sizeof(Info));
    Info.usri1_name = TEST_USER;
    Info.usri1_password = TEST_PASSWORD;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT;
    NetUserDel(NULL, TEST_USER);
    Status = NetUserAdd(NULL, 1, (LPBYTE)&Info, NULL);
    ok(Status == NERR_Success, "NetUserAdd returned %lu\n", Status);
    if (Status != NERR_Success)
        return;

    if (LogonUserW(TEST_USER, L".", TEST_PASSWORD, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &hToken))
    {
        ok(ImpersonateLoggedOnUser(hToken), "no impersonation, error %lu\n", GetLastError());
        hBus = CreateFileW(pszBus, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        trace("the bus opened by a standard user: %d, error %lu\n", hBus != INVALID_HANDLE_VALUE, hBus != INVALID_HANDLE_VALUE ? 0 : GetLastError());
        if (hBus != INVALID_HANDLE_VALUE)
        {
            InitRequest(&Request);
            Error = Install(hBus, &Request, sizeof(Request));
            ok(Error == ERROR_PRIVILEGE_NOT_HELD, "error %lu\n", Error);
            CloseHandle(hBus);
        }
        RevertToSelf();
        CloseHandle(hToken);
    }
    else
    {
        ok(FALSE, "LogonUser failed with %lu\n", GetLastError());
    }
    NetUserDel(NULL, TEST_USER);
    ok(!KeyExists(TEST_DEVICE_KEY), "the device of a standard user was installed\n");
}

/* The system audio device is installed for an administrator who has not enabled the privilege */
static void Test_StreamingDeviceSetup(void)
{
    static WCHAR szCommand[] = SYSAUDIO_COMMAND;
    VOID (WINAPI *pStreamingDeviceSetupW)(HWND, HINSTANCE, LPWSTR, INT);
    HMODULE hModule = LoadLibraryW(L"streamci.dll");
    ULONG i;
    BOOL bOld;

    pStreamingDeviceSetupW = (PVOID)GetProcAddress(hModule, "StreamingDeviceSetupW");
    if (pStreamingDeviceSetupW == NULL)
        pStreamingDeviceSetupW = (PVOID)GetProcAddress(hModule, MAKEINTRESOURCEA(7));
    ok(pStreamingDeviceSetupW != NULL, "StreamingDeviceSetupW not found\n");
    if (pStreamingDeviceSetupW != NULL)
    {
        trace("installed before: %d\n", KeyExists(SYSAUDIO_KEY));
        pStreamingDeviceSetupW(NULL, NULL, szCommand, 0);
        for (i = 0; i < 100 && !KeyExists(SYSAUDIO_KEY); i++)
            Sleep(100);
        ok(KeyExists(SYSAUDIO_KEY), "the system audio device is not installed\n");
        bOld = SetPrivilege(FALSE);
        ok(!bOld, "the privilege is still enabled\n");
    }
    FreeLibrary(hModule);
}

START_TEST(SoftwareBus)
{
    WCHAR szBus[MAX_PATH];
    INSTALL_REQUEST Request;
    HANDLE hBus;
    DWORD Error, cb;
    BOOL bOld;
    ULONG i;

    if (!GetBusPath(szBus, _countof(szBus)))
    {
        skip("no software device bus, it is installed with a sound device\n");
        return;
    }

    bOld = SetPrivilege(FALSE);

    Test_StandardUser(szBus);

    hBus = CreateFileW(szBus, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(hBus != INVALID_HANDLE_VALUE, "the bus cannot be opened, error %lu\n", GetLastError());
    if (hBus != INVALID_HANDLE_VALUE)
    {
        /* Without the privilege */
        InitRequest(&Request);
        Error = Install(hBus, &Request, sizeof(Request));
        ok(Error == ERROR_PRIVILEGE_NOT_HELD, "error %lu\n", Error);
        cb = 0;
        ok(!DeviceIoControl(hBus, IOCTL_SWENUM_REMOVE_INTERFACE, &Request, sizeof(Request), NULL, 0, &cb, NULL), "removed\n");
        ok(GetLastError() == ERROR_PRIVILEGE_NOT_HELD, "error %lu\n", GetLastError());

        /* With it: a request that is too short, and one whose string has no end */
        SetPrivilege(TRUE);
        Error = Install(hBus, &Request, sizeof(SWENUM_INSTALL_INTERFACE) - 1);
        ok(Error == ERROR_INVALID_PARAMETER, "error %lu\n", Error);
        for (i = 0; i < (sizeof(Request) - FIELD_OFFSET(INSTALL_REQUEST, Install.ReferenceString)) / sizeof(WCHAR); i++)
            Request.Install.ReferenceString[i] = L'A';
        Error = Install(hBus, &Request, sizeof(Request));
        ok(Error == ERROR_INVALID_PARAMETER, "error %lu\n", Error);
        SetPrivilege(FALSE);
        CloseHandle(hBus);
    }
    ok(!KeyExists(TEST_DEVICE_KEY), "the device was installed by a refused request\n");

    Test_StreamingDeviceSetup();

    if (bOld)
        SetPrivilege(TRUE);
}
