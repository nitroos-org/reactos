/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TCP/IP protocol driver
 * FILE:        network/receive.c
 * PURPOSE:     Internet Protocol receive routines
 * PROGRAMMERS: Casper S. Hornstrup (chorns@users.sourceforge.net)
 * NOTES:       The IP datagram reassembly algorithm is taken from
 *              from RFC 815
 * REVISIONS:
 *   CSH 01/08-2000 Created
 */

#include "precomp.h"

LIST_ENTRY ReassemblyListHead;

/* Datagrams being reassembled, and the fragments one of them holds, are bounded: the sender decides
   how many datagrams it starts. A new datagram always gets in: at a bound the oldest unfinished one
   goes (as when one of its fragments is lost). One source address has a quarter of the places, so
   that a single sender takes only from itself, and still can have 64 datagrams of up to 64 KB under
   way within MAX_TIMEOUT_COUNT seconds. A datagram that is not fragmented takes no place at all (see
   DeliverWholeDatagram).
   A fragment past one of the last two bounds is dropped. The data of a datagram's fragments is at
   most 64 KB unless they overlap; twice that leaves room for a datagram that is sent again with
   other fragment sizes. */
#define IP_MAX_REASSEMBLIES             256
#define IP_MAX_REASSEMBLIES_PER_SOURCE  (IP_MAX_REASSEMBLIES / 4)
#define IP_MAX_FRAGMENTS_PER_DGRAM      512
#define IP_MAX_FRAGMENT_BYTES_PER_DGRAM (2 * 65536)
static ULONG ReassemblyCount; /* Entries on ReassemblyListHead, changed with ReassemblyListLock held */
KSPIN_LOCK ReassemblyListLock;
NPAGED_LOOKASIDE_LIST IPDRList;
NPAGED_LOOKASIDE_LIST IPFragmentList;
NPAGED_LOOKASIDE_LIST IPHoleList;

PIPDATAGRAM_HOLE CreateHoleDescriptor(
  ULONG First,
  ULONG Last)
/*
 * FUNCTION: Returns a pointer to a IP datagram hole descriptor
 * ARGUMENTS:
 *     First = Offset of first octet of the hole
 *     Last  = Offset of last octet of the hole
 * RETURNS:
 *     Pointer to descriptor, NULL if there was not enough free
 *     resources
 */
{
	PIPDATAGRAM_HOLE Hole;

	TI_DbgPrint(DEBUG_IP, ("Called. First (%d)  Last (%d).\n", First, Last));

	Hole = ExAllocateFromNPagedLookasideList(&IPHoleList);
	if (!Hole) {
	    TI_DbgPrint(MIN_TRACE, ("Insufficient resources.\n"));
	    return NULL;
	}

	Hole->First = First;
	Hole->Last  = Last;

	TI_DbgPrint(DEBUG_IP, ("Returning hole descriptor at (0x%X).\n", Hole));

	return Hole;
}


VOID FreeIPDR(
  PIPDATAGRAM_REASSEMBLY IPDR)
/*
 * FUNCTION: Frees an IP datagram reassembly structure
 * ARGUMENTS:
 *     IPDR = Pointer to IP datagram reassembly structure
 */
{
  PLIST_ENTRY CurrentEntry;
  PLIST_ENTRY NextEntry;
  PIPDATAGRAM_HOLE CurrentH;
  PIP_FRAGMENT CurrentF;

  TI_DbgPrint(DEBUG_IP, ("Freeing IP datagram reassembly descriptor (0x%X).\n", IPDR));

  /* Free all descriptors */
  CurrentEntry = IPDR->HoleListHead.Flink;
  while (CurrentEntry != &IPDR->HoleListHead) {
    NextEntry = CurrentEntry->Flink;
	  CurrentH = CONTAINING_RECORD(CurrentEntry, IPDATAGRAM_HOLE, ListEntry);
    /* Unlink it from the list */
    RemoveEntryList(CurrentEntry);

    TI_DbgPrint(DEBUG_IP, ("Freeing hole descriptor at (0x%X).\n", CurrentH));

    /* And free the hole descriptor */
    ExFreeToNPagedLookasideList(&IPHoleList, CurrentH);

    CurrentEntry = NextEntry;
  }

  /* Free all fragments */
  CurrentEntry = IPDR->FragmentListHead.Flink;
  while (CurrentEntry != &IPDR->FragmentListHead) {
    NextEntry = CurrentEntry->Flink;
	  CurrentF = CONTAINING_RECORD(CurrentEntry, IP_FRAGMENT, ListEntry);
    /* Unlink it from the list */
    RemoveEntryList(CurrentEntry);

    /* Free the fragment data buffer */
    ExFreePoolWithTag(CurrentF->Data, FRAGMENT_DATA_TAG);

    TI_DbgPrint(DEBUG_IP, ("Freeing fragment at (0x%X).\n", CurrentF));

    /* And free the fragment descriptor */
    ExFreeToNPagedLookasideList(&IPFragmentList, CurrentF);
    CurrentEntry = NextEntry;
  }

  if (IPDR->IPv4Header)
  {
      TI_DbgPrint(DEBUG_IP, ("Freeing IPDR header at (0x%X).\n", IPDR->IPv4Header));
      ExFreePoolWithTag(IPDR->IPv4Header, PACKET_BUFFER_TAG);
  }

  TI_DbgPrint(DEBUG_IP, ("Freeing IPDR data at (0x%X).\n", IPDR));

  ExFreeToNPagedLookasideList(&IPDRList, IPDR);
}


