/*
 * PROJECT:     ReactOS Realtek RTL8168/8111 NDIS miniport driver
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Chip identification, indirect registers, bring-up and stop
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Derived from the Linux 7.3.11 driver r8169, drivers/net/ethernet/realtek/r8169_main.c and
 * r8169_phy_config.c: the start and stop sequences, the two tables of steps, the per-chip values and the counters.
 * Both files are GPL-2.0-only and carry this notice:
 *
 *   Copyright (c) 2002 ShuChen <shuchen@realtek.com.tw>
 *   Copyright (c) 2003 - 2007 Francois Romieu <romieu@fr.zoreil.com>
 *   Copyright (c) a lot of people too. Please respect their work.
 *
 * The wait for the PHY after its power-down follows drivers/net/usb/r8152.c (GPL-2.0-only) of the same version:
 *
 *   Copyright (c) 2014 Realtek Semiconductor Corp. All rights reserved.
 *
 * What a chip needs beyond the common sequence is described by two tables of steps, one for the MAC and one for
 * the PHY. A chip version without an entry in Chips is refused.
 */

#include "rtl8168.h"

/* Does not return before the time has passed. Below DISPATCH_LEVEL a wait of a millisecond or more gives the
   processor to other threads and ends with a clock interrupt, so it can take two clock intervals longer. */
VOID
R8168Delay(
    _In_ ULONG Microseconds)
{
    if (Microseconds >= 1000 && KeGetCurrentIrql() < DISPATCH_LEVEL)
    {
        LARGE_INTEGER Interval;

        Interval.QuadPart = -10LL * Microseconds;
        KeDelayExecutionThread(KernelMode, FALSE, &Interval);
        return;
    }

    while (Microseconds != 0)
    {
        ULONG Part = min(Microseconds, 50);

        NdisStallExecution(Part);
        Microseconds -= Part;
    }
}

/* Waits until (register & Mask) == Value, reading it every Step microseconds and at most Count times.
   A 32-bit wait for the flag of an indirect access that runs out is recorded in AccessFailed. */
static
BOOLEAN
R8168WaitFor(
    _In_ PR8168_ADAPTER Adapter,
    _In_ ULONG Reg,
    _In_ BOOLEAN Wide,
    _In_ ULONG Mask,
    _In_ ULONG Value,
    _In_ ULONG Step,
    _In_ ULONG Count)
{
    ULONG i, Current = 0;

    for (i = 0; i < Count; i++)
    {
        Current = Wide ? R8168Read32(Adapter, Reg) : R8168Read8(Adapter, Reg);
        if ((Current & Mask) == Value)
            return TRUE;
        NdisStallExecution(Step);
    }

    if (Mask == R8168_INDIRECT_FLAG)
        Adapter->AccessFailed = TRUE;
#if DBG
    if (Adapter->AccessTimeouts++ < 32)
        R8168_TRACE("timeout: register %02lx is %08lx, waited %lu us for %08lx under %08lx\n",
                    Reg, Current, Step * Count, Value, Mask);
#endif
    return FALSE;
}

/* PCIe PHY registers */
static
USHORT
R8168PcieRead(
    _In_ PR8168_ADAPTER Adapter,
    _In_ USHORT Address)
{
    R8168Write32(Adapter, R8168_REG_EPHYAR, (ULONG)Address << 16);
    if (!R8168WaitFor(Adapter, R8168_REG_EPHYAR, TRUE, R8168_INDIRECT_FLAG, R8168_INDIRECT_FLAG, 10, 100))
        return 0xFFFF;
    return (USHORT)R8168Read32(Adapter, R8168_REG_EPHYAR);
}

static
VOID
R8168PcieWrite(
    _In_ PR8168_ADAPTER Adapter,
    _In_ USHORT Address,
    _In_ USHORT Value)
{
    R8168Write32(Adapter, R8168_REG_EPHYAR, R8168_INDIRECT_FLAG | ((ULONG)Address << 16) | Value);
    R8168WaitFor(Adapter, R8168_REG_EPHYAR, TRUE, R8168_INDIRECT_FLAG, 0, 10, 100);
    NdisStallExecution(10);
}

/* Extended registers; Bytes selects the bytes of the register that are written */
static
ULONG
R8168EriRead(
    _In_ PR8168_ADAPTER Adapter,
    _In_ USHORT Address)
{
    R8168Write32(Adapter, R8168_REG_ERIAR, (0xFUL << 12) | Address);
    if (!R8168WaitFor(Adapter, R8168_REG_ERIAR, TRUE, R8168_INDIRECT_FLAG, R8168_INDIRECT_FLAG, 10, 1000))
        return 0xFFFFFFFF;
    return R8168Read32(Adapter, R8168_REG_ERIDR);
}

