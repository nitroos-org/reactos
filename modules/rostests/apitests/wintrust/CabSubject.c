/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WinVerifyTrust of a CAB file signed with the CAB data type
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A cabinet file carries its Authenticode signature in a block after the headers and the signed content names the CAB
 * data type. The test builds a minimal cabinet file with a signature made with its own throwaway key and self-signed
 * certificate, and reads, before the verification state is closed, the error of the object step of the provider: the
 * data type belongs to the subject, so the step must not fail with TRUST_E_BAD_DIGEST. Nothing more is asserted about
 * the step: this cabinet is not one that every implementation accepts as signed, and the digest of a cabinet is not
 * compared here. The certificate chain is the test's own and untrusted, so the overall result is a failure. Nothing of
 * any vendor is used and no certificate store is written.
 */

#include <apitest.h>
#include <winuser.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>

#ifndef TRUST_E_BAD_DIGEST
#define TRUST_E_BAD_DIGEST ((HRESULT)0x80096010L)
#endif
#ifndef TRUST_E_NOSIGNATURE
#define TRUST_E_NOSIGNATURE ((HRESULT)0x800B0100L)
#endif

/* The result of WinVerifyTrust and, read before the state is closed, the error of the object step */
static LONG Verify(const WCHAR *Path, DWORD *ObjStep)
{
    GUID Action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_FILE_INFO FileInfo = { sizeof(FileInfo), Path };
    WINTRUST_DATA Data = { sizeof(Data) };
    LONG Ret;

    Data.dwUIChoice = WTD_UI_NONE;
    Data.fdwRevocationChecks = WTD_REVOKE_NONE;
    Data.dwUnionChoice = WTD_CHOICE_FILE;
    Data.pFile = &FileInfo;
    Data.dwStateAction = WTD_STATEACTION_VERIFY;
    Ret = WinVerifyTrust(INVALID_HANDLE_VALUE, &Action, &Data);
    if (ObjStep)
    {
        CRYPT_PROVIDER_DATA *Prov = WTHelperProvDataFromStateData(Data.hWVTStateData);

        *ObjStep = Prov && Prov->padwTrustStepErrors ? Prov->padwTrustStepErrors[TRUSTERROR_STEP_FINAL_OBJPROV] : 0xdeadbeef;
    }
    Data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(INVALID_HANDLE_VALUE, &Action, &Data);
    return Ret;
}

/* A signed message of CONTENT (of type CONTENT_TYPE), signed with a new key and a self-signed certificate */
static BYTE *SignedMessage(const char *ContentType, const BYTE *Content, DWORD ContentLen, DWORD *Len)
{
    WCHAR Container[64];
    HCRYPTPROV Prov;
    HCRYPTKEY Key;
    CERT_NAME_BLOB Name = { 0 };
    CRYPT_KEY_PROV_INFO KeyProv = { 0 };
    const CERT_CONTEXT *Cert = NULL;
    CMSG_SIGNER_ENCODE_INFO Signer = { sizeof(Signer) };
    CMSG_SIGNED_ENCODE_INFO Info = { sizeof(Info) };
    CERT_BLOB CertBlob;
    HCRYPTMSG Msg = NULL;
    BYTE *Out = NULL;

    wsprintfW(Container, L"CabSubject%08lx", GetTickCount());
    if (!CryptAcquireContextW(&Prov, Container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET))
        return NULL;
    if (CryptGenKey(Prov, AT_SIGNATURE, 2048 << 16, &Key))
        CryptDestroyKey(Key);
    if (CertStrToNameW(X509_ASN_ENCODING, L"CN=Pe subject test", CERT_X500_NAME_STR, NULL, NULL, &Name.cbData, NULL) &&
        (Name.pbData = HeapAlloc(GetProcessHeap(), 0, Name.cbData)) &&
        CertStrToNameW(X509_ASN_ENCODING, L"CN=Pe subject test", CERT_X500_NAME_STR, NULL, Name.pbData,
                       &Name.cbData, NULL))
    {
        KeyProv.pwszContainerName = Container;
        KeyProv.pwszProvName = (LPWSTR)MS_ENH_RSA_AES_PROV_W;
        KeyProv.dwProvType = PROV_RSA_AES;
        KeyProv.dwKeySpec = AT_SIGNATURE;
        Cert = CertCreateSelfSignCertificate(Prov, &Name, 0, &KeyProv, NULL, NULL, NULL, NULL);
    }
    ok(Cert != NULL, "no certificate, error 0x%08lx\n", GetLastError());
    if (Cert)
    {
        Signer.pCertInfo = Cert->pCertInfo;
        Signer.hCryptProv = Prov;
        Signer.dwKeySpec = AT_SIGNATURE;
        Signer.HashAlgorithm.pszObjId = (LPSTR)szOID_NIST_sha256;
        CertBlob.cbData = Cert->cbCertEncoded;
        CertBlob.pbData = Cert->pbCertEncoded;
        Info.cSigners = 1;
        Info.rgSigners = &Signer;
        Info.cCertEncoded = 1;
        Info.rgCertEncoded = &CertBlob;
        Msg = CryptMsgOpenToEncode(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, CMSG_SIGNED, &Info, (LPSTR)ContentType,
                                   NULL);
        if (Msg && CryptMsgUpdate(Msg, Content, ContentLen, TRUE) &&
            CryptMsgGetParam(Msg, CMSG_CONTENT_PARAM, 0, NULL, Len) && (Out = HeapAlloc(GetProcessHeap(), 0, *Len)) &&
            !CryptMsgGetParam(Msg, CMSG_CONTENT_PARAM, 0, Out, Len))
        {
            HeapFree(GetProcessHeap(), 0, Out);
            Out = NULL;
        }
        ok(Out != NULL, "no signed message, error 0x%08lx\n", GetLastError());
        if (Msg)
            CryptMsgClose(Msg);
        CertFreeCertificateContext(Cert);
    }
    HeapFree(GetProcessHeap(), 0, Name.pbData);
    CryptReleaseContext(Prov, 0);
    CryptAcquireContextW(&Prov, Container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
    return Out;
}

static void WriteLE(BYTE *p, DWORD v, int n)
{
    int i;
    for (i = 0; i < n; i++)
        p[i] = (BYTE)(v >> (8 * i));
}

static BYTE *IndirectContent(const char *DataType, DWORD *Len)
{
    static BYTE Empty[] = { 0x30, 0x00 };
    static BYTE Digest[20] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20 };
    SPC_INDIRECT_DATA_CONTENT Content = { 0 };
    BYTE *Der = NULL;

    Content.Data.pszObjId = (LPSTR)DataType;
    Content.Data.Value.cbData = sizeof(Empty);
    Content.Data.Value.pbData = Empty;
    Content.DigestAlgorithm.pszObjId = (LPSTR)szOID_OIWSEC_sha1;
    Content.Digest.cbData = sizeof(Digest);
    Content.Digest.pbData = Digest;
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, SPC_INDIRECT_DATA_CONTENT_STRUCT, &Content, CRYPT_ENCODE_ALLOC_FLAG, NULL,
                             &Der, Len))
        return NULL;
    return Der;
}

