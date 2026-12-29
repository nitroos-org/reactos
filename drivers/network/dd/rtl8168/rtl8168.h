/*
 * PROJECT:     ReactOS Realtek RTL8168/8111 NDIS miniport driver
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Registers, descriptors, adapter structure and prototypes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The register offsets, the bit values and the descriptor layout are derived from the Linux 7.3.11 driver r8169,
 * drivers/net/ethernet/realtek/r8169_main.c, which is GPL-2.0-only and carries this notice:
 *
 *   Copyright (c) 2002 ShuChen <shuchen@realtek.com.tw>
 *   Copyright (c) 2003 - 2007 Francois Romieu <romieu@fr.zoreil.com>
 *   Copyright (c) a lot of people too. Please respect their work.
 *
 * The PHY status register is from drivers/net/usb/r8152.c (GPL-2.0-only) of the same version:
 *
 *   Copyright (c) 2014 Realtek Semiconductor Corp. All rights reserved.
 *
 * The adapter structure and everything that concerns NDIS is new.
 */

#pragma once

#include <ndis.h>

#define R8168_TAG                   '8618'

/* Bring-up and diagnosis messages, in debug builds only */
#if DBG
#define R8168_TRACE(...)            DbgPrint("rtl8168: " __VA_ARGS__)
#else
#define R8168_TRACE(...)            ((void)0)
#endif

#define R8168_PCI_VENDOR_REALTEK    0x10EC
#define R8168_PCI_DEVICE_8168       0x8168

/* Registers (byte offsets in the memory range) */
#define R8168_REG_MAC0              0x00        /* station address, 6 bytes */
#define R8168_REG_MAC4              0x04
#define R8168_REG_MAR0              0x08        /* multicast hash, 8 bytes */
#define R8168_REG_MAR4              0x0C
#define R8168_REG_TALLY_LOW         0x10
#define R8168_REG_TALLY_HIGH        0x14
#define R8168_REG_TXDESC_LOW        0x20
#define R8168_REG_TXDESC_HIGH       0x24
#define R8168_REG_CHIPCMD           0x37        /* 8 bits */
#define R8168_REG_TXPOLL            0x38        /* 8 bits */
#define R8168_REG_INTRMASK          0x3C        /* 16 bits */
#define R8168_REG_INTRSTATUS        0x3E        /* 16 bits, write one to clear */
#define R8168_REG_TXCONFIG          0x40
#define R8168_REG_RXCONFIG          0x44
#define R8168_REG_CFG9346           0x50        /* 8 bits */
#define R8168_REG_CONFIG2           0x53        /* 8 bits */
#define R8168_REG_CONFIG3           0x54        /* 8 bits */
#define R8168_REG_CONFIG5           0x56        /* 8 bits */
#define R8168_REG_PHYSTATUS         0x6C        /* 8 bits */
#define R8168_REG_ERIDR             0x70
#define R8168_REG_ERIAR             0x74
#define R8168_REG_EPHYAR            0x80
#define R8168_REG_MACOCP            0xB0
#define R8168_REG_PHYOCP            0xB8
#define R8168_REG_DLLPR             0xD0        /* 8 bits */
#define R8168_REG_MCU               0xD3        /* 8 bits */
#define R8168_REG_RXMAXSIZE         0xDA        /* 16 bits */
#define R8168_REG_CPLUSCMD          0xE0        /* 16 bits */
#define R8168_REG_INTRMITIGATE      0xE2        /* 16 bits */
#define R8168_REG_RXDESC_LOW        0xE4
#define R8168_REG_RXDESC_HIGH       0xE8
#define R8168_REG_MAXTXSIZE         0xEC        /* 8 bits */
#define R8168_REG_MISC              0xF0
#define R8168_REG_MISC1             0xF2        /* 8 bits */
#define R8168_REGS_LENGTH           0x100

/* The ready/busy flag of the indirect access registers (ERIAR, EPHYAR, PHYOCP) and their write command */
#define R8168_INDIRECT_FLAG         0x80000000

