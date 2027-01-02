/* SPDX-License-Identifier: MIT */
/*
 * PROJECT:     ReactOS Intel Graphics Mode-Setting Miniport Driver
 * PURPOSE:     Video port interface, frame buffer memory and mode list
 * COPYRIGHT:   Copyright (c) 2008-2012, 2020 Intel Corporation
 *              Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Origin: Linux 6.12.63, drivers/gpu/drm/i915: gem/i915_gem_stolen.c (size and
 * reserved end of the stolen memory), gt/intel_ggtt.c (size and entries of the
 * translation table). The rest is new.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 *
 * Sets the resolution of the monitor on a machine whose firmware offers only
 * small modes. There is no acceleration: the frame buffer display driver draws.
 *
 * The driver takes over the mode the firmware set (see hw.c) and always offers
 * it as well. If the firmware's state is not one it can handle, or another card
 * shows the firmware's picture, it refuses the device, and the display stays
 * with the driver of the firmware's frame buffer. In Safe Mode, and with a
 * monitor it cannot handle, it offers only the firmware's mode.
 *
 * The frame buffer is in the memory the firmware set aside for graphics
 * ("stolen" memory), which no one else uses. The processor reaches it through
 * the aperture (BAR 2), as the display does, by way of the global translation
 * table (GTT, second half of BAR 0).
 */

#include <ntdef.h>
#include <dderror.h>
#include <miniport.h>
#include <video.h>
#include <devioctl.h>
#include <section_attribs.h>

#include "intelgfx.h"

#define IGFX_PAGE           4096UL
#define IGFX_MB             (1024UL * 1024)
#define IGFX_MAX_APERTURE   (256 * IGFX_MB)     /* What is used of it */
#define IGFX_DUMP_COUNT     1024                /* Registers in a log value */

/* Win32k's value for the width of the mode the user has chosen */
#define VALUE_STORED_WIDTH  L"DefaultSettings.XResolution"

/* Values of the adapter's registry key. All are binary. */
#define VALUE_PENDING       L"ModeSetPending"       /* ULONG: PENDING_xxx */
#define VALUE_START         L"LastStart"            /* IGFX_START_LOG */
#define VALUE_MODE_SET      L"LastModeSet"          /* IGFX_MODE_SET_LOG */
#define VALUE_FIRMWARE      L"FirmwareRegisters"    /* Pairs of offset and value */
#define VALUE_REGISTERS     L"ModeSetRegisters"     /* The same, at the end of the last mode set */
#define VALUE_FAILURE       L"LastRestoreFailure"   /* Two ULONGs: IGFX_STATUS, failures in a row */
#define VALUE_RESTORE       L"LastRestore"          /* Three ULONGs: IGFX_STATUS of the firmware's mode, of its check, mHz */
#define VALUE_RESTORED      L"RestoredRegisters"    /* The registers after it */
#define VALUE_EDID          L"Edid"

/*
 * What is known of the last mode set. After one that did not end, the next
 * start offers only the firmware's mode, and the ones after it all modes again.
 * Those do not choose one themselves: only the user's mode is set, and that
 * clears the value when it ends. After a second one that did not end only the
 * firmware's mode is left, until the value is deleted.
 */
#define PENDING_NONE        0
#define PENDING_FIRST       1   /* A mode set began */
#define PENDING_RETRY       2   /* It did not end, and a start with the firmware's mode followed */
#define PENDING_SECOND      3   /* After that a mode set began again */

/* Failures in a row of a mode that worked before, until the display driver is told that it is set */
#define IGFX_MAX_FAILURES   3

typedef struct _IGFX_START_LOG
{
    ULONG Status;           /* IGFX_STATUS: why the device was refused */
    ULONG EdidStatus;       /* IGFX_STATUS: why only the firmware's mode is offered */
    ULONG DeviceId, PchId;
    ULONG Pipe, Port, Pll, CdClock;
    ULONG StolenBase, StolenSize, StolenReserved;
    ULONG FirmwareLow, FirmwareHigh;    /* Physical range of the firmware's frame buffer */
    ULONG Surface, Memory, MemorySize;  /* Our frame buffer: aperture offset, physical address, bytes */
    ULONG ModeCount;
    ULONG LoaderLow, LoaderHigh;        /* Physical address of the boot loader's video memory, 0 if there is none */
} IGFX_START_LOG;

typedef struct _IGFX_MODE_SET_LOG
{
    ULONG Status;           /* IGFX_STATUS */
    ULONG RestoreStatus;    /* IGFX_STATUS of going back to the firmware's mode */
    ULONG Width, Height, Clock;
    ULONG ExpectedMilliHz, MeasuredMilliHz;
} IGFX_MODE_SET_LOG;

typedef struct _IGFX_DEVICE_EXTENSION
{
    IGFX_HW Hw;
    IGFX_START_LOG Start;
    IGFX_SINK Sink;                     /* Its modes are those that fit in memory */
    BOOLEAN Ready;
    BOOLEAN LeftOut;                    /* This start goes without our modes, the next one can have them */
    ULONG DefaultMode;                  /* The mode to use when none is stored, Sink.ModeCount is the firmware's mode */
    ULONG CurrentMode;                  /* Index, Sink.ModeCount is the firmware's mode; ~0 if unknown */
    ULONG ReportedMode;                 /* The one the display driver was told is set */
    ULONG WorkedModes;                  /* Bit mask of indexes */
    ULONG FailedMode, Failures;         /* The last one that failed, how often in a row */

    PHYSICAL_ADDRESS Registers;         /* BAR 0 */
    PHYSICAL_ADDRESS Aperture;          /* BAR 2 */
    ULONG ApertureSize;
    volatile ULONGLONG *Gtt;            /* One entry for each page of the aperture */

    ULONG FirmwareWidth, FirmwareHeight, FirmwareStride, FirmwareSurface;

    ULONGLONG *SavedEntries;            /* What the translation table had where our frame buffer is */
    ULONG SavedFirst, SavedCount;

    PVOID FrameBuffer;                  /* Kernel mapping of our frame buffer */
    PULONG Dump;                        /* IGFX_DUMP_COUNT pairs */
    ULONG EdidLength;
    UCHAR Edid[IGFX_EDID_MAX];
} IGFX_DEVICE_EXTENSION, *PIGFX_DEVICE_EXTENSION;

/* pch.c */
USHORT
NTAPI
IgfxReadPchId(VOID);

/* system.c */
BOOLEAN
NTAPI
IgfxIsSafeMode(VOID);

BOOLEAN
NTAPI
IgfxFindVideoMemory(
    _In_reads_bytes_opt_(Length) const VOID *Data,
    _In_ ULONG Length,
    _Out_ PULONGLONG Address);

/* PLATFORM FUNCTIONS *********************************************************/

ULONG
IgfxRead(
    _In_ PIGFX_HW Hw,
    _In_ ULONG Offset)
{
    if (Offset >= IGFX_MMIO_SIZE || (Offset & 3))
        return 0;
    return VideoPortReadRegisterUlong((PULONG)(Hw->Mmio + Offset));
}

VOID
IgfxWrite(
    _In_ PIGFX_HW Hw,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    if (Offset >= IGFX_MMIO_SIZE || (Offset & 3))
        return;
    VideoPortWriteRegisterUlong((PULONG)(Hw->Mmio + Offset), Value);
}

VOID
IgfxStall(
    _In_ PIGFX_HW Hw,
    _In_ ULONG Microseconds)
{
    ULONG Step;

    UNREFERENCED_PARAMETER(Hw);

    for (; Microseconds != 0; Microseconds -= Step)
    {
        Step = (Microseconds > 50) ? 50 : Microseconds;
        VideoPortStallExecution(Step);
    }
}

