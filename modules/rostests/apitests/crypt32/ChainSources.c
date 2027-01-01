/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Certificates that name a source of revocation information which gives no answer: the chain status is
 *              "offline", the CRLs of the caller do not make up for it, and the SSL policy fails, also for a CA
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The certificates and CRLs are in stores in memory and the chain engine has a root store of its own. The only source
 * that is asked is a responder on 127.0.0.1, in this process; it answers "try later".
 */

#undef WINVER
#define WINVER 0x0A00
#define CERT_CHAIN_PARA_HAS_EXTRA_FIELDS
#define CERT_REVOCATION_PARA_HAS_EXTRA_FIELDS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winsock2.h>
#include <wincrypt.h>
#include <stdlib.h>
#include <string.h>

#include "chainsources_fixtures.h"

#define OFFLINE (CERT_TRUST_REVOCATION_STATUS_UNKNOWN | CERT_TRUST_IS_OFFLINE_REVOCATION)
#define UNKNOWN CERT_TRUST_REVOCATION_STATUS_UNKNOWN
#define REVOKED CERT_TRUST_IS_REVOKED

enum { TRUSTED, UNTRUSTED, NO_CRL_SIGN };    /* the last: trusted, and its key usage does not allow to sign CRLs */
/* Whether the sources may be asked; the others: they may not, and the caller gives a time, a freshness limit, or that limit
   in a structure that is longer than the one of wincrypt.h */
enum { CACHE, ONLINE, TIME, FRESH, FRESH_LONG };

#define ALL_UNKNOWN (CERT_CHAIN_POLICY_IGNORE_END_REV_UNKNOWN_FLAG | CERT_CHAIN_POLICY_IGNORE_CTL_SIGNER_REV_UNKNOWN_FLAG | \
                     CERT_CHAIN_POLICY_IGNORE_CA_REV_UNKNOWN_FLAG | CERT_CHAIN_POLICY_IGNORE_ROOT_REV_UNKNOWN_FLAG)

