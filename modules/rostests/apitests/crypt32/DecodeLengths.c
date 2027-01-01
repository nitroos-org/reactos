/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The object decoders accept only encodings that lie inside the data and results that fit their size
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * What Windows answers to the refused encodings is not measured, so these cases run on ReactOS only.
 */

#include <apitest.h>

#include <wincrypt.h>
#include <wintrust.h>
#include <stdio.h>

#define ENC (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)
#define DATA(s) (const BYTE *)(s), sizeof(s) - 1

typedef struct
{
    const char *Name;
    LPCSTR Type;
    const BYTE *Encoded;
    DWORD Size;
    DWORD Error;        /* 0: decoded */
} DECODE_TEST;

static const DECODE_TEST g_Tests[] =
{
    { "bits, no content", X509_BITS, DATA("\x03\x00"), CRYPT_E_ASN1_CORRUPT },
    { "bits, no content, long length", X509_BITS, DATA("\x03\x81\x00\x00"), CRYPT_E_ASN1_CORRUPT },
    { "bits, only the unused count", X509_BITS, DATA("\x03\x01\x00"), 0 },
    { "bits, one byte", X509_BITS, DATA("\x03\x02\x07\x80"), 0 },
    { "bits, one byte missing", X509_BITS, DATA("\x03\x02\x07"), CRYPT_E_ASN1_EOD },
    { "bits, long length, one byte missing", X509_BITS, DATA("\x03\x81\x02\x07"), CRYPT_E_ASN1_EOD },
    { "bits, largest length", X509_BITS, DATA("\x03\x84\xff\xff\xff\xff\x00"), CRYPT_E_ASN1_EOD },
    { "key usage, no content", X509_KEY_USAGE, DATA("\x03\x00"), CRYPT_E_ASN1_CORRUPT },
    { "key usage, only the unused count", X509_KEY_USAGE, DATA("\x03\x01\x00"), 0 },
    { "basic constraints, subject type without content", X509_BASIC_CONSTRAINTS, DATA("\x30\x02\x03\x00"), CRYPT_E_ASN1_CORRUPT },
    { "basic constraints, subject type", X509_BASIC_CONSTRAINTS, DATA("\x30\x04\x03\x02\x07\x80"), 0 },
    { "public key without content", X509_PUBLIC_KEY_INFO, DATA("\x30\x07\x30\x03\x06\x01\x2a\x03\x00"), CRYPT_E_ASN1_CORRUPT },
    { "public key, only the unused count", X509_PUBLIC_KEY_INFO, DATA("\x30\x08\x30\x03\x06\x01\x2a\x03\x01\x00"), 0 },
    { "octets, no content", X509_OCTET_STRING, DATA("\x04\x00"), 0 },
    { "octets, one byte", X509_OCTET_STRING, DATA("\x04\x01\x55"), 0 },
    { "octets, one byte missing", X509_OCTET_STRING, DATA("\x04\x01"), CRYPT_E_ASN1_EOD },
    { "integer, one byte missing", X509_MULTI_BYTE_INTEGER, DATA("\x02\x02\x01"), CRYPT_E_ASN1_EOD },
    { "sequence of any", X509_SEQUENCE_OF_ANY, DATA("\x30\x03\x04\x01\x55"), 0 },
    { "sequence of any, item one byte longer", X509_SEQUENCE_OF_ANY, DATA("\x30\x03\x04\x02\x55"), CRYPT_E_ASN1_EOD },
    { "enumerated", X509_ENUMERATED, DATA("\x0a\x01\x01"), 0 },
    { "enumerated, one byte missing", X509_ENUMERATED, DATA("\x0a\x02\x01"), CRYPT_E_ASN1_EOD },
    { "utc time", PKCS_UTC_TIME, DATA("\x17\x0d" "490606164500Z"), 0 },
    { "utc time, one byte missing", PKCS_UTC_TIME, DATA("\x17\x0d" "490606164500"), CRYPT_E_ASN1_EOD },
    { "generalized time", X509_CHOICE_OF_TIME, DATA("\x18\x0f" "20490606164500Z"), 0 },
    { "generalized time, one byte missing", X509_CHOICE_OF_TIME, DATA("\x18\x0f" "20490606164500"), CRYPT_E_ASN1_EOD },
    { "content info", PKCS_CONTENT_INFO, DATA("\x30\x80\x06\x01\x2a\xa0\x80\x04\x01\x55\x00\x00\x00\x00"), 0 },
    { "content info, end missing", PKCS_CONTENT_INFO, DATA("\x30\x05\x06\x01\x2a\xa0\x80"), CRYPT_E_ASN1_EOD },
    { "image data, flags without content", SPC_PE_IMAGE_DATA_STRUCT, DATA("\x30\x02\x03\x00"), CRYPT_E_ASN1_CORRUPT },
    { "image data, flags, only the unused count", SPC_PE_IMAGE_DATA_STRUCT, DATA("\x30\x03\x03\x01\x00"), 0 },
    { "link", SPC_LINK_STRUCT, DATA("\x80\x01" "a"), 0 },
    { "link, one byte missing", SPC_LINK_STRUCT, DATA("\x80\x02" "a"), CRYPT_E_ASN1_EOD },
    { "link, largest length", SPC_LINK_STRUCT, DATA("\x80\x84\xff\xff\xff\xff" "a"), CRYPT_E_ASN1_EOD },
};

