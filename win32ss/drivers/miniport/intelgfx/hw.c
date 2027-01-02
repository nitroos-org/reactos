/* SPDX-License-Identifier: MIT */
/*
 * PROJECT:     ReactOS Intel Graphics Mode-Setting Miniport Driver
 * PURPOSE:     Reading the firmware's mode, the monitor's EDID, and setting a mode
 * COPYRIGHT:   Copyright (c) 2006 Dave Airlie <airlied@linux.ie>
 *              Copyright (c) 2006-2024 Intel Corporation
 *              Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Origin: Linux 6.12.63, drivers/gpu/drm/i915/display: intel_display.c,
 * intel_ddi.c, intel_dpll_mgr.c, intel_cdclk.c, intel_hdmi.c, intel_gmbus.c,
 * intel_color.c, skl_universal_plane.c, skl_watermark.c, skl_scaler.c. The order of the steps
 * is that of Intel's "Programmer's Reference Manual, Kaby Lake, Volume 12:
 * Display", chapter "Sequences for HDMI and DVI".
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

/*
 * The firmware initialized the display: power wells, clocks, display buffer,
 * one pipe with its transcoder, a PLL and an HDMI or DVI port. This driver
 * takes over exactly that and changes the mode on it; it never brings up a part
 * the firmware left off. A mode is a set of register values (IGFX_STATE), so the
 * firmware's own mode is set again by the same code as a new one.
 *
 * Nothing in this file allocates, waits on an object or touches pageable
 * memory: the firmware's mode is also restored for a bug check.
 */

#define MS  1000    /* Microseconds */

static VOID
Modify(
    _In_ PIGFX_HW Hw,
    _In_ ULONG Offset,
    _In_ ULONG Clear,
    _In_ ULONG Set)
{
    IgfxWrite(Hw, Offset, (IgfxRead(Hw, Offset) & ~Clear) | Set);
}

/* Waits until the masked bits have the value; the time is bounded by the number of polls, not by a clock */
static BOOLEAN
WaitFor(
    _In_ PIGFX_HW Hw,
    _In_ ULONG Offset,
    _In_ ULONG Mask,
    _In_ ULONG Value,
    _In_ ULONG Timeout)
{
    ULONG Step = (Timeout > 10 * MS) ? 50 : 10, Waited;

    for (Waited = 0; ; Waited += Step)
    {
        if ((IgfxRead(Hw, Offset) & Mask) == Value)
            return TRUE;
        if (Waited >= Timeout)
            return FALSE;
        IgfxStall(Hw, Step);
    }
}

/* Waits for the start of the next frame */
static BOOLEAN
WaitFrame(
    _In_ PIGFX_HW Hw)
{
    ULONG Offset = TRANS(PIPE_FRMCOUNT, Hw->Pipe), Start = IgfxRead(Hw, Offset), Waited;

    for (Waited = 0; Waited < 100 * MS; Waited += 20)
    {
        if (IgfxRead(Hw, Offset) != Start)
            return TRUE;
        IgfxStall(Hw, 20);
    }
    return FALSE;
}

static ULONG
PllControl(
    _In_ ULONG Pll)
{
    return (Pll == 1) ? LCPLL2_CTL : (Pll == 2) ? WRPLL_CTL1 : WRPLL_CTL2;
}

/* Pipe C has one panel fitter, the others two */
static ULONG
ScalerCount(
    _In_ PIGFX_HW Hw)
{
    return (Hw->Pipe == 2) ? 1 : 2;
}

/* THE FIRMWARE'S MODE ********************************************************/

