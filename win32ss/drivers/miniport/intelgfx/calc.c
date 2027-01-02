/* SPDX-License-Identifier: MIT */
/*
 * PROJECT:     ReactOS Intel Graphics Mode-Setting Miniport Driver
 * PURPOSE:     Arithmetic: clock, watermark and register values of a mode
 * COPYRIGHT:   Copyright (c) 2006-2022 Intel Corporation
 *              Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Origin: Linux 6.12.63, drivers/gpu/drm/i915/display: intel_dpll_mgr.c (the
 * clock), skl_watermark.c (the watermark), intel_display.c,
 * intel_color.c, intel_hdmi.c and skl_universal_plane.c (the register values).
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

#include "intelgfx.h"

#define KHZ     1000ULL
#define MHZ     1000000ULL

/* The PLL's reference clock, MHz */
#define PLL_REFERENCE       24

/* How far the oscillator may be from a central frequency, in 1/100 percent */
#define DCO_MAX_PDEVIATION  100
#define DCO_MAX_NDEVIATION  600

/* Blocks of the display buffer: 896, of which the hardware keeps 4. One plane, and the usual share of the cursor. */
#define PLANE_BUF_END       859
#define CURSOR_BUF_START    860
#define CURSOR_BUF_END      891
#define BUF_BLOCK_SIZE      512

/*
 * Time in microseconds a memory read may take. The system agent can block the
 * memory for 30 microseconds while it changes its frequency (SAGV, which the
 * firmware may have left on), and the level 0 latency comes on top. A high
 * watermark costs only power, and the buffer holds far more.
 */
#define MEMORY_LATENCY      60

static const UCHAR EvenDividers[] =
{
    4, 6, 8, 10, 12, 14, 16, 18, 20, 24, 28, 30, 32, 36, 40, 42, 44, 48, 52, 54, 56, 60, 64, 66,
    68, 70, 72, 76, 78, 80, 84, 88, 90, 92, 96, 98
};
static const UCHAR OddDividers[] = { 3, 5, 7, 9, 15, 21, 35 };

/* Oscillator frequencies in MHz and their register values */
static const struct
{
    USHORT Frequency;
    UCHAR Code;
} CentralFrequencies[] = { { 8400, 3 }, { 9000, 1 }, { 9600, 0 } };

static VOID
PllSplitDivider(
    _In_ ULONG P,
    _Out_ PULONG P0,
    _Out_ PULONG P1,
    _Out_ PULONG P2)
{
    ULONG Half = P / 2;

    *P1 = 1;
    if (P % 2 == 0)
    {
        if (Half == 1 || Half == 2 || Half == 3 || Half == 5)
        {
            *P0 = 2;
            *P2 = Half;
        }
        else
        {
            /* Every even divider of the table is a multiple of 4, 6 or 14 */
            *P0 = (Half % 2 == 0) ? 2 : (Half % 3 == 0) ? 3 : 7;
            *P1 = Half / *P0;
            *P2 = 2;
        }
    }
    else if (P == 3 || P == 9 || P == 15)
    {
        *P0 = 3;
        *P2 = P / 3;
    }
    else if (P == 21 || P == 35)
    {
        *P0 = 7;
        *P2 = P / 7;
    }
    else
    {
        *P0 = P;
        *P2 = 1;
    }
}

