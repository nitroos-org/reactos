/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for D3DKMTEnumAdapters2 without a display miniport (basic render)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Expected answers were measured on Windows 10 22H2. The number of adapters differs between systems, so the
 * rows only use the count the call itself reports. The same executable runs on Windows and on ReactOS.
 */

#include "precomp.h"

#include <ntstatus.h>
#include <d3dkmthk.h>

typedef struct { UINT hAdapter; LUID AdapterLuid; ULONG NumOfSources; BOOL bPrecisePresentRegionsPreferred; } K_ADAPTERINFO;
typedef struct { ULONG NumAdapters; D3DKMT_PTR(K_ADAPTERINFO*, pAdapters); } K_ENUMADAPTERS2;
typedef struct { UINT hAdapter; } K_CLOSEADAPTER;
typedef NTSTATUS (APIENTRY *PFN_ENUMADAPTERS2)(K_ENUMADAPTERS2 *);
typedef NTSTATUS (APIENTRY *PFN_CLOSEADAPTER)(const K_CLOSEADAPTER *);

static PFN_ENUMADAPTERS2 pEnumAdapters2;
static PFN_CLOSEADAPTER pCloseAdapter;

static NTSTATUS Enum(K_ENUMADAPTERS2 *Desc, ULONG Count, K_ADAPTERINFO *Array)
{
    Desc->NumAdapters = Count;
    Desc->pAdapters = Array;
    return pEnumAdapters2(Desc);
}

static void CloseAll(K_ADAPTERINFO *Array, ULONG Count)
{
    ULONG i;
    for (i = 0; i < Count; i++)
    {
        K_CLOSEADAPTER Close;
        NTSTATUS Status;

        Close.hAdapter = Array[i].hAdapter;
        Status = pCloseAdapter(&Close);
        ok(Status == STATUS_SUCCESS, "Close adapter %lu: got 0x%lx\n", i, Status);
    }
}

