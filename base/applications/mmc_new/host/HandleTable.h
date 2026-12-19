/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Handle table with generation counts for the handles given to snap-ins
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/*
 * A handle given to a snap-in (HSCOPEITEM, later HRESULTITEM) is never a pointer. It names a slot of this table and
 * the generation the slot had when the handle was handed out:
 *
 *   bits  0..15  slot index + 1   (1 .. 0xFFFE; so a handle is never 0)
 *   bits 16..30  generation       (1 .. 0x7FFF; bit 31 stays clear, so a handle is a positive 32 bit value)
 *
 * Freeing a slot advances its generation, so a handle that was valid once is rejected for as long as the generation
 * has not wrapped around to the same value. A value that was never handed out (garbage, a pointer, a negative
 * number, a value with bits above 31) is rejected too. Lookup never dereferences anything the caller passed in.
 */
class CHandleTable
{
public:
    static const ULONG MaxEntries = 0xFFFE;

    CHandleTable();
    ~CHandleTable();

    /* Returns 0 when the table is full or memory is short */
    LONG_PTR Allocate(void *pObject);

    /* Returns NULL for any handle that is not currently valid */
    void *Lookup(LONG_PTR Handle) const;

    /* Returns FALSE for any handle that is not currently valid */
    BOOL Free(LONG_PTR Handle);

    ULONG Count() const { return m_Used; }

private:
    struct SLOT
    {
        void *Object;       /* NULL when the slot is free */
        ULONG Generation;   /* 1 .. 0x7FFF */
        ULONG NextFree;     /* index + 1 of the next free slot, 0 = none; only used while free */
    };

    SLOT *m_Slots;
    ULONG m_Capacity;
    ULONG m_Used;
    ULONG m_FreeHead;       /* index + 1 of the first free slot, 0 = none */
    ULONG m_FreeTail;       /* index + 1 of the last free slot, 0 = none (free slots are used first in, first out) */

    SLOT *Find(LONG_PTR Handle) const;
};