VOID RemoveIPDR(
  PIPDATAGRAM_REASSEMBLY IPDR)
/*
 * FUNCTION: Removes an IP datagram reassembly structure from the global list
 * ARGUMENTS:
 *     IPDR = Pointer to IP datagram reassembly structure
 */
{
  KIRQL OldIrql;

  TI_DbgPrint(DEBUG_IP, ("Removing IPDR at (0x%X).\n", IPDR));

  TcpipAcquireSpinLock(&ReassemblyListLock, &OldIrql);
  RemoveEntryList(&IPDR->ListEntry);
  ReassemblyCount--;
  TcpipReleaseSpinLock(&ReassemblyListLock, OldIrql);
}


static VOID MakeRoomForReassembly(
  PIP_ADDRESS Source)
/*
 * FUNCTION: Drops the oldest unfinished datagrams until one more from a source fits the bounds
 * ARGUMENTS:
 *     Source = Source address of the datagram that is about to be put on the list
 * NOTES:
 *     Called without a lock. New structures go to the end of the list, so the first one that
 *     matches is the oldest. A structure whose lock is busy is being worked on by another
 *     processor and is passed over; processors that make room at the same time can each add
 *     one, so the bounds can be exceeded by the number of processors for a moment
 */
{
  KIRQL OldIrql;
  PLIST_ENTRY CurrentEntry;
  PIPDATAGRAM_REASSEMBLY Current, Oldest;
  ULONG FromSource;
  BOOLEAN SourceFull;

  for (;;) {
    TcpipAcquireSpinLock(&ReassemblyListLock, &OldIrql);

    FromSource = 0;
    for (CurrentEntry = ReassemblyListHead.Flink;
         CurrentEntry != &ReassemblyListHead;
         CurrentEntry = CurrentEntry->Flink) {
      Current = CONTAINING_RECORD(CurrentEntry, IPDATAGRAM_REASSEMBLY, ListEntry);
      if (AddrIsEqual(Source, &Current->SrcAddr))
        FromSource++;
    }

    SourceFull = (FromSource >= IP_MAX_REASSEMBLIES_PER_SOURCE);
    Oldest = NULL;

    if (SourceFull || ReassemblyCount >= IP_MAX_REASSEMBLIES) {
      for (CurrentEntry = ReassemblyListHead.Flink;
           CurrentEntry != &ReassemblyListHead;
           CurrentEntry = CurrentEntry->Flink) {
        Current = CONTAINING_RECORD(CurrentEntry, IPDATAGRAM_REASSEMBLY, ListEntry);
        if (SourceFull && !AddrIsEqual(Source, &Current->SrcAddr))
          continue;

        /* Nobody waits for this lock: whoever finds the structure on the list only tries it */
        if (KeTryToAcquireSpinLockAtDpcLevel(&Current->Lock)) {
          RemoveEntryList(&Current->ListEntry);
          ReassemblyCount--;
          TcpipReleaseSpinLockFromDpcLevel(&Current->Lock);
          Oldest = Current;
          break;
        }
      }
    }

    TcpipReleaseSpinLock(&ReassemblyListLock, OldIrql);

    if (!Oldest)
      return;

    IP4_COUNT(ReasmFails);
    FreeIPDR(Oldest);
  }
}


PIPDATAGRAM_REASSEMBLY GetReassemblyInfo(
  PIP_PACKET IPPacket,
  PIPDATAGRAM_REASSEMBLY NewIPDR,
  PKIRQL OldIrql)
/*
 * FUNCTION: Returns a pointer to an IP datagram reassembly structure
 * ARGUMENTS:
 *     IPPacket = Pointer to IP packet
 *     NewIPDR  = A prepared structure for the datagram, or NULL. When none is on the list
 *                it is put on the list in the same hold of the list lock as the search,
 *                so two fragments of one datagram handled at the same time (two
 *                processors) cannot each start a structure of their own, and neither
 *                datagram would ever be complete
 *     OldIrql  = Receives the IRQL to restore when the structure's lock is released
 * RETURNS:
 *     The structure with its lock held (NewIPDR when it was put on the list), or NULL
 * NOTES:
 *     A datagram is identified by four paramters, which are
 *     Source and destination address, protocol number and
 *     identification number
 */
{
  PLIST_ENTRY CurrentEntry;
  PIPDATAGRAM_REASSEMBLY Current;
  PIPv4_HEADER Header = (PIPv4_HEADER)IPPacket->Header;

  TI_DbgPrint(DEBUG_IP, ("Searching for IPDR for IP packet at (0x%X).\n", IPPacket));

retry:
  TcpipAcquireSpinLock(&ReassemblyListLock, OldIrql);

  /* FIXME: Assume IPv4 */

  CurrentEntry = ReassemblyListHead.Flink;
  while (CurrentEntry != &ReassemblyListHead) {
	  Current = CONTAINING_RECORD(CurrentEntry, IPDATAGRAM_REASSEMBLY, ListEntry);
    if (AddrIsEqual(&IPPacket->SrcAddr, &Current->SrcAddr) &&
      (Header->Id == Current->Id) &&
      (Header->Protocol == Current->Protocol) &&
      (AddrIsEqual(&IPPacket->DstAddr, &Current->DstAddr))) {
      /* Lock it while it is on the list, so the timeout cannot free it first. Its holder
         may be waiting for the list lock: only try, and look again after releasing it */
      if (!KeTryToAcquireSpinLockAtDpcLevel(&Current->Lock)) {
        TcpipReleaseSpinLock(&ReassemblyListLock, *OldIrql);
        YieldProcessor();
        goto retry;
      }

      TcpipReleaseSpinLockFromDpcLevel(&ReassemblyListLock);

      return Current;
    }
    CurrentEntry = CurrentEntry->Flink;
  }

  if (NewIPDR) {
    /* Nobody else can see it yet: its lock is free, and it is taken before it is visible */
    TcpipAcquireSpinLockAtDpcLevel(&NewIPDR->Lock);
    InsertTailList(&ReassemblyListHead, &NewIPDR->ListEntry);
    ReassemblyCount++;
    TcpipReleaseSpinLockFromDpcLevel(&ReassemblyListLock);
    return NewIPDR;
  }

  TcpipReleaseSpinLock(&ReassemblyListLock, *OldIrql);

  return NULL;
}