static VOID
ReadState(
    _In_ PIGFX_HW Hw,
    _Out_ PIGFX_STATE State)
{
    ULONG Pipe = Hw->Pipe, i;

    memset(State, 0, sizeof(*State));

    State->PllCtrl1 = (IgfxRead(Hw, DPLL_CTRL1) >> DPLL_CTRL1_SHIFT(Hw->Pll)) & DPLL_CTRL1_MASK;
    State->PllCfgCr1 = IgfxRead(Hw, DPLL_CFGCR1(Hw->Pll));
    State->PllCfgCr2 = IgfxRead(Hw, DPLL_CFGCR2(Hw->Pll));

    for (i = 0; i < RTL_NUMBER_OF(State->Timings); i++)
        State->Timings[i] = IgfxRead(Hw, TRANS(TRANS_HTOTAL + i * 4, Pipe));
    State->VSyncShift = IgfxRead(Hw, TRANS(TRANS_VSYNCSHIFT, Pipe));
    State->Mult = IgfxRead(Hw, TRANS(TRANS_MULT, Pipe));
    State->PipeSrc = IgfxRead(Hw, TRANS(PIPESRC, Pipe));
    State->PipeMisc = IgfxRead(Hw, TRANS(PIPE_MISC, Pipe));
    State->LineTime = IgfxRead(Hw, WM_LINETIME(Pipe));
    State->TransConf = IgfxRead(Hw, TRANS(TRANSCONF, Pipe)) & ~(TRANSCONF_ENABLE | TRANSCONF_STATE_ENABLE);
    State->FuncCtl = IgfxRead(Hw, TRANS(TRANS_DDI_FUNC_CTL, Pipe));

    for (i = 0; i < PIPE_CSC_REGISTERS; i++)
        State->Csc[i] = IgfxRead(Hw, PIPE_CSC(Pipe) + i * 4);

    State->DipCtl = IgfxRead(Hw, TRANS(VIDEO_DIP_CTL, Pipe));
    for (i = 0; i < VIDEO_DIP_DATA_DWORDS; i++)
    {
        State->Avi[i] = IgfxRead(Hw, TRANS(VIDEO_DIP_AVI_DATA + i * 4, Pipe));
        State->Vendor[i] = IgfxRead(Hw, TRANS(VIDEO_DIP_VS_DATA + i * 4, Pipe));
    }

    for (i = 0; i < ScalerCount(Hw); i++)
    {
        State->PsCtrl[i] = IgfxRead(Hw, PS_CTRL(Pipe, i));
        State->PsPos[i] = IgfxRead(Hw, PS_WIN_POS(Pipe, i));
        State->PsSize[i] = IgfxRead(Hw, PS_WIN_SZ(Pipe, i));
    }

    State->PlaneCtl = IgfxRead(Hw, TRANS(PLANE_CTL, Pipe));
    State->PlaneStride = IgfxRead(Hw, TRANS(PLANE_STRIDE, Pipe));
    State->PlanePos = IgfxRead(Hw, TRANS(PLANE_POS, Pipe));
    State->PlaneSize = IgfxRead(Hw, TRANS(PLANE_SIZE, Pipe));
    State->PlaneOffset = IgfxRead(Hw, TRANS(PLANE_OFFSET, Pipe));
    State->PlaneSurf = IgfxRead(Hw, TRANS(PLANE_SURF, Pipe));
    State->PlaneKeyVal = IgfxRead(Hw, TRANS(PLANE_KEYVAL, Pipe));
    State->PlaneKeyMsk = IgfxRead(Hw, TRANS(PLANE_KEYMSK, Pipe));
    State->PlaneKeyMax = IgfxRead(Hw, TRANS(PLANE_KEYMAX, Pipe));
    State->PlaneAuxDist = IgfxRead(Hw, TRANS(PLANE_AUX_DIST, Pipe));
    State->PlaneAuxOffset = IgfxRead(Hw, TRANS(PLANE_AUX_OFFSET, Pipe));
    for (i = 0; i < WM_LEVELS; i++)
    {
        State->PlaneWm[i] = IgfxRead(Hw, TRANS(PLANE_WM + i * 4, Pipe));
        State->CurWm[i] = IgfxRead(Hw, TRANS(CUR_WM + i * 4, Pipe));
    }
    State->PlaneWmTrans = IgfxRead(Hw, TRANS(PLANE_WM_TRANS, Pipe));
    State->PlaneBufCfg = IgfxRead(Hw, TRANS(PLANE_BUF_CFG, Pipe));
    State->PlaneNv12BufCfg = IgfxRead(Hw, TRANS(PLANE_NV12_BUF_CFG, Pipe));
    State->CurCntr = IgfxRead(Hw, TRANS(CURCNTR, Pipe));
    State->CurBase = IgfxRead(Hw, TRANS(CURBASE, Pipe));
    State->CurBufCfg = IgfxRead(Hw, TRANS(CUR_BUF_CFG, Pipe));
}

/* The display core clock in kHz, 0 if it is not running as expected */
static ULONG
ReadCdClock(
    _In_ PIGFX_HW Hw)
{
    /* By CDCLK_FREQ_SEL, for an oscillator at 8100 and at 8640 MHz */
    static const ULONG Clocks[2][4] = { { 450000, 540000, 337500, 675000 }, { 432000, 540000, 308571, 617143 } };
    ULONG Pll = IgfxRead(Hw, LCPLL1_CTL), Ctrl1 = IgfxRead(Hw, DPLL_CTRL1), Rate;

    if (!(Pll & LCPLL_PLL_ENABLE) || !(Pll & LCPLL_PLL_LOCK) ||
        !(Ctrl1 & DPLL_CTRL1_OVERRIDE) || (Ctrl1 & DPLL_CTRL1_HDMI_MODE))
    {
        return 0;
    }

    /* Link rates 4 and 5 (1080 and 2160 MHz) need the 8640 MHz oscillator */
    Rate = DPLL_CTRL1_LINK_RATE(Ctrl1);
    if (Rate > 5)
        return 0;
    return Clocks[Rate >= 4][CDCLK_FREQ_SEL(IgfxRead(Hw, CDCLK_CTL))];
}

/*
 * The firmware states this driver takes over: those in which its mode sets were
 * seen to work on a real board. Each needs a row of its own, also when the code
 * of this file handles more.
 */
static const struct
{
    ULONG Pipe, Port, Pll, Mode;
} ProvenStates[] =
{
    { 0, 2, 1, TRANS_DDI_MODE_HDMI },   /* Pipe A, DDI C, DPLL 1: UHD Graphics 630 on an ASUS PRIME Z370-P */
};

