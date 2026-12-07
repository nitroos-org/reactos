/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The WLAN service ends the context handle of a client when it closes it: the handle that the call
 *              hands back is NULL. Left as it was, the RPC runtime kept a pointer to the freed entry, and a client
 *              handle that is made later at the same place was the old handle too.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * What Windows hands back is not recorded: verify on the Windows reference.
 */

#include <apitest.h>

#include "WlanSvcRaw.h"

#define RAW_RPC_EXCEPTION 0x40000000

START_TEST(WlanSvcCloseHandle)
{
    PVOID hFirst, hSecond;
    DWORD Err;

    Err = WlsRawOpen(&hFirst);
    if (Err != ERROR_SUCCESS)
    {
        skip("the WLAN service does not answer (0x%lx)\n", Err);
        return;
    }
    ok(hFirst != NULL, "_RpcOpenHandle gave no handle\n");

    Err = WlsRawClose(&hFirst);
    ok(Err == ERROR_SUCCESS, "_RpcCloseHandle returned %lu\n", Err);
    ok(hFirst == NULL, "_RpcCloseHandle left the handle (%p)\n", hFirst);
    if (hFirst != NULL)
    {
        /* the handle of a client that was closed but is still held: a second handle must not be it. A handle that is
           still held is released on the client side only (its server side is the stale entry) */
        Err = WlsRawOpen(&hSecond);
        ok(Err == ERROR_SUCCESS, "second _RpcOpenHandle returned %lu\n", Err);
        trace("old handle %p, new handle %p\n", hFirst, hSecond);
        if (Err == ERROR_SUCCESS)
        {
            ok(hSecond != hFirst, "the new handle is the handle that was closed\n");
            WlsRawClose(&hSecond);
            WlsRawDestroy(&hSecond);
        }
        WlsRawDestroy(&hFirst);
    }
}
