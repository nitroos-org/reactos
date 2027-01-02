/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Object identifiers without content in certificates
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * An object identifier of length zero is decoded to an empty string. It equals no other identifier, so a certificate
 * with one has the status of a certificate with an identifier that is not known. Everything is made in memory, nothing
 * is retrieved.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>
#include <stdio.h>

#define ENCODING (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)

typedef struct { BYTE Size, Data[40]; } ENCODED;

/* Each has an identifier without content and, where there is room for two, 1.2.3 */
static const ENCODED Oid        = { 2,  { 0x06, 0x00 } };
static const ENCODED OidKnown   = { 4,  { 0x06, 0x02, 0x2a, 0x03 } };
static const ENCODED Policies   = { 12, { 0x30, 0x0a, 0x30, 0x02, 0x06, 0x00, 0x30, 0x04, 0x06, 0x02, 0x2a, 0x03 } };
static const ENCODED PoliciesKnown = { 8, { 0x30, 0x06, 0x30, 0x04, 0x06, 0x02, 0x2a, 0x03 } };
static const ENCODED Qualifier  = { 14, { 0x30, 0x0c, 0x30, 0x0a, 0x06, 0x02, 0x2a, 0x03, 0x30, 0x04, 0x30, 0x02, 0x06, 0x00 } };
static const ENCODED Mappings   = { 10, { 0x30, 0x08, 0x30, 0x06, 0x06, 0x00, 0x06, 0x02, 0x2a, 0x03 } };
static const ENCODED Usages     = { 8,  { 0x30, 0x06, 0x06, 0x00, 0x06, 0x02, 0x2a, 0x03 } };
static const ENCODED Access     = { 18, { 0x30, 0x10, 0x30, 0x05, 0x06, 0x00, 0x86, 0x01, 'a',
                                          0x30, 0x07, 0x06, 0x02, 0x2a, 0x03, 0x86, 0x01, 'b' } };
static const ENCODED Extensions = { 18, { 0x30, 0x10, 0x30, 0x05, 0x06, 0x00, 0x04, 0x01, 'a',
                                          0x30, 0x07, 0x06, 0x02, 0x2a, 0x03, 0x04, 0x01, 'b' } };
static const ENCODED Attribute  = { 6,  { 0x30, 0x04, 0x06, 0x00, 0x31, 0x00 } };
static const ENCODED PublicKey  = { 11, { 0x30, 0x09, 0x30, 0x04, 0x06, 0x00, 0x05, 0x00, 0x03, 0x01, 0x00 } };
static const ENCODED Name       = { 13, { 0x30, 0x0b, 0x31, 0x09, 0x30, 0x07, 0x06, 0x00, 0x13, 0x03, 'a', 'b', 'c' } };
/* Nothing and server authentication */
static const ENCODED ServerUsages = { 14, { 0x30, 0x0c, 0x06, 0x00, 0x06, 0x08, 0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x03, 0x01 } };

static HCRYPTPROV g_Prov;
static ULONG_PTR g_Key[256];

#define ok_oid(Value, Expected) \
    ok((Value) && !strcmp((Value), (Expected)), "The identifier is %s, expected '%s'\n", wine_dbgstr_a(Value), (Expected))

