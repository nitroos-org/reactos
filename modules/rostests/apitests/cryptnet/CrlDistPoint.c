/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A CRL from a distribution point counts only when the issuer of the certificate has signed it
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The rules are those of RFC 5280, 6.3.3. Nothing here is measured on Windows.
 */

#include "testpki.h"

static const DER None = { NULL, 0 };
static TEST_KEY g_Issuer, g_Other, g_EcIssuer;
static const CERT_CONTEXT *g_IssuerCert, *g_EcIssuerCert, *g_NoCrlCert, *g_PlainCert, *g_NoBitsCert;
static BOOL (WINAPI *pCertDllVerifyRevocation)(DWORD, DWORD, DWORD, void **, DWORD, CERT_REVOCATION_PARA *,
                                               CERT_REVOCATION_STATUS *);
static DWORD g_Serial;

/* A CRL with one revoked certificate */
static DER Crl(const char *Issuer, const TEST_KEY *Signer, const char *AlgorithmOid, DWORD Revoked, int NextUpdate)
{
    static BYTE Version2[] = { 0x02, 0x01, 0x01 };
    DER Version = { Version2, sizeof(Version2) }, Entry, Tbs;

    Entry = Tlv(0x30, 2, Serial(Revoked), Time(-2 * DAY));
    Tbs = Tlv(0x30, 6, Version, Algorithm(AlgorithmOid), Name(Issuer), Time(-3 * DAY),
              NextUpdate == NO_TIME ? None : Time(NextUpdate), Tlv(0x30, 1, Entry));
    return Sign(Signer, AlgorithmOid, Tbs, None);
}

static DER Altered(DER Signed)
{
    Signed.Data[Signed.Size - 20] ^= 1;
    return Signed;
}

static const CERT_CONTEXT *NewCertificate(const TEST_KEY *IssuerKey, const char *Path, const char *Path2)
{
    TEST_EXTENSIONS Extensions = { NULL };

    Extensions.CrlPath = Path;
    Extensions.CrlPath2 = Path2;
    return MakeCertificate(++g_Serial, "Checked", &g_Other, "Issuer", IssuerKey, -DAY, 30 * DAY, &Extensions);
}

static DWORD Check(const CERT_CONTEXT *Certificate, const CERT_CONTEXT *Issuer, DWORD Flags)
{
    CERT_REVOCATION_PARA Para = { sizeof(Para) };
    CERT_REVOCATION_STATUS Status = { sizeof(Status) };
    void *Contexts[1] = { (void *)Certificate };
    BOOL Ret;

    Para.pIssuerCert = Issuer;
    SetLastError(0xdeadbeef);
    Ret = pCertDllVerifyRevocation(X509_ASN_ENCODING, CERT_CONTEXT_REVOCATION_TYPE, 1, Contexts, Flags, &Para, &Status);
    ok(Ret == !Status.dwError, "Returned %d with the error %#lx\n", Ret, Status.dwError);
    return Ret ? 0 : Status.dwError;
}

typedef enum { SIGN_ISSUER, SIGN_OTHER, SIGN_ALTERED, SIGN_OTHER_NAME } SIGNER;