ULONGLONG
IgfxMicroseconds(
    _In_ PIGFX_HW Hw)
{
    LONGLONG Frequency = 0, Counter;

    Counter = VideoPortQueryPerformanceCounter(Hw->Context, &Frequency);
    if (Frequency <= 0)
        return 0;
    return (ULONGLONG)(Counter / Frequency) * 1000000 + (ULONGLONG)(Counter % Frequency) * 1000000 / Frequency;
}

/* REGISTRY *******************************************************************/

CODE_SEG("PAGE")
static VP_STATUS
NTAPI
IgfxUlongCallback(
    _In_ PVOID HwDeviceExtension,
    _In_ PVOID Context,
    _Inout_ PWSTR ValueName,
    _Inout_ PVOID ValueData,
    _In_ ULONG ValueLength)
{
    UNREFERENCED_PARAMETER(HwDeviceExtension);
    UNREFERENCED_PARAMETER(ValueName);

    if (ValueData && ValueLength >= sizeof(ULONG))
        *(PULONG)Context = *(ULONG UNALIGNED *)ValueData;
    return NO_ERROR;
}

CODE_SEG("PAGE")
static ULONG
IgfxReadModeSetPending(
    _In_ PIGFX_DEVICE_EXTENSION DeviceExtension)
{
    ULONG Pending = PENDING_NONE;

    VideoPortGetRegistryParameters(DeviceExtension, VALUE_PENDING, FALSE, IgfxUlongCallback, &Pending);
    return Pending;
}

CODE_SEG("PAGE")
static VP_STATUS
NTAPI
IgfxModeSetCallback(
    _In_ PVOID HwDeviceExtension,
    _In_ PVOID Context,
    _Inout_ PWSTR ValueName,
    _Inout_ PVOID ValueData,
    _In_ ULONG ValueLength)
{
    UNREFERENCED_PARAMETER(HwDeviceExtension);
    UNREFERENCED_PARAMETER(ValueName);

    if (ValueData && ValueLength >= sizeof(IGFX_MODE_SET_LOG))
        VideoPortMoveMemory(Context, ValueData, sizeof(IGFX_MODE_SET_LOG));
    return NO_ERROR;
}

/* Whether the user has chosen a mode. Win32k keeps it in the same key. */
CODE_SEG("PAGE")
static BOOLEAN
IgfxIsModeStored(
    _In_ PIGFX_DEVICE_EXTENSION DeviceExtension)
{
    ULONG Width = 0;

    VideoPortGetRegistryParameters(DeviceExtension, VALUE_STORED_WIDTH, FALSE, IgfxUlongCallback, &Width);
    return Width != 0;
}

/* Whether the last mode set was one of this mode and did not work. One that did not begin says nothing of the mode. */
CODE_SEG("PAGE")
static BOOLEAN
IgfxModeFailedLast(
    _In_ PIGFX_DEVICE_EXTENSION DeviceExtension,
    _In_ const IGFX_MODE *Mode)
{
    IGFX_MODE_SET_LOG Log;

    VideoPortZeroMemory(&Log, sizeof(Log));
    VideoPortGetRegistryParameters(DeviceExtension, VALUE_MODE_SET, FALSE, IgfxModeSetCallback, &Log);
    return Log.Status != IgfxOk && Log.Status != IgfxGuardNotWritten && Log.Width == Mode->HDisplay &&
           Log.Height == Mode->VDisplay && Log.Clock == Mode->Clock;
}

/* The value must be on the disk before the first register is written: after a hang nothing else is */
CODE_SEG("PAGE")
static BOOLEAN
IgfxSetModeSetPending(
    _In_ PIGFX_DEVICE_EXTENSION DeviceExtension,
    _In_ ULONG Pending)
{
    return VideoPortSetRegistryParameters(DeviceExtension, VALUE_PENDING, &Pending, sizeof(Pending)) == NO_ERROR &&
           VideoPortFlushRegistry(DeviceExtension) == NO_ERROR;
}

/* MEMORY *********************************************************************/

CODE_SEG("PAGE")
static ULONG
IgfxReadConfig(
    _In_ PIGFX_DEVICE_EXTENSION DeviceExtension,
    _In_ ULONG Offset)
{
    ULONG Value = 0;

    if (VideoPortGetBusData(DeviceExtension, PCIConfiguration, 0, &Value, Offset, sizeof(Value)) != sizeof(Value))
        return 0;
    return Value;
}

/* Finds the range of a memory BAR among the resources of the device */
CODE_SEG("PAGE")
static BOOLEAN
IgfxFindBar(
    _In_ PIGFX_DEVICE_EXTENSION DeviceExtension,
    _In_ ULONG ConfigOffset,
    _In_reads_(Count) PVIDEO_ACCESS_RANGE Ranges,
    _In_ ULONG Count,
    _Out_ PPHYSICAL_ADDRESS Address,
    _Out_ PULONG Length)
{
    ULONG Low = IgfxReadConfig(DeviceExtension, ConfigOffset), i;

    /* Both are 64-bit memory BARs */
    if ((Low & 7) != 4)
        return FALSE;
    Address->LowPart = Low & ~0xFUL;
    Address->HighPart = IgfxReadConfig(DeviceExtension, ConfigOffset + 4);
    if (Address->QuadPart == 0)
        return FALSE;

    for (i = 0; i < Count; i++)
    {
        if (!Ranges[i].RangeInIoSpace && Ranges[i].RangeLength != 0 &&
            Ranges[i].RangeStart.QuadPart == Address->QuadPart)
        {
            *Length = Ranges[i].RangeLength;
            return TRUE;
        }
    }
    return FALSE;
}

/* Maps the registers and the used part of the translation table */
CODE_SEG("PAGE")
static VP_STATUS
IgfxMapDevice(
    _Inout_ PIGFX_DEVICE_EXTENSION DeviceExtension)
{
    VIDEO_ACCESS_RANGE Ranges[8];
    PHYSICAL_ADDRESS Address;
    ULONG Length, TableSize;
    VP_STATUS Status;

    VideoPortZeroMemory(Ranges, sizeof(Ranges));
    Status = VideoPortGetAccessRanges(DeviceExtension, 0, NULL, RTL_NUMBER_OF(Ranges), Ranges, NULL, NULL, NULL);
    if (Status != NO_ERROR)
        return Status;

    if (!IgfxFindBar(DeviceExtension, 0x10, Ranges, RTL_NUMBER_OF(Ranges), &DeviceExtension->Registers, &Length) ||
        Length < IGFX_BAR0_SIZE ||
        !IgfxFindBar(DeviceExtension, 0x18, Ranges, RTL_NUMBER_OF(Ranges), &DeviceExtension->Aperture,
                     &DeviceExtension->ApertureSize))
    {
        return ERROR_DEV_NOT_EXIST;
    }

    /* Use no more of the aperture than the table has entries for */
    if (DeviceExtension->ApertureSize > IGFX_MAX_APERTURE)
        DeviceExtension->ApertureSize = IGFX_MAX_APERTURE;
    Length = GMCH_GGMS(IgfxReadConfig(DeviceExtension, PCI_GMCH_CTRL));
    if (Length == 0)
        return ERROR_DEV_NOT_EXIST;
    TableSize = IGFX_MB << Length;
    if (DeviceExtension->ApertureSize / IGFX_PAGE > TableSize / sizeof(ULONGLONG))
        DeviceExtension->ApertureSize = TableSize / sizeof(ULONGLONG) * IGFX_PAGE;
    TableSize = DeviceExtension->ApertureSize / IGFX_PAGE * sizeof(ULONGLONG);

    DeviceExtension->Hw.Context = DeviceExtension;
    DeviceExtension->Hw.Mmio = VideoPortGetDeviceBase(DeviceExtension, DeviceExtension->Registers, IGFX_MMIO_SIZE,
                                                      VIDEO_MEMORY_SPACE_MEMORY);
    Address.QuadPart = DeviceExtension->Registers.QuadPart + IGFX_GTT_OFFSET;
    DeviceExtension->Gtt = VideoPortGetDeviceBase(DeviceExtension, Address, TableSize, VIDEO_MEMORY_SPACE_MEMORY);
    if (!DeviceExtension->Hw.Mmio || !DeviceExtension->Gtt)
        return ERROR_NOT_ENOUGH_MEMORY;
    return NO_ERROR;
}

