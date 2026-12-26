/*
 * PROJECT:     NitroOS update engine (verification core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SHA-256, strict base64/PEM/DER, RSA-3072 PKCS#1 v1.5 signature verification (mbedtls, linked statically)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdlib.h>
#include <string.h>
#include "nu_core.h"
#include "mbedtls/sha256.h"
#include "mbedtls/rsa.h"
#include "mbedtls/bignum.h"

#define NU_KEY_BITS 3072
#define NU_KEY_BYTES (NU_KEY_BITS / 8)

typedef char nu_sha256_size_check[sizeof(mbedtls_sha256_context) <= sizeof(nu_sha256) ? 1 : -1];

void nu_sha256_init(nu_sha256 *c)
{
    mbedtls_sha256_init((mbedtls_sha256_context *)c);
    mbedtls_sha256_starts_ret((mbedtls_sha256_context *)c, 0);
}

void nu_sha256_update(nu_sha256 *c, const void *data, size_t n)
{
    mbedtls_sha256_update_ret((mbedtls_sha256_context *)c, data, n);
}

void nu_sha256_final(nu_sha256 *c, uint8_t out[32])
{
    mbedtls_sha256_finish_ret((mbedtls_sha256_context *)c, out);
    mbedtls_sha256_free((mbedtls_sha256_context *)c);
}

void nu_sha256_buf(const void *data, size_t n, uint8_t out[32])
{
    nu_sha256 c;
    nu_sha256_init(&c);
    nu_sha256_update(&c, data, n);
    nu_sha256_final(&c, out);
}

void nu_hex(const uint8_t *in, size_t n, char *out)
{
    static const char d[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++)
    {
        out[2 * i] = d[in[i] >> 4];
        out[2 * i + 1] = d[in[i] & 15];
    }
    out[2 * n] = 0;
}

int nu_unhex(const char *s, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n * 2; i++)
    {
        char c = s[i];
        uint8_t v;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else return 0;
        if (i & 1) out[i / 2] |= v; else out[i / 2] = v << 4;
    }
    return s[n * 2] == 0;
}

int nu_b64_decode(const char *s, size_t n, uint8_t *out, size_t cap, size_t *outlen)
{
    size_t o = 0;
    uint32_t acc = 0;
    int bits = 0, pad = 0;

    if (n == 0 || n % 4)
        return 0;
    for (size_t i = 0; i < n; i++)
    {
        char c = s[i];
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else if (c == '=' && i >= n - 2) { pad++; continue; }
        else return 0;
        if (pad)
            return 0;                                       /* data after padding */
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            if (o >= cap)
                return 0;
            out[o++] = (uint8_t)(acc >> bits);
            acc &= (1u << bits) - 1;
        }
    }
    if (acc)
        return 0;                                           /* non-canonical trailing bits */
    *outlen = o;
    return 1;
}

int nu_pem_to_der(const char *pem, size_t n, uint8_t **der, size_t *derlen)
{
    static const char hdr[] = "-----BEGIN PUBLIC KEY-----";
    static const char ftr[] = "-----END PUBLIC KEY-----";
    const char *p = pem, *end = pem + n;
    char *body;
    size_t bl = 0;
    uint8_t *out;

    *der = NULL;
    if (n < sizeof(hdr) || memcmp(p, hdr, sizeof(hdr) - 1))
        return 0;
    p += sizeof(hdr) - 1;
    body = malloc(n + 1);
    if (!body)
        return 0;
    for (; p < end; p++)
    {
        if (*p == '\n' || *p == '\r')
            continue;
        if (*p == '-')
            break;
        body[bl++] = *p;
    }
    if ((size_t)(end - p) < sizeof(ftr) - 1 || memcmp(p, ftr, sizeof(ftr) - 1))
    {
        free(body);
        return 0;
    }
    p += sizeof(ftr) - 1;
    while (p < end && (*p == '\n' || *p == '\r'))
        p++;
    if (p != end)
    {
        free(body);
        return 0;
    }
    out = malloc(bl / 4 * 3 + 3);
    if (!out || !nu_b64_decode(body, bl, out, bl / 4 * 3 + 3, derlen))
    {
        free(body);
        free(out);
        return 0;
    }
    free(body);
    *der = out;
    return 1;
}

/* ---- minimal strict DER reader ---- */
typedef struct der { const uint8_t *p, *end; } der;

static int der_read(der *d, uint8_t tag, der *content)
{
    size_t len;
    const uint8_t *p = d->p;
    if (p >= d->end || *p++ != tag || p >= d->end)
        return 0;
    if (*p < 0x80)
        len = *p++;
    else
    {
        int nb = *p++ & 0x7F;
        if (nb < 1 || nb > 3 || d->end - p < nb)
            return 0;
        len = 0;
        for (int i = 0; i < nb; i++)
            len = (len << 8) | *p++;
        if (len < 0x80 || (nb == 2 && len < 0x100) || (nb == 3 && len < 0x10000))
            return 0;                                       /* not the minimal length form */
    }
    if ((size_t)(d->end - p) < len)
        return 0;
    content->p = p;
    content->end = p + len;
    d->p = p + len;
    return 1;
}

