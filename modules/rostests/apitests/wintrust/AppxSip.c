/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the subject interface package of app packages (.appx/.msix): recognise, sign, verify, tamper
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The test builds its own small packages (a payload file, a manifest, a block map and the content types; in the
 * forms a packaging tool writes: zip64 end records and data descriptors, deflated footprint files, or the plain
 * form), generates its own key and self-signed certificate (never a real key), signs the packages with SignerSign
 * through the SIP, and checks WinVerifyTrust: unsigned = TRUST_E_NOSIGNATURE; signed with the root not trusted =
 * the same status as a PE file signed with the same certificate; signed with the root trusted = success; any changed
 * byte the signature covers = TRUST_E_BAD_DIGEST; a zip that is not a package, or a truncated or broken container =
 * TRUST_E_SUBJECT_FORM_UNKNOWN. Where the status Windows returns for a case is not documented, the expectation
 * says so (VERIFY ON ORACLE). Measured on Windows 10 19045 with a hand-made package: unsigned 0x800B0100, last
 * bytes cut, directory offset or entry count changed, signature part without PKCX or not the last part 0x800B0003,
 * bytes appended after the end record or a payload byte changed 0x80096010.
 */

#include <apitest.h>
#include <stdio.h>
#include <winuser.h>
#include <wincrypt.h>
#include <winioctl.h>
#include <wintrust.h>
#include <softpub.h>
#include <mssip.h>
#include <wine/mssign.h>
#include <zlib.h>

#define SIGNER_SUBJECT_FILE_VALUE 1

#ifndef CERT_E_UNTRUSTEDROOT
#define CERT_E_UNTRUSTEDROOT ((HRESULT)0x800B0109L)
#endif
#ifndef CERT_E_CHAINING
#define CERT_E_CHAINING ((HRESULT)0x800B010AL)
#endif
#ifndef TRUST_E_BAD_DIGEST
#define TRUST_E_BAD_DIGEST ((HRESULT)0x80096010L)
#endif
#ifndef TRUST_E_NOSIGNATURE
#define TRUST_E_NOSIGNATURE ((HRESULT)0x800B0100L)
#endif
#ifndef TRUST_E_SUBJECT_FORM_UNKNOWN
#define TRUST_E_SUBJECT_FORM_UNKNOWN ((HRESULT)0x800B0003L)
#endif

typedef HRESULT (WINAPI *PFN_SignerSign)(SIGNER_SUBJECT_INFO *, SIGNER_CERT *, SIGNER_SIGNATURE_INFO *,
                                         SIGNER_PROVIDER_INFO *, LPCWSTR, PCRYPT_ATTRIBUTES, void *);

static PFN_SignerSign pSignerSign;
static WCHAR Container[64];
static const CERT_CONTEXT *TestCert;
static HCERTSTORE TestStore;
static WCHAR Dir[MAX_PATH];

static const GUID PackageSubject = { 0x0ac5df4b, 0xce07, 0x4de2, { 0xb7, 0x6e, 0x23, 0xc8, 0x39, 0xa0, 0x9f, 0xd1 } };
static const GUID BundleSubject = { 0x0f5f58b3, 0xaade, 0x4b9a, { 0xa4, 0x34, 0x95, 0x74, 0x2d, 0x92, 0xec, 0xeb } };

/* ---- packages ---- */

enum { FORM_PLAIN = 0, FORM_ZIP64 = 1, FORM_DESCRIPTOR = 2, FORM_DEFLATE = 4, FORM_TOOL = 7 };

typedef struct
{
    const char *Name;
    const BYTE *Data;
    DWORD Len;
} PART;

typedef struct
{
    BYTE *Data;
    DWORD Len, Cap;
    /* where things are: the local header and the data of each part, the directory */
    DWORD Header[16], DataOffset[16], DataLen[16];
    DWORD DirOffset, End64Offset;
} PACKAGE;

static void Add(PACKAGE *Pkg, const void *Data, DWORD Len)
{
    if (Pkg->Len + Len > Pkg->Cap)
    {
        DWORD Cap = max(Pkg->Cap * 2, Pkg->Len + Len + 4096);
        Pkg->Data = Pkg->Data ? HeapReAlloc(GetProcessHeap(), 0, Pkg->Data, Cap) : HeapAlloc(GetProcessHeap(), 0, Cap);
        Pkg->Cap = Cap;
    }
    memcpy(Pkg->Data + Pkg->Len, Data, Len);
    Pkg->Len += Len;
}

static void Add16(PACKAGE *Pkg, WORD v)
{
    Add(Pkg, &v, 2);
}

static void Add32(PACKAGE *Pkg, DWORD v)
{
    Add(Pkg, &v, 4);
}

static void Add64(PACKAGE *Pkg, ULONGLONG v)
{
    Add(Pkg, &v, 8);
}