static
VOID
R8168EriWrite(
    _In_ PR8168_ADAPTER Adapter,
    _In_ USHORT Address,
    _In_ ULONG Bytes,
    _In_ ULONG Value)
{
    R8168Write32(Adapter, R8168_REG_ERIDR, Value);
    R8168Write32(Adapter, R8168_REG_ERIAR, R8168_INDIRECT_FLAG | (Bytes << 12) | Address);
    R8168WaitFor(Adapter, R8168_REG_ERIAR, TRUE, R8168_INDIRECT_FLAG, 0, 10, 1000);
}

/* MAC OCP registers answer at once, there is no flag to wait for */
static
USHORT
R8168MacRead(
    _In_ PR8168_ADAPTER Adapter,
    _In_ USHORT Address)
{
    R8168Write32(Adapter, R8168_REG_MACOCP, (ULONG)Address << 15);
    return (USHORT)R8168Read32(Adapter, R8168_REG_MACOCP);
}

static
VOID
R8168MacWrite(
    _In_ PR8168_ADAPTER Adapter,
    _In_ USHORT Address,
    _In_ USHORT Value)
{
    R8168Write32(Adapter, R8168_REG_MACOCP, R8168_INDIRECT_FLAG | ((ULONG)Address << 15) | Value);
}

/* PHY OCP registers */
static
USHORT
R8168PhyRead(
    _In_ PR8168_ADAPTER Adapter,
    _In_ USHORT Address)
{
    R8168Write32(Adapter, R8168_REG_PHYOCP, (ULONG)Address << 15);
    if (!R8168WaitFor(Adapter, R8168_REG_PHYOCP, TRUE, R8168_INDIRECT_FLAG, R8168_INDIRECT_FLAG, 5, 100))
        return 0xFFFF;
    return (USHORT)R8168Read32(Adapter, R8168_REG_PHYOCP);
}

static
VOID
R8168PhyWrite(
    _In_ PR8168_ADAPTER Adapter,
    _In_ USHORT Address,
    _In_ USHORT Value)
{
    R8168Write32(Adapter, R8168_REG_PHYOCP, R8168_INDIRECT_FLAG | ((ULONG)Address << 15) | Value);
    R8168WaitFor(Adapter, R8168_REG_PHYOCP, TRUE, R8168_INDIRECT_FLAG, 0, 5, 100);
}

/* Ends at the first access that times out: a chip that does not answer would cost the full wait at every step.
   Nothing is written back after a read that has failed. */
static
VOID
R8168RunSteps(
    _In_ PR8168_ADAPTER Adapter,
    _In_reads_(Count) const R8168_STEP *Steps,
    _In_ ULONG Count)
{
    ULONG i, Value;

    for (i = 0; i < Count && !Adapter->AccessFailed; i++)
    {
        const R8168_STEP *S = &Steps[i];

        switch (S->Bus)
        {
            case StepReg8:
                Value = R8168Read8(Adapter, S->Address);
                R8168Write8(Adapter, S->Address, (UCHAR)((Value & ~S->Clear) | S->Set));
                break;

            case StepReg32:
                Value = R8168Read32(Adapter, S->Address);
                R8168Write32(Adapter, S->Address, (Value & ~S->Clear) | S->Set);
                break;

            case StepPcie:
                Value = (S->Clear == 0xFFFF) ? 0 : R8168PcieRead(Adapter, S->Address);
                if (Adapter->AccessFailed)
                    break;
                R8168PcieWrite(Adapter, S->Address, (USHORT)((Value & ~S->Clear) | S->Set));
                break;

            case StepEri:
                Value = (S->Clear == 0xFFFFFFFF) ? 0 : R8168EriRead(Adapter, S->Address);
                if (Adapter->AccessFailed)
                    break;
                R8168EriWrite(Adapter, S->Address, 0xF, (Value & ~S->Clear) | S->Set);
                break;

            case StepEriLow8:
                R8168EriWrite(Adapter, S->Address, 0x1, S->Set);
                break;

            case StepEriLow16:
                R8168EriWrite(Adapter, S->Address, 0x3, S->Set);
                break;

            case StepMac:
                Value = (S->Clear == 0xFFFF) ? 0 : R8168MacRead(Adapter, S->Address);
                R8168MacWrite(Adapter, S->Address, (USHORT)((Value & ~S->Clear) | S->Set));
                break;

            case StepPhy:
                Value = R8168PhyRead(Adapter, S->Address);
                if (Adapter->AccessFailed)
                    break;
                R8168PhyWrite(Adapter, S->Address, (USHORT)((Value & ~S->Clear) | S->Set));
                break;

            case StepPhyParam:
                R8168PhyWrite(Adapter, R8168_PHY_PARAM_ADDRESS, S->Address);
                Value = R8168PhyRead(Adapter, R8168_PHY_PARAM_DATA);
                if (Adapter->AccessFailed)
                    break;
                R8168PhyWrite(Adapter, R8168_PHY_PARAM_DATA, (USHORT)((Value & ~S->Clear) | S->Set));
                break;

            case StepCall:
                S->Call(Adapter);
                break;
        }
    }
}

