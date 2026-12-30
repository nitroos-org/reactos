/*
 * PROJECT:     ReactOS WinHTTP
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The error of a certificate chain that has errors, under the flags of the caller
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/* Every error bit of the chain is judged on its own: a bit is forgiven only by the flag that names it,
 * and any bit left fails the certificate. Needs wincrypt.h and winhttp.h */
static inline DWORD winhttp_chain_error( DWORD errors, DWORD security_flags )
{
    if (security_flags & SECURITY_FLAG_IGNORE_CERT_DATE_INVALID)
        errors &= ~CERT_TRUST_IS_NOT_TIME_VALID;
    if (security_flags & SECURITY_FLAG_IGNORE_UNKNOWN_CA)
        errors &= ~(CERT_TRUST_IS_UNTRUSTED_ROOT | CERT_TRUST_IS_PARTIAL_CHAIN);
    if (security_flags & SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE)
        errors &= ~CERT_TRUST_IS_NOT_VALID_FOR_USAGE;

    if (!errors) return ERROR_SUCCESS;
    if (errors & CERT_TRUST_IS_NOT_TIME_VALID)
        return ERROR_WINHTTP_SECURE_CERT_DATE_INVALID;
    if (errors & (CERT_TRUST_IS_UNTRUSTED_ROOT | CERT_TRUST_IS_PARTIAL_CHAIN))
        return ERROR_WINHTTP_SECURE_INVALID_CA;
    if (errors & (CERT_TRUST_IS_OFFLINE_REVOCATION | CERT_TRUST_REVOCATION_STATUS_UNKNOWN))
        return ERROR_WINHTTP_SECURE_CERT_REV_FAILED;
    if (errors & CERT_TRUST_IS_REVOKED)
        return ERROR_WINHTTP_SECURE_CERT_REVOKED;
    if (errors & CERT_TRUST_IS_NOT_VALID_FOR_USAGE)
        return ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE;
    return ERROR_WINHTTP_SECURE_INVALID_CERT;
}
