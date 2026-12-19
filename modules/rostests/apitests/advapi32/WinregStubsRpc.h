/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Raw calls of the winreg interface (WinregStubsRpc.c)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/* A call that raised an exception in the client returns this plus the exception code */
#define WR_RPC_EXCEPTION 0x40000000

LONG WrOpenLocalMachine(PVOID *Handle);
LONG WrOpenSubKey(PVOID *Handle);