/* RTL8168H: the PHY counts how many of its clocks a reference interval takes; the MAC derives its millisecond
   from the quotient */
static
VOID
R8168hSetMillisecond(
    _In_ PR8168_ADAPTER Adapter)
{
    ULONG Clocks = R8168PhyRead(Adapter, R8168_PHY_TIMER_COUNT) & 0x3FFF;
    USHORT Value;

    if (Clocks == 0 || Adapter->AccessFailed)
        return;
    Value = R8168MacRead(Adapter, 0xD412) & ~0x0FFF;
    R8168MacWrite(Adapter, 0xD412, (USHORT)(Value | ((16000000 / Clocks) & 0x0FFF)));
}

/* RTL8168H: two PHY values that differ from chip to chip. The bias offset of the converter is stored in the MAC
   (its bits 0-2, 4-15 and a sign bit), the level of the transmit filter is lowered by three. */
static
VOID
R8168hTrimPhy(
    _In_ PR8168_ADAPTER Adapter)
{
    USHORT Sign, Stored, Offset, Level;

    R8168MacWrite(Adapter, 0xDD02, 0x807D);
    Sign = R8168MacRead(Adapter, 0xDD02) & 0x0080;
    Stored = R8168MacRead(Adapter, 0xDD00);
    Offset = (Stored & 0x0007) | ((Stored >> 1) & 0x7FF8) | (USHORT)(Sign << 8);
    if (Offset != 0xFFFF)
        R8168PhyWrite(Adapter, 0xBCFC, Offset);

    Level = R8168PhyRead(Adapter, 0xBCDC) & 0x000F;
    if (Adapter->AccessFailed)
        return;
    Level = (Level > 3) ? Level - 3 : 0;
    R8168PhyWrite(Adapter, 0xBCDE, (USHORT)(Level * 0x1111));

    R8168_TRACE("PHY trim: offset %04x, filter level %u\n", Offset, Level);
}

static const R8168_STEP Mac8168H[] =
{
    { StepPcie,     0x1E,   0x0800,     0x0001 },
    { StepPcie,     0x1D,   0x0000,     0x0800 },
    { StepPcie,     0x05,   0xFFFF,     0x2089 },
    { StepPcie,     0x06,   0xFFFF,     0x5881 },
    { StepPcie,     0x04,   0xFFFF,     0x854A },
    { StepPcie,     0x01,   0xFFFF,     0x068B },
    /* FIFO sizes (static, dynamic): receive, transmit; pause thresholds: low, high */
    { StepEri,      0x00C8, 0xFFFFFFFF, 0x00080002 },
    { StepEri,      0x00E8, 0xFFFFFFFF, 0x00100006 },
    { StepEriLow8,  0x00CC, 0,          0x38 },
    { StepEriLow8,  0x00D0, 0,          0x48 },
    /* Reset of the packet filter: bit 0 down and up */
    { StepEri,      0x00DC, 0x00000001, 0 },
    { StepEri,      0x00DC, 0,          0x00000001 },
    { StepEri,      0x00DC, 0,          0x0000001C },
    { StepEriLow16, 0x05F0, 0,          0x4F87 },
    /* Let received frames in */
    { StepReg32,    R8168_REG_MISC,     R8168_MISC_RXDV_GATE, 0 },
    { StepEriLow16, 0x00C0, 0,          0x0000 },
    { StepEriLow16, 0x00B8, 0,          0x0000 },
    { StepReg8,     R8168_REG_DLLPR,    0x40,       0 },
    { StepReg8,     R8168_REG_MISC1,    0x40,       0 },
    { StepReg8,     R8168_REG_DLLPR,    0x80,       0 },
    { StepEri,      0x01B0, 0x00001000, 0 },
    { StepReg8,     R8168_REG_CONFIG3,  R8168_CONFIG3_READY_L23, 0 },
    { StepCall,     0,      0,          0,          R8168hSetMillisecond },
    { StepMac,      0xE056, 0x00F0,     0x0000 },
    { StepMac,      0xE052, 0x6000,     0x8008 },
    { StepMac,      0xE0D6, 0x01FF,     0x017F },
    { StepMac,      0xD420, 0x0FFF,     0x047F },
    { StepMac,      0xE63E, 0xFFFF,     0x0001 },
    { StepMac,      0xE63E, 0xFFFF,     0x0000 },
    { StepMac,      0xC094, 0xFFFF,     0x0000 },
    { StepMac,      0xC09E, 0xFFFF,     0x0000 },
    /* The events that take the PCIe link out of L1 */
    { StepMac,      0xC0AC, 0x0000,     0x1F80 },
};