/* Tally commands (in TALLY_LOW, next to the 64-byte aligned address) */
#define R8168_TALLY_RESET           0x00000001
#define R8168_TALLY_DUMP            0x00000008

/* ChipCmd */
#define R8168_CMD_TXENABLE          0x04
#define R8168_CMD_RXENABLE          0x08
#define R8168_CMD_RESET             0x10

/* TxPoll */
#define R8168_POLL_NORMAL           0x40

/* IntrMask, IntrStatus */
#define R8168_INT_RXOK              0x0001
#define R8168_INT_RXERR             0x0002
#define R8168_INT_TXOK              0x0004
#define R8168_INT_TXERR             0x0008
#define R8168_INT_LINK              0x0020
#define R8168_INT_WANTED            (R8168_INT_RXOK | R8168_INT_RXERR | R8168_INT_TXOK | R8168_INT_TXERR | \
                                     R8168_INT_LINK)

/* TxConfig */
#define R8168_TXCFG_DMA_UNLIMITED   0x00000700
#define R8168_TXCFG_IFG_NORMAL      0x03000000
#define R8168_TXCFG_AUTO_FIFO       0x00000080
#define R8168_TXCFG_EMPTY           0x00000800
#define R8168_TXCFG_VERSION_SHIFT   20
#define R8168_TXCFG_VERSION_MASK    0x7CF

/* RxConfig */
#define R8168_RXCFG_ALL_PHYS        0x00000001
#define R8168_RXCFG_MY_PHYS         0x00000002
#define R8168_RXCFG_MULTICAST       0x00000004
#define R8168_RXCFG_BROADCAST       0x00000008
#define R8168_RXCFG_ACCEPT_MASK     0x0000003F
#define R8168_RXCFG_DMA_UNLIMITED   0x00000700
#define R8168_RXCFG_EARLY_OFF       0x00000800
#define R8168_RXCFG_MULTI_EN        0x00004000
#define R8168_RXCFG_128_INT_EN      0x00008000
#define R8168_RXCFG_BASE            (R8168_RXCFG_128_INT_EN | R8168_RXCFG_MULTI_EN | \
                                     R8168_RXCFG_EARLY_OFF | R8168_RXCFG_DMA_UNLIMITED)

/* Cfg9346 */
#define R8168_CFG_LOCK              0x00
#define R8168_CFG_UNLOCK            0xC0

/* Config2, Config3, Config5 */
#define R8168_CONFIG2_CLKREQ        0x80
#define R8168_CONFIG3_READY_L23     0x02
#define R8168_CONFIG5_ASPM          0x01

/* PHYstatus */
#define R8168_PHYS_FULL_DUPLEX      0x01
#define R8168_PHYS_LINK             0x02
#define R8168_PHYS_10               0x04
#define R8168_PHYS_100              0x08
#define R8168_PHYS_1000             0x10

/* MCU */
#define R8168_MCU_LINK_LIST_READY   0x02
#define R8168_MCU_FIFOS_EMPTY       0x30
#define R8168_MCU_OOB               0x80

/* CPlusCmd: the bits that are kept from what the firmware left */
#define R8168_CPLUS_KEEP            0x2003

/* MISC */
#define R8168_MISC_RXDV_GATE        0x00080000

#define R8168_RXMAXSIZE_OPEN        0x4000
#define R8168_MAXTXSIZE_EARLY       0x27

/* PHY registers are addressed through the PHY OCP window: the clause 22 registers start at 0xA400,
   register R (0x10 to 0x17) of page P is at P * 16 + (R - 0x10) * 2 */
#define R8168_PHY_MII(Reg)          (0xA400 + (Reg) * 2)
#define R8168_PHY_STATUS            0xA420
#define R8168_PHY_STATE_MASK        0x0007
#define R8168_PHY_STATE_ON          0x0003
#define R8168_PHY_PARAM_ADDRESS     0xA436
#define R8168_PHY_PARAM_DATA        0xA438
#define R8168_PHY_TIMER_COUNT       0xC426

