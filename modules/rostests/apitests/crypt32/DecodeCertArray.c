/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Certificate arrays of messages and OCSP responses with an item that is not a certificate
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * An item that cannot be decoded as a certificate is left out. The certificates before and after it, the CRL and the
 * signer that follow are the same as without it.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>

#define ENCODING (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)
#define CERTS    3

typedef struct
{
    DWORD Size;
    BYTE Data[4096];
} DER;

/* Two items that are no certificates, one shorter and one longer than a certificate of this test */
static const BYTE Short[] = { 0x30, 0x03, 0x02, 0x01, 0x05 };
static BYTE Long[600] = { 0x30, 0x82, 0x02, 0x54, 0x04, 0x82, 0x02, 0x50 };

static const BYTE Crl[] = { 0x30, 0x03, 0x02, 0x01, 0x07 };
static const BYTE DataOid[] = { 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x01 };
static const BYTE SignedOid[] = { 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x02 };
static const BYTE Algorithm[] = { 0x30, 0x04, 0x06, 0x02, 0x2a, 0x03 };
static const BYTE One[] = { 0x02, 0x01, 0x01 };
static const BYTE Signature[] = { 0x03, 0x03, 0x00, 0x55, 0xaa };
/* version, issuer and serial number, SHA-1, key algorithm, signature */
static const BYTE Signer[] =
{
    0x30, 0x1e, 0x02, 0x01, 0x01, 0x30, 0x05, 0x30, 0x00, 0x02, 0x01, 0x05,
    0x30, 0x07, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a, 0x30, 0x04, 0x06, 0x02, 0x2a, 0x04, 0x04, 0x03, 0x01, 0x02, 0x03
};

static BYTE g_Cert[CERTS][256];
static DWORD g_Size[CERTS];
static DER g_Items, g_Inner, g_Der;

static VOID Add(DER *Der, const VOID *Data, DWORD Size)
{
    memcpy(Der->Data + Der->Size, Data, Size);
    Der->Size += Size;
}

/* One item with its tag and length */
static VOID AddItem(DER *Der, BYTE Tag, const DER *Content)
{
    BYTE Header[4] = { Tag, (BYTE)Content->Size };
    DWORD Length = 2;

    if (Content->Size >= 0x100)
    {
        Header[1] = 0x82;
        Header[2] = (BYTE)(Content->Size >> 8);
        Header[3] = (BYTE)Content->Size;
        Length = 4;
    }
    else if (Content->Size >= 0x80)
    {
        Header[1] = 0x81;
        Header[2] = (BYTE)Content->Size;
        Length = 3;
    }
    Add(Der, Header, Length);
    Add(Der, Content->Data, Content->Size);
}