/* Decodes into a buffer of exactly the size that is asked for */
static void *Decode(PCSTR Type, const ENCODED *Encoded)
{
    DWORD Size = 0, Needed, i;
    BYTE *Buffer;
    BOOL Ret;

    Ret = CryptDecodeObjectEx(ENCODING, Type, Encoded->Data, Encoded->Size, 0, NULL, NULL, &Size);
    ok(Ret && Size, "The size: %lx\n", GetLastError());
    if (!Ret || !Size)
        return NULL;
    Needed = Size;
    Buffer = HeapAlloc(GetProcessHeap(), 0, Needed + 16);
    if (!Buffer)
        return NULL;
    memset(Buffer, 0xcc, Needed + 16);
    Size = Needed - 1;
    SetLastError(0xdeadbeef);
    Ret = CryptDecodeObjectEx(ENCODING, Type, Encoded->Data, Encoded->Size, 0, NULL, Buffer, &Size);
    ok(!Ret && GetLastError() == ERROR_MORE_DATA, "One byte less: %d, %lx\n", Ret, GetLastError());
    ok(Size == Needed, "The size is %lu, expected %lu\n", Size, Needed);
    Size = Needed;
    Ret = CryptDecodeObjectEx(ENCODING, Type, Encoded->Data, Encoded->Size, 0, NULL, Buffer, &Size);
    ok(Ret, "Cannot decode: %lx\n", GetLastError());
    for (i = 0; i < 16; i++)
        if (Buffer[Needed + i] != 0xcc)
            break;
    ok(i == 16, "Byte %lu behind the buffer is written\n", i);
    if (Ret)
        return Buffer;
    HeapFree(GetProcessHeap(), 0, Buffer);
    return NULL;
}

static void TestDecode(void)
{
    void *Data;

    if ((Data = Decode(X509_OBJECT_IDENTIFIER, &Oid)))
    {
        ok_oid(*(PSTR *)Data, "");
        HeapFree(GetProcessHeap(), 0, Data);
    }
    if ((Data = Decode(X509_OBJECT_IDENTIFIER, &OidKnown)))
    {
        ok_oid(*(PSTR *)Data, "1.2.3");
        HeapFree(GetProcessHeap(), 0, Data);
    }
    if ((Data = Decode(X509_CERT_POLICIES, &Policies)))
    {
        PCERT_POLICIES_INFO Info = Data;

        ok(Info->cPolicyInfo == 2, "%lu policies\n", Info->cPolicyInfo);
        ok_oid(Info->rgPolicyInfo[0].pszPolicyIdentifier, "");
        ok_oid(Info->rgPolicyInfo[1].pszPolicyIdentifier, "1.2.3");
        HeapFree(GetProcessHeap(), 0, Data);
    }
    if ((Data = Decode(X509_CERT_POLICIES, &Qualifier)))
    {
        PCERT_POLICIES_INFO Info = Data;

        ok(Info->cPolicyInfo == 1 && Info->rgPolicyInfo[0].cPolicyQualifier == 1, "No qualifier\n");
        ok_oid(Info->rgPolicyInfo[0].pszPolicyIdentifier, "1.2.3");
        if (Info->rgPolicyInfo[0].cPolicyQualifier == 1)
            ok_oid(Info->rgPolicyInfo[0].rgPolicyQualifier[0].pszPolicyQualifierId, "");
        HeapFree(GetProcessHeap(), 0, Data);
    }
    if ((Data = Decode(X509_POLICY_MAPPINGS, &Mappings)))
    {
        PCERT_POLICY_MAPPINGS_INFO Info = Data;

        ok(Info->cPolicyMapping == 1, "%lu mappings\n", Info->cPolicyMapping);
        ok_oid(Info->rgPolicyMapping[0].pszIssuerDomainPolicy, "");
        ok_oid(Info->rgPolicyMapping[0].pszSubjectDomainPolicy, "1.2.3");
        HeapFree(GetProcessHeap(), 0, Data);
    }
    if ((Data = Decode(X509_ENHANCED_KEY_USAGE, &Usages)))
    {
        PCERT_ENHKEY_USAGE Info = Data;

        ok(Info->cUsageIdentifier == 2, "%lu usages\n", Info->cUsageIdentifier);
        ok_oid(Info->rgpszUsageIdentifier[0], "");
        ok_oid(Info->rgpszUsageIdentifier[1], "1.2.3");
        HeapFree(GetProcessHeap(), 0, Data);
    }
    if ((Data = Decode(X509_AUTHORITY_INFO_ACCESS, &Access)))
    {
        PCERT_AUTHORITY_INFO_ACCESS Info = Data;

        ok(Info->cAccDescr == 2, "%lu descriptions\n", Info->cAccDescr);
        ok_oid(Info->rgAccDescr[0].pszAccessMethod, "");
        ok(!wcscmp(Info->rgAccDescr[0].AccessLocation.pwszURL, L"a"), "Another first location\n");
        ok_oid(Info->rgAccDescr[1].pszAccessMethod, "1.2.3");
        ok(!wcscmp(Info->rgAccDescr[1].AccessLocation.pwszURL, L"b"), "Another second location\n");
        HeapFree(GetProcessHeap(), 0, Data);
    }
    if ((Data = Decode(X509_EXTENSIONS, &Extensions)))
    {
        PCERT_EXTENSIONS Info = Data;

        ok(Info->cExtension == 2, "%lu extensions\n", Info->cExtension);
        ok_oid(Info->rgExtension[0].pszObjId, "");
        ok(Info->rgExtension[0].Value.cbData == 1 && *Info->rgExtension[0].Value.pbData == 'a', "Another first value\n");
        ok_oid(Info->rgExtension[1].pszObjId, "1.2.3");
        ok(Info->rgExtension[1].Value.cbData == 1 && *Info->rgExtension[1].Value.pbData == 'b', "Another second value\n");
        ok(CertFindExtension("1.2.3", Info->cExtension, Info->rgExtension) == &Info->rgExtension[1], "Another extension is found\n");
        ok(!CertFindExtension(szOID_KEY_USAGE, Info->cExtension, Info->rgExtension), "An extension is found\n");
        HeapFree(GetProcessHeap(), 0, Data);
    }
}

