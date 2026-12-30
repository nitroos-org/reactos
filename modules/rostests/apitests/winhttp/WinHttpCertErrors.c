/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test that each error of a certificate chain is forgiven only by the flag that names it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * This tests the function WinHTTP judges a chain with, compiled into the test, on error bits and on the
 * chains of certificates made here. There is no TLS server in the test. The keys and certificates live
 * in memory only.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>
#include <winhttp.h>

#include "certerrors.h"

#define F_DATE  SECURITY_FLAG_IGNORE_CERT_DATE_INVALID
#define F_CA    SECURITY_FLAG_IGNORE_UNKNOWN_CA
#define F_USAGE SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE
#define F_CN    SECURITY_FLAG_IGNORE_CERT_CN_INVALID
#define F_ALL   (F_DATE | F_CA | F_USAGE | F_CN)

static void test_bits(void)
{
    static const struct
    {
        DWORD bit, flag, error;
    } bits[] =
    {
        { CERT_TRUST_IS_NOT_TIME_VALID, F_DATE, ERROR_WINHTTP_SECURE_CERT_DATE_INVALID },
        { CERT_TRUST_IS_UNTRUSTED_ROOT, F_CA, ERROR_WINHTTP_SECURE_INVALID_CA },
        { CERT_TRUST_IS_PARTIAL_CHAIN, F_CA, ERROR_WINHTTP_SECURE_INVALID_CA },
        { CERT_TRUST_IS_NOT_VALID_FOR_USAGE, F_USAGE, ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE },
        { CERT_TRUST_IS_REVOKED, 0, ERROR_WINHTTP_SECURE_CERT_REVOKED },
        { CERT_TRUST_IS_OFFLINE_REVOCATION, 0, ERROR_WINHTTP_SECURE_CERT_REV_FAILED },
        { CERT_TRUST_REVOCATION_STATUS_UNKNOWN, 0, ERROR_WINHTTP_SECURE_CERT_REV_FAILED },
        { CERT_TRUST_IS_NOT_SIGNATURE_VALID, 0, ERROR_WINHTTP_SECURE_INVALID_CERT },
        { CERT_TRUST_IS_CYCLIC, 0, ERROR_WINHTTP_SECURE_INVALID_CERT },
    };
    static const DWORD flags[] = { 0, F_DATE, F_CA, F_USAGE, F_CN, F_DATE | F_CA, F_ALL };
    DWORD error, expect;
    unsigned int i, j, k;

    ok(winhttp_chain_error(0, 0) == ERROR_SUCCESS, "no error bit failed\n");

    for (i = 0; i < ARRAYSIZE(bits); i++)
    {
        for (j = 0; j < ARRAYSIZE(flags); j++)
        {
            expect = (flags[j] & bits[i].flag) ? ERROR_SUCCESS : bits[i].error;
            error = winhttp_chain_error(bits[i].bit, flags[j]);
            ok(error == expect, "bit %#lx, flags %#lx: got %lu\n", bits[i].bit, flags[j], error);

            /* a second error is not hidden by the first one */
            for (k = 0; k < ARRAYSIZE(bits); k++)
            {
                BOOL forgiven = (flags[j] & bits[i].flag) && (flags[j] & bits[k].flag);

                error = winhttp_chain_error(bits[i].bit | bits[k].bit, flags[j]);
                ok((error == ERROR_SUCCESS) == forgiven, "bits %#lx and %#lx, flags %#lx: got %lu\n",
                   bits[i].bit, bits[k].bit, flags[j], error);
            }
        }
    }
}

static DWORD chain_errors(const CERT_CONTEXT *cert)
{
    char usage_oid[] = szOID_PKIX_KP_SERVER_AUTH;
    char *usage[] = { usage_oid };
    CERT_CHAIN_PARA para = { sizeof(para) };
    const CERT_CHAIN_CONTEXT *chain;
    DWORD errors;
    BOOL ret;

    para.RequestedUsage.Usage.cUsageIdentifier = 1;
    para.RequestedUsage.Usage.rgpszUsageIdentifier = usage;
    ret = CertGetCertificateChain(NULL, cert, NULL, cert->hCertStore, &para, 0, NULL, &chain);
    ok(ret, "CertGetCertificateChain failed: %lu\n", GetLastError());
    if (!ret)
        return 0;
    errors = chain->TrustStatus.dwErrorStatus;
    CertFreeCertificateChain(chain);
    return errors;
}

