/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Raw calls to the service control manager's RPC interface for ServiceRequestChecks (ServiceRequestChecksRpc.c)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _SERVICEREQUESTCHECKSRPC_H_
#define _SERVICEREQUESTCHECKSRPC_H_

/* An exception of the RPC runtime is returned as this base plus its code */
#define SRC_RPC_EXCEPTION 0x40000000

/* argc strings; a NULL entry is passed as a NULL string pointer */
DWORD SrcRawStartW(HANDLE hService, DWORD argc, LPWSTR *pStrings);
DWORD SrcRawStartA(HANDLE hService, DWORD argc, LPSTR *pStrings);
/* a start with argc > 0 and no vector at all */
DWORD SrcRawStartANoVector(HANDLE hService, DWORD argc);
/* ChangeServiceConfig with only the dependency list (pDeps, cbDeps bytes), everything else unchanged */
DWORD SrcRawChangeDependencies(HANDLE hService, const void *pDeps, DWORD cbDeps);
/* CreateService with the dependency list; *phService is the context handle that was made (NULL if none) */
DWORD SrcRawCreate(HANDLE hScm, LPCWSTR lpName, LPCWSTR lpPath, const void *pDeps, DWORD cbDeps, PVOID *phService);

/* a start with argc > 0 and no vector at all, W form */
DWORD SrcRawStartWNoVector(HANDLE hService, DWORD argc);
/* the ANSI forms of the two dependency calls (the size is in bytes of the ANSI list) */
DWORD SrcRawChangeDependenciesA(HANDLE hService, const void *pDeps, DWORD cbDeps);
DWORD SrcRawCreateA(HANDLE hScm, LPSTR lpName, LPSTR lpPath, const void *pDeps, DWORD cbDeps, PVOID *phService);

#endif
