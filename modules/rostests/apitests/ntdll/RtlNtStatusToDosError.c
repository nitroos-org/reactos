/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for RtlNtStatusToDosError of the statuses a failed storage transfer produces
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* The values were measured on Windows 10 22H2 (2026-11-10, ntdll!RtlNtStatusToDosError). */
static const struct
{
    NTSTATUS Status;
    ULONG Error;
} Cases[] =
{
    { (NTSTATUS)0xC00000E9, ERROR_IO_DEVICE },          /* STATUS_UNEXPECTED_IO_ERROR */
    { (NTSTATUS)0xC0000185, ERROR_IO_DEVICE },          /* STATUS_IO_DEVICE_ERROR */
    { (NTSTATUS)0xC000009C, ERROR_CRC },                /* STATUS_DEVICE_DATA_ERROR */
    { (NTSTATUS)0xC000009D, ERROR_DEVICE_NOT_CONNECTED },
    { (NTSTATUS)0xC0000032, ERROR_DISK_CORRUPT },       /* STATUS_DISK_CORRUPT_ERROR */
    { (NTSTATUS)0xC0000102, ERROR_FILE_CORRUPT },       /* STATUS_FILE_CORRUPT_ERROR */
    { (NTSTATUS)0xC000003E, ERROR_CRC },                /* STATUS_DATA_ERROR */
    { (NTSTATUS)0xC000003F, ERROR_CRC },                /* STATUS_CRC_ERROR */
    { (NTSTATUS)0xC00000A2, ERROR_WRITE_PROTECT },      /* STATUS_MEDIA_WRITE_PROTECTED */
    { (NTSTATUS)0xC00000A3, ERROR_NOT_READY },          /* STATUS_DEVICE_NOT_READY */
    { (NTSTATUS)0xC000016A, ERROR_DISK_OPERATION_FAILED },
    { (NTSTATUS)0xC000026E, ERROR_NOT_READY },          /* STATUS_VOLUME_DISMOUNTED */
    { (NTSTATUS)0xC000007F, ERROR_DISK_FULL },
    { (NTSTATUS)0xC00000B5, ERROR_SEM_TIMEOUT },        /* STATUS_IO_TIMEOUT */
    { (NTSTATUS)0xC0000098, ERROR_FILE_INVALID },
};

/* Statuses whose Win32 error has the same name (STATUS_x -> ERROR_x); the pairs are the ones of the strict mode of
 * winetests/ntdll/error.c, which carries them for Windows. These rows are NOT measured here: verify on the Windows
 * reference with RtlNtStatusToDosError(<status>) for each row. One row per range of the table; the whole set is
 * checked by "ntdll_winetest error strict". */
static const struct
{
    NTSTATUS Status;
    ULONG Error;
} SameName[] =
{
    { (NTSTATUS)0x00000104, ERROR_REPARSE },                    /* STATUS_REPARSE */
    { (NTSTATUS)0x00000110, ERROR_PAGE_FAULT_TRANSITION },      /* STATUS_PAGE_FAULT_TRANSITION */
    { (NTSTATUS)0x40000004, ERROR_RXACT_STATE_CREATED },        /* STATUS_RXACT_STATE_CREATED */
    { (NTSTATUS)0x80000026, ERROR_LONGJUMP },                   /* STATUS_LONGJUMP */
    { (NTSTATUS)0xC000000C, ERROR_TIMER_NOT_CANCELED },         /* STATUS_TIMER_NOT_CANCELED */
    { (NTSTATUS)0xC0000129, ERROR_TOO_MANY_THREADS },           /* STATUS_TOO_MANY_THREADS */
    { (NTSTATUS)0xC000025A, ERROR_PWD_TOO_SHORT },              /* STATUS_PWD_TOO_SHORT */
    { (NTSTATUS)0xC00002B3, ERROR_CANT_ENABLE_DENY_ONLY },      /* STATUS_CANT_ENABLE_DENY_ONLY */
    { (NTSTATUS)0xC00002B9, ERROR_NOINTERFACE },                /* STATUS_NOINTERFACE */
    { (NTSTATUS)0xC000036E, ERROR_SYSTEM_HIVE_TOO_LARGE },      /* STATUS_SYSTEM_HIVE_TOO_LARGE */
    { (NTSTATUS)0xC00A0032, ERROR_RDP_PROTOCOL_ERROR },         /* STATUS_RDP_PROTOCOL_ERROR */
    { (NTSTATUS)0xC0130011, ERROR_CLUSTER_NO_NET_ADAPTERS },    /* STATUS_CLUSTER_NO_NET_ADAPTERS */
};

START_TEST(RtlNtStatusToDosError)
{
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(SameName); i++)
    {
        ULONG Error = RtlNtStatusToDosError(SameName[i].Status);
        ok(Error == SameName[i].Error, "RtlNtStatusToDosError(0x%08lx) = %lu, expected %lu\n",
           SameName[i].Status, Error, SameName[i].Error);
    }

    for (i = 0; i < RTL_NUMBER_OF(Cases); i++)
    {
        ULONG Error = RtlNtStatusToDosError(Cases[i].Status);
        ok(Error == Cases[i].Error, "RtlNtStatusToDosError(0x%08lx) = %lu, expected %lu\n",
           Cases[i].Status, Error, Cases[i].Error);
    }
}