/* Finds the PLL configuration for a TMDS clock in kHz */
BOOLEAN
IgfxComputePll(
    _In_ ULONG Clock,
    _Out_ PULONG CfgCr1,
    _Out_ PULONG CfgCr2)
{
    ULONGLONG AfeClock = Clock * 5 * KHZ;
    ULONGLONG DcoFrequency, Central, Deviation, BestDeviation, BestDco = 0;
    ULONG List, c, i, Count, Divider = 0, CentralCode = 0;
    ULONG P0, P1, P2, PDiv, KDiv, Integer, Fraction;
    const UCHAR *Dividers;

    *CfgCr1 = *CfgCr2 = 0;
    if (Clock < IGFX_MIN_CLOCK || Clock > IGFX_MAX_CLOCK)
        return FALSE;

    /* An even divider is preferred to an odd one that fits better */
    for (List = 0; List < 2 && Divider == 0; List++)
    {
        Dividers = List ? OddDividers : EvenDividers;
        Count = List ? RTL_NUMBER_OF(OddDividers) : RTL_NUMBER_OF(EvenDividers);
        BestDeviation = ~0ULL;

        for (c = 0; c < RTL_NUMBER_OF(CentralFrequencies); c++)
        {
            Central = CentralFrequencies[c].Frequency * MHZ;
            for (i = 0; i < Count; i++)
            {
                DcoFrequency = Dividers[i] * AfeClock;
                Deviation = (DcoFrequency >= Central) ? DcoFrequency - Central : Central - DcoFrequency;
                Deviation = 10000 * Deviation / Central;
                if (Deviation >= ((DcoFrequency >= Central) ? DCO_MAX_PDEVIATION : DCO_MAX_NDEVIATION) ||
                    Deviation >= BestDeviation)
                {
                    continue;
                }
                BestDeviation = Deviation;
                BestDco = DcoFrequency;
                Divider = Dividers[i];
                CentralCode = CentralFrequencies[c].Code;
            }
        }
    }
    if (Divider == 0)
        return FALSE;

    PllSplitDivider(Divider, &P0, &P1, &P2);

    switch (P0)
    {
        case 1: PDiv = 0; break;
        case 2: PDiv = 1; break;
        case 3: PDiv = 2; break;
        case 7: PDiv = 4; break;
        default: return FALSE;  /* A divider of 5: the hardware has no such setting */
    }
    switch (P2)
    {
        case 5: KDiv = 0; break;
        case 2: KDiv = 1; break;
        case 3: KDiv = 2; break;
        case 1: KDiv = 3; break;
        default: return FALSE;
    }

    Integer = (ULONG)(BestDco / (PLL_REFERENCE * MHZ));
    Fraction = (ULONG)((BestDco / PLL_REFERENCE - Integer * MHZ) * 0x8000 / MHZ);

    *CfgCr1 = DPLL_CFGCR1_FREQ_ENABLE | DPLL_CFGCR1_DCO_FRACTION(Fraction) | Integer;
    *CfgCr2 = DPLL_CFGCR2_QDIV_RATIO(P1) | DPLL_CFGCR2_QDIV_MODE(P1 != 1) |
              DPLL_CFGCR2_KDIV(KDiv) | DPLL_CFGCR2_PDIV(PDiv) | CentralCode;
    return TRUE;
}

/* Bytes from one line of the frame buffer to the next */
ULONG
IgfxModeStride(
    _In_ const IGFX_MODE *Mode)
{
    return (Mode->HDisplay * 4UL + 63) & ~63UL;
}

ULONG
IgfxModeMilliHz(
    _In_ const IGFX_MODE *Mode)
{
    ULONG Total = (ULONG)Mode->HTotal * Mode->VTotal;

    return Total ? (ULONG)((Mode->Clock * 1000000ULL + Total / 2) / Total) : 0;
}

/* Level 0 watermark of a linear plane with 4 bytes per pixel */
ULONG
IgfxComputeWatermark(
    _In_ const IGFX_MODE *Mode)
{
    ULONG BlocksPerLine = (Mode->HDisplay * 4UL + BUF_BLOCK_SIZE - 1) / BUF_BLOCK_SIZE + 1;
    ULONG Blocks, Lines;

    /* What the plane reads during the latency */
    Blocks = (ULONG)((MEMORY_LATENCY * (ULONGLONG)Mode->Clock * 4 + 1000 * BUF_BLOCK_SIZE - 1) /
                     (1000 * BUF_BLOCK_SIZE));
    Lines = (Blocks + BlocksPerLine - 1) / BlocksPerLine;
    Blocks++;
    if (Blocks < BlocksPerLine)
        Blocks = BlocksPerLine;
    if (Lines > PLANE_WM_MAX_LINES)
        Lines = PLANE_WM_MAX_LINES;

    return PLANE_WM_EN | PLANE_WM_LINES(Lines) | Blocks;
}

