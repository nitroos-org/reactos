/* SPDX-License-Identifier: MIT */
/*
 * PROJECT:     ReactOS Intel Graphics Mode-Setting Miniport Driver
 * PURPOSE:     Modes of the monitor, from its EDID
 * COPYRIGHT:   Copyright (c) 2006 Luc Verhaegen (quirks list)
 *              Copyright (c) 2007-2008 Intel Corporation, Jesse Barnes <jesse.barnes@intel.com>
 *              Copyright 2010 Red Hat, Inc.
 *              Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Origin: the timing tables come from Linux 6.12.63, drivers/gpu/drm/drm_edid.c.
 * The parser follows the layout VESA E-EDID 1.4, CTA-861 and HDMI 1.4 define.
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

/* The EDID is input from outside the machine: every read stays inside the block whose checksum was verified */

#define MODE(Clock, Hd, Hs, He, Ht, Vd, Vs, Ve, Vt, HPos, VPos, Vic, HdmiVic) \
    { Clock, Hd, Hs, He, Ht, Vd, Vs, Ve, Vt, HPos, VPos, Vic, HdmiVic }

/* Monitor timings (VESA DMT) at 60 Hz, for established and standard timings */
static const IGFX_MODE DmtModes[] =
{
    MODE( 25175,  640,  656,  752,  800,  480,  490,  492,  525, 0, 0, 0, 0),
    MODE( 40000,  800,  840,  968, 1056,  600,  601,  605,  628, 1, 1, 0, 0),
    MODE( 65000, 1024, 1048, 1184, 1344,  768,  771,  777,  806, 0, 0, 0, 0),
    MODE( 74250, 1280, 1390, 1430, 1650,  720,  725,  730,  750, 1, 1, 0, 0),
    MODE( 83500, 1280, 1352, 1480, 1680,  800,  803,  809,  831, 0, 1, 0, 0),
    MODE(108000, 1280, 1376, 1488, 1800,  960,  961,  964, 1000, 1, 1, 0, 0),
    MODE(108000, 1280, 1328, 1440, 1688, 1024, 1025, 1028, 1066, 1, 1, 0, 0),
    MODE(106500, 1440, 1520, 1672, 1904,  900,  903,  909,  934, 0, 1, 0, 0),
    MODE(108000, 1600, 1624, 1704, 1800,  900,  901,  904, 1000, 1, 1, 0, 0),
    MODE(162000, 1600, 1664, 1856, 2160, 1200, 1201, 1204, 1250, 1, 1, 0, 0),
    MODE(146250, 1680, 1784, 1960, 2240, 1050, 1053, 1059, 1089, 0, 1, 0, 0),
    MODE(148500, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125, 1, 1, 16, 0),
    MODE(154000, 1920, 1968, 2000, 2080, 1200, 1203, 1209, 1235, 1, 0, 0, 0),
};

/* Television timings (CTA-861): the ones of use to a desktop. 4K above 30 Hz is beyond the port. */
static const IGFX_MODE CtaModes[] =
{
    MODE( 25175,  640,  656,  752,  800,  480,  490,  492,  525, 0, 0, 1, 0),
    MODE( 74250, 1280, 1390, 1430, 1650,  720,  725,  730,  750, 1, 1, 4, 0),
    MODE(148500, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125, 1, 1, 16, 0),
    MODE(148500, 1920, 2448, 2492, 2640, 1080, 1084, 1089, 1125, 1, 1, 31, 0),
    MODE(297000, 3840, 5116, 5204, 5500, 2160, 2168, 2178, 2250, 1, 1, 93, 3),
    MODE(297000, 3840, 4896, 4984, 5280, 2160, 2168, 2178, 2250, 1, 1, 94, 2),
    MODE(297000, 3840, 4016, 4104, 4400, 2160, 2168, 2178, 2250, 1, 1, 95, 1),
};

static const UCHAR EdidHeader[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };

#define DESKTOP_RATE        50      /* Hz. The rates below it are those of films and of television frames. */

#define CTA_BLOCK_VIDEO     2
#define CTA_BLOCK_VENDOR    3
#define CTA_BLOCK_EXTENDED  7
#define CTA_EXTENDED_VIDEO_CAPABILITY   0

