/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TLS for the listeners of a test
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <winsock2.h>
#include <stdlib.h>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/rsa.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

#include "tlsserver.h"

/* MBEDTLS_ERR_NET_RECV_FAILED and MBEDTLS_ERR_NET_SEND_FAILED */
#define RECV_FAILED (-0x004C)
#define SEND_FAILED (-0x004E)

struct _TLS_CONNECTION
{
    mbedtls_ssl_context Ssl;
    SOCKET Socket;
};

static mbedtls_entropy_context g_Entropy;
static mbedtls_ctr_drbg_context g_Random;
static mbedtls_pk_context g_Key;
static mbedtls_x509_crt g_Certificate;
static mbedtls_ssl_config g_Config;
static CRITICAL_SECTION g_Lock;

/* The connections share the generator */
static int Random(void *Context, unsigned char *Buffer, size_t Size)
{
    int Ret;

    EnterCriticalSection(&g_Lock);
    Ret = mbedtls_ctr_drbg_random(&g_Random, Buffer, Size);
    LeaveCriticalSection(&g_Lock);
    return Ret;
}

static BOOL MakeCertificate(void)
{
    static unsigned char Der[4096];
    mbedtls_x509write_cert Certificate;
    mbedtls_mpi Serial;
    int Size = 0;

    mbedtls_x509write_crt_init(&Certificate);
    mbedtls_mpi_init(&Serial);
    if (!mbedtls_pk_setup(&g_Key, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA))
        && !mbedtls_rsa_gen_key(mbedtls_pk_rsa(g_Key), Random, NULL, 2048, 65537)
        && !mbedtls_x509write_crt_set_subject_name(&Certificate, "CN=127.0.0.1")
        && !mbedtls_x509write_crt_set_issuer_name(&Certificate, "CN=127.0.0.1")
        && !mbedtls_mpi_lset(&Serial, 1)
        && !mbedtls_x509write_crt_set_serial(&Certificate, &Serial)
        && !mbedtls_x509write_crt_set_validity(&Certificate, "20250101000000", "20491231235959"))
    {
        mbedtls_x509write_crt_set_version(&Certificate, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&Certificate, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&Certificate, &g_Key);
        mbedtls_x509write_crt_set_issuer_key(&Certificate, &g_Key);
        /* It stands at the end of the buffer */
        Size = mbedtls_x509write_crt_der(&Certificate, Der, sizeof(Der), Random, NULL);
    }
    mbedtls_mpi_free(&Serial);
    mbedtls_x509write_crt_free(&Certificate);
    return Size > 0 && !mbedtls_x509_crt_parse_der(&g_Certificate, Der + sizeof(Der) - Size, Size);
}

BOOL TlsServerStart(void)
{
    InitializeCriticalSection(&g_Lock);
    mbedtls_entropy_init(&g_Entropy);
    mbedtls_ctr_drbg_init(&g_Random);
    mbedtls_pk_init(&g_Key);
    mbedtls_x509_crt_init(&g_Certificate);
    mbedtls_ssl_config_init(&g_Config);
    if (mbedtls_ctr_drbg_seed(&g_Random, mbedtls_entropy_func, &g_Entropy, NULL, 0) || !MakeCertificate()
        || mbedtls_ssl_config_defaults(&g_Config, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT))
    {
        return FALSE;
    }
    mbedtls_ssl_conf_rng(&g_Config, Random, NULL);
    return !mbedtls_ssl_conf_own_cert(&g_Config, &g_Certificate, &g_Key);
}

void TlsServerStop(void)
{
    mbedtls_ssl_config_free(&g_Config);
    mbedtls_x509_crt_free(&g_Certificate);
    mbedtls_pk_free(&g_Key);
    mbedtls_ctr_drbg_free(&g_Random);
    mbedtls_entropy_free(&g_Entropy);
    DeleteCriticalSection(&g_Lock);
}

BOOL TlsIsWanted(SOCKET Socket)
{
    char First;

    /* The type of a handshake record */
    return recv(Socket, &First, 1, MSG_PEEK) == 1 && First == 0x16;
}

static int Send(void *Context, const unsigned char *Data, size_t Size)
{
    int Ret = send(((TLS_CONNECTION *)Context)->Socket, (const char *)Data, (int)Size, 0);
    return Ret < 0 ? SEND_FAILED : Ret;
}

static int Receive(void *Context, unsigned char *Data, size_t Size)
{
    int Ret = recv(((TLS_CONNECTION *)Context)->Socket, (char *)Data, (int)Size, 0);
    return Ret < 0 ? RECV_FAILED : Ret;
}

TLS_CONNECTION *TlsAccept(SOCKET Socket)
{
    TLS_CONNECTION *Connection = calloc(1, sizeof(*Connection));

    if (!Connection)
        return NULL;
    Connection->Socket = Socket;
    mbedtls_ssl_init(&Connection->Ssl);
    if (!mbedtls_ssl_setup(&Connection->Ssl, &g_Config))
    {
        mbedtls_ssl_set_bio(&Connection->Ssl, Connection, Send, Receive, NULL);
        if (!mbedtls_ssl_handshake(&Connection->Ssl))
            return Connection;
    }
    mbedtls_ssl_free(&Connection->Ssl);
    free(Connection);
    return NULL;
}

int TlsRead(TLS_CONNECTION *Connection, char *Buffer, int Size)
{
    return mbedtls_ssl_read(&Connection->Ssl, (unsigned char *)Buffer, Size);
}

int TlsWrite(TLS_CONNECTION *Connection, const char *Data, int Size)
{
    return mbedtls_ssl_write(&Connection->Ssl, (const unsigned char *)Data, Size);
}

void TlsClose(TLS_CONNECTION *Connection)
{
    mbedtls_ssl_close_notify(&Connection->Ssl);
    mbedtls_ssl_free(&Connection->Ssl);
    free(Connection);
}