/* What was decoded is encoded, or refused, as with no identifier */
static void TestEncode(void)
{
    BYTE Encoded[32];
    WCHAR Text[16];
    CERT_NAME_BLOB Blob = { Name.Size, (PBYTE)Name.Data };
    DWORD Size = sizeof(Encoded);
    void *Data;
    BOOL Ret;

    if ((Data = Decode(X509_PUBLIC_KEY_INFO, &PublicKey)))
    {
        ok_oid(((PCERT_PUBLIC_KEY_INFO)Data)->Algorithm.pszObjId, "");
        Ret = CryptEncodeObject(ENCODING, X509_PUBLIC_KEY_INFO, Data, Encoded, &Size);
        ok(Ret, "Cannot encode the key: %lx\n", GetLastError());
        ok(Ret && Size == PublicKey.Size && !memcmp(Encoded, PublicKey.Data, Size), "The key is encoded to %lu other bytes\n", Size);
        HeapFree(GetProcessHeap(), 0, Data);
    }
    if ((Data = Decode(PKCS_ATTRIBUTE, &Attribute)))
    {
        ok_oid(((PCRYPT_ATTRIBUTE)Data)->pszObjId, "");
        Size = sizeof(Encoded);
        SetLastError(0xdeadbeef);
        Ret = CryptEncodeObject(ENCODING, PKCS_ATTRIBUTE, Data, Encoded, &Size);
        ok(!Ret && GetLastError() == E_INVALIDARG, "The attribute is encoded: %d, %lx\n", Ret, GetLastError());
        HeapFree(GetProcessHeap(), 0, Data);
    }
    if ((Data = Decode(X509_POLICY_MAPPINGS, &Mappings)))
    {
        Size = sizeof(Encoded);
        SetLastError(0xdeadbeef);
        Ret = CryptEncodeObject(ENCODING, X509_POLICY_MAPPINGS, Data, Encoded, &Size);
        ok(!Ret && GetLastError() == E_INVALIDARG, "The mapping is encoded: %d, %lx\n", Ret, GetLastError());
        HeapFree(GetProcessHeap(), 0, Data);
    }
    Size = CertNameToStrW(X509_ASN_ENCODING, &Blob, CERT_OID_NAME_STR, Text, ARRAYSIZE(Text));
    ok(Size == 4 && !wcscmp(Text, L"abc"), "The name has %lu characters: %s\n", Size, wine_dbgstr_w(Text));
}