static const struct
{
    const char *Name;
    const char *Leaf, *Ca, *RootCrl, *CaCrl;
    int Root, Asked;
    DWORD LeafStatus, CaStatus;     /* the revocation bits */
    DWORD SslError;                 /* an unknown root is ignored */
    LONG SslElement;
    const char *CaCrl2;
} Cases[] =
{
    /* The leaf is good, by the CRL of the caller */
    { "CA without a source",            cs_leaf, cs_ca,         NULL,        cs_crl_ca, TRUSTED, CACHE, 0, UNKNOWN, 0, -1 },
    { "CA with a distribution point",   cs_leaf, cs_ca_cdp,     NULL,        cs_crl_ca, TRUSTED, CACHE, 0, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 1 },
    { "CA with a responder",            cs_leaf, cs_ca_ocsp,    NULL,        cs_crl_ca, TRUSTED, CACHE, 0, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 1 },
    { "CA with a responder, CRL",       cs_leaf, cs_ca_ocsp,    cs_crl_root, cs_crl_ca, TRUSTED, CACHE, 0, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 1 },
    { "CA with an issuer URL",          cs_leaf, cs_ca_issuers, NULL,        cs_crl_ca, TRUSTED, CACHE, 0, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 1 },
    { "CA with an issuer URL, CRL",     cs_leaf, cs_ca_issuers, cs_crl_root, cs_crl_ca, TRUSTED, CACHE, 0, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 1 },
    { "root may not sign CRLs",         cs_leaf, cs_ca,         NULL,        cs_crl_ca, NO_CRL_SIGN, CACHE, 0, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 1 },
    { "CA without key usage",           cs_leaf, cs_ca_nousage, cs_crl_root, NULL,      TRUSTED, CACHE, UNKNOWN, 0,
      CRYPT_E_NO_REVOCATION_CHECK, 0 },
    /* Only a CRL as the first one tells that the leaf is good. ReactOS: what Windows says of the others is not measured */
    { "CRL of a CA without key usage",  cs_leaf, cs_ca_nousage, cs_crl_root, cs_crl_ca, TRUSTED, CACHE, OFFLINE, 0,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "CRL of a CA, empty key usage",   cs_leaf, cs_ca_emptyusage, cs_crl_root, cs_crl_ca, TRUSTED, CACHE, OFFLINE, 0,
      CERT_E_WRONG_USAGE, 1 },
    { "CRL with a number",              cs_leaf, cs_ca, cs_crl_root, cs_crl_ca_number, TRUSTED, CACHE, OFFLINE, 0,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "CRL that names a newer one",     cs_leaf, cs_ca, cs_crl_root, cs_crl_ca_newer,  TRUSTED, CACHE, OFFLINE, 0,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "old CRL",                        cs_leaf, cs_ca, cs_crl_root, cs_crl_ca_old,    TRUSTED, CACHE, OFFLINE, 0,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "old CRL, good CRL",              cs_leaf, cs_ca, cs_crl_root, cs_crl_ca_old,    TRUSTED, CACHE, OFFLINE, 0,
      CRYPT_E_REVOCATION_OFFLINE, 0, cs_crl_ca },
    { "good CRL, old CRL",              cs_leaf, cs_ca, cs_crl_root, cs_crl_ca,        TRUSTED, CACHE, OFFLINE, 0,
      CRYPT_E_REVOCATION_OFFLINE, 0, cs_crl_ca_old },
    /* ReactOS: nor is measured what such a CRL, or no information at all, tells a caller who asks in another way */
    { "sources may be asked",           cs_leaf, cs_ca, cs_crl_root, cs_crl_ca, TRUSTED, ONLINE, OFFLINE, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "a time",                         cs_leaf, cs_ca, cs_crl_root, cs_crl_ca, TRUSTED, TIME, OFFLINE, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "a freshness limit",              cs_leaf, cs_ca, cs_crl_root, cs_crl_ca, TRUSTED, FRESH, OFFLINE, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "the limit, longer structure",    cs_leaf, cs_ca, cs_crl_root, cs_crl_ca, TRUSTED, FRESH_LONG, OFFLINE, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "no CRL, sources may be asked",   cs_leaf, cs_ca, NULL,        NULL,      TRUSTED, ONLINE, OFFLINE, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "no CRL, a time",                 cs_leaf, cs_ca, NULL,        NULL,      TRUSTED, TIME, OFFLINE, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "no CRL, a freshness limit",      cs_leaf, cs_ca, NULL,        NULL,      TRUSTED, FRESH, OFFLINE, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "a time, revoked CA",             cs_leaf, cs_ca, cs_crl_root_ca, cs_crl_ca, TRUSTED, TIME, OFFLINE, REVOKED,
      CRYPT_E_REVOKED, 1 },
    { "a freshness limit, revoked CA",  cs_leaf, cs_ca, cs_crl_root_ca, cs_crl_ca, TRUSTED, FRESH, OFFLINE, REVOKED,
      CRYPT_E_REVOKED, 1 },
    /* The URL of the issuer's certificate is no source of revocation information */
    { "issuer URL, revoked CA",         cs_leaf_issuers, cs_ca, cs_crl_root_ca, cs_crl_ca, TRUSTED, CACHE, OFFLINE, REVOKED,
      CRYPT_E_REVOKED, 1 },
    { "issuer URL, untrusted root",     cs_leaf_issuers, cs_ca, cs_crl_root, cs_crl_ca, UNTRUSTED, CACHE, OFFLINE, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "issuer URL",                     cs_leaf_issuers, cs_ca, cs_crl_root, cs_crl_ca, TRUSTED, CACHE, OFFLINE, 0,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    /* The responder of the leaf */
    { "responder not asked",            cs_leaf_ocsp, cs_ca, cs_crl_root, cs_crl_ca, TRUSTED, CACHE, OFFLINE, 0,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "try later",                      cs_leaf_ocsp, cs_ca, cs_crl_root, NULL,      TRUSTED, ONLINE, OFFLINE, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "try later, CRL",                 cs_leaf_ocsp, cs_ca, cs_crl_root, cs_crl_ca, TRUSTED, ONLINE, OFFLINE, OFFLINE,
      CRYPT_E_REVOCATION_OFFLINE, 0 },
    { "try later, CRL lists the leaf",  cs_leaf_ocsp, cs_ca, cs_crl_root, cs_crl_ca_leaf, TRUSTED, ONLINE, REVOKED, OFFLINE,
      CRYPT_E_REVOKED, 0 },
};

static LONG Requests;

static DWORD WINAPI Responder(PVOID Parameter)
{
    static const char Header[] = "HTTP/1.1 200 OK\r\nContent-Type: application/ocsp-response\r\n"
                                 "Content-Length: 5\r\nConnection: close\r\n\r\n";
    static const BYTE TryLater[] = { 0x30, 0x03, 0x0a, 0x01, 0x03 };
    SOCKET Listener = (SOCKET)Parameter, Client;
    char Data[2048], *End, *Length;
    int Size, Received;

    while ((Client = accept(Listener, NULL, NULL)) != INVALID_SOCKET)
    {
        InterlockedIncrement(&Requests);
        for (Size = 0; Size < (int)sizeof(Data) - 1; Size += Received)
        {
            Received = recv(Client, Data + Size, sizeof(Data) - 1 - Size, 0);
            if (Received <= 0)
                break;
            Data[Size + Received] = 0;
            if (!(End = strstr(Data, "\r\n\r\n")))
                continue;
            Length = strstr(Data, "Content-Length: ");
            if (Size + Received >= End + 4 - Data + (Length ? atoi(Length + 16) : 0))
                break;
        }
        send(Client, Header, sizeof(Header) - 1, 0);
        send(Client, (const char *)TryLater, sizeof(TryLater), 0);
        shutdown(Client, SD_SEND);
        closesocket(Client);
    }
    return 0;
}

static BOOL Decode(const char *Text, BYTE *Data, DWORD DataSize, DWORD *Size)
{
    *Size = DataSize;
    return CryptStringToBinaryA(Text, 0, CRYPT_STRING_BASE64, Data, Size, NULL, NULL);
}

static void AddCert(HCERTSTORE Store, const char *Text)
{
    BYTE Data[2048];
    DWORD Size;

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

static void TestCase(int i)
{
    HCERTSTORE Store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
    const char *Root = Cases[i].Root == NO_CRL_SIGN ? cs_root_nocrl : cs_root;
    HCERTSTORE Roots = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
    DWORD Flags = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL | CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE |
                  CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA SslPara;
    PCCERT_CHAIN_CONTEXT Chain = NULL;
    CERT_CHAIN_POLICY_STATUS Status;
    CERT_CHAIN_ENGINE_CONFIG Config;
    CERT_CHAIN_POLICY_PARA Policy;
    HCERTCHAINENGINE Engine = NULL;
    PCCERT_CONTEXT Leaf = NULL;
    struct { CERT_CHAIN_PARA Para; ULONG_PTR More[2]; } Para;
    FILETIME Time;
    BYTE Data[2048];
    LONG Before = Requests;
    DWORD Size;
    BOOL Ret;

    AddCert(Store, Cases[i].Ca);
    AddCert(Store, Root);
    AddCrl(Store, Cases[i].RootCrl);
    AddCrl(Store, Cases[i].CaCrl);
    AddCrl(Store, Cases[i].CaCrl2);
    AddCert(Roots, Cases[i].Root == UNTRUSTED ? cs_other_root : Root);

    memset(&Config, 0, sizeof(Config));
    Config.cbSize = sizeof(Config);
    Config.hExclusiveRoot = Roots;
    Config.dwFlags = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL | CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE;
    memset(&Para, 0, sizeof(Para));
    Para.Para.cbSize = Cases[i].Asked == FRESH_LONG ? sizeof(Para) : sizeof(Para.Para);
    Para.Para.fCheckRevocationFreshnessTime = Cases[i].Asked == FRESH || Cases[i].Asked == FRESH_LONG;
    Para.Para.dwRevocationFreshnessTime = 1;
    GetSystemTimeAsFileTime(&Time);
    if (Cases[i].Asked != ONLINE)
        Flags |= CERT_CHAIN_REVOCATION_CHECK_CACHE_ONLY;

    if (Decode(Cases[i].Leaf, Data, sizeof(Data), &Size))
        Leaf = CertCreateCertificateContext(X509_ASN_ENCODING, Data, Size);
    if (!Leaf || !CertCreateCertificateChainEngine(&Config, &Engine) ||
        !CertGetCertificateChain(Engine, Leaf, Cases[i].Asked == TIME ? &Time : NULL, Store, &Para.Para, Flags, NULL, &Chain))
    {
        Chain = NULL;
    }
    ok(Chain != NULL && Chain->rgpChain[0]->cElement == 3, "%s: no chain of 3, error %lx\n", Cases[i].Name, GetLastError());
    if (Chain && Chain->rgpChain[0]->cElement == 3)
    {
        PCERT_CHAIN_ELEMENT *Element = Chain->rgpChain[0]->rgpElement;

        ok((Element[0]->TrustStatus.dwErrorStatus & (OFFLINE | REVOKED)) == Cases[i].LeafStatus,
           "%s: leaf status %lx, not %lx\n", Cases[i].Name, Element[0]->TrustStatus.dwErrorStatus, Cases[i].LeafStatus);
        ok((Element[1]->TrustStatus.dwErrorStatus & (OFFLINE | REVOKED)) == Cases[i].CaStatus,
           "%s: CA status %lx, not %lx\n", Cases[i].Name, Element[1]->TrustStatus.dwErrorStatus, Cases[i].CaStatus);
        ok((Chain->TrustStatus.dwErrorStatus & (OFFLINE | REVOKED)) == (Cases[i].LeafStatus | Cases[i].CaStatus),
           "%s: chain status %lx\n", Cases[i].Name, Chain->TrustStatus.dwErrorStatus);
        ok((Requests != Before) == (Cases[i].Asked == ONLINE && Cases[i].Leaf == cs_leaf_ocsp), "%s: %ld requests\n", Cases[i].Name, Requests - Before);

        memset(&SslPara, 0, sizeof(SslPara));
        SslPara.cbSize = sizeof(SslPara);
        SslPara.dwAuthType = AUTHTYPE_SERVER;
        SslPara.pwszServerName = (LPWSTR)L"host.test";
        memset(&Policy, 0, sizeof(Policy));
        Policy.cbSize = sizeof(Policy);
        Policy.dwFlags = CERT_CHAIN_POLICY_ALLOW_UNKNOWN_CA_FLAG;
        Policy.pvExtraPolicyPara = &SslPara;
        memset(&Status, 0, sizeof(Status));
        Status.cbSize = sizeof(Status);
        Status.dwError = 0xdeadbeef;
        Ret = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, Chain, &Policy, &Status);
        ok(Ret && Status.dwError == Cases[i].SslError && Status.lElementIndex == Cases[i].SslElement,
           "%s: SSL policy returned %d, error %lx, element %ld, not error %lx, element %ld\n", Cases[i].Name, Ret,
           Status.dwError, Status.lElementIndex, Cases[i].SslError, Cases[i].SslElement);

        /* The flags for an unknown status do not ignore an offline certificate, unless the root is unknown too */
        if (Cases[i].SslError == CRYPT_E_REVOCATION_OFFLINE)
        {
            static const DWORD Ignore[] = { CERT_CHAIN_POLICY_IGNORE_END_REV_UNKNOWN_FLAG,
                                            CERT_CHAIN_POLICY_IGNORE_CA_REV_UNKNOWN_FLAG, ALL_UNKNOWN };
            int j;

            for (j = 0; j < _countof(Ignore); j++)
            {
                BOOL Ignored = Ignore[j] == ALL_UNKNOWN && Cases[i].Root == UNTRUSTED;

                Policy.dwFlags = CERT_CHAIN_POLICY_ALLOW_UNKNOWN_CA_FLAG | Ignore[j];
                Status.dwError = 0xdeadbeef;
                Ret = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, Chain, &Policy, &Status);
                ok(Ret && Status.dwError == (Ignored ? 0 : CRYPT_E_REVOCATION_OFFLINE),
                   "%s, flags %lx: SSL policy returned %d, error %lx\n", Cases[i].Name, Policy.dwFlags, Ret, Status.dwError);
            }
        }
    }

    if (Chain)
        CertFreeCertificateChain(Chain);
    if (Leaf)
        CertFreeCertificateContext(Leaf);
    if (Engine)
        CertFreeCertificateChainEngine(Engine);
    CertCloseStore(Roots, 0);
    CertCloseStore(Store, 0);
}