/* Certificates of different lengths; nothing looks at the key or the signature */
static BOOL MakeCerts(VOID)
{
    static const BYTE Serial[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    static BYTE EmptyName[] = { 0x30, 0x00 }, Key[] = { 1, 2, 3, 4 };
    DWORD i;

    for (i = 0; i < CERTS; i++)
    {
        CERT_INFO Info = { CERT_V1 };
        CERT_SIGNED_CONTENT_INFO Signed = { { 0 } };
        BYTE ToBeSigned[200];

        Info.SerialNumber.cbData = 1 + 7 * i;
        Info.SerialNumber.pbData = (BYTE *)Serial;
        Info.SignatureAlgorithm.pszObjId = (PSTR)"1.2.3";
        Info.Issuer.cbData = Info.Subject.cbData = sizeof(EmptyName);
        Info.Issuer.pbData = Info.Subject.pbData = EmptyName;
        GetSystemTimeAsFileTime(&Info.NotBefore);
        Info.NotAfter = Info.NotBefore;
        Info.SubjectPublicKeyInfo.Algorithm.pszObjId = (PSTR)"1.2.3";
        Info.SubjectPublicKeyInfo.PublicKey.cbData = sizeof(Key);
        Info.SubjectPublicKeyInfo.PublicKey.pbData = Key;
        Signed.ToBeSigned.cbData = sizeof(ToBeSigned);
        Signed.ToBeSigned.pbData = ToBeSigned;
        if (!CryptEncodeObject(ENCODING, X509_CERT_TO_BE_SIGNED, &Info, ToBeSigned, &Signed.ToBeSigned.cbData))
            return FALSE;
        Signed.SignatureAlgorithm.pszObjId = (PSTR)"1.2.3";
        Signed.Signature.cbData = sizeof(Key);
        Signed.Signature.pbData = Key;
        g_Size[i] = sizeof(g_Cert[i]);
        if (!CryptEncodeObject(ENCODING, X509_CERT, &Signed, g_Cert[i], &g_Size[i]))
            return FALSE;
    }
    return TRUE;
}

/* Form: a digit is that certificate, s and l are the short and the long item. Returns the number of certificates. */
static DWORD MakeItems(const char *Form, DWORD Expected[])
{
    DWORD Count = 0;

    g_Items.Size = 0;
    for (; *Form; Form++)
    {
        if (*Form == 's')
            Add(&g_Items, Short, sizeof(Short));
        else if (*Form == 'l')
            Add(&g_Items, Long, sizeof(Long));
        else
        {
            Expected[Count] = *Form - '0';
            Add(&g_Items, g_Cert[Expected[Count]], g_Size[Expected[Count]]);
            Count++;
        }
    }
    return Count;
}

static VOID CheckResponse(const char *Form, const OCSP_BASIC_SIGNED_RESPONSE_INFO *Info, DWORD Size, const DWORD Expected[], DWORD Count)
{
    const OCSP_SIGNATURE_INFO *Sig = &Info->SignatureInfo;
    DWORD i;

    ok(Sig->cCertEncoded == Count, "%s: %lu certificates, not %lu\n", Form, Sig->cCertEncoded, Count);
    if (Sig->cCertEncoded != Count)
        return;
    for (i = 0; i < Count; i++)
    {
        const CERT_BLOB *Blob = &Sig->rgCertEncoded[i];

        ok(Blob->cbData == g_Size[Expected[i]], "%s: certificate %lu: %lu bytes\n", Form, i, Blob->cbData);
        ok(Blob->pbData >= (const BYTE *)&Sig->rgCertEncoded[Count] && Blob->pbData + Blob->cbData <= (const BYTE *)Info + Size,
           "%s: certificate %lu is outside\n", Form, i);
        if (Blob->cbData == g_Size[Expected[i]])
            ok(!memcmp(Blob->pbData, g_Cert[Expected[i]], Blob->cbData), "%s: certificate %lu differs\n", Form, i);
    }
}

static VOID TestResponse(const char *Form)
{
    OCSP_BASIC_SIGNED_RESPONSE_INFO *Info = NULL;
    DWORD Expected[8], Count = MakeItems(Form, Expected), Size = 0, Needed = 0, i;
    BYTE *Buffer;
    BOOL Ret;

    g_Inner.Size = 0;
    AddItem(&g_Inner, 0x30, &g_Items);
    g_Items.Size = 0;
    Add(&g_Items, Short, sizeof(Short));
    Add(&g_Items, Algorithm, sizeof(Algorithm));
    Add(&g_Items, Signature, sizeof(Signature));
    AddItem(&g_Items, 0xa0, &g_Inner);
    g_Der.Size = 0;
    AddItem(&g_Der, 0x30, &g_Items);

    Ret = CryptDecodeObjectEx(ENCODING, OCSP_BASIC_SIGNED_RESPONSE, g_Der.Data, g_Der.Size, CRYPT_DECODE_ALLOC_FLAG, NULL, &Info, &Size);
    ok(Ret, "%s: error 0x%08lx\n", Form, GetLastError());
    if (Ret)
        CheckResponse(Form, Info, Size, Expected, Count);
    LocalFree(Info);

    Ret = CryptDecodeObjectEx(ENCODING, OCSP_BASIC_SIGNED_RESPONSE, g_Der.Data, g_Der.Size, 0, NULL, NULL, &Needed);
    ok(Ret && Needed == Size, "%s: %lu bytes, %lu were allocated\n", Form, Needed, Size);
    Buffer = Ret ? HeapAlloc(GetProcessHeap(), 0, Needed + 16) : NULL;
    if (!Buffer)
        return;
    memset(Buffer, 0xCC, Needed + 16);
    Ret = CryptDecodeObjectEx(ENCODING, OCSP_BASIC_SIGNED_RESPONSE, g_Der.Data, g_Der.Size, 0, NULL, Buffer, &Needed);
    ok(Ret, "%s: own buffer: error 0x%08lx\n", Form, GetLastError());
    if (Ret)
        CheckResponse(Form, (OCSP_BASIC_SIGNED_RESPONSE_INFO *)Buffer, Needed, Expected, Count);
    for (i = 0; i < 16 && Buffer[Needed + i] == 0xCC; i++);
    ok(i == 16, "%s: written behind the buffer\n", Form);
    HeapFree(GetProcessHeap(), 0, Buffer);
}

static VOID CheckCount(const char *Form, HCRYPTMSG Msg, DWORD Param, DWORD Expected)
{
    DWORD Count = ~0ul, Size = sizeof(Count);

    ok(CryptMsgGetParam(Msg, Param, 0, &Count, &Size), "%s: parameter %lu: error 0x%08lx\n", Form, Param, GetLastError());
    ok(Count == Expected, "%s: parameter %lu: %lu, not %lu\n", Form, Param, Count, Expected);
}

static VOID TestMessage(const char *Form)
{
    DWORD Expected[8], Count = MakeItems(Form, Expected), Size, i;
    HCRYPTMSG Msg;
    BYTE Data[256];
    DER Part;
    BOOL Ret;

    /* version, hash algorithms, content, certificates, CRLs, signers */
    g_Inner.Size = 0;
    Add(&g_Inner, One, sizeof(One));
    Part.Size = 0;
    Add(&Part, Algorithm, sizeof(Algorithm));
    AddItem(&g_Inner, 0x31, &Part);
    Part.Size = 0;
    Add(&Part, DataOid, sizeof(DataOid));
    AddItem(&g_Inner, 0x30, &Part);
    AddItem(&g_Inner, 0xa0, &g_Items);
    Part.Size = 0;
    Add(&Part, Crl, sizeof(Crl));
    AddItem(&g_Inner, 0xa1, &Part);
    Part.Size = 0;
    Add(&Part, Signer, sizeof(Signer));
    AddItem(&g_Inner, 0x31, &Part);
    Part.Size = 0;
    AddItem(&Part, 0x30, &g_Inner);
    g_Inner.Size = 0;
    Add(&g_Inner, SignedOid, sizeof(SignedOid));
    AddItem(&g_Inner, 0xa0, &Part);
    g_Der.Size = 0;
    AddItem(&g_Der, 0x30, &g_Inner);

    Msg = CryptMsgOpenToDecode(ENCODING, 0, 0, 0, NULL, NULL);
    ok(Msg != NULL, "%s: CryptMsgOpenToDecode: error 0x%08lx\n", Form, GetLastError());
    if (!Msg)
        return;
    Ret = CryptMsgUpdate(Msg, g_Der.Data, g_Der.Size, TRUE);
    ok(Ret, "%s: CryptMsgUpdate: error 0x%08lx\n", Form, GetLastError());
    if (Ret)
    {
        CheckCount(Form, Msg, CMSG_CERT_COUNT_PARAM, Count);
        CheckCount(Form, Msg, CMSG_CRL_COUNT_PARAM, 1);
        CheckCount(Form, Msg, CMSG_SIGNER_COUNT_PARAM, 1);
        for (i = 0; i < Count; i++)
        {
            Size = sizeof(Data);
            Ret = CryptMsgGetParam(Msg, CMSG_CERT_PARAM, i, Data, &Size);
            ok(Ret && Size == g_Size[Expected[i]] && !memcmp(Data, g_Cert[Expected[i]], Size),
               "%s: certificate %lu: %d, %lu bytes\n", Form, i, Ret, Size);
        }
        Size = sizeof(Data);
        Ret = CryptMsgGetParam(Msg, CMSG_CRL_PARAM, 0, Data, &Size);
        ok(Ret && Size == sizeof(Crl) && !memcmp(Data, Crl, Size), "%s: the CRL: %d, %lu bytes\n", Form, Ret, Size);
    }
    CryptMsgClose(Msg);
}

START_TEST(DecodeCertArray)
{
    static const char *const Forms[] =
    {
        "", "0", "012", "s", "l", "sl", "s0", "l0", "0s", "0l", "s012", "l012", "0s12", "0l12", "01s2", "01l2", "012s", "012l",
        "s0l1s2l", "ss2ll10"
    };
    ULONG i;

    if (!is_reactos())
    {
        skip("Items that are no certificates are not measured on Windows\n");
        return;
    }
    if (!MakeCerts())
    {
        ok(FALSE, "Cannot make the certificates: error 0x%08lx\n", GetLastError());
        return;
    }
    ok(g_Size[0] < g_Size[1] && g_Size[1] < g_Size[2], "The certificates have %lu, %lu and %lu bytes\n", g_Size[0], g_Size[1], g_Size[2]);
    for (i = 0; i < _countof(Forms); i++)
    {
        TestResponse(Forms[i]);
        TestMessage(Forms[i]);
    }
}
