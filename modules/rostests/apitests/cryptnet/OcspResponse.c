/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A certificate status from an OCSP response counts only when the signature of the response is verified
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The rules are those of RFC 6960, 3.2 and 4.2.2.2. Nothing here is measured on Windows.
 */

#include "testpki.h"

#define OID_OCSP_SIGNING "1.3.6.1.5.5.7.3.9"
#define OID_RSA_PSS      "1.2.840.113549.1.1.10"

#define GOOD    0
#define REVOKED 1
#define UNKNOWN 2

static const DER None = { NULL, 0 };
static TEST_KEY g_Issuer, g_Other, g_Responder, g_EcIssuer;
static const CERT_CONTEXT *g_IssuerCert, *g_EcIssuerCert;
static BOOL (WINAPI *pCertDllVerifyRevocation)(DWORD, DWORD, DWORD, void **, DWORD, CERT_REVOCATION_PARA *,
                                               CERT_REVOCATION_STATUS *);
static DWORD g_Serial;

static DER Sha1(DER Data)
{
    HCRYPTPROV Provider;
    HCRYPTHASH Hash;
    BYTE Value[20];
    DWORD Size = sizeof(Value);
    DER Out = { Value, sizeof(Value) };

    CryptAcquireContextW(&Provider, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT);
    CryptCreateHash(Provider, CALG_SHA1, 0, 0, &Hash);
    CryptHashData(Hash, Data.Data, Data.Size, 0);
    CryptGetHashParam(Hash, HP_HASHVAL, Value, &Size, 0);
    CryptDestroyHash(Hash);
    CryptReleaseContext(Provider, 0);
    /* Encoded here, while the value is on the stack */
    return Tlv(0x04, 1, Out);
}

/* The signed part: what the responder says about one certificate of an issuer */
static DER ResponseData(DWORD Number, const char *Issuer, const TEST_KEY *IssuerKey, int Status, int NextUpdate)
{
    DER CertId, State, Entry;

    CertId = Tlv(0x30, 4, Algorithm(szOID_OIWSEC_sha1), Sha1(Name(Issuer)), Sha1(IssuerKey->PublicKey), Serial(Number));
    State = Status == REVOKED ? Tlv(0xa1, 1, Time(-2 * DAY)) : Tlv(Status == GOOD ? 0x80 : 0x82, 0);
    Entry = Tlv(0x30, 4, CertId, State, Time(-3 * DAY), NextUpdate == NO_TIME ? None : Tlv(0xa0, 1, Time(NextUpdate)));
    return Tlv(0x30, 3, Tlv(0xa1, 1, Name("Responder")), Time(-3 * DAY), Tlv(0x30, 1, Entry));
}

static DER Response(DER Signed)
{
    static BYTE Successful[] = { 0x0a, 0x01, 0x00 };
    DER Status = { Successful, sizeof(Successful) };

    return Tlv(0x30, 2, Status, Tlv(0xa0, 1, Tlv(0x30, 2, Oid(szOID_PKIX_OCSP_BASIC_SIGNED_RESPONSE), Tlv(0x04, 1, Signed))));
}

static DER Encoded(const CERT_CONTEXT *Certificate)
{
    DER Out = { Certificate->pbCertEncoded, Certificate->cbCertEncoded };
    return Out;
}

static const CERT_CONTEXT *NewCertificate(const TEST_KEY *IssuerKey)
{
    TEST_EXTENSIONS Extensions = { "/ocsp" };

    return MakeCertificate(++g_Serial, "Checked", &g_Other, "Issuer", IssuerKey, -DAY, 30 * DAY, &Extensions);
}

/* 0, or the error of the check */
static DWORD Check(const CERT_CONTEXT *Certificate, const CERT_CONTEXT *Issuer, FILETIME *VerifyTime)
{
    CERT_REVOCATION_PARA Para = { sizeof(Para) };
    CERT_REVOCATION_STATUS Status = { sizeof(Status) };
    void *Contexts[1] = { (void *)Certificate };
    BOOL Ret;

    Para.pIssuerCert = Issuer;
    Para.pftTimeToUse = VerifyTime;
    SetLastError(0xdeadbeef);
    Ret = pCertDllVerifyRevocation(X509_ASN_ENCODING, CERT_CONTEXT_REVOCATION_TYPE, 1, Contexts, 0, &Para, &Status);
    ok(Ret == !Status.dwError, "Returned %d with the error %#lx\n", Ret, Status.dwError);
    return Ret ? 0 : Status.dwError;
}