BOOLEAN
ReassembleDatagram(
  PIP_PACKET             IPPacket,
  PIPDATAGRAM_REASSEMBLY IPDR)
/*
 * FUNCTION: Reassembles an IP datagram
 * ARGUMENTS:
 *     IPDR = Pointer to IP datagram reassembly structure
 * NOTES:
 *     This routine concatenates fragments into a complete IP datagram.
 *     The lock is held when this routine is called
 * RETURNS:
 *     Pointer to IP packet, NULL if there was not enough free resources
 * NOTES:
 *     At this point, header is expected to point to the IP header
 */
{
  PLIST_ENTRY CurrentEntry;
  PIP_FRAGMENT Fragment;
  PCHAR Data;

  PAGED_CODE();

  TI_DbgPrint(DEBUG_IP, ("Reassembling datagram from IPDR at (0x%X).\n", IPDR));
  TI_DbgPrint(DEBUG_IP, ("IPDR->HeaderSize = %d\n", IPDR->HeaderSize));
  TI_DbgPrint(DEBUG_IP, ("IPDR->DataSize = %d\n", IPDR->DataSize));

  /* The admission check bounds the payload alone to 65535 octets; with the
     header the datagram can exceed the maximum IP datagram size. The upper
     layers take 16-bit lengths (lwIP's pbuf_alloc() would truncate 65536 to
     0), so drop such a datagram, as Windows does. */
  if (IPDR->HeaderSize + IPDR->DataSize > 0xFFFF)
  {
    TI_DbgPrint(MIN_TRACE, ("Reassembled datagram exceeds 65535 octets; dropping.\n"));
    (*IPPacket->Free)(IPPacket);
    return FALSE;
  }

  IPPacket->TotalSize  = IPDR->HeaderSize + IPDR->DataSize;
  IPPacket->HeaderSize = IPDR->HeaderSize;

  RtlCopyMemory(&IPPacket->SrcAddr, &IPDR->SrcAddr, sizeof(IP_ADDRESS));
  RtlCopyMemory(&IPPacket->DstAddr, &IPDR->DstAddr, sizeof(IP_ADDRESS));

  /* Allocate space for full IP datagram */
  IPPacket->Header = ExAllocatePoolWithTag(NonPagedPool, IPPacket->TotalSize, PACKET_BUFFER_TAG);
  if (!IPPacket->Header) {
    TI_DbgPrint(MIN_TRACE, ("Insufficient resources.\n"));
    (*IPPacket->Free)(IPPacket);
    return FALSE;
  }
  IPPacket->MappedHeader = FALSE;

  /* Copy the header into the buffer */
  RtlCopyMemory(IPPacket->Header, IPDR->IPv4Header, IPDR->HeaderSize);

  /* The header is the first fragment's. The datagram is whole now, and lwIP (which takes TCP and UDP from
     here) must see that: no more fragments, offset 0, the length of the whole datagram, and a checksum that
     matches. Otherwise it takes the datagram for a fragment of its own and waits for the rest. */
  {
    PIPv4_HEADER Whole = (PIPv4_HEADER)IPPacket->Header;

    Whole->TotalLength = WH2N((USHORT)IPPacket->TotalSize);
    Whole->FlagsFragOfs = WH2N((USHORT)(WN2H(Whole->FlagsFragOfs) & IPv4_DF_MASK));
    Whole->Checksum = 0;
    Whole->Checksum = (USHORT)IPv4Checksum(Whole, IPDR->HeaderSize, 0);
  }

  Data = (PVOID)((ULONG_PTR)IPPacket->Header + IPDR->HeaderSize);
  IPPacket->Data = Data;

  /* Copy data from all fragments into buffer */
  CurrentEntry = IPDR->FragmentListHead.Flink;
  while (CurrentEntry != &IPDR->FragmentListHead) {
    Fragment = CONTAINING_RECORD(CurrentEntry, IP_FRAGMENT, ListEntry);

    /* Never copy past the datagram buffer. It is sized from IPDR->DataSize
       (the last fragment end); a fragment ending beyond it (a later fragment
       shrank the total, or fragments overlap past the end) would overrun the
       heap block. Fail closed. */
    if (Fragment->Offset > IPDR->DataSize ||
        Fragment->Size > IPDR->DataSize - Fragment->Offset)
    {
      TI_DbgPrint(MIN_TRACE, ("Fragment exceeds datagram size; dropping.\n"));
      (*IPPacket->Free)(IPPacket);
      return FALSE;
    }

    RtlCopyMemory(Data + Fragment->Offset, Fragment->Data, Fragment->Size);

    CurrentEntry = CurrentEntry->Flink;
  }

  return TRUE;
}


static inline VOID Cleanup(
  PKSPIN_LOCK Lock,
  KIRQL OldIrql,
  PIPDATAGRAM_REASSEMBLY IPDR)