BOOLEAN
IgfxEdidBlockValid(
    _In_reads_bytes_(IGFX_EDID_BLOCK) const UCHAR *Block,
    _In_ BOOLEAN Base)
{
    UCHAR Sum = 0;
    ULONG i;

    for (i = 0; i < IGFX_EDID_BLOCK; i++)
        Sum += Block[i];
    if (Sum != 0)
        return FALSE;

    for (i = 0; Base && i < sizeof(EdidHeader); i++)
    {
        if (Block[i] != EdidHeader[i])
            return FALSE;
    }
    return !Base || Block[18] == 1;
}

/* Is the mode sound, and something the pipe can show? */
static BOOLEAN
ModeUsable(
    _In_ const IGFX_MODE *Mode)
{
    ULONG MilliHz = IgfxModeMilliHz(Mode), CfgCr1, CfgCr2;

    return Mode->HDisplay >= 640 && Mode->HDisplay <= 4096 && Mode->HDisplay % 2 == 0 &&
           Mode->VDisplay >= 480 && Mode->VDisplay <= 4096 &&
           Mode->HSyncStart >= Mode->HDisplay && Mode->HSyncEnd > Mode->HSyncStart &&
           Mode->HTotal >= Mode->HSyncEnd && Mode->HTotal > Mode->HDisplay && Mode->HTotal <= 8192 &&
           Mode->VSyncStart >= Mode->VDisplay && Mode->VSyncEnd > Mode->VSyncStart &&
           Mode->VTotal >= Mode->VSyncEnd && Mode->VTotal > Mode->VDisplay && Mode->VTotal <= 8192 &&
           MilliHz >= 22000 && MilliHz <= 250000 &&
           IgfxComputePll(Mode->Clock, &CfgCr1, &CfgCr2);
}

/*
 * Adds a mode unless it is unusable, too fast, or the list has one of this size
 * and rate. A television timing replaces another one: its code tells the sink
 * exactly what it gets.
 */
static VOID
AddMode(
    _Inout_ PIGFX_SINK Sink,
    _In_ const IGFX_MODE *Mode)
{
    ULONG i;

    if (!ModeUsable(Mode) || Mode->Clock > Sink->MaxClock || Sink->ModeCount >= IGFX_MAX_MODES)
        return;

    for (i = 0; i < Sink->ModeCount; i++)
    {
        if (Sink->Modes[i].HDisplay == Mode->HDisplay && Sink->Modes[i].VDisplay == Mode->VDisplay &&
            (IgfxModeMilliHz(&Sink->Modes[i]) + 500) / 1000 == (IgfxModeMilliHz(Mode) + 500) / 1000)
        {
            if (Mode->Vic != 0 && Sink->Modes[i].Vic == 0)
                Sink->Modes[i] = *Mode;
            return;
        }
    }
    Sink->Modes[Sink->ModeCount++] = *Mode;
}

static VOID
AddDmtMode(
    _Inout_ PIGFX_SINK Sink,
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(DmtModes); i++)
    {
        if (DmtModes[i].HDisplay == Width && DmtModes[i].VDisplay == Height)
            AddMode(Sink, &DmtModes[i]);
    }
}

