/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the buffer size of the property calls of the Plug and Play service
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The configuration manager functions send one size. The RPC interface below them has two for some calls; the one that
 * the size of the buffer comes from is the only one that counts.
 */

#include <apitest.h>

#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <wchar.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devguid.h>
#include <rpc.h>

#include "pnp_c.h"

#define SCRATCH_CLASS       L"{5D1E3B0A-7C0B-4C39-9C5F-2B7F0A6D4E11}"
#define SCRATCH_CLASS_KEY   L"System\\CurrentControlSet\\Control\\Class\\" SCRATCH_CLASS
#define FILL                0x55

DEFINE_GUID(GUID_SCRATCH_CLASS, 0x5D1E3B0A, 0x7C0B, 0x4C39, 0x9C, 0x5F, 0x2B, 0x7F, 0x0A, 0x6D, 0x4E, 0x11);
DEFINE_GUID(GUID_TEST_ITF_DISK, 0x53F56307, 0xB6BF, 0x11D0, 0x94, 0xF2, 0x00, 0xA0, 0xC9, 0x1E, 0xFB, 0x8B);

void __RPC_FAR * __RPC_USER
midl_user_allocate(SIZE_T len)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, len);
}

void __RPC_USER
midl_user_free(void __RPC_FAR * ptr)
{
    HeapFree(GetProcessHeap(), 0, ptr);
}

static
RPC_BINDING_HANDLE
Connect(void)
{
    RPC_BINDING_HANDLE hBinding = NULL;
    PWSTR pszBinding = NULL;

    if (RpcStringBindingComposeW(NULL, L"ncacn_np", NULL, L"\\pipe\\plugplay", NULL, &pszBinding) != RPC_S_OK)
        return NULL;

    if (RpcBindingFromStringBindingW(pszBinding, &hBinding) != RPC_S_OK)
        hBinding = NULL;

    RpcStringFreeW(&pszBinding);
    return hBinding;
}

/* TRUE if the bytes from Start on still are what the test put there */
static
BOOL
IsUntouched(const BYTE *Buffer, ULONG Start, ULONG Size)
{
    ULONG i;

    for (i = Start; i < Size; i++)
    {
        if (Buffer[i] != FILL)
            return FALSE;
    }

    return TRUE;
}

