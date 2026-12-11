/*
 * PROJECT:     ReactOS Kernel Streaming user-mode support
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The 64-bit wire layout of the Kernel Streaming structures that carry pointer-sized members.
 *              ks.sys, sysaudio and portcls on a 64-bit system read the 64-bit layout from every caller; a
 *              32-bit (WoW64) client builds these buffers in this layout instead of its native one. Pointers
 *              and handles are zero-extended, which is exact for a 32-bit process (user addresses and handle
 *              values below 4 GiB). The layouts are checked against the native structures in the 64-bit build.
 */
#pragma once

#include <ks.h>

#pragma pack(push, 8)

typedef struct
{
    KSPIN_INTERFACE Interface;
    KSPIN_MEDIUM Medium;
    ULONG PinId;
    ULONG Reserved0;
    ULONGLONG PinToHandle;
    KSPRIORITY Priority;
} KSPIN_CONNECT64, *PKSPIN_CONNECT64;

typedef struct
{
    ULONG Size;
    ULONG TypeSpecificFlags;
    KSTIME PresentationTime;
    LONGLONG Duration;
    ULONG FrameExtent;
    ULONG DataUsed;
    ULONGLONG Data;
    ULONG OptionsFlags;
    ULONG Reserved;
} KSSTREAM_HEADER64, *PKSSTREAM_HEADER64;

#pragma pack(pop)

#ifdef _WIN64
C_ASSERT(sizeof(KSPIN_CONNECT64) == sizeof(KSPIN_CONNECT));
C_ASSERT(FIELD_OFFSET(KSPIN_CONNECT64, PinId) == FIELD_OFFSET(KSPIN_CONNECT, PinId));
C_ASSERT(FIELD_OFFSET(KSPIN_CONNECT64, PinToHandle) == FIELD_OFFSET(KSPIN_CONNECT, PinToHandle));
C_ASSERT(FIELD_OFFSET(KSPIN_CONNECT64, Priority) == FIELD_OFFSET(KSPIN_CONNECT, Priority));
C_ASSERT(sizeof(KSSTREAM_HEADER64) == sizeof(KSSTREAM_HEADER));
C_ASSERT(FIELD_OFFSET(KSSTREAM_HEADER64, FrameExtent) == FIELD_OFFSET(KSSTREAM_HEADER, FrameExtent));
C_ASSERT(FIELD_OFFSET(KSSTREAM_HEADER64, DataUsed) == FIELD_OFFSET(KSSTREAM_HEADER, DataUsed));
C_ASSERT(FIELD_OFFSET(KSSTREAM_HEADER64, Data) == FIELD_OFFSET(KSSTREAM_HEADER, Data));
C_ASSERT(FIELD_OFFSET(KSSTREAM_HEADER64, OptionsFlags) == FIELD_OFFSET(KSSTREAM_HEADER, OptionsFlags));
#endif
