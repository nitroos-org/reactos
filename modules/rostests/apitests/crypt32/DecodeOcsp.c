/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Decoded OCSP responses: several entries, their extensions, and items without content
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>

#define ENCODING (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)

typedef struct
{
    DWORD Size;
    BYTE Data[1200];
} DER;

static VOID Add(DER *Der, const VOID *Data, DWORD Size)
{
    memcpy(Der->Data + Der->Size, Data, Size);
    Der->Size += Size;
}

/* One item with its tag and length */
static VOID AddItem(DER *Der, BYTE Tag, const VOID *Data, DWORD Size)
{
    BYTE Header[4] = { Tag, (BYTE)Size };
    DWORD Length = 2;

    if (Size >= 0x100)
    {
        Header[1] = 0x82;
        Header[2] = (BYTE)(Size >> 8);
        Header[3] = (BYTE)Size;
        Length = 4;
    }
    else if (Size >= 0x80)
    {
        Header[1] = 0x81;
        Header[2] = (BYTE)Size;
        Length = 3;
    }
    Add(Der, Header, Length);
    Add(Der, Data, Size);
}

typedef enum { Whole, EmptyCertId, EmptyRevoked, EmptyNextUpdate, EmptyResponder } FORM;

static const BYTE Sha1[] = { 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a, 0x05, 0x00 };
static const BYTE Sha256[] = { 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00 };

/* The tag of the extensions of an entry, 0 for none */
static BYTE g_ExtensionTag;
static const BYTE Extensions[] = { 0x30, 0x09, 0x30, 0x07, 0x06, 0x02, 0x2a, 0x03, 0x04, 0x01, 'x' };

/* Entry i: odd ones are revoked, every third has a next update, the lengths of the serial numbers differ */
static VOID AddEntry(DER *Der, DWORD i, FORM Form)
{
    DER Entry = { 0 }, Id = { 0 }, Time = { 0 };
    BYTE Bytes[32];

    memset(Bytes, 0x10 + i, sizeof(Bytes));
    if (i & 1)
        AddItem(&Id, 0x30, Sha256, sizeof(Sha256));
    else
        AddItem(&Id, 0x30, Sha1, sizeof(Sha1));
    AddItem(&Id, 0x04, Bytes, (i & 1) ? 32 : 20);
    memset(Bytes, 0x40 + i, sizeof(Bytes));
    AddItem(&Id, 0x04, Bytes, (i & 1) ? 32 : 20);
    memset(Bytes, 0x70 - i, sizeof(Bytes));
    AddItem(&Id, 0x02, Bytes, 1 + 3 * i);
    AddItem(&Entry, 0x30, Id.Data, Form == EmptyCertId ? 0 : Id.Size);

    if (i & 1)
    {
        AddItem(&Time, 0x18, "20260203040506Z", 15);
        AddItem(&Entry, 0xa1, Time.Data, Form == EmptyRevoked ? 0 : Time.Size);
    }
    else
        AddItem(&Entry, 0x80, NULL, 0);
    AddItem(&Entry, 0x18, "20260101000000Z", 15);
    if (i % 3 == 0 || g_ExtensionTag)
    {
        Time.Size = 0;
        AddItem(&Time, 0x18, "20270101000000Z", 15);
        AddItem(&Entry, 0xa0, Time.Data, Form == EmptyNextUpdate ? 0 : Time.Size);
    }
    if (g_ExtensionTag)
        AddItem(&Entry, g_ExtensionTag, Extensions, sizeof(Extensions));
    AddItem(Der, 0x30, Entry.Data, Entry.Size);
}

static VOID MakeBasic(DER *Der, DWORD Count, FORM Form)
{
    DER Body = { 0 }, Entries = { 0 }, Key = { 0 };
    DWORD i;

    AddItem(&Key, 0x04, "01234567890123456789", 20);
    AddItem(&Body, 0xa2, Key.Data, Form == EmptyResponder ? 0 : Key.Size);
    AddItem(&Body, 0x18, "20260101000000Z", 15);
    for (i = 0; i < Count; i++)
        AddEntry(&Entries, i, Form);
    AddItem(&Body, 0x30, Entries.Data, Entries.Size);
    Der->Size = 0;
    AddItem(Der, 0x30, Body.Data, Body.Size);
}

static BOOL Filled(const CRYPT_DATA_BLOB *Blob, DWORD Size, BYTE Value)
{
    DWORD i;

    if (Blob->cbData != Size)
        return FALSE;
    for (i = 0; i < Size; i++)
    {
        if (Blob->pbData[i] != Value)
            return FALSE;
    }
    return TRUE;
}