/* One display controller of the hardware description. NO_ERROR ends the search. */
CODE_SEG("PAGE")
static VP_STATUS
NTAPI
IgfxControllerCallback(
    _In_ PVOID HwDeviceExtension,
    _In_ PVOID Context,
    _In_ VIDEO_DEVICE_DATA_TYPE DeviceDataType,
    _In_ PVOID Identifier,
    _In_ ULONG IdentifierLength,
    _In_ PVOID ConfigurationData,
    _In_ ULONG ConfigurationDataLength,
    _In_ PVOID ComponentInformation,
    _In_ ULONG ComponentInformationLength)
{
    UNREFERENCED_PARAMETER(HwDeviceExtension);
    UNREFERENCED_PARAMETER(DeviceDataType);
    UNREFERENCED_PARAMETER(Identifier);
    UNREFERENCED_PARAMETER(IdentifierLength);
    UNREFERENCED_PARAMETER(ComponentInformation);
    UNREFERENCED_PARAMETER(ComponentInformationLength);

    return IgfxFindVideoMemory(ConfigurationData, ConfigurationDataLength, Context) ? NO_ERROR : ERROR_DEV_NOT_EXIST;
}

/*
 * Does the boot loader's picture come from this device? If not, another card
 * is the one the firmware uses, and the display must stay there.
 */
CODE_SEG("PAGE")
static BOOLEAN
IgfxIsBootDisplay(
    _Inout_ PIGFX_DEVICE_EXTENSION DeviceExtension)
{
    ULONGLONG Memory = 0, Start = DeviceExtension->Aperture.QuadPart;

    if (VideoPortGetDeviceData(DeviceExtension, VpControllerData, IgfxControllerCallback, &Memory) != NO_ERROR)
        Memory = 0;
    DeviceExtension->Start.LoaderLow = (ULONG)Memory;
    DeviceExtension->Start.LoaderHigh = (ULONG)(Memory >> 32);
    return Memory >= Start && Memory - Start < DeviceExtension->ApertureSize;
}

/* Describes the firmware's frame buffer from the registers of its plane. Fails if it is not where it must be. */
CODE_SEG("PAGE")
static BOOLEAN
IgfxReadFirmwareFrameBuffer(
    _Inout_ PIGFX_DEVICE_EXTENSION DeviceExtension)
{
    const IGFX_STATE *State = &DeviceExtension->Hw.Firmware;
    ULONG First, Count, i, Low = ~0UL, High = 0;
    ULONGLONG Size, Entry;

    DeviceExtension->FirmwareWidth = (State->PlaneSize & 0x1FFF) + 1;
    DeviceExtension->FirmwareHeight = ((State->PlaneSize >> 16) & 0xFFF) + 1;
    DeviceExtension->FirmwareStride = (State->PlaneStride & PLANE_STRIDE_MASK) * 64;
    DeviceExtension->FirmwareSurface = State->PlaneSurf & PLANE_SURF_ADDR_MASK;

    Size = (ULONGLONG)DeviceExtension->FirmwareStride * DeviceExtension->FirmwareHeight;
    if (DeviceExtension->FirmwareWidth < 640 || DeviceExtension->FirmwareHeight < 480 ||
        DeviceExtension->FirmwareStride < DeviceExtension->FirmwareWidth * 4 ||
        DeviceExtension->FirmwareSurface + Size > DeviceExtension->ApertureSize)
    {
        return FALSE;
    }

    /* The physical pages it has, so that ours are others */
    First = DeviceExtension->FirmwareSurface / IGFX_PAGE;
    Count = (ULONG)((Size + IGFX_PAGE - 1) / IGFX_PAGE);
    for (i = 0; i < Count; i++)
    {
        Entry = DeviceExtension->Gtt[First + i];
        if (!(Entry & GTT_PAGE_PRESENT) || (Entry >> 32) != 0)
            return FALSE;
        Entry &= ~(ULONGLONG)(IGFX_PAGE - 1);
        if ((ULONG)Entry < Low)
            Low = (ULONG)Entry;
        if ((ULONG)Entry + (IGFX_PAGE - 1) > High)
            High = (ULONG)Entry + (IGFX_PAGE - 1);
    }
    DeviceExtension->Start.FirmwareLow = Low;
    DeviceExtension->Start.FirmwareHigh = High;
    return TRUE;
}

/* Finds the largest free piece of the stolen memory. Addresses are below 4 GB. */
CODE_SEG("PAGE")
static VOID
IgfxFindStolenMemory(
    _Inout_ PIGFX_DEVICE_EXTENSION DeviceExtension,
    _Out_ PULONG Memory,
    _Out_ PULONG Size)
{
    IGFX_START_LOG *Start = &DeviceExtension->Start;
    ULONG Gms = GMCH_GMS(IgfxReadConfig(DeviceExtension, PCI_GMCH_CTRL)), Reserved;
    ULONGLONG Low, High, Before, After;

    *Memory = *Size = 0;

    /* Units of 32 MB, and of 4 MB from 0xF0 on. Others are not known to be used. */
    Start->StolenBase = IgfxReadConfig(DeviceExtension, PCI_BSM) & BSM_MASK;
    if (Gms <= 4)
        High = Gms * 32ULL * IGFX_MB;
    else if (Gms >= 0xF0 && Gms <= 0xFE)
        High = (Gms - 0xF0 + 1) * 4ULL * IGFX_MB;
    else
        High = 0;
    if (Start->StolenBase == 0 || High == 0 || Start->StolenBase + High > 0x100000000ULL)
        return;
    Start->StolenSize = (ULONG)High;
    High += Start->StolenBase;

    /* The hardware keeps the end for itself */
    Reserved = IgfxRead(&DeviceExtension->Hw, STOLEN_RESERVED);
    Start->StolenReserved = Reserved;
    if (Reserved & STOLEN_RESERVED_ENABLE)
    {
        Reserved &= STOLEN_RESERVED_ADDR_MASK;
        if (Reserved < Start->StolenBase || Reserved > High)
            return;
        High = Reserved;
    }

    /* The first page is not for the display on this generation */
    Low = (ULONGLONG)Start->StolenBase + IGFX_PAGE;
    if (Low >= High)
        return;

    if (Start->FirmwareHigh >= Low && Start->FirmwareLow < High)
    {
        Before = (Start->FirmwareLow > Low) ? Start->FirmwareLow - Low : 0;
        After = (Start->FirmwareHigh + 1ULL < High) ? High - (Start->FirmwareHigh + 1ULL) : 0;
        if (Before >= After)
            High = Low + Before;
        else
            Low = High - After;
        if (Low >= High)
            return;
    }
    *Memory = (ULONG)Low;
    *Size = (ULONG)(High - Low);
}