/* IEEE 802.3 clause 22 registers */
#define MII_BMCR                    0
#define MII_BMSR                    1
#define MII_PHYID1                  2
#define MII_PHYID2                  3
#define MII_ANAR                    4
#define MII_ANLPAR                  5
#define MII_GBCR                    9
#define MII_GBSR                    10
#define MII_MMD_CONTROL             13
#define MII_MMD_DATA                14
#define MII_BMCR_RESET              0x8000
#define MII_BMCR_AUTONEG            0x1000
#define MII_BMCR_POWERDOWN          0x0800
#define MII_BMCR_RESTART            0x0200
#define MII_ANAR_ALL                0x0DE1      /* 802.3, 10 and 100 half and full duplex, both pause bits */
#define MII_GBCR_1000FD             0x0200

/* Descriptors: the same layout for both rings, little endian */
typedef struct _R8168_DESC
{
    ULONG Status;
    ULONG Vlan;
    ULONGLONG Address;
} R8168_DESC, *PR8168_DESC;

C_ASSERT(sizeof(R8168_DESC) == 16);

#define R8168_DESC_OWN              0x80000000  /* the chip owns the descriptor */
#define R8168_DESC_RINGEND          0x40000000
#define R8168_DESC_FIRST            0x20000000
#define R8168_DESC_LAST             0x10000000
#define R8168_RXS_ERROR             0x00200000
#define R8168_RXS_LENGTH_MASK       0x00003FFF

/* The counters that the chip writes to memory on R8168_TALLY_DUMP */
typedef struct _R8168_TALLY
{
    ULONGLONG TxOk;
    ULONGLONG RxOk;
    ULONGLONG TxError;
    ULONG RxError;
    USHORT RxMissed;
    USHORT AlignError;
    ULONG TxOneCollision;
    ULONG TxMultiCollision;
    ULONGLONG RxUnicast;
    ULONGLONG RxBroadcast;
    ULONG RxMulticast;
    USHORT TxAborted;
    USHORT TxUnderrun;
} R8168_TALLY, *PR8168_TALLY;

C_ASSERT(sizeof(R8168_TALLY) == 64);

/* Driver layout */
#define R8168_TX_COUNT              128
#define R8168_TX_BUFFER_SIZE        2048
#define R8168_TX_PER_BLOCK          (PAGE_SIZE / R8168_TX_BUFFER_SIZE)
#define R8168_TX_BLOCKS             (R8168_TX_COUNT / R8168_TX_PER_BLOCK)
#define R8168_RX_MAX_COUNT          256
#define R8168_RX_MIN_COUNT          32
#define R8168_RX_BUFFER_SIZE        0x4000
#define R8168_RX_BUFFER_FIELD       0x3FFF      /* the size as the descriptor holds it */

#define R8168_ETH_HEADER            14
#define R8168_ETH_CRC               4
#define R8168_MTU                   1500
#define R8168_MAX_FRAME             (R8168_ETH_HEADER + R8168_MTU)
#define R8168_MAX_TAGGED_FRAME      (R8168_MAX_FRAME + 4)
#define R8168_MIN_FRAME             60
#define R8168_MAX_MULTICAST         64
#define R8168_MAX_FAILED_RESETS     10

C_ASSERT(R8168_MAX_TAGGED_FRAME <= R8168_TX_BUFFER_SIZE);

/* The control block: both rings (256-byte aligned) and the tally block (64-byte aligned) */
#define R8168_OFF_RXDESC            0
#define R8168_OFF_TXDESC            4096
#define R8168_OFF_TALLY             (R8168_OFF_TXDESC + 2048)
#define R8168_CTL_SIZE              8192

C_ASSERT(R8168_RX_MAX_COUNT * sizeof(R8168_DESC) <= R8168_OFF_TXDESC);
C_ASSERT(R8168_TX_COUNT * sizeof(R8168_DESC) <= R8168_OFF_TALLY - R8168_OFF_TXDESC);

/* One step of a bring-up table: Address is read, the bits of Clear are cleared, those of Set are set, and the
   result is written back. A Clear of all ones of the width writes Set without a read. */
