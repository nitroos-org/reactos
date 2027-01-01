/*
 * Lightweight mbedTLS-based implementation of the schannel (SSL/TLS) provider.
 *
 * Copyright 2015 Peter Hater
 * Copyright 2015 Ismael Ferreras Morezuelas <swyterzone+ros@gmail.com>
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "config.h"
#include "wine/port.h"

#ifdef __REACTOS__
 #include "precomp.h"
 #include <inaddr.h>
 #include <in6addr.h>
 #include <ip2string.h>
#else
 #include <stdarg.h>
 #include <errno.h>

 #include "windef.h"
 #include "winbase.h"
 #include "sspi.h"
 #include "schannel.h"
 #include "wine/debug.h"
 #include "wine/library.h"
#endif

WINE_DEFAULT_DEBUG_CHANNEL(schannel);

#if defined(SONAME_LIBMBEDTLS) && !defined(HAVE_SECURITY_SECURITY_H) && !defined(SONAME_LIBGNUTLS)

#include <mbedtls/ssl.h>
#include <mbedtls/net_sockets.h>

#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/md_internal.h>
#include <mbedtls/ssl_internal.h>

/* Chain errors that make a server certificate unusable and that the SSL policy of crypt32 does not report */
#define SCHAN_FATAL_CHAIN_ERRORS (CERT_TRUST_IS_NOT_SIGNATURE_VALID | CERT_TRUST_IS_UNTRUSTED_ROOT | \
                                  CERT_TRUST_IS_CYCLIC | CERT_TRUST_IS_PARTIAL_CHAIN | \
                                  CERT_TRUST_INVALID_BASIC_CONSTRAINTS | CERT_TRUST_INVALID_NAME_CONSTRAINTS | \
                                  CERT_TRUST_HAS_NOT_SUPPORTED_NAME_CONSTRAINT | \
                                  CERT_TRUST_HAS_NOT_DEFINED_NAME_CONSTRAINT | \
                                  CERT_TRUST_HAS_NOT_PERMITTED_NAME_CONSTRAINT | \
                                  CERT_TRUST_HAS_EXCLUDED_NAME_CONSTRAINT | CERT_TRUST_INVALID_POLICY_CONSTRAINTS | \
                                  CERT_TRUST_IS_EXPLICIT_DISTRUST)

/* wininet.h values of the chain policy checks */
#define SECURITY_FLAG_IGNORE_CERT_CN_INVALID 0x00001000

#define ROS_SCHAN_IS_BLOCKING(read_len)          ((read_len & 0xFFF00000) == 0xCCC00000)
#define ROS_SCHAN_IS_BLOCKING_MARSHALL(read_len) ((read_len & 0x000FFFFF) |  0xCCC00000)
#define ROS_SCHAN_IS_BLOCKING_RETRIEVE(read_len)  (read_len & 0x000FFFFF)

#ifndef __REACTOS__
 /* WINE defines the back-end glue in here */
 #include "secur32_priv.h"

 /* in ReactOS we use schannel instead of secur32 */
 WINE_DEFAULT_DEBUG_CHANNEL(secur32);

 /* WINE prefers to keep it optional, disable this to link explicitly */
 #include "schannel_mbedtls_lazyload.h"

 /* WINE does not define this standard win32 macro for some reason */
 #ifndef _countof
  #define _countof(a) (sizeof(a)/sizeof(*(a)))
 #endif
#endif

typedef struct
{
    mbedtls_ssl_context      ssl;
    mbedtls_ssl_config       conf;
    mbedtls_entropy_context  entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    struct schan_transport  *transport;
    WCHAR                   *target;
    DWORD                    cred_flags;
    BOOL                     manual_validation;
    BOOL                     cert_checked;
    DWORD                    enabled_protocols;
    BOOL                     version_checked;
    int                      kx_group;          /* the elliptic curve (mbedtls_ecp_group_id) of the key exchange, seen during the handshake */
    unsigned int             kx_dh_bits;        /* the size of the Diffie-Hellman prime in bits, seen during the handshake */
    char                    *alpn_names;        /* the offered ALPN protocol names, NUL separated */
    const char              *alpn_protocols[17];
    struct schan_client_cert *client_cert;      /* the certificate offered when the server asks for one, and its key */
} MBEDTLS_SESSION, *PMBEDTLS_SESSION;

/* custom `net_recv` callback adapter, mbedTLS uses it in mbedtls_ssl_read for
   pulling data from the underlying win32 net stack */
static int schan_pull_adapter(void *session, unsigned char *buff, size_t buff_len)
{
    MBEDTLS_SESSION *s = session;
    size_t requested = buff_len;
    int status;

    TRACE("MBEDTLS schan_pull_adapter: (%p/%p, %p, %u)\n", s, s->transport, buff, buff_len);

    status = schan_pull(s->transport, buff, &buff_len);

    TRACE("MBEDTLS schan_pull_adapter: (%p/%p, %p, %u) status: %#x\n", s, s->transport, buff, buff_len, status);

    if (status == NO_ERROR)
    {
        /* great, no more data left */
        if (buff_len == 0)
        {
            TRACE("Connection closed\n");
            return 0;
        }
        /* there's still some bytes that need pulling */
        else if (buff_len < requested)
        {
            TRACE("Pulled %u bytes before would block\n", buff_len);
            return ROS_SCHAN_IS_BLOCKING_MARSHALL(buff_len);
        }
        else
        {
            TRACE("Pulled %u bytes\n", buff_len);
            return buff_len;
        }
    }
    else if (status == EAGAIN)
    {
        TRACE("Would block before being able to pull anything, passing buff_len=%u\n", buff_len);
        return ROS_SCHAN_IS_BLOCKING_MARSHALL(buff_len);
    }
    else
    {
        ERR("Unknown status code from schan_pull: %d\n", status);
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }

    /* this should be unreachable */
    return MBEDTLS_ERR_NET_CONNECT_FAILED;
}

/* custom `net_send` callback adapter, mbedTLS uses it in mbedtls_ssl_write for
   pushing data to the underlying win32 net stack */
static int schan_push_adapter(void *session, const unsigned char *buff, size_t buff_len)
{
    MBEDTLS_SESSION *s = session;
    int status;

    TRACE("MBEDTLS schan_push_adapter: (%p/%p, %p, %u)\n", s, s->transport, buff, buff_len);

    status = schan_push(s->transport, buff, &buff_len);

    TRACE("MBEDTLS schan_push_adapter: (%p/%p, %p, %u) status: %#x\n", s, s->transport, buff, buff_len, status);

    if (status == NO_ERROR)
    {
        TRACE("Pushed %u bytes\n", buff_len);
        return buff_len;
    }
    else if (status == EAGAIN)
    {
        TRACE("Would block before being able to push anything. passing %u\n", buff_len);
        return ROS_SCHAN_IS_BLOCKING_MARSHALL(buff_len);
    }
    else
    {
        ERR("Unknown status code from schan_push: %d\n", status);
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }

    /* this should be unreachable */
    return MBEDTLS_ERR_NET_CONNECT_FAILED;
}

DWORD schan_imp_enabled_protocols(void)
{
    /* NOTE: No support for SSL 2.0 */
    TRACE("MBEDTLS schan_imp_enabled_protocols()\n");

    return 0
#ifdef MBEDTLS_SSL_PROTO_SSL3
        | SP_PROT_SSL3_CLIENT | SP_PROT_SSL3_SERVER
#endif
#ifdef MBEDTLS_SSL_PROTO_TLS1
        | SP_PROT_TLS1_0_CLIENT | SP_PROT_TLS1_0_SERVER
#endif
#ifdef MBEDTLS_SSL_PROTO_TLS1_1
        | SP_PROT_TLS1_1_CLIENT | SP_PROT_TLS1_1_SERVER
#endif
#ifdef MBEDTLS_SSL_PROTO_TLS1_2
        | SP_PROT_TLS1_2_CLIENT | SP_PROT_TLS1_2_SERVER
#endif
        ;
}

/* SP_PROT_* (client | server) bits of each mbedTLS minor version, lowest first */
static const struct
{
    int minor;
    DWORD protocols;
} schan_protocol_versions[] =
{
    { MBEDTLS_SSL_MINOR_VERSION_0, SP_PROT_SSL3 },
    { MBEDTLS_SSL_MINOR_VERSION_1, SP_PROT_TLS1_0 },
    { MBEDTLS_SSL_MINOR_VERSION_2, SP_PROT_TLS1_1 },
    { MBEDTLS_SSL_MINOR_VERSION_3, SP_PROT_TLS1_2 },
};

/* Limits the session to the credential's protocols; schan_imp_handshake rejects a version inside the range that
 * the credential does not enable (e.g. TLS 1.1 with only TLS 1.0 and 1.2 enabled) */