/* The response is the only source of a status. Then it is taken away: a status that was accepted is remembered when
 * the response tells how long it is current, one that was not accepted is not. */
#define TestResponse(Certificate, Issuer, Signed, Expected, Kept) \
    TestResponse_(__LINE__, Certificate, Issuer, Signed, Expected, Kept)
static void TestResponse_(int Line, const CERT_CONTEXT *Certificate, const CERT_CONTEXT *Issuer, DER Signed,
                          DWORD Expected, BOOL Kept)
{
    DWORD Error;
    LONG Before;

    if (!Certificate)
        return;
    Serve("/ocsp", Response(Signed));
    Before = Requests("/ocsp");
    Error = Check(Certificate, Issuer, NULL);
    ok_(__FILE__, Line)(Error == Expected, "Got %#lx, expected %#lx\n", Error, Expected);
    ok_(__FILE__, Line)(Requests("/ocsp") > Before, "The responder was not asked\n");

    Serve("/ocsp", None);
    Before = Requests("/ocsp");
    Error = Check(Certificate, Issuer, NULL);
    if (Kept)
    {
        ok_(__FILE__, Line)(Error == Expected, "Got %#lx the second time, expected %#lx\n", Error, Expected);
        ok_(__FILE__, Line)(Requests("/ocsp") == Before, "The responder was asked again\n");
    }
    else
    {
        ok_(__FILE__, Line)(Error == CRYPT_E_NO_REVOCATION_CHECK, "Got %#lx the second time\n", Error);
        ok_(__FILE__, Line)(Requests("/ocsp") > Before, "The responder was not asked again\n");
    }
    CertFreeCertificateContext(Certificate);
}

static DER Altered(DER Signed)
{
    Signed.Data[Signed.Size - 20] ^= 1;
    return Signed;
}

static void TestAlgorithms(void)
{
    static const char *const Algorithms[] = { OID_SHA256RSA, OID_SHA384RSA, OID_SHA512RSA };
    const CERT_CONTEXT *Certificate;
    DER Data;
    int i;

    for (i = 0; i < ARRAYSIZE(Algorithms); i++)
    {
        trace("%s\n", Algorithms[i]);
        Certificate = NewCertificate(&g_Issuer);
        Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, DAY);
        TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, Algorithms[i], Data, None), 0, TRUE);

        Certificate = NewCertificate(&g_Issuer);
        Data = ResponseData(g_Serial, "Issuer", &g_Issuer, REVOKED, DAY);
        TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, Algorithms[i], Data, None), CRYPT_E_REVOKED, TRUE);

        Certificate = NewCertificate(&g_Issuer);
        Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, DAY);
        TestResponse(Certificate, g_IssuerCert, Altered(Sign(&g_Issuer, Algorithms[i], Data, None)),
                     CRYPT_E_NO_REVOCATION_CHECK, FALSE);

        Certificate = NewCertificate(&g_Issuer);
        Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, DAY);
        TestResponse(Certificate, g_IssuerCert, Sign(&g_Other, Algorithms[i], Data, None),
                     CRYPT_E_NO_REVOCATION_CHECK, FALSE);
    }

    trace("ECDSA\n");
    Certificate = NewCertificate(&g_EcIssuer);
    Data = ResponseData(g_Serial, "Issuer", &g_EcIssuer, GOOD, DAY);
    TestResponse(Certificate, g_EcIssuerCert, Sign(&g_EcIssuer, OID_SHA256ECDSA, Data, None), 0, TRUE);
    Certificate = NewCertificate(&g_EcIssuer);
    Data = ResponseData(g_Serial, "Issuer", &g_EcIssuer, REVOKED, DAY);
    TestResponse(Certificate, g_EcIssuerCert, Sign(&g_EcIssuer, OID_SHA256ECDSA, Data, None), CRYPT_E_REVOKED, TRUE);
    Certificate = NewCertificate(&g_EcIssuer);
    Data = ResponseData(g_Serial, "Issuer", &g_EcIssuer, GOOD, DAY);
    TestResponse(Certificate, g_EcIssuerCert, Altered(Sign(&g_EcIssuer, OID_SHA256ECDSA, Data, None)),
                 CRYPT_E_NO_REVOCATION_CHECK, FALSE);

    /* No answer, good or revoked: a hash that is not accepted, and two names of algorithms that are not known */
    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, DAY);
    TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, OID_SHA1RSA, Data, None), CRYPT_E_NO_REVOCATION_CHECK, FALSE);
    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, REVOKED, DAY);
    TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, OID_SHA1RSA, Data, None), CRYPT_E_NO_REVOCATION_CHECK, FALSE);
    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, DAY);
    TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, OID_MD5RSA, Data, None), CRYPT_E_NO_REVOCATION_CHECK, FALSE);
    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, DAY);
    TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, OID_RSA_PSS, Data, None), CRYPT_E_NO_REVOCATION_CHECK, FALSE);
    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, DAY);
    TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, "1.2.3.4", Data, None), CRYPT_E_NO_REVOCATION_CHECK, FALSE);
}