static IGFX_STATUS
CheckProven(
    _In_ PIGFX_HW Hw,
    _In_ ULONG Mode)
{
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(ProvenStates); i++)
    {
        if (ProvenStates[i].Pipe == Hw->Pipe && ProvenStates[i].Port == Hw->Port &&
            ProvenStates[i].Pll == Hw->Pll && ProvenStates[i].Mode == Mode)
        {
            return IgfxOk;
        }
    }
    return (Mode == TRANS_DDI_MODE_DVI) ? IgfxDviNotProven : IgfxNotProven;
}

/*
 * Finds the pipe, port and PLL the firmware uses and saves its mode. Only
 * reads. Fails if the state is not one the rest of this file can handle.
 */
IGFX_STATUS
IgfxReadFirmwareState(
    _Inout_ PIGFX_HW Hw)
{
    ULONG Wells, Value, Mode, i, Pipes = 0;
    IGFX_STATUS Status;

    Hw->FirmwareActive = FALSE;

    Wells = IgfxRead(Hw, PWR_WELL_CTL1);
    if (!(Wells & PWR_WELL_STATE(PW_IDX_PW_1)) || !(Wells & PWR_WELL_STATE(PW_IDX_PW_2)))
        return IgfxPowerWellOff;
    if (!(IgfxRead(Hw, DBUF_CTL) & DBUF_POWER_STATE))
        return IgfxDisplayBufferOff;
    Hw->CdClock = ReadCdClock(Hw);
    if (Hw->CdClock == 0)
        return IgfxCdclkOff;

    if (IgfxRead(Hw, TRANSCONF_EDP) & TRANSCONF_ENABLE)
        return IgfxEdpTranscoder;
    for (i = 0; i < 3; i++)
    {
        if (IgfxRead(Hw, TRANS(TRANSCONF, i)) & TRANSCONF_ENABLE)
        {
            Hw->Pipe = i;
            Pipes++;
        }
    }
    if (Pipes == 0)
        return IgfxNoActivePipe;
    if (Pipes > 1)
        return IgfxSeveralPipes;

    Value = IgfxRead(Hw, TRANS(TRANS_DDI_FUNC_CTL, Hw->Pipe));
    Mode = Value & TRANS_DDI_MODE_MASK;
    if (!(Value & TRANS_DDI_FUNC_ENABLE) || (Value & TRANS_DDI_BPC_MASK) ||
        (Mode != TRANS_DDI_MODE_HDMI && Mode != TRANS_DDI_MODE_DVI))
    {
        return IgfxNotHdmi;
    }
    Hw->Port = TRANS_DDI_PORT(Value);
    if (Hw->Port < 1 || Hw->Port > 3)
        return IgfxBadPort;
    if (!(Wells & PWR_WELL_STATE(PW_IDX_DDI(Hw->Port))))
        return IgfxPowerWellOff;

    Hw->PortBits = IgfxRead(Hw, DDI_BUF_CTL(Hw->Port));
    if (!(Hw->PortBits & DDI_BUF_CTL_ENABLE))
        return IgfxPortOff;
    for (i = 0; i < 5; i++)
    {
        if (i != Hw->Port && (IgfxRead(Hw, DDI_BUF_CTL(i)) & DDI_BUF_CTL_ENABLE))
            return IgfxOtherPortOn;
    }

    Value = IgfxRead(Hw, DPLL_CTRL2);
    Hw->Pll = (Value & DPLL_CTRL2_DDI_CLK_SEL_MASK(Hw->Port)) >> DPLL_CTRL2_DDI_CLK_SEL_SHIFT(Hw->Port);
    if ((Value & DPLL_CTRL2_DDI_CLK_OFF(Hw->Port)) || Hw->Pll == 0)
        return IgfxBadPll;  /* DPLL 0 has no HDMI mode and drives the core clock */
    Status = CheckProven(Hw, Mode);
    if (Status != IgfxOk)
        return Status;
    if (!(IgfxRead(Hw, PllControl(Hw->Pll)) & LCPLL_PLL_ENABLE) ||
        !(IgfxRead(Hw, DPLL_STATUS) & DPLL_LOCK(Hw->Pll)))
    {
        return IgfxPllNotLocked;
    }

    ReadState(Hw, &Hw->Firmware);

    Value = Hw->Firmware.PlaneCtl;
    if (!(Value & PLANE_CTL_ENABLE) || (Value & PLANE_CTL_FORMAT_MASK) != PLANE_CTL_FORMAT_XRGB_8888 ||
        (Value & PLANE_CTL_TILED_MASK) || (Value & PLANE_CTL_ROTATE_MASK) ||
        Hw->Firmware.PlaneOffset != 0 || (Hw->Firmware.PlaneStride & PLANE_STRIDE_MASK) == 0)
    {
        return IgfxPlaneNotUsable;
    }
    for (i = 1; i < 3; i++)
    {
        if (IgfxRead(Hw, TRANS(PLANE_CTL + i * 0x100, Hw->Pipe)) & PLANE_CTL_ENABLE)
            return IgfxOtherPlaneOn;
    }

    Hw->FirmwareActive = TRUE;
    return IgfxOk;
}