static void schan_imp_set_session_protocols(MBEDTLS_SESSION *s, DWORD enabled)
{
    unsigned int i;
    int min = -1, max = -1;

    s->enabled_protocols = enabled;
    for (i = 0; i < sizeof(schan_protocol_versions) / sizeof(schan_protocol_versions[0]); i++)
    {
        if (!(enabled & schan_protocol_versions[i].protocols))
            continue;
        if (min < 0)
            min = schan_protocol_versions[i].minor;
        max = schan_protocol_versions[i].minor;
    }

    /* Credentials without any mbedTLS protocol are refused by AcquireCredentialsHandle; keep the defaults otherwise */
    if (min < 0)
        return;

    TRACE("MBEDTLS protocol versions 3.%d-3.%d (enabled %#x)\n", min, max, enabled);
    mbedtls_ssl_conf_min_version(&s->conf, MBEDTLS_SSL_MAJOR_VERSION_3, min);
    mbedtls_ssl_conf_max_version(&s->conf, MBEDTLS_SSL_MAJOR_VERSION_3, max);
}

static BOOL schan_imp_version_enabled(const MBEDTLS_SESSION *s)
{
    unsigned int i;

    if (!s->enabled_protocols)
        return TRUE;
    for (i = 0; i < sizeof(schan_protocol_versions) / sizeof(schan_protocol_versions[0]); i++)
    {
        if (schan_protocol_versions[i].minor == s->ssl.minor_ver)
            return (s->enabled_protocols & schan_protocol_versions[i].protocols) != 0;
    }
    return FALSE;
}

static void schan_imp_debug(void *ctx, int level, const char *file, int line, const char *str)
{
    WARN("MBEDTLS schan_imp_debug: %s:%04d: %s\n", file, line, str);
}


/*
 * A client certificate. The private key is never copied out of its provider: mbedTLS gets an "RSA-alt" key whose sign
 * callback has the provider sign the hash (CryptSignHash on a CryptoAPI key, NCryptSignHash on a CNG key); what is
 * kept here is the provider handle, nothing of the key itself. Only RSA keys and PKCS#1 v1.5 signatures (what mbedTLS 2.x
 * does in a TLS 1.2 CertificateVerify). A certificate without a usable key, with a key that needs user interface, or
 * with another key type than RSA is not offered: the handshake goes the way it went without a certificate. TLS 1.0/1.1 sign the
 * MD5+SHA1 concatenation (md type NONE, 36 bytes): CryptoAPI CALG_SSL3_SHAMD5, CNG PKCS#1 padding without a hash name.
 */
#ifndef CERT_NCRYPT_KEY_SPEC
#define CERT_NCRYPT_KEY_SPEC 0xffffffff
#endif

typedef LONG (WINAPI *PNCRYPT_SIGN_HASH)(ULONG_PTR, void *, PBYTE, DWORD, PBYTE, DWORD, DWORD *, DWORD);
typedef LONG (WINAPI *PNCRYPT_FREE_OBJECT)(ULONG_PTR);

struct schan_client_cert
{
    mbedtls_x509_crt crt;
    mbedtls_pk_context pk;
    PCCERT_CONTEXT cert;        /* the session own reference: a key handle that is not ours (free = FALSE) belongs to this context */
    HCRYPTPROV prov;            /* CryptoAPI key: the provider (the key spec says which key of it) */
    DWORD key_spec;             /* AT_KEYEXCHANGE, AT_SIGNATURE, or CERT_NCRYPT_KEY_SPEC for a CNG key */
    BOOL free_prov;
    size_t key_len;             /* bytes of the modulus, the size of a signature */
    HMODULE ncrypt;
    PNCRYPT_SIGN_HASH ncrypt_sign;
};

static int schan_client_rsa_decrypt(void *ctx, int mode, size_t *olen, const unsigned char *input,
                                    unsigned char *output, size_t output_max_len)
{
    /* an RSA key exchange decrypts on the server side only */
    return MBEDTLS_ERR_RSA_BAD_INPUT_DATA;
}

static size_t schan_client_rsa_key_len(void *ctx)
{
    return ((struct schan_client_cert *)ctx)->key_len;
}

static int schan_client_rsa_sign(void *ctx, int (*f_rng)(void *, unsigned char *, size_t), void *p_rng, int mode,
                                 mbedtls_md_type_t md_alg, unsigned int hashlen, const unsigned char *hash,
                                 unsigned char *sig)
{
    struct schan_client_cert *cc = ctx;
    ALG_ID calg;
    const WCHAR *cng_alg;

    switch (md_alg)
    {
    case MBEDTLS_MD_SHA1:   calg = CALG_SHA1;    cng_alg = L"SHA1";   break;
    case MBEDTLS_MD_SHA256: calg = CALG_SHA_256; cng_alg = L"SHA256"; break;
    case MBEDTLS_MD_SHA384: calg = CALG_SHA_384; cng_alg = L"SHA384"; break;
    case MBEDTLS_MD_SHA512: calg = CALG_SHA_512; cng_alg = L"SHA512"; break;
    case MBEDTLS_MD_NONE:
        /* TLS 1.0 and 1.1: the signed value is MD5 + SHA1 (36 bytes), padded as PKCS#1 type 1 without a DigestInfo */
        if (hashlen != 36)
            return MBEDTLS_ERR_RSA_BAD_INPUT_DATA;
        calg = CALG_SSL3_SHAMD5;
        cng_alg = NULL;             /* CNG: no padding information */
        break;
    default:
        WARN("MBEDTLS client certificate: no signature for hash type %d\n", md_alg);
        return MBEDTLS_ERR_RSA_UNSUPPORTED_OPERATION;
    }

    if (cc->key_spec == CERT_NCRYPT_KEY_SPEC)
    {
        struct { const WCHAR *alg; } pad = { cng_alg };    /* BCRYPT_PKCS1_PADDING_INFO */
        DWORD len = 0;

        if (cc->ncrypt_sign(cc->prov, cng_alg ? &pad : NULL, (PBYTE)hash, hashlen, sig, (DWORD)cc->key_len, &len, 0x2 /* BCRYPT_PAD_PKCS1 */)
            || len != cc->key_len)
            return MBEDTLS_ERR_RSA_PRIVATE_FAILED;
        return 0;
    }
    else
    {
        HCRYPTHASH h;
        DWORD len = (DWORD)cc->key_len;
        BOOL ok;
        size_t i;

        if (!CryptCreateHash(cc->prov, calg, 0, 0, &h))
            return MBEDTLS_ERR_RSA_PRIVATE_FAILED;
        ok = CryptSetHashParam(h, HP_HASHVAL, hash, 0) && CryptSignHashW(h, cc->key_spec, NULL, 0, sig, &len);
        CryptDestroyHash(h);
        if (!ok || len != cc->key_len)
            return MBEDTLS_ERR_RSA_PRIVATE_FAILED;
        /* CryptoAPI returns the signature little endian */
        for (i = 0; i < len / 2; i++)
        {
            unsigned char t = sig[i];
            sig[i] = sig[len - 1 - i];
            sig[len - 1 - i] = t;
        }
        return 0;
    }
}

static void schan_client_cert_free(struct schan_client_cert *cc)
{
    if (!cc)
        return;
    mbedtls_pk_free(&cc->pk);
    mbedtls_x509_crt_free(&cc->crt);
    if (cc->key_spec == CERT_NCRYPT_KEY_SPEC)
    {
        if (cc->free_prov && cc->ncrypt)
        {
            PNCRYPT_FREE_OBJECT fo = (PNCRYPT_FREE_OBJECT)GetProcAddress(cc->ncrypt, "NCryptFreeObject");
            if (fo) fo(cc->prov);
        }
    }
    else if (cc->free_prov)
        CryptReleaseContext(cc->prov, 0);
    if (cc->ncrypt)
        FreeLibrary(cc->ncrypt);
    /* last: a handle that the certificate context owns is valid until this reference goes */
    if (cc->cert)
        CertFreeCertificateContext(cc->cert);
    HeapFree(GetProcessHeap(), 0, cc);
}

/* NULL: no certificate is offered (nothing usable); the credential's certificate is left alone */
static struct schan_client_cert *schan_client_cert_create(PCCERT_CONTEXT cert, PCCERT_CHAIN_CONTEXT chain)
{
    struct schan_client_cert *cc;
    ULONG_PTR key = 0;
    DWORD spec = 0, i;
    BOOL free_key = FALSE;

