/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The RPC interface of the service
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <winerror.h>
#include "appxcore.h"
#include "appxsvc_s.h"

#define MAX_WAIT_MS     60000

extern volatile LONG g_appx_activity;      /* GetTickCount of the last call, for the idle timer */

void * __RPC_USER MIDL_user_allocate(SIZE_T size)
{
    return HeapAlloc(GetProcessHeap(), 0, size);
}

void __RPC_USER MIDL_user_free(void *p)
{
    HeapFree(GetProcessHeap(), 0, p);
}

DWORD __stdcall AppxBegin(handle_t hBinding, APPXSVC_REQUEST *pRequest, GUID *pOperation, DWORD *pExtended)
{
    struct appx_caller caller;
    DWORD error;

    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());
    *pExtended = 0;
    memset(pOperation, 0, sizeof(*pOperation));
    error = appx_caller_from_rpc(hBinding, &caller);
    if (error) return error;
    error = appx_queue_begin(&caller, pRequest->Kind, pRequest->Options, pRequest->Target, pOperation, pExtended);
    appx_caller_free(&caller);
    return error;
}

DWORD __stdcall AppxWait(handle_t hBinding, GUID *pOperation, DWORD dwTimeout, APPXSVC_STATUS *pStatus)
{
    struct appx_caller caller;
    struct appx_status status;
    DWORD error;

    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());
    memset(pStatus, 0, sizeof(*pStatus));
    error = appx_caller_from_rpc(hBinding, &caller);
    if (error) return error;
    error = appx_queue_wait(&caller, pOperation, min(dwTimeout, MAX_WAIT_MS), &status);
    appx_caller_free(&caller);
    if (error == ERROR_SUCCESS)
    {
        pStatus->State = status.state;
        pStatus->Percent = status.percent;
        pStatus->ErrorCode = status.error;
        pStatus->ExtendedCode = status.extended;
    }
    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());
    return error;
}

DWORD __stdcall AppxCancel(handle_t hBinding, GUID *pOperation)
{
    struct appx_caller caller;
    DWORD error;

    InterlockedExchange(&g_appx_activity, (LONG)GetTickCount());
    error = appx_caller_from_rpc(hBinding, &caller);
    if (error) return error;
    error = appx_queue_cancel(&caller, pOperation);
    appx_caller_free(&caller);
    return error;
}