/* A cabinet file without folders or files, with the reserved header area of a signed cabinet and the message after it */
static void CheckCab(const BYTE *Msg, DWORD MsgLen)
{
    WCHAR Temp[MAX_PATH], Path[MAX_PATH];
    BYTE Head[52] = { 'M', 'S', 'C', 'F' };
    HANDLE File;
    DWORD Written, Step = 0;
    LONG Res;

    WriteLE(Head + 0x08, sizeof(Head) + MsgLen, 4);       /* cbCabinet */
    WriteLE(Head + 0x10, sizeof(Head), 4);                /* coffFiles */
    Head[0x18] = 3;                                       /* version 1.3 */
    Head[0x19] = 1;
    WriteLE(Head + 0x1E, 4, 2);                           /* cfhdrRESERVE_PRESENT */
    WriteLE(Head + 0x24, 12, 2);                          /* cbCFHeader */
    WriteLE(Head + 0x28 + 2, 0x10, 2);
    WriteLE(Head + 0x28 + 4, sizeof(Head), 4);            /* where the signature starts */
    WriteLE(Head + 0x28 + 8, MsgLen, 4);                  /* and its size */
    GetTempPathW(ARRAYSIZE(Temp), Temp);
    wsprintfW(Path, L"%lscabsubject-%lx.cab", Temp, GetCurrentProcessId());
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "create failed, error %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    ok(WriteFile(File, Head, sizeof(Head), &Written, NULL) && WriteFile(File, Msg, MsgLen, &Written, NULL), "write failed\n");
    CloseHandle(File);

    Res = Verify(Path, &Step);
    ok(Res != 0, "the cabinet verified (0x%08lx)\n", Res);
    ok(Step != TRUST_E_BAD_DIGEST, "the object step refused a cabinet with the CAB data type: 0x%08lx\n", Step);
    ok(DeleteFileW(Path), "delete failed, error %lu\n", GetLastError());
}

START_TEST(CabSubject)
{
    DWORD ContentLen = 0, MsgLen = 0;
    BYTE *Content = IndirectContent(SPC_CAB_DATA_OBJID, &ContentLen), *Msg;

    ok(Content != NULL, "no content, error 0x%08lx\n", GetLastError());
    if (!Content)
        return;
    Msg = SignedMessage(SPC_INDIRECT_DATA_OBJID, Content, ContentLen, &MsgLen);
    if (Msg)
    {
        CheckCab(Msg, MsgLen);
        HeapFree(GetProcessHeap(), 0, Msg);
    }
    else
        skip("no signed message\n");
    LocalFree(Content);
}