static VOID CheckInfo(const char *Name, DWORD Count, const OCSP_BASIC_RESPONSE_INFO *Info, DWORD Size)
{
    static const WORD Days[] = { 2026, 2, 3, 4, 5, 6 };
    DWORD i;

    ok(Info->dwResponderIdChoice == OCSP_BASIC_BY_KEY_RESPONDER_ID, "%s: responder %lu\n", Name, Info->dwResponderIdChoice);
    ok(Info->ByKeyResponderId.cbData == 20 && !memcmp(Info->ByKeyResponderId.pbData, "01234567890123456789", 20),
       "%s: the key of the responder\n", Name);
    ok(Info->cResponseEntry == Count, "%s: %lu entries\n", Name, Info->cResponseEntry);
    if (Info->cResponseEntry != Count)
        return;
    for (i = 0; i < Count; i++)
    {
        const OCSP_BASIC_RESPONSE_ENTRY *Entry = &Info->rgResponseEntry[i];
        const char *Id = (i & 1) ? "2.16.840.1.101.3.4.2.1" : "1.3.14.3.2.26";
        DWORD Hash = (i & 1) ? 32 : 20;
        SYSTEMTIME Time;

        ok((const BYTE *)(Entry + 1) <= (const BYTE *)Info + Size, "%s: entry %lu is outside\n", Name, i);
        ok(Entry->CertId.HashAlgorithm.pszObjId && !strcmp(Entry->CertId.HashAlgorithm.pszObjId, Id),
           "%s: entry %lu: algorithm %s\n", Name, i, wine_dbgstr_a(Entry->CertId.HashAlgorithm.pszObjId));
        ok(Entry->CertId.HashAlgorithm.Parameters.cbData == 2, "%s: entry %lu: parameters of %lu bytes\n", Name, i,
           Entry->CertId.HashAlgorithm.Parameters.cbData);
        ok(Filled(&Entry->CertId.IssuerNameHash, Hash, 0x10 + i), "%s: entry %lu: name hash\n", Name, i);
        ok(Filled(&Entry->CertId.IssuerKeyHash, Hash, 0x40 + i), "%s: entry %lu: key hash\n", Name, i);
        ok(Filled(&Entry->CertId.SerialNumber, 1 + 3 * i, 0x70 - i), "%s: entry %lu: serial number\n", Name, i);
        ok(Entry->dwCertStatus == (i & 1), "%s: entry %lu: status %lu\n", Name, i, Entry->dwCertStatus);
        if (i & 1)
        {
            ok(Entry->pRevokedInfo != NULL, "%s: entry %lu: no revocation date\n", Name, i);
            if (Entry->pRevokedInfo)
            {
                ok(FileTimeToSystemTime(&Entry->pRevokedInfo->RevocationDate, &Time) && Time.wYear == Days[0] &&
                   Time.wMonth == Days[1] && Time.wDay == Days[2] && Time.wHour == Days[3] && Time.wMinute == Days[4] &&
                   Time.wSecond == Days[5], "%s: entry %lu: revocation date\n", Name, i);
            }
        }
        else
            ok(Entry->pRevokedInfo == NULL, "%s: entry %lu: a revocation date\n", Name, i);
        ok(FileTimeToSystemTime(&Entry->ThisUpdate, &Time) && Time.wYear == 2026, "%s: entry %lu: this update\n", Name, i);
        if (i % 3 == 0 || g_ExtensionTag)
            ok(FileTimeToSystemTime(&Entry->NextUpdate, &Time) && Time.wYear == 2027, "%s: entry %lu: next update\n", Name, i);
        ok(((ULONG_PTR)Entry->CertId.HashAlgorithm.pszObjId & (sizeof(PVOID) - 1)) == 0,
           "%s: entry %lu: the data is at %p\n", Name, i, Entry->CertId.HashAlgorithm.pszObjId);
        ok(Entry->cExtension == (g_ExtensionTag ? 1 : 0), "%s: entry %lu: %lu extensions\n", Name, i, Entry->cExtension);
        if (g_ExtensionTag && Entry->cExtension == 1)
        {
            const CERT_EXTENSION *Extension = Entry->rgExtension;

            ok(((ULONG_PTR)Extension & (sizeof(PVOID) - 1)) == 0, "%s: entry %lu: the extension is at %p\n", Name, i, Extension);
            ok(!strcmp(Extension->pszObjId, "1.2.3"), "%s: entry %lu: extension %s\n", Name, i, Extension->pszObjId);
            ok(Filled(&Extension->Value, 1, 'x'), "%s: entry %lu: the value of the extension\n", Name, i);
        }
    }
}