/* ReactOS: a program that asks without a chain is not told that a certificate is good either, it is told of a revoked one */
static void TestDirect(void)
{
    static const struct
    {
        const char *Name, *Cert, *Issuer, *Crl;
        DWORD Error;
    } Direct[] =
    {
        { "good leaf",  cs_leaf, cs_ca,   cs_crl_ca,      CRYPT_E_REVOCATION_OFFLINE },
        { "revoked CA", cs_ca,   cs_root, cs_crl_root_ca, CRYPT_E_REVOKED },
    };
    static const DWORD Flags[] = { 0, CERT_VERIFY_CACHE_ONLY_BASED_REVOCATION };
    BYTE Data[2048];
    DWORD Size;
    int i, j;

    for (i = 0; i < _countof(Direct); i++)
    {
        HCERTSTORE Store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
        PCCERT_CONTEXT Cert = NULL, Issuer = NULL;

        AddCrl(Store, Direct[i].Crl);
        if (Decode(Direct[i].Cert, Data, sizeof(Data), &Size))
            Cert = CertCreateCertificateContext(X509_ASN_ENCODING, Data, Size);
        if (Decode(Direct[i].Issuer, Data, sizeof(Data), &Size))
            Issuer = CertCreateCertificateContext(X509_ASN_ENCODING, Data, Size);
        ok(Cert != NULL && Issuer != NULL, "%s: no certificates\n", Direct[i].Name);
        for (j = 0; Cert && Issuer && j < _countof(Flags); j++)
        {
            CERT_REVOCATION_PARA Para = { sizeof(Para), Issuer, 0, NULL, Store };
            CERT_REVOCATION_STATUS Status = { sizeof(Status) };
            BOOL Ret = CertVerifyRevocation(X509_ASN_ENCODING, CERT_CONTEXT_REVOCATION_TYPE, 1, (PVOID *)&Cert, Flags[j],
                                            &Para, &Status);

            ok(!Ret && Status.dwError == Direct[i].Error, "%s, flags %lx: returned %d, error %lx, not %lx\n", Direct[i].Name,
               Flags[j], Ret, Status.dwError, Direct[i].Error);
        }
        if (Cert)
            CertFreeCertificateContext(Cert);
        if (Issuer)
            CertFreeCertificateContext(Issuer);
        CertCloseStore(Store, 0);
    }
}

