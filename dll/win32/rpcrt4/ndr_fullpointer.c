/*
 * Full Pointer Translation Routines
 *
 * Copyright 2006 Robert Shearman
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "rpc.h"
#include "rpcndr.h"

#include "wine/debug.h"
#include "wine/rbtree.h"

WINE_DEFAULT_DEBUG_CHANNEL(rpc);

/* The referent ids of a peer can be any numbers. The table indexed by the id keeps the size it was made with; every id
 * beyond it has an entry of its own here, so that the memory goes with the number of pointers and not with their ids. */
struct refid_entry
{
    struct rb_entry entry;
    ULONG RefId;
    void *Pointer;
    unsigned char State;
};

struct xlat_tables
{
    FULL_PTR_XLAT_TABLES tables; /* what the stubs see */
    struct rb_tree refids;
};

static int refid_compare(const void *key, const struct rb_entry *entry)
{
    ULONG RefId = *(const ULONG *)key;
    const struct refid_entry *refid = RB_ENTRY_VALUE(entry, const struct refid_entry, entry);

    return RefId < refid->RefId ? -1 : RefId > refid->RefId;
}

static void refid_free(struct rb_entry *entry, void *context)
{
    free(RB_ENTRY_VALUE(entry, struct refid_entry, entry));
}

static void *full_pointer_alloc(SIZE_T count, SIZE_T size)
{
    void *memory = calloc(count, size);

    if (!memory)
        RpcRaiseException(RPC_X_NO_MEMORY);
    return memory;
}

/* the places where the pointer and the state of an id are kept; FALSE for an id that has none (create: it gets them) */
static BOOL find_refid(PFULL_PTR_XLAT_TABLES pXlatTables, ULONG RefId, BOOL create, void ***pointer,
                       unsigned char **state)
{
    struct xlat_tables *xlat = CONTAINING_RECORD(pXlatTables, struct xlat_tables, tables);
    struct refid_entry *refid;
    struct rb_entry *entry;

    if (RefId < pXlatTables->RefIdToPointer.NumberOfEntries)
    {
        *pointer = &pXlatTables->RefIdToPointer.XlatTable[RefId];
        *state = &pXlatTables->RefIdToPointer.StateTable[RefId];
        return TRUE;
    }

    entry = rb_get(&xlat->refids, &RefId);
    if (entry)
        refid = RB_ENTRY_VALUE(entry, struct refid_entry, entry);
    else
    {
        if (!create)
            return FALSE;
        refid = full_pointer_alloc(1, sizeof(*refid));
        refid->RefId = RefId;
        rb_put(&xlat->refids, &RefId, &refid->entry);
    }
    *pointer = &refid->Pointer;
    *state = &refid->State;
    return TRUE;
}

/* an id for a new pointer: the one after the highest so far. After the last number come those that no pointer has;
 * 0 is the id of NULL. */
static ULONG new_refid(PFULL_PTR_XLAT_TABLES pXlatTables)
{
    void **pointer;
    unsigned char *state;

    while (!pXlatTables->NextRefId ||
           (find_refid(pXlatTables, pXlatTables->NextRefId, FALSE, &pointer, &state) && (*pointer || *state)))
        pXlatTables->NextRefId++;
    return pXlatTables->NextRefId++;
}