static void TestEntries(void)
{
    const CERT_CONTEXT *Certificate;
    FILETIME Past;
    ULARGE_INTEGER Value;
    DWORD Error;
    DER Data;

    /* Without an end it is current now and is not remembered */
    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, NO_TIME);
    TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, OID_SHA256RSA, Data, None), 0, FALSE);

    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, -HOUR);
    TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, OID_SHA256RSA, Data, None), CRYPT_E_NO_REVOCATION_CHECK, FALSE);

    /* Revoked stays revoked */
    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, REVOKED, -HOUR);
    TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, OID_SHA256RSA, Data, None), CRYPT_E_REVOKED, FALSE);

    /* The same when the certificate is verified for a time at which the response was current */
    GetSystemTimeAsFileTime(&Past);
    Value.LowPart = Past.dwLowDateTime;
    Value.HighPart = Past.dwHighDateTime;
    Value.QuadPart -= (ULONGLONG)2 * DAY * 10000000;
    Past.dwLowDateTime = Value.LowPart;
    Past.dwHighDateTime = Value.HighPart;
    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, -HOUR);
    Serve("/ocsp", Response(Sign(&g_Issuer, OID_SHA256RSA, Data, None)));
    Error = Check(Certificate, g_IssuerCert, &Past);
    ok(Error == CRYPT_E_NO_REVOCATION_CHECK, "Got %#lx\n", Error);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, DAY);
    Serve("/ocsp", Response(Sign(&g_Issuer, OID_SHA256RSA, Data, None)));
    Error = Check(Certificate, g_IssuerCert, &Past);
    ok(Error == 0, "Got %#lx\n", Error);
    CertFreeCertificateContext(Certificate);

    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, UNKNOWN, DAY);
    TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, OID_SHA256RSA, Data, None), CRYPT_E_NO_REVOCATION_CHECK, FALSE);

    /* About another certificate */
    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial + 1000, "Issuer", &g_Issuer, GOOD, DAY);
    TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, OID_SHA256RSA, Data, None), CRYPT_E_NO_REVOCATION_CHECK, FALSE);
}

