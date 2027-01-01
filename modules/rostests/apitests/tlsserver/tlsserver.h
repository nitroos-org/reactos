/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TLS for the listeners of a test
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Include winsock2.h first. The certificate is made in memory by TlsServerStart and goes into no store and no file, so
 * a client gets a certificate error for it: the issuer is not known. The name is 127.0.0.1.
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _TLS_CONNECTION TLS_CONNECTION;

BOOL TlsServerStart(void);

/* Only without open connections. The next start makes another certificate. */
void TlsServerStop(void);

/* TRUE when the client begins with TLS. Waits for its first byte and leaves it in the socket. */
BOOL TlsIsWanted(SOCKET Socket);

/* NULL when the handshake fails, also when the client does not accept the certificate */
TLS_CONNECTION *TlsAccept(SOCKET Socket);

/* The number of bytes, 0 or less at the end */
int TlsRead(TLS_CONNECTION *Connection, char *Buffer, int Size);
int TlsWrite(TLS_CONNECTION *Connection, const char *Data, int Size);

/* The socket stays open */
void TlsClose(TLS_CONNECTION *Connection);

#ifdef __cplusplus
}
#endif