    if (!(cc = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*cc))))
        return NULL;
    mbedtls_x509_crt_init(&cc->crt);
    mbedtls_pk_init(&cc->pk);
    /* the session holds the certificate for as long as it holds the key handle: the application may free the credential
       (and its certificate) while the session lives */
    cc->cert = CertDuplicateCertificateContext(cert);
    cert = cc->cert;

    /* the key stays in its provider; silent: a key that would ask the user is not used */
    if (!CryptAcquireCertificatePrivateKey(cert, CRYPT_ACQUIRE_SILENT_FLAG | CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG |
                                           CRYPT_ACQUIRE_USE_PROV_INFO_FLAG, NULL,
                                           (HCRYPTPROV_OR_NCRYPT_KEY_HANDLE *)&key, &spec, &free_key))
    {
        WARN("MBEDTLS client certificate: no usable private key (error %lu)\n", GetLastError());
        goto fail;
    }
    cc->prov = (HCRYPTPROV)key;
    cc->key_spec = spec;
    cc->free_prov = free_key;
    if (spec == CERT_NCRYPT_KEY_SPEC)
    {
        if (!(cc->ncrypt = LoadLibraryW(L"ncrypt.dll")) ||
            !(cc->ncrypt_sign = (PNCRYPT_SIGN_HASH)GetProcAddress(cc->ncrypt, "NCryptSignHash")))
            goto fail;
    }

    /* the certificate, then the CAs between it and its root (the root is not sent) */
    if (mbedtls_x509_crt_parse_der(&cc->crt, cert->pbCertEncoded, cert->cbCertEncoded))
        goto fail;
    if (mbedtls_pk_get_type(&cc->crt.pk) != MBEDTLS_PK_RSA)
    {
        WARN("MBEDTLS client certificate: the key is not an RSA key\n");
        goto fail;
    }
    cc->key_len = mbedtls_pk_get_len(&cc->crt.pk);

    /* the chain was built with the credential: no lookup and no network here */
    if (chain && chain->cChain && chain->rgpChain[0]->cElement > 1)
    {
        PCERT_SIMPLE_CHAIN sc = chain->rgpChain[0];

        for (i = 1; i < sc->cElement; i++)
        {
            PCCERT_CONTEXT c = sc->rgpElement[i]->pCertContext;

            if (CertCompareCertificateName(X509_ASN_ENCODING, &c->pCertInfo->Subject, &c->pCertInfo->Issuer) &&
                i == sc->cElement - 1)
                break;      /* the root */
            if (mbedtls_x509_crt_parse_der(&cc->crt, c->pbCertEncoded, c->cbCertEncoded))
                break;
        }
    }

    if (mbedtls_pk_setup_rsa_alt(&cc->pk, cc, schan_client_rsa_decrypt, schan_client_rsa_sign, schan_client_rsa_key_len))
        goto fail;
    return cc;

fail:
    schan_client_cert_free(cc);
    return NULL;
}

BOOL schan_imp_create_session(schan_imp_session *session, schan_credentials *cred)
{
    MBEDTLS_SESSION *s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(MBEDTLS_SESSION));

    WARN("MBEDTLS schan_imp_create_session: %p %p %p\n", session, *session, cred);

    if (!(*session = (schan_imp_session)s))
    {
        ERR("Not enough memory to create session\n");
        return FALSE;
    }

    TRACE("MBEDTLS init entropy\n");
    mbedtls_entropy_init(&s->entropy);

    TRACE("MBEDTLS init random - change static entropy private data\n");
    mbedtls_ctr_drbg_init(&s->ctr_drbg);
    mbedtls_ctr_drbg_seed(&s->ctr_drbg, mbedtls_entropy_func, &s->entropy, NULL, 0);

    WARN("MBEDTLS init ssl\n");
    mbedtls_ssl_init(&s->ssl);

    WARN("MBEDTLS init conf\n");
    mbedtls_ssl_config_init(&s->conf);
    mbedtls_ssl_config_defaults(&s->conf, MBEDTLS_SSL_IS_CLIENT,
                                          MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);

    TRACE("MBEDTLS set BIO callbacks\n");
    mbedtls_ssl_set_bio(&s->ssl, s, schan_push_adapter, schan_pull_adapter, NULL);

    TRACE("MBEDTLS set endpoint to %s\n", (cred->credential_use & SECPKG_CRED_INBOUND) ? "server" : "client");
    mbedtls_ssl_conf_endpoint(&s->conf,   (cred->credential_use & SECPKG_CRED_INBOUND) ? MBEDTLS_SSL_IS_SERVER :
                                                                                         MBEDTLS_SSL_IS_CLIENT);

    TRACE("MBEDTLS set authmode\n");
    mbedtls_ssl_conf_authmode(&s->conf, MBEDTLS_SSL_VERIFY_NONE);

    TRACE("MBEDTLS set rng\n");
    mbedtls_ssl_conf_rng(&s->conf, mbedtls_ctr_drbg_random, &s->ctr_drbg);

    TRACE("MBEDTLS set dbg\n");
    mbedtls_ssl_conf_dbg(&s->conf, schan_imp_debug, stdout);

    schan_imp_set_session_protocols(s, cred->enabled_protocols);

    /* a client certificate that was given with the credential, offered when the server asks for one */
    if (cred->client_cert && !(cred->credential_use & SECPKG_CRED_INBOUND) &&
        (s->client_cert = schan_client_cert_create(cred->client_cert, cred->client_chain)))
    {
        if (mbedtls_ssl_conf_own_cert(&s->conf, &s->client_cert->crt, &s->client_cert->pk))
        {
            schan_client_cert_free(s->client_cert);
            s->client_cert = NULL;
        }
    }

    TRACE("MBEDTLS setup\n");
    mbedtls_ssl_setup(&s->ssl, &s->conf);

    TRACE("MBEDTLS schan_imp_create_session END!\n");
    return TRUE;
}

/*
 * The ALPN protocol names a client offers (SECBUFFER_APPLICATION_PROTOCOLS: the wire format of the extension, each name
 * with a length byte in front). Before the handshake starts. FALSE for a list that is empty or malformed.
 */
BOOL schan_imp_set_session_alpn(schan_imp_session session, const unsigned char *list, unsigned int size)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;
    unsigned int pos = 0, count = 0;
    char *names, *out;

    if (size == 0)
        return FALSE;
    names = HeapAlloc(GetProcessHeap(), 0, size + 1);
    if (!names)
        return FALSE;
    out = names;
    while (pos < size)
    {
        unsigned int len = list[pos++];

        if (len == 0 || pos + len > size || count >= 16)
        {
            HeapFree(GetProcessHeap(), 0, names);
            return FALSE;
        }
        s->alpn_protocols[count++] = out;
        memcpy(out, list + pos, len);
        out += len;
        *out++ = 0;
        pos += len;
    }
    s->alpn_protocols[count] = NULL;
    HeapFree(GetProcessHeap(), 0, s->alpn_names);
    s->alpn_names = names;
    return mbedtls_ssl_conf_alpn_protocols(&s->conf, s->alpn_protocols) == 0;
}

/* The protocol that the server chose, NULL when there is none (or the handshake is not over) */
const char *schan_imp_get_session_alpn(schan_imp_session session)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;

    return mbedtls_ssl_get_alpn_protocol(&s->ssl);
}

void schan_imp_dispose_session(schan_imp_session session)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;
    WARN("MBEDTLS schan_imp_dispose_session: %p\n", session);

    /* tell the other peer (a server) that we are going away */
    //ssl_close_notify(&s->ssl);

    HeapFree(GetProcessHeap(), 0, s->target);
    HeapFree(GetProcessHeap(), 0, s->alpn_names);
    mbedtls_ssl_free(&s->ssl);
    mbedtls_ctr_drbg_free(&s->ctr_drbg);
    mbedtls_entropy_free(&s->entropy);
    mbedtls_ssl_config_free(&s->conf);
    schan_client_cert_free(s->client_cert);

    /* safely overwrite the freed context with zeroes */
    HeapFree(GetProcessHeap(), HEAP_ZERO_MEMORY, s);
}

void schan_imp_set_session_transport(schan_imp_session session,
                                     struct schan_transport *t)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;

    TRACE("MBEDTLS schan_imp_set_session_transport: %p %p\n", session, t);

    s->transport = t;
}

/* RFC 6066 forbids an IP address in server_name, and Windows sends none for an address target */
static BOOL schan_is_address_literal(const char *target)
{
    const char *end;
    IN_ADDR addr4;
    IN6_ADDR addr6;

    if (!RtlIpv4StringToAddressA(target, TRUE, &end, &addr4) && !*end)
        return TRUE;
    if (!RtlIpv6StringToAddressA(target, &end, &addr6) && !*end)
        return TRUE;
    return FALSE;
}

void schan_imp_set_session_target(schan_imp_session session, const char *target)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;

    TRACE("MBEDTLS schan_imp_set_session_target: sess: %p hostname: %s\n", session, target);

    /* FIXME: WINE tests do not pass when we set the hostname because in the test cases
     * contacting 'www.winehq.org' the hostname is defined as 'localhost' so the server
     * sends a non-fatal alert which preemptively forces mbedTLS to close connection. */

    /* The name only feeds SNI: the server certificate is checked against the target by schan_validate_server_chain */
    if (schan_is_address_literal(target))
        return;

    mbedtls_ssl_set_hostname(&s->ssl, target);
}

void schan_imp_set_session_validation(schan_imp_session session, const WCHAR *target, DWORD flags, BOOL manual)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;

    s->cred_flags = flags;
    s->manual_validation = manual || (flags & SCH_CRED_MANUAL_CRED_VALIDATION);

    if (target)
    {
        SIZE_T size = (lstrlenW(target) + 1) * sizeof(WCHAR);

        s->target = HeapAlloc(GetProcessHeap(), 0, size);
        if (s->target)
            memcpy(s->target, target, size);
    }
}

/* The named curves of the key exchange (RFC 8422, IANA TLS supported groups): the number of the group and its size in bits.
 * mbedtls.dll does not export mbedtls_ecp_curve_info_from_grp_id */
