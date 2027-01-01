/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A key usage and a subject type without any bits in the certificates of a chain
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The certificates are made in memory, the chain engine has a root store of its own and retrieves nothing. An empty bit
 * string asserts nothing: a CA with it has the same status as one whose extension lacks the bit for a CA.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>
#include <stdio.h>

#define USAGE   CERT_TRUST_IS_NOT_VALID_FOR_USAGE
#define BASIC   CERT_TRUST_INVALID_BASIC_CONSTRAINTS

typedef struct { BYTE Size, Data[8]; } ENCODED;

/* Key usages */
static const ENCODED Empty    = { 3, { 0x03, 0x01, 0x00 } };
static const ENCODED CertSign = { 4, { 0x03, 0x02, 0x01, 0x06 } };          /* keyCertSign, cRLSign */
static const ENCODED Signing  = { 4, { 0x03, 0x02, 0x05, 0xa0 } };          /* digitalSignature, keyEncipherment */
/* Basic constraints with a subject type (2.5.29.10) */
static const ENCODED TypeCa    = { 6, { 0x30, 0x04, 0x03, 0x02, 0x07, 0x80 } };
static const ENCODED TypeEnd   = { 6, { 0x30, 0x04, 0x03, 0x02, 0x06, 0x40 } };
static const ENCODED TypeEmpty = { 5, { 0x30, 0x03, 0x03, 0x01, 0x00 } };

static HCRYPTPROV g_Prov;
static BYTE g_Key[1024];

/* Type is the subject type extension, or NULL for the other basic constraints extension with Ca. All have the same key */
static PCCERT_CONTEXT MakeCert(const char *Name, const char *Issuer, BOOL Ca, const ENCODED *Type, const ENCODED *Usage)
{
    static BYTE Serial = 0;
    BYTE Subject[64], IssuerName[64], Constraints[16], Encoded[2048];
    CERT_INFO Info = { CERT_V3 };
    CERT_EXTENSION Extensions[2];
    CERT_BASIC_CONSTRAINTS2_INFO Basic = { Ca };
    CRYPT_ALGORITHM_IDENTIFIER Algorithm = { (PSTR)szOID_RSA_SHA256RSA };
    DWORD Size = sizeof(Constraints);
    SYSTEMTIME Time;

    Serial++;
    Info.SerialNumber.cbData = 1;
    Info.SerialNumber.pbData = &Serial;
    Info.SignatureAlgorithm = Algorithm;
    Info.Subject.cbData = sizeof(Subject);
    Info.Subject.pbData = Subject;
    Info.Issuer.cbData = sizeof(IssuerName);
    Info.Issuer.pbData = IssuerName;
    if (!CertStrToNameA(X509_ASN_ENCODING, Name, CERT_X500_NAME_STR, NULL, Subject, &Info.Subject.cbData, NULL) ||
        !CertStrToNameA(X509_ASN_ENCODING, Issuer, CERT_X500_NAME_STR, NULL, IssuerName, &Info.Issuer.cbData, NULL) ||
        !CryptEncodeObject(X509_ASN_ENCODING, X509_BASIC_CONSTRAINTS2, &Basic, Constraints, &Size))
    {
        return NULL;
    }
    GetSystemTime(&Time);
    Time.wDay = 1;
    Time.wYear--;
    SystemTimeToFileTime(&Time, &Info.NotBefore);
    Time.wYear += 3;
    SystemTimeToFileTime(&Time, &Info.NotAfter);
    Info.SubjectPublicKeyInfo = *(PCERT_PUBLIC_KEY_INFO)g_Key;

    Extensions[0].pszObjId = (PSTR)(Type ? szOID_BASIC_CONSTRAINTS : szOID_BASIC_CONSTRAINTS2);
    Extensions[0].fCritical = TRUE;
    Extensions[0].Value.cbData = Type ? Type->Size : Size;
    Extensions[0].Value.pbData = Type ? (PBYTE)Type->Data : Constraints;
    Info.cExtension = 1;
    Info.rgExtension = Extensions;
    if (Usage)
    {
        Extensions[1].pszObjId = (PSTR)szOID_KEY_USAGE;
        Extensions[1].fCritical = TRUE;
        Extensions[1].Value.cbData = Usage->Size;
        Extensions[1].Value.pbData = (PBYTE)Usage->Data;
        Info.cExtension = 2;
    }
    Size = sizeof(Encoded);
    if (!CryptSignAndEncodeCertificate(g_Prov, AT_SIGNATURE, X509_ASN_ENCODING, X509_CERT_TO_BE_SIGNED, &Info, &Algorithm,
                                       NULL, Encoded, &Size))
    {
        return NULL;
    }
    return CertCreateCertificateContext(X509_ASN_ENCODING, Encoded, Size);
}

static const struct
{
    PCSTR Name;
    const ENCODED *RootUsage, *CaType, *CaUsage, *EndType, *EndUsage;
    DWORD End, Ca, Root;                    /* the error status of each */
} Tests[] =
{
    { "no key usage",                   NULL, NULL, NULL, NULL, NULL,               0, 0, 0 },
    { "usual key usages",               &CertSign, NULL, &CertSign, NULL, &Signing, 0, 0, 0 },
    { "CA without keyCertSign",         &CertSign, NULL, &Signing, NULL, &Signing,  0, USAGE, 0 },
    { "CA with an empty usage",         &CertSign, NULL, &Empty, NULL, &Signing,    0, USAGE, 0 },
    { "root without keyCertSign",       &Signing, NULL, &CertSign, NULL, &Signing,  0, 0, USAGE },
    { "root with an empty usage",       &Empty, NULL, &CertSign, NULL, &Signing,    0, 0, USAGE },
    { "end with keyCertSign",           &CertSign, NULL, &CertSign, NULL, &CertSign, USAGE, 0, 0 },
    { "end with an empty usage",        &CertSign, NULL, &CertSign, NULL, &Empty,   0, 0, 0 },
    { "CA of subject type CA",          NULL, &TypeCa, &CertSign, NULL, NULL,       0, 0, 0 },
    { "CA of subject type end",         NULL, &TypeEnd, NULL, NULL, NULL,           0, BASIC, 0 },
    { "CA of an empty subject type",    NULL, &TypeEmpty, NULL, NULL, NULL,         0, BASIC, 0 },
    { "end of subject type end",        NULL, NULL, NULL, &TypeEnd, &Signing,       0, 0, 0 },
    { "end of an empty subject type",   NULL, NULL, NULL, &TypeEmpty, &Signing,     0, 0, 0 },
};