/*
 * FUNCTION: Performs cleaning operations on errors
 * ARGUMENTS:
 *     Lock     = Pointer to spin lock to be released
 *     OldIrql  = Value of IRQL when spin lock was acquired
 *     IPDR     = Pointer to IP datagram reassembly structure to free
 *     Buffer   = Optional pointer to a buffer to free
 */
{
  TI_DbgPrint(MIN_TRACE, ("Insufficient resources.\n"));

  /* Off the list before the lock goes, or a lookup could take it while it is freed */
  RemoveIPDR(IPDR);
  TcpipReleaseSpinLock(Lock, OldIrql);
  FreeIPDR(IPDR);
  IP4_COUNT(ReasmFails);
}


static VOID DeliverWholeDatagram(
  PIP_INTERFACE IF,
  PIP_PACKET IPPacket)
/*
 * FUNCTION: Passes a datagram that arrived in one piece on to the IP protocol dispatcher
 * ARGUMENTS:
 *     IF       = Pointer to IP interface packet was receive on
 *     IPPacket = Pointer to IP packet, its lengths checked against what the link delivered
 * NOTES:
 *     The protocols and the inbound filter take header and data from one contiguous buffer
 *     (TCPReceive hands Header with TotalSize to lwIP), the same as from ReassembleDatagram:
 *     so the whole datagram is copied out of the NDIS packet here
 */
{
  IP_PACKET Datagram;

  IPInitializePacket(&Datagram, IP_ADDRESS_V4);

  Datagram.Header = ExAllocatePoolWithTag(NonPagedPool, IPPacket->TotalSize, PACKET_BUFFER_TAG);
  if (!Datagram.Header)
  {
    TI_DbgPrint(MIN_TRACE, ("Insufficient resources.\n"));
    IP4_COUNT(InDiscards);
    Datagram.Free(&Datagram);
    return;
  }

  Datagram.MappedHeader = FALSE;
  Datagram.HeaderSize = IPPacket->HeaderSize;
  Datagram.TotalSize = IPPacket->TotalSize;
  Datagram.Data = (PCHAR)Datagram.Header + IPPacket->HeaderSize;
  Datagram.FromOwnLink = IPPacket->FromOwnLink;
  Datagram.SrcAddr = IPPacket->SrcAddr;
  Datagram.DstAddr = IPPacket->DstAddr;

  /* The header is the copy that was checked, the data comes from the packet */
  RtlCopyMemory(Datagram.Header, IPPacket->Header, IPPacket->HeaderSize);
  if (CopyPacketToBuffer(Datagram.Data,
                         IPPacket->NdisPacket,
                         IPPacket->Position + IPPacket->HeaderSize,
                         IPPacket->TotalSize - IPPacket->HeaderSize) !=
      IPPacket->TotalSize - IPPacket->HeaderSize)
  {
    TI_DbgPrint(MIN_TRACE, ("Short datagram copy; dropping.\n"));
    IP4_COUNT(InDiscards);
    Datagram.Free(&Datagram);
    return;
  }

  DISPLAY_IP_PACKET(&Datagram);

  IPDispatchProtocol(IF, &Datagram);

  Datagram.Free(&Datagram);
}


VOID ProcessFragment(
  PIP_INTERFACE IF,
  PIP_PACKET IPPacket)
