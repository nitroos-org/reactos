/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     One engine at a time on a machine (see nu_lock.h)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#define WIN32_NO_STATUS
#include <stdlib.h>
#include <windef.h>
#include <ndk/ntndk.h>
#include "nu_lock.h"

struct nu_lock
{
    HANDLE file;
};

#define POLL_MS 50

int nu_lock_acquire(nu_w32fs *w, nu_lock **out, DWORD timeout_ms, int create)
{
    HANDLE h = NULL;
    DWORD waited = 0;
    nu_lock *l;

    *out = NULL;
    for (;;)
    {
        int r = nu_fs_win32_lock_try(w, create, &h);

        if (r == NU_FS_OK)
            break;
        if (r == NU_FS_NOENT)
            return NU_LOCK_NONE;
        if (r != NU_FS_BUSY)
            return NU_LOCK_ERROR;
        if (waited >= timeout_ms)
            return NU_LOCK_BUSY;
        {
            LARGE_INTEGER d;
            d.QuadPart = -(LONGLONG)POLL_MS * 10000;
            NtDelayExecution(FALSE, &d);
            waited += POLL_MS;
        }
    }
    l = malloc(sizeof(*l));
    if (!l)
    {
        NtClose(h);
        return NU_LOCK_ERROR;
    }
    l->file = h;
    *out = l;
    return NU_LOCK_OK;
}

void nu_lock_release(nu_lock *l)
{
    if (!l)
        return;
    NtClose(l->file);
    free(l);
}