static void TestSources(void)
{
    static const struct
    {
        const char *Path;
        const char *Algorithm;
        SIGNER Signer;
        BOOL Revoked;
        int NextUpdate;
        DWORD Expected;
    } Cases[] =
    {
        { "/crl-a", OID_SHA1RSA,   SIGN_ISSUER,     FALSE, DAY,     0 },
        { "/crl-b", OID_SHA256RSA, SIGN_ISSUER,     FALSE, DAY,     0 },
        { "/crl-c", OID_SHA256RSA, SIGN_ISSUER,     TRUE,  DAY,     CRYPT_E_REVOKED },
        { "/crl-d", OID_SHA512RSA, SIGN_ISSUER,     TRUE,  DAY,     CRYPT_E_REVOKED },
        { "/crl-e", OID_SHA256RSA, SIGN_ISSUER,     FALSE, NO_TIME, 0 },
        { "/crl-f", OID_SHA256RSA, SIGN_ALTERED,    FALSE, DAY,     CRYPT_E_REVOCATION_OFFLINE },
        { "/crl-g", OID_SHA256RSA, SIGN_ALTERED,    TRUE,  DAY,     CRYPT_E_REVOCATION_OFFLINE },
        { "/crl-h", OID_SHA256RSA, SIGN_OTHER,      FALSE, DAY,     CRYPT_E_REVOCATION_OFFLINE },
        { "/crl-i", OID_SHA256RSA, SIGN_OTHER_NAME, FALSE, DAY,     CRYPT_E_REVOCATION_OFFLINE },
        { "/crl-j", "1.2.3.4",     SIGN_ISSUER,     FALSE, DAY,     CRYPT_E_REVOCATION_OFFLINE },
        { "/crl-k", OID_SHA256RSA, SIGN_ISSUER,     FALSE, -HOUR,   CRYPT_E_REVOCATION_OFFLINE },
        /* Revoked stays revoked */
        { "/crl-l", OID_SHA256RSA, SIGN_ISSUER,     TRUE,  -HOUR,   CRYPT_E_REVOKED },
    };
    const CERT_CONTEXT *Certificate;
    DWORD Error;
    DER List;
    int i;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        Certificate = NewCertificate(&g_Issuer, Cases[i].Path, NULL);
        if (!Certificate)
            continue;
        List = Crl(Cases[i].Signer == SIGN_OTHER_NAME ? "Another" : "Issuer",
                   Cases[i].Signer == SIGN_OTHER ? &g_Other : &g_Issuer, Cases[i].Algorithm,
                   Cases[i].Revoked ? g_Serial : 1, Cases[i].NextUpdate);
        if (Cases[i].Signer == SIGN_ALTERED)
            List = Altered(List);
        Serve(Cases[i].Path, List);
        Error = Check(Certificate, g_IssuerCert, 0);
        ok(Error == Cases[i].Expected, "%s: got %#lx, expected %#lx\n", Cases[i].Path, Error, Cases[i].Expected);
        ok(Requests(Cases[i].Path) > 0, "%s was not asked for\n", Cases[i].Path);
        Serve(Cases[i].Path, None);

        /* A CRL that was not accepted is not remembered, and the right one is taken when it comes */
        if (Cases[i].Expected == CRYPT_E_REVOCATION_OFFLINE)
        {
            Error = Check(Certificate, g_IssuerCert, CERT_VERIFY_CACHE_ONLY_BASED_REVOCATION);
            ok(Error == CRYPT_E_REVOCATION_OFFLINE, "%s: got %#lx from the cache\n", Cases[i].Path, Error);
            Error = Check(Certificate, g_IssuerCert, 0);
            ok(Error == CRYPT_E_REVOCATION_OFFLINE, "%s: got %#lx without a server\n", Cases[i].Path, Error);
            Serve(Cases[i].Path, Crl("Issuer", &g_Issuer, OID_SHA256RSA, 1, DAY));
            Error = Check(Certificate, g_IssuerCert, 0);
            ok(Error == 0, "%s: got %#lx with the right CRL\n", Cases[i].Path, Error);
            Serve(Cases[i].Path, None);
        }
        CertFreeCertificateContext(Certificate);
    }
}

static void TestIssuers(void)
{
    const CERT_CONTEXT *Certificate;
    DWORD Error;

    Certificate = NewCertificate(&g_EcIssuer, "/list-ec", NULL);
    Serve("/list-ec", Crl("Issuer", &g_EcIssuer, OID_SHA256ECDSA, 1, DAY));
    Error = Check(Certificate, g_EcIssuerCert, 0);
    ok(Error == 0, "ECDSA: got %#lx\n", Error);
    CertFreeCertificateContext(Certificate);

    /* The key usage of the issuer leaves CRLs out */
    Certificate = NewCertificate(&g_Issuer, "/list-usage", NULL);
    Serve("/list-usage", Crl("Issuer", &g_Issuer, OID_SHA256RSA, 1, DAY));
    Error = Check(Certificate, g_NoCrlCert, 0);
    ok(Error == CRYPT_E_REVOCATION_OFFLINE, "Without CRL signing: got %#lx\n", Error);
    /* The issuer has no key usage */
    Error = Check(Certificate, g_PlainCert, 0);
    ok(Error == 0, "Without key usage: got %#lx\n", Error);
    CertFreeCertificateContext(Certificate);
}