/* Is the firmware's pointer in this range of the aperture or of the memory? It must be whole when its mode comes back. */
CODE_SEG("PAGE")
static BOOLEAN
IgfxPointerInRange(
    _In_ PIGFX_DEVICE_EXTENSION DeviceExtension,
    _In_ ULONG Surface,
    _In_ ULONG SurfaceSize,
    _In_ ULONG Memory,
    _In_ ULONG MemorySize)
{
    const IGFX_STATE *State = &DeviceExtension->Hw.Firmware;
    ULONG First = State->CurBase / IGFX_PAGE, Count = CURSOR_MAX_BYTES / IGFX_PAGE, i;
    ULONGLONG Entry;

    if (!(State->CurCntr & CURCNTR_MODE_MASK))
        return FALSE;
    if (First + Count > DeviceExtension->ApertureSize / IGFX_PAGE)
        return TRUE;
    if (First < (Surface + SurfaceSize) / IGFX_PAGE && First + Count > Surface / IGFX_PAGE)
        return TRUE;

    for (i = 0; i < Count; i++)
    {
        Entry = DeviceExtension->Gtt[First + i];
        if (!(Entry & GTT_PAGE_PRESENT))
            continue;
        Entry &= ~(ULONGLONG)(IGFX_PAGE - 1);
        if (Entry + IGFX_PAGE > Memory && Entry < (ULONGLONG)Memory + MemorySize)
            return TRUE;
    }
    return FALSE;
}

CODE_SEG("PAGE")
static VOID
IgfxFlushTranslations(
    _In_ PIGFX_DEVICE_EXTENSION DeviceExtension)
{
    IgfxWrite(&DeviceExtension->Hw, GFX_FLSH_CNTL, GFX_FLSH_CNTL_EN);
    (void)IgfxRead(&DeviceExtension->Hw, GFX_FLSH_CNTL);
}

/* Puts the entries back that were there before our frame buffer */
CODE_SEG("PAGE")
static VOID
IgfxRestoreEntries(
    _Inout_ PIGFX_DEVICE_EXTENSION DeviceExtension)
{
    ULONG i;

    if (!DeviceExtension->SavedEntries)
        return;
    for (i = 0; i < DeviceExtension->SavedCount; i++)
        DeviceExtension->Gtt[DeviceExtension->SavedFirst + i] = DeviceExtension->SavedEntries[i];
    IgfxFlushTranslations(DeviceExtension);
    VideoPortFreePool(DeviceExtension, DeviceExtension->SavedEntries);
    DeviceExtension->SavedEntries = NULL;
}

/* Maps our frame buffer in the translation table, outside the firmware's, and for the processor */
CODE_SEG("PAGE")
static IGFX_STATUS
IgfxMapFrameBuffer(
    _Inout_ PIGFX_DEVICE_EXTENSION DeviceExtension,
    _In_ ULONG Memory,
    _In_ ULONG Size)
{
    ULONG Pages = (Size + IGFX_PAGE - 1) / IGFX_PAGE, Total = (Pages + IGFX_FRAMEBUFFER_GUARD) * IGFX_PAGE;
    ULONG FirmwareEnd, Surface, i, MemSpace, Length;
    PHYSICAL_ADDRESS Address;
    ULONGLONG Entry;
    PVOID Mapping = NULL;

    FirmwareEnd = DeviceExtension->FirmwareSurface +
                  DeviceExtension->FirmwareStride * DeviceExtension->FirmwareHeight +
                  IGFX_FRAMEBUFFER_GUARD * IGFX_PAGE;
    for (Surface = 64 * IGFX_MB; ; Surface += 32 * IGFX_MB)
    {
        if (Surface + Total > DeviceExtension->ApertureSize)
            return IgfxNoMemory;
        if (Surface >= FirmwareEnd || Surface + Total <= DeviceExtension->FirmwareSurface)
            break;
    }
    if (IgfxPointerInRange(DeviceExtension, Surface, Total, Memory, Pages * IGFX_PAGE))
        return IgfxMemoryInUse;

    DeviceExtension->SavedFirst = Surface / IGFX_PAGE;
    DeviceExtension->SavedCount = Pages + IGFX_FRAMEBUFFER_GUARD;
    DeviceExtension->SavedEntries = VideoPortAllocatePool(DeviceExtension, VpPagedPool,
                                                          DeviceExtension->SavedCount * sizeof(ULONGLONG), 'xfGI');
    if (!DeviceExtension->SavedEntries)
        return IgfxNoMemory;
    for (i = 0; i < DeviceExtension->SavedCount; i++)
        DeviceExtension->SavedEntries[i] = DeviceExtension->Gtt[DeviceExtension->SavedFirst + i];

    /* The pages behind the end repeat the last one: the plane reads ahead */
    for (i = 0; i < Pages + IGFX_FRAMEBUFFER_GUARD; i++)
    {
        Entry = (Memory + (ULONGLONG)((i < Pages) ? i : Pages - 1) * IGFX_PAGE) | GTT_PAGE_PRESENT;
        DeviceExtension->Gtt[Surface / IGFX_PAGE + i] = Entry;
    }
    for (i = 0; i < Pages + IGFX_FRAMEBUFFER_GUARD; i++)
    {
        Entry = (Memory + (ULONGLONG)((i < Pages) ? i : Pages - 1) * IGFX_PAGE) | GTT_PAGE_PRESENT;
        if (DeviceExtension->Gtt[Surface / IGFX_PAGE + i] != Entry)
        {
            IgfxRestoreEntries(DeviceExtension);
            return IgfxGttNotWritten;
        }
    }
    IgfxFlushTranslations(DeviceExtension);

    /* A mapping for the display driver of the same start and no more bytes shares this one */
    Address.QuadPart = DeviceExtension->Aperture.QuadPart + Surface;
    Length = Pages * IGFX_PAGE;
    MemSpace = VIDEO_MEMORY_SPACE_MEMORY | VIDEO_MEMORY_SPACE_P6CACHE;
    if (VideoPortMapMemory(DeviceExtension, Address, &Length, &MemSpace, &Mapping) != NO_ERROR || !Mapping)
    {
        IgfxRestoreEntries(DeviceExtension);
        return IgfxNoMemory;
    }

    DeviceExtension->FrameBuffer = Mapping;
    DeviceExtension->Start.Surface = Surface;
    DeviceExtension->Start.Memory = Memory;
    DeviceExtension->Start.MemorySize = Length;
    return IgfxOk;
}

/* MODES **********************************************************************/

