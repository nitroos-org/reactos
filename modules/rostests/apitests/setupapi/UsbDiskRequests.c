/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests to a USB disk whose output buffer is shorter than the answer
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <winuser.h>
#include <winreg.h>
#include <winioctl.h>
#include <ntddstor.h>
#include <ntddscsi.h>
#include <setupapi.h>
#include <initguid.h>

DEFINE_GUID(GUID_UsbDevice_, 0xA5DCBF10, 0x6530, 0x11D2, 0x90, 0x1F, 0x00, 0xC0, 0x4F, 0xB9, 0x51, 0xED);

/* The tests look at the status and at the lengths only */
static BOOL
Send(HANDLE Device, DWORD Code, PVOID In, DWORD InLength, DWORD OutLength, PDWORD Returned, PDWORD Error)
{
    static BYTE Out[1024];
    BOOL Ok;

    ZeroMemory(Out, sizeof(Out));
    *Returned = 0;
    SetLastError(0xDEADBEEF);
    Ok = DeviceIoControl(Device, Code, In, InLength, Out, OutLength, Returned, NULL);
    *Error = Ok ? ERROR_SUCCESS : GetLastError();
    return Ok;
}

static BOOL
IsUsbDisk(HANDLE Disk)
{
    STORAGE_PROPERTY_QUERY Query = { StorageDeviceProperty, PropertyStandardQuery };
    STORAGE_DEVICE_DESCRIPTOR Descriptor[8];
    DWORD Returned;

    ZeroMemory(Descriptor, sizeof(Descriptor));
    return DeviceIoControl(Disk, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), Descriptor, sizeof(Descriptor), &Returned, NULL) &&
           Returned >= FIELD_OFFSET(STORAGE_DEVICE_DESCRIPTOR, RawPropertiesLength) && Descriptor[0].BusType == BusTypeUsb;
}

static void
TestDisk(HANDLE Disk, DWORD Number)
{
    static const DWORD Short[] = { 0, 1, 4, 8, sizeof(IO_SCSI_CAPABILITIES) - 1 };
    static const STORAGE_PROPERTY_ID Properties[] = { StorageDeviceProperty, StorageAdapterProperty };
    STORAGE_PROPERTY_QUERY Query;
    DWORD Returned, Error, i, k;
    BOOL Ok;

    for (i = 0; i < ARRAYSIZE(Short); i++)
    {
        Ok = Send(Disk, IOCTL_SCSI_GET_CAPABILITIES, NULL, 0, Short[i], &Returned, &Error);
        ok(!Ok && Error == ERROR_INSUFFICIENT_BUFFER, "disk %lu: capabilities, %lu bytes: %d, error %lu\n", Number, Short[i], Ok, Error);
        ok(Returned == 0, "disk %lu: capabilities, %lu bytes: %lu returned\n", Number, Short[i], Returned);
    }
    for (i = 0; i < 2; i++)
    {
        Ok = Send(Disk, IOCTL_SCSI_GET_CAPABILITIES, NULL, 0, sizeof(IO_SCSI_CAPABILITIES) + i * 100, &Returned, &Error);
        ok(Ok, "disk %lu: capabilities: error %lu\n", Number, Error);
        ok(Returned == sizeof(IO_SCSI_CAPABILITIES), "disk %lu: capabilities: %lu returned\n", Number, Returned);
    }

    for (k = 0; k < ARRAYSIZE(Properties); k++)
    {
        ZeroMemory(&Query, sizeof(Query));
        Query.PropertyId = Properties[k];
        Query.QueryType = PropertyStandardQuery;
        for (i = 0; i < sizeof(STORAGE_DESCRIPTOR_HEADER); i++)
        {
            Ok = Send(Disk, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), i, &Returned, &Error);
            ok(!Ok, "disk %lu: property %d, %lu bytes: success\n", Number, Properties[k], i);
            ok(Returned == 0, "disk %lu: property %d, %lu bytes: %lu returned\n", Number, Properties[k], i, Returned);
            if (i % 4 == 0)
                trace("disk %lu: property %d, %lu bytes: error %lu\n", Number, Properties[k], i, Error);
        }
        Ok = Send(Disk, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), sizeof(STORAGE_DESCRIPTOR_HEADER), &Returned, &Error);
        ok(Ok, "disk %lu: property %d, header: error %lu\n", Number, Properties[k], Error);
        ok(Returned == sizeof(STORAGE_DESCRIPTOR_HEADER), "disk %lu: property %d, header: %lu returned\n", Number, Properties[k], Returned);
        Ok = Send(Disk, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), 1024, &Returned, &Error);
        ok(Ok, "disk %lu: property %d: error %lu\n", Number, Properties[k], Error);
        ok(Returned > sizeof(STORAGE_DESCRIPTOR_HEADER), "disk %lu: property %d: %lu returned\n", Number, Properties[k], Returned);
    }
}