static DWORD Deflate(const BYTE *In, DWORD Len, BYTE *Out, DWORD Cap)
{
    z_stream z;
    DWORD Done;

    memset(&z, 0, sizeof(z));
    if (deflateInit2(&z, Z_BEST_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return 0;
    z.next_in = (Bytef *)In;
    z.avail_in = Len;
    z.next_out = Out;
    z.avail_out = Cap;
    Done = deflate(&z, Z_FINISH) == Z_STREAM_END ? Cap - z.avail_out : 0;
    deflateEnd(&z);
    return Done;
}

static BOOL IsFootprint(const char *Name)
{
    return !strcmp(Name, "[Content_Types].xml") || !strcmp(Name, "AppxBlockMap.xml") ||
           !strcmp(Name, "AppxManifest.xml") || !strncmp(Name, "AppxMetadata/", 13);
}

/* A zip of the parts, in the given form. */
static void BuildPackage(PACKAGE *Pkg, const PART *Parts, DWORD Count, DWORD Form)
{
    static BYTE Packed[16][8192];
    DWORD PackedLen[16], Crc[16], i, DirSize;
    WORD Method[16], Flags = (Form & FORM_DESCRIPTOR) ? 8 : 0, Version = (Form & FORM_ZIP64) ? 45 : 20;

    memset(Pkg, 0, sizeof(*Pkg));
    for (i = 0; i < Count; i++)
    {
        Crc[i] = crc32(0, Parts[i].Data, Parts[i].Len);
        Method[i] = 0;
        PackedLen[i] = 0;
        if ((Form & FORM_DEFLATE) && IsFootprint(Parts[i].Name) &&
            (PackedLen[i] = Deflate(Parts[i].Data, Parts[i].Len, Packed[i], sizeof(Packed[i]))))
            Method[i] = 8;
        if (!Method[i])
            PackedLen[i] = Parts[i].Len;

        Pkg->Header[i] = Pkg->Len;
        Add(Pkg, "PK\3\4", 4);
        Add16(Pkg, Version);
        Add16(Pkg, Flags);
        Add16(Pkg, Method[i]);
        Add16(Pkg, 0x6000);
        Add16(Pkg, 0x5988);
        Add32(Pkg, Flags ? 0 : Crc[i]);
        Add32(Pkg, Flags ? 0 : PackedLen[i]);
        Add32(Pkg, Flags ? 0 : Parts[i].Len);
        Add16(Pkg, (WORD)strlen(Parts[i].Name));
        Add16(Pkg, 0);
        Add(Pkg, Parts[i].Name, strlen(Parts[i].Name));
        Pkg->DataOffset[i] = Pkg->Len;
        Pkg->DataLen[i] = PackedLen[i];
        /* stored parts are taken as they are: a part may be larger than the deflate buffer */
        Add(Pkg, Method[i] ? Packed[i] : Parts[i].Data, PackedLen[i]);
        if (Flags)
        {
            Add(Pkg, "PK\7\x08", 4);
            Add32(Pkg, Crc[i]);
            if (Form & FORM_ZIP64)
            {
                Add64(Pkg, PackedLen[i]);
                Add64(Pkg, Parts[i].Len);
            }
            else
            {
                Add32(Pkg, PackedLen[i]);
                Add32(Pkg, Parts[i].Len);
            }
        }
    }
    Pkg->DirOffset = Pkg->Len;
    for (i = 0; i < Count; i++)
    {
        Add(Pkg, "PK\1\2", 4);
        Add16(Pkg, Version);
        Add16(Pkg, Version);
        Add16(Pkg, Flags);
        Add16(Pkg, Method[i]);
        Add16(Pkg, 0x6000);
        Add16(Pkg, 0x5988);
        Add32(Pkg, Crc[i]);
        Add32(Pkg, PackedLen[i]);
        Add32(Pkg, Parts[i].Len);
        Add16(Pkg, (WORD)strlen(Parts[i].Name));
        Add16(Pkg, 0);
        Add16(Pkg, 0);
        Add16(Pkg, 0);
        Add16(Pkg, 0);
        Add32(Pkg, 0);
        Add32(Pkg, Pkg->Header[i]);
        Add(Pkg, Parts[i].Name, strlen(Parts[i].Name));
    }
    DirSize = Pkg->Len - Pkg->DirOffset;
    if (Form & FORM_ZIP64)
    {
        Pkg->End64Offset = Pkg->Len;
        Add(Pkg, "PK\6\6", 4);
        Add64(Pkg, 44);
        Add16(Pkg, 45);
        Add16(Pkg, 45);
        Add32(Pkg, 0);
        Add32(Pkg, 0);
        Add64(Pkg, Count);
        Add64(Pkg, Count);
        Add64(Pkg, DirSize);
        Add64(Pkg, Pkg->DirOffset);
        Add(Pkg, "PK\6\7", 4);
        Add32(Pkg, 0);
        Add64(Pkg, Pkg->End64Offset);
        Add32(Pkg, 1);
        /* the classic record says that the values are in the zip64 record */
        Add(Pkg, "PK\5\6", 4);
        Add16(Pkg, 0xffff);
        Add16(Pkg, 0xffff);
        Add16(Pkg, 0xffff);
        Add16(Pkg, 0xffff);
        Add32(Pkg, 0xffffffff);
        Add32(Pkg, 0xffffffff);
        Add16(Pkg, 0);
    }
    else
    {
        Add(Pkg, "PK\5\6", 4);
        Add16(Pkg, 0);
        Add16(Pkg, 0);
        Add16(Pkg, (WORD)Count);
        Add16(Pkg, (WORD)Count);
        Add32(Pkg, DirSize);
        Add32(Pkg, Pkg->DirOffset);
        Add16(Pkg, 0);
    }
}

static void FreePackage(PACKAGE *Pkg)
{
    HeapFree(GetProcessHeap(), 0, Pkg->Data);
    memset(Pkg, 0, sizeof(*Pkg));
}

static BOOL WriteData(const WCHAR *Path, const BYTE *Data, DWORD Len)
{
    HANDLE File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD Written = 0;

    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(File, Data, Len, &Written, NULL);
    CloseHandle(File);
    return Written == Len;
}

static BYTE *ReadData(const WCHAR *Path, DWORD *Len)
{
    HANDLE File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    BYTE *Data = NULL;
    DWORD Read = 0;

    *Len = 0;
    if (File == INVALID_HANDLE_VALUE)
        return NULL;
    *Len = GetFileSize(File, NULL);
    Data = HeapAlloc(GetProcessHeap(), 0, *Len + 1);
    if (Data)
        ReadFile(File, Data, *Len, &Read, NULL);
    CloseHandle(File);
    if (Read != *Len)
    {
        HeapFree(GetProcessHeap(), 0, Data);
        return NULL;
    }
    return Data;
}

/* The content of the test package */
static const char ContentTypes[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n"
    "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
    "<Default Extension=\"txt\" ContentType=\"text/plain\"/>"
    "<Override PartName=\"/AppxManifest.xml\" ContentType=\"application/vnd.ms-appx.manifest+xml\"/>"
    "<Override PartName=\"/AppxBlockMap.xml\" ContentType=\"application/vnd.ms-appx.blockmap+xml\"/>"
    "<Override PartName=\"/AppxSignature.p7x\" ContentType=\"application/vnd.ms-appx.signature\"/>"
    "<Override PartName=\"/AppxMetadata/CodeIntegrity.cat\" ContentType=\"application/vnd.ms-pkiseccat\"/>"
    "</Types>";
static const char Manifest[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n"
    "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\">"
    "<Identity Name=\"NitroOS.AppxSipTest\" Publisher=\"CN=Appx apitest signer\" Version=\"1.0.0.0\"/>"
    "<Properties><DisplayName>Appx SIP test</DisplayName><PublisherDisplayName>apitest</PublisherDisplayName>"
    "<Logo>hello.txt</Logo></Properties></Package>";
static const char Hello[] = "Hello from a test package of the appx SIP test. This is the payload file.\r\n";
static const char BundleManifest[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n"
    "<Bundle xmlns=\"http://schemas.microsoft.com/appx/2013/bundle\" SchemaVersion=\"5.0\">"
    "<Identity Name=\"NitroOS.AppxSipTest\" Publisher=\"CN=Appx apitest signer\" Version=\"1.0.0.0\"/></Bundle>";
static const BYTE CodeIntegrity[] = { 0x30, 0x03, 0x02, 0x01, 0x00, 'n', 'o', 't', ' ', 'a', ' ', 'c', 'a', 't' };

static char BlockMap[2048];

/* the base64 of the SHA-256 of DATA */
static void Sha256Base64(const void *Data, DWORD Len, char *Base64, DWORD B64Len)
{
    HCRYPTPROV Prov;
    HCRYPTHASH Hash;
    BYTE Digest[32];
    DWORD DigestLen = sizeof(Digest);

    memset(Digest, 0, sizeof(Digest));
    if (CryptAcquireContextW(&Prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
    {
        if (CryptCreateHash(Prov, CALG_SHA_256, 0, 0, &Hash))
        {
            CryptHashData(Hash, Data, Len, 0);
            CryptGetHashParam(Hash, HP_HASHVAL, Digest, &DigestLen, 0);
            CryptDestroyHash(Hash);
        }
        CryptReleaseContext(Prov, 0);
    }
    if (!CryptBinaryToStringA(Digest, sizeof(Digest), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, Base64, &B64Len))
        strcpy(Base64, "?");
}

/* A block map as a packaging tool writes it: the SHA-256 of the one block of the payload, of the manifest and of
 * the bundle manifest (listed for the bundle form of the test; the package forms do not have it), and the size of
 * each one's local header (30 bytes and the name). HASH_METHOD and MANIFEST_HASH replace the right values when
 * given, to make wrong block maps. */
static void MakeBlockMapWith(const char *HashMethod, const char *ManifestHash, const char *ManifestName)
{
    char Payload[64], Manifest64[64], Bundle64[64];

    Sha256Base64(Hello, sizeof(Hello) - 1, Payload, sizeof(Payload));
    Sha256Base64(Manifest, sizeof(Manifest) - 1, Manifest64, sizeof(Manifest64));
    Sha256Base64(BundleManifest, sizeof(BundleManifest) - 1, Bundle64, sizeof(Bundle64));
    sprintf(BlockMap,
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n"
            "<BlockMap xmlns=\"http://schemas.microsoft.com/appx/2010/blockmap\" HashMethod=\"%s\">"
            "<File Name=\"hello.txt\" Size=\"%u\" LfhSize=\"39\"><Block Hash=\"%s\"/></File>"
            "<File Name=\"%s\" Size=\"%u\" LfhSize=\"46\"><Block Hash=\"%s\"/></File>"
            "<File Name=\"AppxMetadata\\AppxBundleManifest.xml\" Size=\"%u\" LfhSize=\"65\"><Block Hash=\"%s\"/></File>"
            "</BlockMap>",
            HashMethod ? HashMethod : "http://www.w3.org/2001/04/xmlenc#sha256", (unsigned)(sizeof(Hello) - 1),
            Payload, ManifestName ? ManifestName : "AppxManifest.xml", (unsigned)(sizeof(Manifest) - 1),
            ManifestHash ? ManifestHash : Manifest64, (unsigned)(sizeof(BundleManifest) - 1), Bundle64);
}

static void MakeBlockMap(void)
{
    MakeBlockMapWith(NULL, NULL, NULL);
}

enum { P_HELLO, P_MANIFEST, P_BLOCKMAP, P_TYPES, P_EXTRA };

/* hello.txt, AppxManifest.xml, AppxBlockMap.xml, [Content_Types].xml and an optional extra part */
static DWORD StandardParts(PART *Parts, const char *ExtraName, const void *Extra, DWORD ExtraLen)
{
    Parts[P_HELLO].Name = "hello.txt";
    Parts[P_HELLO].Data = (const BYTE *)Hello;
    Parts[P_HELLO].Len = sizeof(Hello) - 1;
    Parts[P_MANIFEST].Name = "AppxManifest.xml";
    Parts[P_MANIFEST].Data = (const BYTE *)Manifest;
    Parts[P_MANIFEST].Len = sizeof(Manifest) - 1;
    Parts[P_BLOCKMAP].Name = "AppxBlockMap.xml";
    Parts[P_BLOCKMAP].Data = (const BYTE *)BlockMap;
    Parts[P_BLOCKMAP].Len = strlen(BlockMap);
    Parts[P_TYPES].Name = "[Content_Types].xml";
    Parts[P_TYPES].Data = (const BYTE *)ContentTypes;
    Parts[P_TYPES].Len = sizeof(ContentTypes) - 1;
    if (!ExtraName)
        return 4;
    /* the metadata parts sit in front of the block map, like a packaging tool puts them */
    Parts[P_EXTRA] = Parts[P_TYPES];
    Parts[P_TYPES] = Parts[P_BLOCKMAP];
    Parts[P_BLOCKMAP] = Parts[P_MANIFEST];
    Parts[P_MANIFEST].Name = ExtraName;
    Parts[P_MANIFEST].Data = Extra;
    Parts[P_MANIFEST].Len = ExtraLen;
    return 5;
}

/* ---- signing and verifying ---- */

static BOOL MakeCertificate(void)
{
    CRYPT_KEY_PROV_INFO KeyProv = { Container, (LPWSTR)MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, 0, 0, NULL, AT_SIGNATURE };
    CRYPT_ALGORITHM_IDENTIFIER SigAlg = { (LPSTR)szOID_RSA_SHA256RSA, { 0, NULL } };
    CERT_NAME_BLOB Name = { 0 };
    SYSTEMTIME Start, End;
    HCRYPTPROV Prov;
    HCRYPTKEY Key = 0;
    BOOL Ret;

    wsprintfW(Container, L"AppxSipApitest%08lx", GetTickCount());
    Ret = CryptAcquireContextW(&Prov, Container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET);
    ok(Ret, "CryptAcquireContext failed, error 0x%08lx\n", GetLastError());
    if (!Ret)
        return FALSE;
    Ret = CryptGenKey(Prov, AT_SIGNATURE, (2048 << 16), &Key);
    ok(Ret, "CryptGenKey failed, error 0x%08lx\n", GetLastError());
    if (Ret)
        CryptDestroyKey(Key);
    Ret = Ret && CertStrToNameW(X509_ASN_ENCODING, L"CN=Appx apitest signer", CERT_X500_NAME_STR, NULL, NULL, &Name.cbData, NULL) &&
          (Name.pbData = HeapAlloc(GetProcessHeap(), 0, Name.cbData)) &&
          CertStrToNameW(X509_ASN_ENCODING, L"CN=Appx apitest signer", CERT_X500_NAME_STR, NULL, Name.pbData, &Name.cbData, NULL);
    ok(Ret, "CertStrToName failed, error 0x%08lx\n", GetLastError());
    if (Ret)
    {
        GetSystemTime(&Start);
        End = Start;
        End.wYear += 2;
        TestCert = CertCreateSelfSignCertificate(Prov, &Name, 0, &KeyProv, &SigAlg, &Start, &End, NULL);
        ok(TestCert != NULL, "CertCreateSelfSignCertificate failed, error 0x%08lx\n", GetLastError());
    }
    HeapFree(GetProcessHeap(), 0, Name.pbData);
    CryptReleaseContext(Prov, 0);
    if (!TestCert)
        return FALSE;
    TestStore = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
    CertAddCertificateContextToStore(TestStore, TestCert, CERT_STORE_ADD_ALWAYS, NULL);
    return TRUE;
}

static void FreeCertificate(void)
{
    HCRYPTPROV Prov;

    if (TestCert)
        CertFreeCertificateContext(TestCert);
    if (TestStore)
        CertCloseStore(TestStore, 0);
    CryptAcquireContextW(&Prov, Container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
}

static HRESULT SignFile(const WCHAR *Path, ALG_ID Alg)
{
    SIGNER_FILE_INFO FileInfo = { sizeof(FileInfo), Path, NULL };
    DWORD Index = 0;
    SIGNER_SUBJECT_INFO Subject = { sizeof(Subject), &Index, SIGNER_SUBJECT_FILE_VALUE, { &FileInfo } };
    SIGNER_CERT_STORE_INFO StoreInfo = { sizeof(StoreInfo), TestCert, SIGNER_CERT_POLICY_CHAIN, TestStore };
    SIGNER_CERT Cert = { sizeof(Cert), SIGNER_CERT_STORE, { (const WCHAR *)&StoreInfo }, NULL };
    SIGNER_ATTR_AUTHCODE AuthCode = { sizeof(AuthCode), FALSE, FALSE, L"Appx apitest", NULL };
    SIGNER_SIGNATURE_INFO Sig = { sizeof(Sig), Alg, SIGNER_AUTHCODE_ATTR, { &AuthCode }, NULL, NULL };

    Cert.pCertStoreInfo = &StoreInfo;
    return pSignerSign(&Subject, &Cert, &Sig, NULL, NULL, NULL, NULL);
}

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

/* While a bundle is tested, the .msix names below become .msixbundle: the name decides the kind (Windows 10) */
static BOOL BundleNames;

static void MakePath(WCHAR *Path, const WCHAR *Name)
{
    DWORD Len = wcslen(Name);

    wsprintfW(Path, L"%ls\\%ls%ls", Dir, Name,
              (BundleNames && Len >= 5 && !wcscmp(Name + Len - 5, L".msix")) ? L"bundle" : L"");
}

/* Writes the package and signs it; returns the signed bytes */
static BYTE *MakeSigned(const PACKAGE *Pkg, const WCHAR *Name, DWORD *Len)
{
    WCHAR Path[MAX_PATH];
    HRESULT hr;

    MakePath(Path, Name);
    if (!WriteData(Path, Pkg->Data, Pkg->Len))
    {
        skip("cannot write %ls\n", Path);
        return NULL;
    }
    hr = SignFile(Path, CALG_SHA_256);
    ok(hr == S_OK, "%ls: signing failed, 0x%08lx\n", Name, hr);
    if (hr != S_OK)
        return NULL;
    return ReadData(Path, Len);
}

/* Changes one byte of a copy of the signed package and verifies it */
static LONG VerifyChanged(const BYTE *Signed, DWORD Len, DWORD Offset, BYTE Xor, DWORD NewLen)
{
    WCHAR Path[MAX_PATH];
    BYTE *Copy = HeapAlloc(GetProcessHeap(), 0, Len + 64);
    LONG Res = -1;

    MakePath(Path, L"appx-changed.msix");
    if (!Copy)
        return Res;
    memcpy(Copy, Signed, Len);
    if (Offset < Len)
        Copy[Offset] ^= Xor;
    if (NewLen > Len)
        memset(Copy + Len, 0, NewLen - Len);
    if (WriteData(Path, Copy, NewLen))
        Res = Verify(Path);
    DeleteFileW(Path);
    HeapFree(GetProcessHeap(), 0, Copy);
    return Res;
}

/* the end of the directory in a signed package (the signature entry is the last one) */
static DWORD FindDirectory(const BYTE *Data, DWORD Len)
{
    DWORD i;

    for (i = Len - 22 + 1; i-- > 0;)
        if (!memcmp(Data + i, "PK\5\6", 4))
        {
            DWORD Offset = *(const DWORD *)(Data + i + 16);

            if (Offset == 0xffffffff && i >= 20 && !memcmp(Data + i - 20, "PK\6\7", 4))
                Offset = (DWORD)*(const ULONGLONG *)(Data + (DWORD)*(const ULONGLONG *)(Data + i - 12) + 48);
            return Offset;
        }
    return 0;
}

/* The signed package: good, every tampering case is a bad digest, structural damage is not a package */
static void TestForm(DWORD Form, const char *ExtraName, const void *Extra, DWORD ExtraLen, LONG PeStatus,
                     const char *What)
{
    PART Parts[8];
    PACKAGE Pkg;
    DWORD Count = StandardParts(Parts, ExtraName, Extra, ExtraLen), Len = 0, Dir;
    WCHAR Path[MAX_PATH];
    BYTE *Signed;
    LONG Res;
    int Types = ExtraName ? 4 : P_TYPES, Map = ExtraName ? 3 : P_BLOCKMAP;

    BuildPackage(&Pkg, Parts, Count, Form);
    MakePath(Path, L"appx-unsigned.msix");
    ok(WriteData(Path, Pkg.Data, Pkg.Len), "write failed\n");
    Res = Verify(Path);
    ok(Res == TRUST_E_NOSIGNATURE, "%s: unsigned package: 0x%08lx\n", What, Res);
    DeleteFileW(Path);

    Signed = MakeSigned(&Pkg, L"appx-signed.msix", &Len);
    if (!Signed)
    {
        FreePackage(&Pkg);
        return;
    }
    MakePath(Path, L"appx-signed.msix");
    Res = Verify(Path);
    ok(Res == PeStatus, "%s: signed package: 0x%08lx, a PE file with the same certificate gives 0x%08lx\n", What, Res,
       PeStatus);
    ok(Len > Pkg.Len, "%s: the signed package is not larger (%lu, %lu)\n", What, Len, Pkg.Len);
    Dir = FindDirectory(Signed, Len);
    ok(Dir > Pkg.DirOffset, "%s: directory at %lu\n", What, Dir);

    /* every part of what the signature covers */
    Res = VerifyChanged(Signed, Len, Pkg.DataOffset[P_HELLO] + 3, 0x20, Len);
    ok(Res == TRUST_E_BAD_DIGEST, "%s: payload byte: 0x%08lx\n", What, Res);
    /* the block map or the manifest changed: the block map no longer describes the manifest, not a package (as
     * measured on Windows: a block map or manifest changed after signing gives 0x800B0003) */
    Res = VerifyChanged(Signed, Len, Pkg.DataOffset[Map] + Pkg.DataLen[Map] / 2, 0x01, Len);
    ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "%s: block map byte: 0x%08lx\n", What, Res);
    if (!ExtraName)
    {
        Res = VerifyChanged(Signed, Len, Pkg.DataOffset[P_MANIFEST] + Pkg.DataLen[P_MANIFEST] / 2, 0x01, Len);
        ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "%s: manifest byte: 0x%08lx\n", What, Res);
    }
    Res = VerifyChanged(Signed, Len, Pkg.DataOffset[Types] + Pkg.DataLen[Types] / 2, 0x01, Len);
    ok(Res == TRUST_E_BAD_DIGEST, "%s: content types byte: 0x%08lx\n", What, Res);
    if (ExtraName)
    {
        /* the bundle manifest is described by the block map, the code integrity catalog only by the signature */
        LONG Expected = strstr(ExtraName, "BundleManifest") ? TRUST_E_SUBJECT_FORM_UNKNOWN : TRUST_E_BAD_DIGEST;

        Res = VerifyChanged(Signed, Len, Pkg.DataOffset[P_MANIFEST] + Pkg.DataLen[P_MANIFEST] / 2, 0x01, Len);
        ok(Res == Expected, "%s: %s byte: 0x%08lx\n", What, ExtraName, Res);
    }
    Res = VerifyChanged(Signed, Len, Pkg.Header[P_MANIFEST] + 10, 0x01, Len);
    ok(Res == TRUST_E_BAD_DIGEST, "%s: local header time: 0x%08lx\n", What, Res);
    Res = VerifyChanged(Signed, Len, Dir + 12, 0x01, Len);
    ok(Res == TRUST_E_BAD_DIGEST, "%s: directory entry time: 0x%08lx\n", What, Res);
    Res = VerifyChanged(Signed, Len, Dir + 38, 0x20, Len);
    ok(Res == TRUST_E_BAD_DIGEST, "%s: directory entry attributes: 0x%08lx\n", What, Res);
    if (Form & FORM_ZIP64)
    {
        /* the zip64 end record's version, at the same place after signing (it follows the directory) */
        DWORD i, End64 = 0;

        for (i = Len - 22 - 20 - 56 + 1; i-- > Dir;)
            if (!memcmp(Signed + i, "PK\6\6", 4)) { End64 = i; break; }
        ok(End64 != 0, "%s: no zip64 end record\n", What);
        if (End64)
        {
            Res = VerifyChanged(Signed, Len, End64 + 12, 0x01, Len);
            ok(Res == TRUST_E_BAD_DIGEST, "%s: zip64 end record version: 0x%08lx\n", What, Res);
        }
    }

    /* structural damage: not a package any more */
    Res = VerifyChanged(Signed, Len, Len, 0, Len - 10);
    ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "%s: last 10 bytes cut: 0x%08lx\n", What, Res);
    Res = VerifyChanged(Signed, Len, Len, 0, Len / 2);
    ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "%s: cut in half: 0x%08lx\n", What, Res);
    /* bytes after the end record: still a package, but they are not signed */
    Res = VerifyChanged(Signed, Len, Len, 0, Len + 7);
    ok(Res == TRUST_E_BAD_DIGEST, "%s: bytes after the end record: 0x%08lx\n", What, Res);
    Res = VerifyChanged(Signed, Len, Len, 0, Len + 10);
    ok(Res == TRUST_E_BAD_DIGEST, "%s: 10 bytes after the end record: 0x%08lx\n", What, Res);
    Res = VerifyChanged(Signed, Len, Len - 22 + 19, 0x40, Len);
    if (Form & FORM_ZIP64)
        /* the classic record's offset no longer says "in the zip64 record" nor repeats it */
        ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "%s: directory offset changed: 0x%08lx\n", What, Res);
    else
        ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "%s: directory offset outside the file: 0x%08lx\n", What, Res);

    /* the signature itself: a changed byte of the PKCS #7 (in the signature value at its end) is a bad signature,
     * a signature part without its PKCX header is not a package */
    Res = VerifyChanged(Signed, Len, Dir - 40, 0x01, Len);
    ok(Res != 0 && Res != PeStatus, "%s: signature byte: 0x%08lx\n", What, Res);
    {
        DWORD Sig = Pkg.DirOffset; /* the signature record starts where the unsigned directory was */

        ok(!memcmp(Signed + Sig, "PK\3\4", 4) && !memcmp(Signed + Sig + 30, "AppxSignature.p7x", 17),
           "%s: no signature record at %lu\n", What, Sig);
        Res = VerifyChanged(Signed, Len, Sig + 30 + 17 + 3, 0x01, Len);
        ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "%s: PKCX header: 0x%08lx\n", What, Res);
    }

    /* signing again replaces the signature and gives the same digests */
    {
        WCHAR Again[MAX_PATH];
        DWORD Len2 = 0;
        BYTE *Data2;
        HRESULT hr;

        MakePath(Again, L"appx-again.msix");
        WriteData(Again, Signed, Len);
        hr = SignFile(Again, CALG_SHA_256);
        ok(hr == S_OK, "%s: signing again failed, 0x%08lx\n", What, hr);
        Res = Verify(Again);
        ok(Res == PeStatus, "%s: signed again: 0x%08lx\n", What, Res);
        Data2 = ReadData(Again, &Len2);
        ok(Data2 && Len2 > Pkg.DirOffset, "%s: signed again: %lu bytes\n", What, Len2);
        if (Data2 && Len2 > Pkg.DirOffset)
        {
            ok(!memcmp(Data2, Signed, Pkg.DirOffset), "%s: the records changed\n", What);
            HeapFree(GetProcessHeap(), 0, Data2);
        }
        DeleteFileW(Again);
    }

    DeleteFileW(Path);
    HeapFree(GetProcessHeap(), 0, Signed);
    FreePackage(&Pkg);
}

/* The SIP functions themselves */
static void TestSip(void)
{
    PART Parts[8];
    PACKAGE Pkg;
    WCHAR Path[MAX_PATH], Zip[MAX_PATH];
    SIP_DISPATCH_INFO Sip = { sizeof(Sip) };
    SIP_SUBJECTINFO Info = { sizeof(Info) };
    BYTE Buffer[2048], Buffer2[2048];
    SIP_INDIRECT_DATA *Indirect = (SIP_INDIRECT_DATA *)Buffer, *Indirect2 = (SIP_INDIRECT_DATA *)Buffer2;
    DWORD Size, Count;
    HANDLE File;
    GUID Subject;
    BOOL Ret;

    Count = StandardParts(Parts, NULL, NULL, 0);
    BuildPackage(&Pkg, Parts, Count, FORM_TOOL);
    MakePath(Path, L"appx-sip.msix");
    ok(WriteData(Path, Pkg.Data, Pkg.Len), "write failed\n");

    /* a zip without a block map is not a package */
    {
        PACKAGE Plain;

        BuildPackage(&Plain, Parts, 2, FORM_PLAIN);
        MakePath(Zip, L"appx-plain.zip");
        ok(WriteData(Zip, Plain.Data, Plain.Len), "write failed\n");
        SetLastError(0xdeadbeef);
        Ret = CryptSIPRetrieveSubjectGuid(Zip, NULL, &Subject);
        ok(!Ret && GetLastError() == (DWORD)TRUST_E_SUBJECT_FORM_UNKNOWN, "plain zip: %d, error 0x%08lx\n", Ret,
           GetLastError());
        ok(Verify(Zip) == TRUST_E_SUBJECT_FORM_UNKNOWN, "plain zip: 0x%08lx\n", Verify(Zip));
        DeleteFileW(Zip);
        FreePackage(&Plain);
    }

    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "open failed\n");
    Ret = CryptSIPRetrieveSubjectGuid(Path, File, &Subject);
    ok(Ret, "CryptSIPRetrieveSubjectGuid failed, error 0x%08lx\n", GetLastError());
    ok(Ret && IsEqualGUID(&Subject, &PackageSubject), "not the package subject\n");
    if (!Ret)
    {
        skip("the package SIP is not registered\n");
        CloseHandle(File);
        DeleteFileW(Path);
        FreePackage(&Pkg);
        return;
    }
    Ret = CryptSIPLoad(&Subject, 0, &Sip);
    ok(Ret && Sip.pfCreate && Sip.pfVerify && Sip.pfGet && Sip.pfPut && Sip.pfRemove, "CryptSIPLoad: %d\n", Ret);
    /* the calls go through the dispatch table: wintrust's own CryptSIP* exports are its built-in SIPs */

    Info.pgSubjectType = &Subject;
    Info.hFile = File;
    Info.pwsFileName = Path;
    Info.dwEncodingType = X509_ASN_ENCODING | PKCS_7_ASN_ENCODING;

    /* an unsigned package has no message */
    Size = sizeof(Buffer);
    SetLastError(0xdeadbeef);
    Ret = Sip.pfGet(&Info, &Count, 0, &Size, Buffer);
    ok(!Ret && GetLastError() == (DWORD)TRUST_E_NOSIGNATURE, "get on unsigned: %d, error 0x%08lx\n", Ret,
       GetLastError());

    /* digest algorithms: SHA-256/384/512 only, anything else is refused */
    Info.DigestAlgorithm.pszObjId = (LPSTR)szOID_OIWSEC_sha1;
    Size = sizeof(Buffer);
    SetLastError(0xdeadbeef);
    Ret = Sip.pfCreate(&Info, &Size, Indirect);
    ok(!Ret && GetLastError() == (DWORD)NTE_BAD_ALGID, "SHA-1: %d, error 0x%08lx\n", Ret, GetLastError());
    Info.DigestAlgorithm.pszObjId = (LPSTR)"1.2.3.4";
    Size = sizeof(Buffer);
    SetLastError(0xdeadbeef);
    Ret = Sip.pfCreate(&Info, &Size, Indirect);
    ok(!Ret && GetLastError() == (DWORD)NTE_BAD_ALGID, "unknown: %d, error 0x%08lx\n", Ret, GetLastError());

    Info.DigestAlgorithm.pszObjId = (LPSTR)szOID_NIST_sha256;
    Size = 0;
    Ret = Sip.pfCreate(&Info, &Size, NULL);
    ok(Ret && Size > sizeof(SIP_INDIRECT_DATA) && Size <= sizeof(Buffer), "size query: %d, %lu\n", Ret, Size);
    Size = sizeof(SIP_INDIRECT_DATA);
    SetLastError(0xdeadbeef);
    Ret = Sip.pfCreate(&Info, &Size, Indirect);
    ok(!Ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "short buffer: %d, error 0x%08lx\n", Ret, GetLastError());
    Size = sizeof(Buffer);
    Ret = Sip.pfCreate(&Info, &Size, Indirect);
    ok(Ret, "create: error 0x%08lx\n", GetLastError());
    if (Ret)
    {
        ok(!strcmp(Indirect->Data.pszObjId, "1.3.6.1.4.1.311.2.1.30"), "data type %s\n", Indirect->Data.pszObjId);
        ok(Indirect->Data.Value.cbData == 41 && !memcmp(Indirect->Data.Value.pbData + 10, &PackageSubject, 16),
           "SIP info (%lu bytes) does not name the package subject\n", Indirect->Data.Value.cbData);
        ok(!strcmp(Indirect->DigestAlgorithm.pszObjId, szOID_NIST_sha256), "algorithm %s\n",
           Indirect->DigestAlgorithm.pszObjId);
        ok(Indirect->Digest.cbData == 4 + 4 * 36, "digest size %lu\n", Indirect->Digest.cbData);
        ok(!memcmp(Indirect->Digest.pbData, "APPX", 4) && !memcmp(Indirect->Digest.pbData + 4, "AXPC", 4) &&
           !memcmp(Indirect->Digest.pbData + 40, "AXCD", 4) && !memcmp(Indirect->Digest.pbData + 76, "AXCT", 4) &&
           !memcmp(Indirect->Digest.pbData + 112, "AXBM", 4), "digest layout\n");

        SetLastError(0xdeadbeef);
        ok(Sip.pfVerify(&Info, Indirect), "verify failed, error 0x%08lx\n", GetLastError());

        /* each digest is checked */
        for (Count = 0; Count < 4; Count++)
        {
            Indirect->Digest.pbData[4 + Count * 36 + 4 + 7] ^= 1;
            SetLastError(0xdeadbeef);
            Ret = Sip.pfVerify(&Info, Indirect);
            ok(!Ret && GetLastError() == (DWORD)TRUST_E_BAD_DIGEST, "digest %lu changed: %d, error 0x%08lx\n",
               Count, Ret, GetLastError());
            Indirect->Digest.pbData[4 + Count * 36 + 4 + 7] ^= 1;
        }
        /* a tag the SIP does not know, a missing digest, a repeated one, a short one */
        Indirect->Digest.pbData[4 + 3] = 'X';
        Ret = Sip.pfVerify(&Info, Indirect);
        ok(!Ret, "unknown tag verified\n");
        Indirect->Digest.pbData[4 + 3] = 'C';
        memcpy(Indirect->Digest.pbData + 76, "AXPC", 4);
        Ret = Sip.pfVerify(&Info, Indirect);
        ok(!Ret, "repeated tag verified\n");
        memcpy(Indirect->Digest.pbData + 76, "AXCT", 4);
        Indirect->Digest.cbData -= 36;
        Ret = Sip.pfVerify(&Info, Indirect);
        ok(!Ret, "three digests verified\n");
        Indirect->Digest.cbData += 35;
        Ret = Sip.pfVerify(&Info, Indirect);
        ok(!Ret, "a short digest verified\n");
        Indirect->Digest.cbData += 1;
        ok(Sip.pfVerify(&Info, Indirect), "restored digest failed, error 0x%08lx\n", GetLastError());

        /* the algorithm of the indirect data is used, one the SIP does not compute is refused */
        Indirect->DigestAlgorithm.pszObjId = (LPSTR)szOID_OIWSEC_sha1;
        SetLastError(0xdeadbeef);
        Ret = Sip.pfVerify(&Info, Indirect);
        ok(!Ret && GetLastError() == (DWORD)NTE_BAD_ALGID, "SHA-1 indirect data: %d, error 0x%08lx\n", Ret,
           GetLastError());
        Indirect->DigestAlgorithm.pszObjId = (LPSTR)szOID_NIST_sha256;

        /* the SIP info has to name the package subject, the data type has to be SIP info */
        Indirect->Data.Value.pbData[10] ^= 1;
        Ret = Sip.pfVerify(&Info, Indirect);
        ok(!Ret, "another subject verified\n");
        Indirect->Data.Value.pbData[10] ^= 1;
        Indirect->Data.pszObjId = (LPSTR)SPC_PE_IMAGE_DATA_OBJID;
        Ret = Sip.pfVerify(&Info, Indirect);
        ok(!Ret, "PE image data verified\n");
        Indirect->Data.pszObjId = (LPSTR)"1.3.6.1.4.1.311.2.1.30";
    }

    /* the digest algorithm is the block map's hash method (SHA-256 here): SHA-384 and SHA-512 are refused */
    Info.DigestAlgorithm.pszObjId = (LPSTR)szOID_NIST_sha512;
    Size = sizeof(Buffer2);
    SetLastError(0xdeadbeef);
    Ret = Sip.pfCreate(&Info, &Size, Indirect2);
    ok(!Ret && GetLastError() == (DWORD)NTE_BAD_ALGID, "SHA-512: %d, error 0x%08lx\n", Ret, GetLastError());
    Info.DigestAlgorithm.pszObjId = (LPSTR)"2.16.840.1.101.3.4.2.2";
    Size = sizeof(Buffer2);
    SetLastError(0xdeadbeef);
    Ret = Sip.pfCreate(&Info, &Size, Indirect2);
    ok(!Ret && GetLastError() == (DWORD)NTE_BAD_ALGID, "SHA-384: %d, error 0x%08lx\n", Ret, GetLastError());
    /* without an algorithm, the block map's */
    Info.DigestAlgorithm.pszObjId = NULL;
    Size = sizeof(Buffer2);
    Ret = Sip.pfCreate(&Info, &Size, Indirect2);
    ok(Ret && !strcmp(Indirect2->DigestAlgorithm.pszObjId, szOID_NIST_sha256), "no algorithm: %d\n", Ret);
    /* SHA-512 indirect data of the right length for a SHA-256 block map: refused */
    if (Ret)
    {
        Indirect2->DigestAlgorithm.pszObjId = (LPSTR)szOID_NIST_sha512;
        ok(!Sip.pfVerify(&Info, Indirect2), "SHA-512 indirect data on a SHA-256 block map verified\n");
    }
    Info.DigestAlgorithm.pszObjId = (LPSTR)szOID_NIST_sha256;
    CloseHandle(File);

    /* the SIP opens the file by its name */
    Info.hFile = NULL;
    ok(Sip.pfVerify(&Info, Indirect), "verify by name failed, error 0x%08lx\n", GetLastError());

    /* the digests are those of the package without its signature: the same after signing */
    if (Sip.pfVerify(&Info, Indirect) && SignFile(Path, CALG_SHA_256) == S_OK)
    {
        File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        Info.hFile = File;
        Info.DigestAlgorithm.pszObjId = (LPSTR)szOID_NIST_sha256;
        Size = sizeof(Buffer2);
        Ret = Sip.pfCreate(&Info, &Size, Indirect2);
        ok(Ret && Indirect2->Digest.cbData == Indirect->Digest.cbData &&
           !memcmp(Indirect2->Digest.pbData, Indirect->Digest.pbData, Indirect->Digest.cbData),
           "the digests changed with the signature\n");
        Size = sizeof(Buffer2);
        Ret = Sip.pfGet(&Info, &Count, 0, &Size, Buffer2);
        ok(Ret && Size > 100 && Buffer2[0] == 0x30 && Count == (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING),
           "get on signed: %d, %lu bytes\n", Ret, Size);
        CloseHandle(File);

        /* removing the signature gives the unsigned package back */
        File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        Info.hFile = File;
        Ret = Sip.pfRemove(&Info, 0);
        ok(Ret, "remove failed, error 0x%08lx\n", GetLastError());
        CloseHandle(File);
        Info.hFile = NULL;
        {
            DWORD Len = 0;
            BYTE *Data = ReadData(Path, &Len);

            ok(Data && Len == Pkg.Len && !memcmp(Data, Pkg.Data, Pkg.DirOffset), "removed: %lu bytes, unsigned %lu\n",
               Len, Pkg.Len);
            HeapFree(GetProcessHeap(), 0, Data);
        }
        ok(Verify(Path) == TRUST_E_NOSIGNATURE, "removed: 0x%08lx\n", Verify(Path));
    }
    DeleteFileW(Path);
    FreePackage(&Pkg);
}