static PCCERT_CONTEXT MakeCert(PCSTR Name, PCSTR Issuer, CERT_EXTENSION *Extensions, DWORD Count)
{
    static BYTE Serial = 0;
    BYTE Subject[64], IssuerName[64], Encoded[2048];
    CERT_INFO Info = { CERT_V3 };
    CRYPT_ALGORITHM_IDENTIFIER Algorithm = { (PSTR)szOID_RSA_SHA256RSA };
    DWORD Size = sizeof(Encoded);
    SYSTEMTIME Time;

    Serial++;
    Info.SerialNumber.cbData = 1;
    Info.SerialNumber.pbData = &Serial;
    Info.SignatureAlgorithm = Algorithm;
    Info.Subject.cbData = sizeof(Subject);
    Info.Subject.pbData = Subject;
    Info.Issuer.cbData = sizeof(IssuerName);
    Info.Issuer.pbData = IssuerName;
    GetSystemTime(&Time);
    Time.wDay = 1;
    Time.wYear--;
    SystemTimeToFileTime(&Time, &Info.NotBefore);
    Time.wYear += 3;
    SystemTimeToFileTime(&Time, &Info.NotAfter);
    Info.SubjectPublicKeyInfo = *(PCERT_PUBLIC_KEY_INFO)g_Key;
    Info.cExtension = Count;
    Info.rgExtension = Extensions;
    if (!CertStrToNameA(X509_ASN_ENCODING, Name, CERT_X500_NAME_STR, NULL, Subject, &Info.Subject.cbData, NULL) ||
        !CertStrToNameA(X509_ASN_ENCODING, Issuer, CERT_X500_NAME_STR, NULL, IssuerName, &Info.Issuer.cbData, NULL) ||
        !CryptSignAndEncodeCertificate(g_Prov, AT_SIGNATURE, X509_ASN_ENCODING, X509_CERT_TO_BE_SIGNED, &Info, &Algorithm,
                                       NULL, Encoded, &Size))
    {
        return NULL;
    }
    return CertCreateCertificateContext(X509_ASN_ENCODING, Encoded, Size);
}

/* A message for a certificate whose key has no algorithm is encrypted with RSA */
static void TestEnvelope(void)
{
    static const BYTE Rsa[] = { 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01 };
    PCERT_PUBLIC_KEY_INFO Key = (PCERT_PUBLIC_KEY_INFO)g_Key;
    CMSG_ENVELOPED_ENCODE_INFO Info = { sizeof(Info) };
    PSTR KeyId = Key->Algorithm.pszObjId;
    PCCERT_CONTEXT Cert;
    BYTE Message[2048];
    DWORD Size = sizeof(Message), i;
    HCRYPTMSG Msg;
    BOOL Ret;

    Key->Algorithm.pszObjId = (PSTR)"";
    Cert = MakeCert("CN=EmptyObjectId key", "CN=EmptyObjectId key", NULL, 0);
    Key->Algorithm.pszObjId = KeyId;
    ok(Cert != NULL, "Cannot make the certificate: %lx\n", GetLastError());
    if (!Cert)
        return;
    ok_oid(Cert->pCertInfo->SubjectPublicKeyInfo.Algorithm.pszObjId, "");
    Info.ContentEncryptionAlgorithm.pszObjId = (PSTR)szOID_RSA_DES_EDE3_CBC;
    Info.cRecipients = 1;
    Info.rgpRecipientCert = (PCERT_INFO *)&Cert->pCertInfo;
    Msg = CryptMsgOpenToEncode(ENCODING, 0, CMSG_ENVELOPED, &Info, NULL, NULL);
    ok(Msg != NULL, "CryptMsgOpenToEncode: %lx\n", GetLastError());
    if (Msg)
    {
        Ret = CryptMsgUpdate(Msg, (const BYTE *)"text", 4, TRUE);
        ok(Ret, "CryptMsgUpdate: %lx\n", GetLastError());
        Ret = Ret && CryptMsgGetParam(Msg, CMSG_CONTENT_PARAM, 0, Message, &Size);
        ok(Ret, "CryptMsgGetParam: %lx\n", GetLastError());
        if (Ret)
        {
            for (i = 0; i + sizeof(Rsa) <= Size; i++)
                if (!memcmp(Message + i, Rsa, sizeof(Rsa)))
                    break;
            ok(i + sizeof(Rsa) <= Size, "The key is not encrypted with RSA\n");
        }
        CryptMsgClose(Msg);
    }
    CertFreeCertificateContext(Cert);
}