/* An 18 byte descriptor: a timing if it starts with a clock */
static VOID
AddDetailedTiming(
    _Inout_ PIGFX_SINK Sink,
    _In_reads_bytes_(18) const UCHAR *d)
{
    ULONG HDisplay, HBlank, HOffset, HWidth, VDisplay, VBlank, VOffset, VWidth, i;
    IGFX_MODE Mode = { 0 };

    Mode.Clock = (d[0] | ((ULONG)d[1] << 8)) * 10;
    if (Mode.Clock == 0 || (d[17] & 0x80))
        return;     /* Another descriptor, or an interlaced mode */

    HDisplay = d[2] | ((d[4] & 0xF0UL) << 4);
    HBlank = d[3] | ((d[4] & 0x0FUL) << 8);
    VDisplay = d[5] | ((d[7] & 0xF0UL) << 4);
    VBlank = d[6] | ((d[7] & 0x0FUL) << 8);
    HOffset = d[8] | ((d[11] & 0xC0UL) << 2);
    HWidth = d[9] | ((d[11] & 0x30UL) << 4);
    VOffset = (d[10] >> 4) | ((d[11] & 0x0CUL) << 2);
    VWidth = (d[10] & 0x0F) | ((d[11] & 0x03UL) << 4);

    /* All sums fit: no field has more than 12 bits */
    Mode.HDisplay = (USHORT)HDisplay;
    Mode.HSyncStart = (USHORT)(HDisplay + HOffset);
    Mode.HSyncEnd = (USHORT)(HDisplay + HOffset + HWidth);
    Mode.HTotal = (USHORT)(HDisplay + HBlank);
    Mode.VDisplay = (USHORT)VDisplay;
    Mode.VSyncStart = (USHORT)(VDisplay + VOffset);
    Mode.VSyncEnd = (USHORT)(VDisplay + VOffset + VWidth);
    Mode.VTotal = (USHORT)(VDisplay + VBlank);

    /* The polarities are given for a digital separate sync only */
    if ((d[17] & 0x18) == 0x18)
    {
        Mode.VSyncPositive = (d[17] & 0x04) != 0;
        Mode.HSyncPositive = (d[17] & 0x02) != 0;
    }

    /* The sink must be told if this is a television timing */
    for (i = 0; i < RTL_NUMBER_OF(CtaModes); i++)
    {
        if (CtaModes[i].HDisplay == Mode.HDisplay && CtaModes[i].VDisplay == Mode.VDisplay &&
            CtaModes[i].HTotal == Mode.HTotal && CtaModes[i].VTotal == Mode.VTotal &&
            CtaModes[i].Clock == Mode.Clock)
        {
            Mode.Vic = CtaModes[i].Vic;
            Mode.HdmiVic = CtaModes[i].HdmiVic;
        }
    }
    AddMode(Sink, &Mode);
}

/* Finds the data blocks of a CTA extension. The first pass reads what the sink can do, the second one its modes. */
static VOID
ParseCtaBlocks(
    _Inout_ PIGFX_SINK Sink,
    _In_reads_bytes_(IGFX_EDID_BLOCK) const UCHAR *Block,
    _In_ BOOLEAN AddModes)
{
    ULONG End = Block[2], Offset, Length, i, k, Vic;
    const UCHAR *Data;

    /* The data blocks lie between byte 4 and the detailed timings; there are none before revision 3 */
    if (Block[1] < 3 || End < 4 || End > IGFX_EDID_BLOCK - 1)
        return;

    for (Offset = 4; Offset < End; Offset += Length + 1)
    {
        Length = Block[Offset] & 0x1F;
        Data = &Block[Offset + 1];
        if (Offset + 1 + Length > End)
            return;

        switch (Block[Offset] >> 5)
        {
            case CTA_BLOCK_VIDEO:
                for (i = 0; AddModes && i < Length; i++)
                {
                    /* Codes 1 to 64 carry a native flag in the top bit */
                    Vic = (Data[i] >= 129 && Data[i] <= 192) ? Data[i] & 0x7F : Data[i];
                    for (k = 0; k < RTL_NUMBER_OF(CtaModes); k++)
                    {
                        if (CtaModes[k].Vic == Vic)
                            AddMode(Sink, &CtaModes[k]);
                    }
                }
                break;

            case CTA_BLOCK_VENDOR:
                if (Length < 5 || Data[0] != 0x03 || Data[1] != 0x0C || Data[2] != 0x00)
                    break;
                Sink->Hdmi = TRUE;
                if (!AddModes)
                {
                    if (Length >= 7 && Data[6] != 0)
                        Sink->MaxClock = Data[6] * 5000UL;
                    break;
                }

                /* The 4K formats of HDMI 1.4 follow optional latency fields */
                if (Length < 8 || !(Data[7] & 0x20))
                    break;
                i = 8 + ((Data[7] & 0x80) ? 2 : 0) + ((Data[7] & 0x40) ? 2 : 0) + 1;
                if (i >= Length)
                    break;
                Vic = Data[i] >> 5;     /* The number of formats */
                for (i++; Vic > 0 && i < Length; i++, Vic--)
                {
                    for (k = 0; k < RTL_NUMBER_OF(CtaModes); k++)
                    {
                        if (CtaModes[k].HdmiVic != 0 && CtaModes[k].HdmiVic == Data[i])
                            AddMode(Sink, &CtaModes[k]);
                    }
                }
                break;

            case CTA_BLOCK_EXTENDED:
                if (Length >= 2 && Data[0] == CTA_EXTENDED_VIDEO_CAPABILITY)
                    Sink->SelectableRange = (Data[1] & 0x40) != 0;
                break;
        }
    }
}