/* Layouts a package must not have */
static void TestBadLayouts(LONG PeStatus)
{
    PART Parts[8], Bad[8];
    PACKAGE Pkg, Moved;
    DWORD Count = StandardParts(Parts, NULL, NULL, 0), Len = 0, Dir, SigLen;
    WCHAR Path[MAX_PATH];
    BYTE *Signed;
    LONG Res;

    BuildPackage(&Pkg, Parts, Count, FORM_PLAIN);
    Signed = MakeSigned(&Pkg, L"appx-layout.msix", &Len);
    MakePath(Path, L"appx-layout.msix");
    if (!Signed)
    {
        FreePackage(&Pkg);
        return;
    }
    ok(Verify(Path) == PeStatus, "layout base: 0x%08lx\n", Verify(Path));
    Dir = FindDirectory(Signed, Len);

    /* the signature part is not the last part: not a package (Windows: 0x800B0003) */
    SigLen = *(const DWORD *)(Signed + Pkg.DirOffset + 18);
    memcpy(Bad, Parts, sizeof(Parts));
    Bad[4] = Bad[3];
    Bad[3].Name = "AppxSignature.p7x";
    Bad[3].Data = Signed + Pkg.DirOffset + 30 + 17;
    Bad[3].Len = SigLen;
    BuildPackage(&Moved, Bad, 5, FORM_PLAIN);
    ok(WriteData(Path, Moved.Data, Moved.Len), "write failed\n");
    Res = Verify(Path);
    ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "signature not last: 0x%08lx\n", Res);
    FreePackage(&Moved);

    /* two parts whose names differ in case only */
    memcpy(Bad, Parts, sizeof(Parts));
    Bad[4] = Bad[3];
    Bad[3] = Bad[0];
    Bad[3].Name = "HELLO.TXT";
    BuildPackage(&Moved, Bad, 5, FORM_PLAIN);
    ok(WriteData(Path, Moved.Data, Moved.Len), "write failed\n");
    Res = Verify(Path);
    ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "duplicate name: 0x%08lx\n", Res);
    FreePackage(&Moved);

    /* a gap between two records, the directory entry's offset moved along */
    {
        BYTE *Copy = HeapAlloc(GetProcessHeap(), 0, Pkg.Len + 4);

        memcpy(Copy, Pkg.Data, Pkg.Header[1]);
        memset(Copy + Pkg.Header[1], 0, 4);
        memcpy(Copy + Pkg.Header[1] + 4, Pkg.Data + Pkg.Header[1], Pkg.Len - Pkg.Header[1]);
        ok(WriteData(Path, Copy, Pkg.Len + 4), "write failed\n");
        /* the directory and the end record moved by 4 bytes, the offsets in them did not: not a package */
        Res = Verify(Path);
        ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "gap: 0x%08lx\n", Res);
        HeapFree(GetProcessHeap(), 0, Copy);
    }

    /* the directory size of the end record covers less than the entries */
    Res = VerifyChanged(Signed, Len, Len - 22 + 12, 0x01, Len);
    ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "directory size: 0x%08lx\n", Res);
    /* a name length in the directory that runs past the directory */
    Res = VerifyChanged(Signed, Len, Dir + 29, 0x80, Len);
    ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "name length: 0x%08lx\n", Res);
    /* an entry's offset beyond the file */
    Res = VerifyChanged(Signed, Len, Dir + 45, 0x70, Len);
    ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "entry offset: 0x%08lx\n", Res);

    DeleteFileW(Path);
    HeapFree(GetProcessHeap(), 0, Signed);
    FreePackage(&Pkg);
}

