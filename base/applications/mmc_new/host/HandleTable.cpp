/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Handle table with generation counts for the handles given to snap-ins
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "hostpch.h"

#define GENERATION_MASK 0x7FFF

CHandleTable::CHandleTable()
    : m_Slots(NULL)
    , m_Capacity(0)
    , m_Used(0)
    , m_FreeHead(0)
    , m_FreeTail(0)
{
}

CHandleTable::~CHandleTable()
{
    free(m_Slots);
}

LONG_PTR
CHandleTable::Allocate(void *pObject)
{
    ULONG Index;

    if (pObject == NULL)
        return 0;

    if (m_FreeHead == 0)
    {
        /* Grow in steps; a slot that is added is free and has generation 1 */
        if (m_Capacity >= MaxEntries)
            return 0;

        ULONG NewCapacity = m_Capacity ? m_Capacity * 2 : 16;
        if (NewCapacity > MaxEntries)
            NewCapacity = MaxEntries;

        SLOT *pNew = (SLOT *)realloc(m_Slots, NewCapacity * sizeof(SLOT));
        if (pNew == NULL)
            return 0;

        m_Slots = pNew;

        /* Chain the new slots so that the lowest index is handed out first */
        for (ULONG i = m_Capacity; i < NewCapacity; i++)
        {
            m_Slots[i].Object = NULL;
            m_Slots[i].Generation = 1;
            m_Slots[i].NextFree = (i + 1 < NewCapacity) ? (i + 2) : 0;
        }

        m_FreeHead = m_Capacity + 1;
        m_FreeTail = NewCapacity;
        m_Capacity = NewCapacity;
    }

    Index = m_FreeHead - 1;
    m_FreeHead = m_Slots[Index].NextFree;
    if (m_FreeHead == 0)
        m_FreeTail = 0;
    m_Slots[Index].NextFree = 0;
    m_Slots[Index].Object = pObject;
    m_Used++;

    return (LONG_PTR)((m_Slots[Index].Generation << 16) | (Index + 1));
}

CHandleTable::SLOT *
CHandleTable::Find(LONG_PTR Handle) const
{
    ULONG_PTR Value = (ULONG_PTR)Handle;

    /* Anything outside the 31 bit range was never handed out */
    if (Value == 0 || Value > 0x7FFFFFFF)
        return NULL;

    ULONG Slot = (ULONG)(Value & 0xFFFF);
    ULONG Generation = (ULONG)((Value >> 16) & GENERATION_MASK);

    if (Slot == 0 || Slot > m_Capacity || Generation == 0)
        return NULL;

    SLOT *pSlot = &m_Slots[Slot - 1];
    if (pSlot->Object == NULL || pSlot->Generation != Generation)
        return NULL;

    return pSlot;
}

void *
CHandleTable::Lookup(LONG_PTR Handle) const
{
    SLOT *pSlot = Find(Handle);
    return pSlot ? pSlot->Object : NULL;
}

BOOL
CHandleTable::Free(LONG_PTR Handle)
{
    SLOT *pSlot = Find(Handle);
    if (pSlot == NULL)
        return FALSE;

    ULONG Index = (ULONG)(pSlot - m_Slots);

    pSlot->Object = NULL;
    pSlot->Generation = (pSlot->Generation % GENERATION_MASK) + 1;
    /* A freed slot goes to the end of the line: the slot that was freed last is the last one to be used again, so a stale
       handle meets the same generation as late as possible. */
    pSlot->NextFree = 0;
    if (m_FreeTail != 0)
        m_Slots[m_FreeTail - 1].NextFree = Index + 1;
    else
        m_FreeHead = Index + 1;
    m_FreeTail = Index + 1;
    m_Used--;

    return TRUE;
}
