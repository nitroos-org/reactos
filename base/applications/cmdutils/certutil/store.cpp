/*
 * PROJECT:     ReactOS certutil
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CertUtil -addstore, -delstore and -store
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <wincrypt.h>
#include <stdlib.h>
#include <wctype.h>

static void print_error(LPCWSTR Verb, DWORD Error)
{
    WCHAR Message[256];

    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, Error, 0,
                        Message, RTL_NUMBER_OF(Message), NULL))
    {
        Message[0] = UNICODE_NULL;
    }
    else
    {
        /* Drop the line break FormatMessage ends with */
        size_t Len = wcslen(Message);
        while (Len && (Message[Len - 1] == L'\r' || Message[Len - 1] == L'\n'))
            Message[--Len] = UNICODE_NULL;
    }
    ConPrintf(StdOut, L"CertUtil: -%s command failed: 0x%08lx %s\n", Verb, Error, Message);
}

static HCERTSTORE open_system_store(LPCWSTR StoreName, DWORD Location, BOOL ReadOnly)
{
    DWORD Flags = Location;

    /* A store name is one name, never a path below the stores */
    if (wcschr(StoreName, L'\\') || wcschr(StoreName, L'/'))
    {
        SetLastError(ERROR_INVALID_NAME);
        return NULL;
    }
    if (ReadOnly)
        Flags |= CERT_STORE_OPEN_EXISTING_FLAG | CERT_STORE_READONLY_FLAG;
    return CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, Flags, StoreName);
}

/* Control characters (C0, DEL and C1) of a string taken from a certificate are shown as '?' */
static void replace_controls(LPWSTR Text)
{
    for (; *Text; ++Text)
    {
        if (*Text < 0x20 || (*Text >= 0x7F && *Text <= 0x9F))
            *Text = L'?';
    }
}

/* Hex digits of Data, the first byte first */
static void to_hex(const BYTE *Data, DWORD Size, BOOL Reverse, LPWSTR Out, size_t OutChars)
{
    size_t Pos = 0;

    for (DWORD i = 0; i < Size && Pos + 2 < OutChars; ++i)
    {
        BYTE b = Reverse ? Data[Size - 1 - i] : Data[i];
        StringCchPrintfW(Out + Pos, OutChars - Pos, L"%02x", b);
        Pos += 2;
    }
    Out[Pos] = UNICODE_NULL;
}

static BOOL get_sha1(PCCERT_CONTEXT Cert, LPWSTR Out, size_t OutChars)
{
    BYTE Hash[20];
    DWORD Size = sizeof(Hash);

    if (!CertGetCertificateContextProperty(Cert, CERT_SHA1_HASH_PROP_ID, Hash, &Size))
        return FALSE;
    to_hex(Hash, Size, FALSE, Out, OutChars);
    return TRUE;
}

/* The serial number is stored least significant byte first and shown most significant first; FALSE when it does not fit */
static BOOL get_serial(PCCERT_CONTEXT Cert, LPWSTR Out, size_t OutChars)
{
    if (Cert->pCertInfo->SerialNumber.cbData >= OutChars / 2)
    {
        Out[0] = UNICODE_NULL;
        return FALSE;
    }
    to_hex(Cert->pCertInfo->SerialNumber.pbData, Cert->pCertInfo->SerialNumber.cbData, TRUE, Out, OutChars);
    return TRUE;
}

/* Compares a hex string with Token; blanks in Token are ignored, case is ignored */
static BOOL hex_matches(LPCWSTR Hex, LPCWSTR Token)
{
    while (*Token == L' ')
        ++Token;
    if (!*Token)
        return FALSE;
    while (*Hex || *Token)
    {
        if (*Token == L' ')
        {
            ++Token;
            continue;
        }
        if (towlower(*Hex) != towlower(*Token))
            return FALSE;
        ++Hex;
        ++Token;
    }
    return TRUE;
}

/* A certificate matches its SHA1 hash, its serial number or the common name of its subject */
static BOOL cert_matches(PCCERT_CONTEXT Cert, LPCWSTR CertId)
{
    WCHAR Buffer[512];
    DWORD Len;

    if (get_sha1(Cert, Buffer, RTL_NUMBER_OF(Buffer)) && hex_matches(Buffer, CertId))
        return TRUE;
    /* A serial number or a name that does not fit is not compared, so a prefix of it never matches */
    if (get_serial(Cert, Buffer, RTL_NUMBER_OF(Buffer)) && hex_matches(Buffer, CertId))
        return TRUE;
    Len = CertGetNameStringW(Cert, CERT_NAME_ATTR_TYPE, 0, (void *)szOID_COMMON_NAME, NULL, 0);
    if (Len > 1 && Len <= RTL_NUMBER_OF(Buffer) &&
        CertGetNameStringW(Cert, CERT_NAME_ATTR_TYPE, 0, (void *)szOID_COMMON_NAME, Buffer, RTL_NUMBER_OF(Buffer)) > 1 &&
        !_wcsicmp(Buffer, CertId))
    {
        return TRUE;
    }
    return FALSE;
}

