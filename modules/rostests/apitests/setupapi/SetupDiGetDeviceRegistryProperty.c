/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for SetupDiGetDeviceRegistryProperty: the data, the type and the size protocol
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The documented contract is tested: a call that does not fit fails with ERROR_INSUFFICIENT_BUFFER and
 * RequiredSize is the number of bytes (characters for the A function) the value needs; the type is returned
 * by the call that only asks for the size too.
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <stdio.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winuser.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <wchar.h>

#define MAX_DEVICES_PER_PROPERTY 12

static const struct
{
    DWORD Property;
    PCSTR Name;
    DWORD Type;
} Properties[] =
{
    { SPDRP_PHYSICAL_DEVICE_OBJECT_NAME, "PhysicalDeviceObjectName", REG_SZ },
    { SPDRP_HARDWAREID, "HardwareId", REG_MULTI_SZ },
    { SPDRP_COMPATIBLEIDS, "CompatibleIds", REG_MULTI_SZ },
    { SPDRP_FRIENDLYNAME, "FriendlyName", REG_SZ },
    { SPDRP_DEVICEDESC, "DeviceDesc", REG_SZ },
    { SPDRP_CLASS, "Class", REG_SZ },
    { SPDRP_ENUMERATOR_NAME, "EnumeratorName", REG_SZ },
};

static
void
CheckW(HDEVINFO Set, PSP_DEVINFO_DATA Device, DWORD Property, PCSTR Name, DWORD Size, DWORD Type, const BYTE *Data)
{
    BYTE Buffer[2048];
    DWORD GotType, Required;
    DWORD Try[3];
    BOOL Ret;
    int i;

    /* The call that asks for the size */
    GotType = 0xdeadbeef;
    Required = 0;
    SetLastError(0xdeadbeef);
    Ret = SetupDiGetDeviceRegistryPropertyW(Set, Device, Property, &GotType, NULL, 0, &Required);
    ok(!Ret, "%s: the size query succeeded\n", Name);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "%s: size query: GetLastError() = %lu\n", Name, GetLastError());
    ok(Required == Size, "%s: size query: Required = %lu, expected %lu\n", Name, Required, Size);
    ok(GotType == Type, "%s: size query: type %lu, expected %lu\n", Name, GotType, Type);

    /* Buffers that are too small: one byte, one character, one byte short, two bytes short */
    Try[0] = 1;
    Try[1] = sizeof(WCHAR);
    Try[2] = Size - 1;
    for (i = 0; i < 3; i++)
    {
        if (Try[i] >= Size)
            continue;
        GotType = 0xdeadbeef;
        Required = 0;
        memset(Buffer, 0x55, sizeof(Buffer));
        SetLastError(0xdeadbeef);
        Ret = SetupDiGetDeviceRegistryPropertyW(Set, Device, Property, &GotType, Buffer, Try[i], &Required);
        ok(!Ret, "%s: a buffer of %lu bytes was enough for %lu\n", Name, Try[i], Size);
        ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "%s: %lu bytes: GetLastError() = %lu\n",
           Name, Try[i], GetLastError());
        ok(Required == Size, "%s: %lu bytes: Required = %lu, expected %lu\n", Name, Try[i], Required, Size);
        ok(GotType == Type, "%s: %lu bytes: type %lu, expected %lu\n", Name, Try[i], GotType, Type);
    }

    /* Exactly enough, and more than enough */
    for (i = 0; i < 2; i++)
    {
        DWORD Have = i ? Size + 16 : Size;

        GotType = 0xdeadbeef;
        Required = 0;
        memset(Buffer, 0x55, sizeof(Buffer));
        SetLastError(0xdeadbeef);
        Ret = SetupDiGetDeviceRegistryPropertyW(Set, Device, Property, &GotType, Buffer, Have, &Required);
        ok(Ret, "%s: %lu bytes (needed %lu): failed with %lu\n", Name, Have, Size, GetLastError());
        ok(Required == Size, "%s: %lu bytes: Required = %lu, expected %lu\n", Name, Have, Required, Size);
        ok(GotType == Type, "%s: %lu bytes: type %lu, expected %lu\n", Name, Have, GotType, Type);
        ok(!memcmp(Buffer, Data, Size), "%s: %lu bytes: the data differ\n", Name, Have);
    }
}