/* The USB device below the disk is not a disk itself */
static DWORD
TestUsbDevices(void)
{
    static const DWORD Codes[] =
    {
        IOCTL_STORAGE_QUERY_PROPERTY, IOCTL_SCSI_GET_CAPABILITIES, IOCTL_SCSI_GET_INQUIRY_DATA, IOCTL_SCSI_GET_ADDRESS
    };
    STORAGE_PROPERTY_QUERY Query;
    struct
    {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W Data;
        WCHAR Path[MAX_PATH];
    } Detail;
    SP_DEVICE_INTERFACE_DATA Interface;
    SP_DEVINFO_DATA Info;
    WCHAR Service[64];
    HDEVINFO Set;
    HANDLE Device;
    DWORD Index, Returned, Error, Tested = 0, i;
    BOOL Ok;

    Set = SetupDiGetClassDevsW(&GUID_UsbDevice_, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    ok(Set != INVALID_HANDLE_VALUE, "SetupDiGetClassDevsW: %lu\n", GetLastError());
    if (Set == INVALID_HANDLE_VALUE)
        return 0;

    Interface.cbSize = sizeof(Interface);
    for (Index = 0; SetupDiEnumDeviceInterfaces(Set, NULL, &GUID_UsbDevice_, Index, &Interface); Index++)
    {
        Detail.Data.cbSize = sizeof(Detail.Data);
        Info.cbSize = sizeof(Info);
        ZeroMemory(Service, sizeof(Service));
        if (!SetupDiGetDeviceInterfaceDetailW(Set, &Interface, &Detail.Data, sizeof(Detail), NULL, &Info) ||
            !SetupDiGetDeviceRegistryPropertyW(Set, &Info, SPDRP_SERVICE, NULL, (PBYTE)Service, sizeof(Service) - sizeof(WCHAR), NULL) ||
            _wcsicmp(Service, L"usbstor"))
        {
            continue;
        }

        Device = CreateFileW(Detail.Data.DevicePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        ok(Device != INVALID_HANDLE_VALUE, "%S: %lu\n", Detail.Data.DevicePath, GetLastError());
        if (Device == INVALID_HANDLE_VALUE)
            continue;

        for (i = 0; i < ARRAYSIZE(Codes); i++)
        {
            ZeroMemory(&Query, sizeof(Query));
            Query.PropertyId = StorageDeviceProperty;
            Query.QueryType = PropertyStandardQuery;
            Ok = Send(Device, Codes[i], &Query, sizeof(Query), 1024, &Returned, &Error);
            ok(!Ok, "USB device: request 0x%lx: success\n", Codes[i]);
            ok(Returned == 0, "USB device: request 0x%lx: %lu returned\n", Codes[i], Returned);
        }
        CloseHandle(Device);
        Tested++;
    }
    SetupDiDestroyDeviceInfoList(Set);
    return Tested;
}

START_TEST(UsbDiskRequests)
{
    WCHAR Name[32];
    HANDLE Disk;
    DWORD i, Disks = 0;

    for (i = 0; i < 16; i++)
    {
        wsprintfW(Name, L"\\\\.\\PhysicalDrive%lu", i);
        Disk = CreateFileW(Name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (Disk == INVALID_HANDLE_VALUE)
            continue;
        if (IsUsbDisk(Disk))
        {
            TestDisk(Disk, i);
            Disks++;
        }
        CloseHandle(Disk);
    }
    if (!Disks)
    {
        skip("no USB disk\n");
        return;
    }
    ok(TestUsbDevices() != 0, "no USB device below the %lu disks\n", Disks);
}