static void print_subject(PCCERT_CONTEXT Cert)
{
    WCHAR Name[512];

    CertNameToStrW(X509_ASN_ENCODING, &Cert->pCertInfo->Subject, CERT_X500_NAME_STR, Name, RTL_NUMBER_OF(Name));
    replace_controls(Name);
    ConPrintf(StdOut, L"%s", Name);
}

static void print_time(LPCWSTR Label, const FILETIME *Time)
{
    SYSTEMTIME St;

    if (FileTimeToSystemTime(Time, &St))
    {
        ConPrintf(StdOut, L"  %s: %04u-%02u-%02u %02u:%02u:%02u UTC\n", Label,
                  St.wYear, St.wMonth, St.wDay, St.wHour, St.wMinute, St.wSecond);
    }
}

BOOL add_store(LPCWSTR StoreName, LPCWSTR Filename, DWORD Location, BOOL Force)
{
    HCERTSTORE FileStore = NULL, Store;
    DWORD ContentType, Disposition = Force ? CERT_STORE_ADD_REPLACE_EXISTING : CERT_STORE_ADD_NEW;
    DWORD Added = 0, Present = 0, Error = ERROR_SUCCESS;
    PCCERT_CONTEXT Cert = NULL;
    PCCRL_CONTEXT Crl = NULL;
    PCCTL_CONTEXT Ctl = NULL;
    BOOL Created = FALSE;

    if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE, Filename,
                          CERT_QUERY_CONTENT_FLAG_CERT | CERT_QUERY_CONTENT_FLAG_CRL | CERT_QUERY_CONTENT_FLAG_CTL |
                          CERT_QUERY_CONTENT_FLAG_SERIALIZED_STORE | CERT_QUERY_CONTENT_FLAG_SERIALIZED_CERT |
                          CERT_QUERY_CONTENT_FLAG_SERIALIZED_CRL | CERT_QUERY_CONTENT_FLAG_SERIALIZED_CTL |
                          CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED | CERT_QUERY_CONTENT_FLAG_PKCS7_UNSIGNED,
                          CERT_QUERY_FORMAT_FLAG_ALL, 0, NULL, &ContentType, NULL, &FileStore, NULL, NULL) ||
        FileStore == NULL)
    {
        print_error(L"addstore", GetLastError());
        return FALSE;
    }

    /* A store that does not exist yet is created, and the output says so */
    Store = open_system_store(StoreName, Location, TRUE);
    if (Store)
        CertCloseStore(Store, 0);
    else
        Created = (GetLastError() == ERROR_FILE_NOT_FOUND);

    Store = open_system_store(StoreName, Location, FALSE);
    if (!Store)
    {
        print_error(L"addstore", GetLastError());
        CertCloseStore(FileStore, 0);
        return FALSE;
    }
    if (Created)
        ConPrintf(StdOut, L"Store \"%s\" did not exist and was created.\n", StoreName);

    while (Error == ERROR_SUCCESS && (Cert = CertEnumCertificatesInStore(FileStore, Cert)) != NULL)
    {
        if (CertAddCertificateContextToStore(Store, Cert, Disposition, NULL))
        {
            ConPrintf(StdOut, L"Certificate \"");
            print_subject(Cert);
            ConPrintf(StdOut, L"\" added to store \"%s\".\n", StoreName);
            ++Added;
        }
        else if (GetLastError() == (DWORD)CRYPT_E_EXISTS)
        {
            ConPrintf(StdOut, L"Certificate \"");
            print_subject(Cert);
            ConPrintf(StdOut, L"\" is already in store \"%s\".\n", StoreName);
            ++Present;
        }
        else
        {
            Error = GetLastError();
        }
    }
    if (Cert)
        CertFreeCertificateContext(Cert);

    while (Error == ERROR_SUCCESS && (Crl = CertEnumCRLsInStore(FileStore, Crl)) != NULL)
    {
        if (CertAddCRLContextToStore(Store, Crl, Disposition, NULL))
        {
            ConPrintf(StdOut, L"CRL added to store \"%s\".\n", StoreName);
            ++Added;
        }
        else if (GetLastError() == (DWORD)CRYPT_E_EXISTS)
            ++Present;
        else
            Error = GetLastError();
    }
    if (Crl)
        CertFreeCRLContext(Crl);

    while (Error == ERROR_SUCCESS && (Ctl = CertEnumCTLsInStore(FileStore, Ctl)) != NULL)
    {
        if (CertAddCTLContextToStore(Store, Ctl, Disposition, NULL))
        {
            ConPrintf(StdOut, L"CTL added to store \"%s\".\n", StoreName);
            ++Added;
        }
        else if (GetLastError() == (DWORD)CRYPT_E_EXISTS)
            ++Present;
        else
            Error = GetLastError();
    }
    if (Ctl)
        CertFreeCTLContext(Ctl);

    CertCloseStore(Store, 0);
    CertCloseStore(FileStore, 0);

    if (Error == ERROR_SUCCESS && Added + Present == 0)
        Error = (DWORD)CRYPT_E_NOT_FOUND;
    if (Error != ERROR_SUCCESS)
    {
        print_error(L"addstore", Error);
        return FALSE;
    }
    return TRUE;
}