static PCCERT_CONTEXT Context(const char *Text)
{
    BYTE Data[2048];
    DWORD Size;

    if (!Text || !Decode(Text, Data, sizeof(Data), &Size))
        return NULL;
    return CertCreateCertificateContext(X509_ASN_ENCODING, Data, Size);
}

/* A direct call with the flags of a chain. The store has the CRLs of all issuers, and the intermediate has revoked the leaf.
   ReactOS: not measured. A CRL of the issuer that the caller gives tells nothing of a certificate from another one */
static void TestDirectChain(void)
{
    static const struct
    {
        const char *Name, *Cert, *Cert2, *Issuer;
        DWORD Error;
    } Direct[] =
    {
        { "leaf and CA, issuer of the CA", cs_pair_leaf, cs_pair_ca, cs_pair_root, CRYPT_E_REVOCATION_OFFLINE },
        { "leaf, issuer of the CA",        cs_pair_leaf, NULL,       cs_pair_root, CRYPT_E_REVOCATION_OFFLINE },
        { "leaf, issuer of the same name", cs_pair_leaf, NULL,       cs_pair_same, CRYPT_E_REVOCATION_OFFLINE },
        { "leaf, its issuer",              cs_pair_leaf, NULL,       cs_pair_ca,   CRYPT_E_REVOKED },
    };
    HCERTSTORE Store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
    int i;

    AddCrl(Store, cs_pair_crl_root);
    AddCrl(Store, cs_pair_crl_ca);
    AddCrl(Store, cs_pair_crl_same);
    for (i = 0; i < _countof(Direct); i++)
    {
        PCCERT_CONTEXT Certs[2] = { Context(Direct[i].Cert), Context(Direct[i].Cert2) }, Issuer = Context(Direct[i].Issuer);
        CERT_REVOCATION_PARA Para = { sizeof(Para), Issuer, 0, NULL, Store };
        CERT_REVOCATION_STATUS Status = { sizeof(Status) };
        BOOL Ret;

        ok(Certs[0] && Issuer && !Certs[1] == !Direct[i].Cert2, "%s: no certificates\n", Direct[i].Name);
        Ret = CertVerifyRevocation(X509_ASN_ENCODING, CERT_CONTEXT_REVOCATION_TYPE, Certs[1] ? 2 : 1, (PVOID *)Certs,
                                   CERT_VERIFY_REV_CHAIN_FLAG | CERT_VERIFY_CACHE_ONLY_BASED_REVOCATION, &Para, &Status);
        ok(!Ret && Status.dwError == Direct[i].Error && !Status.dwIndex, "%s: returned %d, error %lx, index %lu, not %lx\n",
           Direct[i].Name, Ret, Status.dwError, Status.dwIndex, Direct[i].Error);
        CertFreeCertificateContext(Certs[0]);
        CertFreeCertificateContext(Certs[1]);
        CertFreeCertificateContext(Issuer);
    }
    CertCloseStore(Store, 0);
}

START_TEST(ChainSources)
{
    SOCKET Listener = INVALID_SOCKET;
    struct sockaddr_in Address;
    HANDLE Thread = NULL;
    WSADATA WsaData;
    int i;

    if (!WSAStartup(MAKEWORD(2, 2), &WsaData))
        Listener = socket(AF_INET, SOCK_STREAM, 0);
    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_port = htons(FIXTURE_PORT);
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (Listener != INVALID_SOCKET && !bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) &&
        !listen(Listener, 5))
    {
        Thread = CreateThread(NULL, 0, Responder, (PVOID)Listener, 0, NULL);
    }
    ok(Thread != NULL, "no responder on port %d, error %d\n", FIXTURE_PORT, WSAGetLastError());

    for (i = 0; i < _countof(Cases); i++)
    {
        if (Thread || Cases[i].Asked != ONLINE)
            TestCase(i);
    }

    TestDirect();
    TestDirectChain();

    closesocket(Listener);
    if (Thread)
    {
        WaitForSingleObject(Thread, 10000);
        CloseHandle(Thread);
    }
    WSACleanup();
}