/* ---- refusals: every malformed container is refused, never accepted and never a crash ---- */

static void Put16(BYTE *p, WORD v) { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); }
static void Put32(BYTE *p, DWORD v) { Put16(p, (WORD)v); Put16(p + 2, (WORD)(v >> 16)); }
static void Put64(BYTE *p, ULONGLONG v) { Put32(p, (DWORD)v); Put32(p + 4, (DWORD)(v >> 32)); }

/* the directory entry of part I */
static DWORD DirEntry(const PACKAGE *Pkg, DWORD I)
{
    DWORD Pos = Pkg->DirOffset;

    while (I--)
        Pos += 46 + *(const WORD *)(Pkg->Data + Pos + 28) + *(const WORD *)(Pkg->Data + Pos + 30) +
               *(const WORD *)(Pkg->Data + Pos + 32);
    return Pos;
}

/* recognition and WinVerifyTrust of the bytes; the subject GUID if recognised */
static LONG Check(const BYTE *Data, DWORD Len, BOOL *Recognised)
{
    WCHAR Path[MAX_PATH];
    GUID Subject;
    LONG Res = -1;

    *Recognised = FALSE;
    MakePath(Path, L"appx-refusal.msix");
    if (!WriteData(Path, Data, Len))
        return Res;
    *Recognised = CryptSIPRetrieveSubjectGuid(Path, NULL, &Subject);
    Res = Verify(Path);
    DeleteFileW(Path);
    return Res;
}

static void ExpectNotPackage(const BYTE *Data, DWORD Len, const char *What)
{
    BOOL Recognised;
    LONG Res = Check(Data, Len, &Recognised);

    ok(!Recognised, "%s: recognised as a package\n", What);
    ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "%s: 0x%08lx\n", What, Res);
}

/* a copy of the package with one change made by the caller */
static BYTE *Copy(const PACKAGE *Pkg)
{
    BYTE *Data = HeapAlloc(GetProcessHeap(), 0, Pkg->Len + 16);

    if (Data)
        memcpy(Data, Pkg->Data, Pkg->Len);
    return Data;
}

/* the SIP's create function on the bytes: digests to sign */
static BOOL CreateDigests(const BYTE *Data, DWORD Len, DWORD *Error)
{
    WCHAR Path[MAX_PATH];
    SIP_DISPATCH_INFO Sip = { sizeof(Sip) };
    SIP_SUBJECTINFO Info = { sizeof(Info) };
    GUID Subject = PackageSubject;
    BYTE Buffer[2048];
    DWORD Size = sizeof(Buffer);
    BOOL Ret = FALSE;

    *Error = 0;
    MakePath(Path, L"appx-create.msix");
    if (!WriteData(Path, Data, Len) || !CryptSIPLoad(&Subject, 0, &Sip))
    {
        *Error = GetLastError();
        DeleteFileW(Path);
        return FALSE;
    }
    Info.pgSubjectType = &Subject;
    Info.pwsFileName = Path;
    Info.DigestAlgorithm.pszObjId = (LPSTR)szOID_NIST_sha256;
    SetLastError(0xdeadbeef);
    Ret = Sip.pfCreate(&Info, &Size, (SIP_INDIRECT_DATA *)Buffer);
    *Error = GetLastError();
    DeleteFileW(Path);
    return Ret;
}

