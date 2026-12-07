/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Raw calls of the WLAN service's RPC interface (WlanSvcRaw.c)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _WLANSVCRAW_H_
#define _WLANSVCRAW_H_

/* An exception of the RPC runtime is returned as 0x40000000 plus its code */
DWORD WlsRawOpen(PVOID *phHandle);
DWORD WlsRawClose(PVOID *phHandle);
/* Frees the client side of a context handle that the server no longer knows or that was kept */
VOID WlsRawDestroy(PVOID *phHandle);

#endif /* _WLANSVCRAW_H_ */