static BOOL schannel_curve_info(int group_id, unsigned int *tls_id, unsigned int *bits)
{
    static const struct { int id; unsigned int tls_id, bits; } curves[] =
    {
        { MBEDTLS_ECP_DP_SECP192R1, 19, 192 }, { MBEDTLS_ECP_DP_SECP224R1, 21, 224 }, { MBEDTLS_ECP_DP_SECP256R1, 23, 256 },
        { MBEDTLS_ECP_DP_SECP384R1, 24, 384 }, { MBEDTLS_ECP_DP_SECP521R1, 25, 521 }, { MBEDTLS_ECP_DP_BP256R1, 26, 256 },
        { MBEDTLS_ECP_DP_BP384R1, 27, 384 }, { MBEDTLS_ECP_DP_BP512R1, 28, 512 }, { MBEDTLS_ECP_DP_CURVE25519, 29, 255 },
        { MBEDTLS_ECP_DP_SECP192K1, 18, 192 }, { MBEDTLS_ECP_DP_SECP224K1, 20, 224 }, { MBEDTLS_ECP_DP_SECP256K1, 22, 256 },
    };
    unsigned int i;

    for (i = 0; i < sizeof(curves) / sizeof(curves[0]); i++)
    {
        if (curves[i].id == group_id)
        {
            *tls_id = curves[i].tls_id;
            *bits = curves[i].bits;
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL schannel_suite_is_aead(const mbedtls_ssl_ciphersuite_t *cs);
static unsigned int schannel_get_cipher_key_size(int ciphersuite_id);
static unsigned int schannel_get_mac_key_size(int ciphersuite_id);
static ALG_ID schannel_get_cipher_algid(int ciphersuite_id);

/* The bytes the record layer adds around the data of one record, for SECPKG_ATTR_STREAM_SIZES (Windows Server 2022, kbatch8
 * evidence): header = record header 5 + the explicit nonce of GCM (8) or the explicit IV of CBC from TLS 1.1 on (block size),
 * trailer = the tag of an AEAD suite (16), or the MAC plus a block of padding for CBC (SHA-1 with AES: 36, with 3DES: 28) */
VOID schan_imp_get_stream_overhead(schan_imp_session session, DWORD *header, DWORD *trailer)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;
    const mbedtls_ssl_transform *t = s->ssl.transform;
    const mbedtls_ssl_ciphersuite_t *cs = t->ciphersuite_info;
    const mbedtls_cipher_info_t *ci = mbedtls_cipher_info_from_type(cs->cipher);

    *header = 5;
    if (schannel_suite_is_aead(cs))
    {
        *header += t->ivlen - t->fixed_ivlen;
        *trailer = (cs->flags & MBEDTLS_CIPHERSUITE_SHORT_TAG) ? 8 : 16;
    }
    else if (ci && ci->mode == MBEDTLS_MODE_CBC)
    {
        if (s->ssl.minor_ver >= MBEDTLS_SSL_MINOR_VERSION_2)
            *header += t->ivlen;
        *trailer = t->maclen + ci->block_size;
#if defined(MBEDTLS_SSL_CBC_RECORD_SPLITTING)
        /* TLS 1.0 with a CBC suite sends the first byte as a record of its own (the BEAST countermeasure of mbedTLS, which
         * Windows does not take: it reports 5 + 36 there). Both records are written one after the other into the buffers,
         * so the trailer must hold the first record (1 byte, MAC, padding) and the header and MAC and padding of the
         * second: kept safe here, at the price of a larger trailer than Windows reports for TLS 1.0. */
        if (s->ssl.minor_ver == MBEDTLS_SSL_MINOR_VERSION_1 && s->conf.cbc_record_splitting != MBEDTLS_SSL_CBC_RECORD_SPLITTING_DISABLED)
            *trailer = 2 * (t->maclen + ci->block_size) + 5;
#endif
    }
    else
        *trailer = t->maclen;
}

static void schan_copy_name(WCHAR *dest, const char *src)
{
    unsigned int i;

    for (i = 0; i < 63 && src[i]; i++)
        dest[i] = (src[i] == '-') ? '_' : (WCHAR)(unsigned char)src[i];
    dest[i] = 0;
}

/* SECPKG_ATTR_CIPHER_INFO, as on Windows Server 2022 (kbatch8 evidence): the protocol number of the wire (0x303), the
 * IANA name of the suite, AES / 3DES, the key length in bits (3DES 168), the block size, the hash of a non-AEAD suite
 * (SHA1 160), the key exchange (RSA 512..16384, DH 1024..1024, ECDH 0..65536), the certificate type and for ECDHE the
 * number of the curve (the TLS group: 23, 24, 29) as the key type */
SECURITY_STATUS schan_imp_get_cipher_info(schan_imp_session session, SCHAN_CIPHER_INFO *info)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;
    int ciphersuite_id = mbedtls_ssl_get_ciphersuite_id(mbedtls_ssl_get_ciphersuite(&s->ssl));
    const mbedtls_ssl_ciphersuite_t *cs = mbedtls_ssl_ciphersuite_from_id(ciphersuite_id);
    const mbedtls_cipher_info_t *ci = mbedtls_cipher_info_from_type(cs->cipher);
    ALG_ID cipher = schannel_get_cipher_algid(ciphersuite_id);
    const char *name, *hash = "", *exch = "", *cert = "RSA";

    memset(info, 0, sizeof(*info));
    info->dwVersion = 1;
    info->dwProtocol = 0x300 + s->ssl.minor_ver;
    info->dwCipherSuite = ciphersuite_id;
    info->dwBaseCipherSuite = ciphersuite_id;
    schan_copy_name(info->szCipherSuite, mbedtls_ssl_get_ciphersuite(&s->ssl));

    switch (cipher)
    {
        case CALG_3DES:   name = "3DES"; break;
        case CALG_DES:    name = "DES"; break;
        case CALG_RC4:    name = "RC4"; break;
        default:          name = "AES"; break;
    }
    schan_copy_name(info->szCipher, name);
    info->dwCipherLen = schannel_get_cipher_key_size(ciphersuite_id);
    info->dwCipherBlockLen = ci->block_size ? ci->block_size : 1;
    if (ci->mode == MBEDTLS_MODE_GCM || ci->mode == MBEDTLS_MODE_CCM || ci->mode == MBEDTLS_MODE_CHACHAPOLY)
        info->dwCipherBlockLen = 16;

    if (!schannel_suite_is_aead(cs))
    {
        switch (cs->mac)
        {
            case MBEDTLS_MD_MD5:    hash = "MD5"; break;
            case MBEDTLS_MD_SHA1:   hash = "SHA1"; break;
            case MBEDTLS_MD_SHA256: hash = "SHA256"; break;
            case MBEDTLS_MD_SHA384: hash = "SHA384"; break;
            default: break;
        }
        info->dwHashLen = schannel_get_mac_key_size(ciphersuite_id);
    }
    schan_copy_name(info->szHash, hash);

    switch (cs->key_exchange)
    {
        case MBEDTLS_KEY_EXCHANGE_RSA:
        case MBEDTLS_KEY_EXCHANGE_RSA_PSK:
            exch = "RSA"; info->dwMinExchangeLen = 512; info->dwMaxExchangeLen = 16384;
            break;
        case MBEDTLS_KEY_EXCHANGE_DHE_RSA:
        case MBEDTLS_KEY_EXCHANGE_DHE_PSK:
            exch = "DH"; info->dwMinExchangeLen = 1024; info->dwMaxExchangeLen = 1024;
            break;
        case MBEDTLS_KEY_EXCHANGE_ECDHE_RSA:
        case MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA:
        case MBEDTLS_KEY_EXCHANGE_ECDHE_PSK:
        case MBEDTLS_KEY_EXCHANGE_ECDH_RSA:
        case MBEDTLS_KEY_EXCHANGE_ECDH_ECDSA:
        {
            unsigned int tls_id, bits;

            exch = "ECDH"; info->dwMinExchangeLen = 0; info->dwMaxExchangeLen = 65536;
            info->dwKeyType = schannel_curve_info(s->kx_group, &tls_id, &bits) ? tls_id : 0;
            break;
        }
        default:
            break;
    }
    schan_copy_name(info->szExchange, exch);

    if (cs->key_exchange == MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA || cs->key_exchange == MBEDTLS_KEY_EXCHANGE_ECDH_ECDSA)
        cert = "ECDSA";
    schan_copy_name(info->szCertificate, cert);
    return SEC_E_OK;
}

static SECURITY_STATUS schan_add_peer_chain(const mbedtls_x509_crt *peer_cert, HCERTSTORE store,
                                            PCCERT_CONTEXT *ret);

static SECURITY_STATUS schan_status_from_chain_error(DWORD error)
{
    switch (error)
    {
        case CERT_E_EXPIRED:
            return SEC_E_CERT_EXPIRED;

        case CERT_E_CN_NO_MATCH:
            return SEC_E_WRONG_PRINCIPAL;

        case CERT_E_UNTRUSTEDROOT:
        case CERT_E_UNTRUSTEDTESTROOT:
        case CERT_E_CHAINING:
        case TRUST_E_CERT_SIGNATURE:
            return SEC_E_UNTRUSTED_ROOT;

        default:
            return SEC_E_CERT_UNKNOWN;
    }
}

/* Whether a CRL distribution point gave no answer. The offline bit alone does not tell it: a certificate that names
 * only an OCSP responder that gave no answer has it too, and is judged as one without revocation information. */
static BOOL schan_chain_has_offline_source(PCCERT_CHAIN_CONTEXT chain)
{
    DWORD i, j;

    for (i = 0; i < chain->cChain; i++)
        for (j = 0; j < chain->rgpChain[i]->cElement; j++)
        {
            const CERT_CHAIN_ELEMENT *element = chain->rgpChain[i]->rgpElement[j];
            const CERT_INFO *info = element->pCertContext->pCertInfo;

            if ((element->TrustStatus.dwErrorStatus & CERT_TRUST_IS_OFFLINE_REVOCATION) &&
                CertFindExtension(szOID_CRL_DIST_POINTS, info->cExtension, info->rgExtension))
                return TRUE;
        }
    return FALSE;
}

/* Windows schannel checks the chain of a server itself unless the caller asked to do it */
static SECURITY_STATUS schan_validate_server_chain(MBEDTLS_SESSION *s)
{
    static char server_auth_oid[] = szOID_PKIX_KP_SERVER_AUTH;
    char *usages[] = { server_auth_oid };
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl_para;
    CERT_CHAIN_POLICY_PARA policy_para;
    CERT_CHAIN_POLICY_STATUS policy_status;
    CERT_CHAIN_PARA chain_para;
    CERT_CHAIN_CONTEXT policy_chain;
    PCCERT_CHAIN_CONTEXT chain = NULL;
    PCCERT_CONTEXT leaf = NULL;
    HCERTSTORE store;
    SECURITY_STATUS status;
    DWORD chain_flags = 0;

    /* Without a target name there is nothing to match, which Windows reports before any chain error */
    if (!s->target && !(s->cred_flags & SCH_CRED_NO_SERVERNAME_CHECK))
        return SEC_E_WRONG_PRINCIPAL;

    store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
    if (!store)
        return SEC_E_INTERNAL_ERROR;

    status = schan_add_peer_chain(s->ssl.session_negotiate ? s->ssl.session_negotiate->peer_cert : NULL, store, &leaf);
    if (status != SEC_E_OK || !leaf)
    {
        CertCloseStore(store, 0);
        return SEC_E_CERT_UNKNOWN;
    }

    memset(&chain_para, 0, sizeof(chain_para));
    chain_para.cbSize = sizeof(chain_para);
    chain_para.RequestedUsage.dwType = USAGE_MATCH_TYPE_OR;
    chain_para.RequestedUsage.Usage.cUsageIdentifier = 1;
    chain_para.RequestedUsage.Usage.rgpszUsageIdentifier = usages;

    if (s->cred_flags & SCH_CRED_REVOCATION_CHECK_CHAIN_END_CERT)
        chain_flags = CERT_CHAIN_REVOCATION_CHECK_END_CERT;
    else if (s->cred_flags & SCH_CRED_REVOCATION_CHECK_CHAIN)
        chain_flags = CERT_CHAIN_REVOCATION_CHECK_CHAIN;
    else if (s->cred_flags & SCH_CRED_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT)
        chain_flags = CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;

    if (!CertGetCertificateChain(NULL, leaf, NULL, store, &chain_para, chain_flags, NULL, &chain))
    {
        status = SEC_E_CERT_UNKNOWN;
        goto done;
    }

    memset(&ssl_para, 0, sizeof(ssl_para));
    ssl_para.cbSize = sizeof(ssl_para);
    ssl_para.dwAuthType = AUTHTYPE_SERVER;
    if (s->cred_flags & SCH_CRED_NO_SERVERNAME_CHECK)
        ssl_para.fdwChecks = SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
    ssl_para.pwszServerName = s->target;

    memset(&policy_para, 0, sizeof(policy_para));
    policy_para.cbSize = sizeof(policy_para);
    policy_para.pvExtraPolicyPara = &ssl_para;

    memset(&policy_status, 0, sizeof(policy_status));
    policy_status.cbSize = sizeof(policy_status);

    /* These errors are judged below from the chain status, after the ones of the policy */
    policy_chain = *chain;
    policy_chain.TrustStatus.dwErrorStatus &= ~(CERT_TRUST_IS_REVOKED | CERT_TRUST_REVOCATION_STATUS_UNKNOWN |
                                                CERT_TRUST_IS_OFFLINE_REVOCATION | CERT_TRUST_INVALID_BASIC_CONSTRAINTS |
                                                CERT_TRUST_HAS_NOT_PERMITTED_NAME_CONSTRAINT |
                                                CERT_TRUST_HAS_EXCLUDED_NAME_CONSTRAINT);
    if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, &policy_chain, &policy_para, &policy_status))
    {
        status = SEC_E_CERT_UNKNOWN;
        goto done;
    }

    /* A certificate that is expired and not valid for the usage is reported as expired */
    if (policy_status.dwError == CERT_E_WRONG_USAGE && (chain->TrustStatus.dwErrorStatus & CERT_TRUST_IS_NOT_TIME_VALID))
        policy_status.dwError = CERT_E_EXPIRED;

    status = SEC_E_OK;
    if (policy_status.dwError && policy_status.dwError != CERT_E_CN_NO_MATCH)
    {
        /* Windows reports an untrusted or incomplete chain ahead of an expiry: a certificate that is
         * both expired and of an unknown/untrusted issuer is rejected as UNTRUSTED_ROOT, not EXPIRED.
         * Basic-constraint failures stay WRONG_USAGE below, so they are excluded here. (T114) */
        if (policy_status.dwError == CERT_E_EXPIRED &&
            !(chain->TrustStatus.dwErrorStatus & CERT_TRUST_INVALID_BASIC_CONSTRAINTS) &&
            (chain->TrustStatus.dwErrorStatus & SCHAN_FATAL_CHAIN_ERRORS))
            status = SEC_E_UNTRUSTED_ROOT;
        else
        {
            WARN("MBEDTLS server certificate rejected: %#x\n", policy_status.dwError);
            status = schan_status_from_chain_error(policy_status.dwError);
        }
    }
    /* Not in what the policy was given: a signer that is not a CA, a violated name constraint */
    else if (chain->TrustStatus.dwErrorStatus & CERT_TRUST_INVALID_BASIC_CONSTRAINTS)
        status = SEC_E_CERT_WRONG_USAGE;
    else if (chain->TrustStatus.dwErrorStatus & SCHAN_FATAL_CHAIN_ERRORS)
        status = SEC_E_UNTRUSTED_ROOT;
    /* Windows reports a name mismatch before any revocation state, so an excused revocation error cannot hide it */
    else if (policy_status.dwError == CERT_E_CN_NO_MATCH)
        status = SEC_E_WRONG_PRINCIPAL;
    else if (chain_flags && (chain->TrustStatus.dwErrorStatus & CERT_TRUST_IS_REVOKED))
        status = CRYPT_E_REVOKED;
    /* A source that was unreachable makes the whole revocation state offline, and only the offline flag may excuse it */
    else if (chain_flags && schan_chain_has_offline_source(chain))
    {
        if (!(s->cred_flags & SCH_CRED_IGNORE_REVOCATION_OFFLINE))
            status = CRYPT_E_REVOCATION_OFFLINE;
    }
    else if (chain_flags && (chain->TrustStatus.dwErrorStatus & CERT_TRUST_REVOCATION_STATUS_UNKNOWN) &&
             !(s->cred_flags & SCH_CRED_IGNORE_NO_REVOCATION_CHECK))
        status = CRYPT_E_NO_REVOCATION_CHECK;