/* Puts an infoframe in the order of the data registers: three header bytes, an unused one, checksum, contents */
static VOID
PackInfoframe(
    _In_ UCHAR Type,
    _In_ UCHAR Version,
    _In_reads_(Length) const UCHAR *Contents,
    _In_ ULONG Length,
    _Out_writes_(VIDEO_DIP_DATA_DWORDS) PULONG Data)
{
    UCHAR Bytes[VIDEO_DIP_DATA_DWORDS * 4] = { 0 };
    UCHAR Sum = 0;
    ULONG i;

    Bytes[0] = Type;
    Bytes[1] = Version;
    Bytes[2] = (UCHAR)Length;
    for (i = 0; i < Length && i < sizeof(Bytes) - 5; i++)
        Bytes[5 + i] = Contents[i];
    for (i = 0; i < sizeof(Bytes); i++)
        Sum += Bytes[i];
    Bytes[4] = (UCHAR)(0 - Sum);

    for (i = 0; i < VIDEO_DIP_DATA_DWORDS; i++)
    {
        Data[i] = Bytes[i * 4] | ((ULONG)Bytes[i * 4 + 1] << 8) |
                  ((ULONG)Bytes[i * 4 + 2] << 16) | ((ULONG)Bytes[i * 4 + 3] << 24);
    }
}

/*
 * The register values for a mode, on the pipe, port and PLL the firmware uses.
 * The mode was checked by IgfxParseEdid. Surface is the address of the frame
 * buffer in the global translation table.
 */