/* The CRL is from the issuer that the caller gives, but that one has not issued the certificate */
static void TestOtherIssuers(void)
{
    static const struct
    {
        const char *Path, *Issuer;
        BOOL OtherKey, Revoked;
        DWORD Expected;
    } Cases[] =
    {
        { "/other-name", "Intermediate", FALSE, FALSE, CRYPT_E_REVOCATION_OFFLINE },
        { "/other-key",  "Issuer",       TRUE,  FALSE, CRYPT_E_REVOCATION_OFFLINE },
        { "/other-both", "Intermediate", TRUE,  FALSE, CRYPT_E_REVOCATION_OFFLINE },
        { "/other-rev",  "Intermediate", TRUE,  TRUE,  CRYPT_E_REVOKED },
        { "/other-none", "Issuer",       FALSE, FALSE, 0 },
    };
    int i;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        TEST_EXTENSIONS Extensions = { NULL };
        const CERT_CONTEXT *Certificate;
        DWORD Error;

        Extensions.CrlPath = Cases[i].Path;
        Certificate = MakeCertificate(++g_Serial, "Checked", &g_Other, Cases[i].Issuer,
                                      Cases[i].OtherKey ? &g_Other : &g_Issuer, -DAY, 30 * DAY, &Extensions);
        if (!Certificate)
            continue;
        Serve(Cases[i].Path, Crl("Issuer", &g_Issuer, OID_SHA256RSA, Cases[i].Revoked ? g_Serial : 1, DAY));
        Error = Check(Certificate, g_IssuerCert, 0);
        ok(Error == Cases[i].Expected, "%s: got %#lx, expected %#lx\n", Cases[i].Path, Error, Cases[i].Expected);
        CertFreeCertificateContext(Certificate);
    }
}

/* A certificate without distribution points, and a CRL in a store of the caller */
static void TestCallerStore(void)
{
    const struct { const char *Name; const CERT_CONTEXT *Issuer; DWORD Expected; } Cases[] =
    {
        { "with CRL signing",    g_IssuerCert, CRYPT_E_REVOKED },
        { "without CRL signing", g_NoCrlCert,  CRYPT_E_NO_REVOCATION_CHECK },
        { "without any bits",    g_NoBitsCert, CRYPT_E_NO_REVOCATION_CHECK },
    };
    CERT_REVOCATION_PARA Para = { sizeof(Para) };
    const CERT_CONTEXT *Certificate;
    HCERTSTORE Store;
    DER List;
    int i;

    Certificate = NewCertificate(&g_Issuer, NULL, NULL);
    List = Crl("Issuer", &g_Issuer, OID_SHA256RSA, g_Serial, DAY);
    Store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
    ok(CertAddEncodedCRLToStore(Store, X509_ASN_ENCODING, List.Data, List.Size, CERT_STORE_ADD_ALWAYS, NULL),
       "No CRL in the store, error %#lx\n", GetLastError());
    Para.hCrlStore = Store;
    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        CERT_REVOCATION_STATUS Status = { sizeof(Status) };
        void *Contexts[1] = { (void *)Certificate };
        BOOL Ret;

        Para.pIssuerCert = Cases[i].Issuer;
        Ret = pCertDllVerifyRevocation(X509_ASN_ENCODING, CERT_CONTEXT_REVOCATION_TYPE, 1, Contexts, 0, &Para, &Status);
        ok(!Ret, "%s: succeeded\n", Cases[i].Name);
        ok(Status.dwError == Cases[i].Expected, "%s: got %#lx, expected %#lx\n", Cases[i].Name, Status.dwError,
           Cases[i].Expected);
    }
    CertCloseStore(Store, 0);
    CertFreeCertificateContext(Certificate);
}