/* Finds a present device that has the property */
static
BOOL
FindDevice(ULONG Property, PWSTR DeviceId, ULONG Length, DEVINST *DevInst)
{
    BYTE Buffer[1024];
    PWSTR List, p;
    ULONG ListLength = 0, Size;
    BOOL Found = FALSE;

    if (CM_Get_Device_ID_List_SizeW(&ListLength, NULL, CM_GETIDLIST_FILTER_NONE) != CR_SUCCESS || !ListLength)
        return FALSE;

    List = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ListLength * sizeof(WCHAR));
    if (!List)
        return FALSE;

    if (CM_Get_Device_ID_ListW(NULL, List, ListLength, CM_GETIDLIST_FILTER_NONE) == CR_SUCCESS)
    {
        for (p = List; *p && !Found; p += wcslen(p) + 1)
        {
            if (wcslen(p) >= Length || CM_Locate_DevNodeW(DevInst, p, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
                continue;

            Size = sizeof(Buffer);
            if (CM_Get_DevNode_Registry_PropertyW(*DevInst, Property, NULL, Buffer, &Size, 0) == CR_SUCCESS &&
                Size > 3 * sizeof(WCHAR))
            {
                wcscpy(DeviceId, p);
                Found = TRUE;
            }
        }
    }

    HeapFree(GetProcessHeap(), 0, List);
    return Found;
}

static
void
TestDeviceProperty(RPC_BINDING_HANDLE hBinding, ULONG Property, PCSTR Name)
{
    WCHAR DeviceId[MAX_DEVICE_ID_LEN];
    BYTE Data[1024], Buffer[1024];
    ULONG Need, Size, Type, WantType, i;
    PNP_PROP_SIZE Transfer, Length;
    DEVINST DevInst;
    DWORD cr;

    if (!FindDevice(Property, DeviceId, _countof(DeviceId), &DevInst))
    {
        skip("%s: no device has it\n", Name);
        return;
    }

    memset(Data, 0, sizeof(Data));
    Need = sizeof(Data);
    WantType = 0;
    cr = CM_Get_DevNode_Registry_PropertyW(DevInst, Property, &WantType, Data, &Need, 0);
    ok(cr == CR_SUCCESS, "%s: %lx\n", Name, cr);
    ok(WantType == REG_SZ, "%s: type %lu\n", Name, WantType);

    /* One size: exactly enough, more than enough, too small */
    for (i = 0; i < 3; i++)
    {
        ULONG Have = (i == 0) ? Need : (i == 1) ? Need + 16 : sizeof(WCHAR);

        memset(Buffer, FILL, sizeof(Buffer));
        Size = Have;
        Type = 0;
        cr = CM_Get_DevNode_Registry_PropertyW(DevInst, Property, &Type, Buffer, &Size, 0);
        ok(cr == (i == 2 ? CR_BUFFER_SMALL : CR_SUCCESS), "%s: %lu bytes: %lx\n", Name, Have, cr);
        ok(Size == Need, "%s: %lu bytes: size %lu, expected %lu\n", Name, Have, Size, Need);
        ok(Type == WantType, "%s: %lu bytes: type %lu\n", Name, Have, Type);
        if (i != 2)
            ok(!memcmp(Buffer, Data, Need), "%s: %lu bytes: the data differ\n", Name, Have);
        ok(IsUntouched(Buffer, (i == 2) ? Have : Need, sizeof(Buffer)), "%s: %lu bytes: more was written\n", Name, Have);
    }

    /* The buffer has the transfer length, whatever the other length says */
    memset(Buffer, FILL, sizeof(Buffer));
    Transfer = sizeof(WCHAR);
    Length = Need;
    Type = 0;
    cr = PNP_GetDeviceRegProp(hBinding, DeviceId, Property, &Type, Buffer, &Transfer, &Length, 0);
    ok(cr == CR_BUFFER_SMALL, "%s: %lx\n", Name, cr);
    ok(Transfer == 0, "%s: %lu bytes returned\n", Name, Transfer);
    ok(Length == Need, "%s: size %lu, expected %lu\n", Name, Length, Need);
    ok(IsUntouched(Buffer, sizeof(WCHAR), sizeof(Buffer)), "%s: more was written\n", Name);

    /* A larger transfer length than the other one is enough, as it always was */
    memset(Buffer, FILL, sizeof(Buffer));
    Transfer = Need;
    Length = 0;
    cr = PNP_GetDeviceRegProp(hBinding, DeviceId, Property, &Type, Buffer, &Transfer, &Length, 0);
    ok(cr == CR_SUCCESS, "%s: %lx\n", Name, cr);
    ok(Transfer == Need, "%s: %lu bytes returned\n", Name, Transfer);
    ok(Length == Need, "%s: size %lu, expected %lu\n", Name, Length, Need);
    ok(!memcmp(Buffer, Data, Need), "%s: the data differ\n", Name);

    /* No room at all: the size comes back and no data */
    memset(Buffer, FILL, sizeof(Buffer));
    Transfer = 0;
    Length = 0;
    cr = PNP_GetDeviceRegProp(hBinding, DeviceId, Property, &Type, Buffer, &Transfer, &Length, 0);
    ok(cr == CR_BUFFER_SMALL, "%s: %lx\n", Name, cr);
    ok(Transfer == 0, "%s: %lu bytes returned\n", Name, Transfer);
    ok(Length == Need, "%s: size %lu, expected %lu\n", Name, Length, Need);
    ok(IsUntouched(Buffer, 0, sizeof(Buffer)), "%s: something was written\n", Name);
}

/* A value of the test among the parameters of a device */
static
void
TestCustomProperty(RPC_BINDING_HANDLE hBinding)
{
    static const WCHAR Text[] = L"custom property";
    WCHAR DeviceId[MAX_DEVICE_ID_LEN];
    BYTE Buffer[128];
    PNP_RPC_STRING_LEN Transfer, Length;
    ULONG Type;
    DEVINST DevInst;
    WCHAR KeyName[MAX_DEVICE_ID_LEN + 64];
    HKEY hKey;
    DWORD cr, Disposition;

    if (!FindDevice(CM_DRP_DRIVER, DeviceId, _countof(DeviceId), &DevInst))
    {
        skip("No device with a driver\n");
        return;
    }

    wcscpy(KeyName, L"System\\CurrentControlSet\\Enum\\");
    wcscat(KeyName, DeviceId);
    wcscat(KeyName, L"\\Device Parameters");
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_READ | KEY_WRITE, NULL,
                        &hKey, &Disposition) != ERROR_SUCCESS)
    {
        skip("No access to the parameters of the device\n");
        return;
    }
    ok_long(RegSetValueExW(hKey, L"PnpPropertyBuffer", 0, REG_SZ, (const BYTE *)Text, sizeof(Text)), ERROR_SUCCESS);

    memset(Buffer, FILL, sizeof(Buffer));
    Transfer = 0;
    Length = sizeof(Text);
    Type = 0;
    cr = PNP_GetCustomDevProp(hBinding, DeviceId, (LPWSTR)L"PnpPropertyBuffer", &Type, Buffer, &Transfer, &Length, 0);
    ok_long(cr, CR_SUCCESS);
    ok_long(Transfer, sizeof(Text));
    ok_long(Length, sizeof(Text));
    ok_long(Type, REG_SZ);
    ok(!memcmp(Buffer, Text, sizeof(Text)), "the data differ\n");

    memset(Buffer, FILL, sizeof(Buffer));
    Transfer = 0;
    Length = 0;
    cr = PNP_GetCustomDevProp(hBinding, DeviceId, (LPWSTR)L"PnpPropertyBuffer", &Type, Buffer, &Transfer, &Length, 0);
    ok_long(cr, CR_BUFFER_SMALL);
    ok_long(Transfer, 0);
    ok_long(Length, sizeof(Text));
    ok(IsUntouched(Buffer, 0, sizeof(Buffer)), "something was written\n");

    RegDeleteValueW(hKey, L"PnpPropertyBuffer");
    RegCloseKey(hKey);
    if (Disposition == REG_CREATED_NEW_KEY)
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, KeyName);
}

