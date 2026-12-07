/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Raw calls of every service control manager function that takes a context handle
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _SCMCONTEXTHANDLEKINDSRPC_H_
#define _SCMCONTEXTHANDLEKINDSRPC_H_

/* The kinds of context handle of the interface */
#define KIND_MANAGER    0x01
#define KIND_SERVICE    0x02
#define KIND_LOCK       0x04
#define KIND_NOTIFY     0x08

UINT ScmKindCaseCount(VOID);
const char *ScmKindCaseName(UINT Case);
/* the kinds the function takes (a mask) */
UINT ScmKindCaseAccepts(UINT Case);
/* what it answers to the other kinds */
DWORD ScmKindCaseExpected(UINT Case);
/* Calls the function with the handle (by address: some functions take it in/out, and a refusal must leave it as it is).
   An exception of the RPC runtime is returned as 0x40000000 plus its code. */
DWORD ScmKindCall(UINT Case, PVOID *phHandle);

#endif /* _SCMCONTEXTHANDLEKINDSRPC_H_ */