static
void
CheckA(HDEVINFO Set, PSP_DEVINFO_DATA Device, DWORD Property, PCSTR Name, DWORD SizeW, DWORD Type)
{
    CHAR Buffer[2048];
    DWORD GotType, Required;
    DWORD Size = SizeW / sizeof(WCHAR);
    DWORD Try[3];
    BOOL Ret;
    int i;

    GotType = 0xdeadbeef;
    Required = 0;
    SetLastError(0xdeadbeef);
    Ret = SetupDiGetDeviceRegistryPropertyA(Set, Device, Property, &GotType, NULL, 0, &Required);
    ok(!Ret, "%s (A): the size query succeeded\n", Name);
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "%s (A): size query: GetLastError() = %lu\n", Name, GetLastError());
    ok(Required == Size, "%s (A): size query: Required = %lu, expected %lu\n", Name, Required, Size);
    ok(GotType == Type, "%s (A): size query: type %lu, expected %lu\n", Name, GotType, Type);

    Try[0] = 1;
    Try[1] = 2;
    Try[2] = Size - 1;
    for (i = 0; i < 3; i++)
    {
        if (Try[i] >= Size)
            continue;
        GotType = 0xdeadbeef;
        Required = 0;
        SetLastError(0xdeadbeef);
        Ret = SetupDiGetDeviceRegistryPropertyA(Set, Device, Property, &GotType, (PBYTE)Buffer, Try[i], &Required);
        ok(!Ret, "%s (A): a buffer of %lu bytes was enough for %lu\n", Name, Try[i], Size);
        ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "%s (A): %lu bytes: GetLastError() = %lu\n",
           Name, Try[i], GetLastError());
        ok(Required == Size, "%s (A): %lu bytes: Required = %lu, expected %lu\n", Name, Try[i], Required, Size);
        ok(GotType == Type, "%s (A): %lu bytes: type %lu, expected %lu\n", Name, Try[i], GotType, Type);
    }

    for (i = 0; i < 2; i++)
    {
        DWORD Have = i ? Size + 16 : Size;

        GotType = 0xdeadbeef;
        Required = 0;
        memset(Buffer, 0x55, sizeof(Buffer));
        SetLastError(0xdeadbeef);
        Ret = SetupDiGetDeviceRegistryPropertyA(Set, Device, Property, &GotType, (PBYTE)Buffer, Have, &Required);
        ok(Ret, "%s (A): %lu bytes (needed %lu): failed with %lu\n", Name, Have, Size, GetLastError());
        ok(Required == Size, "%s (A): %lu bytes: Required = %lu, expected %lu\n", Name, Have, Required, Size);
        ok(GotType == Type, "%s (A): %lu bytes: type %lu, expected %lu\n", Name, Have, GotType, Type);
        ok(Buffer[Size - 1] == 0, "%s (A): %lu bytes: not terminated\n", Name, Have);
    }
}

START_TEST(SetupDiGetDeviceRegistryProperty)
{
    HDEVINFO DeviceInfoSet;
    SP_DEVINFO_DATA DeviceInfoData;
    DWORD Index, Checked[RTL_NUMBER_OF(Properties)] = { 0 };
    UINT p;

    DeviceInfoSet = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (DeviceInfoSet == INVALID_HANDLE_VALUE)
    {
        skip("SetupDiGetClassDevsW failed with %lu\n", GetLastError());
        return;
    }

    ZeroMemory(&DeviceInfoData, sizeof(DeviceInfoData));
    DeviceInfoData.cbSize = sizeof(DeviceInfoData);
    for (Index = 0; SetupDiEnumDeviceInfo(DeviceInfoSet, Index, &DeviceInfoData); Index++)
    {
        WCHAR InstanceId[200];
        BYTE Data[2048];

        if (!SetupDiGetDeviceInstanceIdW(DeviceInfoSet, &DeviceInfoData, InstanceId, RTL_NUMBER_OF(InstanceId), NULL))
            continue;

        for (p = 0; p < RTL_NUMBER_OF(Properties); p++)
        {
            DWORD Type = 0, Size = 0;

            if (Checked[p] >= MAX_DEVICES_PER_PROPERTY)
                continue;

            memset(Data, 0, sizeof(Data));
            if (!SetupDiGetDeviceRegistryPropertyW(DeviceInfoSet, &DeviceInfoData, Properties[p].Property,
                                                   &Type, Data, sizeof(Data), &Size))
                continue;       /* this device does not have the property */
            if (Size < 2 * sizeof(WCHAR))
                continue;       /* nothing to cut short */

            Checked[p]++;
            ok(Type == Properties[p].Type, "%s: type %lu\n", Properties[p].Name, Type);
            if (Properties[p].Property == SPDRP_PHYSICAL_DEVICE_OBJECT_NAME)
            {
                WCHAR FromCm[260];
                DWORD CmSize = sizeof(FromCm);

                ok(!_wcsnicmp((PWSTR)Data, L"\\Device\\", 8), "'%ls' is not the name of a device object\n", (PWSTR)Data);
                ok(_wcsicmp((PWSTR)Data, InstanceId) != 0, "the property is the instance id '%ls'\n", InstanceId);
                ok(CM_Get_DevNode_Registry_PropertyW(DeviceInfoData.DevInst, CM_DRP_PHYSICAL_DEVICE_OBJECT_NAME,
                                                     NULL, FromCm, &CmSize, 0) == CR_SUCCESS, "cfgmgr32 failed\n");
                ok(!wcscmp((PWSTR)Data, FromCm), "setupapi gave '%ls', cfgmgr32 gave '%ls'\n", (PWSTR)Data, FromCm);
            }

            CheckW(DeviceInfoSet, &DeviceInfoData, Properties[p].Property, Properties[p].Name, Size, Properties[p].Type, Data);
            CheckA(DeviceInfoSet, &DeviceInfoData, Properties[p].Property, Properties[p].Name, Size, Properties[p].Type);
        }
    }

    for (p = 0; p < RTL_NUMBER_OF(Properties); p++)
    {
        if (!Checked[p])
            skip("no present device has the property %s\n", Properties[p].Name);
    }

    SetupDiDestroyDeviceInfoList(DeviceInfoSet);
}