/* THE EDID *******************************************************************/

static IGFX_STATUS
GmbusWait(
    _In_ PIGFX_HW Hw,
    _In_ ULONG Status)
{
    ULONG Value, Waited;

    for (Waited = 0; Waited < 50 * MS; Waited += 20)
    {
        Value = IgfxRead(Hw, GMBUS2);
        if (Value & GMBUS_NAK)
            return IgfxNoEdid;
        if (Value & Status)
            return IgfxOk;
        IgfxStall(Hw, 20);
    }
    return IgfxNoEdid;
}

/* Reads one block of the EDID: device 0x50, the block's offset as the index */
static IGFX_STATUS
GmbusReadBlock(
    _In_ PIGFX_HW Hw,
    _In_ ULONG Pin,
    _In_ ULONG Index,
    _Out_writes_bytes_(IGFX_EDID_BLOCK) PUCHAR Buffer)
{
    IGFX_STATUS Status = IgfxOk;
    ULONG i, Value;

    IgfxWrite(Hw, GMBUS4, 0);
    IgfxWrite(Hw, GMBUS0, GMBUS_RATE_100KHZ | Pin);
    IgfxWrite(Hw, GMBUS1, GMBUS_SW_RDY | GMBUS_CYCLE_WAIT | GMBUS_CYCLE_INDEX |
                          (IGFX_EDID_BLOCK << GMBUS_BYTE_COUNT_SHIFT) | (Index << GMBUS_INDEX_SHIFT) |
                          (0x50 << GMBUS_ADDR_SHIFT) | GMBUS_READ);

    for (i = 0; i < IGFX_EDID_BLOCK && Status == IgfxOk; i += 4)
    {
        Status = GmbusWait(Hw, GMBUS_HW_RDY);
        if (Status != IgfxOk)
            break;
        Value = IgfxRead(Hw, GMBUS3);
        Buffer[i] = (UCHAR)Value;
        Buffer[i + 1] = (UCHAR)(Value >> 8);
        Buffer[i + 2] = (UCHAR)(Value >> 16);
        Buffer[i + 3] = (UCHAR)(Value >> 24);
    }

    if (Status == IgfxOk)
        Status = GmbusWait(Hw, GMBUS_HW_WAIT_PHASE);

    if (Status == IgfxOk)
    {
        IgfxWrite(Hw, GMBUS1, GMBUS_CYCLE_STOP | GMBUS_SW_RDY);
        WaitFor(Hw, GMBUS2, GMBUS_ACTIVE, 0, 10 * MS);
    }
    else
    {
        /* Let the bus come to rest, then clear the error */
        WaitFor(Hw, GMBUS2, GMBUS_ACTIVE, 0, 10 * MS);
        IgfxWrite(Hw, GMBUS1, GMBUS_SW_CLR_INT);
        IgfxWrite(Hw, GMBUS1, 0);
    }
    IgfxWrite(Hw, GMBUS0, 0);
    return Status;
}

/* Reads up to two blocks of the EDID of the monitor at the port */
IGFX_STATUS
IgfxReadEdid(
    _In_ PIGFX_HW Hw,
    _In_ USHORT PchId,
    _Out_writes_bytes_(IGFX_EDID_MAX) PUCHAR Edid,
    _Out_ PULONG Length)
{
    /* The pin pair of DDI B, C and D */
    static const UCHAR SptPins[3] = { 5, 4, 6 };
    static const UCHAR CnpPins[3] = { 1, 2, 4 };
    IGFX_STATUS Status = IgfxNoEdid;
    ULONG Pin, Gate, Try;

    *Length = 0;
    switch (PchId & PCH_DEVICE_ID_MASK)
    {
        case PCH_SPT_DEVICE_ID_TYPE:
        case PCH_KBP_DEVICE_ID_TYPE:
            Pin = SptPins[Hw->Port - 1];
            break;
        case PCH_CNP_DEVICE_ID_TYPE:
            Pin = CnpPins[Hw->Port - 1];
            break;
        default:
            return IgfxNoEdid;
    }

    /* The controller must not lose its clock during a transfer */
    Gate = IgfxRead(Hw, SOUTH_DSPCLK_GATE_D);
    IgfxWrite(Hw, SOUTH_DSPCLK_GATE_D, Gate | PCH_GMBUSUNIT_CLOCK_GATE_DISABLE);

    for (Try = 0; Try < 3; Try++)
    {
        Status = GmbusReadBlock(Hw, Pin, 0, Edid);
        if (Status == IgfxOk && !IgfxEdidBlockValid(Edid, TRUE))
            Status = IgfxBadEdid;
        if (Status == IgfxOk)
            break;
    }

    if (Status == IgfxOk)
    {
        *Length = IGFX_EDID_BLOCK;
        for (Try = 0; Edid[126] != 0 && Try < 3; Try++)
        {
            if (GmbusReadBlock(Hw, Pin, IGFX_EDID_BLOCK, Edid + IGFX_EDID_BLOCK) == IgfxOk &&
                IgfxEdidBlockValid(Edid + IGFX_EDID_BLOCK, FALSE))
            {
                *Length = 2 * IGFX_EDID_BLOCK;
                break;
            }
        }
    }

    IgfxWrite(Hw, SOUTH_DSPCLK_GATE_D, Gate);
    return Status;
}