static const R8168_STEP Phy8168H[] =
{
    { StepPhyParam, 0x808A, 0x003F,     0x000A },   /* channel estimation */
    { StepPhyParam, 0x0811, 0x0000,     0x0800 },   /* resistor and gain tuning */
    { StepPhy,      0xA42C, 0x0000,     0x0002 },
    { StepPhy,      0xA442, 0x0000,     0x0800 },   /* 10 Mbit/s */
    { StepCall,     0,      0,          0,          R8168hTrimPhy },
    { StepPhy,      0xA442, 0x0080,     0x0000 },   /* no PHY power saving modes */
    { StepPhy,      0xA430, 0x0001,     0x0000 },
    { StepPhy,      0xA430, 0x0004,     0x0000 },
    { StepPhy,      0xA432, 0x0000,     0x0010 },
};

static const R8168_CHIP Chips[] =
{
    { 0x541, "RTL8168H/8111H", Mac8168H, RTL_NUMBER_OF(Mac8168H), Phy8168H, RTL_NUMBER_OF(Phy8168H) },
    { 0x6C0, "RTL8168M",       Mac8168H, RTL_NUMBER_OF(Mac8168H), Phy8168H, RTL_NUMBER_OF(Phy8168H) },
};

NDIS_STATUS
R8168Identify(
    _In_ PR8168_ADAPTER Adapter)
{
    ULONG TxConfig = R8168Read32(Adapter, R8168_REG_TXCONFIG);
    ULONG Version, i;

    R8168_TRACE("TxConfig %08lx, ChipCmd %02x, MCU %02x, PHYstatus %02x, MISC %08lx, CPlusCmd %04x\n",
                TxConfig, R8168Read8(Adapter, R8168_REG_CHIPCMD), R8168Read8(Adapter, R8168_REG_MCU),
                R8168Read8(Adapter, R8168_REG_PHYSTATUS), R8168Read32(Adapter, R8168_REG_MISC),
                R8168Read16(Adapter, R8168_REG_CPLUSCMD));

    if (TxConfig == 0xFFFFFFFF)
    {
        DbgPrint("rtl8168: the registers of the adapter cannot be read\n");
        return NDIS_STATUS_ADAPTER_NOT_FOUND;
    }

    Version = (TxConfig >> R8168_TXCFG_VERSION_SHIFT) & R8168_TXCFG_VERSION_MASK;
    for (i = 0; i < RTL_NUMBER_OF(Chips); i++)
    {
        if (Chips[i].Version == Version)
        {
            Adapter->Chip = &Chips[i];
            R8168_TRACE("chip version %03lx: %s\n", Version, Chips[i].Name);
            return NDIS_STATUS_SUCCESS;
        }
    }

    DbgPrint("rtl8168: chip version %03lx is not supported\n", Version);
    return NDIS_STATUS_ADAPTER_NOT_FOUND;
}

VOID
R8168MaskInterrupts(
    _In_ PR8168_ADAPTER Adapter)
{
    R8168Write16(Adapter, R8168_REG_INTRMASK, 0);
    R8168Write16(Adapter, R8168_REG_INTRSTATUS, 0xFFFF);
    /* The read brings the writes to the chip */
    R8168Read16(Adapter, R8168_REG_INTRMASK);
}

/* Keep received frames out and wait until the FIFOs have run empty */
static
VOID
R8168CloseReceiver(
    _In_ PR8168_ADAPTER Adapter)
{
    R8168Write32(Adapter, R8168_REG_MISC, R8168Read32(Adapter, R8168_REG_MISC) | R8168_MISC_RXDV_GATE);
    R8168Delay(2000);
    R8168WaitFor(Adapter, R8168_REG_TXCONFIG, TRUE, R8168_TXCFG_EMPTY, R8168_TXCFG_EMPTY, 50, 84);
    R8168WaitFor(Adapter, R8168_REG_MCU, FALSE, R8168_MCU_FIFOS_EMPTY, R8168_MCU_FIFOS_EMPTY, 50, 84);
}

static
NDIS_STATUS
R8168ResetChip(
    _In_ PR8168_ADAPTER Adapter)
{
    R8168Write8(Adapter, R8168_REG_CHIPCMD, R8168_CMD_RESET);
    if (!R8168WaitFor(Adapter, R8168_REG_CHIPCMD, FALSE, R8168_CMD_RESET, 0, 50, 200))
    {
        DbgPrint("rtl8168: the chip does not come out of reset\n");
        return NDIS_STATUS_HARD_ERRORS;
    }
    return NDIS_STATUS_SUCCESS;
}