/*
 * FUNCTION: Processes an IP datagram or fragment
 * ARGUMENTS:
 *     IF       = Pointer to IP interface packet was receive on
 *     IPPacket = Pointer to IP packet
 * NOTES:
 *     This routine reassembles fragments and, if a whole datagram can
 *     be assembled, passes the datagram on to the IP protocol dispatcher
 */
{
  KIRQL OldIrql;
  PIPDATAGRAM_REASSEMBLY IPDR, NewIPDR;
  PLIST_ENTRY CurrentEntry;
  PIPDATAGRAM_HOLE Hole, NewHole;
  ULONG FragFirst;
  ULONG FragLast;
  BOOLEAN MoreFragments;
  PIPv4_HEADER IPv4Header;
  IP_PACKET Datagram;
  PIP_FRAGMENT Fragment;
  BOOLEAN Success;
  BOOLEAN Found;
  BOOLEAN Covered;

  /* FIXME: Assume IPv4 */

  IPv4Header = (PIPv4_HEADER)IPPacket->Header;

  /* Fragment offset in octets from the 13-bit field; <<3 fits in 16 bits */
  FragFirst = (WN2H(IPv4Header->FlagsFragOfs) & IPv4_FRAGOFS_MASK) << 3;
  MoreFragments = (WN2H(IPv4Header->FlagsFragOfs) & IPv4_MF_MASK) > 0;

  /* Drop a malformed or oversized fragment before taking any reassembly state.
     The payload must be non-empty and fit wholly within the 65535-octet maximum
     IP datagram (else ReassembleDatagram() sizes the buffer from one fragment
     and copies another past it), and a non-last fragment must be an 8-octet
     multiple (RFC 791) so later fragments align and no partially-covered octet
     can leak. Fail closed. */
  if (IPPacket->TotalSize <= IPPacket->HeaderSize ||
      (ULONG)FragFirst + (IPPacket->TotalSize - IPPacket->HeaderSize) > 0xFFFF ||
      (MoreFragments && ((IPPacket->TotalSize - IPPacket->HeaderSize) & 7) != 0))
  {
    TI_DbgPrint(MIN_TRACE, ("Dropping malformed, oversized or misaligned IP fragment.\n"));
    IP4_COUNT(InHdrErrors);
    return;
  }

  /* A datagram in one piece needs nothing of what follows, whatever is being reassembled */
  if (!MoreFragments && FragFirst == 0)
  {
    DeliverWholeDatagram(IF, IPPacket);
    return;
  }

  IP4_COUNT(ReasmReqds);

  /* Check if we already have an reassembly structure for this datagram */
  IPDR = GetReassemblyInfo(IPPacket, NULL, &OldIrql);
  if (IPDR) {
    TI_DbgPrint(DEBUG_IP, ("Continueing assembly.\n"));
    /* We have a reassembly structure, locked */

    /* The timeout runs from the first fragment: a fragment does not restart it, or a sender
       that keeps sending could hold the datagram, and the packets in it, for ever */
    IPDR->AllFromOwnLink &= IPPacket->FromOwnLink;

    if (IPDR->FragmentCount >= IP_MAX_FRAGMENTS_PER_DGRAM)
    {
      TcpipReleaseSpinLock(&IPDR->Lock, OldIrql);
      return;
    }
  } else {
    TI_DbgPrint(DEBUG_IP, ("Starting new assembly.\n"));

    /* We don't have a reassembly structure, create one */
    IPDR = ExAllocateFromNPagedLookasideList(&IPDRList);
    if (!IPDR)
    {
      /* We don't have the resources to process this packet, discard it */
      IP4_COUNT(ReasmFails);
      return;
    }

    /* A reused structure still holds the freed header of its last datagram, which
       only the first fragment replaces */
    RtlZeroMemory(IPDR, sizeof(*IPDR));

    /* Create a descriptor spanning from zero to infinity.
       Actually, we use a value slightly greater than the
       maximum number of octets an IP datagram can contain */
    Hole = CreateHoleDescriptor(0, 65535);
    if (!Hole) {
      /* We don't have the resources to process this packet, discard it */
      ExFreeToNPagedLookasideList(&IPDRList, IPDR);
      IP4_COUNT(ReasmFails);
      return;
    }
    AddrInitIPv4(&IPDR->SrcAddr, IPv4Header->SrcAddr);
    AddrInitIPv4(&IPDR->DstAddr, IPv4Header->DstAddr);
    IPDR->Id         = IPv4Header->Id;
    IPDR->Protocol   = IPv4Header->Protocol;
    IPDR->TimeoutCount = 0;
    IPDR->AllFromOwnLink = IPPacket->FromOwnLink;
    InitializeListHead(&IPDR->FragmentListHead);
    InitializeListHead(&IPDR->HoleListHead);
    InsertTailList(&IPDR->HoleListHead, &Hole->ListEntry);

    TcpipInitializeSpinLock(&IPDR->Lock);

    MakeRoomForReassembly(&IPDR->SrcAddr);

    /* Put it on the reassembly list unless the datagram is on it by now (another processor
       handled one of its fragments since the search above): then join that one */
    NewIPDR = IPDR;
    IPDR = GetReassemblyInfo(IPPacket, NewIPDR, &OldIrql);
    if (IPDR != NewIPDR)
    {
      FreeIPDR(NewIPDR);

      IPDR->AllFromOwnLink &= IPPacket->FromOwnLink;

      if (IPDR->FragmentCount >= IP_MAX_FRAGMENTS_PER_DGRAM)
      {
        TcpipReleaseSpinLock(&IPDR->Lock, OldIrql);
        return;
      }
    }
  }

  /* Inclusive last octet (the RFC 815 hole algorithm is inclusive): the
     payload extent minus one. The payload is guaranteed non-empty above, so
     this does not underflow. */
  FragLast      = FragFirst + (IPPacket->TotalSize - IPPacket->HeaderSize) - 1;

  /* The first last fragment (MF=0) fixes the datagram terminal, the index of its
     final octet. Once fixed, drop any fragment that would extend past it and any
     second last fragment that disagrees, so a contradictory MF=0 cannot shrink
     the datagram and leave the octets above the new end uninitialized. */
  if (IPDR->TerminalSet &&
      (FragLast > IPDR->Terminal ||
       (!MoreFragments && FragLast != IPDR->Terminal)))
  {
    TcpipReleaseSpinLock(&IPDR->Lock, OldIrql);
    return;
  }

  if (IPDR->FragmentBytes + (IPPacket->TotalSize - IPPacket->HeaderSize) > IP_MAX_FRAGMENT_BYTES_PER_DGRAM)
  {
    TcpipReleaseSpinLock(&IPDR->Lock, OldIrql);
    return;
  }

  /* Walk every hole the fragment overlaps and split each one (RFC 815). After
     overlapping fragments a single fragment can span more than one hole;
     handling only the first would leave the rest and stall the datagram. */
  Found = FALSE;
  CurrentEntry = IPDR->HoleListHead.Flink;
  while (CurrentEntry != &IPDR->HoleListHead) {
    Hole = CONTAINING_RECORD(CurrentEntry, IPDATAGRAM_HOLE, ListEntry);
    /* Advance before the current hole may be unlinked below */
    CurrentEntry = CurrentEntry->Flink;

    TI_DbgPrint(DEBUG_IP, ("Comparing Fragment (%d,%d) to Hole (%d,%d).\n",
      FragFirst, FragLast, Hole->First, Hole->Last));

    if ((FragFirst > Hole->Last) || (FragLast < Hole->First)) {
      TI_DbgPrint(MID_TRACE, ("No overlap.\n"));
      /* The fragment does not overlap with this hole, try the next */
      continue;
    }

    /* The fragment overlaps the hole, unlink the descriptor */
    Found = TRUE;
    RemoveEntryList(&Hole->ListEntry);

    if (FragFirst > Hole->First) {
      NewHole = CreateHoleDescriptor(Hole->First, FragFirst - 1);
      if (!NewHole) {
        /* We don't have the resources to process this packet, discard it */
        ExFreeToNPagedLookasideList(&IPHoleList, Hole);
        Cleanup(&IPDR->Lock, OldIrql, IPDR);
        return;
      }

      /* Put the new descriptor in the list */
      InsertTailList(&IPDR->HoleListHead, &NewHole->ListEntry);
    }

    if ((FragLast < Hole->Last) && MoreFragments) {
      NewHole = CreateHoleDescriptor(FragLast + 1, Hole->Last);
      if (!NewHole) {
        /* We don't have the resources to process this packet, discard it */
        ExFreeToNPagedLookasideList(&IPHoleList, Hole);
        Cleanup(&IPDR->Lock, OldIrql, IPDR);
        return;
      }

      /* Put the new hole descriptor in the list */
      InsertTailList(&IPDR->HoleListHead, &NewHole->ListEntry);
    }

    ExFreeToNPagedLookasideList(&IPHoleList, Hole);
  }

  /* Only queue the fragment if it filled part of a hole; a fully duplicate or
     already-covered fragment overlaps no hole and is dropped. */
  if (Found) {
    /* If this is the first fragment, save the IP header */
    if (FragFirst == 0) {
        /* A longer first fragment came after another one: its header takes the place */
        if (IPDR->IPv4Header)
            ExFreePoolWithTag(IPDR->IPv4Header, PACKET_BUFFER_TAG);

        IPDR->IPv4Header = ExAllocatePoolWithTag(NonPagedPool,
                                                 IPPacket->HeaderSize,
                                                 PACKET_BUFFER_TAG);
        if (!IPDR->IPv4Header)
        {
            Cleanup(&IPDR->Lock, OldIrql, IPDR);
            return;
        }

        RtlCopyMemory(IPDR->IPv4Header, IPPacket->Header, IPPacket->HeaderSize);
        IPDR->HeaderSize = IPPacket->HeaderSize;

        TI_DbgPrint(DEBUG_IP, ("First fragment found. Header buffer is at (0x%X). "
                               "Header size is (%d).\n", &IPDR->IPv4Header, IPPacket->HeaderSize));

    }

    /* Create a buffer, copy the data into it and put it
       in the fragment list */

    Fragment = ExAllocateFromNPagedLookasideList(&IPFragmentList);
    if (!Fragment) {
      /* We don't have the resources to process this packet, discard it */
      Cleanup(&IPDR->Lock, OldIrql, IPDR);
      return;
    }

    TI_DbgPrint(DEBUG_IP, ("Fragment descriptor allocated at (0x%X).\n", Fragment));

    Fragment->Size = IPPacket->TotalSize - IPPacket->HeaderSize;
    Fragment->Offset = FragFirst;

    /* The data waits in a copy of its own. The NDIS packet goes back when IPReceive() returns: the
       miniport has a fixed number of them (and so has our own packet pool), and they would not be
       there for other datagrams while a missing fragment is waited for */
    Fragment->Data = ExAllocatePoolWithTag(NonPagedPool, Fragment->Size, FRAGMENT_DATA_TAG);
    if (!Fragment->Data) {
      ExFreeToNPagedLookasideList(&IPFragmentList, Fragment);
      Cleanup(&IPDR->Lock, OldIrql, IPDR);
      return;
    }

    /* A short copy would leave uninitialized pool in the datagram: drop it then */
    if (CopyPacketToBuffer(Fragment->Data,
                           IPPacket->NdisPacket,
                           IPPacket->Position + IPPacket->HeaderSize,
                           Fragment->Size) != Fragment->Size) {
      ExFreePoolWithTag(Fragment->Data, FRAGMENT_DATA_TAG);
      ExFreeToNPagedLookasideList(&IPFragmentList, Fragment);
      Cleanup(&IPDR->Lock, OldIrql, IPDR);
      return;
    }

    /* If this is the last fragment, fix the datagram terminal and data size */
    if (!MoreFragments)
    {
      IPDR->DataSize = FragFirst + Fragment->Size;
      IPDR->Terminal = FragLast;
      IPDR->TerminalSet = TRUE;
    }

    /* Put the fragment in the list */
    InsertTailList(&IPDR->FragmentListHead, &Fragment->ListEntry);
    IPDR->FragmentCount++;
    IPDR->FragmentBytes += Fragment->Size;
  }

  TI_DbgPrint(DEBUG_IP, ("Done searching for hole descriptor.\n"));

  /* The datagram is complete only when a last fragment has fixed the terminal
     and every octet up to it is covered. IsListEmpty alone is unsafe: a last
     fragment discards the hole suffix above its end, which can empty the list
     while a gap remains below the terminal. */
  Covered = IPDR->TerminalSet;
  for (CurrentEntry = IPDR->HoleListHead.Flink;
       Covered && CurrentEntry != &IPDR->HoleListHead;
       CurrentEntry = CurrentEntry->Flink) {
    Hole = CONTAINING_RECORD(CurrentEntry, IPDATAGRAM_HOLE, ListEntry);
    if (Hole->First <= IPDR->Terminal)
      Covered = FALSE;
  }

  if (Covered) {
    /* Hole list is empty which means a complete datagram can be assembled.
       Assemble the datagram and pass it to an upper layer protocol */

    TI_DbgPrint(DEBUG_IP, ("Complete datagram received.\n"));

    RemoveIPDR(IPDR);
    TcpipReleaseSpinLock(&IPDR->Lock, OldIrql);

    /* FIXME: Assumes IPv4 */
    IPInitializePacket(&Datagram, IP_ADDRESS_V4);

    Success = ReassembleDatagram(&Datagram, IPDR);
    Datagram.FromOwnLink = IPDR->AllFromOwnLink;

    FreeIPDR(IPDR);

    if (!Success)
    {
      /* Not enough free resources, discard the packet */
      IP4_COUNT(ReasmFails);
      return;
    }

    IP4_COUNT(ReasmOks);

    DISPLAY_IP_PACKET(&Datagram);

    /* Give the packet to the protocol dispatcher */
    IPDispatchProtocol(IF, &Datagram);

    /* We're done with this datagram */
    TI_DbgPrint(MAX_TRACE, ("Freeing datagram at (0x%X).\n", Datagram));
    Datagram.Free(&Datagram);
  } else
    TcpipReleaseSpinLock(&IPDR->Lock, OldIrql);
}


