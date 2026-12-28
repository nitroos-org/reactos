/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     One engine at a time on a machine (see nu_lock.h)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <sddl.h>
#include "nu_lock.h"

struct nu_lock
{
    HANDLE mutex;
};

int nu_lock_acquire(nu_lock **out, DWORD timeout_ms)
{
    SECURITY_ATTRIBUTES sa;
    HANDLE m;
    DWORD w;
    nu_lock *l;

    *out = NULL;
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    sa.lpSecurityDescriptor = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
        return NU_LOCK_ERROR;
    m = CreateMutexW(&sa, FALSE, NU_LOCK_NAME);
    LocalFree(sa.lpSecurityDescriptor);
    if (!m)
        return NU_LOCK_ERROR;               /* including ACCESS_DENIED: the name is taken by something this program may not open */
    w = WaitForSingleObject(m, timeout_ms);
    if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED)
    {
        CloseHandle(m);
        return w == WAIT_TIMEOUT ? NU_LOCK_BUSY : NU_LOCK_ERROR;
    }
    l = malloc(sizeof(*l));
    if (!l)
    {
        ReleaseMutex(m);
        CloseHandle(m);
        return NU_LOCK_ERROR;
    }
    l->mutex = m;
    *out = l;
    return NU_LOCK_OK;
}

void nu_lock_release(nu_lock *l)
{
    if (!l)
        return;
    ReleaseMutex(l->mutex);
    CloseHandle(l->mutex);
    free(l);
}
