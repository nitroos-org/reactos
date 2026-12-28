/*
 * PROJECT:     ReactOS Realtek RTL8168/8111 NDIS miniport driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver entry, initialisation, interrupts, transmit and receive
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * One transmit ring and one receive ring, one interrupt (line or message), no offloads. Frames are copied to and
 * from buffers that the driver owns: a send fills the transmit buffer of one descriptor, a received frame is
 * indicated from its buffer and the buffer goes back to the chip at once.
 */

#include "rtl8168.h"

/* Takes the right to access memory away from the chip. TRUE: it has none, or it is gone from the bus. */
static
BOOLEAN
R8168DisableBusMaster(
    _In_ PR8168_ADAPTER Adapter)
{
    const ULONG Offset = FIELD_OFFSET(PCI_COMMON_CONFIG, Command);
    USHORT Command = 0;

    if (NdisReadPciSlotInformation(Adapter->AdapterHandle, 0, Offset, &Command, sizeof(Command)) != sizeof(Command))
        return FALSE;
    if (Command == 0xFFFF || !(Command & PCI_ENABLE_BUS_MASTER))
        return TRUE;

    Command &= ~PCI_ENABLE_BUS_MASTER;
    NdisWritePciSlotInformation(Adapter->AdapterHandle, 0, Offset, &Command, sizeof(Command));

    Command = PCI_ENABLE_BUS_MASTER;
    if (NdisReadPciSlotInformation(Adapter->AdapterHandle, 0, Offset, &Command, sizeof(Command)) != sizeof(Command))
        return FALSE;
    return Command == 0xFFFF || !(Command & PCI_ENABLE_BUS_MASTER);
}

static
VOID
R8168FreeSharedMemory(
    _In_ PR8168_ADAPTER Adapter)
{
    UINT i;

    for (i = 0; i < R8168_RX_MAX_COUNT; i++)
    {
        if (Adapter->RxBuffer[i].Va != NULL)
            NdisMFreeSharedMemory(Adapter->AdapterHandle, R8168_RX_BUFFER_SIZE, TRUE,
                                  Adapter->RxBuffer[i].Va, Adapter->RxBuffer[i].Pa);
    }
    for (i = 0; i < R8168_TX_BLOCKS; i++)
    {
        if (Adapter->TxBlock[i].Va != NULL)
            NdisMFreeSharedMemory(Adapter->AdapterHandle, PAGE_SIZE, TRUE,
                                  Adapter->TxBlock[i].Va, Adapter->TxBlock[i].Pa);
    }
    if (Adapter->Ctl != NULL)
        NdisMFreeSharedMemory(Adapter->AdapterHandle, R8168_CTL_SIZE, TRUE, Adapter->Ctl, Adapter->CtlPa);
}