static CERT_EXTENSION Extension(PCSTR Id, BOOL Critical, const ENCODED *Value)
{
    CERT_EXTENSION Result = { (PSTR)Id, Critical, { Value->Size, (PBYTE)Value->Data } };
    return Result;
}

static const ENCODED Ca  = { 5, { 0x30, 0x03, 0x01, 0x01, 0xff } };
static const ENCODED End = { 2, { 0x30, 0x00 } };

/* The status of a chain for server authentication, its CA has POLICY and its end has the other extensions */
static DWORD ChainStatus(const ENCODED *Policy, const ENCODED *Usage, PCSTR Id, BOOL Critical, PCCERT_CONTEXT *EndCert)
{
    CERT_EXTENSION CaExtensions[2], EndExtensions[4];
    PSTR Server = (PSTR)szOID_PKIX_KP_SERVER_AUTH;
    HCERTSTORE Roots = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
    HCERTSTORE Others = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
    CERT_CHAIN_ENGINE_CONFIG Config = { sizeof(Config) };
    CERT_CHAIN_PARA Para = { sizeof(Para) };
    PCCERT_CHAIN_CONTEXT Chain = NULL;
    HCERTCHAINENGINE Engine = NULL;
    PCCERT_CONTEXT Certs[3];
    DWORD Status = ~0ul, i;
    BOOL Ret;

    CaExtensions[0] = Extension(szOID_BASIC_CONSTRAINTS2, TRUE, &Ca);
    CaExtensions[1] = Extension(szOID_CERT_POLICIES, FALSE, Policy);
    EndExtensions[0] = Extension(szOID_BASIC_CONSTRAINTS2, TRUE, &End);
    EndExtensions[1] = Extension(szOID_ENHANCED_KEY_USAGE, FALSE, Usage);
    EndExtensions[2] = Extension(szOID_AUTHORITY_INFO_ACCESS, FALSE, &Access);
    EndExtensions[3] = Extension(Id, Critical, &End);
    Certs[2] = MakeCert("CN=EmptyObjectId root", "CN=EmptyObjectId root", CaExtensions, 1);
    Certs[1] = MakeCert("CN=EmptyObjectId CA", "CN=EmptyObjectId root", CaExtensions, 2);
    Certs[0] = MakeCert("CN=EmptyObjectId end", "CN=EmptyObjectId CA", EndExtensions, 4);
    ok(Certs[0] && Certs[1] && Certs[2], "Cannot make the certificates: %lx\n", GetLastError());
    if (Certs[0] && Certs[1] && Certs[2])
    {
        ok(Certs[0]->pCertInfo->cExtension == 4, "%lu extensions\n", Certs[0]->pCertInfo->cExtension);
        ok_oid(Certs[0]->pCertInfo->rgExtension[3].pszObjId, Id);
        CertAddCertificateContextToStore(Roots, Certs[2], CERT_STORE_ADD_ALWAYS, NULL);
        CertAddCertificateContextToStore(Others, Certs[1], CERT_STORE_ADD_ALWAYS, NULL);
        Config.hExclusiveRoot = Roots;
        Config.dwFlags = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL;
        Para.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
        Para.RequestedUsage.Usage.cUsageIdentifier = 1;
        Para.RequestedUsage.Usage.rgpszUsageIdentifier = &Server;
        Ret = CertCreateCertificateChainEngine(&Config, &Engine);
        ok(Ret, "CertCreateCertificateChainEngine: %lx\n", GetLastError());
        Ret = Ret && CertGetCertificateChain(Engine, Certs[0], NULL, Others, &Para, CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL, NULL, &Chain);
        ok(Ret, "CertGetCertificateChain: %lx\n", GetLastError());
        if (Ret)
        {
            ok(Chain->rgpChain[0]->cElement == 3, "%lu elements\n", Chain->rgpChain[0]->cElement);
            Status = Chain->TrustStatus.dwErrorStatus;
            CertFreeCertificateChain(Chain);
        }
        if (Engine)
            CertFreeCertificateChainEngine(Engine);
    }
    if (EndCert && Certs[0])
        *EndCert = CertDuplicateCertificateContext(Certs[0]);
    for (i = 0; i < 3; i++)
        if (Certs[i])
            CertFreeCertificateContext(Certs[i]);
    CertCloseStore(Roots, 0);
    CertCloseStore(Others, 0);
    return Status;
}