static void TestIntendedUsage(PCCERT_CONTEXT Cert)
{
    BYTE Usage[2] = { 0xcc, 0xcc };
    BOOL Ret = CertGetIntendedKeyUsage(X509_ASN_ENCODING, Cert->pCertInfo, Usage, sizeof(Usage));

    ok(Ret, "CertGetIntendedKeyUsage: %lx\n", GetLastError());
    ok(!Usage[0] && !Usage[1], "The intended usage is %02x %02x\n", Usage[0], Usage[1]);
}

static void TestChain(UINT i)
{
    PCCERT_CONTEXT Certs[3];
    HCERTSTORE Roots = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
    HCERTSTORE Others = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
    CERT_CHAIN_ENGINE_CONFIG Config = { sizeof(Config) };
    CERT_CHAIN_PARA Para = { sizeof(Para) };
    PCCERT_CHAIN_CONTEXT Chain = NULL;
    HCERTCHAINENGINE Engine = NULL;
    DWORD Expected[3] = { Tests[i].End, Tests[i].Ca, Tests[i].Root }, All = Tests[i].End | Tests[i].Ca | Tests[i].Root, j;
    BOOL Ret;

    Certs[2] = MakeCert("CN=ChainKeyUsage root", "CN=ChainKeyUsage root", TRUE, NULL, Tests[i].RootUsage);
    Certs[1] = MakeCert("CN=ChainKeyUsage CA", "CN=ChainKeyUsage root", TRUE, Tests[i].CaType, Tests[i].CaUsage);
    Certs[0] = MakeCert("CN=ChainKeyUsage end", "CN=ChainKeyUsage CA", FALSE, Tests[i].EndType, Tests[i].EndUsage);
    ok(Certs[0] && Certs[1] && Certs[2], "Cannot make the certificates: %lx\n", GetLastError());
    if (Certs[0] && Certs[1] && Certs[2])
    {
        CertAddCertificateContextToStore(Roots, Certs[2], CERT_STORE_ADD_ALWAYS, NULL);
        CertAddCertificateContextToStore(Others, Certs[1], CERT_STORE_ADD_ALWAYS, NULL);
        Config.hExclusiveRoot = Roots;
        Config.dwFlags = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL;
        Ret = CertCreateCertificateChainEngine(&Config, &Engine);
        ok(Ret, "CertCreateCertificateChainEngine: %lx\n", GetLastError());
        Ret = Ret && CertGetCertificateChain(Engine, Certs[0], NULL, Others, &Para, CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL, NULL, &Chain);
        ok(Ret, "CertGetCertificateChain: %lx\n", GetLastError());
        if (Ret)
        {
            ok(Chain->TrustStatus.dwErrorStatus == All, "The chain has %lx, expected %lx\n", Chain->TrustStatus.dwErrorStatus, All);
            ok(Chain->rgpChain[0]->cElement == 3, "%lu elements\n", Chain->rgpChain[0]->cElement);
            for (j = 0; j < 3 && j < Chain->rgpChain[0]->cElement; j++)
            {
                DWORD Error = Chain->rgpChain[0]->rgpElement[j]->TrustStatus.dwErrorStatus;
                ok(Error == Expected[j], "Element %lu has %lx, expected %lx\n", j, Error, Expected[j]);
            }
            CertFreeCertificateChain(Chain);
        }
        if (Engine)
            CertFreeCertificateChainEngine(Engine);
        if (Tests[i].EndUsage == &Empty)
            TestIntendedUsage(Certs[0]);
    }
    for (j = 0; j < 3; j++)
        if (Certs[j])
            CertFreeCertificateContext(Certs[j]);
    CertCloseStore(Roots, 0);
    CertCloseStore(Others, 0);
}

START_TEST(ChainKeyUsage)
{
    DWORD Size = sizeof(g_Key);
    HCRYPTKEY Key;
    UINT i;

    if (!is_reactos())
    {
        skip("Certificates with empty bit strings are not measured on Windows\n");
        return;
    }
    if (!CryptAcquireContextW(&g_Prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) ||
        !CryptGenKey(g_Prov, AT_SIGNATURE, 2048 << 16, &Key))
    {
        skip("Cannot make a key: %lx\n", GetLastError());
        return;
    }
    CryptDestroyKey(Key);
    if (CryptExportPublicKeyInfo(g_Prov, AT_SIGNATURE, X509_ASN_ENCODING, (PCERT_PUBLIC_KEY_INFO)g_Key, &Size))
    {
        for (i = 0; i < ARRAYSIZE(Tests); i++)
        {
            winetest_push_context("%s", Tests[i].Name);
            TestChain(i);
            winetest_pop_context();
        }
    }
    else
        ok(0, "CryptExportPublicKeyInfo: %lx\n", GetLastError());
    CryptReleaseContext(g_Prov, 0);
}