static void TestRefusals(void)
{
    PART Parts[8];
    PACKAGE Plain, Zip64, Desc, Deflated, Pkg;
    DWORD Count = StandardParts(Parts, NULL, NULL, 0), Err, E, Map;
    BYTE *Data;
    BOOL Recognised;
    LONG Res;

    BuildPackage(&Plain, Parts, Count, FORM_PLAIN);
    BuildPackage(&Zip64, Parts, Count, FORM_ZIP64);
    BuildPackage(&Desc, Parts, Count, FORM_DESCRIPTOR);
    BuildPackage(&Deflated, Parts, Count, FORM_DEFLATE);

    /* the unchanged packages are packages without a signature */
    Res = Check(Plain.Data, Plain.Len, &Recognised);
    ok(Recognised && Res == TRUST_E_NOSIGNATURE, "plain: %d, 0x%08lx\n", Recognised, Res);
    Res = Check(Zip64.Data, Zip64.Len, &Recognised);
    ok(Recognised && Res == TRUST_E_NOSIGNATURE, "zip64: %d, 0x%08lx\n", Recognised, Res);

    /* counts and sizes of the end records */
    if ((Data = Copy(&Plain)))
    {
        Put16(Data + Plain.Len - 22 + 8, (WORD)(Count + 1));
        Put16(Data + Plain.Len - 22 + 10, (WORD)(Count + 1));
        ExpectNotPackage(Data, Plain.Len, "entry count + 1");
        Put16(Data + Plain.Len - 22 + 8, 0xffff);
        Put16(Data + Plain.Len - 22 + 10, 0xffff);
        ExpectNotPackage(Data, Plain.Len, "entry count 0xffff without zip64");
        memcpy(Data, Plain.Data, Plain.Len);
        Put32(Data + Plain.Len - 22 + 12, 0xffffffff);
        ExpectNotPackage(Data, Plain.Len, "directory size 0xffffffff without zip64");
        memcpy(Data, Plain.Data, Plain.Len);
        Put16(Data + Plain.Len - 22 + 4, 1);
        ExpectNotPackage(Data, Plain.Len, "disk number 1");
        memcpy(Data, Plain.Data, Plain.Len);
        Put16(Data + Plain.Len - 2, 1);
        ExpectNotPackage(Data, Plain.Len, "comment length past the end");
        HeapFree(GetProcessHeap(), 0, Data);
    }
    if ((Data = Copy(&Zip64)))
    {
        static const ULONGLONG Counts[] = { 0x100000004ull, 0xffffffffffffffffull, 0x100001ull };

        for (E = 0; E < ARRAYSIZE(Counts); E++)
        {
            memcpy(Data, Zip64.Data, Zip64.Len);
            Put64(Data + Zip64.End64Offset + 24, Counts[E]);
            Put64(Data + Zip64.End64Offset + 32, Counts[E]);
            ExpectNotPackage(Data, Zip64.Len, "zip64 entry count");
        }
        memcpy(Data, Zip64.Data, Zip64.Len);
        Put64(Data + Zip64.End64Offset + 24, Count + 1);
        ExpectNotPackage(Data, Zip64.Len, "zip64 entry counts differ");
        memcpy(Data, Zip64.Data, Zip64.Len);
        Put64(Data + Zip64.End64Offset + 40, 0x8000000000000000ull);
        ExpectNotPackage(Data, Zip64.Len, "zip64 directory size 2^63");
        memcpy(Data, Zip64.Data, Zip64.Len);
        Put64(Data + Zip64.End64Offset + 48, 0xfffffffffffffff0ull);
        ExpectNotPackage(Data, Zip64.Len, "zip64 directory offset near 2^64");
        memcpy(Data, Zip64.Data, Zip64.Len);
        Put64(Data + Zip64.End64Offset + 4, 0xffffffffffffffffull);
        ExpectNotPackage(Data, Zip64.Len, "zip64 record size 2^64 - 1");
        memcpy(Data, Zip64.Data, Zip64.Len);
        Put64(Data + Zip64.Len - 22 - 20 + 8, Zip64.Len);
        ExpectNotPackage(Data, Zip64.Len, "zip64 locator past the end");
        memcpy(Data, Zip64.Data, Zip64.Len);
        Put64(Data + Zip64.Len - 22 - 20 + 8, 0);
        ExpectNotPackage(Data, Zip64.Len, "zip64 locator at 0");
        memcpy(Data, Zip64.Data, Zip64.Len);
        Put32(Data + Zip64.Len - 22 - 20 + 16, 2);
        ExpectNotPackage(Data, Zip64.Len, "zip64 locator: two disks");
        HeapFree(GetProcessHeap(), 0, Data);
    }

    /* directory entries and local headers */
    if ((Data = Copy(&Plain)))
    {
        Put32(Data + DirEntry(&Plain, 0) + 20, 0xffffffff);
        ExpectNotPackage(Data, Plain.Len, "zip64 size marker without a zip64 field");
        memcpy(Data, Plain.Data, Plain.Len);
        Put32(Data + DirEntry(&Plain, 1) + 42, 0);
        ExpectNotPackage(Data, Plain.Len, "two entries at offset 0 (overlapping)");
        memcpy(Data, Plain.Data, Plain.Len);
        Put32(Data + DirEntry(&Plain, 1) + 42, Plain.Header[0] + 10);
        ExpectNotPackage(Data, Plain.Len, "entry inside the previous record");
        memcpy(Data, Plain.Data, Plain.Len);
        Put32(Data + DirEntry(&Plain, 0) + 42, 0xfffffff0);
        ExpectNotPackage(Data, Plain.Len, "entry offset near 4 GB");
        memcpy(Data, Plain.Data, Plain.Len);
        Put32(Data + DirEntry(&Plain, 0) + 20, Plain.DataLen[0] + 1);
        Put32(Data + Plain.Header[0] + 18, Plain.DataLen[0] + 1);
        ExpectNotPackage(Data, Plain.Len, "compressed size runs into the next record");
        memcpy(Data, Plain.Data, Plain.Len);
        Put16(Data + DirEntry(&Plain, 3) + 28, 0xffff);
        ExpectNotPackage(Data, Plain.Len, "name length past the directory");
        memcpy(Data, Plain.Data, Plain.Len);
        Put16(Data + DirEntry(&Plain, 0) + 30, 8);
        ExpectNotPackage(Data, Plain.Len, "extra field runs into the next entry");
        memcpy(Data, Plain.Data, Plain.Len);
        Data[Plain.Header[P_BLOCKMAP] + 30 + 15] = 'L';
        ExpectNotPackage(Data, Plain.Len, "local name differs from the directory's");
        memcpy(Data, Plain.Data, Plain.Len);
        Put16(Data + Plain.Header[P_HELLO] + 8, 8);
        ExpectNotPackage(Data, Plain.Len, "local method differs from the directory's");
        memcpy(Data, Plain.Data, Plain.Len);
        Data[Plain.Header[P_HELLO] + 14] ^= 1;
        ExpectNotPackage(Data, Plain.Len, "local CRC differs from the directory's");
        memcpy(Data, Plain.Data, Plain.Len);
        Data[Plain.Header[P_HELLO] + 30] = 0;
        Data[DirEntry(&Plain, P_HELLO) + 46] = 0;
        ExpectNotPackage(Data, Plain.Len, "name with a null character");
        memcpy(Data, Plain.Data, Plain.Len);
        Data[DirEntry(&Plain, 3)] = 'Q';
        ExpectNotPackage(Data, Plain.Len, "directory entry signature");
        HeapFree(GetProcessHeap(), 0, Data);
    }
    if ((Data = Copy(&Desc)))
    {
        /* the data descriptor of hello.txt: after its data, "PK\7\x08", CRC, sizes */
        DWORD D = Desc.DataOffset[P_HELLO] + Desc.DataLen[P_HELLO];

        ok(!memcmp(Data + D, "PK\7\x08", 4), "no data descriptor at %lu\n", D);
        Data[D + 4] ^= 1;
        ExpectNotPackage(Data, Desc.Len, "data descriptor CRC");
        memcpy(Data, Desc.Data, Desc.Len);
        Put32(Data + D + 12, Desc.DataLen[P_HELLO] + 1);
        ExpectNotPackage(Data, Desc.Len, "data descriptor size");
        memcpy(Data, Desc.Data, Desc.Len);
        Data[D] = 'Q';
        ExpectNotPackage(Data, Desc.Len, "data descriptor signature");
        HeapFree(GetProcessHeap(), 0, Data);
    }

    /* names: footprint parts are found by their exact name, every name is unique ignoring case */
    {
        PART Two[8];

        memcpy(Two, Parts, sizeof(Parts));
        Two[4] = Two[3];
        Two[3] = Two[2];
        BuildPackage(&Pkg, Two, 5, FORM_PLAIN);
        ExpectNotPackage(Pkg.Data, Pkg.Len, "two block maps");
        FreePackage(&Pkg);
        Two[3].Name = "APPXBLOCKMAP.XML";
        BuildPackage(&Pkg, Two, 5, FORM_PLAIN);
        ExpectNotPackage(Pkg.Data, Pkg.Len, "a second block map in other case");
        FreePackage(&Pkg);
        memcpy(Two, Parts, sizeof(Parts));
        Two[P_BLOCKMAP].Name = "appxblockmap.xml";
        BuildPackage(&Pkg, Two, 4, FORM_PLAIN);
        ExpectNotPackage(Pkg.Data, Pkg.Len, "block map in other case only");
        FreePackage(&Pkg);
        /* the signature part last, as it has to be, but not a signature */
        memcpy(Two, Parts, sizeof(Parts));
        Two[4].Name = "AppxSignature.p7x";
        Two[4].Data = (const BYTE *)"PKC";
        Two[4].Len = 3;
        BuildPackage(&Pkg, Two, 5, FORM_PLAIN);
        ExpectNotPackage(Pkg.Data, Pkg.Len, "signature part of 3 bytes");
        FreePackage(&Pkg);
        Two[4].Data = (const BYTE *)"PKCY and something";
        Two[4].Len = 18;
        BuildPackage(&Pkg, Two, 5, FORM_PLAIN);
        ExpectNotPackage(Pkg.Data, Pkg.Len, "signature part without PKCX");
        FreePackage(&Pkg);
    }

    /* bytes after an unsigned package: a package, not signed */
    if ((Data = Copy(&Plain)))
    {
        memset(Data + Plain.Len, 0, 10);
        Res = Check(Data, Plain.Len + 10, &Recognised);
        ok(Recognised && Res == TRUST_E_NOSIGNATURE, "unsigned, 10 bytes appended: %d, 0x%08lx\n", Recognised, Res);
        HeapFree(GetProcessHeap(), 0, Data);
    }

    /* footprint parts that cannot be read: a package, but no digests are made for it (signing fails) */
    Map = P_BLOCKMAP;
    ok(Deflated.Data[Deflated.Header[Map] + 8] == 8, "the block map is not deflated\n");
    ok(CreateDigests(Deflated.Data, Deflated.Len, &Err), "digests of the deflated package: error 0x%08lx\n", Err);
    if ((Data = Copy(&Deflated)))
    {
        static const int Delta[] = { -1, 1, 1000 };

        for (E = 0; E < ARRAYSIZE(Delta); E++)
        {
            /* the inflated size differs from the declared one: more data than declared, or less */
            memcpy(Data, Deflated.Data, Deflated.Len);
            Put32(Data + Deflated.Header[Map] + 22, strlen(BlockMap) + Delta[E]);
            Put32(Data + DirEntry(&Deflated, Map) + 24, strlen(BlockMap) + Delta[E]);
            ok(!CreateDigests(Data, Deflated.Len, &Err) && Err == ERROR_BAD_FORMAT,
               "inflated size %+d: error 0x%08lx\n", Delta[E], Err);
        }
        /* a stream that ends early: the compressed size cut, the next record moved accordingly is not possible,
         * so the stream is damaged instead */
        memcpy(Data, Deflated.Data, Deflated.Len);
        Data[Deflated.DataOffset[Map]] ^= 0xff;
        ok(!CreateDigests(Data, Deflated.Len, &Err), "damaged deflate stream: digests made\n");
        memcpy(Data, Deflated.Data, Deflated.Len);
        Put16(Data + Deflated.Header[Map] + 8, 12);
        Put16(Data + DirEntry(&Deflated, Map) + 10, 12);
        ok(!CreateDigests(Data, Deflated.Len, &Err) && Err == ERROR_BAD_FORMAT, "method 12: error 0x%08lx\n", Err);
        memcpy(Data, Deflated.Data, Deflated.Len);
        Put16(Data + Deflated.Header[Map] + 6, 1);
        Put16(Data + DirEntry(&Deflated, Map) + 8, 1);
        ok(!CreateDigests(Data, Deflated.Len, &Err) && Err == ERROR_BAD_FORMAT, "encrypted: error 0x%08lx\n", Err);
        HeapFree(GetProcessHeap(), 0, Data);
    }

    /* files that are not packages at all are not read through */
    {
        WCHAR Path[MAX_PATH];
        HANDLE File;
        LARGE_INTEGER Size;
        GUID Subject;
        DWORD Start;
        BOOL Ret;

        MakePath(Path, L"appx-empty.msix");
        ok(WriteData(Path, NULL, 0), "write failed\n");
        ok(Verify(Path) == TRUST_E_SUBJECT_FORM_UNKNOWN, "empty file: 0x%08lx\n", Verify(Path));
        DeleteFileW(Path);
        MakePath(Path, L"appx-short.msix");
        ok(WriteData(Path, Plain.Data + Plain.Len - 21, 21), "write failed\n");
        ok(Verify(Path) == TRUST_E_SUBJECT_FORM_UNKNOWN, "21 bytes: 0x%08lx\n", Verify(Path));
        DeleteFileW(Path);
        ok(Verify(Dir) != 0, "a directory verified\n");

        MakePath(Path, L"appx-large.bin");
        File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        ok(File != INVALID_HANDLE_VALUE, "create failed\n");
        Size.QuadPart = 64 * 1024 * 1024;
        Ret = SetFilePointerEx(File, Size, NULL, FILE_BEGIN) && SetEndOfFile(File);
        CloseHandle(File);
        if (Ret)
        {
            Start = GetTickCount();
            SetLastError(0xdeadbeef);
            Ret = CryptSIPRetrieveSubjectGuid(Path, NULL, &Subject);
            ok(!Ret && GetLastError() == (DWORD)TRUST_E_SUBJECT_FORM_UNKNOWN, "64 MB file: %d, error 0x%08lx\n", Ret,
               GetLastError());
            ok(GetTickCount() - Start < 5000, "64 MB file: %lu ms\n", GetTickCount() - Start);
        }
        else
            skip("cannot make a 64 MB file\n");
        DeleteFileW(Path);
    }

    FreePackage(&Plain);
    FreePackage(&Zip64);
    FreePackage(&Desc);
    FreePackage(&Deflated);
}