static void TestFormat(PCCERT_CONTEXT Cert, PCSTR Id)
{
    CERT_EXTENSION *Found = CertFindExtension(Id, Cert->pCertInfo->cExtension, Cert->pCertInfo->rgExtension);
    WCHAR Text[512];
    DWORD Size = sizeof(Text);

    ok(Found != NULL, "No extension %s\n", Id);
    if (!Found)
        return;
    Text[0] = 0;
    ok(CryptFormatObject(X509_ASN_ENCODING, 0, 0, NULL, Id, Found->Value.pbData, Found->Value.cbData, Text, &Size),
       "CryptFormatObject(%s): %lx\n", Id, GetLastError());
    ok(wcsstr(Text, L"()") != NULL, "No empty identifier in %s\n", wine_dbgstr_w(Text));
}

/* The functions that read the identifiers of a certificate */
static void TestReaders(PCCERT_CONTEXT Cert)
{
    BOOL (WINAPI *pGetUrl)(LPCSTR, LPVOID, DWORD, PCRYPT_URL_ARRAY, DWORD *, PCRYPT_URL_INFO, DWORD *, LPVOID);
    ULONG_PTR Buffer[64];
    PCERT_ENHKEY_USAGE Usage = (PCERT_ENHKEY_USAGE)Buffer;
    PSTR Oids[32], Two[2] = { (PSTR)"", (PSTR)szOID_PKIX_KP_SERVER_AUTH };
    CERT_ENHKEY_USAGE Property = { 2, Two };
    CERT_REVOCATION_STATUS Status = { sizeof(Status) };
    DWORD Size = sizeof(Buffer);
    HMODULE Module;
    int Count = 0;
    BOOL Ret;

    Ret = CertGetEnhancedKeyUsage(Cert, CERT_FIND_EXT_ONLY_ENHKEY_USAGE_FLAG, Usage, &Size);
    ok(Ret, "CertGetEnhancedKeyUsage: %lx\n", GetLastError());
    if (Ret)
    {
        ok(Usage->cUsageIdentifier == 2, "%lu usages\n", Usage->cUsageIdentifier);
        ok_oid(Usage->rgpszUsageIdentifier[0], "");
        ok_oid(Usage->rgpszUsageIdentifier[1], szOID_PKIX_KP_SERVER_AUTH);
    }
    Size = sizeof(Oids);
    Ret = CertGetValidUsages(1, &Cert, &Count, Oids, &Size);
    ok(Ret && Count == 2, "CertGetValidUsages: %d, %d usages, %lx\n", Ret, Count, GetLastError());

    ok(CertSetEnhancedKeyUsage(Cert, &Property), "CertSetEnhancedKeyUsage: %lx\n", GetLastError());
    ok(CertAddEnhancedKeyUsageIdentifier(Cert, "1.2.3"), "CertAddEnhancedKeyUsageIdentifier: %lx\n", GetLastError());
    Size = sizeof(Buffer);
    Ret = CertGetEnhancedKeyUsage(Cert, CERT_FIND_PROP_ONLY_ENHKEY_USAGE_FLAG, Usage, &Size);
    ok(Ret && Usage->cUsageIdentifier == 3, "The property: %lx\n", GetLastError());
    ok(CertRemoveEnhancedKeyUsageIdentifier(Cert, "1.2.3"), "CertRemoveEnhancedKeyUsageIdentifier: %lx\n", GetLastError());
    Size = sizeof(Buffer);
    Ret = CertGetEnhancedKeyUsage(Cert, CERT_FIND_PROP_ONLY_ENHKEY_USAGE_FLAG, Usage, &Size);
    ok(Ret && Usage->cUsageIdentifier == 2, "The property: %lx\n", GetLastError());

    TestFormat(Cert, szOID_ENHANCED_KEY_USAGE);
    TestFormat(Cert, szOID_AUTHORITY_INFO_ACCESS);

    Module = LoadLibraryW(L"cryptnet.dll");
    pGetUrl = Module ? (void *)GetProcAddress(Module, "CryptGetObjectUrl") : NULL;
    ok(pGetUrl != NULL, "No CryptGetObjectUrl\n");
    if (pGetUrl)
    {
        PCRYPT_URL_ARRAY Urls = (PCRYPT_URL_ARRAY)Buffer;

        Size = sizeof(Buffer);
        Urls->cUrl = ~0ul;
        Ret = pGetUrl(URL_OID_CERTIFICATE_ISSUER, (void *)Cert, CRYPT_GET_URL_FROM_EXTENSION, Urls, &Size, NULL, NULL, NULL);
        ok(Ret && !Urls->cUrl, "CryptGetObjectUrl: %d, %lu URLs, %lx\n", Ret, Urls->cUrl, GetLastError());
    }
    if (Module)
        FreeLibrary(Module);
    /* No method of the certificate is one that a revocation check knows */
    Ret = CertVerifyRevocation(X509_ASN_ENCODING, CERT_CONTEXT_REVOCATION_TYPE, 1, (void **)&Cert, 0, NULL, &Status);
    ok(!Ret && Status.dwError == CRYPT_E_NO_REVOCATION_CHECK, "CertVerifyRevocation: %d, %lx\n", Ret, Status.dwError);
}