/* SETTING A MODE *************************************************************/

/* Turns everything off that a mode set changes, from the plane to the PLL. Goes on after a timeout. */
static IGFX_STATUS
Disable(
    _In_ PIGFX_HW Hw)
{
    IGFX_STATUS Status = IgfxOk;
    ULONG Pipe = Hw->Pipe, Port = Hw->Port, i;

    IgfxWrite(Hw, TRANS(CURCNTR, Pipe), 0);
    IgfxWrite(Hw, TRANS(CURBASE, Pipe), 0);
    IgfxWrite(Hw, TRANS(PLANE_CTL, Pipe), 0);
    IgfxWrite(Hw, TRANS(PLANE_SURF, Pipe), 0);
    if (IgfxRead(Hw, TRANS(TRANSCONF, Pipe)) & TRANSCONF_ENABLE)
    {
        WaitFrame(Hw);
        Modify(Hw, TRANS(TRANSCONF, Pipe), TRANSCONF_ENABLE, 0);
    }
    if (!WaitFor(Hw, TRANS(TRANSCONF, Pipe), TRANSCONF_STATE_ENABLE, 0, 100 * MS))
        Status = IgfxPipeStillOn;

    Modify(Hw, TRANS(TRANS_DDI_FUNC_CTL, Pipe), TRANS_DDI_FUNC_ENABLE | TRANS_DDI_PORT_MASK | TRANS_DDI_MODE_MASK, 0);

    for (i = 0; i < ScalerCount(Hw); i++)
    {
        IgfxWrite(Hw, PS_CTRL(Pipe, i), 0);
        IgfxWrite(Hw, PS_WIN_POS(Pipe, i), 0);
        IgfxWrite(Hw, PS_WIN_SZ(Pipe, i), 0);
    }

    Modify(Hw, TRANS(VIDEO_DIP_CTL, Pipe), VIDEO_DIP_ENABLE_ALL, 0);
    IgfxWrite(Hw, TRANS_CLK_SEL(Pipe), 0);

    Modify(Hw, DDI_BUF_CTL(Port), DDI_BUF_CTL_ENABLE, 0);
    if (!WaitFor(Hw, DDI_BUF_CTL(Port), DDI_BUF_IS_IDLE, DDI_BUF_IS_IDLE, 1 * MS) && Status == IgfxOk)
        Status = IgfxPortNotIdle;

    Modify(Hw, DPLL_CTRL2, 0, DPLL_CTRL2_DDI_CLK_OFF(Port));
    Modify(Hw, PllControl(Hw->Pll), LCPLL_PLL_ENABLE, 0);
    (void)IgfxRead(Hw, PllControl(Hw->Pll));

    return Status;
}

static VOID
WriteInfoframes(
    _In_ PIGFX_HW Hw,
    _In_ const IGFX_STATE *State)
{
    ULONG i;

    /* All data registers are written, so that the error correction codes are computed */
    Modify(Hw, TRANS(VIDEO_DIP_CTL, Hw->Pipe), VIDEO_DIP_ENABLE_ALL, 0);
    for (i = 0; i < VIDEO_DIP_DATA_DWORDS; i++)
        IgfxWrite(Hw, TRANS(VIDEO_DIP_AVI_DATA + i * 4, Hw->Pipe), State->Avi[i]);
    for (i = 0; i < VIDEO_DIP_DATA_DWORDS; i++)
        IgfxWrite(Hw, TRANS(VIDEO_DIP_VS_DATA + i * 4, Hw->Pipe), State->Vendor[i]);
    IgfxWrite(Hw, TRANS(VIDEO_DIP_CTL, Hw->Pipe), State->DipCtl);
}

static VOID
WritePlane(
    _In_ PIGFX_HW Hw,
    _In_ const IGFX_STATE *State)
{
    ULONG Pipe = Hw->Pipe;

    IgfxWrite(Hw, TRANS(PLANE_STRIDE, Pipe), State->PlaneStride);
    IgfxWrite(Hw, TRANS(PLANE_POS, Pipe), State->PlanePos);
    IgfxWrite(Hw, TRANS(PLANE_SIZE, Pipe), State->PlaneSize);
    IgfxWrite(Hw, TRANS(PLANE_KEYVAL, Pipe), State->PlaneKeyVal);
    IgfxWrite(Hw, TRANS(PLANE_KEYMSK, Pipe), State->PlaneKeyMsk);
    IgfxWrite(Hw, TRANS(PLANE_KEYMAX, Pipe), State->PlaneKeyMax);
    IgfxWrite(Hw, TRANS(PLANE_OFFSET, Pipe), State->PlaneOffset);
    IgfxWrite(Hw, TRANS(PLANE_AUX_DIST, Pipe), State->PlaneAuxDist);
    IgfxWrite(Hw, TRANS(PLANE_AUX_OFFSET, Pipe), State->PlaneAuxOffset);

    /* The address arms all of them */
    IgfxWrite(Hw, TRANS(PLANE_CTL, Pipe), State->PlaneCtl);
    IgfxWrite(Hw, TRANS(PLANE_SURF, Pipe), State->PlaneSurf);

    IgfxWrite(Hw, TRANS(CURCNTR, Pipe), State->CurCntr);
    IgfxWrite(Hw, TRANS(CURBASE, Pipe), State->CurBase);
}