VOID IPFreeReassemblyList(
  VOID)
/*
 * FUNCTION: Frees all IP datagram reassembly structures in the list
 */
{
  KIRQL OldIrql;
  PLIST_ENTRY CurrentEntry, NextEntry;
  PIPDATAGRAM_REASSEMBLY Current;

  TcpipAcquireSpinLock(&ReassemblyListLock, &OldIrql);

  CurrentEntry = ReassemblyListHead.Flink;
  while (CurrentEntry != &ReassemblyListHead) {
    NextEntry = CurrentEntry->Flink;
    Current = CONTAINING_RECORD(CurrentEntry, IPDATAGRAM_REASSEMBLY, ListEntry);

    /* Unlink it from the list */
    RemoveEntryList(CurrentEntry);
    ReassemblyCount--;

    /* And free the descriptor */
    FreeIPDR(Current);

    CurrentEntry = NextEntry;
  }

  TcpipReleaseSpinLock(&ReassemblyListLock, OldIrql);
}


VOID IPDatagramReassemblyTimeout(
  VOID)
/*
 * FUNCTION: IP datagram reassembly timeout handler
 * NOTES:
 *     This routine is called by IPTimeout to free any resources used
 *     to hold IP fragments that have taken too long to reassemble
 */
{
    PLIST_ENTRY CurrentEntry, NextEntry;
    PIPDATAGRAM_REASSEMBLY CurrentIPDR;

    TcpipAcquireSpinLockAtDpcLevel(&ReassemblyListLock);

    CurrentEntry = ReassemblyListHead.Flink;
    while (CurrentEntry != &ReassemblyListHead)
    {
       NextEntry = CurrentEntry->Flink;
       CurrentIPDR = CONTAINING_RECORD(CurrentEntry, IPDATAGRAM_REASSEMBLY, ListEntry);

       /* The receive path holds a datagram's lock when it takes the list lock (to insert or
          remove the datagram), so waiting for it here can deadlock. A datagram whose lock is
          busy is being worked on; look at it again at the next timeout */
       if (!KeTryToAcquireSpinLockAtDpcLevel(&CurrentIPDR->Lock))
       {
           CurrentEntry = NextEntry;
           continue;
       }

       if (++CurrentIPDR->TimeoutCount == MAX_TIMEOUT_COUNT)
       {
           TcpipReleaseSpinLockFromDpcLevel(&CurrentIPDR->Lock);
           RemoveEntryList(CurrentEntry);
           ReassemblyCount--;
           IP4_COUNT(ReasmFails);
           FreeIPDR(CurrentIPDR);
       }
       else
       {
           ASSERT(CurrentIPDR->TimeoutCount < MAX_TIMEOUT_COUNT);
           TcpipReleaseSpinLockFromDpcLevel(&CurrentIPDR->Lock);
       }

       CurrentEntry = NextEntry;
    }

    TcpipReleaseSpinLockFromDpcLevel(&ReassemblyListLock);
}

