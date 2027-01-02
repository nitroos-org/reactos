/*
 * mbedTLS configuration for the update engine: only what RSA public-key verification and SHA-256 need.
 * Everything else (private key operations, random numbers, TLS, PKCS#1 padding helpers) is left out on purpose.
 */
#ifndef NU_MBEDTLS_CONFIG_H
#define NU_MBEDTLS_CONFIG_H
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_RSA_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_PLATFORM_C
#define MBEDTLS_PKCS1_V15
#define MBEDTLS_OID_C
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_MD_C
#include "mbedtls/check_config.h"
#endif