/* Starts a mode after Disable. Stops at the first step that fails. */
static IGFX_STATUS
Enable(
    _In_ PIGFX_HW Hw,
    _In_ const IGFX_STATE *State)
{
    ULONG Pipe = Hw->Pipe, Port = Hw->Port, Pll = Hw->Pll, Chicken, i;

    /* PLL */
    Modify(Hw, DPLL_CTRL1, DPLL_CTRL1_MASK << DPLL_CTRL1_SHIFT(Pll), State->PllCtrl1 << DPLL_CTRL1_SHIFT(Pll));
    IgfxWrite(Hw, DPLL_CFGCR1(Pll), State->PllCfgCr1);
    IgfxWrite(Hw, DPLL_CFGCR2(Pll), State->PllCfgCr2);
    (void)IgfxRead(Hw, DPLL_CTRL1);
    (void)IgfxRead(Hw, DPLL_CFGCR1(Pll));
    (void)IgfxRead(Hw, DPLL_CFGCR2(Pll));
    Modify(Hw, PllControl(Pll), 0, LCPLL_PLL_ENABLE);
    if (!WaitFor(Hw, DPLL_STATUS, DPLL_LOCK(Pll), DPLL_LOCK(Pll), 5 * MS))
        return IgfxPllLockTimeout;

    /* Port clock, and the port clock to the transcoder */
    Modify(Hw, DPLL_CTRL2, DPLL_CTRL2_DDI_CLK_OFF(Port) | DPLL_CTRL2_DDI_CLK_SEL_MASK(Port),
           (Pll << DPLL_CTRL2_DDI_CLK_SEL_SHIFT(Port)) | DPLL_CTRL2_DDI_SEL_OVERRIDE(Port));
    IgfxWrite(Hw, TRANS_CLK_SEL(Pipe), TRANS_CLK_SEL_PORT(Port));

    WriteInfoframes(Hw, State);

    /* Pipe and transcoder */
    IgfxWrite(Hw, TRANS(PIPESRC, Pipe), State->PipeSrc);
    IgfxWrite(Hw, TRANS(PIPE_MISC, Pipe), State->PipeMisc);
    IgfxWrite(Hw, TRANS(TRANS_VSYNCSHIFT, Pipe), State->VSyncShift);
    for (i = 0; i < RTL_NUMBER_OF(State->Timings); i++)
        IgfxWrite(Hw, TRANS(TRANS_HTOTAL + i * 4, Pipe), State->Timings[i]);
    IgfxWrite(Hw, TRANS(TRANS_MULT, Pipe), State->Mult);
    IgfxWrite(Hw, TRANS(TRANSCONF, Pipe), State->TransConf);

    /* Colour conversion; 7 and 11 are not registers. The mode arms the others, so it is the last. */
    for (i = 0; i < PIPE_CSC_REGISTERS; i++)
    {
        if (i != PIPE_CSC_MODE && i != 7 && i != 11)
            IgfxWrite(Hw, PIPE_CSC(Pipe) + i * 4, State->Csc[i]);
    }
    IgfxWrite(Hw, PIPE_CSC(Pipe) + PIPE_CSC_MODE * 4, State->Csc[PIPE_CSC_MODE]);

    /* The size arms the panel fitter */
    for (i = 0; i < ScalerCount(Hw); i++)
    {
        IgfxWrite(Hw, PS_CTRL(Pipe, i), State->PsCtrl[i]);
        IgfxWrite(Hw, PS_WIN_POS(Pipe, i), State->PsPos[i]);
        IgfxWrite(Hw, PS_WIN_SZ(Pipe, i), State->PsSize[i]);
    }

    /* Display buffer and watermarks; armed by the addresses of plane and cursor */
    IgfxWrite(Hw, WM_LINETIME(Pipe), State->LineTime);
    for (i = 0; i < WM_LEVELS; i++)
    {
        IgfxWrite(Hw, TRANS(PLANE_WM + i * 4, Pipe), State->PlaneWm[i]);
        IgfxWrite(Hw, TRANS(CUR_WM + i * 4, Pipe), State->CurWm[i]);
    }
    IgfxWrite(Hw, TRANS(PLANE_WM_TRANS, Pipe), State->PlaneWmTrans);
    IgfxWrite(Hw, TRANS(PLANE_BUF_CFG, Pipe), State->PlaneBufCfg);
    IgfxWrite(Hw, TRANS(PLANE_NV12_BUF_CFG, Pipe), State->PlaneNv12BufCfg);
    IgfxWrite(Hw, TRANS(CUR_BUF_CFG, Pipe), State->CurBufCfg);

    IgfxWrite(Hw, TRANS(TRANS_DDI_FUNC_CTL, Pipe), State->FuncCtl);
    Modify(Hw, TRANS(TRANSCONF, Pipe), 0, TRANSCONF_ENABLE);
    (void)IgfxRead(Hw, TRANS(TRANSCONF, Pipe));

    /*
     * Port. The voltage swing of HDMI is entry 9 of the port's buffer
     * translations; the firmware put there what the board needs. The pulse
     * makes the port take it (display workaround 1143). The bits are in a
     * transcoder's register, but belong to the port.
     */
    Chicken = IgfxRead(Hw, CHICKEN_TRANS_BY_PORT(Port)) | DDI_TRAINING_OVERRIDE_ENABLE | DDI_TRAINING_OVERRIDE_VALUE;
    IgfxWrite(Hw, CHICKEN_TRANS_BY_PORT(Port), Chicken);
    (void)IgfxRead(Hw, CHICKEN_TRANS_BY_PORT(Port));
    IgfxStall(Hw, 1);
    IgfxWrite(Hw, CHICKEN_TRANS_BY_PORT(Port), Chicken & ~(DDI_TRAINING_OVERRIDE_ENABLE | DDI_TRAINING_OVERRIDE_VALUE));

    IgfxWrite(Hw, DDI_BUF_CTL(Port), (Hw->PortBits & ~DDI_BUF_IS_IDLE) | DDI_BUF_CTL_ENABLE);
    if (!WaitFor(Hw, DDI_BUF_CTL(Port), DDI_BUF_IS_IDLE, 0, 1 * MS))
        return IgfxPortNotActive;

    if (!WaitFrame(Hw))
        return IgfxNoFrames;
    WritePlane(Hw, State);
    if (!WaitFrame(Hw) || !WaitFrame(Hw))
        return IgfxNoFrames;

    return IgfxOk;
}