done:
    if (chain)
        CertFreeCertificateChain(chain);
    CertFreeCertificateContext(leaf);
    CertCloseStore(store, 0);
    return status;
}

SECURITY_STATUS schan_imp_handshake(schan_imp_session session)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;
    int err = 0;

    /* Step through the handshake so the server certificate is checked before the client answers it */
    while (s->ssl.state != MBEDTLS_SSL_HANDSHAKE_OVER)
    {
        /* The negotiated version is known once the ServerHello is parsed */
        if (!s->version_checked && s->conf.endpoint == MBEDTLS_SSL_IS_CLIENT &&
            s->ssl.state > MBEDTLS_SSL_SERVER_HELLO)
        {
            if (!schan_imp_version_enabled(s))
            {
                WARN("MBEDTLS server chose disabled protocol 3.%d\n", s->ssl.minor_ver);
                return SEC_E_ALGORITHM_MISMATCH;
            }
            s->version_checked = TRUE;

            /* TLS 1.0/1.1 sign the MD5+SHA1 value: a CNG key cannot (no PKCS#1 padding without a hash name there), so
               such a session answers a CertificateRequest with an empty Certificate, as without a credential
               certificate (a CryptoAPI key signs it, CALG_SSL3_SHAMD5) */
            if (s->client_cert && s->client_cert->key_spec == CERT_NCRYPT_KEY_SPEC &&
                s->ssl.minor_ver < MBEDTLS_SSL_MINOR_VERSION_3 && s->ssl.handshake)
            {
                static mbedtls_ssl_key_cert no_key_cert;    /* cert == NULL: mbedtls_ssl_own_cert returns no certificate */

                s->ssl.handshake->key_cert = &no_key_cert;
            }
        }

        if (!s->cert_checked && s->conf.endpoint == MBEDTLS_SSL_IS_CLIENT &&
            s->ssl.state > MBEDTLS_SSL_SERVER_CERTIFICATE)
        {
            /* Windows answers a rejected server with the status alone, no alert record */
            if (!s->manual_validation)
            {
                SECURITY_STATUS status = schan_validate_server_chain(s);

                if (status != SEC_E_OK)
                    return status;
            }

            /* Mark checked only after the chain validates, so a retried handshake re-validates instead of completing against an unvalidated server */
            s->cert_checked = TRUE;
        }

        err = mbedtls_ssl_handshake_step(&s->ssl);

        /* The key exchange parameters are freed with the handshake data when it ends: keep what
           SECPKG_ATTR_CONNECTION_INFO and SECPKG_ATTR_CIPHER_INFO report of them */
        if (s->ssl.handshake)
        {
            if (s->ssl.handshake->ecdh_ctx.grp.id != MBEDTLS_ECP_DP_NONE)
                s->kx_group = s->ssl.handshake->ecdh_ctx.grp.id;
            if (s->ssl.handshake->dhm_ctx.len)
                s->kx_dh_bits = (unsigned int)s->ssl.handshake->dhm_ctx.len * 8;
        }

        if (err != 0)
            break;
    }

    TRACE("MBEDTLS schan_imp_handshake: %p  err: %#x \n", session, err);

    if (ROS_SCHAN_IS_BLOCKING(err))
    {
        TRACE("Received ERR_NET_WANT_READ/WRITE... let's try again!\n");
        return SEC_I_CONTINUE_NEEDED;
    }
    else if (err == MBEDTLS_ERR_SSL_FEATURE_UNAVAILABLE)
    {
        ERR("schan_imp_handshake: SSL Feature unavailable...\n");
        return SEC_E_UNSUPPORTED_FUNCTION;
    }
    else if (err == MBEDTLS_ERR_SSL_BAD_HS_PROTOCOL_VERSION)
    {
        /* The server chose a protocol version the session does not offer */
        WARN("schan_imp_handshake: no common protocol version\n");
        return SEC_E_ALGORITHM_MISMATCH;
    }
    else if (err == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE && s->ssl.in_msg &&
             s->ssl.in_msg[1] == MBEDTLS_SSL_ALERT_MSG_PROTOCOL_VERSION)
    {
        /* The server refused every version offered; Windows reports this alert as SEC_E_UNSUPPORTED_FUNCTION */
        WARN("schan_imp_handshake: server refused the offered protocol versions\n");
        return SEC_E_UNSUPPORTED_FUNCTION;
    }
    else if (err != 0)
    {
        ERR("schan_imp_handshake: Oops! mbedtls_ssl_handshake returned the following error code: -%#x...\n", -err);
        return SEC_E_INTERNAL_ERROR;
    }

    WARN("schan_imp_handshake: Handshake completed!\n");
    WARN("schan_imp_handshake: Protocol is %s, Cipher suite is %s\n", mbedtls_ssl_get_version(&s->ssl),
                                                                      mbedtls_ssl_get_ciphersuite(&s->ssl));
    return SEC_E_OK;
}

