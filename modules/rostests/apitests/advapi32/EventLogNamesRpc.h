/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Raw calls of the event log name functions (EventLogNamesRpc.c)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/* A call that raised an exception in the client returns this plus the exception code */
#define ELN_RPC_EXCEPTION 0x40000000

LONG ElnOpenW(BOOL Register, PCWSTR Buffer, USHORT Length, USHORT MaximumLength, PVOID *Handle);
LONG ElnOpenA(BOOL Register, PCSTR Buffer, USHORT Length, USHORT MaximumLength, PVOID *Handle);
LONG ElnOpenBackupW(PCWSTR Buffer, USHORT Length, USHORT MaximumLength, PVOID *Handle);
LONG ElnOpenBackupA(PCSTR Buffer, USHORT Length, USHORT MaximumLength, PVOID *Handle);
LONG ElnBackupW(PVOID Handle, PCWSTR Buffer, USHORT Length, USHORT MaximumLength);
LONG ElnBackupA(PVOID Handle, PCSTR Buffer, USHORT Length, USHORT MaximumLength);
LONG ElnClearA(PVOID Handle, PCSTR Buffer, USHORT Length, USHORT MaximumLength);
LONG ElnRecords(PVOID Handle, PULONG Oldest, PULONG Count);
LONG ElnClose(BOOL Register, PVOID *Handle);
