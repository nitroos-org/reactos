/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WinVerifyTrust of signed cabinets and signed Windows Installer files
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The test makes small cabinets and packages, computes the digest of what the signature covers from its own description
 * of the file, signs it with a throwaway key and a self-signed certificate (in no store, so
 * the chain is never trusted) and checks what the object step of the verification says.
 */

#define COBJMACROS
#include <apitest.h>
#include <winuser.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <mssip.h>
#include <objbase.h>

/*
 * A growing buffer
 */
typedef struct
{
    BYTE Data[0x8000];
    DWORD Len;
} BUFFER;

static void Add(BUFFER *Buf, const void *Data, DWORD Len)
{
    if (Buf->Len + Len > sizeof(Buf->Data))
    {
        ok(FALSE, "buffer too small\n");
        return;
    }
    memcpy(Buf->Data + Buf->Len, Data, Len);
    Buf->Len += Len;
}

static void Fill(BUFFER *Buf, BYTE Value, DWORD Len)
{
    while (Len--)
        Add(Buf, &Value, 1);
}

static void Add16(BUFFER *Buf, WORD Value)
{
    Add(Buf, &Value, sizeof(Value));
}

static void Add32(BUFFER *Buf, DWORD Value)
{
    Add(Buf, &Value, sizeof(Value));
}

static void Put32(BUFFER *Buf, DWORD Offset, DWORD Value)
{
    memcpy(Buf->Data + Offset, &Value, sizeof(Value));
}

/*
 * Signatures
 */
static HCRYPTPROV Prov;
static const CERT_CONTEXT *Cert;
static WCHAR Container[64], TempDir[MAX_PATH];

typedef struct
{
    const char *Name;
    ALG_ID Id;
    BYTE Der[16];       /* AlgorithmIdentifier */
    DWORD DerLen;
} ALGORITHM;

static const ALGORITHM Sha1 =
    { "SHA-1", CALG_SHA1, { 0x30, 9, 6, 5, 0x2b, 0x0e, 3, 2, 0x1a, 5, 0 }, 11 };
static const ALGORITHM Sha256 =
    { "SHA-256", CALG_SHA_256, { 0x30, 13, 6, 9, 0x60, 0x86, 0x48, 1, 0x65, 3, 4, 2, 1, 5, 0 }, 15 };

/* The data types of the two kinds of files, as in the signatures of real ones: SpcCabData with the obsolete file link, and
 * SpcSipInfo with the identifier of the Windows Installer package */
static const BYTE CabType[] =
{
    0x30, 0x2c, 6, 10, 0x2b, 6, 1, 4, 1, 0x82, 0x37, 2, 1, 25, 0xa2, 0x1e, 0x80, 0x1c, 0, '<', 0, '<', 0, '<', 0, 'O', 0, 'b',
    0, 's', 0, 'o', 0, 'l', 0, 'e', 0, 't', 0, 'e', 0, '>', 0, '>', 0, '>'
};
/* A cabinet signed with page hashes: SpcLink with a serialized object that holds them (type 1.3.6.1.4.1.311.2.5.1). The
 * hashes here are not those of the cabinet */
static const BYTE CabLinkType[] =
{
    0x30, 0x4a, 6, 10, 0x2b, 6, 1, 4, 1, 0x82, 0x37, 2, 1, 28, 0xa1, 0x3c, 4, 0x10, 0xa6, 0xb5, 0x86, 0xd5, 0xb4, 0xa1, 0x24,
    0x66, 0xae, 5, 0xa2, 0x17, 0xda, 0x8e, 0x60, 0xd6, 4, 0x28, 0x31, 0x26, 0x30, 0x24, 6, 10, 0x2b, 6, 1, 4, 1, 0x82, 0x37, 2,
    5, 1, 0x31, 0x16, 4, 0x14, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20
};
static const BYTE MsiType[] =
{
    0x30, 0x32, 6, 10, 0x2b, 6, 1, 4, 1, 0x82, 0x37, 2, 1, 30, 0x30, 0x24, 2, 1, 2, 4, 0x10, 0xf1, 0x10, 0x0c, 0, 0, 0, 0, 0,
    0xc0, 0, 0, 0, 0, 0, 0, 0x46, 2, 1, 0, 2, 1, 0, 2, 1, 0, 2, 1, 0, 2, 1, 0
};

