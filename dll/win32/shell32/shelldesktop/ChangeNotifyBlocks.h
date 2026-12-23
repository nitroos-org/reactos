/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Checks of the shared blocks of the change notification protocol (registration records and delivery
 *              tickets), used by the server and by the clients: the block belongs to another process, which can change
 *              it at any time, so it is copied once and the copy is checked and used
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

// The largest shared block (registration record or delivery ticket) the server takes in: an item id list and a header
#define CN_MAX_SHARED_BLOCK 0x100000

// The size of the data of a shared block that SHLockSharedEx returned: the size that its creator wrote in front of the data,
// but not more than what is really mapped (the creator can write any number there). Zero if the mapping cannot be queried.
static inline DWORD
GetSharedBlockSize(LPCVOID pData)
{
    const BYTE *pView = (const BYTE *)pData - sizeof(DWORD);
    MEMORY_BASIC_INFORMATION mbi;

    if (!VirtualQuery(pView, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT)
        return 0;

    SIZE_T cbMapped = mbi.RegionSize - (SIZE_T)(pView - (const BYTE *)mbi.BaseAddress);
    if (cbMapped <= sizeof(DWORD))
        return 0;
    cbMapped -= sizeof(DWORD);

    // The section can be one that another process chose (a file that can shrink under the view): an in-page error must
    // not be raised here, so the reads go through the system, which reports it as a failure
    DWORD cbHeader;
    if (!ReadProcessMemory(GetCurrentProcess(), pView, &cbHeader, sizeof(cbHeader), NULL))
        return 0;
    return (cbHeader < cbMapped) ? cbHeader : (DWORD)min(cbMapped, (SIZE_T)MAXDWORD);
}

// Does an item id list start at offset ib of the cb bytes at pb, and end (with its terminator) inside them?
static inline BOOL
IsIdListInside(const BYTE *pb, DWORD cb, DWORD ib)
{
    if (ib >= cb)
        return FALSE;

    for (;;)
    {
        USHORT cbItem;
        if (cb - ib < sizeof(cbItem))
            return FALSE;
        CopyMemory(&cbItem, pb + ib, sizeof(cbItem));
        if (cbItem == 0)
            return TRUE;
        if (cbItem < sizeof(cbItem) || cbItem > cb - ib)
            return FALSE;
        ib += cbItem;
    }
}

// Copies the shared block at pData (once) and returns the copy (SHAlloc), or NULL if the block is empty, smaller than
// cbMin or larger than CN_MAX_SHARED_BLOCK. *pcb is the size of the copy.
static inline LPVOID
CopySharedBlock(LPCVOID pData, DWORD cbMin, DWORD *pcb)
{
    DWORD cb = GetSharedBlockSize(pData);
    if (cb < cbMin || cb > CN_MAX_SHARED_BLOCK)
        return NULL;

    LPVOID pCopy = SHAlloc(cb);
    if (pCopy)
    {
        if (!ReadProcessMemory(GetCurrentProcess(), pData, pCopy, cb, NULL))
        {
            SHFree(pCopy);
            return NULL;
        }
        *pcb = cb;
    }
    return pCopy;
}

// Is the delivery ticket (a copy of cb bytes) consistent: the item id lists inside it and ended there?
static inline BOOL
IsTicketValid(const DELITICKET *pTicket, DWORD cb)
{
    if (pTicket->dwMagic != DELITICKET_MAGIC)
        return FALSE;
    if (pTicket->ibOffset1 &&
        (pTicket->ibOffset1 < sizeof(DELITICKET) || !IsIdListInside((const BYTE *)pTicket, cb, pTicket->ibOffset1)))
        return FALSE;
    if (pTicket->ibOffset2 &&
        (pTicket->ibOffset2 < sizeof(DELITICKET) || !IsIdListInside((const BYTE *)pTicket, cb, pTicket->ibOffset2)))
        return FALSE;
    return TRUE;
}
