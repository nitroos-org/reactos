/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The status of certificate chains with one and with two errors, and which error each chain policy tells of them
 *              (rows measured on Windows 10 x64). The certificates and CRLs are in stores in memory, the chain engine has a root
 *              store of its own, and nothing is retrieved.
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#undef WINVER
#define WINVER 0x0A00
#define CERT_CHAIN_PARA_HAS_EXTRA_FIELDS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>
#include <wininet.h>
#include <string.h>

enum { BASE, CODE, SSL, CONSTR };

#include "chainerrors_fixtures.h"
#include "chainerrors_expected.h"

static const LPCSTR Policies[] =
{
    CERT_CHAIN_POLICY_BASE, CERT_CHAIN_POLICY_AUTHENTICODE, CERT_CHAIN_POLICY_SSL, CERT_CHAIN_POLICY_BASIC_CONSTRAINTS
};

/* The runs: these flags of CERT_CHAIN_POLICY_PARA, then, for the SSL policy, these fdwChecks without flags */
static const DWORD Flags[] =
{
    0, 0xfff, 0x10, 0x1, 0x2, 0x4, 0x8, 0x20, 0x40, 0x80, 0x100, 0x200, 0x400, 0x800, 0x2000
};
static const DWORD Checks[] =
{
    SECURITY_FLAG_IGNORE_REVOCATION, SECURITY_FLAG_IGNORE_UNKNOWN_CA, SECURITY_FLAG_IGNORE_WRONG_USAGE,
    SECURITY_FLAG_IGNORE_CERT_DATE_INVALID
};
#define RUN_ALL_IGNORED 0x00002
#define RUN_ROOT_IGNORED 0x10004    /* by the flag, by the check */

enum
{
    NOREV, END = CERT_CHAIN_REVOCATION_CHECK_END_CERT, CHAIN = CERT_CHAIN_REVOCATION_CHECK_CHAIN,
    NOROOT = CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT
};

/* What the chain has that ReactOS tells under a root that is not trusted too, and Windows does not */
enum { NOTHING, REVOKED, NAME, REVOKED_NAME };

typedef struct
{
    const char *Name;
    const char *Leaf, *Inter, *Root, *RootCrl, *InterCrl;
    DWORD Revocation;
    int Told;
    const char *Usage;      /* asked for; the leaf has server authentication and code signing */
    const char *Issuance;   /* issuance policy asked for; the certificates have none */
} CHAIN_CASE;

#define CHAINOF(n) cp_##n##_leaf, cp_##n##_inter, cp_root
#define CLIENT szOID_PKIX_KP_CLIENT_AUTH

