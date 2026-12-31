/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the requests of battery devices
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <initguid.h>
#include <batclass.h>

static DWORD Request(HANDLE Device, DWORD Code, PVOID In, DWORD InLength, PVOID Out, DWORD OutLength, PDWORD Returned)
{
    *Returned = 0xdeadbeef;
    if (DeviceIoControl(Device, Code, In, InLength, Out, OutLength, Returned, NULL))
        return ERROR_SUCCESS;
    return GetLastError();
}

static void TestBattery(PCWSTR Path)
{
    BATTERY_QUERY_INFORMATION Query;
    BATTERY_SET_INFORMATION Set;
    BATTERY_WAIT_STATUS Wait;
    BATTERY_INFORMATION Information;
    BATTERY_STATUS BatteryStatus;
    ULONG Tag = 0, i;
    DWORD Error, Returned;
    HANDLE Device;

    Device = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(Device != INVALID_HANDLE_VALUE, "%ls: error %lu\n", Path, GetLastError());
    if (Device == INVALID_HANDLE_VALUE)
        return;
    trace("%ls\n", Path);

    Error = Request(Device, IOCTL_BATTERY_QUERY_TAG, NULL, 0, &Tag, sizeof(Tag), &Returned);
    ok_long(Error, ERROR_SUCCESS);
    ok_long(Returned, sizeof(Tag));

    ZeroMemory(&Query, sizeof(Query));
    Query.BatteryTag = Tag;
    Query.InformationLevel = BatteryInformation;
    ZeroMemory(&Wait, sizeof(Wait));
    Wait.BatteryTag = Tag;
    for (i = 0; i < 2; i++)
    {
        Error = Request(Device, IOCTL_BATTERY_QUERY_INFORMATION, &Query, sizeof(Query), &Information, sizeof(Information),
                        &Returned);
        ok_long(Error, ERROR_SUCCESS);
        ok_long(Returned, sizeof(Information));
        Error = Request(Device, IOCTL_BATTERY_QUERY_STATUS, &Wait, sizeof(Wait), &BatteryStatus, sizeof(BatteryStatus),
                        &Returned);
        ok_long(Error, ERROR_SUCCESS);
        ok_long(Returned, sizeof(BatteryStatus));
        trace("capacity %lu of %lu, power state 0x%lx\n", BatteryStatus.Capacity, Information.FullChargedCapacity,
              BatteryStatus.PowerState);

        /* Neither battery driver sets information: the request fails, and the battery still answers */
        ZeroMemory(&Set, sizeof(Set));
        Set.BatteryTag = Tag;
        Set.InformationLevel = BatteryCharge;
        Error = Request(Device, IOCTL_BATTERY_SET_INFORMATION, &Set, sizeof(Set), NULL, 0, &Returned);
        ok(Error == ERROR_NOT_SUPPORTED || Error == ERROR_INVALID_FUNCTION, "error %lu\n", Error);
        trace("set information: error %lu\n", Error);
    }
    CloseHandle(Device);
}

START_TEST(BatteryDevice)
{
    BYTE Buffer[1024];
    PSP_DEVICE_INTERFACE_DETAIL_DATA_W Detail = (PVOID)Buffer;
    SP_DEVICE_INTERFACE_DATA Interface;
    HANDLE Device;
    HDEVINFO Set;
    DWORD i;

    Set = SetupDiGetClassDevsW(&GUID_DEVICE_BATTERY, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    ok(Set != INVALID_HANDLE_VALUE, "error %lu\n", GetLastError());
    if (Set == INVALID_HANDLE_VALUE)
        return;
    Interface.cbSize = sizeof(Interface);
    for (i = 0; SetupDiEnumDeviceInterfaces(Set, NULL, &GUID_DEVICE_BATTERY, i, &Interface); i++)
    {
        Detail->cbSize = sizeof(*Detail);
        if (SetupDiGetDeviceInterfaceDetailW(Set, &Interface, Detail, sizeof(Buffer), NULL, NULL))
            TestBattery(Detail->DevicePath);
        else
            ok(FALSE, "error %lu\n", GetLastError());
    }
    SetupDiDestroyDeviceInfoList(Set);
    if (!i)
        skip("no battery\n");

    /* The battery made of all batteries */
    Device = CreateFileW(L"\\\\.\\CompositeBattery", 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Device == INVALID_HANDLE_VALUE)
    {
        skip("no composite battery, error %lu\n", GetLastError());
        return;
    }
    CloseHandle(Device);
    TestBattery(L"\\\\.\\CompositeBattery");
}