/* The block map has to describe the manifest (Windows 10, measured: a block map without the manifest, or with a
 * wrong hash for it, is not a package, 0x800B0003, and is not signed; a wrong hash for a payload file is signed and
 * verifies) */
static void TestBlockMap(LONG PeStatus)
{
    static const struct
    {
        const char *HashMethod, *ManifestHash, *ManifestName, *What;
    }
    Bad[] =
    {
        { NULL, "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=", NULL, "wrong hash of the manifest" },
        { NULL, "AAAA", NULL, "short hash of the manifest" },
        { NULL, NULL, "Other.xml", "manifest not listed" },
        { "http://www.w3.org/2000/09/xmldsig#sha1", NULL, NULL, "SHA-1 hash method" },
        { "unknown", NULL, NULL, "unknown hash method" },
    };
    static const char *Broken[] =
    {
        "<?xml version=\"1.0\"?><!DOCTYPE BlockMap [<!ENTITY e \"x\">]><BlockMap HashMethod=\"x\"/>",
        "<BlockMap HashMethod=\"http://www.w3.org/2001/04/xmlenc#sha256\">",
        "<BlockMap HashMethod=\"http://www.w3.org/2001/04/xmlenc#sha256\"/><BlockMap/>",
        "text<BlockMap HashMethod=\"http://www.w3.org/2001/04/xmlenc#sha256\"/>",
        "<BlockMap HashMethod=\"a\" HashMethod=\"b\"/>",
        "",
    };
    PART Parts[8];
    PACKAGE Pkg;
    DWORD Count, i, Len = 0, Err;
    BYTE *Signed;
    BOOL Recognised;
    LONG Res;
    HRESULT hr;
    WCHAR Path[MAX_PATH];

    for (i = 0; i < ARRAYSIZE(Bad); i++)
    {
        MakeBlockMapWith(Bad[i].HashMethod, Bad[i].ManifestHash, Bad[i].ManifestName);
        Count = StandardParts(Parts, NULL, NULL, 0);
        BuildPackage(&Pkg, Parts, Count, FORM_PLAIN);
        ExpectNotPackage(Pkg.Data, Pkg.Len, Bad[i].What);
        ok(!CreateDigests(Pkg.Data, Pkg.Len, &Err), "%s: digests made\n", Bad[i].What);
        MakePath(Path, L"appx-badmap.msix");
        ok(WriteData(Path, Pkg.Data, Pkg.Len), "write failed\n");
        hr = SignFile(Path, CALG_SHA_256);
        ok(hr != S_OK, "%s: signed, 0x%08lx\n", Bad[i].What, hr);
        DeleteFileW(Path);
        FreePackage(&Pkg);
    }
    for (i = 0; i < ARRAYSIZE(Broken); i++)
    {
        strcpy(BlockMap, Broken[i]);
        Count = StandardParts(Parts, NULL, NULL, 0);
        BuildPackage(&Pkg, Parts, Count, FORM_PLAIN);
        ExpectNotPackage(Pkg.Data, Pkg.Len, "broken block map");
        FreePackage(&Pkg);
    }

    /* the manifest's local header size in the block map */
    MakeBlockMap();
    {
        char *Lfh = strstr(BlockMap, "LfhSize=\"46\"");

        ok(Lfh != NULL, "no LfhSize 46\n");
        if (Lfh)
        {
            Lfh[10] = '7';
            Count = StandardParts(Parts, NULL, NULL, 0);
            BuildPackage(&Pkg, Parts, Count, FORM_PLAIN);
            ExpectNotPackage(Pkg.Data, Pkg.Len, "wrong local header size of the manifest");
            FreePackage(&Pkg);
        }
    }

    /* a wrong hash for the payload file: signed, and the signature verifies (the deployment checks the payload) */
    MakeBlockMap();
    {
        char *Hash = strstr(BlockMap, "<Block Hash=\"");

        ok(Hash != NULL, "no block\n");
        if (Hash)
            Hash[13] = Hash[13] == 'A' ? 'B' : 'A';
    }
    Count = StandardParts(Parts, NULL, NULL, 0);
    BuildPackage(&Pkg, Parts, Count, FORM_PLAIN);
    Res = Check(Pkg.Data, Pkg.Len, &Recognised);
    ok(Recognised && Res == TRUST_E_NOSIGNATURE, "wrong payload hash, unsigned: %d, 0x%08lx\n", Recognised, Res);
    Signed = MakeSigned(&Pkg, L"appx-payloadhash.msix", &Len);
    if (Signed)
    {
        MakePath(Path, L"appx-payloadhash.msix");
        Res = Verify(Path);
        ok(Res == PeStatus, "wrong payload hash, signed: 0x%08lx, expected 0x%08lx\n", Res, PeStatus);
        DeleteFileW(Path);
        HeapFree(GetProcessHeap(), 0, Signed);
    }
    FreePackage(&Pkg);
    MakeBlockMap();
}

/* The status of a PE file signed with the same certificate: what an Authenticode file gets with this root */
static LONG PeStatus(void)
{
    WCHAR Self[MAX_PATH], Path[MAX_PATH];
    LONG Res = -1;

    GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    MakePath(Path, L"appx-pe.exe");
    if (CopyFileW(Self, Path, FALSE) && SignFile(Path, CALG_SHA_256) == S_OK)
        Res = Verify(Path);
    DeleteFileW(Path);
    return Res;
}

static HCERTSTORE OpenRoot(void)
{
    return CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE, L"Root");
}

/* Recognition by the file name (Windows 10, measured: the handler is chosen by the name, .appx, .msix, .appxbundle,
 * .msixbundle; a handle without a name is not recognised, 0x800B0003). The same signed bytes under other names. The
 * statuses for a trailing dot or space, a stream name and a PE file under a package name are ours (not measured). */
static void TestNames(LONG Untrusted)
{
    static const struct
    {
        const WCHAR *Name;
        BOOL Ours;
    }
    Names[] =
    {
        { L"appx-n.msix", TRUE }, { L"appx-n.MSIX", TRUE }, { L"appx-n.Appx", TRUE }, { L"appx-n.zip", FALSE },
        { L"appx-n", FALSE }, { L"appx-n.msix.txt", FALSE }, { L"appx-n.msixbundle", FALSE },
        { L"appx-n.appxbundle", FALSE },
    };
    static const WCHAR *Aliases[] = { L"appx-n.msix.", L"appx-n.msix " };
    static const WCHAR *Streams[] = { L"appx-n.msix:s", L"appx-n.bin:s.msix" };
    PART Parts[8];
    PACKAGE Pkg, Bundle;
    DWORD Count, Len = 0, i;
    BYTE *Signed;
    WCHAR Path[MAX_PATH], Alias[MAX_PATH], Self[MAX_PATH];
    LONG Res;
    GUID Subject;
    BOOL Ret;
    HANDLE File;

    Count = StandardParts(Parts, NULL, NULL, 0);
    BuildPackage(&Pkg, Parts, Count, FORM_TOOL);
    Signed = MakeSigned(&Pkg, L"appx-n.msix", &Len);
    MakePath(Path, L"appx-n.msix");
    DeleteFileW(Path);
    if (!Signed)
    {
        FreePackage(&Pkg);
        return;
    }
    for (i = 0; i < ARRAYSIZE(Names); i++)
    {
        MakePath(Path, Names[i].Name);
        ok(WriteData(Path, Signed, Len), "%ls: write failed\n", Names[i].Name);
        SetLastError(0xdeadbeef);
        Ret = CryptSIPRetrieveSubjectGuid(Path, NULL, &Subject);
        ok(Ret == Names[i].Ours, "%ls: recognised %d, error 0x%08lx\n", Names[i].Name, Ret, GetLastError());
        if (Ret)
            ok(IsEqualGUID(&Subject, &PackageSubject), "%ls: not the package subject\n", Names[i].Name);
        else
            ok(GetLastError() == (DWORD)TRUST_E_SUBJECT_FORM_UNKNOWN, "%ls: error 0x%08lx\n", Names[i].Name,
               GetLastError());
        Res = Verify(Path);
        ok(Res == (Names[i].Ours ? Untrusted : TRUST_E_SUBJECT_FORM_UNKNOWN), "%ls: 0x%08lx\n", Names[i].Name, Res);
        DeleteFileW(Path);
    }

    /* a handle without a name */
    MakePath(Path, L"appx-n.msix");
    ok(WriteData(Path, Signed, Len), "write failed\n");
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "open failed, error 0x%08lx\n", GetLastError());
    SetLastError(0xdeadbeef);
    Ret = CryptSIPRetrieveSubjectGuid(NULL, File, &Subject);
    ok(!Ret && GetLastError() == (DWORD)TRUST_E_SUBJECT_FORM_UNKNOWN, "handle only: %d, error 0x%08lx\n", Ret,
       GetLastError());
    CloseHandle(File);

    /* the same file reached through a name with a trailing dot or space: not a package name */
    for (i = 0; i < ARRAYSIZE(Aliases); i++)
    {
        MakePath(Alias, Aliases[i]);
        File = CreateFileW(Alias, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (File == INVALID_HANDLE_VALUE)
        {
            skip("%ls does not open the file, error 0x%08lx\n", Aliases[i], GetLastError());
            continue;
        }
        CloseHandle(File);
        Ret = CryptSIPRetrieveSubjectGuid(Alias, NULL, &Subject);
        ok(!Ret, "%ls: recognised\n", Aliases[i]);
        Res = Verify(Alias);
        ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "%ls: 0x%08lx\n", Aliases[i], Res);
    }
    DeleteFileW(Path);

    /* the package in a named stream: not a package name either */
    for (i = 0; i < ARRAYSIZE(Streams); i++)
    {
        WCHAR Base[MAX_PATH];

        MakePath(Alias, Streams[i]);
        wcscpy(Base, Alias);
        *wcsrchr(Base, L':') = 0;
        if (!WriteData(Alias, Signed, Len))
        {
            skip("%ls: no named streams here, error 0x%08lx\n", Streams[i], GetLastError());
            DeleteFileW(Base);
            continue;
        }
        Ret = CryptSIPRetrieveSubjectGuid(Alias, NULL, &Subject);
        ok(!Ret, "%ls: recognised\n", Streams[i]);
        Res = Verify(Alias);
        ok(Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "%ls: 0x%08lx\n", Streams[i], Res);
        DeleteFileW(Base);
    }

    /* a PE file under a package name is a PE file: the same status as under its own name */
    GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    MakePath(Path, L"appx-pe.msix");
    if (CopyFileW(Self, Path, FALSE))
    {
        Res = Verify(Path);
        ok(Res == TRUST_E_NOSIGNATURE, "unsigned PE named .msix: 0x%08lx\n", Res);
        ok(SignFile(Path, CALG_SHA_256) == S_OK, "cannot sign the PE named .msix\n");
        Res = Verify(Path);
        ok(Res == Untrusted, "signed PE named .msix: 0x%08lx, expected 0x%08lx\n", Res, Untrusted);
    }
    else
        skip("cannot copy %ls\n", Self);
    DeleteFileW(Path);

    /* a bundle is recognised under a bundle name only */
    Count = StandardParts(Parts, "AppxMetadata/AppxBundleManifest.xml", BundleManifest, sizeof(BundleManifest) - 1);
    BuildPackage(&Bundle, Parts, Count, FORM_PLAIN);
    MakePath(Path, L"appx-n.msixbundle");
    ok(WriteData(Path, Bundle.Data, Bundle.Len), "write failed\n");
    Ret = CryptSIPRetrieveSubjectGuid(Path, NULL, &Subject);
    ok(Ret && IsEqualGUID(&Subject, &BundleSubject), "bundle named .msixbundle: %d\n", Ret);
    ok(Verify(Path) == TRUST_E_NOSIGNATURE, "unsigned bundle: 0x%08lx\n", Verify(Path));
    DeleteFileW(Path);
    MakePath(Path, L"appx-n.msix");
    ok(WriteData(Path, Bundle.Data, Bundle.Len), "write failed\n");
    ok(!CryptSIPRetrieveSubjectGuid(Path, NULL, &Subject), "bundle named .msix: recognised\n");
    ok(Verify(Path) == TRUST_E_SUBJECT_FORM_UNKNOWN, "bundle named .msix: 0x%08lx\n", Verify(Path));
    DeleteFileW(Path);
    FreePackage(&Bundle);

    HeapFree(GetProcessHeap(), 0, Signed);
    FreePackage(&Pkg);
}

/* Expands $F (the manifest's File element), $N (the block map namespace), $H (the SHA-256 method), $M (the manifest's
 * hash), $S (its size) in TEMPLATE into the block map */