static const CHAIN_CASE Cases[] =
{
    /* one error */
    { "good",          CHAINOF(good) },
    { "expired",       CHAINOF(expired) },
    { "partial",       cp_good_leaf, NULL, cp_root },
    { "usage",         CHAINOF(good), NULL, NULL, NOREV, NOTHING, CLIENT },
    { "critical",      CHAINOF(critical) },
    { "notca",         CHAINOF(notca) },
    { "nobc",          CHAINOF(nobc) },
    { "nobcku",        CHAINOF(nobcku) },
    { "pathlen",       cp_pathlen_leaf, cp_pathlen_inter, cp_root0 },
    { "permitted",     CHAINOF(permitted), NULL, NULL, NOREV, NAME },
    { "excluded",      CHAINOF(excluded), NULL, NULL, NOREV, NAME },
    { "nameok",        CHAINOF(nameok) },
    { "policy",        CHAINOF(policy) },
    { "issuance",      CHAINOF(good), NULL, NULL, NOREV, NOTHING, NULL, "1.3.6.1.4.1.99999.2" },
    { "rev-good",      CHAINOF(good), cp_crl_root, cp_good_crl, NOROOT },
    { "rev-good-end",  CHAINOF(good), cp_crl_root, cp_good_crl, END },
    { "rev-good-root", CHAINOF(good), cp_crl_root, cp_good_crl, CHAIN },
    { "rev-leaf",      CHAINOF(good), cp_crl_root, cp_good_crlrev, NOROOT, REVOKED },
    { "rev-ca",        CHAINOF(good), cp_crl_root_inter, cp_good_crl, NOROOT, REVOKED },
    { "unk-leaf",      CHAINOF(good), cp_crl_root, NULL, NOROOT },
    { "unk-ca",        CHAINOF(good), NULL, cp_good_crl, NOROOT },
    { "unk-both",      CHAINOF(good), NULL, NULL, NOROOT },
    { "unk-all",       CHAINOF(good), NULL, NULL, CHAIN },
    { "unk-end",       CHAINOF(good), NULL, NULL, END },
    /* two errors: which one is told */
    { "2 partial+unk",    cp_good_leaf, NULL, cp_root, NULL, NULL, NOROOT },
    { "2 expired+usage",  CHAINOF(expired), NULL, NULL, NOREV, NOTHING, CLIENT },
    { "2 expired+rev",    CHAINOF(expired), cp_crl_root, cp_expired_crlrev, NOROOT, REVOKED },
    { "2 expired+notca",  CHAINOF(expnotca) },
    { "2 expired+unk",    CHAINOF(expired), NULL, NULL, NOROOT },
    { "2 usage+critical", CHAINOF(critical), NULL, NULL, NOREV, NOTHING, CLIENT },
    { "2 usage+rev",      CHAINOF(good), cp_crl_root, cp_good_crlrev, NOROOT, REVOKED, CLIENT },
    { "2 usage+notca",    CHAINOF(notca), NULL, NULL, NOREV, NOTHING, CLIENT },
    { "2 usage+unk",      CHAINOF(good), NULL, NULL, NOROOT, NOTHING, CLIENT },
    { "2 critical+rev",   CHAINOF(critical), cp_crl_root, cp_critical_crlrev, NOROOT, REVOKED },
    { "2 critical+notca", CHAINOF(critnotca) },
    { "2 critical+name",  CHAINOF(critname), NULL, NULL, NOREV, NAME },
    { "2 critical+unk",   CHAINOF(critical), NULL, NULL, NOROOT },
    { "2 rev+notca",      CHAINOF(notca), cp_crl_root, cp_notca_crlrev, NOROOT, REVOKED },
    { "2 rev+name",       CHAINOF(permitted), cp_crl_root, cp_permitted_crlrev, NOROOT, REVOKED_NAME },
    { "2 rev+policy",     CHAINOF(policy), cp_crl_root, cp_policy_crlrev, NOROOT, REVOKED },
    { "2 rev+unk",        CHAINOF(good), NULL, cp_good_crlrev, NOROOT, REVOKED },
    { "2 notca+name",     CHAINOF(notcaname), NULL, NULL, NOREV, NAME },
    { "2 notca+policy",   CHAINOF(notcapolicy) },
    { "2 notca+unk",      CHAINOF(notca), NULL, NULL, NOROOT },
    { "2 name+policy",    CHAINOF(namepolicy), NULL, NULL, NOREV, NAME },
    { "2 name+unk",       CHAINOF(permitted), NULL, NULL, NOROOT, NAME },
    { "2 policy+unk",     CHAINOF(policy), NULL, NULL, NOROOT },
};

static BOOL Decode(const char *Text, BYTE *Data, DWORD DataSize, DWORD *Size)
{
    *Size = DataSize;
    return CryptStringToBinaryA(Text, 0, CRYPT_STRING_BASE64, Data, Size, NULL, NULL);
}

static void AddCert(HCERTSTORE Store, const char *Text)
{
    BYTE Data[2048];
    DWORD Size;

    if (Text)
        ok(Decode(Text, Data, sizeof(Data), &Size) &&
           CertAddEncodedCertificateToStore(Store, X509_ASN_ENCODING, Data, Size, CERT_STORE_ADD_ALWAYS, NULL),
           "certificate not added, error %lx\n", GetLastError());
}

static void AddCrl(HCERTSTORE Store, const char *Text)
{
    BYTE Data[2048];
    DWORD Size;

    if (Text)
        ok(Decode(Text, Data, sizeof(Data), &Size) &&
           CertAddEncodedCRLToStore(Store, X509_ASN_ENCODING, Data, Size, CERT_STORE_ADD_ALWAYS, NULL),
           "CRL not added, error %lx\n", GetLastError());
}