BOOL del_store(LPCWSTR StoreName, LPCWSTR CertId, DWORD Location)
{
    HCERTSTORE Store;
    PCCERT_CONTEXT Cert = NULL;
    DWORD Matches = 0, Error = ERROR_SUCCESS;
    WCHAR Hash[64];

    Store = open_system_store(StoreName, Location | CERT_STORE_OPEN_EXISTING_FLAG, FALSE);
    if (!Store)
    {
        print_error(L"delstore", GetLastError());
        return FALSE;
    }

    while ((Cert = CertEnumCertificatesInStore(Store, Cert)) != NULL)
    {
        if (cert_matches(Cert, CertId))
            ++Matches;
    }

    if (Matches > 1)
    {
        /* Several certificates match: nothing is deleted, the SHA1 hash names one of them */
        ConPrintf(StdOut, L"\"%s\" matches %lu certificates in store \"%s\"; give the SHA1 hash of the one to delete:\n",
                  CertId, Matches, StoreName);
        while ((Cert = CertEnumCertificatesInStore(Store, Cert)) != NULL)
        {
            if (cert_matches(Cert, CertId))
            {
                ConPrintf(StdOut, L"  ");
                print_subject(Cert);
                if (get_sha1(Cert, Hash, RTL_NUMBER_OF(Hash)))
                    ConPrintf(StdOut, L"  SHA1 hash: %s", Hash);
                ConPrintf(StdOut, L"\n");
            }
        }
        Error = ERROR_INVALID_PARAMETER;
    }
    else if (Matches == 1)
    {
        /* A new enumeration; it stops at the match and the context goes to the delete, which frees it */
        while ((Cert = CertEnumCertificatesInStore(Store, Cert)) != NULL)
        {
            if (cert_matches(Cert, CertId))
                break;
        }
        if (Cert)
        {
            ConPrintf(StdOut, L"Deleting certificate \"");
            print_subject(Cert);
            ConPrintf(StdOut, L"\" from store \"%s\".\n", StoreName);
            if (!CertDeleteCertificateFromStore(Cert))
                Error = GetLastError();
            Cert = NULL;
        }
        else
        {
            Error = (DWORD)CRYPT_E_NOT_FOUND;
        }
    }
    else
    {
        Error = (DWORD)CRYPT_E_NOT_FOUND;
    }
    CertCloseStore(Store, 0);

    if (Error != ERROR_SUCCESS)
    {
        print_error(L"delstore", Error);
        return FALSE;
    }
    return TRUE;
}

BOOL view_store(LPCWSTR StoreName, LPCWSTR CertId, DWORD Location)
{
    HCERTSTORE Store;
    PCCERT_CONTEXT Cert = NULL;
    DWORD Index = 0, Shown = 0;
    WCHAR Buffer[512];

    if (StoreName == NULL)
        StoreName = L"My";

    Store = open_system_store(StoreName, Location, TRUE);
    if (!Store)
    {
        print_error(L"store", GetLastError());
        return FALSE;
    }

    ConPrintf(StdOut, L"Store \"%s\":\n", StoreName);
    while ((Cert = CertEnumCertificatesInStore(Store, Cert)) != NULL)
    {
        if (CertId == NULL || cert_matches(Cert, CertId))
        {
            ConPrintf(StdOut, L"Certificate %lu\n", Index);
            if (get_serial(Cert, Buffer, RTL_NUMBER_OF(Buffer)))
                ConPrintf(StdOut, L"  Serial number: %s\n", Buffer);
            CertNameToStrW(X509_ASN_ENCODING, &Cert->pCertInfo->Issuer, CERT_X500_NAME_STR, Buffer, RTL_NUMBER_OF(Buffer));
            replace_controls(Buffer);
            ConPrintf(StdOut, L"  Issuer: %s\n", Buffer);
            CertNameToStrW(X509_ASN_ENCODING, &Cert->pCertInfo->Subject, CERT_X500_NAME_STR, Buffer, RTL_NUMBER_OF(Buffer));
            replace_controls(Buffer);
            ConPrintf(StdOut, L"  Subject: %s\n", Buffer);
            print_time(L"Valid from", &Cert->pCertInfo->NotBefore);
            print_time(L"Valid to", &Cert->pCertInfo->NotAfter);
            if (get_sha1(Cert, Buffer, RTL_NUMBER_OF(Buffer)))
                ConPrintf(StdOut, L"  SHA1 hash: %s\n", Buffer);
            ++Shown;
        }
        ++Index;
    }
    CertCloseStore(Store, 0);

    if (CertId != NULL && Shown == 0)
    {
        print_error(L"store", (DWORD)CRYPT_E_NOT_FOUND);
        return FALSE;
    }
    return TRUE;
}
