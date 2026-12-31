/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test which opens of the HID devices succeed. No report is read or written.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <setupapi.h>
#include <hidsdi.h>

#define SHARE_ALL (FILE_SHARE_READ | FILE_SHARE_WRITE)

/* GUID_DEVINTERFACE_HID */
static const GUID HidInterface = { 0x4D1E55B2, 0xF16F, 0x11CF, { 0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 } };

/* GUID_DEVINTERFACE_KEYBOARD, GUID_DEVINTERFACE_MOUSE */
static const GUID InputInterfaces[] =
{
    { 0x884B96C3, 0x56EF, 0x11D1, { 0xBC, 0x8C, 0x00, 0xA0, 0xC9, 0x14, 0x05, 0xDD } },
    { 0x378DE44C, 0x56EF, 0x11D1, { 0xBC, 0x8C, 0x00, 0xA0, 0xC9, 0x14, 0x05, 0xDD } },
};

static DWORD OpenDevice(PCWSTR Path, DWORD Access, DWORD Share, HANDLE *Handle)
{
    *Handle = CreateFileW(Path, Access, Share, NULL, OPEN_EXISTING, 0, NULL);
    return *Handle == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
}

static BOOL GetUsage(HANDLE Handle, USAGE *Page, USAGE *Usage)
{
    PHIDP_PREPARSED_DATA Data;
    HIDP_CAPS Caps;
    BOOL Ret;

    if (!HidD_GetPreparsedData(Handle, &Data))
        return FALSE;
    Ret = HidP_GetCaps(Data, &Caps) == HIDP_STATUS_SUCCESS;
    HidD_FreePreparsedData(Data);
    if (Ret)
    {
        *Page = Caps.UsagePage;
        *Usage = Caps.Usage;
    }
    return Ret;
}

static void TestOpens(PCWSTR Path, DWORD ReadError)
{
    static const DWORD Accesses[] = { 0, GENERIC_READ, GENERIC_WRITE, GENERIC_READ | GENERIC_WRITE };
    HANDLE Handle;
    DWORD Error, i;

    /* Twice: a refused open leaves nothing behind */
    for (i = 0; i < 2 * _countof(Accesses); i++)
    {
        DWORD Access = Accesses[i % _countof(Accesses)];

        Error = OpenDevice(Path, Access, SHARE_ALL, &Handle);
        ok(Error == ((Access & GENERIC_READ) ? ReadError : ERROR_SUCCESS), "%ls: access %lx: error %lu\n", Path, Access, Error);
        if (!Error)
            CloseHandle(Handle);
    }
}

static void TestSharing(PCWSTR Path)
{
    HANDLE First, Second;
    DWORD Error;

    Error = OpenDevice(Path, GENERIC_READ, SHARE_ALL, &First);
    ok(Error == ERROR_SUCCESS, "%ls: error %lu\n", Path, Error);
    if (!Error)
    {
        Error = OpenDevice(Path, GENERIC_READ, 0, &Second);
        ok(Error == ERROR_SHARING_VIOLATION, "%ls: error %lu\n", Path, Error);
        if (!Error)
            CloseHandle(Second);
        CloseHandle(First);
    }

    Error = OpenDevice(Path, GENERIC_READ, 0, &First);
    ok(Error == ERROR_SUCCESS, "%ls: error %lu\n", Path, Error);
    if (!Error)
    {
        Error = OpenDevice(Path, 0, SHARE_ALL, &Second);
        ok(Error == ERROR_SHARING_VIOLATION, "%ls: error %lu\n", Path, Error);
        if (!Error)
            CloseHandle(Second);
        CloseHandle(First);
    }
}

/* The keyboards and mice that are HID collections, by their own interfaces */
static DWORD TestInputDevices(const GUID *Guid)
{
    union
    {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W Detail;
        BYTE Buffer[2048];
    } Data;
    SP_DEVICE_INTERFACE_DATA Interface;
    HDEVINFO DevInfo;
    DWORD Index, Count = 0;

    DevInfo = SetupDiGetClassDevsW(Guid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    ok(DevInfo != INVALID_HANDLE_VALUE, "error %lu\n", GetLastError());
    if (DevInfo == INVALID_HANDLE_VALUE)
        return 0;

    Interface.cbSize = sizeof(Interface);
    for (Index = 0; SetupDiEnumDeviceInterfaces(DevInfo, NULL, Guid, Index, &Interface); Index++)
    {
        Data.Detail.cbSize = sizeof(Data.Detail);
        if (!SetupDiGetDeviceInterfaceDetailW(DevInfo, &Interface, &Data.Detail, sizeof(Data), NULL, NULL))
        {
            ok(0, "device %lu: error %lu\n", Index, GetLastError());
            continue;
        }
        if (_wcsnicmp(Data.Detail.DevicePath, L"\\\\?\\HID#", 8))
            continue;
        trace("%ls\n", Data.Detail.DevicePath);
        TestOpens(Data.Detail.DevicePath, ERROR_ACCESS_DENIED);
        Count++;
    }
    SetupDiDestroyDeviceInfoList(DevInfo);
    return Count;
}

START_TEST(HidDeviceOpen)
{
    union
    {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W Detail;
        BYTE Buffer[2048];
    } Data;
    SP_DEVICE_INTERFACE_DATA Interface;
    HDEVINFO DevInfo;
    HANDLE Handle;
    DWORD Index, Error, Count = 0;
    USAGE Page, Usage;

    DevInfo = SetupDiGetClassDevsW(&HidInterface, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    ok(DevInfo != INVALID_HANDLE_VALUE, "error %lu\n", GetLastError());
    if (DevInfo == INVALID_HANDLE_VALUE)
        return;

    Interface.cbSize = sizeof(Interface);
    for (Index = 0; SetupDiEnumDeviceInterfaces(DevInfo, NULL, &HidInterface, Index, &Interface); Index++)
    {
        Data.Detail.cbSize = sizeof(Data.Detail);
        if (!SetupDiGetDeviceInterfaceDetailW(DevInfo, &Interface, &Data.Detail, sizeof(Data), NULL, NULL))
        {
            ok(0, "device %lu: error %lu\n", Index, GetLastError());
            continue;
        }

        /* The system reads keyboards and mice all the time; that does not stop this open */
        Error = OpenDevice(Data.Detail.DevicePath, 0, SHARE_ALL, &Handle);
        ok(Error == ERROR_SUCCESS, "%ls: error %lu\n", Data.Detail.DevicePath, Error);
        if (Error)
            continue;
        if (!GetUsage(Handle, &Page, &Usage))
        {
            trace("%ls: no usage, error %lu\n", Data.Detail.DevicePath, GetLastError());
            CloseHandle(Handle);
            continue;
        }
        CloseHandle(Handle);
        trace("%ls: usage %x/%x\n", Data.Detail.DevicePath, Page, Usage);
        Count++;

        if (Page == HID_USAGE_PAGE_GENERIC && (Usage == HID_USAGE_GENERIC_MOUSE || Usage == HID_USAGE_GENERIC_KEYBOARD))
        {
            TestOpens(Data.Detail.DevicePath, ERROR_ACCESS_DENIED);
        }
        else if (Page == HID_USAGE_PAGE_DIGITIZER)
        {
            TestOpens(Data.Detail.DevicePath, ERROR_SUCCESS);
            TestSharing(Data.Detail.DevicePath);
        }
    }
    SetupDiDestroyDeviceInfoList(DevInfo);

    for (Index = 0; Index < _countof(InputInterfaces); Index++)
        Count += TestInputDevices(&InputInterfaces[Index]);

    if (!Count)
        skip("no HID device\n");
}
