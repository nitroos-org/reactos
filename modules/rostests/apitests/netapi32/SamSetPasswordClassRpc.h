/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A raw request to the account database's RPC interface (SamSetPasswordClassRpc.c)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _SAMSETPASSWORDCLASSRPC_H_
#define _SAMSETPASSWORDCLASSRPC_H_

#define SSPC_RPC_EXCEPTION 0x40000000

/* SamrSetInformationUser with UserSetPasswordInformation on the context handle of a user (the handle of samlib) */
LONG SspcRawSetPasswordClass(HANDLE hUser, PWSTR pwszPassword, BOOLEAN bExpired);

#endif