/* Reads the monitor's modes and keeps those that can be shown. Without any, the firmware's mode is the only one. */
CODE_SEG("PAGE")
static IGFX_STATUS
IgfxBuildModeList(
    _Inout_ PIGFX_DEVICE_EXTENSION DeviceExtension)
{
    PIGFX_SINK Sink = &DeviceExtension->Sink;
    ULONG Memory, MemorySize, Size, Largest = 0, i, Count = 0, Pending;
    IGFX_STATUS Status;

    /* The device can be started again: nothing may be left of the list before, whatever ends this one */
    Sink->ModeCount = 0;
    DeviceExtension->DefaultMode = 0;

    /* Safe Mode must show a picture even when a stored mode does not */
    if (IgfxIsSafeMode())
    {
        Sink->ModeCount = 0;
        return IgfxSafeMode;
    }

    Status = IgfxReadEdid(&DeviceExtension->Hw, (USHORT)DeviceExtension->Start.PchId,
                          DeviceExtension->Edid, &DeviceExtension->EdidLength);
    if (Status != IgfxOk)
        return Status;
    VideoPortSetRegistryParameters(DeviceExtension, VALUE_EDID, DeviceExtension->Edid, DeviceExtension->EdidLength);

    if (!IgfxParseEdid(DeviceExtension->Edid, DeviceExtension->EdidLength, IGFX_MAX_CLOCK, Sink))
    {
        Sink->ModeCount = 0;
        return IgfxBadEdid;
    }
    /* Our modes would be DVI modes for this monitor, whatever the firmware's is */
    if (!Sink->Hdmi)
    {
        Sink->ModeCount = 0;
        return IgfxDviNotProven;
    }

    IgfxFindStolenMemory(DeviceExtension, &Memory, &MemorySize);
    for (i = 0; i < Sink->ModeCount; i++)
    {
        /* The firmware's mode is offered as it is, not a second one of its size */
        Size = IgfxModeStride(&Sink->Modes[i]) * Sink->Modes[i].VDisplay;
        if (Size > MemorySize ||
            (Sink->Modes[i].HDisplay == DeviceExtension->FirmwareWidth &&
             Sink->Modes[i].VDisplay == DeviceExtension->FirmwareHeight))
        {
            continue;
        }
        if (Size > Largest)
            Largest = Size;
        Sink->Modes[Count++] = Sink->Modes[i];
    }
    Sink->ModeCount = Count;
    if (Count == 0)
        return IgfxNoMemory;

    Pending = IgfxReadModeSetPending(DeviceExtension);
    if (Pending != PENDING_NONE && Pending != PENDING_RETRY)
    {
        VideoDebugPrint((Error, "IntelGfx: the last mode set did not end, offering only the firmware's mode\n"));
        Sink->ModeCount = 0;
        DeviceExtension->LeftOut = (Pending == PENDING_FIRST);
        return DeviceExtension->LeftOut ? IgfxLastModeSetUnfinished : IgfxModeSetsGivenUp;
    }

    /* Compression writes to an unknown range of the stolen memory, and is set up for the firmware's mode */
    if (IgfxRead(&DeviceExtension->Hw, DPFC_CONTROL) & DPFC_CTL_EN)
        Status = IgfxCompressionOn;
    else
        Status = IgfxMapFrameBuffer(DeviceExtension, Memory, Largest);
    if (Status != IgfxOk)
    {
        Sink->ModeCount = 0;
        return Status;
    }

    /*
     * The default matters only while no mode is stored. One that failed is not
     * tried again at every start, and after a mode set that did not end the
     * user has to choose.
     */
    DeviceExtension->DefaultMode = Sink->ModeCount;
    if (Pending == PENDING_NONE && !IgfxIsModeStored(DeviceExtension))
    {
        i = IgfxChooseDefaultMode(Sink, DeviceExtension->FirmwareWidth, DeviceExtension->FirmwareHeight);
        if (i < Sink->ModeCount && !IgfxModeFailedLast(DeviceExtension, &Sink->Modes[i]))
            DeviceExtension->DefaultMode = i;
    }
    return IgfxOk;
}

CODE_SEG("PAGE")
static VOID
IgfxFillModeInformation(
    _In_ PIGFX_DEVICE_EXTENSION DeviceExtension,
    _In_ ULONG Index,
    _Out_ PVIDEO_MODE_INFORMATION ModeInfo)
{
    const IGFX_MODE *Mode;

    VideoPortZeroMemory(ModeInfo, sizeof(*ModeInfo));
    ModeInfo->Length = sizeof(*ModeInfo);
    ModeInfo->ModeIndex = Index;
    if (Index < DeviceExtension->Sink.ModeCount)
    {
        Mode = &DeviceExtension->Sink.Modes[Index];
        ModeInfo->VisScreenWidth = Mode->HDisplay;
        ModeInfo->VisScreenHeight = Mode->VDisplay;
        ModeInfo->ScreenStride = IgfxModeStride(Mode);
        ModeInfo->Frequency = (IgfxModeMilliHz(Mode) + 500) / 1000;
    }
    else
    {
        ModeInfo->VisScreenWidth = DeviceExtension->FirmwareWidth;
        ModeInfo->VisScreenHeight = DeviceExtension->FirmwareHeight;
        ModeInfo->ScreenStride = DeviceExtension->FirmwareStride;
        ModeInfo->Frequency = 60;
    }
    ModeInfo->NumberOfPlanes = 1;
    ModeInfo->BitsPerPlane = 32;
    /* 96 DPI */
    ModeInfo->XMillimeter = ModeInfo->VisScreenWidth * 254 / 960;
    ModeInfo->YMillimeter = ModeInfo->VisScreenHeight * 254 / 960;
    ModeInfo->NumberRedBits = 8;
    ModeInfo->NumberGreenBits = 8;
    ModeInfo->NumberBlueBits = 8;
    ModeInfo->RedMask = 0x00FF0000;
    ModeInfo->GreenMask = 0x0000FF00;
    ModeInfo->BlueMask = 0x000000FF;
    /* The plane can have red and blue the other way round */
    if (Index >= DeviceExtension->Sink.ModeCount && (DeviceExtension->Hw.Firmware.PlaneCtl & PLANE_CTL_ORDER_RGBX))
    {
        ModeInfo->RedMask = 0x000000FF;
        ModeInfo->BlueMask = 0x00FF0000;
    }
    ModeInfo->AttributeFlags = VIDEO_MODE_GRAPHICS | VIDEO_MODE_COLOR | VIDEO_MODE_NO_OFF_SCREEN;
    ModeInfo->VideoMemoryBitmapWidth = ModeInfo->VisScreenWidth;
    ModeInfo->VideoMemoryBitmapHeight = ModeInfo->VisScreenHeight;
}

CODE_SEG("PAGE")
static IGFX_STATUS
IgfxGoToFirmwareMode(
    _Inout_ PIGFX_DEVICE_EXTENSION DeviceExtension)
{
    ULONG Log[3], Registers;
    IGFX_STATUS Status;

    Status = IgfxRestoreFirmware(&DeviceExtension->Hw);
    if (Status != IgfxOk)
        Status = IgfxRestoreFirmware(&DeviceExtension->Hw);
    DeviceExtension->CurrentMode = (Status == IgfxOk) ? DeviceExtension->Sink.ModeCount : ~0UL;

    /* The check is only for the log: there is no other mode to go to */
    Log[0] = Status;
    Log[1] = (Status == IgfxOk) ? IgfxCheckFirmware(&DeviceExtension->Hw) : IgfxNotRun;
    Log[2] = (Status == IgfxOk) ? DeviceExtension->Hw.MeasuredMilliHz : 0;
    Registers = IgfxDumpRegisters(&DeviceExtension->Hw, DeviceExtension->Dump, IGFX_DUMP_COUNT);
    VideoPortSetRegistryParameters(DeviceExtension, VALUE_RESTORE, Log, sizeof(Log));
    VideoPortSetRegistryParameters(DeviceExtension, VALUE_RESTORED, DeviceExtension->Dump,
                                   Registers * 2 * sizeof(ULONG));
    return Status;
}

/* The value for a mode set that begins, or for a screen that stays dark */
CODE_SEG("PAGE")
static ULONG
IgfxNextPending(
    _In_ ULONG Pending)
{
    return (Pending == PENDING_NONE || Pending == PENDING_FIRST) ? PENDING_FIRST : PENDING_SECOND;
}