static void ExpandBlockMap(const char *Template)
{
    char Hash[64], Size[16], *Out = BlockMap;
    const char *p;

    Sha256Base64(Manifest, sizeof(Manifest) - 1, Hash, sizeof(Hash));
    sprintf(Size, "%u", (unsigned)(sizeof(Manifest) - 1));
    for (p = Template; *p; p++)
    {
        const char *With = NULL;

        if (*p == '$')
        {
            switch (p[1])
            {
            case 'F': With = "<File Name=\"AppxManifest.xml\" Size=\"$S\" LfhSize=\"46\"><Block Hash=\"$M\"/></File>"; break;
            case 'N': With = "http://schemas.microsoft.com/appx/2010/blockmap"; break;
            case 'H': With = "http://www.w3.org/2001/04/xmlenc#sha256"; break;
            case 'M': With = Hash; break;
            case 'S': With = Size; break;
            }
        }
        if (!With)
        {
            *Out++ = *p;
            continue;
        }
        p++;
        if (With[0] == '<')
        {
            /* the File element has its own $S and $M */
            const char *q;

            for (q = With; *q; q++)
            {
                if (*q == '$' && q[1] == 'S') { strcpy(Out, Size); Out += strlen(Size); q++; }
                else if (*q == '$' && q[1] == 'M') { strcpy(Out, Hash); Out += strlen(Hash); q++; }
                else *Out++ = *q;
            }
        }
        else
        {
            strcpy(Out, With);
            Out += strlen(With);
        }
    }
    *Out = 0;
}

/* The block map is read as XML 1.0 in UTF-8 with namespaces: the forms a conforming reader takes for the manifest's
 * entry are a package (unsigned here); a block map such a reader refuses, or reads differently, is not a package */
static void TestReader(void)
{
    static const struct
    {
        BOOL Good;
        const char *Text, *What;
    }
    Rows[] =
    {
        { TRUE, "<BlockMap xmlns=\"$N\" HashMethod=\"$H\">$F</BlockMap>", "no declaration" },
        { TRUE, "\xef\xbb\xbf<?xml version='1.0' encoding='utf-8' standalone='no'?><BlockMap xmlns='$N' HashMethod='$H'>$F</BlockMap>",
          "byte order mark, single quotes" },
        { TRUE, "<b:BlockMap xmlns:b=\"$N\" HashMethod=\"$H\"><b:File Name=\"AppxManifest.xml\" Size=\"$S\" LfhSize=\"46\">"
                "<b:Block Hash=\"$M\"/></b:File></b:BlockMap>", "prefixed names" },
        { TRUE, "<BlockMap xmlns=\"$N\" xmlns:e=\"urn:example:ext\" HashMethod=\"$H\"><File Name=\"AppxManifest.xml\" Size=\"$S\" "
                "LfhSize=\"46\"><Block Hash=\"$M\"/><e:Extra Hash=\"x\"/></File></BlockMap>", "extension element" },
        { TRUE, "<!-- c --><BlockMap xmlns=\"$N\" HashMethod=\"$H\"><?tool x?><File Name=\"&#x41;ppxManifest.xml\" "
                "Size=\"$S\" LfhSize=\"46\"><Block Hash=\"$M\"/></File></BlockMap>", "comment, instruction, reference" },
        { FALSE, "<BlockMap xmlns=\"$N\" HashMethod=\"$H\"><o:File xmlns:o=\"urn:other\" Name=\"AppxManifest.xml\" "
                 "Size=\"$S\" LfhSize=\"46\"><o:Block Hash=\"$M\"/></o:File></BlockMap>", "manifest entry in another namespace" },
        { FALSE, "<BlockMap HashMethod=\"$H\">$F</BlockMap>", "no namespace" },
        { FALSE, "<BlockMap xmlns=\"urn:other\" HashMethod=\"$H\">$F</BlockMap>", "root in another namespace" },
        { FALSE, "<b:BlockMap HashMethod=\"$H\">$F</b:BlockMap>", "prefix not declared" },
        { FALSE, "<?xml version=\"1.0\" encoding=\"UTF-16\"?><BlockMap xmlns=\"$N\" HashMethod=\"$H\">$F</BlockMap>",
          "declared UTF-16" },
        { FALSE, "<?xml version=\"1.1\"?><BlockMap xmlns=\"$N\" HashMethod=\"$H\">$F</BlockMap>", "version 1.1" },
        { FALSE, "<!-- c --><?xml version=\"1.0\"?><BlockMap xmlns=\"$N\" HashMethod=\"$H\">$F</BlockMap>",
          "declaration not at the start" },
        { FALSE, "<!-- \xc0\xaf --><BlockMap xmlns=\"$N\" HashMethod=\"$H\">$F</BlockMap>", "invalid UTF-8" },
        { FALSE, "<BlockMap xmlns=\"$N\" HashMethod=\"$H\" Other=\"&#1;\">$F</BlockMap>", "reference to a control character" },
        { FALSE, "<BlockMap xmlns=\"$N\" HashMethod=\"$H\" Other=\"a\x01z\">$F</BlockMap>", "control character" },
        { FALSE, "<!-- a -- b --><BlockMap xmlns=\"$N\" HashMethod=\"$H\">$F</BlockMap>", "double hyphen in a comment" },
        { FALSE, "<BlockMap xmlns=\"$N\"HashMethod=\"$H\">$F</BlockMap>", "attributes not separated" },
        { FALSE, "<BlockMap xmlns=\"$N\" xmlns:e=\"urn:a b\" HashMethod=\"$H\">$F</BlockMap>", "space in a namespace name" },
        { FALSE, "<BlockMap xmlns=\"$N\" HashMethod=\"$H\"><File Name=\"AppxManifest.xml\" Size=\"$S\" LfhSize=\"46\" "
                 "e:a=\"1\" f:a=\"2\" xmlns:e=\"urn:x\" xmlns:f=\"urn:x\"><Block Hash=\"$M\"/></File></BlockMap>",
          "one attribute twice through two prefixes" },
        { FALSE, "<BlockMap xmlns=\"$N\" HashMethod=\"$H\"><File Name=\"AppxManifest.xml\" Size=\"$S\" LfhSize=\"46\">"
                 "<Block Hash=\"$M\"/><Block Hash=\"$M\"/></File></BlockMap>", "a block too many" },
    };
    PART Parts[8];
    PACKAGE Pkg;
    DWORD Count, i;
    BOOL Recognised;
    LONG Res;

    for (i = 0; i < ARRAYSIZE(Rows); i++)
    {
        ExpandBlockMap(Rows[i].Text);
        Count = StandardParts(Parts, NULL, NULL, 0);
        BuildPackage(&Pkg, Parts, Count, FORM_PLAIN);
        if (Rows[i].Good)
        {
            Res = Check(Pkg.Data, Pkg.Len, &Recognised);
            ok(Recognised && Res == TRUST_E_NOSIGNATURE, "%s: recognised %d, 0x%08lx\n", Rows[i].What, Recognised, Res);
        }
        else
            ExpectNotPackage(Pkg.Data, Pkg.Len, Rows[i].What);
        FreePackage(&Pkg);
    }
    MakeBlockMap();
}

/* A manifest of more than one block: a hash for every 64 KB block and for the short last one, in order. Sizes: two
 * blocks and a short one, exactly one block. A missing, extra, swapped or wrong block hash is not a package. */
static void TestBigManifest(void)
{
    static const DWORD Sizes[] = { 2 * 65536 + 77, 65536 };
    static const char *Cases[] = { "good", "last hash wrong", "a hash missing", "a hash too many", "hashes swapped" };
    static char Map[1024];
    char Hash[3][64];
    PART Parts[8];
    PACKAGE Pkg;
    DWORD s, c, b, Blocks, Count;
    BOOL Recognised;
    LONG Res;
    char *Big;

    for (s = 0; s < ARRAYSIZE(Sizes); s++)
    {
        if (!(Big = HeapAlloc(GetProcessHeap(), 0, Sizes[s])))
            return;
        /* the test manifest, then a comment that fills the rest */
        memcpy(Big, Manifest, sizeof(Manifest) - 1);
        memcpy(Big + sizeof(Manifest) - 1, "<!--", 4);
        memset(Big + sizeof(Manifest) + 3, 'x', Sizes[s] - (sizeof(Manifest) - 1) - 7);
        memcpy(Big + Sizes[s] - 3, "-->", 3);
        Blocks = (Sizes[s] + 65535) / 65536;
        for (b = 0; b < Blocks; b++)
            Sha256Base64(Big + b * 65536, min(65536, Sizes[s] - b * 65536), Hash[b], sizeof(Hash[b]));
        for (c = 0; c < ARRAYSIZE(Cases); c++)
        {
            char *p = Map;

            p += sprintf(p, "<BlockMap xmlns=\"http://schemas.microsoft.com/appx/2010/blockmap\" "
                            "HashMethod=\"http://www.w3.org/2001/04/xmlenc#sha256\">"
                            "<File Name=\"AppxManifest.xml\" Size=\"%lu\" LfhSize=\"46\">", Sizes[s]);
            for (b = 0; b < Blocks; b++)
            {
                DWORD k = b;

                if (c == 2 && b == Blocks - 1) break;
                if (c == 4 && Blocks > 1) k = b < 2 ? 1 - b : b;
                p += sprintf(p, "<Block Hash=\"%s\"/>", (c == 1 && b == Blocks - 1) ? "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=" : Hash[k]);
            }
            if (c == 3)
                p += sprintf(p, "<Block Hash=\"%s\"/>", Hash[0]);
            strcpy(p, "</File></BlockMap>");
            if (c == 4 && Blocks == 1)
                continue;
            strcpy(BlockMap, Map);
            Count = StandardParts(Parts, NULL, NULL, 0);
            Parts[P_MANIFEST].Data = (const BYTE *)Big;
            Parts[P_MANIFEST].Len = Sizes[s];
            BuildPackage(&Pkg, Parts, Count, s ? FORM_PLAIN : FORM_TOOL);
            Res = Check(Pkg.Data, Pkg.Len, &Recognised);
            if (!c)
                ok(Recognised && Res == TRUST_E_NOSIGNATURE, "manifest of %lu bytes: recognised %d, 0x%08lx\n",
                   Sizes[s], Recognised, Res);
            else
                ok(!Recognised && Res == TRUST_E_SUBJECT_FORM_UNKNOWN, "manifest of %lu bytes, %s: %d, 0x%08lx\n",
                   Sizes[s], Cases[c], Recognised, Res);
            FreePackage(&Pkg);
        }
        HeapFree(GetProcessHeap(), 0, Big);
    }
    MakeBlockMap();
}

/* ---- packages over 4 GiB: the zip64 forms of the signature record (sparse file) ---- */

#define SPARSE_PART_SIZE (0x100000000ULL + 0x10000ULL)

static BOOL WriteChunk(HANDLE File, const void *Data, DWORD Len)
{
    DWORD Written = 0;

    return WriteFile(File, Data, Len, &Written, NULL) && Written == Len;
}

/* A signed package whose directory begins after the 4 GiB mark: the signature record is written with the wide (zip64)
 * fields, and verified. The package is the standard one plus a stored part of 4 GiB + 64 KiB that is a hole of a sparse
 * file, or real zeros where the volume has no sparse files. It writes 4 GiB, so it runs only when the environment
 * variable APPXSIP_APITEST_BIGDIR names a directory (on a volume with 5 GiB free); otherwise it skips with one line.
 * Run time on a 16 GiB NTFS volume (amd64): about 1 minute (sign 32 s, verify 17 s, the writing of the zeros 10 s). */