VOID
IgfxBuildState(
    _In_ const IGFX_HW *Hw,
    _In_ const IGFX_MODE *Mode,
    _In_ const IGFX_SINK *Sink,
    _In_ ULONG Surface,
    _Out_ PIGFX_STATE State)
{
    /*
     * An HDMI sink takes the colours of a television timing (except 640x480)
     * as limited range, 16 to 235, unless it lets the source choose
     */
    BOOLEAN Limited = Sink->Hdmi && !Sink->SelectableRange && Mode->Vic > 1;
    ULONG LineTime, i;

    *State = Hw->Firmware;

    State->PllCtrl1 = DPLL_CTRL1_OVERRIDE | DPLL_CTRL1_HDMI_MODE;
    IgfxComputePll(Mode->Clock, &State->PllCfgCr1, &State->PllCfgCr2);

    State->Timings[0] = ((ULONG)(Mode->HTotal - 1) << 16) | (Mode->HDisplay - 1);
    State->Timings[1] = ((ULONG)(Mode->HTotal - 1) << 16) | (Mode->HDisplay - 1);
    State->Timings[2] = ((ULONG)(Mode->HSyncEnd - 1) << 16) | (Mode->HSyncStart - 1);
    State->Timings[3] = ((ULONG)(Mode->VTotal - 1) << 16) | (Mode->VDisplay - 1);
    State->Timings[4] = ((ULONG)(Mode->VTotal - 1) << 16) | (Mode->VDisplay - 1);
    State->Timings[5] = ((ULONG)(Mode->VSyncEnd - 1) << 16) | (Mode->VSyncStart - 1);
    State->VSyncShift = 0;
    State->Mult = 0;
    State->PipeSrc = ((ULONG)(Mode->HDisplay - 1) << 16) | (Mode->VDisplay - 1);
    State->PipeMisc = 0;        /* 8 bits per colour, no dithering */
    State->TransConf = 0;       /* Progressive */

    /* In 1/8 microseconds */
    LineTime = (Mode->HTotal * 8000UL + Mode->Clock / 2) / Mode->Clock;
    State->LineTime = (LineTime > 0x1FF) ? 0x1FF : LineTime;

    State->FuncCtl = TRANS_DDI_FUNC_ENABLE | TRANS_DDI_SELECT_PORT(Hw->Port) |
                     (Sink->Hdmi ? TRANS_DDI_MODE_HDMI : TRANS_DDI_MODE_DVI) |
                     (Mode->VSyncPositive ? TRANS_DDI_PVSYNC : 0) |
                     (Mode->HSyncPositive ? TRANS_DDI_PHSYNC : 0);

    State->DipCtl = 0;
    if (Sink->Hdmi)
    {
        UCHAR Avi[13] = { 0 };

        Avi[0] = 0x12;                                          /* RGB, active format given, underscanned */
        Avi[1] = (Mode->HDisplay * 3UL > Mode->VDisplay * 4UL) ? 0x28 : 0x18;   /* 16:9 or 4:3, format as picture */
        Avi[2] = Limited ? 0x04 : 0x08;                         /* Range */
        Avi[3] = Mode->HdmiVic ? 0 : Mode->Vic;
        PackInfoframe(0x82, 2, Avi, sizeof(Avi), State->Avi);
        State->DipCtl |= VIDEO_DIP_ENABLE_AVI;

        if (Mode->HdmiVic)
        {
            UCHAR Vendor[5] = { 0x03, 0x0C, 0x00, 0x20, 0 };    /* HDMI, extended resolution format */

            Vendor[4] = Mode->HdmiVic;
            PackInfoframe(0x81, 1, Vendor, sizeof(Vendor), State->Vendor);
            State->DipCtl |= VIDEO_DIP_ENABLE_VS;
        }
    }

    for (i = 0; i < 2; i++)
        State->PsCtrl[i] = State->PsPos[i] = State->PsSize[i] = 0;

    State->PlaneCtl = PLANE_CTL_ENABLE | PLANE_CTL_FORMAT_XRGB_8888 | PLANE_CTL_PLANE_GAMMA_DISABLE;
    if (Limited)
    {
        /* The pipe scales the colours */
        for (i = 0; i < PIPE_CSC_REGISTERS; i++)
            State->Csc[i] = 0;
        State->Csc[0] = PIPE_CSC_COEFF_LIMITED << 16;
        State->Csc[2] = PIPE_CSC_COEFF_LIMITED;
        State->Csc[5] = PIPE_CSC_COEFF_LIMITED << 16;
        State->Csc[12] = State->Csc[13] = State->Csc[14] = PIPE_CSC_POSTOFF_LIMITED;
        State->PlaneCtl |= PLANE_CTL_PIPE_CSC_ENABLE;
    }
    State->PlaneStride = IgfxModeStride(Mode) / 64;
    State->PlanePos = 0;
    State->PlaneSize = ((ULONG)(Mode->VDisplay - 1) << 16) | (Mode->HDisplay - 1);
    State->PlaneOffset = 0;
    State->PlaneSurf = Surface;
    State->PlaneKeyVal = State->PlaneKeyMsk = State->PlaneKeyMax = 0;
    State->PlaneAuxDist = State->PlaneAuxOffset = 0;

    for (i = 0; i < WM_LEVELS; i++)
        State->PlaneWm[i] = State->CurWm[i] = 0;
    State->PlaneWm[0] = IgfxComputeWatermark(Mode);
    State->PlaneWmTrans = 0;
    State->PlaneBufCfg = PLANE_BUF(0, PLANE_BUF_END);
    State->PlaneNv12BufCfg = 0;

    State->CurCntr = 0;
    State->CurBase = 0;
    State->CurBufCfg = PLANE_BUF(CURSOR_BUF_START, CURSOR_BUF_END);

    State->RefreshMilliHz = IgfxModeMilliHz(Mode);
}