/* Does the mode run as it was set? Checks the refresh rate (so the PLL), the plane, and that its data comes in time. */
static IGFX_STATUS
Verify(
    _In_ PIGFX_HW Hw,
    _In_ const IGFX_STATE *State)
{
    ULONG Pipe = Hw->Pipe, Mask, Underrun, First, Frame, Try;
    ULONGLONG Start, Elapsed;
    BOOLEAN CheckUnderrun, Frames = TRUE, RateOk = FALSE;

    /* The event is latched only while it is unmasked; it stays disabled as an interrupt */
    Mask = IgfxRead(Hw, DE_PIPE_IMR(Pipe));
    CheckUnderrun = !(IgfxRead(Hw, DE_PIPE_IER(Pipe)) & PIPE_FIFO_UNDERRUN);
    if (CheckUnderrun)
    {
        IgfxWrite(Hw, DE_PIPE_IMR(Pipe), Mask & ~PIPE_FIFO_UNDERRUN);
        IgfxWrite(Hw, DE_PIPE_IIR(Pipe), PIPE_FIFO_UNDERRUN);
        IgfxWrite(Hw, DE_PIPE_IIR(Pipe), PIPE_FIFO_UNDERRUN);
    }

    /*
     * The thread can lose the processor at any point: frames that pass then are
     * in the counter, but the time at either end can be off. So try again.
     */
    for (Try = 0; Try < 8 && !RateOk; Try++)
    {
        Frames = WaitFrame(Hw);
        Start = IgfxMicroseconds(Hw);
        First = IgfxRead(Hw, TRANS(PIPE_FRMCOUNT, Pipe));
        for (Frame = 0; Frame < 6 && Frames; Frame++)
            Frames = WaitFrame(Hw);
        if (!Frames)
            break;

        Elapsed = IgfxMicroseconds(Hw) - Start;
        Frame = IgfxRead(Hw, TRANS(PIPE_FRMCOUNT, Pipe)) - First;
        Hw->MeasuredMilliHz = Elapsed ? (ULONG)(Frame * 1000000000ULL / Elapsed) : 0;

        RateOk = State->RefreshMilliHz == 0 ||
                 (Hw->MeasuredMilliHz >= State->RefreshMilliHz / 20 * 19 &&
                  Hw->MeasuredMilliHz <= State->RefreshMilliHz / 20 * 21);
    }

    Underrun = IgfxRead(Hw, DE_PIPE_IIR(Pipe)) & PIPE_FIFO_UNDERRUN;
    if (CheckUnderrun)
        IgfxWrite(Hw, DE_PIPE_IMR(Pipe), Mask);

    if (!Frames)
        return IgfxNoFrames;
    if (!RateOk)
        return IgfxWrongRefresh;
    if ((IgfxRead(Hw, TRANS(PLANE_SURFLIVE, Pipe)) ^ State->PlaneSurf) & PLANE_SURF_ADDR_MASK)
        return IgfxPlaneNotLive;
    if (CheckUnderrun && Underrun)
        return IgfxUnderrun;
    return IgfxOk;
}

