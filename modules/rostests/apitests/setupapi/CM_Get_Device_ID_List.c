/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for CM_Get_Device_ID_List(_Size) with an enumerator filter
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <cfgmgr32.h>
#include <strsafe.h>

/* Gets the list for a filter; returns the buffer (HeapFree it) or NULL with the result in *pcr */
static
PWSTR
GetList(
    _In_ PCWSTR Filter,
    _Out_ PULONG pLength,
    _Out_ CONFIGRET *pcr)
{
    PWSTR Buffer;
    ULONG Length = 0;
    CONFIGRET cr;

    *pLength = 0;
    cr = CM_Get_Device_ID_List_SizeW(&Length, Filter, CM_GETIDLIST_FILTER_ENUMERATOR);
    *pcr = cr;
    if (cr != CR_SUCCESS || Length <= 1)
        return NULL;

    Buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Length * sizeof(WCHAR));
    if (!Buffer)
        return NULL;

    cr = CM_Get_Device_ID_ListW(Filter, Buffer, Length, CM_GETIDLIST_FILTER_ENUMERATOR);
    *pcr = cr;
    if (cr != CR_SUCCESS)
    {
        HeapFree(GetProcessHeap(), 0, Buffer);
        return NULL;
    }

    *pLength = Length;
    return Buffer;
}

/* Every entry starts with Prefix and a backslash, and the list ends inside Length characters */
static
ULONG
CheckEntries(
    _In_ PCWSTR List,
    _In_ ULONG Length,
    _In_ PCWSTR Prefix)
{
    SIZE_T PrefixLength = wcslen(Prefix);
    ULONG Count = 0, Used = 0;
    PCWSTR p = List;

    while (Used < Length && *p != UNICODE_NULL)
    {
        SIZE_T EntryLength = 0;

        while (Used + EntryLength < Length && p[EntryLength] != UNICODE_NULL)
            EntryLength++;

        ok(Used + EntryLength < Length, "Entry %lu is not terminated inside the list\n", Count);
        if (Used + EntryLength >= Length)
            break;
        ok(_wcsnicmp(p, Prefix, PrefixLength) == 0 && p[PrefixLength] == L'\\',
           "Entry %lu '%S' does not start with '%S\\'\n", Count, p, Prefix);
        Count++;
        Used += (ULONG)EntryLength + 1;
        p += EntryLength + 1;
    }
    ok(Used < Length, "The list has no final terminator inside %lu characters\n", Length);
    return Count;
}

START_TEST(CM_Get_Device_ID_List)
{
    WCHAR DeviceFilter[MAX_DEVICE_ID_LEN];
    WCHAR LongFilter[MAX_DEVICE_ID_LEN];
    PWSTR List, DeviceList, Separator;
    ULONG Length, DeviceLength, Count, i;
    CONFIGRET cr;

    /* An enumerator: every entry is ROOT\<device>\<instance> */
    List = GetList(L"ROOT", &Length, &cr);
    ok_long(cr, CR_SUCCESS);
    if (!List)
    {
        skip("No list for the ROOT enumerator (cr %lx)\n", cr);
        return;
    }
    Count = CheckEntries(List, Length, L"ROOT");
    ok(Count > 0, "No device under ROOT\n");

    /* A device (enumerator and device part of the first entry): every entry is that device and an instance */
    StringCchCopyW(DeviceFilter, _countof(DeviceFilter), List);
    Separator = wcsrchr(DeviceFilter, L'\\');
    if (Separator && Separator != wcschr(DeviceFilter, L'\\'))
    {
        *Separator = UNICODE_NULL;
        DeviceList = GetList(DeviceFilter, &DeviceLength, &cr);
        ok_long(cr, CR_SUCCESS);
        if (DeviceList)
        {
            Count = CheckEntries(DeviceList, DeviceLength, DeviceFilter);
            ok(Count > 0, "No instance of '%S'\n", DeviceFilter);
            HeapFree(GetProcessHeap(), 0, DeviceList);
        }
    }
    else
    {
        skip("The first entry '%S' has no device part\n", List);
    }
    HeapFree(GetProcessHeap(), 0, List);

    /* The longest filter a device instance ID allows, naming no enumerator: no list */
    for (i = 0; i < MAX_DEVICE_ID_LEN - 1; i++)
        LongFilter[i] = L'K';
    LongFilter[MAX_DEVICE_ID_LEN - 1] = UNICODE_NULL;
    Length = 0;
    cr = CM_Get_Device_ID_List_SizeW(&Length, LongFilter, CM_GETIDLIST_FILTER_ENUMERATOR);
    ok(cr != CR_SUCCESS || Length <= 1, "Size of an unknown enumerator: cr %lx, length %lu\n", cr, Length);
}