/* From whatever state the firmware or an earlier driver left: quiet, out of the out-of-band mode, reset */
NDIS_STATUS
R8168PrepareChip(
    _In_ PR8168_ADAPTER Adapter)
{
    NDIS_STATUS Status;

    R8168Write32(Adapter, R8168_REG_RXCONFIG, R8168_RXCFG_BASE);
    R8168MaskInterrupts(Adapter);

    R8168CloseReceiver(Adapter);
    R8168Write8(Adapter, R8168_REG_CHIPCMD,
                R8168Read8(Adapter, R8168_REG_CHIPCMD) & ~(R8168_CMD_TXENABLE | R8168_CMD_RXENABLE));
    R8168Delay(1000);
    R8168Write8(Adapter, R8168_REG_MCU, R8168Read8(Adapter, R8168_REG_MCU) & ~R8168_MCU_OOB);

    R8168MacWrite(Adapter, 0xE8DE, R8168MacRead(Adapter, 0xE8DE) & ~0x4000);
    R8168WaitFor(Adapter, R8168_REG_MCU, FALSE, R8168_MCU_LINK_LIST_READY, R8168_MCU_LINK_LIST_READY, 50, 84);
    R8168MacWrite(Adapter, 0xE8DE, R8168MacRead(Adapter, 0xE8DE) | 0x8000);
    R8168WaitFor(Adapter, R8168_REG_MCU, FALSE, R8168_MCU_LINK_LIST_READY, R8168_MCU_LINK_LIST_READY, 50, 84);

    Status = R8168ResetChip(Adapter);
    R8168_TRACE("chip quiet and reset: status %lx, MCU %02x, ChipCmd %02x\n", Status,
                R8168Read8(Adapter, R8168_REG_MCU), R8168Read8(Adapter, R8168_REG_CHIPCMD));
    return Status;
}

static
BOOLEAN
R8168IsStationAddress(
    _In_reads_(ETH_LENGTH_OF_ADDRESS) const UCHAR *Mac)
{
    /* neither a group address nor all zero */
    return !(Mac[0] & 1) && (Mac[0] | Mac[1] | Mac[2] | Mac[3] | Mac[4] | Mac[5]) != 0;
}

NDIS_STATUS
R8168ReadMacAddress(
    _In_ PR8168_ADAPTER Adapter)
{
    PUCHAR Mac = Adapter->MacAddress;
    ULONG Low = R8168EriRead(Adapter, 0x00E0);
    ULONG High = R8168EriRead(Adapter, 0x00E4);
    PCSTR Source = "extended registers";
    UINT i;

    for (i = 0; i < ETH_LENGTH_OF_ADDRESS; i++)
        Mac[i] = (UCHAR)((i < 4) ? (Low >> (8 * i)) : (High >> (8 * (i - 4))));

    if (!R8168IsStationAddress(Mac))
    {
        Source = "station address registers";
        for (i = 0; i < ETH_LENGTH_OF_ADDRESS; i++)
            Mac[i] = R8168Read8(Adapter, R8168_REG_MAC0 + i);
    }
    if (!R8168IsStationAddress(Mac))
    {
        DbgPrint("rtl8168: the adapter has no usable MAC address\n");
        return NDIS_STATUS_FAILURE;
    }

    R8168_TRACE("MAC address %02x-%02x-%02x-%02x-%02x-%02x from the %s\n",
                Mac[0], Mac[1], Mac[2], Mac[3], Mac[4], Mac[5], Source);
    return NDIS_STATUS_SUCCESS;
}

/* Registers of the manageable devices in the PHY, through the clause 22 window (IEEE 802.3 annex 22D) */
static
VOID
R8168SelectMmd(
    _In_ PR8168_ADAPTER Adapter,
    _In_ USHORT Device,
    _In_ USHORT Address)
{
    R8168PhyWrite(Adapter, R8168_PHY_MII(MII_MMD_CONTROL), Device);
    R8168PhyWrite(Adapter, R8168_PHY_MII(MII_MMD_DATA), Address);
    R8168PhyWrite(Adapter, R8168_PHY_MII(MII_MMD_CONTROL), 0x4000 | Device);
}

#if DBG
VOID
R8168TracePhy(
    _In_ PR8168_ADAPTER Adapter,
    _In_ PCSTR Reason)
{
    BOOLEAN AccessFailed = Adapter->AccessFailed;
    USHORT Bmsr;

    /* The link bit of BMSR holds a past loss of link until it is read */
    R8168PhyRead(Adapter, R8168_PHY_MII(MII_BMSR));
    Bmsr = R8168PhyRead(Adapter, R8168_PHY_MII(MII_BMSR));
    R8168_TRACE("PHY %s: id %04x:%04x BMCR %04x BMSR %04x ANAR %04x ANLPAR %04x GBCR %04x GBSR %04x PHYstatus %02x\n",
                Reason,
                R8168PhyRead(Adapter, R8168_PHY_MII(MII_PHYID1)), R8168PhyRead(Adapter, R8168_PHY_MII(MII_PHYID2)),
                R8168PhyRead(Adapter, R8168_PHY_MII(MII_BMCR)), Bmsr,
                R8168PhyRead(Adapter, R8168_PHY_MII(MII_ANAR)), R8168PhyRead(Adapter, R8168_PHY_MII(MII_ANLPAR)),
                R8168PhyRead(Adapter, R8168_PHY_MII(MII_GBCR)), R8168PhyRead(Adapter, R8168_PHY_MII(MII_GBSR)),
                R8168Read8(Adapter, R8168_REG_PHYSTATUS));
    /* A read for a message does not count */
    Adapter->AccessFailed = AccessFailed;
}
#endif