/* Sets a mode of the list. When it does not run, the firmware's mode is set again. */
CODE_SEG("PAGE")
static IGFX_STATUS
IgfxSetListedMode(
    _Inout_ PIGFX_DEVICE_EXTENSION DeviceExtension,
    _In_ ULONG Index)
{
    const IGFX_MODE *Mode = &DeviceExtension->Sink.Modes[Index];
    PIGFX_HW Hw = &DeviceExtension->Hw;
    IGFX_MODE_SET_LOG Log;
    IGFX_STATE State;
    ULONG WasPending = IgfxReadModeSetPending(DeviceExtension);
    ULONG Registers;

    IgfxBuildState(Hw, Mode, &DeviceExtension->Sink, DeviceExtension->Start.Surface, &State);
    VideoPortZeroMemory(&Log, sizeof(Log));
    Log.RestoreStatus = IgfxNotRun;

    if (IgfxSetModeSetPending(DeviceExtension, IgfxNextPending(WasPending)))
    {
        DeviceExtension->CurrentMode = ~0UL;
        VideoPortZeroMemory(DeviceExtension->FrameBuffer, IgfxModeStride(Mode) * Mode->VDisplay);
        Log.Status = IgfxSetState(Hw, &State);
        Log.MeasuredMilliHz = Hw->MeasuredMilliHz;
        Registers = IgfxDumpRegisters(Hw, DeviceExtension->Dump, IGFX_DUMP_COUNT);
        VideoPortSetRegistryParameters(DeviceExtension, VALUE_REGISTERS, DeviceExtension->Dump,
                                       Registers * 2 * sizeof(ULONG));

        if (Log.Status == IgfxOk)
            DeviceExtension->CurrentMode = Index;
        else
            Log.RestoreStatus = IgfxGoToFirmwareMode(DeviceExtension);
    }
    else
    {
        /* Without it a hang would come again at every start. Nothing was changed. */
        Log.Status = IgfxGuardNotWritten;
    }

    Log.Width = Mode->HDisplay;
    Log.Height = Mode->VDisplay;
    Log.Clock = Mode->Clock;
    Log.ExpectedMilliHz = State.RefreshMilliHz;
    VideoPortSetRegistryParameters(DeviceExtension, VALUE_MODE_SET, &Log, sizeof(Log));

    /* Without a picture the next start must not try a mode again. When nothing was changed, what was known before holds. */
    if (Log.Status == IgfxGuardNotWritten)
        IgfxSetModeSetPending(DeviceExtension, WasPending);
    else if (Log.Status == IgfxOk || Log.RestoreStatus == IgfxOk)
        IgfxSetModeSetPending(DeviceExtension, PENDING_NONE);

    VideoDebugPrint((Warn, "IntelGfx: %lux%lu, %lu kHz: status %lu, %lu mHz measured, %lu expected, restore %lu\n",
                     Log.Width, Log.Height, Log.Clock, Log.Status, Log.MeasuredMilliHz, Log.ExpectedMilliHz,
                     Log.RestoreStatus));
    return Log.Status;
}

/*
 * The system sets the mode it had before when it goes back to a display, and
 * tries until that succeeds, for ever. So a mode that it can have had is
 * reported as set at some point, although the screen does not show it.
 */
CODE_SEG("PAGE")
static VP_STATUS
IgfxSetMode(
    _Inout_ PIGFX_DEVICE_EXTENSION DeviceExtension,
    _In_ ULONG Index)
{
    ULONG Failure[2];
    IGFX_STATUS Status = IgfxOk;

    if (Index > DeviceExtension->Sink.ModeCount)
        return ERROR_INVALID_PARAMETER;

    if (Index != DeviceExtension->CurrentMode)
    {
        if (Index == DeviceExtension->Sink.ModeCount)
            Status = IgfxGoToFirmwareMode(DeviceExtension);
        else
            Status = IgfxSetListedMode(DeviceExtension, Index);
    }

    if (Status == IgfxOk)
    {
        DeviceExtension->WorkedModes |= 1UL << Index;
        DeviceExtension->Failures = 0;
        DeviceExtension->ReportedMode = Index;
        return NO_ERROR;
    }

    if (Index != DeviceExtension->FailedMode)
        DeviceExtension->Failures = 0;
    DeviceExtension->FailedMode = Index;
    DeviceExtension->Failures++;

    if (Index == DeviceExtension->Sink.ModeCount)
    {
        VideoDebugPrint((Error, "IntelGfx: the firmware's mode does not come back, status %lu\n", (ULONG)Status));
        Failure[0] = Status;
        Failure[1] = DeviceExtension->Failures;
        VideoPortSetRegistryParameters(DeviceExtension, VALUE_FAILURE, Failure, sizeof(Failure));
        IgfxSetModeSetPending(DeviceExtension, IgfxNextPending(IgfxReadModeSetPending(DeviceExtension)));
    }
    else if (!(DeviceExtension->WorkedModes & (1UL << Index)) || DeviceExtension->Failures < IGFX_MAX_FAILURES)
    {
        return ERROR_INVALID_PARAMETER;
    }

    DeviceExtension->ReportedMode = Index;
    return NO_ERROR;
}

/* MINIPORT INTERFACE *********************************************************/

CODE_SEG("PAGE")
static IGFX_STATUS
IgfxStartDevice(
    _Inout_ PIGFX_DEVICE_EXTENSION DeviceExtension)
{
    static const ULONG Devices[] = { 0x3E928086 };  /* UHD Graphics 630, desktop */
    IGFX_START_LOG *Start = &DeviceExtension->Start;
    ULONG Registers, i;
    IGFX_STATUS Status;

    Start->EdidStatus = IgfxNotRun;
    Start->DeviceId = IgfxReadConfig(DeviceExtension, 0);

    /* The INF names the same devices. On another one the registers are not safe to read. */
    for (i = 0; i < RTL_NUMBER_OF(Devices) && Start->DeviceId != Devices[i]; i++)
        ;
    if (i == RTL_NUMBER_OF(Devices))
        return IgfxBadAdapter;
    if (IgfxMapDevice(DeviceExtension) != NO_ERROR)
        return IgfxBadAdapter;
    Start->PchId = IgfxReadPchId();

    DeviceExtension->Dump = VideoPortAllocatePool(DeviceExtension, VpPagedPool,
                                                  IGFX_DUMP_COUNT * 2 * sizeof(ULONG), 'xfGI');
    if (!DeviceExtension->Dump)
        return IgfxNoMemory;

    Status = IgfxReadFirmwareState(&DeviceExtension->Hw);
    Registers = IgfxDumpRegisters(&DeviceExtension->Hw, DeviceExtension->Dump, IGFX_DUMP_COUNT);
    VideoPortSetRegistryParameters(DeviceExtension, VALUE_FIRMWARE, DeviceExtension->Dump,
                                   Registers * 2 * sizeof(ULONG));
    /* As far as they were found: they tell which state was refused */
    Start->Pipe = DeviceExtension->Hw.Pipe;
    Start->Port = DeviceExtension->Hw.Port;
    Start->Pll = DeviceExtension->Hw.Pll;
    Start->CdClock = DeviceExtension->Hw.CdClock;
    if (Status != IgfxOk)
        return Status;

    if (!IgfxIsBootDisplay(DeviceExtension))
        return IgfxOtherFrameBuffer;
    if (!IgfxReadFirmwareFrameBuffer(DeviceExtension))
        return IgfxPlaneNotUsable;

    Start->EdidStatus = IgfxBuildModeList(DeviceExtension);
    Start->ModeCount = DeviceExtension->Sink.ModeCount;
    DeviceExtension->CurrentMode = DeviceExtension->Sink.ModeCount;
    DeviceExtension->ReportedMode = DeviceExtension->CurrentMode;
    return IgfxOk;
}