static ULONG
ModeRate(
    _In_ const IGFX_MODE *Mode)
{
    return (IgfxModeMilliHz(Mode) + 500) / 1000;
}

static BOOLEAN
SameSize(
    _In_ const IGFX_MODE *A,
    _In_ const IGFX_MODE *B)
{
    return A->HDisplay == B->HDisplay && A->VDisplay == B->VDisplay;
}

/* Whether A is the better mode of its size for a request without a rate */
static BOOLEAN
RateIsBetter(
    _In_ const IGFX_MODE *A,
    _In_ const IGFX_MODE *B,
    _In_ const IGFX_MODE *Preferred)
{
    ULONG RateA = ModeRate(A), RateB = ModeRate(B);

    if (Preferred->Clock != 0 && SameSize(A, Preferred) && ModeRate(Preferred) >= DESKTOP_RATE)
    {
        if (RateA == ModeRate(Preferred) || RateB == ModeRate(Preferred))
            return RateB != ModeRate(Preferred);
    }

    /* The highest one up to 60 Hz, else the lowest one */
    if ((RateA <= 60) != (RateB <= 60))
        return RateA <= 60;
    return (RateA <= 60) ? RateA > RateB : RateA < RateB;
}

/*
 * The system does not tell the driver that a request has no refresh rate. It
 * takes the last listed mode of that size, unless a rate is stored to compare
 * with. So the best mode of each size comes last.
 */
static VOID
OrderRates(
    _Inout_ PIGFX_SINK Sink,
    _In_ const IGFX_MODE *Preferred)
{
    ULONG i, k;
    IGFX_MODE Mode;

    for (i = 0; i < Sink->ModeCount; i++)
    {
        for (k = i + 1; k < Sink->ModeCount; k++)
        {
            if (SameSize(&Sink->Modes[i], &Sink->Modes[k]) &&
                RateIsBetter(&Sink->Modes[i], &Sink->Modes[k], Preferred))
            {
                Mode = Sink->Modes[i];
                Sink->Modes[i] = Sink->Modes[k];
                Sink->Modes[k] = Mode;
            }
        }
    }
}

/* The size of the preferred timing. It counts also when the timing itself is beyond the port. */
static VOID
ReadPreferredSize(
    _Inout_ PIGFX_SINK Sink,
    _In_reads_bytes_(IGFX_EDID_BLOCK) const UCHAR *Edid)
{
    const UCHAR *d = &Edid[54];

    /* Since EDID 1.4 the first descriptor is always the preferred timing, before that a flag says so */
    if (Edid[19] < 4 && !(Edid[24] & 0x02))
        return;
    if ((d[0] == 0 && d[1] == 0) || (d[17] & 0x80))
        return;     /* Another descriptor, or an interlaced mode */

    Sink->PreferredWidth = d[2] | ((d[4] & 0xF0UL) << 4);
    Sink->PreferredHeight = d[5] | ((d[7] & 0xF0UL) << 4);
    if (Sink->PreferredWidth == 0 || Sink->PreferredHeight == 0)
        Sink->PreferredWidth = Sink->PreferredHeight = 0;
}

/* How good a mode is as the one to start with, 0 if it is not one */
static ULONG
DefaultGrade(
    _In_ const IGFX_SINK *Sink,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG Rate)
{
    ULONG A = Width * Sink->PreferredHeight, B = Height * Sink->PreferredWidth;

    if (Sink->PreferredWidth == 0)
        return Rate >= DESKTOP_RATE && Width >= Height;

    if (Width == Sink->PreferredWidth && Height == Sink->PreferredHeight)
        return (Rate >= DESKTOP_RATE) ? 4 : 2;
    if (Rate < DESKTOP_RATE || Width > Sink->PreferredWidth || Height > Sink->PreferredHeight)
        return 0;

    /* Within 3 % of the shape of the screen, so the monitor can fill it, and not too coarse */
    if (((A > B) ? A - B : B - A) <= A / 100 * 3 && Width * 2 >= Sink->PreferredWidth)
        return 3;
    return Width >= Height;
}

/*
 * The mode to start with while the user has not chosen one: an index, or
 * ModeCount for the firmware's mode. In this order:
 *   - the preferred size, if it runs at 50 Hz or more;
 *   - the largest mode of the same shape that does and that is not larger;
 *   - the preferred size at its best rate;
 *   - the largest other mode that runs at 50 Hz or more.
 * So a screen that is too large for the port at 60 Hz gets a smaller mode,
 * not a pointer that moves 30 times a second.
 */
