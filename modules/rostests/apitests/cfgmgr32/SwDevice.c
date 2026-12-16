/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for SwDeviceCreate and SwDeviceClose argument checks
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Expected answers were measured on Windows 10 22H2. Every argument error is E_INVALIDARG and clears the output
 * handle. A call with valid arguments creates a software device on Windows (the handle is closed again after the
 * creation callback has run); ReactOS has no software device enumerator and answers ERROR_NOT_SUPPORTED.
 * The same executable runs on Windows and on ReactOS.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>

typedef struct
{
    ULONG cbSize;
    PCWSTR pszInstanceId;
    PCWSTR pszzHardwareIds;
    PCWSTR pszzCompatibleIds;
    const GUID *pContainerId;
    ULONG CapabilityFlags;
    PCWSTR pszDeviceDescription;
    PCWSTR pszDeviceLocation;
    PVOID pSecurityDescriptor;
} K_SWINFO;

typedef HRESULT (WINAPI *PFN_SWDEVICECREATE)(PCWSTR, PCWSTR, const K_SWINFO *, ULONG, PVOID, PVOID, PVOID, HANDLE *);
typedef void (WINAPI *PFN_SWDEVICECLOSE)(HANDLE);

static PFN_SWDEVICECREATE pSwDeviceCreate;
static PFN_SWDEVICECLOSE pSwDeviceClose;
static HANDLE hEvent;

static void CALLBACK CreateCallback(HANDLE hSwDevice, HRESULT CreateResult, PVOID pContext, PCWSTR pszDeviceInstanceId)
{
    SetEvent(hEvent);
}

static HRESULT Create(PCWSTR Enumerator, PCWSTR Parent, const K_SWINFO *Info, ULONG Count, PVOID Props, BOOL UseCallback, HANDLE *phDevice)
{
    *phDevice = (HANDLE)(ULONG_PTR)0x77;
    return pSwDeviceCreate(Enumerator, Parent, Info, Count, Props, UseCallback ? (PVOID)CreateCallback : NULL, NULL, phDevice);
}

static void CheckInvalid(const char *Name, HRESULT hr, HANDLE hDevice)
{
    ok(hr == E_INVALIDARG, "%s: got 0x%08lx\n", Name, hr);
    ok(hDevice == NULL, "%s: handle %p\n", Name, hDevice);
    if (SUCCEEDED(hr) && hDevice)
        pSwDeviceClose(hDevice);
}

START_TEST(SwDevice)
{
    static WCHAR HardwareIds[40] = L"K29\\TestDevice\0";
    static const WCHAR Parent[] = L"HTREE\\ROOT\\0";
    static const WCHAR Enumerator[] = L"ApiTestSw";
    K_SWINFO Info, Bad;
    HANDLE hDevice;
    HRESULT hr;
    HMODULE hMod = LoadLibraryW(L"cfgmgr32.dll");

    pSwDeviceCreate = (PFN_SWDEVICECREATE)GetProcAddress(hMod, "SwDeviceCreate");
    pSwDeviceClose = (PFN_SWDEVICECLOSE)GetProcAddress(hMod, "SwDeviceClose");
    if (!pSwDeviceCreate || !pSwDeviceClose)
    {
        skip("SwDeviceCreate is not available\n");
        return;
    }

    hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    memset(&Info, 0, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Info.pszInstanceId = L"ApiTest-1";
    Info.pszzHardwareIds = HardwareIds;
    Info.pszDeviceDescription = L"API test device";

    /* Missing or empty names, no callback */
    hr = Create(NULL, Parent, &Info, 0, NULL, TRUE, &hDevice);
    CheckInvalid("NULL enumerator", hr, hDevice);
    hr = Create(L"", Parent, &Info, 0, NULL, TRUE, &hDevice);
    CheckInvalid("Empty enumerator", hr, hDevice);
    hr = Create(Enumerator, NULL, &Info, 0, NULL, TRUE, &hDevice);
    CheckInvalid("NULL parent", hr, hDevice);
    hr = Create(Enumerator, Parent, &Info, 0, NULL, FALSE, &hDevice);
    CheckInvalid("NULL callback", hr, hDevice);

    /* Create info */
    Bad = Info; Bad.cbSize = 0;
    hr = Create(Enumerator, Parent, &Bad, 0, NULL, TRUE, &hDevice);
    CheckInvalid("cbSize 0", hr, hDevice);
    Bad = Info; Bad.cbSize = sizeof(Info) + 8;
    hr = Create(Enumerator, Parent, &Bad, 0, NULL, TRUE, &hDevice);
    CheckInvalid("cbSize + 8", hr, hDevice);
    Bad = Info; Bad.cbSize = sizeof(Info) - 8;
    hr = Create(Enumerator, Parent, &Bad, 0, NULL, TRUE, &hDevice);
    CheckInvalid("cbSize - 8", hr, hDevice);
    Bad = Info; Bad.cbSize = 4;
    hr = Create(Enumerator, Parent, &Bad, 0, NULL, TRUE, &hDevice);
    CheckInvalid("cbSize 4", hr, hDevice);
    Bad = Info; Bad.pszInstanceId = NULL;
    hr = Create(Enumerator, Parent, &Bad, 0, NULL, TRUE, &hDevice);
    CheckInvalid("NULL instance id", hr, hDevice);
    Bad = Info; Bad.pszInstanceId = L"";
    hr = Create(Enumerator, Parent, &Bad, 0, NULL, TRUE, &hDevice);
    CheckInvalid("Empty instance id", hr, hDevice);

    /* Properties are counted but not given */
    hr = Create(Enumerator, Parent, &Info, 1, NULL, TRUE, &hDevice);
    CheckInvalid("Property count without properties", hr, hDevice);

    /* Hardware ids and description are optional: the call is valid, so it succeeds on Windows */
    Bad = Info; Bad.pszzHardwareIds = NULL; Bad.pszDeviceDescription = NULL;
    ResetEvent(hEvent);
    hr = Create(Enumerator, Parent, &Bad, 0, NULL, TRUE, &hDevice);
    if (hr == S_OK)
    {
        ok(hDevice != NULL, "Valid call: no handle\n");
        ok(WaitForSingleObject(hEvent, 10000) == WAIT_OBJECT_0, "Valid call: the callback did not run\n");
        if (hDevice)
            pSwDeviceClose(hDevice);
    }
    else
    {
        ok(hr == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), "Valid call: got 0x%08lx\n", hr);
        ok(hDevice == NULL, "Valid call: handle %p\n", hDevice);
        ok(WaitForSingleObject(hEvent, 0) == WAIT_TIMEOUT, "Valid call failed, but the callback ran\n");
    }

    CloseHandle(hEvent);
}