static void TestSparseZip64(LONG PeStatus)
{
    PART Parts[8];
    PACKAGE Pkg, Tail = { 0 };
    WCHAR Path[MAX_PATH], Big[MAX_PATH];
    HANDLE File;
    ULONGLONG Free = 0, NewDir;
    LARGE_INTEGER Pos;
    DWORD Count, DirSize, Crc = 0, Bytes, i, Xor = 0, Got;
    BYTE *Zero;
    LONG Res;
    HRESULT hr;
    BOOL Sparse = TRUE;
    DWORD Ticks;

    if (!GetEnvironmentVariableW(L"APPXSIP_APITEST_BIGDIR", Big, ARRAYSIZE(Big)) || !Big[0])
    {
        skip("over 4 GiB: set APPXSIP_APITEST_BIGDIR to a directory on a volume with 5 GiB free\n");
        return;
    }
    if (!GetDiskFreeSpaceExW(Big, (PULARGE_INTEGER)&Free, NULL, NULL) || Free < 5ULL * 1024 * 1024 * 1024)
    {
        skip("over 4 GiB: %ls has less than 5 GiB free\n", Big);
        return;
    }
    Count = StandardParts(Parts, NULL, NULL, 0);
    BuildPackage(&Pkg, Parts, Count, FORM_ZIP64);
    wsprintfW(Path, L"%ls\\appx-huge-%lx.msix", Big, GetCurrentProcessId());
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        skip("cannot create %ls, error %lu\n", Path, GetLastError());
        FreePackage(&Pkg);
        return;
    }
    if (!DeviceIoControl(File, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &Got, NULL))
    {
        /* no sparse files (the NTFS of this system has none yet): the part is written as zeros and needs the room */
        Sparse = FALSE;
    }
    Zero = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 1024 * 1024);
    for (i = 0; Zero && i < SPARSE_PART_SIZE / (1024 * 1024); i++) Crc = crc32(Crc, Zero, 1024 * 1024);
    if (Zero) Crc = crc32(Crc, Zero, (DWORD)(SPARSE_PART_SIZE % (1024 * 1024)));
    HeapFree(GetProcessHeap(), 0, Zero);

    /* the standard parts, then the local header of the big part, then the hole (or the zeros) */
    ok(WriteChunk(File, Pkg.Data, Pkg.DirOffset), "write failed\n");
    {
        PACKAGE Head = { 0 };

        Add(&Head, "PK\3\4", 4); Add16(&Head, 45); Add16(&Head, 0); Add16(&Head, 0); Add16(&Head, 0x6000); Add16(&Head, 0x5988);
        Add32(&Head, Crc); Add32(&Head, 0xffffffff); Add32(&Head, 0xffffffff); Add16(&Head, 7); Add16(&Head, 20);
        Add(&Head, "big.dat", 7); Add16(&Head, 1); Add16(&Head, 16); Add64(&Head, SPARSE_PART_SIZE); Add64(&Head, SPARSE_PART_SIZE);
        ok(WriteChunk(File, Head.Data, Head.Len), "write failed\n");
        NewDir = Pkg.DirOffset + Head.Len + SPARSE_PART_SIZE;
        FreePackage(&Head);
    }
    Pos.QuadPart = NewDir;
    if (Sparse)
    {
        if (!SetFilePointerEx(File, Pos, NULL, FILE_BEGIN))
        {
            skip("the file cannot grow past 4 GiB, error %lu\n", GetLastError());
            goto done;
        }
    }
    else
    {
        Zero = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 1024 * 1024);
        for (i = 0; Zero && i < SPARSE_PART_SIZE / (1024 * 1024); i++)
            if (!WriteChunk(File, Zero, 1024 * 1024)) break;
        if (!Zero || i != SPARSE_PART_SIZE / (1024 * 1024) || !WriteChunk(File, Zero, (DWORD)(SPARSE_PART_SIZE % (1024 * 1024))))
        {
            skip("the 4 GiB part cannot be written: error %lu after %lu MiB\n", GetLastError(), i);
            HeapFree(GetProcessHeap(), 0, Zero);
            goto done;
        }
        HeapFree(GetProcessHeap(), 0, Zero);
    }
    /* the directory: the standard entries and the entry of the big part, then the zip64 end records */
    DirSize = Pkg.End64Offset - Pkg.DirOffset;
    Add(&Tail, Pkg.Data + Pkg.DirOffset, DirSize);
    Add(&Tail, "PK\1\2", 4); Add16(&Tail, 45); Add16(&Tail, 45); Add16(&Tail, 0); Add16(&Tail, 0); Add16(&Tail, 0x6000);
    Add16(&Tail, 0x5988); Add32(&Tail, Crc); Add32(&Tail, 0xffffffff); Add32(&Tail, 0xffffffff); Add16(&Tail, 7); Add16(&Tail, 20);
    Add16(&Tail, 0); Add16(&Tail, 0); Add16(&Tail, 0); Add32(&Tail, 0); Add32(&Tail, Pkg.DirOffset);
    Add(&Tail, "big.dat", 7); Add16(&Tail, 1); Add16(&Tail, 16); Add64(&Tail, SPARSE_PART_SIZE); Add64(&Tail, SPARSE_PART_SIZE);
    DirSize = Tail.Len;
    Add(&Tail, "PK\6\6", 4); Add64(&Tail, 44); Add16(&Tail, 45); Add16(&Tail, 45); Add32(&Tail, 0); Add32(&Tail, 0);
    Add64(&Tail, Count + 1); Add64(&Tail, Count + 1); Add64(&Tail, DirSize); Add64(&Tail, NewDir);
    Add(&Tail, "PK\6\7", 4); Add32(&Tail, 0); Add64(&Tail, NewDir + DirSize); Add32(&Tail, 1);
    Add(&Tail, "PK\5\6", 4); Add16(&Tail, 0xffff); Add16(&Tail, 0xffff); Add16(&Tail, 0xffff); Add16(&Tail, 0xffff);
    Add32(&Tail, 0xffffffff); Add32(&Tail, 0xffffffff); Add16(&Tail, 0);
    ok(WriteChunk(File, Tail.Data, Tail.Len), "write failed\n");
    CloseHandle(File);
    File = INVALID_HANDLE_VALUE;

    Res = Verify(Path);
    ok(Res == TRUST_E_NOSIGNATURE, "over 4 GiB: unsigned package: 0x%08lx\n", Res);
    Ticks = GetTickCount();
    hr = SignFile(Path, CALG_SHA_256);
    ok(hr == S_OK, "over 4 GiB: signing failed, 0x%08lx\n", hr);
    trace("over 4 GiB: sparse %d, directory at %I64u, signing took %lu ms\n", Sparse, NewDir, GetTickCount() - Ticks);
    if (hr == S_OK)
    {
        LARGE_INTEGER Size = { 0 };

        File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        ok(File != INVALID_HANDLE_VALUE && GetFileSizeEx(File, &Size) && Size.QuadPart > (LONGLONG)(NewDir + DirSize),
           "over 4 GiB: the signed package is not larger: %I64d\n", Size.QuadPart);
        if (File != INVALID_HANDLE_VALUE) CloseHandle(File);
        Ticks = GetTickCount();
        Res = Verify(Path);
        trace("over 4 GiB: signed package %I64d bytes, verify took %lu ms: 0x%08lx\n", Size.QuadPart, GetTickCount() - Ticks, Res);
        ok(Res == PeStatus, "over 4 GiB: signed package: 0x%08lx, a PE file with the same certificate gives 0x%08lx\n", Res, PeStatus);
        /* a byte of the payload file in the first 4 GiB changed after signing */
        File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            Pos.QuadPart = Pkg.DataOffset[P_HELLO] + 3;
            if (SetFilePointerEx(File, Pos, NULL, FILE_BEGIN) && ReadFile(File, &Xor, 1, &Got, NULL) && Got == 1)
            {
                BYTE b = (BYTE)Xor ^ 0x20;

                SetFilePointerEx(File, Pos, NULL, FILE_BEGIN);
                WriteFile(File, &b, 1, &Bytes, NULL);
            }
            CloseHandle(File);
            Res = Verify(Path);
            ok(Res == TRUST_E_BAD_DIGEST, "over 4 GiB: payload byte changed: 0x%08lx\n", Res);
        }
    }
done:
    if (File != INVALID_HANDLE_VALUE) CloseHandle(File);
    DeleteFileW(Path);
    FreePackage(&Tail);
    FreePackage(&Pkg);
}

/* Caller errors of the write and read calls (ours; VERIFY ON ORACLE): a signature message over 4 MiB is refused and the
 * package stays as it was; a handle that has no size (a pipe) is not a package */
static void TestCallerErrors(void)
{
    PART Parts[8];
    PACKAGE Pkg;
    WCHAR Path[MAX_PATH];
    SIP_DISPATCH_INFO Sip = { sizeof(Sip) };
    SIP_SUBJECTINFO Info = { sizeof(Info) };
    GUID Subject = PackageSubject;
    DWORD Count, Index = 7, Size = 0, Before = 0, After = 0, Enc = 0;
    BYTE *Message;
    BOOL Ret;
    HANDLE Read, Write;
    BYTE *Data;

    Count = StandardParts(Parts, NULL, NULL, 0);
    BuildPackage(&Pkg, Parts, Count, FORM_TOOL);
    MakePath(Path, L"appx-caller.msix");
    ok(WriteData(Path, Pkg.Data, Pkg.Len), "write failed\n");
    if (!CryptSIPLoad(&Subject, 0, &Sip) || !Sip.pfPut || !Sip.pfGet)
    {
        skip("the package SIP is not available\n");
        goto out;
    }
    Info.pgSubjectType = &Subject;
    Info.pwsFileName = Path;
    Info.DigestAlgorithm.pszObjId = (LPSTR)szOID_NIST_sha256;
    Message = VirtualAlloc(NULL, 4 * 1024 * 1024 + 1, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (Message)
    {
        Data = ReadData(Path, &Before);
        SetLastError(0xdeadbeef);
        Ret = Sip.pfPut(&Info, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, &Index, 4 * 1024 * 1024 + 1, Message);
        ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "a message over 4 MiB: %d, error %lu\n", Ret, GetLastError());
        HeapFree(GetProcessHeap(), 0, Data);
        Data = ReadData(Path, &After);
        ok(Before == After && Before == Pkg.Len, "a message over 4 MiB: the package changed (%lu to %lu)\n", Before, After);
        HeapFree(GetProcessHeap(), 0, Data);
        VirtualFree(Message, 0, MEM_RELEASE);
    }
    if (CreatePipe(&Read, &Write, NULL, 0))
    {
        SIP_SUBJECTINFO Pipe = { sizeof(Pipe) };

        Pipe.pgSubjectType = &Subject;
        Pipe.hFile = Read;
        Pipe.DigestAlgorithm.pszObjId = (LPSTR)szOID_NIST_sha256;
        SetLastError(0xdeadbeef);
        Ret = Sip.pfGet(&Pipe, &Enc, 0, &Size, NULL);
        ok(!Ret, "a pipe as the package: the message was read\n");
        CloseHandle(Read);
        CloseHandle(Write);
    }
out:
    DeleteFileW(Path);
    FreePackage(&Pkg);
}

START_TEST(AppxSip)
{
    HMODULE Mssign = LoadLibraryW(L"mssign32.dll");
    LONG Untrusted, Trusted;
    HCERTSTORE Root;
    DWORD Len;

    pSignerSign = Mssign ? (PFN_SignerSign)GetProcAddress(Mssign, "SignerSign") : NULL;
    if (!pSignerSign)
    {
        skip("mssign32 SignerSign is not available\n");
        return;
    }
    /* A new directory for every run: without a time stamp, wintrust checks the certificate at the file's creation
     * time, and a file made again under a name deleted moments before can get the old file's creation time back
     * (file name tunnelling), which is before this run's certificate */
    GetTempPathW(ARRAYSIZE(Dir), Dir);
    Len = wcslen(Dir);
    if (Len && Dir[Len - 1] == L'\\')
        Dir[Len - 1] = 0;
    wsprintfW(Dir + wcslen(Dir), L"\\appxsip-%lx-%lx", GetCurrentProcessId(), GetTickCount());
    if (!CreateDirectoryW(Dir, NULL))
    {
        skip("cannot create %ls, error 0x%08lx\n", Dir, GetLastError());
        return;
    }
    MakeBlockMap();
    if (!MakeCertificate())
    {
        skip("cannot make a test certificate\n");
        FreeCertificate();
        RemoveDirectoryW(Dir);
        return;
    }

    TestSip();

    /* root not trusted: the same status as an Authenticode PE file */
    Untrusted = PeStatus();
    ok(Untrusted == CERT_E_UNTRUSTEDROOT || Untrusted == CERT_E_CHAINING, "PE file: 0x%08lx\n", Untrusted);
    TestForm(FORM_TOOL, NULL, NULL, 0, Untrusted, "zip64+descriptors+deflate");
    TestForm(FORM_PLAIN, NULL, NULL, 0, Untrusted, "plain");
    TestForm(FORM_ZIP64, NULL, NULL, 0, Untrusted, "zip64");
    TestForm(FORM_DESCRIPTOR | FORM_DEFLATE, NULL, NULL, 0, Untrusted, "descriptors+deflate");
    TestForm(FORM_TOOL, "AppxMetadata/CodeIntegrity.cat", CodeIntegrity, sizeof(CodeIntegrity), Untrusted,
             "with CodeIntegrity.cat");
    BundleNames = TRUE;
    TestForm(FORM_PLAIN, "AppxMetadata/AppxBundleManifest.xml", BundleManifest, sizeof(BundleManifest) - 1, Untrusted,
             "bundle");
    BundleNames = FALSE;
    TestNames(Untrusted);
    TestReader();
    TestBigManifest();
    TestBadLayouts(Untrusted);
    TestRefusals();
    TestBlockMap(Untrusted);
    TestCallerErrors();
    TestSparseZip64(Untrusted);

    /* the root trusted: trusted */
    Root = OpenRoot();
    if (Root && CertAddCertificateContextToStore(Root, TestCert, CERT_STORE_ADD_REPLACE_EXISTING, NULL))
    {
        Trusted = PeStatus();
        ok(Trusted == 0, "PE file, root trusted: 0x%08lx\n", Trusted);
        TestForm(FORM_TOOL, NULL, NULL, 0, 0, "trusted zip64+descriptors+deflate");
        TestForm(FORM_PLAIN, NULL, NULL, 0, 0, "trusted plain");
        {
            const CERT_CONTEXT *Added = CertFindCertificateInStore(Root, X509_ASN_ENCODING, 0, CERT_FIND_EXISTING,
                                                                   TestCert, NULL);

            ok(Added && CertDeleteCertificateFromStore(Added), "cannot remove the test root, error 0x%08lx\n",
               GetLastError());
        }
    }
    else
        skip("cannot add the test root to the machine's root store, error 0x%08lx\n", GetLastError());
    if (Root)
        CertCloseStore(Root, 0);

    FreeCertificate();
    ok(RemoveDirectoryW(Dir), "cannot remove %ls, error 0x%08lx\n", Dir, GetLastError());
}