/* The PHY has a controller of its own that starts after the power-down bit is cleared. Until it reports that the PHY
   is on, settings can get lost. An access that times out meanwhile only means that the PHY is not on yet. Only the
   last read decides about AccessFailed, and with it about the start: a PHY that answers without that report is used
   all the same, one that does not answer at the end of the time is not. */
static
VOID
R8168WaitForPhy(
    _In_ PR8168_ADAPTER Adapter)
{
    USHORT Status = 0;
    ULONG i;

    for (i = 0; i < 50; i++)
    {
        Adapter->AccessFailed = FALSE;
        Status = R8168PhyRead(Adapter, R8168_PHY_STATUS);
        if ((Status & R8168_PHY_STATE_MASK) == R8168_PHY_STATE_ON)
        {
            R8168_TRACE("PHY on after %lu waits of 10 ms, status %04x\n", i, Status);
            return;
        }
        R8168Delay(10000);
    }
    DbgPrint("rtl8168: the PHY does not report that it is on, status %04x\n", Status);
}

static
BOOLEAN
R8168ResetPhy(
    _In_ PR8168_ADAPTER Adapter)
{
    LARGE_INTEGER Begin, End;
    BOOLEAN Done = FALSE;
    ULONG i;

    R8168PhyWrite(Adapter, R8168_PHY_MII(MII_BMCR), MII_BMCR_RESET | MII_BMCR_AUTONEG);
    NdisGetCurrentSystemTime(&Begin);
    for (i = 0; i < 60 && !Done && !Adapter->AccessFailed; i++)
    {
        R8168Delay(10000);
        Done = !(R8168PhyRead(Adapter, R8168_PHY_MII(MII_BMCR)) & MII_BMCR_RESET);
    }
    NdisGetCurrentSystemTime(&End);
    R8168_TRACE("PHY reset %s in %lu ms, read %lu times\n", Done ? "done" : "NOT DONE",
                (ULONG)((End.QuadPart - Begin.QuadPart) / 10000), i);
    return Done;
}

/* Power the PHY up, tune it and start autonegotiation. Called at PASSIVE_LEVEL; the link comes seconds later. */
NDIS_STATUS
R8168StartPhy(
    _In_ PR8168_ADAPTER Adapter)
{
    USHORT Bmcr;
    ULONG i;

    Adapter->AccessFailed = FALSE;
#if DBG
    R8168TracePhy(Adapter, "as found");
#endif

    /* A PHY that has just got its power may not answer yet: the first access gets the time of R8168WaitForPhy */
    Adapter->AccessFailed = FALSE;
    Bmcr = R8168PhyRead(Adapter, R8168_PHY_MII(MII_BMCR));
    for (i = 0; i < 50 && Adapter->AccessFailed; i++)
    {
        R8168Delay(10000);
        Adapter->AccessFailed = FALSE;
        Bmcr = R8168PhyRead(Adapter, R8168_PHY_MII(MII_BMCR));
    }
    if (Adapter->AccessFailed)
    {
        DbgPrint("rtl8168: the PHY does not answer\n");
        return NDIS_STATUS_HARD_ERRORS;
    }
    if (Bmcr & MII_BMCR_POWERDOWN)
    {
        R8168PhyWrite(Adapter, R8168_PHY_MII(MII_BMCR), Bmcr & ~MII_BMCR_POWERDOWN);
        /* The status can still be the one from before the power-down */
        R8168Delay(20000);
    }
    R8168WaitForPhy(Adapter);
    if (Adapter->AccessFailed)
        return NDIS_STATUS_HARD_ERRORS;

    R8168RunSteps(Adapter, Adapter->Chip->PhySteps, Adapter->Chip->PhyStepCount);
    if (Adapter->AccessFailed)
        return NDIS_STATUS_HARD_ERRORS;

    /* Once more when the reset bit stays set: autonegotiation below starts with or without the reset. An access that
       times out ends both tries and the start. */
    if (!R8168ResetPhy(Adapter) && !R8168ResetPhy(Adapter))
        DbgPrint("rtl8168: the PHY does not come out of reset\n");

    /* No Energy Efficient Ethernet: nothing is advertised in register 7.60 */
    R8168SelectMmd(Adapter, 7, 60);
    R8168PhyWrite(Adapter, R8168_PHY_MII(MII_MMD_DATA), 0);

    R8168PhyWrite(Adapter, R8168_PHY_MII(MII_ANAR), MII_ANAR_ALL);
    R8168PhyWrite(Adapter, R8168_PHY_MII(MII_GBCR), MII_GBCR_1000FD);
    R8168PhyWrite(Adapter, R8168_PHY_MII(MII_BMCR), MII_BMCR_AUTONEG | MII_BMCR_RESTART);
    if (Adapter->AccessFailed)
        return NDIS_STATUS_HARD_ERRORS;

#if DBG
    R8168SelectMmd(Adapter, 7, 60);
    R8168_TRACE("EEE advertisement %04x\n", R8168PhyRead(Adapter, R8168_PHY_MII(MII_MMD_DATA)));
    R8168TracePhy(Adapter, "started");
#endif
    return NDIS_STATUS_SUCCESS;
}

