/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the device that SetupDiGetDeviceInterfaceDetail names
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <wingdi.h>
#include <winuser.h>
#include <winnls.h>
#include <winreg.h>
#include <setupapi.h>

static const GUID DiskInterface = {0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}};

static void CheckDevice(const SP_DEVINFO_DATA *Info, const SP_DEVINFO_DATA *Reference)
{
    ok(IsEqualGUID(&Info->ClassGuid, &Reference->ClassGuid), "Another class\n");
    ok(Info->DevInst == Reference->DevInst, "DevInst %lx, expected %lx\n", Info->DevInst, Reference->DevInst);
    ok(Info->Reserved == Reference->Reserved, "Reserved %p, expected %p\n",
       (void *)Info->Reserved, (void *)Reference->Reserved);
}

START_TEST(SetupDiGetDeviceInterfaceDetail)
{
    SP_DEVICE_INTERFACE_DATA Interface;
    SP_DEVINFO_DATA Reference, Info;
    union
    {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W W;
        BYTE Bytes[1024];
    } Detail;
    DWORD Size;
    HDEVINFO Set;
    BOOL Ret;

    Set = SetupDiGetClassDevsW(&DiskInterface, NULL, NULL, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
    ok(Set != INVALID_HANDLE_VALUE, "SetupDiGetClassDevsW failed %lu\n", GetLastError());
    if (Set == INVALID_HANDLE_VALUE)
        return;

    Interface.cbSize = sizeof(Interface);
    if (!SetupDiEnumDeviceInterfaces(Set, NULL, &DiskInterface, 0, &Interface))
    {
        skip("No disk interface\n");
        SetupDiDestroyDeviceInfoList(Set);
        return;
    }

    ZeroMemory(&Reference, sizeof(Reference));
    Reference.cbSize = sizeof(Reference);
    Detail.W.cbSize = sizeof(Detail.W);
    Ret = SetupDiGetDeviceInterfaceDetailW(Set, &Interface, &Detail.W, sizeof(Detail), NULL, &Reference);
    ok(Ret, "Failed %lu\n", GetLastError());
    ok(Reference.DevInst != 0, "No device\n");

    /* without a detail buffer the call fails, and names the device all the same */
    ZeroMemory(&Info, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Size = 0;
    SetLastError(0xdeadbeef);
    Ret = SetupDiGetDeviceInterfaceDetailW(Set, &Interface, NULL, 0, &Size, &Info);
    ok(!Ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Returned %d, error %lu\n", Ret, GetLastError());
    ok(Size >= FIELD_OFFSET(SP_DEVICE_INTERFACE_DETAIL_DATA_W, DevicePath) +
               (lstrlenW(Detail.W.DevicePath) + 1) * sizeof(WCHAR), "Size %lu\n", Size);
    CheckDevice(&Info, &Reference);

    ZeroMemory(&Info, sizeof(Info));
    Info.cbSize = sizeof(Info);
    SetLastError(0xdeadbeef);
    Ret = SetupDiGetDeviceInterfaceDetailW(Set, &Interface, NULL, 0, NULL, &Info);
    ok(!Ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Returned %d, error %lu\n", Ret, GetLastError());
    CheckDevice(&Info, &Reference);

    ZeroMemory(&Info, sizeof(Info));
    Info.cbSize = sizeof(Info);
    SetLastError(0xdeadbeef);
    Ret = SetupDiGetDeviceInterfaceDetailA(Set, &Interface, NULL, 0, &Size, &Info);
    ok(!Ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Returned %d, error %lu\n", Ret, GetLastError());
    CheckDevice(&Info, &Reference);

    SetupDiDestroyDeviceInfoList(Set);
}