/* The responder has a certificate of its own */
static void TestDelegated(void)
{
    static const struct
    {
        const char *Name;
        const char *Usage;
        const char *Issuer;
        const TEST_KEY *IssuerKey;
        int NotAfter;
        int Status;
        DWORD Expected;
        const char *Algorithm;      /* of the signature of the responder certificate */
    } Cases[] =
    {
        { "good",              OID_OCSP_SIGNING,          "Issuer",  &g_Issuer, DAY,   GOOD,    0 },
        { "revoked",           OID_OCSP_SIGNING,          "Issuer",  &g_Issuer, DAY,   REVOKED, CRYPT_E_REVOKED },
        { "no usage",          NULL,                      "Issuer",  &g_Issuer, DAY,   GOOD,    CRYPT_E_NO_REVOCATION_CHECK },
        { "other usage",       szOID_PKIX_KP_SERVER_AUTH, "Issuer",  &g_Issuer, DAY,   GOOD,    CRYPT_E_NO_REVOCATION_CHECK },
        { "other issuer key",  OID_OCSP_SIGNING,          "Issuer",  &g_Other,  DAY,   GOOD,    CRYPT_E_NO_REVOCATION_CHECK },
        { "other issuer name", OID_OCSP_SIGNING,          "Another", &g_Issuer, DAY,   GOOD,    CRYPT_E_NO_REVOCATION_CHECK },
        { "past its time",     OID_OCSP_SIGNING,          "Issuer",  &g_Issuer, -HOUR, GOOD,    CRYPT_E_NO_REVOCATION_CHECK },
        { "signed with SHA-1", OID_OCSP_SIGNING,          "Issuer",  &g_Issuer, DAY,   GOOD,    0, OID_SHA1RSA },
        { "signed with MD5",   OID_OCSP_SIGNING,          "Issuer",  &g_Issuer, DAY,   GOOD,    CRYPT_E_NO_REVOCATION_CHECK, OID_MD5RSA },
    };
    const CERT_CONTEXT *Certificate, *Responder;
    TEST_EXTENSIONS Extensions = { NULL };
    DER Data, Signed;
    int i;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        trace("responder: %s\n", Cases[i].Name);
        Extensions.Usage = Cases[i].Usage;
        Extensions.Algorithm = Cases[i].Algorithm;
        Responder = MakeCertificate(++g_Serial, "Responder", &g_Responder, Cases[i].Issuer, Cases[i].IssuerKey, -DAY,
                                    Cases[i].NotAfter, &Extensions);
        if (!Responder)
            continue;
        Certificate = NewCertificate(&g_Issuer);
        Data = ResponseData(g_Serial, "Issuer", &g_Issuer, Cases[i].Status, DAY);
        Signed = Sign(&g_Responder, OID_SHA256RSA, Data, Tlv(0xa0, 1, Tlv(0x30, 1, Encoded(Responder))));
        TestResponse(Certificate, g_IssuerCert, Signed, Cases[i].Expected, Cases[i].Expected != CRYPT_E_NO_REVOCATION_CHECK);
        CertFreeCertificateContext(Responder);
    }

    /* The certificate is good, the response itself is signed with SHA-1 */
    Extensions.Usage = OID_OCSP_SIGNING;
    Extensions.Algorithm = NULL;
    Responder = MakeCertificate(++g_Serial, "Responder", &g_Responder, "Issuer", &g_Issuer, -DAY, DAY, &Extensions);
    if (!Responder)
        return;
    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, DAY);
    Signed = Sign(&g_Responder, OID_SHA1RSA, Data, Tlv(0xa0, 1, Tlv(0x30, 1, Encoded(Responder))));
    TestResponse(Certificate, g_IssuerCert, Signed, CRYPT_E_NO_REVOCATION_CHECK, FALSE);
    CertFreeCertificateContext(Responder);

    /* With the certificate of the issuer in front, and with a signature by a key that is in no certificate */
    Extensions.Usage = OID_OCSP_SIGNING;
    Extensions.Algorithm = NULL;
    Responder = MakeCertificate(++g_Serial, "Responder", &g_Responder, "Issuer", &g_Issuer, -DAY, DAY, &Extensions);
    if (!Responder)
        return;
    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, DAY);
    Signed = Sign(&g_Responder, OID_SHA256RSA, Data, Tlv(0xa0, 1, Tlv(0x30, 2, Encoded(g_IssuerCert), Encoded(Responder))));
    TestResponse(Certificate, g_IssuerCert, Signed, 0, TRUE);
    Certificate = NewCertificate(&g_Issuer);
    Data = ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, DAY);
    Signed = Sign(&g_Other, OID_SHA256RSA, Data, Tlv(0xa0, 1, Tlv(0x30, 1, Encoded(Responder))));
    TestResponse(Certificate, g_IssuerCert, Signed, CRYPT_E_NO_REVOCATION_CHECK, FALSE);
    CertFreeCertificateContext(Responder);
}

