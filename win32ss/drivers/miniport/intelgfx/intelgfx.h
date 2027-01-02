/* SPDX-License-Identifier: MIT */
/*
 * PROJECT:     ReactOS Intel Graphics Mode-Setting Miniport Driver
 * PURPOSE:     Definitions shared by the parts of the driver
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Origin: new code. What comes from Linux is in intelgfx_regs.h.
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
 */

#pragma once

#include <ntdef.h>
#include <string.h>

#include "intelgfx_regs.h"

#define IGFX_MAX_MODES          16
#define IGFX_EDID_BLOCK         128
#define IGFX_EDID_MAX           (2 * IGFX_EDID_BLOCK)
#define IGFX_MIN_CLOCK          25000   /* kHz */
#define IGFX_MAX_CLOCK          300000  /* kHz: the limit of an HDMI port of this generation */
#define IGFX_MAX_CLOCK_DVI      165000  /* kHz: a sink that does not declare more */
#define IGFX_FRAMEBUFFER_GUARD  256     /* Pages mapped behind the frame buffer, the plane reads ahead */

/* Progressive timings in pixels and lines, the clock in kHz */
typedef struct _IGFX_MODE
{
    ULONG Clock;
    USHORT HDisplay, HSyncStart, HSyncEnd, HTotal;
    USHORT VDisplay, VSyncStart, VSyncEnd, VTotal;
    BOOLEAN HSyncPositive;
    BOOLEAN VSyncPositive;
    UCHAR Vic;          /* CTA-861 video identification code, 0 if none */
    UCHAR HdmiVic;      /* HDMI 1.4 4K format, 0 if none */
} IGFX_MODE, *PIGFX_MODE;

typedef struct _IGFX_SINK
{
    BOOLEAN Hdmi;               /* Has the HDMI vendor block */
    BOOLEAN SelectableRange;    /* Honours the RGB range of the AVI infoframe */
    ULONG MaxClock;             /* kHz */
    ULONG PreferredWidth, PreferredHeight;  /* What the monitor asks for, also when no mode has it; 0 if it does not say */
    ULONG ModeCount;
    IGFX_MODE Modes[IGFX_MAX_MODES];    /* The last one of a size has the rate to use by default */
} IGFX_SINK, *PIGFX_SINK;

/* Register values of one running mode, the firmware's or ours */
typedef struct _IGFX_STATE
{
    ULONG PllCtrl1, PllCfgCr1, PllCfgCr2;
    ULONG Timings[6];
    ULONG VSyncShift, Mult, PipeSrc, PipeMisc, LineTime, TransConf, FuncCtl;
    ULONG Csc[PIPE_CSC_REGISTERS];
    ULONG DipCtl, Avi[VIDEO_DIP_DATA_DWORDS], Vendor[VIDEO_DIP_DATA_DWORDS];
    ULONG PsCtrl[2], PsPos[2], PsSize[2];
    ULONG PlaneCtl, PlaneStride, PlanePos, PlaneSize, PlaneOffset, PlaneSurf;
    ULONG PlaneKeyVal, PlaneKeyMsk, PlaneKeyMax, PlaneAuxDist, PlaneAuxOffset;
    ULONG PlaneWm[WM_LEVELS], PlaneWmTrans, PlaneBufCfg, PlaneNv12BufCfg;
    ULONG CurCntr, CurBase, CurWm[WM_LEVELS], CurBufCfg;
    ULONG RefreshMilliHz;       /* What the frame counter must show, 0 if not known */
} IGFX_STATE, *PIGFX_STATE;

