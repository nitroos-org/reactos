/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Property requests to a SCSI adapter and its disks whose output buffer is shorter than the answer
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <winuser.h>
#include <winioctl.h>
#include <ntddstor.h>
#include <ntddscsi.h>

/* The tests look at the status and at the lengths only */
static BOOL
Send(HANDLE Device, DWORD Code, PVOID In, DWORD InLength, DWORD OutLength, PDWORD Returned)
{
    static BYTE Out[1024];

    ZeroMemory(Out, sizeof(Out));
    *Returned = 0;
    SetLastError(0xDEADBEEF);
    return DeviceIoControl(Device, Code, In, InLength, Out, OutLength, Returned, NULL);
}

static BOOL
IsScsi(HANDLE Device)
{
    STORAGE_PROPERTY_QUERY Query = { StorageAdapterProperty, PropertyStandardQuery };
    STORAGE_ADAPTER_DESCRIPTOR Descriptor[8];
    DWORD Returned;

    ZeroMemory(Descriptor, sizeof(Descriptor));
    return DeviceIoControl(Device, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), Descriptor, sizeof(Descriptor), &Returned, NULL) &&
           Returned >= sizeof(Descriptor[0]) && Descriptor[0].BusType == BusTypeScsi;
}

static void
TestProperty(HANDLE Device, PCWSTR Name, STORAGE_PROPERTY_ID Property)
{
    STORAGE_PROPERTY_QUERY Query;
    DWORD Returned, i;
    BOOL Ok;

    ZeroMemory(&Query, sizeof(Query));
    Query.PropertyId = Property;
    Query.QueryType = PropertyStandardQuery;
    for (i = 0; i < sizeof(STORAGE_DESCRIPTOR_HEADER); i++)
    {
        Ok = Send(Device, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), i, &Returned);
        ok(!Ok, "%S: property %d, %lu bytes: success\n", Name, Property, i);
        ok(Returned == 0, "%S: property %d, %lu bytes: %lu returned\n", Name, Property, i, Returned);
    }
    Ok = Send(Device, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), sizeof(STORAGE_DESCRIPTOR_HEADER), &Returned);
    ok(Ok, "%S: property %d, header: error %lu\n", Name, Property, GetLastError());
    ok(Returned == sizeof(STORAGE_DESCRIPTOR_HEADER), "%S: property %d, header: %lu returned\n", Name, Property, Returned);
    Ok = Send(Device, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), 1024, &Returned);
    ok(Ok, "%S: property %d: error %lu\n", Name, Property, GetLastError());
    ok(Returned > sizeof(STORAGE_DESCRIPTOR_HEADER), "%S: property %d: %lu returned\n", Name, Property, Returned);
}

START_TEST(ScsiDiskRequests)
{
    WCHAR Name[32];
    HANDLE Device;
    DWORD i, Disks = 0, Adapters = 0, Returned;

    for (i = 0; i < 32; i++)
    {
        wsprintfW(Name, (i < 16) ? L"\\\\.\\PhysicalDrive%lu" : L"\\\\.\\Scsi%lu:", i % 16);
        Device = CreateFileW(Name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (Device == INVALID_HANDLE_VALUE)
            continue;
        if (IsScsi(Device))
        {
            TestProperty(Device, Name, StorageAdapterProperty);
            if (i < 16)
            {
                TestProperty(Device, Name, StorageDeviceProperty);
                Disks++;
            }
            else
            {
                /* The dump pointers are addresses for the kernel */
                ok(!Send(Device, IOCTL_SCSI_GET_DUMP_POINTERS, NULL, 0, 1024, &Returned), "%S: dump pointers: success\n", Name);
                ok(Returned == 0, "%S: dump pointers: %lu returned\n", Name, Returned);
                Adapters++;
            }
        }
        CloseHandle(Device);
    }
    trace("%lu disks, %lu adapters\n", Disks, Adapters);
    if (!Disks && !Adapters)
        skip("no SCSI adapter\n");
}