CODE_SEG("PAGE")
static VOID
IgfxFreeResources(
    _Inout_ PIGFX_DEVICE_EXTENSION DeviceExtension)
{
    if (DeviceExtension->FrameBuffer)
        VideoPortUnmapMemory(DeviceExtension, DeviceExtension->FrameBuffer, NULL);
    IgfxRestoreEntries(DeviceExtension);
    if (DeviceExtension->Gtt)
        VideoPortFreeDeviceBase(DeviceExtension, (PVOID)DeviceExtension->Gtt);
    if (DeviceExtension->Hw.Mmio)
        VideoPortFreeDeviceBase(DeviceExtension, DeviceExtension->Hw.Mmio);
    if (DeviceExtension->Dump)
        VideoPortFreePool(DeviceExtension, DeviceExtension->Dump);
    DeviceExtension->FrameBuffer = NULL;
    DeviceExtension->Gtt = NULL;
    DeviceExtension->Hw.Mmio = NULL;
    DeviceExtension->Dump = NULL;
}

CODE_SEG("PAGE")
VP_STATUS
NTAPI
IgfxFindAdapter(
    _In_ PVOID HwDeviceExtension,
    _In_ PVOID HwContext,
    _In_ PWSTR ArgumentString,
    _Inout_ PVIDEO_PORT_CONFIG_INFO ConfigInfo,
    _Out_ PUCHAR Again)
{
    static const WCHAR ChipType[] = L"Intel Graphics, generation 9";
    PIGFX_DEVICE_EXTENSION DeviceExtension = HwDeviceExtension;
    ULONG MemorySize;

    UNREFERENCED_PARAMETER(HwContext);
    UNREFERENCED_PARAMETER(ArgumentString);

    *Again = FALSE;
    if (ConfigInfo->Length < sizeof(VIDEO_PORT_CONFIG_INFO))
        return ERROR_INVALID_PARAMETER;

    DeviceExtension->Start.Status = IgfxStartDevice(DeviceExtension);
    VideoPortSetRegistryParameters(DeviceExtension, VALUE_START, &DeviceExtension->Start,
                                   sizeof(DeviceExtension->Start));
    VideoDebugPrint((Warn, "IntelGfx: device %08lx: status %lu, monitor %lu, %lu modes\n",
                     DeviceExtension->Start.DeviceId, DeviceExtension->Start.Status,
                     DeviceExtension->Start.EdidStatus, DeviceExtension->Start.ModeCount));
    if (DeviceExtension->Start.Status != IgfxOk)
    {
        /* No register of the display was written: the firmware's mode goes on */
        IgfxFreeResources(DeviceExtension);
        return ERROR_DEV_NOT_EXIST;
    }
    DeviceExtension->Ready = TRUE;

    ConfigInfo->VdmPhysicalVideoMemoryAddress.QuadPart = 0;
    ConfigInfo->VdmPhysicalVideoMemoryLength = 0;

    VideoPortSetRegistryParameters(DeviceExtension, L"HardwareInformation.ChipType", (PVOID)ChipType,
                                   sizeof(ChipType));
    MemorySize = DeviceExtension->Start.StolenSize;
    VideoPortSetRegistryParameters(DeviceExtension, L"HardwareInformation.MemorySize", &MemorySize,
                                   sizeof(MemorySize));
    return NO_ERROR;
}

/* Called when the display is opened. That does not happen in base video mode, which so does not count as a start. */
CODE_SEG("PAGE")
BOOLEAN
NTAPI
IgfxInitialize(
    _In_ PVOID HwDeviceExtension)
{
    PIGFX_DEVICE_EXTENSION DeviceExtension = HwDeviceExtension;

    if (DeviceExtension->Ready && DeviceExtension->LeftOut)
    {
        DeviceExtension->LeftOut = FALSE;
        IgfxSetModeSetPending(DeviceExtension, PENDING_RETRY);
    }
    return DeviceExtension->Ready;
}

/* Called when the system takes the screen back, at any IRQL. The boot screen draws in the firmware's frame buffer. */
BOOLEAN
NTAPI
IgfxResetHw(
    _In_ PVOID HwDeviceExtension,
    _In_ ULONG Columns,
    _In_ ULONG Rows)
{
    PIGFX_DEVICE_EXTENSION DeviceExtension = HwDeviceExtension;

    UNREFERENCED_PARAMETER(Columns);
    UNREFERENCED_PARAMETER(Rows);

    if (DeviceExtension->Ready && !DeviceExtension->Hw.FirmwareActive)
    {
        if (IgfxRestoreFirmware(&DeviceExtension->Hw) == IgfxOk)
            DeviceExtension->CurrentMode = DeviceExtension->Sink.ModeCount;
        else
            DeviceExtension->CurrentMode = ~0UL;
    }

    /* This is not the character mode that was asked for */
    return FALSE;
}

CODE_SEG("PAGE")
static VP_STATUS
IgfxMapVideoMemory(
    _In_ PIGFX_DEVICE_EXTENSION DeviceExtension,
    _In_ PVOID RequestedAddress,
    _Out_ PVIDEO_MEMORY_INFORMATION MapInformation)
{
    ULONG MemSpace = VIDEO_MEMORY_SPACE_MEMORY | VIDEO_MEMORY_SPACE_P6CACHE, Offset, Length;
    PHYSICAL_ADDRESS Address;
    PVOID Mapping = RequestedAddress;
    const IGFX_MODE *Mode;
    VP_STATUS Status;

    if (DeviceExtension->ReportedMode < DeviceExtension->Sink.ModeCount)
    {
        Mode = &DeviceExtension->Sink.Modes[DeviceExtension->ReportedMode];
        Offset = DeviceExtension->Start.Surface;
        Length = IgfxModeStride(Mode) * Mode->VDisplay;
    }
    else
    {
        Offset = DeviceExtension->FirmwareSurface;
        Length = DeviceExtension->FirmwareStride * DeviceExtension->FirmwareHeight;
    }

    Address.QuadPart = DeviceExtension->Aperture.QuadPart + Offset;
    MapInformation->VideoRamLength = Length;
    Status = VideoPortMapMemory(DeviceExtension, Address, &MapInformation->VideoRamLength, &MemSpace, &Mapping);
    if (Status != NO_ERROR)
        return Status;

    MapInformation->VideoRamBase = Mapping;
    MapInformation->FrameBufferBase = Mapping;
    MapInformation->FrameBufferLength = Length;
    return NO_ERROR;
}