struct nu_rsa_key { mbedtls_rsa_context rsa; };

int nu_rsa_key_load(const uint8_t *buf, size_t len, nu_rsa_key **key)
{
    static const uint8_t rsa_oid[] = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01 };
    der top = { buf, buf + len }, spki, alg, oid, bits, seq, n, e;
    nu_rsa_key *k;
    const uint8_t *np, *ep;
    size_t nl, el;

    *key = NULL;
    if (!der_read(&top, 0x30, &spki) || top.p != top.end)
        return NU_E_BAD_JSON;
    if (!der_read(&spki, 0x30, &alg) || !der_read(&alg, 0x06, &oid))
        return NU_E_BAD_JSON;
    if ((size_t)(oid.end - oid.p) != sizeof(rsa_oid) || memcmp(oid.p, rsa_oid, sizeof(rsa_oid)))
        return NU_E_ROOT_KEYSIZE;                           /* not an RSA key */
    {
        der nul;
        if (!der_read(&alg, 0x05, &nul) || nul.p != nul.end || alg.p != alg.end)
            return NU_E_BAD_JSON;
    }
    if (!der_read(&spki, 0x03, &bits) || spki.p != spki.end || bits.p >= bits.end || *bits.p != 0)
        return NU_E_BAD_JSON;
    bits.p++;
    if (!der_read(&bits, 0x30, &seq) || bits.p != bits.end)
        return NU_E_BAD_JSON;
    if (!der_read(&seq, 0x02, &n) || !der_read(&seq, 0x02, &e) || seq.p != seq.end)
        return NU_E_BAD_JSON;
    np = n.p; nl = (size_t)(n.end - n.p);
    ep = e.p; el = (size_t)(e.end - e.p);
    if (!nl || !el || (np[0] & 0x80) || (ep[0] & 0x80))
        return NU_E_BAD_JSON;                               /* negative */
    if (nl > 1 && np[0] == 0 && !(np[1] & 0x80))
        return NU_E_BAD_JSON;                               /* not minimal */
    if (np[0] == 0) { np++; nl--; }
    if (el > 1 && ep[0] == 0)
        return NU_E_BAD_JSON;
    if (nl != NU_KEY_BYTES || !(np[0] & 0x80))
        return NU_E_ROOT_KEYSIZE;                           /* exactly 3072 bits */
    if (el != 3 || ep[0] != 0x01 || ep[1] != 0x00 || ep[2] != 0x01)
        return NU_E_ROOT_KEYSIZE;                           /* e = 65537 only */
    if (!(np[nl - 1] & 1))
        return NU_E_BAD_JSON;                               /* an even modulus is not an RSA modulus */

    k = calloc(1, sizeof(*k));
    if (!k)
        return NU_E_NOMEM;
    mbedtls_rsa_init(&k->rsa, MBEDTLS_RSA_PKCS_V15, 0);
    if (mbedtls_rsa_import_raw(&k->rsa, np, nl, NULL, 0, NULL, 0, NULL, 0, ep, el) ||
        mbedtls_rsa_complete(&k->rsa) || mbedtls_rsa_check_pubkey(&k->rsa))
    {
        nu_rsa_key_free(k);
        return NU_E_BAD_JSON;
    }
    *key = k;
    return NU_OK;
}

void nu_rsa_key_free(nu_rsa_key *k)
{
    if (!k)
        return;
    mbedtls_rsa_free(&k->rsa);
    free(k);
}

int nu_rsa_verify_sha256(const nu_rsa_key *key, const uint8_t digest[32], const uint8_t *sig, size_t siglen)
{
    /* DigestInfo for SHA-256, RFC 8017 section 9.2 note 1 */
    static const uint8_t prefix[19] = { 0x30, 0x31, 0x30, 0x0D, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01,
                                        0x05, 0x00, 0x04, 0x20 };
    uint8_t em[NU_KEY_BYTES], want[NU_KEY_BYTES];
    size_t tlen = sizeof(prefix) + 32;
    uint8_t diff = 0;

    if (siglen != NU_KEY_BYTES)
        return 0;
    if (mbedtls_rsa_public((mbedtls_rsa_context *)&key->rsa, sig, em))   /* fails when sig >= n */
        return 0;
    /* EM = 00 01 FF..FF 00 T, rebuilt and compared whole: any other padding is rejected */
    memset(want, 0xFF, sizeof(want));
    want[0] = 0x00;
    want[1] = 0x01;
    want[sizeof(want) - tlen - 1] = 0x00;
    memcpy(want + sizeof(want) - tlen, prefix, sizeof(prefix));
    memcpy(want + sizeof(want) - 32, digest, 32);
    for (size_t i = 0; i < sizeof(em); i++)
        diff |= em[i] ^ want[i];
    return diff == 0;
}