static PCCERT_CHAIN_CONTEXT BuildChain(const CHAIN_CASE *Case, BOOL Trusted)
{
    HCERTSTORE Store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
    HCERTSTORE Roots = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
    LPSTR Usage = (LPSTR)Case->Usage, Issuance = (LPSTR)Case->Issuance;
    PCCERT_CHAIN_CONTEXT Chain = NULL;
    CERT_CHAIN_ENGINE_CONFIG Config;
    HCERTCHAINENGINE Engine = NULL;
    PCCERT_CONTEXT Leaf = NULL;
    CERT_CHAIN_PARA Para;
    BYTE Data[2048];
    DWORD Size;

    AddCert(Store, Case->Inter);
    AddCert(Store, Case->Root);
    AddCrl(Store, Case->RootCrl);
    AddCrl(Store, Case->InterCrl);
    AddCert(Roots, Trusted ? Case->Root : Case->Root == cp_root ? cp_root0 : cp_root);

    memset(&Config, 0, sizeof(Config));
    Config.cbSize = sizeof(Config);
    Config.hExclusiveRoot = Roots;
    Config.dwFlags = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL | CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE;
    memset(&Para, 0, sizeof(Para));
    Para.cbSize = sizeof(Para);
    if (Usage)
    {
        Para.RequestedUsage.Usage.cUsageIdentifier = 1;
        Para.RequestedUsage.Usage.rgpszUsageIdentifier = &Usage;
    }
    if (Issuance)
    {
        Para.RequestedIssuancePolicy.Usage.cUsageIdentifier = 1;
        Para.RequestedIssuancePolicy.Usage.rgpszUsageIdentifier = &Issuance;
    }

    if (Decode(Case->Leaf, Data, sizeof(Data), &Size))
        Leaf = CertCreateCertificateContext(X509_ASN_ENCODING, Data, Size);
    if (!Leaf || !CertCreateCertificateChainEngine(&Config, &Engine) ||
        !CertGetCertificateChain(Engine, Leaf, NULL, Store, &Para, CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL |
                                 CERT_CHAIN_REVOCATION_CHECK_CACHE_ONLY | CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE |
                                 Case->Revocation, NULL, &Chain))
    {
        Chain = NULL;
    }
    ok(Chain != NULL, "%s: no chain, error %lx\n", Case->Name, GetLastError());

    if (Leaf)
        CertFreeCertificateContext(Leaf);
    if (Engine)
        CertFreeCertificateChainEngine(Engine);
    CertCloseStore(Roots, 0);
    CertCloseStore(Store, 0);
    return Chain;
}

static void TestStatus(const CHAIN_CASE *Case, BOOL Trusted, PCCERT_CHAIN_CONTEXT Chain)
{
    BOOL Told = !Trusted && Case->Told != NOTHING;
    DWORD i, j;

    for (i = 0; i < _countof(ExpectedStatus); i++)
    {
        if (strcmp(ExpectedStatus[i].Name, Case->Name) || ExpectedStatus[i].Trusted != Trusted)
            continue;
        todo_ros_if(Told)
        ok(Chain->TrustStatus.dwErrorStatus == ExpectedStatus[i].Error, "%s, root %strusted: status %lx, not %lx\n",
           Case->Name, Trusted ? "" : "not ", Chain->TrustStatus.dwErrorStatus, ExpectedStatus[i].Error);
        ok(Chain->TrustStatus.dwInfoStatus == ExpectedStatus[i].Info, "%s, root %strusted: info %lx, not %lx\n",
           Case->Name, Trusted ? "" : "not ", Chain->TrustStatus.dwInfoStatus, ExpectedStatus[i].Info);
        ok(Chain->cChain == 1, "%s: %lu chains\n", Case->Name, Chain->cChain);
        for (j = 0; j < Chain->rgpChain[0]->cElement && j < 3; j++)
        {
            DWORD Error = Chain->rgpChain[0]->rgpElement[j]->TrustStatus.dwErrorStatus;

            todo_ros_if(Told && Error != ExpectedStatus[i].Element[j])
            ok(Error == ExpectedStatus[i].Element[j], "%s, root %strusted: element %lu status %lx, not %lx\n",
               Case->Name, Trusted ? "" : "not ", j, Error, ExpectedStatus[i].Element[j]);
        }
        return;
    }
    ok(FALSE, "%s: no expected status\n", Case->Name);
}

