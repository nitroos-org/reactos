/*
 * Copyright 2008 Hans Leidekker for CodeWeavers
 *
 * Based on the handle implementation from wininet.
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

#include "windef.h"
#include "winbase.h"
#include "ws2tcpip.h"
#include "winhttp.h"

#include "wine/debug.h"
#include "winhttp_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(winhttp);

#define HANDLE_CHUNK_SIZE 0x10

static CRITICAL_SECTION handle_cs;
static CRITICAL_SECTION_DEBUG handle_cs_debug =
{
    0, 0, &handle_cs,
    { &handle_cs_debug.ProcessLocksList, &handle_cs_debug.ProcessLocksList },
      0, 0, { (ULONG_PTR)(__FILE__ ": handle_cs") }
};
static CRITICAL_SECTION handle_cs = { &handle_cs_debug, -1, 0, 0, 0, 0 };

static struct object_header **handles;
static ULONG_PTR next_handle;
static ULONG_PTR max_handles;

/* A handle value is its slot number + 1 in the low HANDLE_INDEX_BITS and a generation above them. A slot is reused
 * as soon as its handle is closed, but the value that was closed does not name the slot's next object: a thread that
 * still holds it (a call that another thread ended by closing the handle, which is how a blocked synchronous call is
 * cancelled) gets ERROR_INVALID_HANDLE instead of reaching another caller's object. */
#ifdef _WIN64
#define HANDLE_INDEX_BITS 24
#else
#define HANDLE_INDEX_BITS 16
#endif
#define HANDLE_INDEX_MASK (((ULONG_PTR)1 << HANDLE_INDEX_BITS) - 1)
#define HANDLE_GEN_MASK   ((ULONG_PTR)-1 >> (HANDLE_INDEX_BITS + 1))   /* the top bit stays clear */
static ULONG_PTR handle_gen;

/* the slot of a handle value, or -1 if the value does not name a live object; called under handle_cs */
static LONG_PTR handle_slot( ULONG_PTR handle )
{
    ULONG_PTR index = handle & HANDLE_INDEX_MASK;

    if (!index || index > max_handles || !handles[index - 1] || (ULONG_PTR)handles[index - 1]->handle != handle)
        return -1;
    return index - 1;
}

struct object_header *addref_object( struct object_header *hdr )
{
    ULONG refs = InterlockedIncrement( &hdr->refs );
    TRACE( "%p -> refcount = %lu\n", hdr, refs );
    return hdr;
}

struct object_header *grab_object( HINTERNET hinternet )
{
    struct object_header *hdr = NULL;
    ULONG_PTR handle = (ULONG_PTR)hinternet;
    LONG_PTR slot;

    EnterCriticalSection( &handle_cs );

    if ((slot = handle_slot( handle )) >= 0)
        hdr = addref_object( handles[slot] );

    LeaveCriticalSection( &handle_cs );

    TRACE( "handle %Ix -> %p\n", handle, hdr );
    return hdr;
}

void release_object( struct object_header *hdr )
{
    ULONG refs = InterlockedDecrement( &hdr->refs );
    TRACE( "object %p refcount = %lu\n", hdr, refs );
    if (!refs)
    {
        if (hdr->type == WINHTTP_HANDLE_TYPE_REQUEST) close_connection( (struct request *)hdr );

        send_callback( hdr, WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING, &hdr->handle, sizeof(HINTERNET) );

        TRACE( "destroying object %p\n", hdr );
        hdr->vtbl->destroy( hdr );
    }
}

HINTERNET alloc_handle( struct object_header *hdr )
{
    struct object_header **p;
    ULONG_PTR handle, num;

    hdr->handle = NULL;

    EnterCriticalSection( &handle_cs );
    if (!max_handles)
    {
        num = HANDLE_CHUNK_SIZE;
        if (!(p = calloc( 1, sizeof(*p) * num ))) goto end;
        handles = p;
        max_handles = num;
    }
    if (max_handles == next_handle)
    {
        size_t new_size, old_size = max_handles * sizeof(*handles);
        if (max_handles >= HANDLE_INDEX_MASK) goto end;   /* every slot number is taken */
        num = max_handles * 2;
        if (num > HANDLE_INDEX_MASK) num = HANDLE_INDEX_MASK;
        new_size = num * sizeof(*handles);
        if (!(p = realloc( handles, new_size ))) goto end;
        memset( (char *)p + old_size, 0, new_size - old_size );
        handles = p;
        max_handles = num;
    }
    handle = next_handle;
    if (handles[handle]) ERR("handle isn't free but should be\n");

    handles[handle] = addref_object( hdr );
    handle_gen = (handle_gen + 1) & HANDLE_GEN_MASK;
    hdr->handle = (HINTERNET)((handle_gen << HANDLE_INDEX_BITS) | (handle + 1));
    while ((next_handle < max_handles) && handles[next_handle]) next_handle++;

end:
    LeaveCriticalSection( &handle_cs );
    return hdr->handle;
}

BOOL free_handle( HINTERNET hinternet )
{
    BOOL ret = FALSE;
    ULONG_PTR handle = (ULONG_PTR)hinternet;
    struct object_header *hdr = NULL;
    LONG_PTR slot;

    EnterCriticalSection( &handle_cs );

    if ((slot = handle_slot( handle )) >= 0)
    {
        hdr = handles[slot];
        TRACE( "destroying handle %Ix for object %p\n", handle, hdr );
        handles[slot] = NULL;
        ret = TRUE;
    }

    LeaveCriticalSection( &handle_cs );

    if (hdr)
    {
        if (hdr->vtbl->handle_closing)
            hdr->vtbl->handle_closing( hdr );
        release_object( hdr );
    }

    if (slot >= 0)
    {
        EnterCriticalSection( &handle_cs );
        if (next_handle > (ULONG_PTR)slot && !handles[slot]) next_handle = slot;
        LeaveCriticalSection( &handle_cs );
    }

    return ret;
}