PFULL_PTR_XLAT_TABLES WINAPI NdrFullPointerXlatInit(ULONG NumberOfPointers,
                                                    XLAT_SIDE XlatSide)
{
    ULONG NumberOfBuckets;
    struct xlat_tables *xlat = full_pointer_alloc(1, sizeof(*xlat));
    FULL_PTR_XLAT_TABLES *pXlatTables = &xlat->tables;

    TRACE("(%ld, %d)\n", NumberOfPointers, XlatSide);

    rb_init(&xlat->refids, refid_compare);

    if (!NumberOfPointers) NumberOfPointers = 512;
    NumberOfBuckets = ((NumberOfPointers + 3) & ~3) - 1;

    pXlatTables->RefIdToPointer.XlatTable = full_pointer_alloc(NumberOfPointers, sizeof(void *));
    pXlatTables->RefIdToPointer.StateTable = full_pointer_alloc(NumberOfPointers, sizeof(unsigned char));
    pXlatTables->RefIdToPointer.NumberOfEntries = NumberOfPointers;

    TRACE("NumberOfBuckets = %ld\n", NumberOfBuckets);
    pXlatTables->PointerToRefId.XlatTable = full_pointer_alloc(NumberOfBuckets, sizeof(FULL_PTR_TO_REFID_ELEMENT *));
    pXlatTables->PointerToRefId.NumberOfBuckets = NumberOfBuckets;
    pXlatTables->PointerToRefId.HashMask = NumberOfBuckets - 1;

    pXlatTables->NextRefId = 1;
    pXlatTables->XlatSide = XlatSide;

    return pXlatTables;
}

void WINAPI NdrFullPointerXlatFree(PFULL_PTR_XLAT_TABLES pXlatTables)
{
    ULONG i;

    TRACE("(%p)\n", pXlatTables);

    /* free the entries in the table */
    for (i = 0; i < pXlatTables->PointerToRefId.NumberOfBuckets; i++)
    {
        PFULL_PTR_TO_REFID_ELEMENT XlatTableEntry;
        for (XlatTableEntry = pXlatTables->PointerToRefId.XlatTable[i];
            XlatTableEntry; )
        {
            PFULL_PTR_TO_REFID_ELEMENT Next = XlatTableEntry->Next;
            free(XlatTableEntry);
            XlatTableEntry = Next;
        }
    }

    free(pXlatTables->RefIdToPointer.XlatTable);
    free(pXlatTables->RefIdToPointer.StateTable);
    free(pXlatTables->PointerToRefId.XlatTable);
    rb_destroy(&CONTAINING_RECORD(pXlatTables, struct xlat_tables, tables)->refids, refid_free, NULL);

    free(CONTAINING_RECORD(pXlatTables, struct xlat_tables, tables));
}

int WINAPI NdrFullPointerQueryPointer(PFULL_PTR_XLAT_TABLES pXlatTables,
                                      void *pPointer, unsigned char QueryType,
                                      ULONG *pRefId )
{
    ULONG Hash = 0;
    unsigned int i;
    PFULL_PTR_TO_REFID_ELEMENT XlatTableEntry;
    void **pointer;
    unsigned char *state;

    TRACE("(%p, %p, %d, %p)\n", pXlatTables, pPointer, QueryType, pRefId);

    if (!pPointer)
    {
        *pRefId = 0;
        return 1;
    }

    /* simple hashing algorithm, don't know whether it matches native */
    for (i = 0; i < sizeof(pPointer); i++)
        Hash = (Hash * 3) ^ ((unsigned char *)&pPointer)[i];

    XlatTableEntry = pXlatTables->PointerToRefId.XlatTable[Hash & pXlatTables->PointerToRefId.HashMask];
    for (; XlatTableEntry; XlatTableEntry = XlatTableEntry->Next)
        if (pPointer == XlatTableEntry->Pointer)
        {
            *pRefId = XlatTableEntry->RefId;
            if (XlatTableEntry->State & QueryType)
                return 1;
            XlatTableEntry->State |= QueryType;
            return 0;
        }

    XlatTableEntry = full_pointer_alloc(1, sizeof(*XlatTableEntry));
    XlatTableEntry->Next = pXlatTables->PointerToRefId.XlatTable[Hash & pXlatTables->PointerToRefId.HashMask];
    XlatTableEntry->Pointer = pPointer;
    XlatTableEntry->RefId = *pRefId = new_refid(pXlatTables);
    XlatTableEntry->State = QueryType;
    pXlatTables->PointerToRefId.XlatTable[Hash & pXlatTables->PointerToRefId.HashMask] = XlatTableEntry;

    /* insert pointer into mapping table */
    find_refid(pXlatTables, XlatTableEntry->RefId, TRUE, &pointer, &state);
    *pointer = pPointer;
    *state = QueryType;

    return 0;
}

