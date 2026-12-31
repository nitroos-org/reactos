/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The server side of the FullPointerIds test (in a file of its own: the server and client headers of one
 *              interface cannot be included together)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <rpc.h>

#include "full_pointer_ids_s.h"

/* what the last call brought */
LONG g_full_calls, g_full_first, g_full_second;
BOOL g_full_same;

void __cdecl s_full_in(handle_t h, long *first, long *second)
{
    g_full_first = first ? *first : 0;
    g_full_second = second ? *second : 0;
    g_full_same = first == second;
    InterlockedIncrement(&g_full_calls);
}

void __cdecl s_full_out(handle_t h, long *value, FULL_LONG *first, FULL_LONG *second)
{
    long *answer = midl_user_allocate(sizeof(*answer));

    if (answer)
        *answer = value ? *value + 1 : 0;
    *first = *second = answer;
    InterlockedIncrement(&g_full_calls);
}