static
void
TestClassProperty(RPC_BINDING_HANDLE hBinding)
{
    BYTE Data[40], Buffer[256];
    ULONG Size, Type, i;
    PNP_RPC_STRING_LEN Transfer, Length;
    HKEY hKey;
    LONG Error;
    DWORD cr;

    /* A class of the test, with a value of the test as the property */
    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, SCRATCH_CLASS_KEY L"\\Properties", 0, NULL,
                            REG_OPTION_NON_VOLATILE, KEY_WRITE, NULL, &hKey, NULL);
    if (Error != ERROR_SUCCESS)
    {
        skip("No class key: %ld\n", Error);
        return;
    }

    for (i = 0; i < sizeof(Data); i++)
        Data[i] = (BYTE)(i + 1);
    Error = RegSetValueExW(hKey, L"Security", 0, REG_BINARY, Data, sizeof(Data));
    ok_long(Error, ERROR_SUCCESS);
    RegCloseKey(hKey);

    for (i = 0; i < 3; i++)
    {
        ULONG Have = (i == 0) ? sizeof(Data) : (i == 1) ? sizeof(Data) + 16 : sizeof(DWORD);

        memset(Buffer, FILL, sizeof(Buffer));
        Size = Have;
        Type = 0;
        cr = CM_Get_Class_Registry_PropertyW((LPGUID)&GUID_SCRATCH_CLASS, CM_CRP_SECURITY, &Type, Buffer, &Size, 0, NULL);
        ok(cr == (i == 2 ? CR_BUFFER_SMALL : CR_SUCCESS), "%lu bytes: %lx\n", Have, cr);
        ok(Size == sizeof(Data), "%lu bytes: size %lu\n", Have, Size);
        if (i != 2)
        {
            ok(Type == REG_BINARY, "%lu bytes: type %lu\n", Have, Type);
            ok(!memcmp(Buffer, Data, sizeof(Data)), "%lu bytes: the data differ\n", Have);
        }
        ok(IsUntouched(Buffer, (i == 2) ? Have : sizeof(Data), sizeof(Buffer)), "%lu bytes: more was written\n", Have);
    }

    /* The question about the size, with and without a buffer */
    for (i = 0; i < 2; i++)
    {
        memset(Buffer, FILL, sizeof(Buffer));
        Size = 0;
        cr = CM_Get_Class_Registry_PropertyW((LPGUID)&GUID_SCRATCH_CLASS, CM_CRP_SECURITY, NULL, i ? NULL : Buffer,
                                             &Size, 0, NULL);
        ok(cr == CR_BUFFER_SMALL, "%s buffer: %lx\n", i ? "no" : "a", cr);
        ok(Size == sizeof(Data), "%s buffer: size %lu\n", i ? "no" : "a", Size);
        ok(IsUntouched(Buffer, 0, sizeof(Buffer)), "%s buffer: something was written\n", i ? "no" : "a");
    }

    memset(Buffer, FILL, sizeof(Buffer));
    Transfer = sizeof(DWORD);
    Length = sizeof(Data);
    Type = 0;
    cr = PNP_GetClassRegProp(hBinding, (LPWSTR)SCRATCH_CLASS, CM_CRP_SECURITY, &Type, Buffer, &Transfer, &Length, 0);
    ok_long(cr, CR_BUFFER_SMALL);
    ok_long(Transfer, 0);
    ok_long(Length, sizeof(Data));
    ok(IsUntouched(Buffer, sizeof(DWORD), sizeof(Buffer)), "more was written\n");

    RegDeleteKeyW(HKEY_LOCAL_MACHINE, SCRATCH_CLASS_KEY L"\\Properties");
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, SCRATCH_CLASS_KEY);
}

