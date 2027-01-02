/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CryptDecodeObjectEx and the size of the caller's buffer
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * For every structure: the size that is asked for is enough, a smaller one is refused with ERROR_MORE_DATA and the needed
 * size, and nothing is written behind the size that was given. The real buffer is always large enough for the structure.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>

#define ENCODING (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)
#define FILL     0xCC

typedef struct
{
    LPCSTR Type;
    const char *Name;
    BYTE Size;
    BYTE Data[100];
} ENCODED;

static const ENCODED Items[] =
{
    { X509_NAME_VALUE, "NAME_VALUE", 7, { 0x13, 0x05, 'h', 'e', 'l', 'l', 'o' } },
    { X509_NAME_VALUE, "NAME_VALUE, empty", 2, { 0x13, 0x00 } },
    { X509_NAME_VALUE, "NAME_VALUE, UTF-8", 7, { 0x0c, 0x05, 'h', 'e', 'l', 'l', 'o' } },
    { X509_UNICODE_NAME_VALUE, "UNICODE_NAME_VALUE", 7, { 0x13, 0x05, 'h', 'e', 'l', 'l', 'o' } },
    { X509_UNICODE_NAME_VALUE, "UNICODE_NAME_VALUE, BMP", 6, { 0x1e, 0x04, 0, 'h', 0, 'i' } },
    { PKCS_CONTENT_INFO, "CONTENT_INFO", 15,
      { 0x30, 0x0d, 0x06, 0x02, 0x2a, 0x03, 0xa0, 0x07, 0x04, 0x05, 'h', 'e', 'l', 'l', 'o' } },
    { PKCS_CONTENT_INFO, "CONTENT_INFO, no content", 6, { 0x30, 0x04, 0x06, 0x02, 0x2a, 0x03 } },
    { PKCS7_SIGNER_INFO, "PKCS7_SIGNER_INFO", 29,
      { 0x30, 0x1b, 0x02, 0x01, 0x01, 0x30, 0x05, 0x30, 0x00, 0x02, 0x01, 0x05, 0x30, 0x04, 0x06, 0x02, 0x2a, 0x03,
        0x30, 0x04, 0x06, 0x02, 0x2a, 0x04, 0x04, 0x03, 0x01, 0x02, 0x03 } },
    { CMS_SIGNER_INFO, "CMS_SIGNER_INFO, issuer", 29,
      { 0x30, 0x1b, 0x02, 0x01, 0x01, 0x30, 0x05, 0x30, 0x00, 0x02, 0x01, 0x05, 0x30, 0x04, 0x06, 0x02, 0x2a, 0x03,
        0x30, 0x04, 0x06, 0x02, 0x2a, 0x04, 0x04, 0x03, 0x01, 0x02, 0x03 } },
    { CMS_SIGNER_INFO, "CMS_SIGNER_INFO, key id", 26,
      { 0x30, 0x18, 0x02, 0x01, 0x03, 0x80, 0x02, 0x08, 0x09, 0x30, 0x04, 0x06, 0x02, 0x2a, 0x03,
        0x30, 0x04, 0x06, 0x02, 0x2a, 0x04, 0x04, 0x03, 0x01, 0x02, 0x03 } },
    { X509_EXTENSIONS, "EXTENSIONS", 12, { 0x30, 0x0a, 0x30, 0x08, 0x06, 0x02, 0x2a, 0x03, 0x04, 0x02, 0x01, 0x02 } },
    { X509_EXTENSIONS, "EXTENSIONS, none", 2, { 0x30, 0x00 } },
    { PKCS_SMIME_CAPABILITIES, "SMIME_CAPABILITIES", 8, { 0x30, 0x06, 0x30, 0x04, 0x06, 0x02, 0x2a, 0x03 } },
    { PKCS_ATTRIBUTES, "ATTRIBUTES", 13,
      { 0x31, 0x0b, 0x30, 0x09, 0x06, 0x02, 0x2a, 0x03, 0x31, 0x03, 0x02, 0x01, 0x05 } },
    { X509_AUTHORITY_INFO_ACCESS, "AUTHORITY_INFO_ACCESS", 13,
      { 0x30, 0x0b, 0x30, 0x09, 0x06, 0x02, 0x2a, 0x03, 0x86, 0x03, 'a', ':', 'b' } },
    { X509_CERT_POLICIES, "CERT_POLICIES", 8, { 0x30, 0x06, 0x30, 0x04, 0x06, 0x02, 0x2a, 0x03 } },
    { X509_POLICY_MAPPINGS, "POLICY_MAPPINGS", 12,
      { 0x30, 0x0a, 0x30, 0x08, 0x06, 0x02, 0x2a, 0x03, 0x06, 0x02, 0x2a, 0x04 } },
    { X509_CRL_DIST_POINTS, "CRL_DIST_POINTS", 13,
      { 0x30, 0x0b, 0x30, 0x09, 0xa0, 0x07, 0xa0, 0x05, 0x86, 0x03, 'a', ':', 'b' } },
    { X509_ENHANCED_KEY_USAGE, "ENHANCED_KEY_USAGE", 10, { 0x30, 0x08, 0x06, 0x02, 0x2a, 0x03, 0x06, 0x02, 0x2a, 0x04 } },
};