static unsigned int schannel_get_cipher_key_size(int ciphersuite_id)
{
    const mbedtls_ssl_ciphersuite_t *ssl_cipher_suite = mbedtls_ssl_ciphersuite_from_id(ciphersuite_id);
    const mbedtls_cipher_info_t          *cipher_info = mbedtls_cipher_info_from_type(ssl_cipher_suite->cipher);

    unsigned int key_bitlen = cipher_info->key_bitlen;

    /* Windows reports the effective 168 bits of three-key triple DES, not the 192 bits of the key material */
    if (cipher_info->type == MBEDTLS_CIPHER_DES_EDE3_ECB || cipher_info->type == MBEDTLS_CIPHER_DES_EDE3_CBC)
        key_bitlen = 168;

    TRACE("MBEDTLS schannel_get_cipher_key_size: Unknown cipher %#x, returning %u\n", ciphersuite_id, key_bitlen);

    return key_bitlen;
}

/* AEAD suites (GCM, CCM, ChaCha20-Poly1305) have no separate MAC: the hash of the suite is only its PRF */
static BOOL schannel_suite_is_aead(const mbedtls_ssl_ciphersuite_t *cs)
{
    const mbedtls_cipher_info_t *ci = mbedtls_cipher_info_from_type(cs->cipher);

    return ci && (ci->mode == MBEDTLS_MODE_GCM || ci->mode == MBEDTLS_MODE_CCM || ci->mode == MBEDTLS_MODE_CHACHAPOLY);
}

static unsigned int schannel_get_mac_key_size(int ciphersuite_id)
{
    const mbedtls_ssl_ciphersuite_t *ssl_cipher_suite = mbedtls_ssl_ciphersuite_from_id(ciphersuite_id);

    /* Windows Server 2022: 0 for the GCM suites, 160 for SHA-1 (kbatch8 evidence) */
    if (schannel_suite_is_aead(ssl_cipher_suite))
        return 0;
    const mbedtls_md_info_t                  *md_info = mbedtls_md_info_from_type(ssl_cipher_suite->mac);

    int md_size = md_info->size * CHAR_BIT; /* return the size in bits, as the secur32:schannel winetest shows */

    TRACE("MBEDTLS schannel_get_mac_key_size: returning %i\n", md_size);

    return md_size;
}

/* The size in bits of the key of the server certificate (RSA: the modulus) */
static unsigned int schannel_server_key_bits(const MBEDTLS_SESSION *s)
{
    const mbedtls_x509_crt *crt = NULL;

    if (s->conf.endpoint == MBEDTLS_SSL_IS_SERVER)
        crt = s->conf.key_cert ? s->conf.key_cert->cert : NULL;
    else
        crt = mbedtls_ssl_get_peer_cert(&s->ssl);

    return crt ? (unsigned int)mbedtls_pk_get_bitlen(&crt->pk) : 0;
}

/* dwExchStrength of SECPKG_ATTR_CONNECTION_INFO, in bits as measured on Windows Server 2022 (kbatch8 evidence):
 * ECDHE the size of the curve (384 for P-384, 255 for X25519), RSA key exchange the size of the server key (2048),
 * DHE the size of the Diffie-Hellman group (2048) */
static unsigned int schannel_get_kx_key_size(const MBEDTLS_SESSION *s, int ciphersuite_id)
{
    const mbedtls_ssl_ciphersuite_t *ssl_ciphersuite = mbedtls_ssl_ciphersuite_from_id(ciphersuite_id);

    switch (ssl_ciphersuite->key_exchange)
    {
        case MBEDTLS_KEY_EXCHANGE_ECDHE_RSA:
        case MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA:
        case MBEDTLS_KEY_EXCHANGE_ECDHE_PSK:
        case MBEDTLS_KEY_EXCHANGE_ECDH_RSA:
        case MBEDTLS_KEY_EXCHANGE_ECDH_ECDSA:
        {
            unsigned int tls_id, bits;

            return schannel_curve_info(s->kx_group, &tls_id, &bits) ? bits : 0;
        }

        case MBEDTLS_KEY_EXCHANGE_DHE_RSA:
        case MBEDTLS_KEY_EXCHANGE_DHE_PSK:
            return s->kx_dh_bits;

        case MBEDTLS_KEY_EXCHANGE_RSA:
        case MBEDTLS_KEY_EXCHANGE_RSA_PSK:
            return schannel_server_key_bits(s);

        default:
            TRACE("MBEDTLS schannel_get_kx_key_size: Unknown kx %#x, returning 0\n", ssl_ciphersuite->key_exchange);
            return 0;
    }
}

static DWORD schannel_get_protocol(const mbedtls_ssl_context *ssl, const mbedtls_ssl_config *conf)
{
    /* FIXME: currently schannel only implements client connections, but
     * there's no reason it couldn't be used for servers as well. The
     * context doesn't tell us which it is, so decide based on ssl endpoint value. */

    switch (ssl->minor_ver)
    {
        case MBEDTLS_SSL_MINOR_VERSION_0:
            return (conf->endpoint == MBEDTLS_SSL_IS_CLIENT) ? SP_PROT_SSL3_CLIENT :
                                                               SP_PROT_SSL3_SERVER;

        case MBEDTLS_SSL_MINOR_VERSION_1:
            return (conf->endpoint == MBEDTLS_SSL_IS_CLIENT) ? SP_PROT_TLS1_0_CLIENT :
                                                               SP_PROT_TLS1_0_SERVER;

        case MBEDTLS_SSL_MINOR_VERSION_2:
            return (conf->endpoint == MBEDTLS_SSL_IS_CLIENT) ? SP_PROT_TLS1_1_CLIENT :
                                                               SP_PROT_TLS1_1_SERVER;

        case MBEDTLS_SSL_MINOR_VERSION_3:
            return (conf->endpoint == MBEDTLS_SSL_IS_CLIENT) ? SP_PROT_TLS1_2_CLIENT :
                                                               SP_PROT_TLS1_2_SERVER;

        default:
        {
            FIXME("MBEDTLS schannel_get_protocol: unknown protocol %d\n", ssl->minor_ver);
            return 0;
        }
    }
}