/* The registers are behind the first memory BAR; a second one holds the table of the message interrupts */
static
NDIS_STATUS
R8168ParseResources(
    _In_ PR8168_ADAPTER Adapter,
    _In_ PNDIS_RESOURCE_LIST ResourceList,
    _In_ PPCI_COMMON_CONFIG PciConfig)
{
    ULONGLONG BarAddress = 0;
    BOOLEAN HaveInterrupt = FALSE, Exact = FALSE;
    UINT i;

    for (i = 0; i < PCI_TYPE0_ADDRESSES; i++)
    {
        ULONG Bar = PciConfig->u.type0.BaseAddresses[i];

        if ((Bar & PCI_ADDRESS_IO_SPACE) || (Bar & PCI_ADDRESS_MEMORY_ADDRESS_MASK) == 0)
            continue;
        BarAddress = Bar & PCI_ADDRESS_MEMORY_ADDRESS_MASK;
        if ((Bar & PCI_ADDRESS_MEMORY_TYPE_MASK) == PCI_TYPE_64BIT && i + 1 < PCI_TYPE0_ADDRESSES)
            BarAddress |= (ULONGLONG)PciConfig->u.type0.BaseAddresses[i + 1] << 32;
        break;
    }

    for (i = 0; i < ResourceList->Count; i++)
    {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR Res = &ResourceList->PartialDescriptors[i];

        switch (Res->Type)
        {
            case CmResourceTypeInterrupt:
                Adapter->InterruptVector = Res->u.Interrupt.Vector;
                Adapter->InterruptLevel = Res->u.Interrupt.Level;
                Adapter->InterruptShared = (Res->ShareDisposition == CmResourceShareShared);
                Adapter->InterruptFlags = Res->Flags;
                HaveInterrupt = TRUE;
                R8168_TRACE("interrupt: vector %lx level %lx flags %x (%s)\n",
                            Res->u.Interrupt.Vector, Res->u.Interrupt.Level, Res->Flags,
                            (Res->Flags & CM_RESOURCE_INTERRUPT_MESSAGE) ? "message" : "line");
                break;

            case CmResourceTypeMemory:
                R8168_TRACE("memory: %08lx%08lx length %lx\n", Res->u.Memory.Start.HighPart,
                            Res->u.Memory.Start.LowPart, Res->u.Memory.Length);
                if (Res->u.Memory.Length < R8168_REGS_LENGTH || Exact)
                    break;
                /* The range the BAR points at, or the first one when the addresses are not the same */
                Exact = (Res->u.Memory.Start.QuadPart == (LONGLONG)BarAddress);
                if (Exact || Adapter->RegsLength == 0)
                {
                    Adapter->RegsPa = Res->u.Memory.Start;
                    Adapter->RegsLength = Res->u.Memory.Length;
                }
                break;

            default:
                break;
        }
    }

    if (Adapter->RegsLength == 0 || !HaveInterrupt)
    {
        DbgPrint("rtl8168: the adapter did not get the memory range and the interrupt it needs\n");
        return NDIS_STATUS_RESOURCES;
    }
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
R8168QueryResources(
    _In_ PR8168_ADAPTER Adapter,
    _In_ NDIS_HANDLE WrapperConfigurationContext,
    _In_ PPCI_COMMON_CONFIG PciConfig)
{
    PNDIS_RESOURCE_LIST ResourceList = NULL;
    UINT Size = 0;
    NDIS_STATUS Status;

    NdisMQueryAdapterResources(&Status, WrapperConfigurationContext, ResourceList, &Size);
    if (Status != NDIS_STATUS_RESOURCES)
        return NDIS_STATUS_FAILURE;
    Status = NdisAllocateMemoryWithTag((PVOID*)&ResourceList, Size, R8168_TAG);
    if (Status != NDIS_STATUS_SUCCESS)
        return NDIS_STATUS_RESOURCES;

    NdisMQueryAdapterResources(&Status, WrapperConfigurationContext, ResourceList, &Size);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = R8168ParseResources(Adapter, ResourceList, PciConfig);
    NdisFreeMemory(ResourceList, Size, 0);
    return Status;
}

static
NDIS_STATUS
R8168AllocateMemory(
    _In_ PR8168_ADAPTER Adapter)
{
    UINT i;

    NdisMAllocateSharedMemory(Adapter->AdapterHandle, R8168_CTL_SIZE, TRUE, (PVOID*)&Adapter->Ctl, &Adapter->CtlPa);
    if (Adapter->Ctl == NULL)
        return NDIS_STATUS_RESOURCES;
    RtlZeroMemory(Adapter->Ctl, R8168_CTL_SIZE);
    Adapter->RxDesc = (volatile R8168_DESC*)(Adapter->Ctl + R8168_OFF_RXDESC);
    Adapter->TxDesc = (volatile R8168_DESC*)(Adapter->Ctl + R8168_OFF_TXDESC);
    Adapter->Tally = (volatile R8168_TALLY*)(Adapter->Ctl + R8168_OFF_TALLY);

    for (i = 0; i < R8168_TX_BLOCKS; i++)
    {
        NdisMAllocateSharedMemory(Adapter->AdapterHandle, PAGE_SIZE, TRUE,
                                  (PVOID*)&Adapter->TxBlock[i].Va, &Adapter->TxBlock[i].Pa);
        if (Adapter->TxBlock[i].Va == NULL)
            return NDIS_STATUS_RESOURCES;
    }

    /* Each receive buffer is contiguous memory of its own; the ring is as long as the buffers that could be had */
    for (i = 0; i < R8168_RX_MAX_COUNT; i++)
    {
        NdisMAllocateSharedMemory(Adapter->AdapterHandle, R8168_RX_BUFFER_SIZE, TRUE,
                                  (PVOID*)&Adapter->RxBuffer[i].Va, &Adapter->RxBuffer[i].Pa);
        if (Adapter->RxBuffer[i].Va == NULL)
            break;
        /* The length of a frame is what the chip says. If it says more than it has written, the rest that is
           indicated is zeros or part of an earlier frame, but never other memory of the system. */
        RtlZeroMemory(Adapter->RxBuffer[i].Va, R8168_RX_BUFFER_SIZE);
    }
    Adapter->RxCount = i;
    R8168_TRACE("%lu receive buffers, %u transmit buffers\n", Adapter->RxCount, R8168_TX_COUNT);
    return (Adapter->RxCount >= R8168_RX_MIN_COUNT) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_RESOURCES;
}

static
VOID
R8168GiveReceiveBuffer(
    _In_ PR8168_ADAPTER Adapter,
    _In_ ULONG Index)
{
    volatile R8168_DESC *D = &Adapter->RxDesc[Index];

    D->Vlan = 0;
    D->Address = Adapter->RxBuffer[Index].Pa.QuadPart;
    KeMemoryBarrier();
    D->Status = R8168_DESC_OWN | R8168_RX_BUFFER_FIELD |
                ((Index == Adapter->RxCount - 1) ? R8168_DESC_RINGEND : 0);
}

/* The caller owns the adapter and the chip is reset: empty rings, running chip, interrupts on. When it fails, or
   when the adapter began to go away meanwhile, the chip is stopped again. */
static
NDIS_STATUS
R8168Activate(
    _In_ PR8168_ADAPTER Adapter)
{
    ULONG i;

    for (i = 0; i < Adapter->RxCount; i++)
        R8168GiveReceiveBuffer(Adapter, i);
    Adapter->RxNext = 0;

    for (i = 0; i < R8168_TX_COUNT; i++)
    {
        Adapter->TxDesc[i].Vlan = 0;
        Adapter->TxDesc[i].Address = 0;
        Adapter->TxDesc[i].Status = (i == R8168_TX_COUNT - 1) ? R8168_DESC_RINGEND : 0;
    }
    Adapter->TxProd = 0;
    Adapter->TxCons = 0;
    Adapter->TxInFlight = 0;
    Adapter->TxStalledChecks = 0;
    KeMemoryBarrier();

    Adapter->AccessFailed = FALSE;
    R8168StartChip(Adapter);

    NdisAcquireSpinLock(&Adapter->Lock);
    if (!Adapter->GoingAway && !Adapter->AccessFailed)
    {
        /* A filter that was set while the adapter was not active */
        R8168WriteFilter(Adapter);
        Adapter->NeedReset = FALSE;
        Adapter->Active = TRUE;
        R8168Write16(Adapter, R8168_REG_INTRMASK, R8168_INT_WANTED);
        NdisReleaseSpinLock(&Adapter->Lock);
        return NDIS_STATUS_SUCCESS;
    }
    NdisReleaseSpinLock(&Adapter->Lock);

    R8168StopChip(Adapter);
    return NDIS_STATUS_HARD_ERRORS;
}

/* Makes the caller the owner of the chip and the rings, until R8168EndReset */
static
NDIS_STATUS
R8168BeginReset(
    _In_ PR8168_ADAPTER Adapter)
{
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;

    NdisAcquireSpinLock(&Adapter->Lock);
    if (Adapter->GoingAway)
    {
        Status = NDIS_STATUS_FAILURE;
    }
    else if (Adapter->Resetting)
    {
        Status = NDIS_STATUS_RESET_IN_PROGRESS;
    }
    else if (Adapter->DpcRunning && Adapter->DpcProcessor == KeGetCurrentProcessorNumber())
    {
        /* Called from inside the interrupt DPC, which cannot be waited for. The next hang check asks again. */
        Adapter->NeedReset = TRUE;
        Status = NDIS_STATUS_FAILURE;
    }
    else
    {
        Adapter->Resetting = TRUE;
        Adapter->Active = FALSE;
    }
    NdisReleaseSpinLock(&Adapter->Lock);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    while (Adapter->DpcRunning)
        NdisStallExecution(10);
    return NDIS_STATUS_SUCCESS;
}

/* A failed reset leaves the adapter inactive with the chip stopped. The hang check asks for another one. */
static
VOID
R8168EndReset(
    _In_ PR8168_ADAPTER Adapter,
    _In_ NDIS_STATUS Status)
{
    ULONG Failed;

    NdisAcquireSpinLock(&Adapter->Lock);
    if (Status == NDIS_STATUS_SUCCESS)
        Adapter->FailedResets = 0;
    else if (!Adapter->GoingAway)
        Adapter->FailedResets++;
    Failed = Adapter->FailedResets;
    Adapter->NeedReset = FALSE;
    Adapter->Resetting = FALSE;
    NdisReleaseSpinLock(&Adapter->Lock);

    if (Failed == R8168_MAX_FAILED_RESETS)
        DbgPrint("rtl8168: %lu resets in a row have failed, the adapter stays off\n", Failed);
}

/* No reset begins after this and none leaves the chip running. The caller stops the chip after it.
   Milliseconds limits the wait for a reset and an interrupt DPC in progress, 0 is no limit. */
static
VOID
R8168GoAway(
    _In_ PR8168_ADAPTER Adapter,
    _In_ ULONG Milliseconds)
{
    ULONG Waited = 0;

    NdisAcquireSpinLock(&Adapter->Lock);
    Adapter->GoingAway = TRUE;
    Adapter->Active = FALSE;
    NdisReleaseSpinLock(&Adapter->Lock);

    while (Adapter->Resetting || Adapter->DpcRunning)
    {
        if (Milliseconds != 0 && Waited >= Milliseconds)
        {
            DbgPrint("rtl8168: a reset or an interrupt DPC does not end\n");
            break;
        }
        R8168Delay(10000);
        Waited += 10;
    }
}

/* After the chip has stopped: what was on the transmit ring did not go out. A packet leaves the ring under the
   lock, so it is completed once. */
static
VOID
R8168AbortSends(
    _In_ PR8168_ADAPTER Adapter)
{
    UINT i;

    for (i = 0; i < R8168_TX_COUNT; i++)
    {
        PNDIS_PACKET Packet;

        NdisAcquireSpinLock(&Adapter->Lock);
        Packet = Adapter->TxPacket[Adapter->TxCons];
        Adapter->TxPacket[Adapter->TxCons] = NULL;
        Adapter->TxCons = (Adapter->TxCons + 1) % R8168_TX_COUNT;
        if (Packet != NULL)
        {
            Adapter->TxInFlight--;
            Adapter->TxErrors++;
        }
        NdisReleaseSpinLock(&Adapter->Lock);

        if (Packet != NULL)
            NdisMSendComplete(Adapter->AdapterHandle, Packet, NDIS_STATUS_REQUEST_ABORTED);
    }
}

VOID
R8168ApplyFilter(
    _In_ PR8168_ADAPTER Adapter)
{
    NdisAcquireSpinLock(&Adapter->Lock);
    if (Adapter->Active)
        R8168WriteFilter(Adapter);
    NdisReleaseSpinLock(&Adapter->Lock);
}

/* Frames the chip had no descriptor for */
ULONG
R8168QueryMissedFrames(
    _In_ PR8168_ADAPTER Adapter)
{
    NdisAcquireSpinLock(&Adapter->Lock);
    if (Adapter->Active)
        R8168TallyCommand(Adapter, R8168_TALLY_DUMP);
    NdisReleaseSpinLock(&Adapter->Lock);
    return Adapter->Tally->RxMissed;
}

#if DBG
/* Everything needed to tell where frames stop. Called with the lock held while the adapter is active. */
static
VOID
R8168TraceState(
    _In_ PR8168_ADAPTER Adapter,
    _In_ PCSTR Reason)
{
    ULONG i;

    R8168_TRACE("%s: IntrMask %04x IntrStatus %04x ChipCmd %02x TxPoll %02x TxConfig %08lx RxConfig %08lx "
                "PHYstatus %02x MCU %02x, %ld interrupts\n", Reason,
                R8168Read16(Adapter, R8168_REG_INTRMASK), R8168Read16(Adapter, R8168_REG_INTRSTATUS),
                R8168Read8(Adapter, R8168_REG_CHIPCMD), R8168Read8(Adapter, R8168_REG_TXPOLL),
                R8168Read32(Adapter, R8168_REG_TXCONFIG), R8168Read32(Adapter, R8168_REG_RXCONFIG),
                R8168Read8(Adapter, R8168_REG_PHYSTATUS), R8168Read8(Adapter, R8168_REG_MCU),
                Adapter->InterruptCount);
    R8168_TRACE("transmit ring: next %lu oldest %lu in flight %lu; receive ring: next %lu of %lu; "
                "sent %I64u failed %I64u received %I64u bad %I64u\n",
                Adapter->TxProd, Adapter->TxCons, Adapter->TxInFlight, Adapter->RxNext, Adapter->RxCount,
                Adapter->TxOk, Adapter->TxErrors, Adapter->RxOk, Adapter->RxErrors);
    for (i = 0; i < 4; i++)
    {
        ULONG Tx = (Adapter->TxCons + i) % R8168_TX_COUNT;
        ULONG Rx = (Adapter->RxNext + i) % Adapter->RxCount;

        R8168_TRACE("  transmit %3lu: %08lx %08lx %08lx%08lx   receive %3lu: %08lx %08lx %08lx%08lx\n",
                    Tx, Adapter->TxDesc[Tx].Status, Adapter->TxDesc[Tx].Vlan,
                    (ULONG)(Adapter->TxDesc[Tx].Address >> 32), (ULONG)Adapter->TxDesc[Tx].Address,
                    Rx, Adapter->RxDesc[Rx].Status, Adapter->RxDesc[Rx].Vlan,
                    (ULONG)(Adapter->RxDesc[Rx].Address >> 32), (ULONG)Adapter->RxDesc[Rx].Address);
    }
    if (R8168TallyCommand(Adapter, R8168_TALLY_DUMP))
    {
        R8168_TRACE("chip counters: sent %I64u errors %I64u aborted %u underrun %u; received %I64u errors %lu "
                    "missed %u alignment %u\n",
                    Adapter->Tally->TxOk, Adapter->Tally->TxError, Adapter->Tally->TxAborted,
                    Adapter->Tally->TxUnderrun, Adapter->Tally->RxOk, Adapter->Tally->RxError,
                    Adapter->Tally->RxMissed, Adapter->Tally->AlignError);
    }
}
#endif

/* Reads the link state and tells NDIS about a change. An adapter that is off after a failed reset has no link. */
static
VOID
R8168UpdateLink(
    _In_ PR8168_ADAPTER Adapter)
{
    UCHAR PhyStatus;
    BOOLEAN Up;

    NdisAcquireSpinLock(&Adapter->Lock);
    if (Adapter->Active)
    {
        PhyStatus = R8168Read8(Adapter, R8168_REG_PHYSTATUS);
        Up = (PhyStatus & R8168_PHYS_LINK) != 0;
        if (PhyStatus != 0xFF && Up != Adapter->LinkUp)
        {
            Adapter->LinkUp = Up;
            Adapter->TxStalledChecks = 0;
            if (Up)
            {
                Adapter->LinkSpeedMbps = (PhyStatus & R8168_PHYS_1000) ? 1000 :
                                         (PhyStatus & R8168_PHYS_100) ? 100 : 10;
                R8168LowPowerIdleOff(Adapter);
                /* The hang check asks for a reset then */
                if (Adapter->AccessFailed)
                    Adapter->NeedReset = TRUE;
                /* What was queued while the link was down */
                if (Adapter->TxInFlight != 0)
                    R8168Write8(Adapter, R8168_REG_TXPOLL, R8168_POLL_NORMAL);
            }
#if DBG
            if (Up)
                R8168_TRACE("link up, %lu Mbit/s %s duplex\n", Adapter->LinkSpeedMbps,
                            (PhyStatus & R8168_PHYS_FULL_DUPLEX) ? "full" : "half");
            else
                R8168_TRACE("link down\n");
            R8168TracePhy(Adapter, Up ? "with link" : "without link");
            R8168TraceState(Adapter, "link change");
#endif
        }
    }
    else if (Adapter->FailedResets != 0 && !Adapter->Resetting)
    {
        Adapter->LinkUp = FALSE;
    }

    /* The interrupt DPC and the hang check can both be here. One of them tells NDIS, for the other one too, so
       that the last thing NDIS hears is the present state. */
    if (!Adapter->LinkTelling)
    {
        Adapter->LinkTelling = TRUE;
        while (Adapter->LinkTold != Adapter->LinkUp)
        {
            Up = Adapter->LinkUp;
            Adapter->LinkTold = Up;
            NdisReleaseSpinLock(&Adapter->Lock);
            NdisMIndicateStatus(Adapter->AdapterHandle,
                                Up ? NDIS_STATUS_MEDIA_CONNECT : NDIS_STATUS_MEDIA_DISCONNECT, NULL, 0);
            NdisMIndicateStatusComplete(Adapter->AdapterHandle);
            NdisAcquireSpinLock(&Adapter->Lock);
        }
        Adapter->LinkTelling = FALSE;
    }
    NdisReleaseSpinLock(&Adapter->Lock);
}

/* The chip selects group addresses by a hash with 64 values, so it also passes groups that are not in the list */
static
BOOLEAN
R8168IsWantedFrame(
    _In_ PR8168_ADAPTER Adapter,
    _In_reads_(ETH_LENGTH_OF_ADDRESS) const UCHAR *Destination)
{
    BOOLEAN Wanted;
    ULONG i;

    /* No protocol is bound before the filter has been set */
    if (Adapter->PacketFilter == 0)
        return FALSE;
    if (!ETH_IS_MULTICAST(Destination) || ETH_IS_BROADCAST(Destination))
        return TRUE;

    NdisDprAcquireSpinLock(&Adapter->Lock);
    Wanted = (Adapter->PacketFilter & (NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_PROMISCUOUS)) != 0;
    for (i = 0; !Wanted && i < Adapter->MulticastCount; i++)
    {
        UINT Different;

        ETH_COMPARE_NETWORK_ADDRESSES_EQ(Destination, Adapter->MulticastList[i], &Different);
        Wanted = !Different;
    }
    NdisDprReleaseSpinLock(&Adapter->Lock);
    return Wanted;
}

/* Indicates the received frames and gives their buffers back.
   One turn of the ring is enough: the frames that were there when the interrupt was acknowledged fit in it, and a
   later one sets the interrupt status again. */
static
VOID
R8168Receive(
    _In_ PR8168_ADAPTER Adapter)
{
    BOOLEAN GotAny = FALSE;
    ULONG Budget;

    for (Budget = Adapter->RxCount; Budget != 0 && Adapter->Active; Budget--)
    {
        ULONG Index = Adapter->RxNext;
        ULONG Status = Adapter->RxDesc[Index].Status;
        ULONG Length;

        if (Status & R8168_DESC_OWN)
            break;
        KeMemoryBarrier();

        /* The length includes the CRC. A frame that is in error, spans buffers or is too long is dropped. */
        Length = Status & R8168_RXS_LENGTH_MASK;
        if ((Status & (R8168_DESC_FIRST | R8168_DESC_LAST | R8168_RXS_ERROR)) == (R8168_DESC_FIRST | R8168_DESC_LAST) &&
            Length >= R8168_ETH_HEADER + R8168_ETH_CRC && Length <= R8168_MAX_TAGGED_FRAME + R8168_ETH_CRC)
        {
            PUCHAR Frame = Adapter->RxBuffer[Index].Va;

#if DBG
            if (Adapter->FramesTraced < 8)
            {
                Adapter->FramesTraced++;
                R8168_TRACE("received: descriptor %lu status %08lx\n", Index, Status);
            }
#endif
            if (R8168IsWantedFrame(Adapter, Frame))
            {
                Adapter->RxOk++;
                Length -= R8168_ETH_HEADER + R8168_ETH_CRC;
                NdisMEthIndicateReceive(Adapter->AdapterHandle, NULL, (PCHAR)Frame, R8168_ETH_HEADER,
                                        (PCHAR)(Frame + R8168_ETH_HEADER), Length, Length);
                GotAny = TRUE;
            }
        }
        else
        {
            Adapter->RxErrors++;
#if DBG
            if (Adapter->RxErrors <= 16)
                R8168_TRACE("dropped: descriptor %lu status %08lx\n", Index, Status);
#endif
        }

        R8168GiveReceiveBuffer(Adapter, Index);
        Adapter->RxNext = (Index + 1) % Adapter->RxCount;
    }

    if (GotAny)
        NdisMEthIndicateReceiveComplete(Adapter->AdapterHandle);
}

static
VOID
R8168CompleteSends(
    _In_ PR8168_ADAPTER Adapter)
{
    PNDIS_PACKET Done[32];
    UINT Count, i;

    do
    {
        Count = 0;
        NdisAcquireSpinLock(&Adapter->Lock);
        while (Adapter->Active && Adapter->TxInFlight != 0 && Count < RTL_NUMBER_OF(Done) &&
               !(Adapter->TxDesc[Adapter->TxCons].Status & R8168_DESC_OWN))
        {
            Done[Count++] = Adapter->TxPacket[Adapter->TxCons];
            Adapter->TxPacket[Adapter->TxCons] = NULL;
            Adapter->TxCons = (Adapter->TxCons + 1) % R8168_TX_COUNT;
            Adapter->TxInFlight--;
            Adapter->TxCompleted++;
            Adapter->TxOk++;
        }
        /* The chip can miss a poll request that comes while it finishes the frame before */
        if (Count != 0 && Adapter->Active && Adapter->TxInFlight != 0)
            R8168Write8(Adapter, R8168_REG_TXPOLL, R8168_POLL_NORMAL);
        NdisReleaseSpinLock(&Adapter->Lock);

        for (i = 0; i < Count; i++)
            NdisMSendComplete(Adapter->AdapterHandle, Done[i], NDIS_STATUS_SUCCESS);
    } while (Count == RTL_NUMBER_OF(Done));
}

/* Masks and acknowledges. An event that comes later stays in the status register and raises the interrupt when
   the DPC takes the mask off, so a message interrupt is not lost either. */
static
VOID
NTAPI
MiniportISR(
    OUT PBOOLEAN InterruptRecognized,
    OUT PBOOLEAN QueueMiniportHandleInterrupt,
    IN NDIS_HANDLE MiniportAdapterContext)
{
    PR8168_ADAPTER Adapter = MiniportAdapterContext;
    USHORT Status = R8168Read16(Adapter, R8168_REG_INTRSTATUS);

    *InterruptRecognized = FALSE;
    *QueueMiniportHandleInterrupt = FALSE;

    /* All ones: the adapter is gone. An event under a closed mask did not raise this interrupt, another device on
       the line did. */
    if (Status == 0xFFFF || !(Status & R8168Read16(Adapter, R8168_REG_INTRMASK)))
        return;

    R8168Write16(Adapter, R8168_REG_INTRMASK, 0);
    R8168Write16(Adapter, R8168_REG_INTRSTATUS, Status);
    /* The read brings the writes to the chip, so that a line interrupt is no longer asserted when this returns */
    R8168Read16(Adapter, R8168_REG_INTRMASK);
    _InterlockedOr(&Adapter->Events, Status);
#if DBG
    if (_InterlockedIncrement(&Adapter->InterruptCount) <= 8)
        R8168_TRACE("interrupt %ld: status %04x\n", Adapter->InterruptCount, Status);
#endif

    *InterruptRecognized = TRUE;
    *QueueMiniportHandleInterrupt = TRUE;
}

static
VOID
NTAPI
MiniportHandleInterrupt(
    IN NDIS_HANDLE MiniportAdapterContext)
{
    PR8168_ADAPTER Adapter = MiniportAdapterContext;
    LONG Events;

    NdisDprAcquireSpinLock(&Adapter->Lock);
    if (!Adapter->Active)
    {
        NdisDprReleaseSpinLock(&Adapter->Lock);
        return;
    }
    Adapter->DpcProcessor = KeGetCurrentProcessorNumber();
    Adapter->DpcRunning = TRUE;
    NdisDprReleaseSpinLock(&Adapter->Lock);

    Events = _InterlockedExchange(&Adapter->Events, 0);
    if (Events & R8168_INT_LINK)
        R8168UpdateLink(Adapter);
    R8168Receive(Adapter);
    R8168CompleteSends(Adapter);

    NdisDprAcquireSpinLock(&Adapter->Lock);
    if (Adapter->Active)
        R8168Write16(Adapter, R8168_REG_INTRMASK, R8168_INT_WANTED);
    Adapter->DpcRunning = FALSE;
    NdisDprReleaseSpinLock(&Adapter->Lock);
}

/* Copies the packet into the buffer of the next descriptor. Called with the lock held. */
static
NDIS_STATUS
R8168QueuePacket(
    _In_ PR8168_ADAPTER Adapter,
    _In_ PNDIS_PACKET Packet)
{
    ULONG Slot = Adapter->TxProd;
    const R8168_BLOCK *Block = &Adapter->TxBlock[Slot / R8168_TX_PER_BLOCK];
    ULONG Offset = (Slot % R8168_TX_PER_BLOCK) * R8168_TX_BUFFER_SIZE;
    volatile R8168_DESC *D = &Adapter->TxDesc[Slot];
    PNDIS_BUFFER Buffer;
    UINT Total, Copied = 0;

    if (!Adapter->Active)
        return NDIS_STATUS_FAILURE;
    if (Adapter->TxInFlight == R8168_TX_COUNT)
        return NDIS_STATUS_RESOURCES;

    NdisQueryPacket(Packet, NULL, NULL, &Buffer, &Total);
    if (Total < R8168_ETH_HEADER || Total > R8168_MAX_TAGGED_FRAME)
    {
        Adapter->TxErrors++;
        return NDIS_STATUS_INVALID_LENGTH;
    }

    while (Buffer != NULL && Copied < Total)
    {
        PVOID Va;
        UINT Length;

        NdisQueryBufferSafe(Buffer, &Va, &Length, NormalPagePriority);
        if (Va == NULL)
        {
            Adapter->TxErrors++;
            return NDIS_STATUS_FAILURE;
        }
        Length = min(Length, Total - Copied);
        NdisMoveMemory(Block->Va + Offset + Copied, Va, Length);
        Copied += Length;
        NdisGetNextBuffer(Buffer, &Buffer);
    }
    if (Copied < R8168_MIN_FRAME)
    {
        NdisZeroMemory(Block->Va + Offset + Copied, R8168_MIN_FRAME - Copied);
        Copied = R8168_MIN_FRAME;
    }

    Adapter->TxPacket[Slot] = Packet;
    D->Address = Block->Pa.QuadPart + Offset;
    D->Vlan = 0;
    KeMemoryBarrier();
    D->Status = R8168_DESC_OWN | R8168_DESC_FIRST | R8168_DESC_LAST | Copied |
                ((Slot == R8168_TX_COUNT - 1) ? R8168_DESC_RINGEND : 0);

    Adapter->TxProd = (Slot + 1) % R8168_TX_COUNT;
    Adapter->TxInFlight++;
    return NDIS_STATUS_PENDING;
}

static
VOID
NTAPI
MiniportSendPackets(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PPNDIS_PACKET PacketArray,
    _In_ UINT NumberOfPackets)
{
    PR8168_ADAPTER Adapter = MiniportAdapterContext;
    BOOLEAN Queued = FALSE;
    UINT i;

    NdisAcquireSpinLock(&Adapter->Lock);
    for (i = 0; i < NumberOfPackets; i++)
    {
        NDIS_STATUS Status = R8168QueuePacket(Adapter, PacketArray[i]);

        NDIS_SET_PACKET_STATUS(PacketArray[i], Status);
        Queued |= (Status == NDIS_STATUS_PENDING);
    }
    if (Queued)
    {
        KeMemoryBarrier();
        R8168Write8(Adapter, R8168_REG_TXPOLL, R8168_POLL_NORMAL);
    }
    NdisReleaseSpinLock(&Adapter->Lock);
}

/* Also looks after what an interrupt should have told: with a lost interrupt the link state is still right */
static
BOOLEAN
NTAPI
MiniportCheckForHang(
    IN NDIS_HANDLE MiniportAdapterContext)
{
    PR8168_ADAPTER Adapter = MiniportAdapterContext;
    BOOLEAN Hung;

    R8168UpdateLink(Adapter);

    NdisAcquireSpinLock(&Adapter->Lock);
    Hung = Adapter->NeedReset;
    if (Adapter->Active)
    {
        if (Adapter->LinkUp && Adapter->TxInFlight != 0 && Adapter->TxCompleted == Adapter->TxCompletedSeen)
            Adapter->TxStalledChecks++;
        else
            Adapter->TxStalledChecks = 0;
        Adapter->TxCompletedSeen = Adapter->TxCompleted;
        if (Adapter->TxStalledChecks >= 2)
            Hung = TRUE;

#if DBG
        if ((R8168Read16(Adapter, R8168_REG_INTRSTATUS) & R8168Read16(Adapter, R8168_REG_INTRMASK)) != 0 &&
            Adapter->InterruptCount == Adapter->InterruptCountSeen)
        {
            if (++Adapter->InterruptLostChecks == 2)
                R8168TraceState(Adapter, "THE CHIP ASSERTS ITS INTERRUPT BUT THE HANDLER IS NOT CALLED");
        }
        else
        {
            Adapter->InterruptLostChecks = 0;
        }
        Adapter->InterruptCountSeen = Adapter->InterruptCount;
        if (Hung)
            R8168TraceState(Adapter, "transmit does not progress, reset requested");
#endif
    }
    else if (!Adapter->Resetting && !Adapter->GoingAway && Adapter->FailedResets != 0 &&
             Adapter->FailedResets < R8168_MAX_FAILED_RESETS)
    {
        Hung = TRUE;
    }
    NdisReleaseSpinLock(&Adapter->Lock);
    return Hung;
}

static
NDIS_STATUS
NTAPI
MiniportReset(
    OUT PBOOLEAN AddressingReset,
    IN NDIS_HANDLE MiniportAdapterContext)
{
    PR8168_ADAPTER Adapter = MiniportAdapterContext;
    NDIS_STATUS Status;

    *AddressingReset = FALSE;

    Status = R8168BeginReset(Adapter);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    Status = R8168StopChip(Adapter);
    R8168AbortSends(Adapter);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = R8168Activate(Adapter);
    R8168_TRACE("reset: status %lx\n", Status);
    R8168EndReset(Adapter, Status);
    return Status;
}

/* At power off, restart or a bug check: no DMA into the memory of whatever runs next */
static
VOID
NTAPI
MiniportShutdown(
    IN PVOID ShutdownContext)
{
    PR8168_ADAPTER Adapter = ShutdownContext;

    if (KeGetCurrentIrql() <= DISPATCH_LEVEL)
    {
        R8168GoAway(Adapter, 1000);
    }
    else
    {
        /* After a bug check whoever holds the lock may never release it, and a reset or a DPC may never end */
        Adapter->GoingAway = TRUE;
        Adapter->Active = FALSE;
        KeMemoryBarrier();
    }

    /* The access to the PCI configuration space takes a lock, which is not safe after a bug check */
    if (R8168StopChip(Adapter) != NDIS_STATUS_SUCCESS && KeGetCurrentIrql() <= DISPATCH_LEVEL)
        R8168DisableBusMaster(Adapter);
}

/* Also undoes an initialization that has failed */
static
VOID
NTAPI
MiniportHalt(
    IN NDIS_HANDLE MiniportAdapterContext)
{
    PR8168_ADAPTER Adapter = MiniportAdapterContext;
    BOOLEAN Stopped = TRUE;

    if (Adapter->ShutdownRegistered)
        NdisMDeregisterAdapterShutdownHandler(Adapter->AdapterHandle);

#if DBG
    NdisAcquireSpinLock(&Adapter->Lock);
    if (Adapter->Active)
        R8168TraceState(Adapter, "halt");
    NdisReleaseSpinLock(&Adapter->Lock);
#endif
    R8168GoAway(Adapter, 0);

    /* A chip that was never identified is left alone */
    if (Adapter->Chip != NULL)
        Stopped = (R8168StopChip(Adapter) == NDIS_STATUS_SUCCESS);

    /* This also waits for the DPCs that are queued, a hang check with its reset among them */
    if (Adapter->InterruptRegistered)
        NdisMDeregisterInterrupt(&Adapter->Interrupt);

    R8168AbortSends(Adapter);

    if (Adapter->Chip != NULL)
        Stopped |= R8168DisableBusMaster(Adapter);
    if (Stopped)
        R8168FreeSharedMemory(Adapter);
    else
        DbgPrint("rtl8168: the chip does not stop and may still write to its buffers, they are not freed\n");

    if (Adapter->Regs != NULL)
        NdisMUnmapIoSpace(Adapter->AdapterHandle, Adapter->Regs, Adapter->RegsLength);
    NdisFreeSpinLock(&Adapter->Lock);
    NdisFreeMemory(Adapter, sizeof(*Adapter), 0);
    R8168_TRACE("halted\n");
}

static
NDIS_STATUS
R8168Initialize(
    _In_ PR8168_ADAPTER Adapter,
    _In_ NDIS_HANDLE WrapperConfigurationContext)
{
    PCI_COMMON_CONFIG PciConfig;
    NDIS_STATUS Status;

    if (NdisReadPciSlotInformation(Adapter->AdapterHandle, 0, 0, &PciConfig, PCI_COMMON_HDR_LENGTH) !=
        PCI_COMMON_HDR_LENGTH)
    {
        return NDIS_STATUS_ADAPTER_NOT_FOUND;
    }
    R8168_TRACE("PCI %04x:%04x revision %02x subsystem %04x:%04x command %04x status %04x pin %u line %u\n",
                PciConfig.VendorID, PciConfig.DeviceID, PciConfig.RevisionID, PciConfig.u.type0.SubVendorID,
                PciConfig.u.type0.SubSystemID, PciConfig.Command, PciConfig.Status,
                PciConfig.u.type0.InterruptPin, PciConfig.u.type0.InterruptLine);
    if (PciConfig.VendorID != R8168_PCI_VENDOR_REALTEK || PciConfig.DeviceID != R8168_PCI_DEVICE_8168)
        return NDIS_STATUS_ADAPTER_NOT_FOUND;

    Status = R8168QueryResources(Adapter, WrapperConfigurationContext, &PciConfig);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    Status = NdisMMapIoSpace((PVOID*)&Adapter->Regs, Adapter->AdapterHandle, Adapter->RegsPa, Adapter->RegsLength);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        Adapter->Regs = NULL;
        return NDIS_STATUS_RESOURCES;
    }

    Status = R8168Identify(Adapter);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    Status = NdisMInitializeScatterGatherDma(Adapter->AdapterHandle, TRUE, R8168_TX_BUFFER_SIZE);
    if (Status != NDIS_STATUS_SUCCESS)
        return NDIS_STATUS_RESOURCES;
    Status = R8168AllocateMemory(Adapter);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    Status = R8168PrepareChip(Adapter);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;
    Status = R8168ReadMacAddress(Adapter);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    Status = NdisMRegisterInterrupt(&Adapter->Interrupt,
                                    Adapter->AdapterHandle,
                                    Adapter->InterruptVector,
                                    Adapter->InterruptLevel,
                                    TRUE,
                                    Adapter->InterruptShared,
                                    (Adapter->InterruptFlags & CM_RESOURCE_INTERRUPT_LATCHED) ?
                                    NdisInterruptLatched : NdisInterruptLevelSensitive);
    R8168_TRACE("interrupt registered: status %lx\n", Status);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;
    Adapter->InterruptRegistered = TRUE;

    Status = R8168StartPhy(Adapter);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = R8168Activate(Adapter);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    /* The counters of the chip run on over a restart of the system */
    NdisAcquireSpinLock(&Adapter->Lock);
    R8168TallyCommand(Adapter, R8168_TALLY_RESET);
    NdisReleaseSpinLock(&Adapter->Lock);

    NdisMRegisterAdapterShutdownHandler(Adapter->AdapterHandle, Adapter, MiniportShutdown);
    Adapter->ShutdownRegistered = TRUE;
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
MiniportInitialize(
    OUT PNDIS_STATUS OpenErrorStatus,
    OUT PUINT SelectedMediumIndex,
    IN PNDIS_MEDIUM MediumArray,
    IN UINT MediumArraySize,
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN NDIS_HANDLE WrapperConfigurationContext)
{
    PR8168_ADAPTER Adapter;
    NDIS_STATUS Status;
    UINT i;

    UNREFERENCED_PARAMETER(OpenErrorStatus);

    for (i = 0; i < MediumArraySize; i++)
    {
        if (MediumArray[i] == NdisMedium802_3)
            break;
    }
    if (i == MediumArraySize)
        return NDIS_STATUS_UNSUPPORTED_MEDIA;
    *SelectedMediumIndex = i;

    Status = NdisAllocateMemoryWithTag((PVOID*)&Adapter, sizeof(*Adapter), R8168_TAG);
    if (Status != NDIS_STATUS_SUCCESS)
        return NDIS_STATUS_RESOURCES;
    RtlZeroMemory(Adapter, sizeof(*Adapter));
    Adapter->AdapterHandle = MiniportAdapterHandle;
    Adapter->LinkSpeedMbps = 1000;
    NdisAllocateSpinLock(&Adapter->Lock);

    NdisMSetAttributesEx(MiniportAdapterHandle, Adapter, 2, NDIS_ATTRIBUTE_BUS_MASTER, NdisInterfacePci);

    Status = R8168Initialize(Adapter, WrapperConfigurationContext);
    R8168_TRACE("initialization: status %lx\n", Status);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        DbgPrint("rtl8168: the adapter does not start, status %lx\n", Status);
        MiniportHalt(Adapter);
    }
    return Status;
}