static void TestErrors(void)
{
    static const DWORD Flags[] = { 0, CRYPT_DECODE_NOCOPY_FLAG, CRYPT_DECODE_ALLOC_FLAG,
                                   CRYPT_DECODE_ALLOC_FLAG | CRYPT_DECODE_NOCOPY_FLAG };
    ULONG_PTR Buffer[64];
    DWORD Size, Error;
    void *Allocated;
    UINT i, j;
    BOOL Ret;

    for (i = 0; i < RTL_NUMBER_OF(g_Tests); i++)
    {
        for (j = 0; j < RTL_NUMBER_OF(Flags); j++)
        {
            winetest_push_context("%s, flags %lx", g_Tests[i].Name, Flags[j]);
            if (!(Flags[j] & CRYPT_DECODE_ALLOC_FLAG))
            {
                Size = 0;
                SetLastError(0xdeadbeef);
                Ret = CryptDecodeObjectEx(ENC, g_Tests[i].Type, g_Tests[i].Encoded, g_Tests[i].Size, Flags[j], NULL, NULL, &Size);
                Error = GetLastError();
                /* The size of an enumerated value does not depend on the data */
                if (g_Tests[i].Type != X509_ENUMERATED)
                    ok(Ret == !g_Tests[i].Error, "The size: %d\n", Ret);
                if (!Ret)
                    ok(Error == g_Tests[i].Error, "The error for the size is %lx\n", Error);
                else
                    ok(Size && Size <= sizeof(Buffer), "The size is %lu\n", Size);

                Size = sizeof(Buffer);
                SetLastError(0xdeadbeef);
                Ret = CryptDecodeObjectEx(ENC, g_Tests[i].Type, g_Tests[i].Encoded, g_Tests[i].Size, Flags[j], NULL, Buffer, &Size);
            }
            else
            {
                Size = 0;
                Allocated = NULL;
                SetLastError(0xdeadbeef);
                Ret = CryptDecodeObjectEx(ENC, g_Tests[i].Type, g_Tests[i].Encoded, g_Tests[i].Size, Flags[j], NULL, &Allocated, &Size);
            }
            Error = GetLastError();
            ok(Ret == !g_Tests[i].Error, "The data: %d\n", Ret);
            if (!Ret)
                ok(Error == g_Tests[i].Error, "The error is %lx\n", Error);
            else if (Flags[j] & CRYPT_DECODE_ALLOC_FLAG)
                LocalFree(Allocated);
            winetest_pop_context();
        }
    }
}