VOID IPv4Receive(PIP_INTERFACE IF, PIP_PACKET IPPacket)
/*
 * FUNCTION: Receives an IPv4 datagram (or fragment)
 * ARGUMENTS:
 *     Context  = Pointer to context information (IP_INTERFACE)
 *     IPPacket = Pointer to IP packet
 */
{
    UCHAR FirstByte;
    ULONG BytesCopied;
    UINT AvailableBytes;

    TI_DbgPrint(DEBUG_IP, ("Received IPv4 datagram.\n"));

    IP4_COUNT(InReceives);

    /* Read in the first IP header byte for size information */
    BytesCopied = CopyPacketToBuffer((PCHAR)&FirstByte,
                                     IPPacket->NdisPacket,
                                     IPPacket->Position,
                                     sizeof(UCHAR));
    if (BytesCopied != sizeof(UCHAR))
    {
        TI_DbgPrint(MIN_TRACE, ("Failed to copy in first byte\n"));
        /* Discard packet */
        IP4_COUNT(InHdrErrors);
        return;
    }

    IPPacket->HeaderSize = (FirstByte & 0x0F) << 2;
    TI_DbgPrint(DEBUG_IP, ("IPPacket->HeaderSize = %d\n", IPPacket->HeaderSize));

    if (IPPacket->HeaderSize < sizeof(IPv4_HEADER) ||
        IPPacket->HeaderSize > IPv4_MAX_HEADER_SIZE) {
        TI_DbgPrint(MIN_TRACE, ("Datagram received with incorrect header size (%d).\n",
	      IPPacket->HeaderSize));
        /* Discard packet */
        IP4_COUNT(InHdrErrors);
        return;
    }

    /* This is freed by IPPacket->Free() */
    IPPacket->Header = ExAllocatePoolWithTag(NonPagedPool,
                                             IPPacket->HeaderSize,
                                             PACKET_BUFFER_TAG);
    if (!IPPacket->Header)
    {
        TI_DbgPrint(MIN_TRACE, ("No resources to allocate header\n"));
        /* Discard packet */
        IP4_COUNT(InDiscards);
        return;
    }

    IPPacket->MappedHeader = FALSE;

    BytesCopied = CopyPacketToBuffer((PCHAR)IPPacket->Header,
                                     IPPacket->NdisPacket,
                                     IPPacket->Position,
                                     IPPacket->HeaderSize);
    if (BytesCopied != IPPacket->HeaderSize)
    {
        TI_DbgPrint(MIN_TRACE, ("Failed to copy in header\n"));
        /* Discard packet */
        IP4_COUNT(InHdrErrors);
        return;
    }

    /* Checksum IPv4 header */
    if (!IPv4CorrectChecksum(IPPacket->Header, IPPacket->HeaderSize)) {
        TI_DbgPrint(MIN_TRACE, ("Datagram received with bad checksum. Checksum field (0x%X)\n",
	      WN2H(((PIPv4_HEADER)IPPacket->Header)->Checksum)));
        /* Discard packet */
        IP4_COUNT(InHdrErrors);
        return;
    }

    /* Bytes the link actually delivered from this position. The caller sets
       TotalSize from the real transferred count (legacy receive) or the NDIS
       packet length (packet-mode and loopback); querying the NDIS packet here
       instead would return the (possibly larger) allocated buffer length and
       let a short legacy transfer pass, copying its uninitialized tail. */
    AvailableBytes = IPPacket->TotalSize;

    IPPacket->TotalSize = WN2H(((PIPv4_HEADER)IPPacket->Header)->TotalLength);

    /* The IP total length must cover the header and must not claim more than
       the link actually delivered, or reassembly would advertise and copy
       bytes the frame never carried (uninitialized-heap disclosure). */
    if (IPPacket->TotalSize < IPPacket->HeaderSize ||
        IPPacket->Position > AvailableBytes ||
        IPPacket->TotalSize > AvailableBytes - IPPacket->Position) {
        TI_DbgPrint(MIN_TRACE, ("IP total length (%d) exceeds delivered length; discarding.\n",
                                IPPacket->TotalSize));
        /* Discard packet */
        IP4_COUNT(InHdrErrors);
        return;
    }

    AddrInitIPv4(&IPPacket->SrcAddr, ((PIPv4_HEADER)IPPacket->Header)->SrcAddr);
    AddrInitIPv4(&IPPacket->DstAddr, ((PIPv4_HEADER)IPPacket->Header)->DstAddr);

    TI_DbgPrint(MID_TRACE,("IPPacket->Position = %d\n",
                           IPPacket->Position));

    /* FIXME: Possibly forward packets with multicast addresses */

    /* FIXME: Should we allow packets to be received on the wrong interface? */
    /* XXX Find out if this packet is destined for us */
    ProcessFragment(IF, IPPacket);
}