static void TestChains(void)
{
    PCCERT_CONTEXT Cert = NULL;
    DWORD Known, Status;

    Known = ChainStatus(&PoliciesKnown, &ServerUsages, "1.2.3", FALSE, NULL);
    ok(!(Known & (CERT_TRUST_IS_NOT_VALID_FOR_USAGE | CERT_TRUST_IS_NOT_SIGNATURE_VALID)), "The status is %lx\n", Known);
    Status = ChainStatus(&Policies, &ServerUsages, "", FALSE, &Cert);
    ok(Status == Known, "The status is %lx, expected %lx\n", Status, Known);
    if (Cert)
    {
        TestReaders(Cert);
        CertFreeCertificateContext(Cert);
    }
    Known = ChainStatus(&PoliciesKnown, &Usages, "1.2.3", TRUE, NULL);
    ok(Known & CERT_TRUST_IS_NOT_VALID_FOR_USAGE, "The status is %lx\n", Known);
    ok(Known & CERT_TRUST_HAS_NOT_SUPPORTED_CRITICAL_EXT, "The status is %lx\n", Known);
    Status = ChainStatus(&Policies, &Usages, "", TRUE, NULL);
    ok(Status == Known, "The status is %lx, expected %lx\n", Status, Known);
}

START_TEST(EmptyObjectId)
{
    DWORD Size = sizeof(g_Key);
    HCRYPTKEY Key;

    if (!is_reactos())
    {
        skip("Object identifiers without content are not measured on Windows\n");
        return;
    }
    TestDecode();
    TestEncode();
    if (!CryptAcquireContextW(&g_Prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) ||
        !CryptGenKey(g_Prov, AT_SIGNATURE, 2048 << 16, &Key))
    {
        skip("Cannot make a key: %lx\n", GetLastError());
        return;
    }
    CryptDestroyKey(Key);
    if (CryptExportPublicKeyInfo(g_Prov, AT_SIGNATURE, X509_ASN_ENCODING, (PCERT_PUBLIC_KEY_INFO)g_Key, &Size))
    {
        TestEnvelope();
        TestChains();
    }
    else
        ok(0, "CryptExportPublicKeyInfo: %lx\n", GetLastError());
    CryptReleaseContext(g_Prov, 0);
}
