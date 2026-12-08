/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WinVerifyTrust of a PE file whose signature's content is not an SpcIndirectDataContent
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The Authenticode signature of a file is a PKCS #7 signed message whose content type is SpcIndirectData: that
 * content holds the digest of the file. The test signs, with its own throwaway key and self-signed certificate, a
 * message whose content type is another type that crypt32 can decode (basic constraints), puts it into a copy of
 * its own executable as the Authenticode signature, and checks that WinVerifyTrust fails with a bad digest: such a
 * signature says nothing about the file. (The exact status of Windows for this case is not measured.)
 */

#include <apitest.h>
#include <winuser.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <imagehlp.h>

#ifndef TRUST_E_BAD_DIGEST
#define TRUST_E_BAD_DIGEST ((HRESULT)0x80096010L)
#endif
#ifndef TRUST_E_NOSIGNATURE
#define TRUST_E_NOSIGNATURE ((HRESULT)0x800B0100L)
#endif

static LONG Verify(const WCHAR *Path)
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

    wsprintfW(Container, L"InnerContentType%08lx", GetTickCount());
    if (!CryptAcquireContextW(&Prov, Container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET))
        return NULL;
    if (CryptGenKey(Prov, AT_SIGNATURE, 2048 << 16, &Key))
        CryptDestroyKey(Key);
    if (CertStrToNameW(X509_ASN_ENCODING, L"CN=Inner content type test", CERT_X500_NAME_STR, NULL, NULL, &Name.cbData, NULL) &&
        (Name.pbData = HeapAlloc(GetProcessHeap(), 0, Name.cbData)) &&
        CertStrToNameW(X509_ASN_ENCODING, L"CN=Inner content type test", CERT_X500_NAME_STR, NULL, Name.pbData,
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

START_TEST(InnerContentType)
{
    CERT_BASIC_CONSTRAINTS2_INFO Constraints = { FALSE, FALSE, 0 };
    BYTE Content[64], *Msg;
    DWORD ContentLen = sizeof(Content), MsgLen = 0, Index, Size;
    WCHAR Self[MAX_PATH], Temp[MAX_PATH], Path[MAX_PATH];
    WIN_CERTIFICATE *Cert;
    HANDLE File;
    BOOL Ret;
    LONG Res;

    GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    GetTempPathW(ARRAYSIZE(Temp), Temp);
    wsprintfW(Path, L"%lsinnercontent-%lx.exe", Temp, GetCurrentProcessId());
    ok(CopyFileW(Self, Path, FALSE), "copy failed, error %lu\n", GetLastError());
    Res = Verify(Path);
    ok(Res == TRUST_E_NOSIGNATURE, "unsigned copy: 0x%08lx\n", Res);

    /* the content: basic constraints, a type crypt32 decodes, signed correctly */
    Ret = CryptEncodeObject(X509_ASN_ENCODING, szOID_BASIC_CONSTRAINTS2, &Constraints, Content, &ContentLen);
    ok(Ret, "encode failed, error 0x%08lx\n", GetLastError());
    Msg = Ret ? SignedMessage(szOID_BASIC_CONSTRAINTS2, Content, ContentLen, &MsgLen) : NULL;
    if (!Msg)
    {
        skip("no signed message\n");
        DeleteFileW(Path);
        return;
    }

    Size = (FIELD_OFFSET(WIN_CERTIFICATE, bCertificate) + MsgLen + 7) & ~7;
    Cert = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    Cert->dwLength = Size;
    Cert->wRevision = WIN_CERT_REVISION_2_0;
    Cert->wCertificateType = WIN_CERT_TYPE_PKCS_SIGNED_DATA;
    memcpy(Cert->bCertificate, Msg, MsgLen);
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "open failed, error %lu\n", GetLastError());
    Ret = ImageAddCertificate(File, Cert, &Index);
    ok(Ret, "ImageAddCertificate failed, error %lu\n", GetLastError());
    CloseHandle(File);

    /* the signature is good, but its content is no digest of the file */
    if (Ret)
    {
        Res = Verify(Path);
        ok(Res == TRUST_E_BAD_DIGEST, "content type basic constraints: 0x%08lx\n", Res);
    }

    HeapFree(GetProcessHeap(), 0, Cert);
    HeapFree(GetProcessHeap(), 0, Msg);
    ok(DeleteFileW(Path), "delete failed, error %lu\n", GetLastError());
}