CODE_SEG("PAGE")
BOOLEAN
NTAPI
IgfxStartIO(
    _In_ PVOID HwDeviceExtension,
    _Inout_ PVIDEO_REQUEST_PACKET RequestPacket)
{
    PIGFX_DEVICE_EXTENSION DeviceExtension = HwDeviceExtension;
    PSTATUS_BLOCK StatusBlock = RequestPacket->StatusBlock;
    ULONG InputLength = RequestPacket->InputBufferLength, OutputLength = RequestPacket->OutputBufferLength;
    ULONG ModeCount = DeviceExtension->Sink.ModeCount + 1, Mode, i;
    PVIDEO_NUM_MODES NumModes;
    PVIDEO_MODE_INFORMATION ModeInfo;

    StatusBlock->Status = ERROR_INSUFFICIENT_BUFFER;
    StatusBlock->Information = 0;

    switch (RequestPacket->IoControlCode)
    {
        case IOCTL_VIDEO_MAP_VIDEO_MEMORY:
            if (InputLength < sizeof(VIDEO_MEMORY) || OutputLength < sizeof(VIDEO_MEMORY_INFORMATION))
                break;
            StatusBlock->Status = IgfxMapVideoMemory(DeviceExtension,
                                                     ((PVIDEO_MEMORY)RequestPacket->InputBuffer)->RequestedVirtualAddress,
                                                     RequestPacket->OutputBuffer);
            if (StatusBlock->Status == NO_ERROR)
                StatusBlock->Information = sizeof(VIDEO_MEMORY_INFORMATION);
            break;

        case IOCTL_VIDEO_UNMAP_VIDEO_MEMORY:
            if (InputLength < sizeof(VIDEO_MEMORY))
                break;
            StatusBlock->Status = VideoPortUnmapMemory(DeviceExtension,
                                                       ((PVIDEO_MEMORY)RequestPacket->InputBuffer)->RequestedVirtualAddress,
                                                       NULL);
            break;

        case IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES:
            if (OutputLength < sizeof(VIDEO_NUM_MODES))
                break;
            NumModes = RequestPacket->OutputBuffer;
            NumModes->NumModes = ModeCount;
            NumModes->ModeInformationLength = sizeof(VIDEO_MODE_INFORMATION);
            StatusBlock->Information = sizeof(VIDEO_NUM_MODES);
            StatusBlock->Status = NO_ERROR;
            break;

        case IOCTL_VIDEO_QUERY_AVAIL_MODES:
            /* The default mode is the last one: win32k takes that when none is stored */
            if (OutputLength < ModeCount * sizeof(VIDEO_MODE_INFORMATION))
                break;
            ModeInfo = RequestPacket->OutputBuffer;
            for (i = 0; i < ModeCount; i++)
            {
                if (i != DeviceExtension->DefaultMode)
                    IgfxFillModeInformation(DeviceExtension, i, ModeInfo++);
            }
            IgfxFillModeInformation(DeviceExtension, DeviceExtension->DefaultMode, ModeInfo);
            StatusBlock->Information = ModeCount * sizeof(VIDEO_MODE_INFORMATION);
            StatusBlock->Status = NO_ERROR;
            break;

        case IOCTL_VIDEO_QUERY_CURRENT_MODE:
            if (OutputLength < sizeof(VIDEO_MODE_INFORMATION))
                break;
            IgfxFillModeInformation(DeviceExtension, DeviceExtension->ReportedMode, RequestPacket->OutputBuffer);
            StatusBlock->Information = sizeof(VIDEO_MODE_INFORMATION);
            StatusBlock->Status = NO_ERROR;
            break;

        case IOCTL_VIDEO_SET_CURRENT_MODE:
            if (InputLength < sizeof(VIDEO_MODE))
                break;
            Mode = ((PVIDEO_MODE)RequestPacket->InputBuffer)->RequestedMode;
            StatusBlock->Status = IgfxSetMode(DeviceExtension,
                                              Mode & ~(VIDEO_MODE_NO_ZERO_MEMORY | VIDEO_MODE_MAP_MEM_LINEAR));
            break;

        case IOCTL_VIDEO_RESET_DEVICE:
            /* There is no text mode to go back to, and a mode set for nothing would only make the screen dark */
            StatusBlock->Status = NO_ERROR;
            break;

        case IOCTL_VIDEO_GET_CHILD_STATE:
            if (OutputLength < sizeof(ULONG))
                break;
            *(PULONG)RequestPacket->OutputBuffer = VIDEO_CHILD_ACTIVE;
            StatusBlock->Information = sizeof(ULONG);
            StatusBlock->Status = NO_ERROR;
            break;

        default:
            /* The display driver draws the pointer; there is no palette */
            StatusBlock->Status = ERROR_INVALID_FUNCTION;
            break;
    }
    return TRUE;
}

CODE_SEG("PAGE")
VP_STATUS
NTAPI
IgfxSetPowerState(
    _In_ PVOID HwDeviceExtension,
    _In_ ULONG HwId,
    _In_ PVIDEO_POWER_MANAGEMENT VideoPowerControl)
{
    UNREFERENCED_PARAMETER(HwDeviceExtension);
    UNREFERENCED_PARAMETER(HwId);
    UNREFERENCED_PARAMETER(VideoPowerControl);

    /* No power management: the screen stays as it is */
    return NO_ERROR;
}

CODE_SEG("PAGE")
VP_STATUS
NTAPI
IgfxGetPowerState(
    _In_ PVOID HwDeviceExtension,
    _In_ ULONG HwId,
    _Out_ PVIDEO_POWER_MANAGEMENT VideoPowerControl)
{
    UNREFERENCED_PARAMETER(HwDeviceExtension);

    /* After a power down only the firmware could start the display again */
    if (VideoPowerControl->PowerState == VideoPowerOn)
        return NO_ERROR;
    return (HwId == DISPLAY_ADAPTER_HW_ID) ? ERROR_DEVICE_REINITIALIZATION_NEEDED : ERROR_INVALID_FUNCTION;
}

CODE_SEG("PAGE")
VP_STATUS
NTAPI
IgfxGetVideoChildDescriptor(
    _In_ PVOID HwDeviceExtension,
    _In_ PVIDEO_CHILD_ENUM_INFO ChildEnumInfo,
    _Out_ PVIDEO_CHILD_TYPE VideoChildType,
    _Out_ PUCHAR ChildDescriptor,
    _Out_ PULONG UId,
    _Out_ PULONG Unused)
{
    PIGFX_DEVICE_EXTENSION DeviceExtension = HwDeviceExtension;
    ULONG Length;

    if (ChildEnumInfo->Size < sizeof(VIDEO_CHILD_ENUM_INFO))
        return VIDEO_ENUM_NO_MORE_DEVICES;

    *Unused = 0;
    switch (ChildEnumInfo->ChildIndex)
    {
        case 0:
            /* No ACPI enumeration */
            return VIDEO_ENUM_INVALID_DEVICE;

        case DISPLAY_ADAPTER_HW_ID:
            *VideoChildType = VideoChip;
            return VIDEO_ENUM_MORE_DEVICES;

        case 1:
            *VideoChildType = Monitor;
            *UId = 0;
            Length = DeviceExtension->EdidLength;
            if (Length > ChildEnumInfo->ChildDescriptorSize)
                Length = IGFX_EDID_BLOCK;
            if (ChildDescriptor && DeviceExtension->EdidLength != 0 && Length <= ChildEnumInfo->ChildDescriptorSize)
                VideoPortMoveMemory(ChildDescriptor, DeviceExtension->Edid, Length);
            return VIDEO_ENUM_MORE_DEVICES;

        default:
            return VIDEO_ENUM_NO_MORE_DEVICES;
    }
}

ULONG
NTAPI
DriverEntry(
    _In_ PVOID Context1,
    _In_ PVOID Context2)
{
    VIDEO_HW_INITIALIZATION_DATA InitData;

    VideoPortZeroMemory(&InitData, sizeof(InitData));
    InitData.HwInitDataSize = sizeof(InitData);
    InitData.AdapterInterfaceType = PCIBus;
    InitData.HwFindAdapter = IgfxFindAdapter;
    InitData.HwInitialize = IgfxInitialize;
    InitData.HwStartIO = IgfxStartIO;
    InitData.HwResetHw = IgfxResetHw;
    InitData.HwSetPowerState = IgfxSetPowerState;
    InitData.HwGetPowerState = IgfxGetPowerState;
    InitData.HwGetVideoChildDescriptor = IgfxGetVideoChildDescriptor;
    InitData.HwDeviceExtensionSize = sizeof(IGFX_DEVICE_EXTENSION);

    return VideoPortInitialize(Context1, Context2, &InitData, NULL);
}