int WINAPI NdrFullPointerQueryRefId(PFULL_PTR_XLAT_TABLES pXlatTables,
                                    ULONG RefId, unsigned char QueryType,
                                    void **ppPointer)
{
    void **pointer;
    unsigned char *state;

    TRACE("(%p, 0x%lx, %d, %p)\n", pXlatTables, RefId, QueryType, ppPointer);

    if (!RefId)
        return 1;

    pXlatTables->NextRefId = max(RefId + 1, pXlatTables->NextRefId);

    /* a query without a type changes nothing */
    if (!find_refid(pXlatTables, RefId, QueryType != 0, &pointer, &state))
    {
        *ppPointer = NULL;
        return 0;
    }
    *ppPointer = *pointer;
    if (*state & QueryType)
        return 1;
    *state |= QueryType;
    return 0;
}

void WINAPI NdrFullPointerInsertRefId(PFULL_PTR_XLAT_TABLES pXlatTables,
                                      ULONG RefId, void *pPointer)
{
    ULONG Hash = 0;
    unsigned int i;
    PFULL_PTR_TO_REFID_ELEMENT XlatTableEntry;
    void **pointer;
    unsigned char *state;

    TRACE("(%p, 0x%lx, %p)\n", pXlatTables, RefId, pPointer);

    /* simple hashing algorithm, don't know whether it matches native */
    for (i = 0; i < sizeof(pPointer); i++)
        Hash = (Hash * 3) ^ ((unsigned char *)&pPointer)[i];

    XlatTableEntry = full_pointer_alloc(1, sizeof(*XlatTableEntry));
    XlatTableEntry->Next = pXlatTables->PointerToRefId.XlatTable[Hash & pXlatTables->PointerToRefId.HashMask];
    XlatTableEntry->Pointer = pPointer;
    XlatTableEntry->RefId = RefId;
    XlatTableEntry->State = 0;
    pXlatTables->PointerToRefId.XlatTable[Hash & pXlatTables->PointerToRefId.HashMask] = XlatTableEntry;

    /* insert pointer into mapping table */
    find_refid(pXlatTables, RefId, TRUE, &pointer, &state);
    *pointer = pPointer;
}

int WINAPI NdrFullPointerFree(PFULL_PTR_XLAT_TABLES pXlatTables, void *Pointer)
{
    ULONG Hash = 0;
    unsigned int i;
    PFULL_PTR_TO_REFID_ELEMENT XlatTableEntry;
    ULONG RefId = 0;
    void **pointer;
    unsigned char *state;

    TRACE("(%p, %p)\n", pXlatTables, Pointer);

    if (!Pointer)
        return 1;

    /* simple hashing algorithm, don't know whether it matches native */
    for (i = 0; i < sizeof(Pointer); i++)
        Hash = (Hash * 3) ^ ((unsigned char *)&Pointer)[i];

    XlatTableEntry = pXlatTables->PointerToRefId.XlatTable[Hash & pXlatTables->PointerToRefId.HashMask];
    for (; XlatTableEntry; XlatTableEntry = XlatTableEntry->Next)
        if (Pointer == XlatTableEntry->Pointer)
        {
            if (XlatTableEntry->State & 0x20)
                return 0;
            XlatTableEntry->State |= 0x20;
            RefId = XlatTableEntry->RefId;
            break;
        }

    if (!XlatTableEntry)
        return 0;

    if (find_refid(pXlatTables, RefId, FALSE, &pointer, &state))
    {
        *state |= 0x20;
        return 1;
    }

    return 0;
}