/* The response is about the issuer that the caller gives and is signed by it. It tells good only of a certificate that this
 * issuer has issued; revoked stays revoked. */
static void TestOtherIssuers(void)
{
    static const struct
    {
        const char *Name, *Issuer;
        const TEST_KEY *IssuerKey;
        int Status;
        DWORD Expected;
    } Cases[] =
    {
        { "right issuer",                 "Issuer",       &g_Issuer, GOOD,    0 },
        { "right issuer, revoked",        "Issuer",       &g_Issuer, REVOKED, CRYPT_E_REVOKED },
        { "other issuer",                 "Intermediate", &g_Other,  GOOD,    CRYPT_E_NO_REVOCATION_CHECK },
        { "other issuer, revoked",        "Intermediate", &g_Other,  REVOKED, CRYPT_E_REVOKED },
        { "same name, other key",         "Issuer",       &g_Other,  GOOD,    CRYPT_E_NO_REVOCATION_CHECK },
        { "same name, other key, revoked", "Issuer",      &g_Other,  REVOKED, CRYPT_E_REVOKED },
        { "other name, same key",         "Intermediate", &g_Issuer, GOOD,    CRYPT_E_NO_REVOCATION_CHECK },
    };
    TEST_EXTENSIONS Extensions = { "/ocsp" }, CaExtensions = { NULL };
    const CERT_CONTEXT *Certificate, *Intermediate;
    CERT_REVOCATION_STATUS Status = { sizeof(Status) };
    CERT_REVOCATION_PARA Para = { sizeof(Para) };
    void *Contexts[2];
    DER Data;
    BOOL Ret;
    int i;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        trace("issuer: %s\n", Cases[i].Name);
        Certificate = MakeCertificate(++g_Serial, "Checked", &g_Responder, Cases[i].Issuer, Cases[i].IssuerKey, -DAY,
                                      30 * DAY, &Extensions);
        Data = ResponseData(g_Serial, "Issuer", &g_Issuer, Cases[i].Status, DAY);
        TestResponse(Certificate, g_IssuerCert, Sign(&g_Issuer, OID_SHA256RSA, Data, None), Cases[i].Expected,
                     Cases[i].Expected != CRYPT_E_NO_REVOCATION_CHECK);
    }

    /* A chain in one call: the issuer is the one of the last certificate */
    CaExtensions.Ca = TRUE;
    CaExtensions.KeyUsage = CERT_KEY_CERT_SIGN_KEY_USAGE | CERT_CRL_SIGN_KEY_USAGE;
    Intermediate = MakeCertificate(++g_Serial, "Intermediate", &g_Other, "Issuer", &g_Issuer, -DAY, 30 * DAY, &CaExtensions);
    Certificate = MakeCertificate(++g_Serial, "Checked", &g_Responder, "Intermediate", &g_Other, -DAY, 30 * DAY, &Extensions);
    if (Certificate && Intermediate)
    {
        Serve("/ocsp", Response(Sign(&g_Issuer, OID_SHA256RSA, ResponseData(g_Serial, "Issuer", &g_Issuer, GOOD, DAY), None)));
        Contexts[0] = (void *)Certificate;
        Contexts[1] = (void *)Intermediate;
        Para.pIssuerCert = g_IssuerCert;
        Ret = pCertDllVerifyRevocation(X509_ASN_ENCODING, CERT_CONTEXT_REVOCATION_TYPE, 2, Contexts,
                                       CERT_VERIFY_REV_CHAIN_FLAG, &Para, &Status);
        ok(!Ret && Status.dwError == CRYPT_E_NO_REVOCATION_CHECK && Status.dwIndex == 0,
           "Returned %d, error %#lx, index %lu\n", Ret, Status.dwError, Status.dwIndex);
        Serve("/ocsp", None);
    }
    CertFreeCertificateContext(Certificate);
    CertFreeCertificateContext(Intermediate);
}

