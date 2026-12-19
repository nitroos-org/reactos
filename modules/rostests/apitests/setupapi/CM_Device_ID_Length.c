/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for device ID lengths the PnP manager service checks
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <cfgmgr32.h>

/*
 * An enumerator filter of MAX_DEVICE_ID_LEN characters or more is answered with CR_FAILURE, by the size
 * call and the list call, for an administrator and a standard user alike (Windows 10, measured).
 */
static
void
TestFilterLength(
    _In_ ULONG Characters)
{
    PWSTR Filter, Buffer;
    ULONG Length = 0, i;
    CONFIGRET cr;

    Filter = HeapAlloc(GetProcessHeap(), 0, (Characters + 1) * sizeof(WCHAR));
    Buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 64 * sizeof(WCHAR));
    if (!Filter || !Buffer)
    {
        skip("No memory\n");
        goto Done;
    }
    for (i = 0; i < Characters; i++)
        Filter[i] = (i % 40 == 39) ? L'\\' : L'K';
    Filter[Characters] = UNICODE_NULL;

    cr = CM_Get_Device_ID_List_SizeW(&Length, Filter, CM_GETIDLIST_FILTER_ENUMERATOR);
    ok(cr == CR_FAILURE, "Size, %lu characters: cr %lx\n", Characters, cr);

    cr = CM_Get_Device_ID_ListW(Filter, Buffer, 64, CM_GETIDLIST_FILTER_ENUMERATOR);
    ok(cr == CR_FAILURE, "List, %lu characters: cr %lx\n", Characters, cr);

    /* The service still answers */
    Length = 0;
    cr = CM_Get_Device_ID_List_SizeW(&Length, L"ROOT", CM_GETIDLIST_FILTER_ENUMERATOR);
    ok(cr == CR_SUCCESS && Length > 1, "ROOT after %lu characters: cr %lx, length %lu\n", Characters, cr, Length);

Done:
    if (Filter)
        HeapFree(GetProcessHeap(), 0, Filter);
    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
}

/* CM_Add_ID of an ID longer than the device's own ID: the ID is appended in full */
static
void
TestAddLongId(void)
{
    static const WCHAR FirstId[] = L"K18\0";
    WCHAR LongId[160];
    WCHAR List[512];
    DEVINST RootDevInst, DevInst;
    WCHAR DeviceId[MAX_DEVICE_ID_LEN] = L"Root\\K18ADDID\\0000";
    ULONG Size, i;
    BOOL Found = FALSE;
    PCWSTR p;
    CONFIGRET cr;

    cr = CM_Locate_DevNodeW(&RootDevInst, NULL, CM_LOCATE_DEVNODE_NORMAL);
    ok_long(cr, CR_SUCCESS);
    if (cr != CR_SUCCESS)
        return;

    /* One fixed phantom device: a run after an earlier one uses the device that run made */
    cr = CM_Create_DevNodeW(&DevInst, DeviceId, RootDevInst, CM_CREATE_DEVNODE_PHANTOM);
    if (cr == CR_ALREADY_SUCH_DEVNODE)
        cr = CM_Locate_DevNodeW(&DevInst, DeviceId, CM_LOCATE_DEVNODE_PHANTOM);
    if (cr != CR_SUCCESS)
    {
        skip("No phantom device (cr %lx; this row needs an administrator)\n", cr);
        return;
    }

    cr = CM_Set_DevNode_Registry_PropertyW(DevInst, CM_DRP_HARDWAREID, (PVOID)FirstId, sizeof(FirstId), 0);
    ok_long(cr, CR_SUCCESS);
    if (cr != CR_SUCCESS)
        goto done;

    for (i = 0; i < _countof(LongId) - 1; i++)
        LongId[i] = L'A' + (WCHAR)(i % 26);
    LongId[_countof(LongId) - 1] = UNICODE_NULL;

    cr = CM_Add_IDW(DevInst, LongId, CM_ADD_ID_HARDWARE);
    ok_long(cr, CR_SUCCESS);

    Size = sizeof(List);
    ZeroMemory(List, sizeof(List));
    cr = CM_Get_DevNode_Registry_PropertyW(DevInst, CM_DRP_HARDWAREID, NULL, List, &Size, 0);
    ok_long(cr, CR_SUCCESS);
    if (cr != CR_SUCCESS)
        goto done;

    ok(wcscmp(List, L"K18") == 0, "First entry '%S'\n", List);
    for (p = List; *p != UNICODE_NULL && p < List + _countof(List); p += wcslen(p) + 1)
    {
        if (wcscmp(p, LongId) == 0)
            Found = TRUE;
    }
    ok(Found, "The added ID is not in the list\n");

done:
    /* The phantom device is removed again where that is implemented */
    cr = CM_Uninstall_DevNode(DevInst, 0);
    trace("CM_Uninstall_DevNode: cr %lx\n", cr);
}

START_TEST(CM_Device_ID_Length)
{
    TestFilterLength(MAX_DEVICE_ID_LEN);
    TestFilterLength(MAX_DEVICE_ID_LEN + 1);
    TestFilterLength(4000);
    TestAddLongId();
}