/* Sets the firmware's mode again */
IGFX_STATUS
IgfxRestoreFirmware(
    _Inout_ PIGFX_HW Hw)
{
    IGFX_STATUS Status;

    /* Whatever an earlier attempt left: the sequence starts with everything off */
    Disable(Hw);
    Status = Enable(Hw, &Hw->Firmware);
    Hw->FirmwareActive = (Status == IgfxOk);
    return Status;
}

/* Checks and measures the firmware's mode, after IgfxRestoreFirmware has set it */
IGFX_STATUS
IgfxCheckFirmware(
    _Inout_ PIGFX_HW Hw)
{
    return Verify(Hw, &Hw->Firmware);
}

/* Sets a mode and checks that it runs. If it does not, the caller has to set the firmware's mode again. */
IGFX_STATUS
IgfxSetState(
    _Inout_ PIGFX_HW Hw,
    _In_ const IGFX_STATE *State)
{
    IGFX_STATUS Status;

    Hw->FirmwareActive = FALSE;
    Hw->MeasuredMilliHz = 0;

    Status = Disable(Hw);
    if (Status == IgfxOk)
    {
        /* Give the monitor time to see that the signal is gone */
        IgfxStall(Hw, 100 * MS);
        Status = Enable(Hw, State);
    }
    if (Status == IgfxOk)
        Status = Verify(Hw, State);
    return Status;
}

/* THE LOG ********************************************************************/

/* Writes pairs of offset and value of the registers that matter here, returns the number of pairs */
ULONG
IgfxDumpRegisters(
    _In_ PIGFX_HW Hw,
    _Out_writes_(Count * 2) PULONG Pairs,
    _In_ ULONG Count)
{
    static const struct
    {
        ULONG First;
        USHORT Registers;
        USHORT Stride;      /* From pipe A to pipe B, 0 for a register that is not of a pipe */
    } Ranges[] =
    {
        { PWR_WELL_CTL1, 2, 0 }, { DBUF_CTL, 1, 0 }, { CDCLK_CTL, 1, 0 }, { LCPLL1_CTL, 2, 0 },
        { WRPLL_CTL1, 1, 0 }, { WRPLL_CTL2, 1, 0 }, { DPLL_CFGCR1(1), 9, 0 }, { TRANS_CLK_SEL(0), 3, 0 },
        { CHICKEN_TRANS_BY_PORT(1), 3, 0 }, { 0x6C00C, 1, 0 }, { STOLEN_RESERVED, 1, 0 },
        { DPFC_CB_BASE, 3, 0 },
        { DDI_BUF_CTL(0), 1, 0 }, { DDI_BUF_CTL(1), 1, 0 }, { DDI_BUF_CTL(2), 1, 0 }, { DDI_BUF_CTL(3), 1, 0 },
        { DDI_BUF_CTL(4), 1, 0 }, { 0x64EA8, 2, 0 }, { 0x64F08, 2, 0 }, { 0x64F68, 2, 0 },  /* Entry 9 of B, C, D */
        { TRANSCONF_EDP, 1, 0 }, { SOUTH_DSPCLK_GATE_D, 1, 0 }, { WM_LINETIME(0), 3, 0 },
        { TRANS_HTOTAL, 12, 0x1000 }, { TRANS_DDI_FUNC_CTL, 1, 0x1000 }, { VIDEO_DIP_CTL, 1, 0x1000 },
        { VIDEO_DIP_AVI_DATA, 5, 0x1000 }, { PIPEDSL, 1, 0x1000 }, { TRANSCONF, 1, 0x1000 }, { PIPE_MISC, 5, 0x1000 },
        { CURCNTR, 2, 0x1000 }, { PLANE_CTL, 12, 0x1000 }, { PLANE_CTL + 0x100, 1, 0x1000 },
        { PLANE_CTL + 0x200, 1, 0x1000 }, { PLANE_WM, 16, 0x1000 }, { CUR_BUF_CFG, 1, 0x1000 },
        { DE_PIPE_IMR(0) - 4, 4, 0x10 }, { PS_WIN_POS(0, 0), 5, 0x800 }, { PS_WIN_POS(0, 1), 5, 0x800 },
        { PIPE_CSC(0), PIPE_CSC_REGISTERS, 0x100 }, { 0x4A480, 1, 0x800 },   /* Colour conversion, gamma mode */
    };
    ULONG r, p, i, Offset, Used = 0;

    for (r = 0; r < RTL_NUMBER_OF(Ranges); r++)
    {
        for (p = 0; p < (Ranges[r].Stride ? 3 : 1); p++)
        {
            for (i = 0; i < Ranges[r].Registers && Used < Count; i++)
            {
                Offset = Ranges[r].First + p * Ranges[r].Stride + i * 4;
                Pairs[Used * 2] = Offset;
                Pairs[Used * 2 + 1] = IgfxRead(Hw, Offset);
                Used++;
            }
        }
    }
    return Used;
}