/* The MAC never puts the transmitter into the low-power idle state of Energy Efficient Ethernet */
VOID
R8168LowPowerIdleOff(
    _In_ PR8168_ADAPTER Adapter)
{
    ULONG Value = R8168EriRead(Adapter, 0x01B0);

    if (!Adapter->AccessFailed)
        R8168EriWrite(Adapter, 0x01B0, 0xF, Value & ~0x00000003UL);
}

/* The bit of a group address in the 64-bit hash: the 6 high bits of its Ethernet CRC-32 */
static
ULONG
R8168HashBit(
    _In_reads_(ETH_LENGTH_OF_ADDRESS) const UCHAR *Address)
{
    ULONG Crc = 0xFFFFFFFF;
    UINT i, Bit;

    for (i = 0; i < ETH_LENGTH_OF_ADDRESS; i++)
    {
        for (Bit = 0; Bit < 8; Bit++)
        {
            ULONG Feedback = (Crc >> 31) ^ ((Address[i] >> Bit) & 1);

            Crc <<= 1;
            if (Feedback)
                Crc ^= 0x04C11DB7;
        }
    }
    return Crc >> 26;
}

/* The receive filter, from the NDIS packet filter and the multicast list */
VOID
R8168WriteFilter(
    _In_ PR8168_ADAPTER Adapter)
{
    ULONG Filter = Adapter->PacketFilter;
    ULONG Accept = 0, i;
    ULONG Hash[2] = { 0, 0 };

    if (Filter & NDIS_PACKET_TYPE_DIRECTED)
        Accept |= R8168_RXCFG_MY_PHYS;
    if (Filter & NDIS_PACKET_TYPE_BROADCAST)
        Accept |= R8168_RXCFG_BROADCAST;
    if (Filter & NDIS_PACKET_TYPE_PROMISCUOUS)
        Accept |= R8168_RXCFG_ALL_PHYS | R8168_RXCFG_MY_PHYS | R8168_RXCFG_BROADCAST;

    if (Filter & (NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_PROMISCUOUS))
    {
        Accept |= R8168_RXCFG_MULTICAST;
        Hash[0] = Hash[1] = 0xFFFFFFFF;
    }
    else if ((Filter & NDIS_PACKET_TYPE_MULTICAST) && Adapter->MulticastCount != 0)
    {
        Accept |= R8168_RXCFG_MULTICAST;
        for (i = 0; i < Adapter->MulticastCount; i++)
        {
            /* The chip keeps the hash with its bytes in descending order: bits 0 to 7 are in its last byte */
            ULONG Bit = R8168HashBit(Adapter->MulticastList[i]);
            ULONG Byte = 7 - Bit / 8;

            Hash[Byte / 4] |= 1UL << ((Byte % 4) * 8 + Bit % 8);
        }
    }

    R8168Write32(Adapter, R8168_REG_MAR4, Hash[1]);
    R8168Write32(Adapter, R8168_REG_MAR0, Hash[0]);
    R8168Write32(Adapter, R8168_REG_RXCONFIG, R8168_RXCFG_BASE | Accept);
}