VOID IPReceive( PIP_INTERFACE IF, PIP_PACKET IPPacket )
/*
 * FUNCTION: Receives an IP datagram (or fragment)
 * ARGUMENTS:
 *     IF       = Interface
 *     IPPacket = Pointer to IP packet
 */
{
    IPReceiveVersion(IF, IPPacket, 0);
}

VOID IPReceiveVersion( PIP_INTERFACE IF, PIP_PACKET IPPacket, UINT FrameVersion )
/*
 * FUNCTION: Receives an IP datagram (or fragment)
 * ARGUMENTS:
 *     IF           = Interface
 *     IPPacket     = Pointer to IP packet
 *     FrameVersion = IP version the frame's ethertype says (4 or 6), 0: not from a frame
 * NOTES:
 *     A datagram whose header says another version than its ethertype is dropped: what the
 *     adapter labelled is what the rest of the stack (and the firewall) sees
 */
{
    UCHAR FirstByte;
    UINT Version, BytesCopied;

    /* Read in the first IP header byte for version information */
    BytesCopied = CopyPacketToBuffer((PCHAR)&FirstByte,
                                     IPPacket->NdisPacket,
                                     IPPacket->Position,
                                     sizeof(UCHAR));
    if (BytesCopied != sizeof(UCHAR))
    {
        TI_DbgPrint(MIN_TRACE, ("Failed to copy in first byte\n"));
        IPPacket->Free(IPPacket);
        return;
    }

    /* Check that IP header has a supported version */
    Version = (FirstByte >> 4);

    if (FrameVersion != 0 && Version != FrameVersion)
    {
        TI_DbgPrint(MIN_TRACE, ("Datagram of version %u in a frame of version %u discarded.\n", Version, FrameVersion));
        IPPacket->Free(IPPacket);
        return;
    }

    switch (Version) {
        case 4:
            IPPacket->Type = IP_ADDRESS_V4;
            IPv4Receive(IF, IPPacket);
            break;
        case 6:
            IPPacket->Type = IP_ADDRESS_V6;
            /* lwIP's (if6.c) */
            TCPReceive6(IF, IPPacket);
            break;
        default:
            TI_DbgPrint(MIN_TRACE, ("Datagram has an unsupported IP version %d.\n", Version));
            break;
    }

    IPPacket->Free(IPPacket);
}

/* EOF */