#define MSI_TYPE_VERSION    18      /* where its version is */

/* SpcPeImageData of a PE image, without flags and with the obsolete file link; the link alone with an identifier of no known
 * kind of file */
static const BYTE PeType[] =
{
    0x30, 0x33, 6, 10, 0x2b, 6, 1, 4, 1, 0x82, 0x37, 2, 1, 15, 0x30, 0x25, 3, 1, 0, 0xa0, 0x20, 0xa2, 0x1e, 0x80, 0x1c, 0, '<', 0,
    '<', 0, '<', 0, 'O', 0, 'b', 0, 's', 0, 'o', 0, 'l', 0, 'e', 0, 't', 0, 'e', 0, '>', 0, '>', 0, '>'
};
static const BYTE UnknownType[] =
{
    0x30, 0x2c, 6, 10, 0x2b, 6, 1, 4, 1, 0x82, 0x37, 2, 1, 16, 0xa2, 0x1e, 0x80, 0x1c, 0, '<', 0, '<', 0, '<', 0, 'O', 0, 'b',
    0, 's', 0, 'o', 0, 'l', 0, 'e', 0, 't', 0, 'e', 0, '>', 0, '>', 0, '>'
};

static BOOL MakeSigner(void)
{
    CERT_NAME_BLOB Name;
    CRYPT_KEY_PROV_INFO KeyProv = { 0 };
    HCRYPTKEY Key;
    BYTE Encoded[128];

    wsprintfW(Container, L"CabMsiDigest%08lx%08lx", GetCurrentProcessId(), GetTickCount());
    if (!CryptAcquireContextW(&Prov, Container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET))
        return FALSE;
    if (!CryptGenKey(Prov, AT_SIGNATURE, 2048 << 16, &Key))
        return FALSE;
    CryptDestroyKey(Key);
    Name.pbData = Encoded;
    Name.cbData = sizeof(Encoded);
    if (!CertStrToNameW(X509_ASN_ENCODING, L"CN=Cabinet digest test", CERT_X500_NAME_STR, NULL, Encoded, &Name.cbData, NULL))
        return FALSE;
    KeyProv.pwszContainerName = Container;
    KeyProv.pwszProvName = (LPWSTR)MS_ENH_RSA_AES_PROV_W;
    KeyProv.dwProvType = PROV_RSA_AES;
    KeyProv.dwKeySpec = AT_SIGNATURE;
    Cert = CertCreateSelfSignCertificate(Prov, &Name, 0, &KeyProv, NULL, NULL, NULL, NULL);
    return Cert != NULL;
}