typedef enum _R8168_STEP_BUS
{
    StepReg8,                       /* register, 8 bits */
    StepReg32,                      /* register, 32 bits */
    StepPcie,                       /* register of the PCIe PHY, 16 bits */
    StepEri,                        /* extended register, 32 bits */
    StepEriLow8,                    /* extended register: only its low byte is written */
    StepEriLow16,                   /* extended register: only its low two bytes are written */
    StepMac,                        /* MAC OCP register, 16 bits */
    StepPhy,                        /* PHY OCP register, 16 bits */
    StepPhyParam,                   /* PHY parameter, 16 bits */
    StepCall                        /* a function (Call) */
} R8168_STEP_BUS;

struct _R8168_ADAPTER;

typedef struct _R8168_STEP
{
    R8168_STEP_BUS Bus;
    USHORT Address;
    ULONG Clear;
    ULONG Set;
    VOID (*Call)(struct _R8168_ADAPTER *Adapter);
} R8168_STEP;

typedef struct _R8168_CHIP
{
    USHORT Version;                 /* TxConfig bits 20 to 30 under R8168_TXCFG_VERSION_MASK */
    PCSTR Name;
    const R8168_STEP *MacSteps;
    ULONG MacStepCount;
    const R8168_STEP *PhySteps;
    ULONG PhyStepCount;
} R8168_CHIP;

typedef struct _R8168_BLOCK
{
    PUCHAR Va;
    NDIS_PHYSICAL_ADDRESS Pa;
} R8168_BLOCK;

typedef struct _R8168_ADAPTER
{
    NDIS_HANDLE AdapterHandle;
    const R8168_CHIP *Chip;

    /* Registers */
    volatile PUCHAR Regs;
    NDIS_PHYSICAL_ADDRESS RegsPa;
    ULONG RegsLength;

    /* Interrupt */
    ULONG InterruptVector;
    ULONG InterruptLevel;
    ULONG InterruptFlags;
    BOOLEAN InterruptShared;
    BOOLEAN InterruptRegistered;
    BOOLEAN ShutdownRegistered;
    NDIS_MINIPORT_INTERRUPT Interrupt;
    _Interlocked_ volatile LONG Events;

    /* NDIS runs sends and the interrupt DPC one at a time, but not the reset, hang check and request handlers.
       Lock covers the flags below, the transmit ring and the indirect registers while Active is set. The receive
       ring belongs to the DPC while DpcRunning is set.
       A reset owns the chip and both rings from the moment it has set Resetting, cleared Active and seen
       DpcRunning clear, until it clears Resetting. There is one reset at a time. Halt and shutdown set GoingAway,
       which is never cleared: no reset begins after it, a reset in progress does not leave the chip running, and
       who set it stops the chip once that reset is over. */
    NDIS_SPIN_LOCK Lock;
    volatile BOOLEAN Active;
    volatile BOOLEAN DpcRunning;
    volatile BOOLEAN Resetting;
    volatile BOOLEAN GoingAway;
    ULONG DpcProcessor;
    BOOLEAN NeedReset;
    ULONG FailedResets;             /* in a row; the hang check asks for another one up to a limit */
    BOOLEAN AccessFailed;           /* an indirect register access timed out */

    /* Address, filter, link */
    UCHAR MacAddress[ETH_LENGTH_OF_ADDRESS];
    UCHAR MulticastList[R8168_MAX_MULTICAST][ETH_LENGTH_OF_ADDRESS];
    ULONG MulticastCount;
    ULONG PacketFilter;
    BOOLEAN LinkUp;
    BOOLEAN LinkTold;               /* the state that NDIS was told last */
    BOOLEAN LinkTelling;            /* one thread tells NDIS, so that the states arrive in their order */
    ULONG LinkSpeedMbps;

    /* Shared memory */
    PUCHAR Ctl;
    NDIS_PHYSICAL_ADDRESS CtlPa;
    R8168_BLOCK RxBuffer[R8168_RX_MAX_COUNT];
    R8168_BLOCK TxBlock[R8168_TX_BLOCKS];
    volatile R8168_TALLY *Tally;

    /* Receive ring */
    volatile R8168_DESC *RxDesc;
    ULONG RxCount;
    ULONG RxNext;

    /* Transmit ring */
    volatile R8168_DESC *TxDesc;
    PNDIS_PACKET TxPacket[R8168_TX_COUNT];
    ULONG TxProd;                   /* the next descriptor to fill */
    ULONG TxCons;                   /* the oldest one in flight */
    ULONG TxInFlight;

    /* Hang check */
    ULONG TxCompleted;
    ULONG TxCompletedSeen;
    ULONG TxStalledChecks;

    /* Statistics */
    ULONG64 TxOk;
    ULONG64 TxErrors;
    ULONG64 RxOk;
    ULONG64 RxErrors;

#if DBG
    _Interlocked_ volatile LONG InterruptCount;
    LONG InterruptCountSeen;
    ULONG InterruptLostChecks;
    ULONG AccessTimeouts;
    ULONG FramesTraced;
#endif
} R8168_ADAPTER, *PR8168_ADAPTER;