static ALG_ID schannel_get_cipher_algid(int ciphersuite_id)
{
    const mbedtls_ssl_ciphersuite_t *cipher_suite = mbedtls_ssl_ciphersuite_from_id(ciphersuite_id);

    switch (cipher_suite->cipher)
    {
        case MBEDTLS_CIPHER_NONE:
        case MBEDTLS_CIPHER_NULL:
            return 0;

#ifdef MBEDTLS_ARC4_C
        /* ARC4 */
        case MBEDTLS_CIPHER_ARC4_128:
            return CALG_RC4;
#endif

#ifdef MBEDTLS_CHACHAPOLY_C
        /* ChaCha20-Poly1305 (256-bit key). wincrypt has no CALG_CHACHA20, so, like Camellia
         * below, it is reported as the closest ALG_ID: AES-256, a 256-bit modern AEAD cipher.
         * 0 would read as "no encryption" to callers. dwCipherStrength stays the real 256. */
        case MBEDTLS_CIPHER_CHACHA20_POLY1305:
            return CALG_AES_256;
#endif

#ifdef MBEDTLS_DES_C
        /* DES */
        case MBEDTLS_CIPHER_DES_ECB:
        case MBEDTLS_CIPHER_DES_CBC:
        case MBEDTLS_CIPHER_DES_EDE_ECB:
        case MBEDTLS_CIPHER_DES_EDE_CBC:
            return CALG_DES;

        case MBEDTLS_CIPHER_DES_EDE3_ECB:
        case MBEDTLS_CIPHER_DES_EDE3_CBC:
            return CALG_3DES;
#endif

#ifdef MBEDTLS_BLOWFISH_C
        /* BLOWFISH */
        case MBEDTLS_CIPHER_BLOWFISH_ECB:
        case MBEDTLS_CIPHER_BLOWFISH_CBC:
        case MBEDTLS_CIPHER_BLOWFISH_CFB64:
        case MBEDTLS_CIPHER_BLOWFISH_CTR:
            return CALG_RC4;  // (as schannel does not support it fake it as RC4, which has a
                              //  similar profile of low footprint and medium-high security) CALG_BLOWFISH;
#endif

#ifdef MBEDTLS_CAMELLIA_C
        /* CAMELLIA */
        case MBEDTLS_CIPHER_CAMELLIA_128_ECB:
        case MBEDTLS_CIPHER_CAMELLIA_192_ECB:
        case MBEDTLS_CIPHER_CAMELLIA_256_ECB:
        case MBEDTLS_CIPHER_CAMELLIA_128_CBC:
        case MBEDTLS_CIPHER_CAMELLIA_192_CBC:
        case MBEDTLS_CIPHER_CAMELLIA_256_CBC:
        case MBEDTLS_CIPHER_CAMELLIA_128_CFB128:
        case MBEDTLS_CIPHER_CAMELLIA_192_CFB128:
        case MBEDTLS_CIPHER_CAMELLIA_256_CFB128:
        case MBEDTLS_CIPHER_CAMELLIA_128_CTR:
        case MBEDTLS_CIPHER_CAMELLIA_192_CTR:
        case MBEDTLS_CIPHER_CAMELLIA_256_CTR:
        case MBEDTLS_CIPHER_CAMELLIA_128_GCM:
        case MBEDTLS_CIPHER_CAMELLIA_192_GCM:
        case MBEDTLS_CIPHER_CAMELLIA_256_GCM:
            return CALG_AES_256;  // (as schannel does not support it fake it as AES, which has a
                                  //  similar profile, offering modern high security) CALG_CAMELLIA;
#endif

#ifdef MBEDTLS_AES_C
        /* AES 128 */
        case MBEDTLS_CIPHER_AES_128_ECB:
        case MBEDTLS_CIPHER_AES_128_CBC:
        case MBEDTLS_CIPHER_AES_128_CFB128:
        case MBEDTLS_CIPHER_AES_128_CTR:
        case MBEDTLS_CIPHER_AES_128_GCM:
    #ifdef MBEDTLS_CCM_C
        case MBEDTLS_CIPHER_AES_128_CCM:
    #endif
            return CALG_AES_128;

        case MBEDTLS_CIPHER_AES_192_ECB:
        case MBEDTLS_CIPHER_AES_192_CBC:
        case MBEDTLS_CIPHER_AES_192_CFB128:
        case MBEDTLS_CIPHER_AES_192_CTR:
        case MBEDTLS_CIPHER_AES_192_GCM:
    #ifdef MBEDTLS_CCM_C
        case MBEDTLS_CIPHER_AES_192_CCM:
    #endif
            return CALG_AES_192;

        case MBEDTLS_CIPHER_AES_256_ECB:
        case MBEDTLS_CIPHER_AES_256_CBC:
        case MBEDTLS_CIPHER_AES_256_CFB128:
        case MBEDTLS_CIPHER_AES_256_CTR:
        case MBEDTLS_CIPHER_AES_256_GCM:
    #ifdef MBEDTLS_CCM_C
        case MBEDTLS_CIPHER_AES_256_CCM:
    #endif
            return CALG_AES_256;
#endif

        /* nothing to show? fall through */
        default:
        {
            FIXME("MBEDTLS schannel_get_cipher_algid: unknown algorithm %d\n", ciphersuite_id);
            return 0;
        }
    }
}

static ALG_ID schannel_get_mac_algid(int ciphersuite_id)
{
    const mbedtls_ssl_ciphersuite_t *cipher_suite = mbedtls_ssl_ciphersuite_from_id(ciphersuite_id);

    switch (cipher_suite->mac)
    {
        case MBEDTLS_MD_NONE:      return 0;
        case MBEDTLS_MD_MD2:       return CALG_MD2;
        case MBEDTLS_MD_MD4:       return CALG_MD4;
        case MBEDTLS_MD_MD5:       return CALG_MD5;
        case MBEDTLS_MD_SHA1:      return CALG_SHA1;
        case MBEDTLS_MD_SHA224:    return CALG_SHA;
        case MBEDTLS_MD_SHA256:    return CALG_SHA_256;
        case MBEDTLS_MD_SHA384:    return CALG_SHA_384;
        case MBEDTLS_MD_SHA512:    return CALG_SHA_512;
        case MBEDTLS_MD_RIPEMD160: return (ALG_CLASS_HASH | ALG_TYPE_ANY | ALG_SID_RIPEMD160); /* there's no CALG_RIPEMD or CALG_RIPEMD160 defined in <wincrypt.h> yet */

        default:
        {
            FIXME("MBEDTLS schannel_get_mac_algid: unknown algorithm %d\n", cipher_suite->mac);
            return 0;
        }
    }
}

static ALG_ID schannel_get_kx_algid(int ciphersuite_id)
{
    const mbedtls_ssl_ciphersuite_t *cipher_suite = mbedtls_ssl_ciphersuite_from_id(ciphersuite_id);

    switch (cipher_suite->key_exchange)
    {
        case MBEDTLS_KEY_EXCHANGE_NONE:
        case MBEDTLS_KEY_EXCHANGE_PSK: /* the original implementation does not support    */
            return 0;                  /* any PSK, and does not define any `CALG_PSK` :)  */

        case MBEDTLS_KEY_EXCHANGE_RSA:
        case MBEDTLS_KEY_EXCHANGE_RSA_PSK:
            return CALG_RSA_KEYX;

        case MBEDTLS_KEY_EXCHANGE_DHE_RSA:
        case MBEDTLS_KEY_EXCHANGE_DHE_PSK:
            return CALG_DH_EPHEM;

        case MBEDTLS_KEY_EXCHANGE_ECDH_RSA:
        case MBEDTLS_KEY_EXCHANGE_ECDH_ECDSA:
            return CALG_ECDH;

        case MBEDTLS_KEY_EXCHANGE_ECDHE_RSA:
        case MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA:
        case MBEDTLS_KEY_EXCHANGE_ECDHE_PSK:
            return CALG_ECDH_EPHEM;

        default:
        {
            FIXME("MBEDTLS schannel_get_kx_algid: unknown algorithm %d\n", cipher_suite->key_exchange);
            return 0;
        }
    }
}

/* Whether the handshake of the session is over: the connection and record parameters exist from then on */
BOOL schan_imp_handshake_done(schan_imp_session session)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;

    return s->ssl.state == MBEDTLS_SSL_HANDSHAKE_OVER;
}

unsigned int schan_imp_get_session_cipher_block_size(schan_imp_session session)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;

    unsigned int cipher_block_size = mbedtls_cipher_get_block_size(&s->ssl.transform->cipher_ctx_enc);

    TRACE("MBEDTLS schan_imp_get_session_cipher_block_size %p returning %u.\n", session, cipher_block_size);

    return cipher_block_size;
}

unsigned int schan_imp_get_max_message_size(schan_imp_session session)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;

    unsigned int max_frag_len = mbedtls_ssl_get_max_frag_len(&s->ssl);

    TRACE("MBEDTLS schan_imp_get_max_message_size %p returning %u.\n", session, max_frag_len);

    return max_frag_len;
}