/* The driver key of a device that has one: a buffer that is too small for its name is refused and nothing changes */
static
void
TestClassInstance(RPC_BINDING_HANDLE hBinding)
{
    WCHAR DeviceId[MAX_DEVICE_ID_LEN];
    WCHAR Driver[128], After[128];
    ULONG Size;
    DEVINST DevInst;
    DWORD cr;

    if (!FindDevice(CM_DRP_DRIVER, DeviceId, _countof(DeviceId), &DevInst))
    {
        skip("No device has a driver key\n");
        return;
    }

    memset(Driver, 0, sizeof(Driver));
    Size = sizeof(Driver);
    cr = CM_Get_DevNode_Registry_PropertyW(DevInst, CM_DRP_DRIVER, NULL, Driver, &Size, 0);
    ok_long(cr, CR_SUCCESS);

    memset(After, 0, sizeof(After));
    cr = PNP_GetClassInstance(hBinding, DeviceId, After, 4);
    ok_long(cr, CR_BUFFER_SMALL);
    ok_int(After[0], 0);

    /* The length is in characters */
    memset(After, 0, sizeof(After));
    cr = PNP_GetClassInstance(hBinding, DeviceId, After, wcslen(Driver) + 1);
    ok_long(cr, CR_SUCCESS);
    ok_wstr(After, Driver);
}

/* What does not fit is refused without a part of the list */
static
void
TestInterfaceList(RPC_BINDING_HANDLE hBinding)
{
    BYTE Buffer[256];
    PNP_RPC_BUFFER_SIZE Need = 0, Length;
    DWORD cr;

    cr = PNP_GetInterfaceDeviceListSize(hBinding, &Need, (GUID *)&GUID_TEST_ITF_DISK, NULL,
                                        CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    ok_long(cr, CR_SUCCESS);
    if (cr != CR_SUCCESS || Need <= 2 * sizeof(WCHAR))
    {
        skip("No disk interface\n");
        return;
    }

    memset(Buffer, FILL, sizeof(Buffer));
    Length = 2 * sizeof(WCHAR);
    cr = PNP_GetInterfaceDeviceList(hBinding, (GUID *)&GUID_TEST_ITF_DISK, NULL, Buffer, &Length,
                                    CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    ok_long(cr, CR_BUFFER_SMALL);
    ok_long(Length, 0);
    ok(IsUntouched(Buffer, 2 * sizeof(WCHAR), sizeof(Buffer)), "more was written\n");
}

START_TEST(PnpPropertyBuffer)
{
    RPC_BINDING_HANDLE hBinding;

    /* The interface is the one of this service */
    if (!is_reactos())
    {
        skip("Only for the Plug and Play service of ReactOS\n");
        return;
    }

    hBinding = Connect();
    if (!hBinding)
    {
        skip("No binding\n");
        return;
    }

    RpcTryExcept
    {
        /* From the registry and from the device node */
        TestDeviceProperty(hBinding, CM_DRP_DEVICEDESC, "DeviceDesc");
        TestDeviceProperty(hBinding, CM_DRP_ENUMERATOR_NAME, "EnumeratorName");
        TestCustomProperty(hBinding);
        TestClassProperty(hBinding);
        TestClassInstance(hBinding);
        TestInterfaceList(hBinding);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        ok(FALSE, "RPC exception %lu\n", RpcExceptionCode());
    }
    RpcEndExcept;

    RpcBindingFree(&hBinding);
}