static void TestPolicy(const CHAIN_CASE *Case, BOOL Trusted, PCCERT_CHAIN_CONTEXT Chain, int Policy, DWORD Run)
{
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA SslPara;
    CERT_CHAIN_POLICY_STATUS Status;
    CERT_CHAIN_POLICY_PARA Para;
    DWORD Error = 0, i;
    LONG Element = -1;
    BOOL Ret, Told;

    memset(&Para, 0, sizeof(Para));
    memset(&Status, 0, sizeof(Status));
    Para.cbSize = sizeof(Para);
    Status.cbSize = sizeof(Status);
    if (Run < _countof(Flags))
        Para.dwFlags = Flags[Run];
    if (Policy == SSL)
    {
        memset(&SslPara, 0, sizeof(SslPara));
        SslPara.cbSize = sizeof(SslPara);
        SslPara.dwAuthType = AUTHTYPE_SERVER;
        SslPara.pwszServerName = L"host.test";
        if (Run >= _countof(Flags))
            SslPara.fdwChecks = Checks[Run - _countof(Flags)];
        Para.pvExtraPolicyPara = &SslPara;
    }

    for (i = 0; i < _countof(ExpectedPolicy); i++)
    {
        if (ExpectedPolicy[i].Policy == Policy && ExpectedPolicy[i].Trusted == Trusted &&
            (ExpectedPolicy[i].Runs & (1 << Run)) && !strcmp(ExpectedPolicy[i].Name, Case->Name))
        {
            Error = ExpectedPolicy[i].Error;
            Element = ExpectedPolicy[i].Element;
            break;
        }
    }

    Status.dwError = 0xdeadbeef;
    Ret = CertVerifyCertificateChainPolicy(Policies[Policy], Chain, &Para, &Status);
    /* A server certificate that is revoked fails, as long as an unknown root alone is ignored */
    Told = !Trusted && Policy == SSL && (Case->Told & REVOKED) && Status.dwError == CRYPT_E_REVOKED &&
           ((1 << Run) & (RUN_ALL_IGNORED | RUN_ROOT_IGNORED));
    todo_ros_if(Told)
    ok(Ret && Status.dwError == Error && Status.lElementIndex == Element &&
       Status.lChainIndex == (!Error || Error == CERT_E_INVALID_POLICY || Error == CERT_E_PURPOSE ? -1 : 0),
       "%s, root %strusted, policy %d, run %lu: returned %d, error %lx, chain %ld, element %ld, not error %lx, element %ld\n",
       Case->Name, Trusted ? "" : "not ", Policy, Run, Ret, Status.dwError, Status.lChainIndex, Status.lElementIndex,
       Error, Element);
}

START_TEST(ChainErrors)
{
    PCCERT_CHAIN_CONTEXT Chain;
    int Trusted, Policy;
    DWORD i, Run;

    for (Trusted = TRUE; Trusted >= FALSE; Trusted--)
    {
        for (i = 0; i < _countof(Cases); i++)
        {
            Chain = BuildChain(&Cases[i], Trusted);
            if (!Chain)
                continue;
            TestStatus(&Cases[i], Trusted, Chain);
            /* With a root that is not trusted: no flag, all of them, the one for the root */
            for (Policy = BASE; Policy <= CONSTR; Policy++)
                for (Run = 0; Run < (Trusted ? _countof(Flags) : 3); Run++)
                    TestPolicy(&Cases[i], Trusted, Chain, Policy, Run);
            for (Run = 0; Run < _countof(Checks); Run++)
                TestPolicy(&Cases[i], Trusted, Chain, SSL, _countof(Flags) + Run);
            CertFreeCertificateChain(Chain);
        }
    }
}