/* What the chain of the certificate says */
static void TestChain(void)
{
    static const struct
    {
        int Status;
        const TEST_KEY *Signer;
        DWORD Bits;
        DWORD Expected;
    } Cases[] =
    {
        { GOOD,    &g_Issuer, CERT_TRUST_IS_REVOKED | CERT_TRUST_IS_OFFLINE_REVOCATION | CERT_TRUST_REVOCATION_STATUS_UNKNOWN, 0 },
        { REVOKED, &g_Issuer, CERT_TRUST_IS_REVOKED | CERT_TRUST_IS_OFFLINE_REVOCATION | CERT_TRUST_REVOCATION_STATUS_UNKNOWN,
          CERT_TRUST_IS_REVOKED },
        /* Whether this is offline as well is not measured on Windows */
        { GOOD,    &g_Other,  CERT_TRUST_IS_REVOKED | CERT_TRUST_REVOCATION_STATUS_UNKNOWN, CERT_TRUST_REVOCATION_STATUS_UNKNOWN },
    };
    CERT_CHAIN_PARA Para = { sizeof(Para) };
    const CERT_CHAIN_CONTEXT *Chain;
    const CERT_CONTEXT *Certificate;
    HCERTSTORE Store;
    DWORD Status;
    DER Data;
    int i;

    Store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
    CertAddCertificateContextToStore(Store, g_IssuerCert, CERT_STORE_ADD_ALWAYS, NULL);
    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        Certificate = NewCertificate(&g_Issuer);
        Data = ResponseData(g_Serial, "Issuer", &g_Issuer, Cases[i].Status, DAY);
        Serve("/ocsp", Response(Sign(Cases[i].Signer, OID_SHA256RSA, Data, None)));
        if (CertGetCertificateChain(NULL, Certificate, NULL, Store, &Para, CERT_CHAIN_REVOCATION_CHECK_END_CERT, NULL, &Chain))
        {
            ok(Chain->rgpChain[0]->cElement == 2, "%d: %lu elements\n", i, Chain->rgpChain[0]->cElement);
            Status = Chain->rgpChain[0]->rgpElement[0]->TrustStatus.dwErrorStatus;
            ok((Status & Cases[i].Bits) == Cases[i].Expected, "%d: got %#lx, expected %#lx\n", i, Status, Cases[i].Expected);
            CertFreeCertificateChain(Chain);
        }
        else
            ok(0, "%d: no chain, error %#lx\n", i, GetLastError());
        CertFreeCertificateContext(Certificate);
    }
    CertCloseStore(Store, 0);
}

START_TEST(OcspResponse)
{
    TEST_EXTENSIONS Extensions = { NULL };

    Extensions.Ca = TRUE;
    Extensions.KeyUsage = CERT_KEY_CERT_SIGN_KEY_USAGE | CERT_CRL_SIGN_KEY_USAGE;
    pCertDllVerifyRevocation = (void *)GetProcAddress(LoadLibraryW(L"cryptnet.dll"), "CertDllVerifyRevocation");
    /* A status is remembered by certificate and issuer, also from an earlier run. The keys are new for each run. */
    if (!pCertDllVerifyRevocation || !PkiStart() || !MakeRsaKey(&g_Issuer) || !MakeRsaKey(&g_Other)
        || !MakeRsaKey(&g_Responder) || !MakeEcKey(&g_EcIssuer))
    {
        ok(0, "The test could not start, error %#lx\n", GetLastError());
        return;
    }
    g_IssuerCert = MakeCertificate(1, "Issuer", &g_Issuer, "Issuer", &g_Issuer, -30 * DAY, 300 * DAY, &Extensions);
    g_EcIssuerCert = MakeCertificate(1, "Issuer", &g_EcIssuer, "Issuer", &g_EcIssuer, -30 * DAY, 300 * DAY, &Extensions);
    g_Serial = 100;
    if (g_IssuerCert && g_EcIssuerCert)
    {
        TestAlgorithms();
        TestEntries();
        TestDelegated();
        TestOtherIssuers();
        TestChain();
    }
    CertFreeCertificateContext(g_IssuerCert);
    CertFreeCertificateContext(g_EcIssuerCert);
    FreeKey(&g_Issuer);
    FreeKey(&g_Other);
    FreeKey(&g_Responder);
    FreeKey(&g_EcIssuer);
    PkiStop();
}
