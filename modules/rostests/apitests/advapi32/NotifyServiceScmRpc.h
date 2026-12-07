/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Raw calls to the service control manager's RPC interface (NotifyServiceScmRpc.c)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _NOTIFYSERVICESCMRPC_H_
#define _NOTIFYSERVICESCMRPC_H_

/* The handle arguments that are passed by address are in/out: a call that forgets the handle sets it to NULL */
DWORD NscRawRegister(HANDLE hService, DWORD dwMask, PVOID *phNotify);
DWORD NscRawGetResults(PVOID hHandle, DWORD *pdwElements);
DWORD NscRawCloseNotify(PVOID *phHandle);
DWORD NscRawCloseService(PVOID *phHandle);
DWORD NscRawQueryStatus(PVOID hHandle);
DWORD NscRawLock(HANDLE hScm, PVOID *phLock);
DWORD NscRawUnlock(PVOID *phLock);

#endif /* _NOTIFYSERVICESCMRPC_H_ */