/* The result of a step. Logged as a number: only add at the end. */
typedef enum _IGFX_STATUS
{
    IgfxOk = 0,
    IgfxNotRun,
    /* The firmware's state is not one this driver takes over */
    IgfxPowerWellOff,
    IgfxDisplayBufferOff,
    IgfxCdclkOff,
    IgfxNoActivePipe,
    IgfxSeveralPipes,
    IgfxEdpTranscoder,
    IgfxNotHdmi,
    IgfxBadPort,
    IgfxPortOff,
    IgfxOtherPortOn,
    IgfxBadPll,
    IgfxPllNotLocked,
    IgfxPlaneNotUsable,
    IgfxOtherPlaneOn,
    /* Steps of a mode set */
    IgfxPipeStillOn,
    IgfxPortNotIdle,
    IgfxPllLockTimeout,
    IgfxPortNotActive,
    IgfxNoFrames,
    IgfxWrongRefresh,
    IgfxPlaneNotLive,
    IgfxUnderrun,
    /* Others */
    IgfxNoEdid,
    IgfxBadEdid,
    IgfxNoMemory,
    IgfxGttNotWritten,
    IgfxBadAdapter,
    IgfxLastModeSetUnfinished,
    IgfxGuardNotWritten,
    IgfxCompressionOn,
    IgfxMemoryInUse,
    IgfxSafeMode,
    /* More firmware states this driver does not take over */
    IgfxNotProven,
    IgfxDviNotProven,
    IgfxOtherFrameBuffer,
    IgfxModeSetsGivenUp,
} IGFX_STATUS;

typedef struct _IGFX_HW
{
    PVOID Context;              /* For the platform functions */
    PUCHAR Mmio;                /* IGFX_MMIO_SIZE bytes of registers */
    ULONG Pipe;                 /* 0 to 2, also the transcoder */
    ULONG Port;                 /* 1 to 3: DDI B to D */
    ULONG Pll;                  /* 1 to 3 */
    ULONG PortBits;             /* DDI_BUF_CTL of the firmware */
    ULONG CdClock;              /* kHz */
    ULONG MeasuredMilliHz;      /* Refresh rate seen after the last mode set */
    IGFX_STATE Firmware;
    BOOLEAN FirmwareActive;     /* The firmware's mode is the one set */
} IGFX_HW, *PIGFX_HW;

/* Platform functions (intelgfx.c): usable at any IRQL */
ULONG IgfxRead(_In_ PIGFX_HW Hw, _In_ ULONG Offset);
VOID IgfxWrite(_In_ PIGFX_HW Hw, _In_ ULONG Offset, _In_ ULONG Value);
VOID IgfxStall(_In_ PIGFX_HW Hw, _In_ ULONG Microseconds);
ULONGLONG IgfxMicroseconds(_In_ PIGFX_HW Hw);

/* calc.c */
BOOLEAN IgfxComputePll(_In_ ULONG Clock, _Out_ PULONG CfgCr1, _Out_ PULONG CfgCr2);
ULONG IgfxComputeWatermark(_In_ const IGFX_MODE *Mode);
ULONG IgfxModeMilliHz(_In_ const IGFX_MODE *Mode);
ULONG IgfxModeStride(_In_ const IGFX_MODE *Mode);
VOID IgfxBuildState(_In_ const IGFX_HW *Hw, _In_ const IGFX_MODE *Mode, _In_ const IGFX_SINK *Sink,
                    _In_ ULONG Surface, _Out_ PIGFX_STATE State);

/* edid.c */
BOOLEAN IgfxEdidBlockValid(_In_reads_bytes_(IGFX_EDID_BLOCK) const UCHAR *Block, _In_ BOOLEAN Base);
BOOLEAN IgfxParseEdid(_In_reads_bytes_(Length) const UCHAR *Edid, _In_ ULONG Length,
                      _In_ ULONG MaxClock, _Out_ PIGFX_SINK Sink);
ULONG IgfxChooseDefaultMode(_In_ const IGFX_SINK *Sink, _In_ ULONG FirmwareWidth, _In_ ULONG FirmwareHeight);

/* hw.c */
IGFX_STATUS IgfxReadFirmwareState(_Inout_ PIGFX_HW Hw);
IGFX_STATUS IgfxReadEdid(_In_ PIGFX_HW Hw, _In_ USHORT PchId,
                         _Out_writes_bytes_(IGFX_EDID_MAX) PUCHAR Edid, _Out_ PULONG Length);
IGFX_STATUS IgfxSetState(_Inout_ PIGFX_HW Hw, _In_ const IGFX_STATE *State);
IGFX_STATUS IgfxRestoreFirmware(_Inout_ PIGFX_HW Hw);
IGFX_STATUS IgfxCheckFirmware(_Inout_ PIGFX_HW Hw);
ULONG IgfxDumpRegisters(_In_ PIGFX_HW Hw, _Out_writes_(Count * 2) PULONG Pairs, _In_ ULONG Count);