ULONG
IgfxChooseDefaultMode(
    _In_ const IGFX_SINK *Sink,
    _In_ ULONG FirmwareWidth,
    _In_ ULONG FirmwareHeight)
{
    ULONG Best = Sink->ModeCount, BestGrade = 0, BestSize = 0, Width, Height, Rate, Grade, i;

    for (i = 0; i <= Sink->ModeCount; i++)
    {
        if (i < Sink->ModeCount)
        {
            Width = Sink->Modes[i].HDisplay;
            Height = Sink->Modes[i].VDisplay;
            Rate = ModeRate(&Sink->Modes[i]);
        }
        else
        {
            Width = FirmwareWidth;
            Height = FirmwareHeight;
            Rate = 60;
        }

        /* Of one size the last mode has the best rate */
        Grade = DefaultGrade(Sink, Width, Height, Rate);
        if (Grade != 0 && (Grade > BestGrade || (Grade == BestGrade && Width * Height >= BestSize)))
        {
            Best = i;
            BestGrade = Grade;
            BestSize = Width * Height;
        }
    }
    return Best;
}

/*
 * Lists the modes of a monitor that a port of MaxClock kHz can carry. The first
 * block must be valid; the second one is used if it is a valid CTA extension.
 * Fails if nothing is left.
 */
BOOLEAN
IgfxParseEdid(
    _In_reads_bytes_(Length) const UCHAR *Edid,
    _In_ ULONG Length,
    _In_ ULONG MaxClock,
    _Out_ PIGFX_SINK Sink)
{
    static const UCHAR Aspects[4][2] = { { 16, 10 }, { 4, 3 }, { 5, 4 }, { 16, 9 } };
    const UCHAR *Cta = NULL;
    IGFX_MODE Preferred = { 0 };
    ULONG i, Width, Height;

    memset(Sink, 0, sizeof(*Sink));

    if (Length < IGFX_EDID_BLOCK || !IgfxEdidBlockValid(Edid, TRUE) || !(Edid[20] & 0x80))
        return FALSE;   /* No EDID, or an analog input */

    if (Length >= 2 * IGFX_EDID_BLOCK && Edid[126] != 0 && Edid[IGFX_EDID_BLOCK] == 0x02 &&
        IgfxEdidBlockValid(Edid + IGFX_EDID_BLOCK, FALSE))
    {
        Cta = Edid + IGFX_EDID_BLOCK;
    }

    Sink->MaxClock = IGFX_MAX_CLOCK_DVI;
    if (Cta)
        ParseCtaBlocks(Sink, Cta, FALSE);
    if (Sink->MaxClock > MaxClock)
        Sink->MaxClock = MaxClock;

    ReadPreferredSize(Sink, Edid);

    /* The first descriptor is the preferred mode */
    for (i = 54; i <= 108; i += 18)
    {
        AddDetailedTiming(Sink, &Edid[i]);
        if (i == 54 && Sink->ModeCount != 0)
            Preferred = Sink->Modes[0];
    }

    if (Cta)
    {
        for (i = Cta[2]; i >= 4 && i + 18 <= IGFX_EDID_BLOCK - 1 && (Cta[i] || Cta[i + 1]); i += 18)
            AddDetailedTiming(Sink, &Cta[i]);
        ParseCtaBlocks(Sink, Cta, TRUE);
    }

    /* Standard timings at 60 Hz */
    for (i = 38; i < 54; i += 2)
    {
        if (Edid[i] <= 1 || (Edid[i + 1] & 0x3F) != 0)
            continue;
        Width = (Edid[i] + 31UL) * 8;
        Height = Width * Aspects[Edid[i + 1] >> 6][1] / Aspects[Edid[i + 1] >> 6][0];
        AddDmtMode(Sink, Width, Height);
    }

    /* Established timings at 60 Hz */
    if (Edid[36] & 0x08)
        AddDmtMode(Sink, 1024, 768);
    if (Edid[35] & 0x01)
        AddDmtMode(Sink, 800, 600);
    if (Edid[35] & 0x20)
        AddDmtMode(Sink, 640, 480);

    OrderRates(Sink, &Preferred);
    return Sink->ModeCount != 0;
}
