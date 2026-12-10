/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DeleteIPAddress of a context that is not one: a number above 16 bits must not name the address
 *              whose context is its low 16 bits
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "Ipv6Common.h"

static BOOL FindAdapter(DWORD *Index, IPAddr *First)
{
    IP_ADAPTER_INFO *Info, *Adapter;
    ULONG Size = 0;
    BOOL Found = FALSE;

    if (GetAdaptersInfo(NULL, &Size) != ERROR_BUFFER_OVERFLOW)
        return FALSE;
    Info = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Info)
        return FALSE;
    if (GetAdaptersInfo(Info, &Size) == NO_ERROR)
    {
        for (Adapter = Info; Adapter && !Found; Adapter = Adapter->Next)
        {
            IPAddr Address = inet_addr(Adapter->IpAddressList.IpAddress.String);
            if (Address != 0 && Address != INADDR_NONE && (Address & 0xff) != 127)
            {
                *Index = Adapter->Index;
                *First = Address;
                Found = TRUE;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return Found;
}

static BOOL AdapterHasAddress(DWORD Index, IPAddr Address)
{
    IP_ADAPTER_INFO *Info, *Adapter;
    IP_ADDR_STRING *Entry;
    ULONG Size = 0;
    BOOL Found = FALSE;

    if (GetAdaptersInfo(NULL, &Size) != ERROR_BUFFER_OVERFLOW)
        return FALSE;
    Info = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Info)
        return FALSE;
    if (GetAdaptersInfo(Info, &Size) == NO_ERROR)
    {
        for (Adapter = Info; Adapter; Adapter = Adapter->Next)
        {
            if (Adapter->Index != Index)
                continue;
            for (Entry = &Adapter->IpAddressList; Entry; Entry = Entry->Next)
                if (inet_addr(Entry->IpAddress.String) == Address)
                    Found = TRUE;
        }
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return Found;
}

START_TEST(DeleteIPAddressContext)
{
    DWORD Index, Error;
    IPAddr First, Second;
    ULONG Nte = 0, Instance = 0;

    if (!is_reactos())
    {
        skip("The context rows are ReactOS-specific\n");
        return;
    }
    if (!FindAdapter(&Index, &First))
    {
        skip("No adapter with an IPv4 address\n");
        return;
    }

    /* an address of the documentation range, in a subnet the first address is not in */
    Second = inet_addr("192.0.2.77");
    if (First == Second)
        Second = inet_addr("192.0.2.78");
    Error = AddIPAddress(Second, inet_addr("255.255.255.0"), Index, &Nte, &Instance);
    ok(Error == NO_ERROR, "AddIPAddress returned %lu\n", Error);
    if (Error != NO_ERROR)
        return;
    ok(AdapterHasAddress(Index, Second), "The second address is not listed\n");

    /* the context is 16 bits wide: a number whose low 16 bits are the context is not the context */
    Error = DeleteIPAddress(Nte | 0x10000);
    ok(Error != NO_ERROR, "DeleteIPAddress(context | 0x10000) returned %lu\n", Error);
    ok(AdapterHasAddress(Index, Second), "The second address was removed by a context that is not its own\n");
    Error = DeleteIPAddress(Nte | 0x80000000);
    ok(Error != NO_ERROR, "DeleteIPAddress(context | 0x80000000) returned %lu\n", Error);
    ok(AdapterHasAddress(Index, Second), "The second address was removed by a context with the top bit set\n");

    Error = DeleteIPAddress(Nte);
    ok(Error == NO_ERROR, "DeleteIPAddress(context) returned %lu\n", Error);
    ok(!AdapterHasAddress(Index, Second), "The second address is still listed\n");
    ok(AdapterHasAddress(Index, First), "The first address is gone\n");
}