SECURITY_STATUS schan_imp_get_connection_info(schan_imp_session session,
                                              SecPkgContext_ConnectionInfo *info)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;

    int ciphersuite_id = mbedtls_ssl_get_ciphersuite_id(mbedtls_ssl_get_ciphersuite(&s->ssl));

    TRACE("MBEDTLS schan_imp_get_connection_info %p %p.\n", session, info);

    info->dwProtocol       = schannel_get_protocol(&s->ssl, &s->conf);
    info->aiCipher         = schannel_get_cipher_algid(ciphersuite_id);
    info->dwCipherStrength = schannel_get_cipher_key_size(ciphersuite_id);
    info->aiHash           = schannel_get_mac_algid(ciphersuite_id);
    info->dwHashStrength   = schannel_get_mac_key_size(ciphersuite_id);
    info->aiExch           = schannel_get_kx_algid(ciphersuite_id);
    info->dwExchStrength   = schannel_get_kx_key_size(s, ciphersuite_id);

    return SEC_E_OK;
}

static SECURITY_STATUS schan_add_peer_chain(const mbedtls_x509_crt *peer_cert, HCERTSTORE store,
                                            PCCERT_CONTEXT *ret)
{
    PCCERT_CONTEXT cert_context = NULL;
    const mbedtls_x509_crt *next_cert;

    if (!peer_cert)
        return SEC_E_INTERNAL_ERROR;

    for (next_cert = peer_cert; next_cert != NULL; next_cert = next_cert->next)
    {
        if (!CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING, next_cert->raw.p, next_cert->raw.len,
            CERT_STORE_ADD_REPLACE_EXISTING, (next_cert != peer_cert) ? NULL : &cert_context))
        {
            if (next_cert != peer_cert)
                CertFreeCertificateContext(cert_context);
            return GetLastError();
        }
    }

    *ret = cert_context;
    return SEC_E_OK;
}

SECURITY_STATUS schan_imp_get_session_peer_certificate(schan_imp_session session, HCERTSTORE store,
                                                       PCCERT_CONTEXT *ret)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;

    TRACE("MBEDTLS schan_imp_get_session_peer_certificate %p %p %p %p.\n", session, store, ret, ret != NULL ? *ret : NULL);

    return schan_add_peer_chain(mbedtls_ssl_get_peer_cert(&s->ssl), store, ret);
}

/* tls-unique (RFC 5929): the first Finished message of the handshake, which for a client that did not resume
 * a session is the one it sent. size is the room on input and the length on output. */
SECURITY_STATUS schan_imp_get_unique_binding(schan_imp_session session, BYTE *data, DWORD *size)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;

    TRACE("MBEDTLS schan_imp_get_unique_binding %p.\n", session);

    if (s->ssl.state != MBEDTLS_SSL_HANDSHAKE_OVER)
        return SEC_E_INVALID_HANDLE;
    if (!s->ssl.verify_data_len || s->ssl.verify_data_len > *size)
        return SEC_E_INTERNAL_ERROR;

    memcpy(data, s->ssl.own_verify_data, s->ssl.verify_data_len);
    *size = s->ssl.verify_data_len;
    return SEC_E_OK;
}

SECURITY_STATUS schan_imp_send(schan_imp_session session, const void *buffer,
                               SIZE_T *length)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;
    int ret;

    /* Fail-closed: a client context whose server certificate (or protocol version) was never validated
       must not be advanced to a completed handshake through the data path; mbedtls_ssl_write would otherwise
       finish the handshake without re-entering schan_validate_server_chain */
    if (s->conf.endpoint == MBEDTLS_SSL_IS_CLIENT &&
        (!s->version_checked || (!s->manual_validation && !s->cert_checked)))
        return SEC_E_CONTEXT_EXPIRED;

    ret = mbedtls_ssl_write(&s->ssl, (unsigned char *)buffer, *length);

    TRACE("MBEDTLS schan_imp_send: (%p, %p, %p/%lu)\n", s, buffer, length, *length);

    if (ret >= 0)
    {
        TRACE("MBEDTLS schan_imp_send: ret=%i.\n", ret);

        *length = ret;
    }
    else if (ROS_SCHAN_IS_BLOCKING(ret))
    {
        *length = ROS_SCHAN_IS_BLOCKING_RETRIEVE(ret);

        if (!*length)
        {
            TRACE("MBEDTLS schan_imp_send: ret=MBEDTLS_ERR_NET_WANT_WRITE -> SEC_I_CONTINUE_NEEDED; len=%lu", *length);
            return SEC_I_CONTINUE_NEEDED;
        }
        else
        {
            TRACE("MBEDTLS schan_imp_send: ret=MBEDTLS_ERR_NET_WANT_WRITE -> SEC_E_OK; len=%lu", *length);
            return SEC_E_OK;
        }
    }
    else
    {
        ERR("MBEDTLS schan_imp_send: mbedtls_ssl_write failed with -%x\n", -ret);
        return SEC_E_INTERNAL_ERROR;
    }

    return SEC_E_OK;
}

SECURITY_STATUS schan_imp_recv(schan_imp_session session, void *buffer,
                               SIZE_T *length)
{
    PMBEDTLS_SESSION s = (PMBEDTLS_SESSION)session;
    int ret;

    /* Fail-closed: a client context whose server certificate (or protocol version) was never validated
       must not be advanced to a completed handshake through the data path; mbedtls_ssl_read would otherwise
       finish the handshake without re-entering schan_validate_server_chain */
    if (s->conf.endpoint == MBEDTLS_SSL_IS_CLIENT &&
        (!s->version_checked || (!s->manual_validation && !s->cert_checked)))
        return SEC_E_CONTEXT_EXPIRED;

    TRACE("MBEDTLS schan_imp_recv: (%p, %p, %p/%lu)\n", s, buffer, length, *length);

    ret = mbedtls_ssl_read(&s->ssl, (unsigned char *)buffer, *length);

    TRACE("MBEDTLS schan_imp_recv: (%p, %p, %p/%lu) ret= %#x\n", s, buffer, length, *length, ret);

    if (ret >= 0)
    {
        TRACE("MBEDTLS schan_imp_recv: ret == %i.\n", ret);

        *length = ret;
    }
    else if (ROS_SCHAN_IS_BLOCKING(ret))
    {
        *length = ROS_SCHAN_IS_BLOCKING_RETRIEVE(ret);

        if (!*length)
        {
            TRACE("MBEDTLS schan_imp_recv: ret=MBEDTLS_ERR_NET_WANT_WRITE -> SEC_I_CONTINUE_NEEDED; len=%lu", *length);
            return SEC_I_CONTINUE_NEEDED;
        }
        else
        {
            TRACE("MBEDTLS schan_imp_recv: ret=MBEDTLS_ERR_NET_WANT_WRITE -> SEC_E_OK; len=%lu", *length);
            return SEC_E_OK;
        }
    }
    else if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
    {
        *length = 0;
        TRACE("MBEDTLS schan_imp_recv: ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY -> SEC_E_OK\n");
        return SEC_E_OK;
    }
    else
    {
        ERR("MBEDTLS schan_imp_recv: mbedtls_ssl_read failed with -%x\n", -ret);
        return SEC_E_INTERNAL_ERROR;
    }

    return SEC_E_OK;
}

/* ApplyControlToken: SCHANNEL_SHUTDOWN (close_notify) or SCHANNEL_ALERT; level and description are the TLS values */
SECURITY_STATUS schan_imp_send_alert(schan_imp_session session, DWORD level, DWORD description)
{
    MBEDTLS_SESSION *s = (MBEDTLS_SESSION *)session;
    int ret;

    TRACE("MBEDTLS schan_imp_send_alert: %p level %u description %u\n", session, level, description);

    /* mbedtls_ssl_write_record appends the record to the unsent output (out_left). When an earlier call stopped
     * because the caller's output buffer was too small, that record is still queued, so building the alert again
     * would send it twice: only flush what is pending. */
    if (s->ssl.out_left != 0)
        ret = mbedtls_ssl_flush_output(&s->ssl);
    else
        ret = mbedtls_ssl_send_alert_message(&s->ssl, (unsigned char)level, (unsigned char)description);
    if (ret == 0)
        return SEC_E_OK;
    if (ROS_SCHAN_IS_BLOCKING(ret))
        return SEC_E_BUFFER_TOO_SMALL;

    ERR("MBEDTLS schan_imp_send_alert: mbedtls_ssl_send_alert_message failed with -%x\n", -ret);
    return SEC_E_INTERNAL_ERROR;
}

BOOL schan_imp_allocate_certificate_credentials(schan_credentials *c)
{
    TRACE("MBEDTLS schan_imp_allocate_certificate_credentials %p %p %d\n", c, c->credentials, c->credential_use);

    /* the certificate of the credential (c->client_cert) is used when a session is made */
    c->credentials = NULL;
    return TRUE;
}

void schan_imp_free_certificate_credentials(schan_credentials *c)
{
    TRACE("MBEDTLS schan_imp_free_certificate_credentials %p %p %d\n", c, c->credentials, c->credential_use);
    if (c->client_chain)
    {
        CertFreeCertificateChain(c->client_chain);
        c->client_chain = NULL;
    }
    if (c->client_cert)
    {
        CertFreeCertificateContext(c->client_cert);
        c->client_cert = NULL;
    }
}

BOOL schan_imp_init(void)
{
    TRACE("Schannel MBEDTLS schan_imp_init\n");
    return TRUE;
}

void schan_imp_deinit(void)
{
    WARN("Schannel MBEDTLS schan_imp_deinit\n");
}

#endif /* SONAME_LIBMBEDTLS && !HAVE_SECURITY_SECURITY_H && !SONAME_LIBGNUTLS */