/* Programs a chip that has been reset and starts it on empty rings, with its interrupts still masked */
VOID
R8168StartChip(
    _In_ PR8168_ADAPTER Adapter)
{
    const UCHAR *Mac = Adapter->MacAddress;
    ULONGLONG TxPa = Adapter->CtlPa.QuadPart + R8168_OFF_TXDESC;
    ULONGLONG RxPa = Adapter->CtlPa.QuadPart + R8168_OFF_RXDESC;

    R8168Write8(Adapter, R8168_REG_CFG9346, R8168_CFG_UNLOCK);

    /* The chip asks for no PCIe power saving: neither L1 substates, clock request nor ASPM */
    R8168MacWrite(Adapter, 0xE092, R8168MacRead(Adapter, 0xE092) & 0xFF00);
    R8168Write8(Adapter, R8168_REG_CONFIG2, R8168Read8(Adapter, R8168_REG_CONFIG2) & ~R8168_CONFIG2_CLKREQ);
    R8168Write8(Adapter, R8168_REG_CONFIG5, R8168Read8(Adapter, R8168_REG_CONFIG5) & ~R8168_CONFIG5_ASPM);

    R8168Write32(Adapter, R8168_REG_MAC4, Mac[4] | (Mac[5] << 8));
    R8168Read8(Adapter, R8168_REG_CHIPCMD);
    R8168Write32(Adapter, R8168_REG_MAC0, Mac[0] | (Mac[1] << 8) | (Mac[2] << 16) | ((ULONG)Mac[3] << 24));
    R8168Read8(Adapter, R8168_REG_CHIPCMD);

    /* No checksum and no VLAN tag handling */
    R8168Write16(Adapter, R8168_REG_CPLUSCMD, R8168Read16(Adapter, R8168_REG_CPLUSCMD) & R8168_CPLUS_KEEP);
    R8168Write8(Adapter, R8168_REG_MAXTXSIZE, R8168_MAXTXSIZE_EARLY);

    R8168RunSteps(Adapter, Adapter->Chip->MacSteps, Adapter->Chip->MacStepCount);
    /* The caller looks at AccessFailed: a chip that is not set up is not switched on */
    if (Adapter->AccessFailed)
        return;

    R8168Write16(Adapter, R8168_REG_INTRMITIGATE, 0);
    R8168Write16(Adapter, R8168_REG_RXMAXSIZE, R8168_RXMAXSIZE_OPEN);

    R8168Write32(Adapter, R8168_REG_TXDESC_HIGH, (ULONG)(TxPa >> 32));
    R8168Write32(Adapter, R8168_REG_TXDESC_LOW, (ULONG)TxPa);
    R8168Write32(Adapter, R8168_REG_RXDESC_HIGH, (ULONG)(RxPa >> 32));
    R8168Write32(Adapter, R8168_REG_RXDESC_LOW, (ULONG)RxPa);

    R8168Write8(Adapter, R8168_REG_CFG9346, R8168_CFG_LOCK);
    R8168Read8(Adapter, R8168_REG_CHIPCMD);

    R8168Write8(Adapter, R8168_REG_CHIPCMD, R8168_CMD_TXENABLE | R8168_CMD_RXENABLE);
    R8168Write32(Adapter, R8168_REG_TXCONFIG,
                 R8168_TXCFG_DMA_UNLIMITED | R8168_TXCFG_IFG_NORMAL | R8168_TXCFG_AUTO_FIFO);
    R8168WriteFilter(Adapter);
    R8168LowPowerIdleOff(Adapter);

    R8168_TRACE("chip started: ChipCmd %02x TxConfig %08lx RxConfig %08lx MISC %08lx CPlusCmd %04x, "
                "transmit ring %08lx%08lx, receive ring %08lx%08lx\n",
                R8168Read8(Adapter, R8168_REG_CHIPCMD), R8168Read32(Adapter, R8168_REG_TXCONFIG),
                R8168Read32(Adapter, R8168_REG_RXCONFIG), R8168Read32(Adapter, R8168_REG_MISC),
                R8168Read16(Adapter, R8168_REG_CPLUSCMD),
                R8168Read32(Adapter, R8168_REG_TXDESC_HIGH), R8168Read32(Adapter, R8168_REG_TXDESC_LOW),
                R8168Read32(Adapter, R8168_REG_RXDESC_HIGH), R8168Read32(Adapter, R8168_REG_RXDESC_LOW));
}

/* No interrupts, no DMA: the rings belong to the driver after this */
NDIS_STATUS
R8168StopChip(
    _In_ PR8168_ADAPTER Adapter)
{
    R8168MaskInterrupts(Adapter);
    R8168Write32(Adapter, R8168_REG_RXCONFIG, R8168_RXCFG_BASE);
    R8168CloseReceiver(Adapter);
    return R8168ResetChip(Adapter);
}

BOOLEAN
R8168TallyCommand(
    _In_ PR8168_ADAPTER Adapter,
    _In_ ULONG Command)
{
    ULONGLONG Pa = Adapter->CtlPa.QuadPart + R8168_OFF_TALLY;

    R8168Write32(Adapter, R8168_REG_TALLY_HIGH, (ULONG)(Pa >> 32));
    R8168Read8(Adapter, R8168_REG_CHIPCMD);
    R8168Write32(Adapter, R8168_REG_TALLY_LOW, (ULONG)Pa);
    R8168Write32(Adapter, R8168_REG_TALLY_LOW, (ULONG)Pa | Command);
    return R8168WaitFor(Adapter, R8168_REG_TALLY_LOW, TRUE, R8168_TALLY_RESET | R8168_TALLY_DUMP, 0, 10, 200);
}