FORCEINLINE UCHAR
R8168Read8(PR8168_ADAPTER A, ULONG Reg)
{
    UCHAR V;
    NdisReadRegisterUchar(A->Regs + Reg, &V);
    return V;
}

FORCEINLINE USHORT
R8168Read16(PR8168_ADAPTER A, ULONG Reg)
{
    USHORT V;
    NdisReadRegisterUshort((PUSHORT)(A->Regs + Reg), &V);
    return V;
}

FORCEINLINE ULONG
R8168Read32(PR8168_ADAPTER A, ULONG Reg)
{
    ULONG V;
    NdisReadRegisterUlong((PULONG)(A->Regs + Reg), &V);
    return V;
}

FORCEINLINE VOID
R8168Write8(PR8168_ADAPTER A, ULONG Reg, UCHAR V)
{
    NdisWriteRegisterUchar(A->Regs + Reg, V);
}

FORCEINLINE VOID
R8168Write16(PR8168_ADAPTER A, ULONG Reg, USHORT V)
{
    NdisWriteRegisterUshort((PUSHORT)(A->Regs + Reg), V);
}

FORCEINLINE VOID
R8168Write32(PR8168_ADAPTER A, ULONG Reg, ULONG V)
{
    NdisWriteRegisterUlong((PULONG)(A->Regs + Reg), V);
}

/* hardware.c */
NDIS_STATUS R8168Identify(PR8168_ADAPTER Adapter);
NDIS_STATUS R8168PrepareChip(PR8168_ADAPTER Adapter);
NDIS_STATUS R8168ReadMacAddress(PR8168_ADAPTER Adapter);
NDIS_STATUS R8168StartPhy(PR8168_ADAPTER Adapter);
VOID R8168StartChip(PR8168_ADAPTER Adapter);
NDIS_STATUS R8168StopChip(PR8168_ADAPTER Adapter);
VOID R8168MaskInterrupts(PR8168_ADAPTER Adapter);
VOID R8168Delay(ULONG Microseconds);
VOID R8168WriteFilter(PR8168_ADAPTER Adapter);
VOID R8168LowPowerIdleOff(PR8168_ADAPTER Adapter);
BOOLEAN R8168TallyCommand(PR8168_ADAPTER Adapter, ULONG Command);
#if DBG
VOID R8168TracePhy(PR8168_ADAPTER Adapter, PCSTR Reason);
#endif

/* rtl8168.c */
VOID R8168ApplyFilter(PR8168_ADAPTER Adapter);
ULONG R8168QueryMissedFrames(PR8168_ADAPTER Adapter);

/* info.c */
NDIS_STATUS NTAPI MiniportQueryInformation(NDIS_HANDLE, NDIS_OID, PVOID, ULONG, PULONG, PULONG);
NDIS_STATUS NTAPI MiniportSetInformation(NDIS_HANDLE, NDIS_OID, PVOID, ULONG, PULONG, PULONG);