START_TEST(D3DKMTEnumAdapters2)
{
    HMODULE hMod = LoadLibraryW(L"gdi32.dll");
    K_ADAPTERINFO Array[16], Query[16];
    K_ENUMADAPTERS2 Desc;
    NTSTATUS Status;
    ULONG Count, i;

    pEnumAdapters2 = (PFN_ENUMADAPTERS2)GetProcAddress(hMod, "D3DKMTEnumAdapters2");
    pCloseAdapter = (PFN_CLOSEADAPTER)GetProcAddress(hMod, "D3DKMTCloseAdapter");
    if (!pEnumAdapters2 || !pCloseAdapter)
    {
        /* ReactOS NT 5.x builds export them from gdi32_vista */
        hMod = LoadLibraryW(L"gdi32_vista.dll");
        if (hMod)
        {
            pEnumAdapters2 = (PFN_ENUMADAPTERS2)GetProcAddress(hMod, "D3DKMTEnumAdapters2");
            pCloseAdapter = (PFN_CLOSEADAPTER)GetProcAddress(hMod, "D3DKMTCloseAdapter");
        }
    }
    if (!pEnumAdapters2 || !pCloseAdapter)
    {
        skip("D3DKMTEnumAdapters2 is not available\n");
        return;
    }

    /* Null structure */
    Status = pEnumAdapters2(NULL);
    ok(Status == STATUS_INVALID_PARAMETER, "NULL structure: got 0x%lx\n", Status);

    /* No array: success, and the count is an upper bound for a second call */
    memset(Array, 0xCC, sizeof(Array));
    Status = Enum(&Desc, 0, NULL);
    ok(Status == STATUS_SUCCESS, "Count query: got 0x%lx\n", Status);
    ok(Desc.NumAdapters >= 1 && Desc.NumAdapters != 0xCCCCCCCC, "Count query: NumAdapters %lu\n", Desc.NumAdapters);
    Count = Desc.NumAdapters;
    Status = Enum(&Desc, 1, NULL);
    ok(Status == STATUS_SUCCESS, "Count query with input 1: got 0x%lx\n", Status);
    ok(Desc.NumAdapters == Count, "Count query with input 1: NumAdapters %lu, was %lu\n", Desc.NumAdapters, Count);
    if (Count > 16)
        Count = 16;

    /* Buffer big enough */
    memset(Array, 0xCC, sizeof(Array));
    Status = Enum(&Desc, 16, Array);
    ok(Status == STATUS_SUCCESS, "Buffer of 16: got 0x%lx\n", Status);
    Count = Desc.NumAdapters;
    ok(Count >= 1 && Count <= 16, "Buffer of 16: NumAdapters %lu\n", Count);
    if (Status != STATUS_SUCCESS || Count < 1 || Count > 16)
        return;
    for (i = 0; i < Count; i++)
    {
        ok(Array[i].hAdapter != 0 && Array[i].hAdapter != 0xCCCCCCCC, "Adapter %lu: handle 0x%x\n", i, Array[i].hAdapter);
        ok(Array[i].NumOfSources <= 16, "Adapter %lu: sources %lu\n", i, Array[i].NumOfSources);
        ok(Array[i].bPrecisePresentRegionsPreferred == 0 || Array[i].bPrecisePresentRegionsPreferred == 1,
           "Adapter %lu: flag %d\n", i, Array[i].bPrecisePresentRegionsPreferred);
    }
    CloseAll(Array, Count);

    /* Exactly the count, and a huge count */
    memset(Array, 0xCC, sizeof(Array));
    Status = Enum(&Desc, Count, Array);
    ok(Status == STATUS_SUCCESS, "Buffer of exact size: got 0x%lx\n", Status);
    ok(Desc.NumAdapters == Count, "Buffer of exact size: NumAdapters %lu, was %lu\n", Desc.NumAdapters, Count);
    if (Status == STATUS_SUCCESS)
        CloseAll(Array, Count);
    Status = Enum(&Desc, 0xFFFFFFFF, Array);
    ok(Status == STATUS_SUCCESS, "Huge count: got 0x%lx\n", Status);
    ok(Desc.NumAdapters == Count, "Huge count: NumAdapters %lu, was %lu\n", Desc.NumAdapters, Count);
    if (Status == STATUS_SUCCESS)
        CloseAll(Array, Count);

    /* Buffer too small: NumAdapters is left alone, nothing is opened */
    memset(Query, 0xCC, sizeof(Query));
    Status = Enum(&Desc, 0, Query);
    ok(Status == STATUS_BUFFER_TOO_SMALL, "Buffer of 0: got 0x%lx\n", Status);
    ok(Desc.NumAdapters == 0, "Buffer of 0: NumAdapters %lu\n", Desc.NumAdapters);
    ok(Query[0].hAdapter == 0xCCCCCCCC, "Buffer of 0: array was written\n");
    if (Count > 1)
    {
        Status = Enum(&Desc, Count - 1, Query);
        ok(Status == STATUS_BUFFER_TOO_SMALL, "Buffer of count-1: got 0x%lx\n", Status);
        ok(Desc.NumAdapters == Count - 1, "Buffer of count-1: NumAdapters %lu\n", Desc.NumAdapters);
        ok(Query[0].hAdapter == 0xCCCCCCCC, "Buffer of count-1: array was written\n");
    }

    /* Unusable buffers: invalid parameter, NumAdapters already holds the count */
    Status = Enum(&Desc, 4, (K_ADAPTERINFO *)(ULONG_PTR)0x10);
    ok(Status == STATUS_INVALID_PARAMETER, "Bad array pointer: got 0x%lx\n", Status);
    ok(Desc.NumAdapters == Count, "Bad array pointer: NumAdapters %lu, was %lu\n", Desc.NumAdapters, Count);
#ifdef _WIN64
    Status = Enum(&Desc, 4, (K_ADAPTERINFO *)(ULONG_PTR)0xFFFF800000000000ULL);
#else
    Status = Enum(&Desc, 4, (K_ADAPTERINFO *)(ULONG_PTR)0xFFFF0000);
#endif
    ok(Status == STATUS_INVALID_PARAMETER, "Kernel array pointer: got 0x%lx\n", Status);

    /* Nothing is left open: the next enumeration still has room for all of them */
    memset(Array, 0xCC, sizeof(Array));
    Status = Enum(&Desc, 16, Array);
    ok(Status == STATUS_SUCCESS && Desc.NumAdapters == Count, "After failures: 0x%lx, %lu\n", Status, Desc.NumAdapters);
    if (Status == STATUS_SUCCESS)
        CloseAll(Array, Desc.NumAdapters);
}