static VOID TestEntries(DWORD Count)
{
    DER Der;
    DWORD Needed = 0, Size = 0, i;
    PVOID Info = NULL;
    BYTE *Buffer;
    BOOL Ret;

    MakeBasic(&Der, Count, Whole);
    Ret = CryptDecodeObjectEx(ENCODING, OCSP_BASIC_RESPONSE, Der.Data, Der.Size, CRYPT_DECODE_ALLOC_FLAG, NULL, &Info, &Size);
    ok(Ret, "%lu entries: error 0x%08lx\n", Count, GetLastError());
    if (Ret)
        CheckInfo("allocated", Count, Info, Size);
    LocalFree(Info);

    Ret = CryptDecodeObjectEx(ENCODING, OCSP_BASIC_RESPONSE, Der.Data, Der.Size, 0, NULL, NULL, &Needed);
    ok(Ret && Needed == Size, "%lu entries: %lu bytes, %lu were allocated\n", Count, Needed, Size);
    if (!Ret)
        return;
    Buffer = HeapAlloc(GetProcessHeap(), 0, Needed + 16);
    if (!Buffer)
        return;
    memset(Buffer, 0xCC, Needed + 16);
    Ret = CryptDecodeObjectEx(ENCODING, OCSP_BASIC_RESPONSE, Der.Data, Der.Size, 0, NULL, Buffer, &Needed);
    ok(Ret, "%lu entries: error 0x%08lx\n", Count, GetLastError());
    if (Ret)
        CheckInfo("own buffer", Count, (OCSP_BASIC_RESPONSE_INFO *)Buffer, Needed);
    for (i = 0; i < 16 && Buffer[Needed + i] == 0xCC; i++);
    ok(i == 16, "%lu entries: written behind the buffer\n", Count);
    HeapFree(GetProcessHeap(), 0, Buffer);
}

static VOID TestRefused(const char *Name, LPCSTR Type, const BYTE *Data, DWORD Size)
{
    DWORD Needed = 0;
    PVOID Info = NULL;
    BOOL Ret;

    SetLastError(0xdeadbeef);
    Ret = CryptDecodeObjectEx(ENCODING, Type, Data, Size, CRYPT_DECODE_ALLOC_FLAG, NULL, &Info, &Needed);
    ok(!Ret && GetLastError() == CRYPT_E_ASN1_EOD, "%s: %d, error 0x%08lx\n", Name, Ret, GetLastError());
    ok(Info == NULL, "%s: a structure is returned\n", Name);
    if (Ret)
        LocalFree(Info);
}

START_TEST(DecodeOcsp)
{
    static const BYTE Response[] = { 0x30, 0x0d, 0x0a, 0x01, 0x00, 0xa0, 0x08, 0x30, 0x06, 0x06, 0x02, 0x2a, 0x03, 0x04, 0x00 };
    static const BYTE NoBytes[] = { 0x30, 0x03, 0x0a, 0x01, 0x06 };
    static const BYTE EmptyBytes[] = { 0x30, 0x05, 0x0a, 0x01, 0x00, 0xa0, 0x00 };
    OCSP_RESPONSE_INFO *Info = NULL;
    DWORD Size = 0, i;
    DER Der;

    ok(CryptDecodeObjectEx(ENCODING, OCSP_RESPONSE, Response, sizeof(Response), CRYPT_DECODE_ALLOC_FLAG, NULL, &Info, &Size),
       "a response: error 0x%08lx\n", GetLastError());
    if (Info)
        ok(Info->dwStatus == 0 && Info->pszObjId && !strcmp(Info->pszObjId, "1.2.3") && Info->Value.cbData == 0, "a response\n");
    LocalFree(Info);
    Info = NULL;
    ok(CryptDecodeObjectEx(ENCODING, OCSP_RESPONSE, NoBytes, sizeof(NoBytes), CRYPT_DECODE_ALLOC_FLAG, NULL, &Info, &Size),
       "a status only: error 0x%08lx\n", GetLastError());
    if (Info)
        ok(Info->dwStatus == 6 && Info->pszObjId == NULL, "a status only\n");
    LocalFree(Info);

    for (i = 0; i <= 5; i++)
        TestEntries(i);

    /* The extensions of an entry have the tag a1. Where that is refused, they are read with the tag a0. */
    g_ExtensionTag = 0xa1;
    MakeBasic(&Der, 1, Whole);
    if (!CryptDecodeObjectEx(ENCODING, OCSP_BASIC_RESPONSE, Der.Data, Der.Size, 0, NULL, NULL, &Size))
        g_ExtensionTag = 0xa0;
    for (i = 1; i <= 5; i++)
        TestEntries(i);
    g_ExtensionTag = 0;

    TestRefused("response bytes", OCSP_RESPONSE, EmptyBytes, sizeof(EmptyBytes));
    MakeBasic(&Der, 1, EmptyCertId);
    TestRefused("certificate id", OCSP_BASIC_RESPONSE, Der.Data, Der.Size);
    MakeBasic(&Der, 2, EmptyRevoked);
    TestRefused("revocation date", OCSP_BASIC_RESPONSE, Der.Data, Der.Size);
    MakeBasic(&Der, 1, EmptyNextUpdate);
    TestRefused("next update", OCSP_BASIC_RESPONSE, Der.Data, Der.Size);
    MakeBasic(&Der, 1, EmptyResponder);
    TestRefused("responder", OCSP_BASIC_RESPONSE, Der.Data, Der.Size);
}