NTSTATUS
NTAPI
DriverEntry(
    IN PDRIVER_OBJECT DriverObject,
    IN PUNICODE_STRING RegistryPath)
{
    NDIS_HANDLE WrapperHandle;
    NDIS_MINIPORT_CHARACTERISTICS Characteristics = { 0 };
    NDIS_STATUS Status;

    Characteristics.MajorNdisVersion = NDIS_MINIPORT_MAJOR_VERSION;
    Characteristics.MinorNdisVersion = NDIS_MINIPORT_MINOR_VERSION;
    Characteristics.CheckForHangHandler = MiniportCheckForHang;
    Characteristics.HaltHandler = MiniportHalt;
    Characteristics.HandleInterruptHandler = MiniportHandleInterrupt;
    Characteristics.InitializeHandler = MiniportInitialize;
    Characteristics.ISRHandler = MiniportISR;
    Characteristics.QueryInformationHandler = MiniportQueryInformation;
    Characteristics.ResetHandler = MiniportReset;
    Characteristics.SetInformationHandler = MiniportSetInformation;
    Characteristics.SendPacketsHandler = MiniportSendPackets;

    NdisMInitializeWrapper(&WrapperHandle, DriverObject, RegistryPath, NULL);
    if (WrapperHandle == NULL)
        return NDIS_STATUS_FAILURE;

    Status = NdisMRegisterMiniport(WrapperHandle, &Characteristics, sizeof(Characteristics));
    if (Status != NDIS_STATUS_SUCCESS)
    {
        NdisTerminateWrapper(WrapperHandle, 0);
        return NDIS_STATUS_FAILURE;
    }
    return NDIS_STATUS_SUCCESS;
}
