/*
 * PROJECT:     ReactOS AppXDeploymentClient
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The calls to the deployment service
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#ifndef DEPLOY_H
#define DEPLOY_H

/* Starts the service when needed, queues the operation: ERROR_SUCCESS and the id, or the service's refusal (EXTENDED: why) */
DWORD deploy_begin(DWORD kind, DWORD options, const WCHAR *target, GUID *id, DWORD *extended);
DWORD deploy_wait(const GUID *id, DWORD timeout, APPXSVC_STATUS *status);
DWORD deploy_cancel(const GUID *id);

/* The USER side of a registration or removal, in this process with this process's token (decision E): appx_user_sync over the service's
 * list/report calls. ERROR_ACCESS_DENIED below Medium integrity. Runs before the operation completes. */
DWORD deploy_user_part(void);

/* The packages of a query (APPXSVC_FIND_*): a heap array the caller frees with HeapFree; the service starts when needed */
DWORD deploy_find(DWORD kind, const WCHAR *value, APPXSVC_PACKAGE **items, DWORD *count);

/* The service's record of the calling user: is FULL_NAME registered for this user (shell32 starts only such an application) */
DWORD deploy_user_registered(const WCHAR *full_name, BOOL *registered);

/* The per-logon function: AppxLogon over RPC, then the user part (see AppxLogonSync, the export appxlogon.exe calls) */
DWORD deploy_logon(void);

#endif