/* A self-signed certificate that expired years ago, then the same one with a damaged signature */
static void test_chains(void)
{
    static const BYTE subject[] =
    {
        /* CN=localhost */
        0x30, 0x14, 0x31, 0x12, 0x30, 0x10, 0x06, 0x03, 0x55, 0x04, 0x03, 0x13, 0x09,
        'l', 'o', 'c', 'a', 'l', 'h', 'o', 's', 't'
    };
    CERT_NAME_BLOB name = { sizeof(subject), (BYTE *)subject };
    SYSTEMTIME start = { 2001, 1, 0, 1 }, end = { 2002, 1, 0, 1 };
    const CERT_CONTEXT *cert, *damaged;
    HCRYPTPROV provider;
    HCRYPTKEY key;
    DWORD errors;
    BYTE *copy;
    BOOL ret;

    ret = CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT);
    ok(ret, "CryptAcquireContext failed: %lu\n", GetLastError());
    if (!ret)
        return;
    ret = CryptGenKey(provider, AT_SIGNATURE, 0, &key);
    ok(ret, "CryptGenKey failed: %lu\n", GetLastError());
    cert = CertCreateSelfSignCertificate(provider, &name, CERT_CREATE_SELFSIGN_NO_KEY_INFO, NULL, NULL,
                                         &start, &end, NULL);
    ok(cert != NULL, "CertCreateSelfSignCertificate failed: %lu\n", GetLastError());
    if (!cert)
        goto done;

    errors = chain_errors(cert);
    ok(errors & CERT_TRUST_IS_NOT_TIME_VALID, "got %#lx\n", errors);
    ok(errors & (CERT_TRUST_IS_UNTRUSTED_ROOT | CERT_TRUST_IS_PARTIAL_CHAIN), "got %#lx\n", errors);
    ok(winhttp_chain_error(errors, 0) == ERROR_WINHTTP_SECURE_CERT_DATE_INVALID, "bits %#lx\n", errors);
    ok(winhttp_chain_error(errors, F_DATE) == ERROR_WINHTTP_SECURE_INVALID_CA, "bits %#lx\n", errors);
    ok(winhttp_chain_error(errors, F_CA) == ERROR_WINHTTP_SECURE_CERT_DATE_INVALID, "bits %#lx\n", errors);
    ok(winhttp_chain_error(errors, F_DATE | F_CA) == ERROR_SUCCESS, "bits %#lx\n", errors);

    copy = HeapAlloc(GetProcessHeap(), 0, cert->cbCertEncoded);
    memcpy(copy, cert->pbCertEncoded, cert->cbCertEncoded);
    copy[cert->cbCertEncoded - 1] ^= 1;
    damaged = CertCreateCertificateContext(X509_ASN_ENCODING, copy, cert->cbCertEncoded);
    ok(damaged != NULL, "CertCreateCertificateContext failed: %lu\n", GetLastError());
    if (damaged)
    {
        errors = chain_errors(damaged);
        ok(errors & CERT_TRUST_IS_NOT_SIGNATURE_VALID, "got %#lx\n", errors);
        ok(winhttp_chain_error(errors, F_DATE) != ERROR_SUCCESS, "bits %#lx\n", errors);
        ok(winhttp_chain_error(errors, F_ALL) == ERROR_WINHTTP_SECURE_INVALID_CERT, "bits %#lx\n", errors);
        CertFreeCertificateContext(damaged);
    }
    HeapFree(GetProcessHeap(), 0, copy);
    CertFreeCertificateContext(cert);

done:
    CryptDestroyKey(key);
    CryptReleaseContext(provider, 0);
}

START_TEST(WinHttpCertErrors)
{
    test_bits();
    test_chains();
}