static DWORD FirstChange(const BYTE *Buffer, DWORD From, DWORD To)
{
    while (From < To && Buffer[From] == FILL)
        From++;
    return From;
}

static VOID TestItem(const ENCODED *Item)
{
    static ULONG_PTR Aligned[256];
    BYTE *Buffer = (BYTE *)Aligned;
    DWORD Needed = 0, Size, Given, At;
    PVOID Allocated = NULL;
    BOOL Ret;

    Ret = CryptDecodeObjectEx(ENCODING, Item->Type, Item->Data, Item->Size, 0, NULL, NULL, &Needed);
    ok(Ret, "%s: the size: error 0x%08lx\n", Item->Name, GetLastError());
    ok(Needed != 0 && Needed <= sizeof(Aligned) / 2, "%s: size %lu\n", Item->Name, Needed);
    if (!Ret || Needed == 0 || Needed > sizeof(Aligned) / 2)
        return;

    /* What is asked for is enough, and more is not touched */
    for (Given = Needed; Given <= Needed + 1; Given++)
    {
        memset(Buffer, FILL, sizeof(Aligned));
        Size = Given;
        Ret = CryptDecodeObjectEx(ENCODING, Item->Type, Item->Data, Item->Size, 0, NULL, Buffer, &Size);
        ok(Ret, "%s: size %lu of %lu: error 0x%08lx\n", Item->Name, Given, Needed, GetLastError());
        ok(Size == Needed, "%s: size %lu of %lu: returned %lu\n", Item->Name, Given, Needed, Size);
        At = FirstChange(Buffer, Needed, sizeof(Aligned));
        ok(At == sizeof(Aligned), "%s: size %lu of %lu: byte %lu is written\n", Item->Name, Given, Needed, At);
    }

    /* Nothing is written behind a smaller size */
    for (Given = 0; Given < Needed; Given++)
    {
        memset(Buffer, FILL, sizeof(Aligned));
        Size = Given;
        SetLastError(0xdeadbeef);
        Ret = CryptDecodeObjectEx(ENCODING, Item->Type, Item->Data, Item->Size, 0, NULL, Buffer, &Size);
        if (Ret || GetLastError() != ERROR_MORE_DATA || Size != Needed)
            ok(FALSE, "%s: size %lu of %lu: %d, error 0x%08lx, size %lu\n", Item->Name, Given, Needed, Ret, GetLastError(), Size);
        At = FirstChange(Buffer, Given, sizeof(Aligned));
        if (At != sizeof(Aligned))
            ok(FALSE, "%s: size %lu of %lu: byte %lu is written\n", Item->Name, Given, Needed, At);
    }
    ok(TRUE, "%s\n", Item->Name);

    Size = 0;
    Ret = CryptDecodeObjectEx(ENCODING, Item->Type, Item->Data, Item->Size, CRYPT_DECODE_ALLOC_FLAG, NULL, &Allocated, &Size);
    ok(Ret && Allocated, "%s: allocated: error 0x%08lx\n", Item->Name, GetLastError());
    ok(Size == Needed, "%s: allocated: size %lu, not %lu\n", Item->Name, Size, Needed);
    LocalFree(Allocated);
}

START_TEST(DecodeBufferSize)
{
    BYTE Value[64];
    CERT_NAME_VALUE *Name = (CERT_NAME_VALUE *)Value;
    DWORD Size = sizeof(Value);
    ULONG i;

    for (i = 0; i < _countof(Items); i++)
        TestItem(&Items[i]);

    /* The structure is decoded into the caller's buffer */
    ok(CryptDecodeObjectEx(ENCODING, X509_NAME_VALUE, Items[0].Data, Items[0].Size, 0, NULL, Value, &Size),
       "X509_NAME_VALUE: error 0x%08lx\n", GetLastError());
    ok(Name->dwValueType == CERT_RDN_PRINTABLE_STRING, "type %lu\n", Name->dwValueType);
    ok(Name->Value.cbData == 5 && Name->Value.pbData == (BYTE *)(Name + 1) && !memcmp(Name->Value.pbData, "hello", 5),
       "length %lu\n", Name->Value.cbData);
}