static void TestCaches(void)
{
    const CERT_CONTEXT *First, *Second, *Third;
    DWORD Error;
    LONG Before;

    /* The next distribution point counts when the first has no CRL of the issuer, or an old one */
    First = NewCertificate(&g_Issuer, "/first-a", "/next-a");
    Serve("/first-a", Crl("Issuer", &g_Other, OID_SHA256RSA, g_Serial, DAY));
    Serve("/next-a", Crl("Issuer", &g_Issuer, OID_SHA256RSA, 1, DAY));
    Error = Check(First, g_IssuerCert, 0);
    ok(Error == 0, "Got %#lx\n", Error);
    CertFreeCertificateContext(First);
    First = NewCertificate(&g_Issuer, "/first-b", "/next-b");
    Serve("/first-b", Crl("Issuer", &g_Issuer, OID_SHA256RSA, 1, -HOUR));
    Serve("/next-b", Crl("Issuer", &g_Issuer, OID_SHA256RSA, g_Serial, DAY));
    Error = Check(First, g_IssuerCert, 0);
    ok(Error == CRYPT_E_REVOKED, "Got %#lx\n", Error);
    CertFreeCertificateContext(First);

    /* One CRL serves all certificates of the issuer until its next update, without the server too */
    First = NewCertificate(&g_Issuer, "/shared", NULL);
    Second = NewCertificate(&g_Issuer, "/shared", NULL);
    Third = NewCertificate(&g_Issuer, "/shared", NULL);
    Serve("/shared", Crl("Issuer", &g_Issuer, OID_SHA256RSA, g_Serial - 1, DAY));
    Error = Check(First, g_IssuerCert, 0);
    ok(Error == 0, "Got %#lx\n", Error);
    Serve("/shared", None);
    Before = Requests("/shared");
    Error = Check(First, g_IssuerCert, 0);
    ok(Error == 0, "Got %#lx the second time\n", Error);
    Error = Check(Second, g_IssuerCert, 0);
    ok(Error == CRYPT_E_REVOKED, "Got %#lx for the revoked certificate\n", Error);
    Error = Check(Third, g_IssuerCert, CERT_VERIFY_CACHE_ONLY_BASED_REVOCATION);
    ok(Error == 0, "Got %#lx from the cache\n", Error);
    ok(Requests("/shared") == Before, "The server was asked again\n");
    CertFreeCertificateContext(First);
    CertFreeCertificateContext(Second);
    CertFreeCertificateContext(Third);
}

START_TEST(CrlDistPoint)
{
    TEST_EXTENSIONS Extensions = { NULL };

    Extensions.Ca = TRUE;
    pCertDllVerifyRevocation = (void *)GetProcAddress(LoadLibraryW(L"cryptnet.dll"), "CertDllVerifyRevocation");
    if (!pCertDllVerifyRevocation || !PkiStart() || !MakeRsaKey(&g_Issuer) || !MakeRsaKey(&g_Other) || !MakeEcKey(&g_EcIssuer))
    {
        ok(0, "The test could not start, error %#lx\n", GetLastError());
        return;
    }
    g_PlainCert = MakeCertificate(1, "Issuer", &g_Issuer, "Issuer", &g_Issuer, -30 * DAY, 300 * DAY, &Extensions);
    Extensions.KeyUsage = CERT_KEY_CERT_SIGN_KEY_USAGE;
    g_NoCrlCert = MakeCertificate(2, "Issuer", &g_Issuer, "Issuer", &g_Issuer, -30 * DAY, 300 * DAY, &Extensions);
    Extensions.KeyUsage = CERT_KEY_CERT_SIGN_KEY_USAGE | CERT_CRL_SIGN_KEY_USAGE;
    g_IssuerCert = MakeCertificate(3, "Issuer", &g_Issuer, "Issuer", &g_Issuer, -30 * DAY, 300 * DAY, &Extensions);
    g_EcIssuerCert = MakeCertificate(4, "Issuer", &g_EcIssuer, "Issuer", &g_EcIssuer, -30 * DAY, 300 * DAY, &Extensions);
    Extensions.KeyUsage = NO_BITS;
    g_NoBitsCert = MakeCertificate(5, "Issuer", &g_Issuer, "Issuer", &g_Issuer, -30 * DAY, 300 * DAY, &Extensions);
    g_Serial = 100;
    if (g_PlainCert && g_NoCrlCert && g_NoBitsCert && g_IssuerCert && g_EcIssuerCert)
    {
        TestSources();
        TestIssuers();
        TestOtherIssuers();
        TestCallerStore();
        TestCaches();
    }
    CertFreeCertificateContext(g_PlainCert);
    CertFreeCertificateContext(g_NoCrlCert);
    CertFreeCertificateContext(g_NoBitsCert);
    CertFreeCertificateContext(g_IssuerCert);
    CertFreeCertificateContext(g_EcIssuerCert);
    FreeKey(&g_Issuer);
    FreeKey(&g_Other);
    FreeKey(&g_EcIssuer);
    PkiStop();
}