static void FreeSigner(void)
{
    if (Cert)
        CertFreeCertificateContext(Cert);
    if (Prov)
    {
        CryptReleaseContext(Prov, 0);
        CryptAcquireContextW(&Prov, Container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
    }
}

static DWORD Digest(const ALGORITHM *Alg, const BUFFER *Hashed, BYTE *Out)
{
    HCRYPTHASH Hash;
    DWORD Len = 32;

    if (!CryptCreateHash(Prov, Alg->Id, 0, 0, &Hash))
        return 0;
    if (!CryptHashData(Hash, Hashed->Data, Hashed->Len, 0) || !CryptGetHashParam(Hash, HP_HASHVAL, Out, &Len, 0))
        Len = 0;
    CryptDestroyHash(Hash);
    return Len;
}

/* The signed message over an SpcIndirectDataContent of the data type TYPE and the digest of HASHED */
static BOOL Sign(const BYTE *Type, const ALGORITHM *Alg, const BUFFER *Hashed, BYTE *Msg, DWORD *MsgLen)
{
    CMSG_SIGNER_ENCODE_INFO Signer = { sizeof(Signer) };
    CMSG_SIGNED_ENCODE_INFO Info = { sizeof(Info) };
    CERT_BLOB CertBlob = { Cert->cbCertEncoded, Cert->pbCertEncoded };
    BYTE Content[160], Value[32], *p = Content;
    DWORD Len = Digest(Alg, Hashed, Value), TypeLen = Type[1] + 2;
    HCRYPTMSG Handle;
    BOOL Ret;

    ok(Len != 0, "no digest, error 0x%08lx\n", GetLastError());
    *p++ = 0x30;
    *p++ = (BYTE)(TypeLen + 2 + Alg->DerLen + 2 + Len);
    memcpy(p, Type, TypeLen);
    p += TypeLen;
    *p++ = 0x30;
    *p++ = (BYTE)(Alg->DerLen + 2 + Len);
    memcpy(p, Alg->Der, Alg->DerLen);
    p += Alg->DerLen;
    *p++ = 4;
    *p++ = (BYTE)Len;
    memcpy(p, Value, Len);
    p += Len;

    Signer.pCertInfo = Cert->pCertInfo;
    Signer.hCryptProv = Prov;
    Signer.dwKeySpec = AT_SIGNATURE;
    Signer.HashAlgorithm.pszObjId = (LPSTR)szOID_NIST_sha256;
    Info.cSigners = 1;
    Info.rgSigners = &Signer;
    Info.cCertEncoded = 1;
    Info.rgCertEncoded = &CertBlob;
    Handle = CryptMsgOpenToEncode(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, CMSG_SIGNED, &Info,
                                  (LPSTR)SPC_INDIRECT_DATA_OBJID, NULL);
    Ret = Handle && CryptMsgUpdate(Handle, Content, (DWORD)(p - Content), TRUE) &&
          CryptMsgGetParam(Handle, CMSG_CONTENT_PARAM, 0, Msg, MsgLen);
    ok(Ret, "no signed message, error 0x%08lx\n", GetLastError());
    if (Handle)
        CryptMsgClose(Handle);
    return Ret;
}

/*
 * Verification
 */
static void TempFile(WCHAR *Path, const WCHAR *Extension)
{
    wsprintfW(Path, L"%lscabmsi-%lx.%ls", TempDir, GetCurrentProcessId(), Extension);
}

static void Save(const WCHAR *Path, const BUFFER *Buf)
{
    HANDLE File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD Written = 0;

    ok(File != INVALID_HANDLE_VALUE, "create failed, error %lu\n", GetLastError());
    WriteFile(File, Buf->Data, Buf->Len, &Written, NULL);
    ok(Written == Buf->Len, "wrote %lu of %lu bytes\n", Written, Buf->Len);
    CloseHandle(File);
}

/* The error of the object step, the one that compares the digest of the file */
static DWORD ObjectStep(const WCHAR *Path, GUID *KnownSubject)
{
    GUID Action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_FILE_INFO FileInfo = { sizeof(FileInfo), Path };
    WINTRUST_DATA Data = { sizeof(Data) };
    CRYPT_PROVIDER_DATA *Provider;
    DWORD Step = 0xdeadbeef;
    LONG Ret;

    FileInfo.pgKnownSubject = KnownSubject;
    Data.dwUIChoice = WTD_UI_NONE;
    Data.fdwRevocationChecks = WTD_REVOKE_NONE;
    Data.dwUnionChoice = WTD_CHOICE_FILE;
    Data.pFile = &FileInfo;
    Data.dwStateAction = WTD_STATEACTION_VERIFY;
    Data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
    Ret = WinVerifyTrust(INVALID_HANDLE_VALUE, &Action, &Data);
    ok(Ret != ERROR_SUCCESS, "a signer nobody trusts is trusted\n");
    Provider = WTHelperProvDataFromStateData(Data.hWVTStateData);
    ok(Provider != NULL, "no provider data\n");
    if (Provider && Provider->padwTrustStepErrors)
        Step = Provider->padwTrustStepErrors[TRUSTERROR_STEP_FINAL_OBJPROV];
    Data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(INVALID_HANDLE_VALUE, &Action, &Data);
    return Step;
}

/*
 * Cabinets
 */
#define CAB_RESERVE     40      /* behind the header and the three sizes */
#define CAB_PLACE       (CAB_RESERVE + 4 + CabShape.Other)      /* offset and size of the signature, 8 bytes */
#define CAB_FOLDER      (CAB_PLACE + 16)                        /* behind the reserved area of the header */

/* What differs from the usual signed cabinet */
static struct
{
    DWORD Other;            /* length of the first part of the reserved area of the header */
    BOOL Last;              /* the last 8 bytes of that area are set */
    BYTE Reserve;           /* reserved in a folder and in a data block */
    BOOL NoLength;          /* the second part has the length 0 */
    BOOL Padded;            /* zero bytes up to a multiple of 8 behind the signature, counted in its size */
    DWORD More;             /* that many zero bytes more */
} CabShape;

/* A cabinet of one stored file, with room for the place of the signature */
static void MakeCabinet(BUFFER *Cab)
{
    static const char Text[] = "The quick brown fox jumps over the lazy dog.";

    Cab->Len = 0;
    Add(Cab, "MSCF", 4);
    Add32(Cab, 0);                      /* checksum of the header */
    Add32(Cab, 0);                      /* size of the cabinet, below */
    Add32(Cab, 0);
    Add32(Cab, CAB_FOLDER + 8 + CabShape.Reserve);      /* the first file */
    Add32(Cab, 0);
    Add16(Cab, 0x0103);                 /* version */
    Add16(Cab, 1);                      /* folders */
    Add16(Cab, 1);                      /* files */
    Add16(Cab, 4);                      /* there are reserved areas */
    Add16(Cab, 0x1234);                 /* set */
    Add16(Cab, 0);                      /* number in the set */
    Add16(Cab, (WORD)(CAB_FOLDER - CAB_RESERVE));   /* reserved in the header, in a folder and in a data block */
    Fill(Cab, CabShape.Reserve, 2);
    Add16(Cab, (WORD)CabShape.Other);
    Add16(Cab, CabShape.NoLength ? 0 : 16);
    Fill(Cab, 0x5a, CabShape.Other);
    Fill(Cab, 0, 8);
    Fill(Cab, CabShape.Last ? 0x77 : 0, 8);
    Add32(Cab, CAB_FOLDER + 8 + CabShape.Reserve + 24); /* the folder: its first data block */
    Add16(Cab, 1);
    Add16(Cab, 0);
    Fill(Cab, 0, CabShape.Reserve);
    Add32(Cab, sizeof(Text));           /* the file */
    Add32(Cab, 0);
    Add16(Cab, 0);
    Add16(Cab, 0x5b21);
    Add16(Cab, 0x6000);
    Add16(Cab, 0x20);
    Add(Cab, "fox.txt", 8);
    Add32(Cab, 0);                      /* the data block, without a checksum */
    Add16(Cab, sizeof(Text));
    Add16(Cab, sizeof(Text));
    Fill(Cab, 0, CabShape.Reserve);
    Add(Cab, Text, sizeof(Text));
    Put32(Cab, 8, Cab->Len);
    Put32(Cab, CAB_PLACE, Cab->Len);
}

/* Sign the cabinet; returns its size without the signature */
static DWORD SignCabinet(BUFFER *Cab, const BYTE *Type, const ALGORITHM *Alg)
{
    static BUFFER Hashed;
    static BYTE Msg[4096];
    DWORD MsgLen = sizeof(Msg), Size = Cab->Len, Padding = 0;

    Hashed.Len = 0;
    Add(&Hashed, Cab->Data, 4);
    Add(&Hashed, Cab->Data + 8, 28);
    Add(&Hashed, Cab->Data + CAB_RESERVE, 2);
    Add(&Hashed, Cab->Data + CAB_RESERVE + 4, CabShape.Other);
    Add(&Hashed, Cab->Data + CAB_FOLDER, Size - CAB_FOLDER);
    if (Sign(Type, Alg, &Hashed, Msg, &MsgLen))
    {
        if (CabShape.Padded)
            Padding = (8 - MsgLen % 8) % 8 + CabShape.More;
        Put32(Cab, CAB_PLACE + 4, MsgLen + Padding);
        Add(Cab, Msg, MsgLen);
        Fill(Cab, 0, Padding);
    }
    return Size;
}

static void TestCabinet(void)
{
    const ALGORITHM *Algs[] = { &Sha256, &Sha1 };
    const BYTE *OtherTypes[] = { MsiType, PeType, UnknownType };
    static BUFFER Cab;
    WCHAR Path[MAX_PATH];
    unsigned int i;
    DWORD Step;

    TempFile(Path, L"cab");
    for (i = 0; i < ARRAYSIZE(Algs); i++)
    {
        MakeCabinet(&Cab);
        SignCabinet(&Cab, CabType, Algs[i]);
        Save(Path, &Cab);
        Step = ObjectStep(Path, NULL);
        ok(Step == ERROR_SUCCESS, "signed cabinet, %s: object step 0x%08lx\n", Algs[i]->Name, Step);

        MakeCabinet(&Cab);
        SignCabinet(&Cab, CabLinkType, Algs[i]);
        Save(Path, &Cab);
        Step = ObjectStep(Path, NULL);
        ok(Step == ERROR_SUCCESS, "cabinet signed with page hashes, %s: object step 0x%08lx\n", Algs[i]->Name, Step);
    }

    /* The shapes and the other data types that Windows 10 takes as well */
    CabShape.Other = 8;
    MakeCabinet(&Cab);
    SignCabinet(&Cab, CabType, &Sha256);
    Save(Path, &Cab);
    Step = ObjectStep(Path, NULL);
    ok(Step == ERROR_SUCCESS, "signed cabinet with 8 bytes in front of the place of the signature: object step 0x%08lx\n", Step);
    CabShape.Other = 0;
    CabShape.Last = TRUE;
    MakeCabinet(&Cab);
    SignCabinet(&Cab, CabType, &Sha256);
    Save(Path, &Cab);
    Step = ObjectStep(Path, NULL);
    ok(Step == ERROR_SUCCESS, "signed cabinet, the last 8 reserved bytes set: object step 0x%08lx\n", Step);
    CabShape.Last = FALSE;
    CabShape.Padded = TRUE;
    MakeCabinet(&Cab);
    SignCabinet(&Cab, CabType, &Sha256);
    Save(Path, &Cab);
    Step = ObjectStep(Path, NULL);
    ok(Step == ERROR_SUCCESS, "signed cabinet, the signature padded to a multiple of 8 bytes: object step 0x%08lx\n", Step);
    CabShape.Padded = FALSE;
    for (i = 0; i < ARRAYSIZE(OtherTypes); i++)
    {
        MakeCabinet(&Cab);
        SignCabinet(&Cab, OtherTypes[i], &Sha256);
        Save(Path, &Cab);
        Step = ObjectStep(Path, NULL);
        ok(Step == ERROR_SUCCESS, "cabinet with data type %u of another kind: object step 0x%08lx\n", i, Step);
    }
    ok(DeleteFileW(Path), "delete failed, error %lu\n", GetLastError());
}

/*
 * Windows Installer packages
 *
 * They are made with StgCreateDocfile: Windows 10 takes no other compound file that a test of ours has made.
 */
typedef struct
{
    WCHAR Name[32];
    int Type, Parent;
    const BYTE *Data;
    DWORD Len;
    BYTE ClassId[16];
} ELEMENT;

static ELEMENT Elements[16];
static int ElementCount;
static BYTE Pattern[6000];

static const WCHAR SignatureName[] = L"\5DigitalSignature";
static const WCHAR SignatureExName[] = L"\5MsiDigitalSignatureEx";
/* the class of a Windows Installer package */
static const BYTE DatabaseClass[16] = { 0x84, 0x10, 0x0c, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46 };

static int AddElement(int Type, int Parent, const WCHAR *Name, const BYTE *Data, DWORD Len)
{
    ELEMENT *Element = &Elements[ElementCount];

    memset(Element, 0, sizeof(*Element));
    lstrcpyW(Element->Name, Name);
    Element->Type = Type;
    Element->Parent = Parent;
    Element->Data = Data;
    Element->Len = Len;
    return ElementCount++;
}

/* The order of the digest: by the bytes of the names */
static int DigestOrder(const ELEMENT *a, const ELEMENT *b)
{
    int LenA = lstrlenW(a->Name) * sizeof(WCHAR), LenB = lstrlenW(b->Name) * sizeof(WCHAR);
    int Diff = memcmp(a->Name, b->Name, min(LenA, LenB));

    return Diff ? Diff : LenA - LenB;
}

static int Children(int Parent, int *List)
{
    int Count = 0, i, j;

    for (i = 1; i < ElementCount; i++)
    {
        if (Elements[i].Parent != Parent)
            continue;
        for (j = Count++; j && DigestOrder(&Elements[List[j - 1]], &Elements[i]) > 0; j--)
            List[j] = List[j - 1];
        List[j] = i;
    }
    return Count;
}

/* The elements of the storage INDEX, in the order in which they were added */
static void WriteStorage(IStorage *Storage, int Index)
{
    const DWORD Mode = STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE;
    IStorage *Inner;
    IStream *Stream;
    HRESULT hr;
    int i;

    hr = IStorage_SetClass(Storage, (const CLSID *)Elements[Index].ClassId);
    ok(hr == S_OK, "SetClass failed, 0x%08lx\n", hr);
    for (i = 1; i < ElementCount; i++)
    {
        if (Elements[i].Parent != Index)
            continue;
        if (Elements[i].Type == STGTY_STREAM)
        {
            hr = IStorage_CreateStream(Storage, Elements[i].Name, Mode, 0, 0, &Stream);
            ok(hr == S_OK, "CreateStream failed, 0x%08lx\n", hr);
            if (FAILED(hr))
                continue;
            hr = IStream_Write(Stream, Elements[i].Data, Elements[i].Len, NULL);
            ok(hr == S_OK, "Write failed, 0x%08lx\n", hr);
            IStream_Release(Stream);
        }
        else
        {
            hr = IStorage_CreateStorage(Storage, Elements[i].Name, Mode, 0, 0, &Inner);
            ok(hr == S_OK, "CreateStorage failed, 0x%08lx\n", hr);
            if (FAILED(hr))
                continue;
            WriteStorage(Inner, i);
            IStorage_Release(Inner);
        }
    }
}

static void WritePackage(const WCHAR *Path)
{
    IStorage *Root;
    HRESULT hr;

    hr = StgCreateDocfile(Path, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &Root);
    ok(hr == S_OK, "StgCreateDocfile failed, 0x%08lx\n", hr);
    if (FAILED(hr))
        return;
    WriteStorage(Root, 0);
    IStorage_Commit(Root, STGC_DEFAULT);
    IStorage_Release(Root);
}

/* The content of the elements in the order of the digest, then the class of the storage */
static void HashContent(BUFFER *Hashed, int Storage)
{
    int List[16], Count = Children(Storage, List), i;

    for (i = 0; i < Count; i++)
    {
        if (Elements[List[i]].Type == STGTY_STREAM)
            Add(Hashed, Elements[List[i]].Data, Elements[List[i]].Len);
        else
            HashContent(Hashed, List[i]);
    }
    Add(Hashed, Elements[Storage].ClassId, 16);
}

/* The names, classes, sizes, state bits and times, for the extended signature stream. Streams have no times and nothing
 * here has state bits; the packages with that stream have no inner storages, which would have times */
static void HashDirectory(BUFFER *Hashed)
{
    int List[16], Count = Children(0, List), i;

    Add(Hashed, Elements[0].ClassId, 16);
    Add32(Hashed, 0);
    for (i = 0; i < Count; i++)
    {
        const ELEMENT *Element = &Elements[List[i]];

        ok(Element->Type == STGTY_STREAM, "a storage in a package with the extended signature\n");
        Add(Hashed, Element->Name, lstrlenW(Element->Name) * sizeof(WCHAR));
        Add32(Hashed, Element->Len);
        Fill(Hashed, 0, 4 + 16);
    }
}

/* A compound file with the class of a package: a large stream, small ones whose order in the file is not their order in
 * the digest, and if wanted a storage with streams of its own */
static void MakePackage(BOOL WithStorage)
{
    int Storage;

    ElementCount = 0;
    AddElement(STGTY_STORAGE, -1, L"", NULL, 0);
    memcpy(Elements[0].ClassId, DatabaseClass, sizeof(DatabaseClass));
    AddElement(STGTY_STREAM, 0, L"Table", Pattern, 5000);
    AddElement(STGTY_STREAM, 0, L"alpha", Pattern + 7, 100);
    AddElement(STGTY_STREAM, 0, L"Be", Pattern + 300, 300);
    AddElement(STGTY_STREAM, 0, L"\x4840\x3f3f\x4571", Pattern + 30, 50);
    AddElement(STGTY_STREAM, 0, L"\x0142y", Pattern + 2, 41);
    if (!WithStorage)
        return;
    Storage = AddElement(STGTY_STORAGE, 0, L"Inner", NULL, 0);
    memset(Elements[Storage].ClassId, 0x31, 16);
    AddElement(STGTY_STREAM, Storage, L"Zeta", Pattern + 11, 70);
    AddElement(STGTY_STREAM, Storage, L"Eta", Pattern + 12, 71);
}

/* Sign the elements: adds the signature, with a data type of the version VERSION, and the extended one if wanted */
static void SignPackage(const ALGORITHM *Alg, BYTE Version, BOOL Extended)
{
    static BUFFER Hashed;
    static BYTE Msg[4096], Value[32];
    BYTE Type[sizeof(MsiType)];
    DWORD MsgLen = sizeof(Msg), Len = 0;

    memcpy(Type, MsiType, sizeof(Type));
    Type[MSI_TYPE_VERSION] = Version;
    Hashed.Len = 0;
    if (Extended)
    {
        HashDirectory(&Hashed);
        Len = Digest(Alg, &Hashed, Value);
        Hashed.Len = 0;
        Add(&Hashed, Value, Len);
    }
    HashContent(&Hashed, 0);
    if (Extended)
        AddElement(STGTY_STREAM, 0, SignatureExName, Value, Len);
    if (Sign(Type, Alg, &Hashed, Msg, &MsgLen))
        AddElement(STGTY_STREAM, 0, SignatureName, Msg, MsgLen);
}

static void TestPackage(void)
{
    const ALGORITHM *Algs[] = { &Sha256, &Sha1 };
    static const struct
    {
        const char *Name;
        BYTE Version;
        BOOL Extended, WithStorage;
    } Shapes[] =
    {
        { "version 0", 0, FALSE, FALSE },
        { "version 1", 1, FALSE, FALSE },
        { "version 1, an inner storage", 1, FALSE, TRUE },
        { "version 1, with the extended signature", 1, TRUE, FALSE },
        { "version 2, with the extended signature", 2, TRUE, FALSE },
    };
    WCHAR Path[MAX_PATH];
    unsigned int i, j;
    DWORD Step;

    TempFile(Path, L"msi");
    for (i = 0; i < ARRAYSIZE(Algs); i++)
    {
        for (j = 0; j < ARRAYSIZE(Shapes); j++)
        {
            MakePackage(Shapes[j].WithStorage);
            SignPackage(Algs[i], Shapes[j].Version, Shapes[j].Extended);
            WritePackage(Path);
            Step = ObjectStep(Path, NULL);
            ok(Step == ERROR_SUCCESS, "signed package, %s, %s: object step 0x%08lx\n", Algs[i]->Name, Shapes[j].Name, Step);
        }

        /* the names of the signature streams mean nothing in an inner storage: the streams are content */
        MakePackage(TRUE);
        AddElement(STGTY_STREAM, 6, SignatureName, Pattern + 20, 90);
        AddElement(STGTY_STREAM, 6, SignatureExName, Pattern + 21, 32);
        SignPackage(Algs[i], 1, FALSE);
        WritePackage(Path);
        Step = ObjectStep(Path, NULL);
        ok(Step == ERROR_SUCCESS, "signed package, %s, signature names in a storage: object step 0x%08lx\n", Algs[i]->Name, Step);
    }
    ok(DeleteFileW(Path), "delete failed, error %lu\n", GetLastError());
}

START_TEST(CabMsiDigest)
{
    unsigned int i;

    for (i = 0; i < sizeof(Pattern); i++)
        Pattern[i] = (BYTE)(i * 7 + (i >> 8));
    GetTempPathW(ARRAYSIZE(TempDir), TempDir);
    CoInitialize(NULL);
    if (MakeSigner())
    {
        TestCabinet();
        TestPackage();
    }
    else
    {
        skip("no signer, error 0x%08lx\n", GetLastError());
    }
    FreeSigner();
    CoUninitialize();
}