/* Decodes into a buffer of exactly the size that is asked for */
static void *Decode(LPCSTR Type, const BYTE *Encoded, DWORD EncodedSize, BYTE *Buffer, DWORD BufferSize)
{
    DWORD Size = 0, i;
    BOOL Ret;

    memset(Buffer, 0xcc, BufferSize);
    Ret = CryptDecodeObjectEx(ENC, Type, Encoded, EncodedSize, 0, NULL, NULL, &Size);
    ok(Ret, "No size: %lx\n", GetLastError());
    if (!Ret || Size > BufferSize)
    {
        ok(!Ret, "The size is %lu\n", Size);
        return NULL;
    }
    Ret = CryptDecodeObjectEx(ENC, Type, Encoded, EncodedSize, 0, NULL, Buffer, &Size);
    ok(Ret, "Not decoded: %lx\n", GetLastError());
    for (i = Size; i < BufferSize && Buffer[i] == 0xcc; i++)
        ;
    ok(i == BufferSize, "Byte %lu behind %lu is set\n", i, Size);
    return Ret ? Buffer : NULL;
}

static void TestText(void)
{
    ULONG_PTR Buffer[128];
    CERT_POLICY_QUALIFIER_USER_NOTICE *Notice;
    SPC_INDIRECT_DATA_CONTENT *Content;
    CERT_ALT_NAME_INFO *Names;

    winetest_push_context("notice");
    Notice = Decode(X509_PKIX_POLICY_QUALIFIER_USERNOTICE, DATA("\x30\x0c\x0c\x0a" "0123456789"), (BYTE *)Buffer, sizeof(Buffer));
    if (Notice)
        ok(Notice->pszDisplayText && !wcscmp(Notice->pszDisplayText, L"0123456789"), "The text is %ls\n", Notice->pszDisplayText);
    Notice = Decode(X509_PKIX_POLICY_QUALIFIER_USERNOTICE, DATA("\x30\x03\x0c\x01" "a"), (BYTE *)Buffer, sizeof(Buffer));
    if (Notice)
        ok(Notice->pszDisplayText && !wcscmp(Notice->pszDisplayText, L"a"), "The text is %ls\n", Notice->pszDisplayText);
    winetest_pop_context();

    winetest_push_context("alternative names");
    Names = Decode(X509_ALTERNATE_NAME, DATA("\x30\x0f\x88\x08\x2a\x03\x04\x05\x06\x07\x08\x09\x82\x03" "abc"), (BYTE *)Buffer, sizeof(Buffer));
    if (Names)
    {
        ok(Names->cAltEntry == 2, "%lu names\n", Names->cAltEntry);
        ok(Names->rgAltEntry[0].dwAltNameChoice == CERT_ALT_NAME_REGISTERED_ID
           && !strcmp(Names->rgAltEntry[0].pszRegisteredID, "1.2.3.4.5.6.7.8.9"), "The first is not the identifier\n");
        ok(Names->cAltEntry == 2 && Names->rgAltEntry[1].dwAltNameChoice == CERT_ALT_NAME_DNS_NAME
           && !wcscmp(Names->rgAltEntry[1].pwszDNSName, L"abc"), "The second is not the DNS name\n");
    }
    winetest_pop_context();

    winetest_push_context("indirect data");
    Content = Decode(SPC_INDIRECT_DATA_CONTENT_STRUCT,
                     DATA("\x30\x19\x30\x0b\x06\x09\x2a\xff\xff\xff\x7f\xff\xff\xff\x7f\x30\x0a\x30\x05\x06\x03\x2a\x03\x04\x04\x01\x55"),
                     (BYTE *)Buffer, sizeof(Buffer));
    if (Content)
    {
        ok(Content->Data.pszObjId && !strcmp(Content->Data.pszObjId, "1.2.268435455.268435455"), "The type is %s\n", Content->Data.pszObjId);
        ok(Content->DigestAlgorithm.pszObjId && !strcmp(Content->DigestAlgorithm.pszObjId, "1.2.3.4"), "The algorithm is %s\n",
           Content->DigestAlgorithm.pszObjId);
        ok(Content->Digest.cbData == 1, "The digest has %lu bytes\n", Content->Digest.cbData);
    }
    winetest_pop_context();
}

START_TEST(DecodeLengths)
{
    if (!is_reactos())
    {
        skip("The refused encodings are not measured on Windows\n");
        return;
    }
    TestErrors();
    TestText();
}
