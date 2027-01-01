/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Certificates, OCSP responses and a web server for the cryptnet tests
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Everything is made for the run and stays in memory. No certificate goes into a store of the system, and the
 * server listens on 127.0.0.1 only.
 */

#pragma once

#include <apitest.h>

#include <winsock2.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <stdio.h>

typedef struct _DER
{
    BYTE *Data;
    DWORD Size;
} DER;

typedef struct _TEST_KEY
{
    HCRYPTPROV Provider;        /* RSA */
    HCRYPTKEY Key;
    BCRYPT_KEY_HANDLE EcKey;    /* or ECDSA P-256 */
    DER PublicKeyInfo;
    DER PublicKey;              /* the value of the bit string in it */
} TEST_KEY;

/* What a certificate has besides its names. NULL and 0 leave the extension out. */
typedef struct _TEST_EXTENSIONS
{
    const char *OcspPath;
    const char *CrlPath;
    const char *CrlPath2;
    const char *Usage;          /* OID of an extended key usage */
    int KeyUsage;               /* first byte of the key usage, or NO_BITS */
    BOOL Ca;
    const char *Algorithm;      /* OID of the signature algorithm, NULL: with SHA-256 */
} TEST_EXTENSIONS;

#define OID_SHA1RSA     "1.2.840.113549.1.1.5"
#define OID_SHA256RSA   "1.2.840.113549.1.1.11"
#define OID_SHA384RSA   "1.2.840.113549.1.1.12"
#define OID_SHA512RSA   "1.2.840.113549.1.1.13"
#define OID_MD5RSA      "1.2.840.113549.1.1.4"
#define OID_SHA256ECDSA "1.2.840.10045.4.3.2"

/* A key usage that is there and has no bits */
#define NO_BITS 0x100

/* Seconds relative to the start of the test */
#define HOUR    3600
#define DAY     (24 * HOUR)
#define NO_TIME 0x7fffffff

BOOL PkiStart(void);
void PkiStop(void);

DER Tlv(BYTE Tag, int Count, ...);
DER Oid(const char *Text);
DER Algorithm(const char *Text);
DER Name(const char *CommonName);
DER Time(int Seconds);
DER Serial(DWORD Number);

BOOL MakeRsaKey(TEST_KEY *Key);
BOOL MakeEcKey(TEST_KEY *Key);
void FreeKey(TEST_KEY *Key);

/* Tbs signed by Key, in the form of a certificate. Certificates, when it has a size, goes to the end. */
DER Sign(const TEST_KEY *Key, const char *AlgorithmOid, DER Tbs, DER Certificates);

const CERT_CONTEXT *MakeCertificate(DWORD Number, const char *Subject, const TEST_KEY *SubjectKey, const char *Issuer,
                                    const TEST_KEY *IssuerKey, int NotBefore, int NotAfter,
                                    const TEST_EXTENSIONS *Extensions);

/* The server answers each request for a path that begins with Path with Body; an empty one is answered with 404 */
void Serve(const char *Path, DER Body);
LONG Requests(const char *Path);
