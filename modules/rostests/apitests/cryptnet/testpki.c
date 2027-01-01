/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Certificates, OCSP responses and a web server for the cryptnet tests
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "testpki.h"

#include <stdlib.h>

/* All that is encoded for a test lives here until PkiStop */
static BYTE *g_Arena;
static DWORD g_Used;
#define ARENA_SIZE (4 * 1024 * 1024)

static ULONGLONG g_Now;
static SOCKET g_Listener = INVALID_SOCKET;
static HANDLE g_Thread;
static USHORT g_Port;
static CRITICAL_SECTION g_Lock;

static struct
{
    const char *Path;
    DER Body;
    LONG Requests;
} g_Pages[24];

static BYTE *Allocate(DWORD Size)
{
    BYTE *Data = g_Arena + g_Used;

    if (Size > ARENA_SIZE - g_Used)
    {
        skip("The test needs more memory for what it encodes\n");
        ExitProcess(1);
    }
    g_Used += Size;
    return Data;
}

static DER Wrap(BYTE Tag, const BYTE *Data, DWORD Size)
{
    DER Out;
    DWORD Header = Size < 0x80 ? 2 : Size < 0x100 ? 3 : Size < 0x10000 ? 4 : 5, i;

    Out.Size = Header + Size;
    Out.Data = Allocate(Out.Size);
    Out.Data[0] = Tag;
    if (Header == 2)
        Out.Data[1] = (BYTE)Size;
    else
    {
        Out.Data[1] = (BYTE)(0x80 | (Header - 2));
        for (i = 0; i < Header - 2; i++)
            Out.Data[Header - 1 - i] = (BYTE)(Size >> (8 * i));
    }
    memcpy(Out.Data + Header, Data, Size);
    return Out;
}

/* One element with the given parts one after the other */
DER Tlv(BYTE Tag, int Count, ...)
{
    DER Parts[16];
    DWORD Size = 0;
    BYTE *Data;
    va_list Args;
    int i;

    va_start(Args, Count);
    for (i = 0; i < Count; i++)
    {
        Parts[i] = va_arg(Args, DER);
        Size += Parts[i].Size;
    }
    va_end(Args);
    Data = Allocate(Size);
    for (i = 0, Size = 0; i < Count; Size += Parts[i++].Size)
        memcpy(Data + Size, Parts[i].Data, Parts[i].Size);
    return Wrap(Tag, Data, Size);
}

static DER Text(BYTE Tag, const char *Value)
{
    return Wrap(Tag, (const BYTE *)Value, (DWORD)strlen(Value));
}

DER Oid(const char *Value)
{
    BYTE Data[32], Digits[5];
    DWORD Size = 0, Number, First;
    char *Next;
    int Count;

    First = strtoul(Value, &Next, 10);
    Number = First * 40 + strtoul(Next + 1, &Next, 10);
    for (;;)
    {
        for (Count = 0; !Count || Number; Number >>= 7)
            Digits[Count++] = Number & 0x7f;
        while (Count--)
            Data[Size++] = Digits[Count] | (Count ? 0x80 : 0);
        if (*Next != '.')
            break;
        Number = strtoul(Next + 1, &Next, 10);
    }
    return Wrap(0x06, Data, Size);
}

DER Algorithm(const char *Value)
{
    static BYTE Null[] = { 0x05, 0x00 };
    DER Parameters = { Null, sizeof(Null) };

    if (!strcmp(Value, OID_SHA256ECDSA))
        return Tlv(0x30, 1, Oid(Value));
    return Tlv(0x30, 2, Oid(Value), Parameters);
}

DER Name(const char *CommonName)
{
    return Tlv(0x30, 1, Tlv(0x31, 1, Tlv(0x30, 2, Oid("2.5.4.3"), Text(0x13, CommonName))));
}

DER Time(int Seconds)
{
    ULARGE_INTEGER Value;
    SYSTEMTIME System;
    FILETIME File;
    char Buffer[20];

    Value.QuadPart = g_Now + (LONGLONG)Seconds * 10000000;
    File.dwLowDateTime = Value.LowPart;
    File.dwHighDateTime = Value.HighPart;
    FileTimeToSystemTime(&File, &System);
    sprintf(Buffer, "%04u%02u%02u%02u%02u%02uZ", System.wYear, System.wMonth, System.wDay, System.wHour, System.wMinute,
            System.wSecond);
    return Text(0x18, Buffer);
}

/* Four bytes, the first of them not 0 and not negative */
DER Serial(DWORD Number)
{
    BYTE Data[4] = { 0x40 | ((Number >> 24) & 0x3f), (BYTE)(Number >> 16), (BYTE)(Number >> 8), (BYTE)Number };

    return Wrap(0x02, Data, sizeof(Data));
}

static DER BitString(const BYTE *Data, DWORD Size)
{
    BYTE *Copy = Allocate(Size + 1);

    Copy[0] = 0;
    memcpy(Copy + 1, Data, Size);
    return Wrap(0x03, Copy, Size + 1);
}

BOOL MakeRsaKey(TEST_KEY *Key)
{
    CERT_PUBLIC_KEY_INFO *Info;
    DWORD Size = 0;
    BOOL Ret;

    memset(Key, 0, sizeof(*Key));
    Ret = CryptAcquireContextW(&Key->Provider, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)
        && CryptGenKey(Key->Provider, AT_SIGNATURE, 2048 << 16, &Key->Key)
        && CryptExportPublicKeyInfo(Key->Provider, AT_SIGNATURE, X509_ASN_ENCODING, NULL, &Size);
    if (!Ret)
        return FALSE;
    Info = (CERT_PUBLIC_KEY_INFO *)Allocate((Size + 15) & ~7);
    Info = (CERT_PUBLIC_KEY_INFO *)(((ULONG_PTR)Info + 7) & ~(ULONG_PTR)7);
    if (!CryptExportPublicKeyInfo(Key->Provider, AT_SIGNATURE, X509_ASN_ENCODING, Info, &Size))
        return FALSE;
    Key->PublicKey.Data = Info->PublicKey.pbData;
    Key->PublicKey.Size = Info->PublicKey.cbData;
    Key->PublicKeyInfo = Tlv(0x30, 2, Algorithm(szOID_RSA_RSA), BitString(Info->PublicKey.pbData, Info->PublicKey.cbData));
    return TRUE;
}

BOOL MakeEcKey(TEST_KEY *Key)
{
    BYTE Blob[sizeof(BCRYPT_ECCKEY_BLOB) + 64];
    BCRYPT_ALG_HANDLE Provider;
    ULONG Size;
    BOOL Ret;

    memset(Key, 0, sizeof(*Key));
    if (BCryptOpenAlgorithmProvider(&Provider, BCRYPT_ECDSA_P256_ALGORITHM, NULL, 0))
        return FALSE;
    Ret = !BCryptGenerateKeyPair(Provider, &Key->EcKey, 256, 0)
        && !BCryptFinalizeKeyPair(Key->EcKey, 0)
        && !BCryptExportKey(Key->EcKey, NULL, BCRYPT_ECCPUBLIC_BLOB, Blob, sizeof(Blob), &Size, 0)
        && Size == sizeof(Blob);
    BCryptCloseAlgorithmProvider(Provider, 0);
    if (!Ret)
        return FALSE;
    /* An uncompressed point */
    Key->PublicKey.Size = 65;
    Key->PublicKey.Data = Allocate(65);
    Key->PublicKey.Data[0] = 4;
    memcpy(Key->PublicKey.Data + 1, Blob + sizeof(BCRYPT_ECCKEY_BLOB), 64);
    Key->PublicKeyInfo = Tlv(0x30, 2, Tlv(0x30, 2, Oid("1.2.840.10045.2.1"), Oid("1.2.840.10045.3.1.7")),
                             BitString(Key->PublicKey.Data, 65));
    return TRUE;
}

void FreeKey(TEST_KEY *Key)
{
    if (Key->Key)
        CryptDestroyKey(Key->Key);
    if (Key->Provider)
        CryptReleaseContext(Key->Provider, 0);
    if (Key->EcKey)
        BCryptDestroyKey(Key->EcKey);
    memset(Key, 0, sizeof(*Key));
}

static DER PositiveInteger(const BYTE *Data, DWORD Size)
{
    BYTE Value[33] = { 0 };

    while (Size > 1 && !*Data)
    {
        Data++;
        Size--;
    }
    memcpy(Value + 1, Data, Size);
    return Value[1] & 0x80 ? Wrap(0x02, Value, Size + 1) : Wrap(0x02, Value + 1, Size);
}

DER Sign(const TEST_KEY *Key, const char *AlgorithmOid, DER Tbs, DER Certificates)
{
    DER Signature = { NULL, 0 };
    BYTE Value[512];
    DWORD Size = 0, i;
    BOOL Ret = FALSE;

    if (Key->EcKey)
    {
        BCRYPT_ALG_HANDLE Provider;
        BCRYPT_HASH_HANDLE Hash;
        BYTE Digest[32];
        ULONG Length;

        if (!BCryptOpenAlgorithmProvider(&Provider, BCRYPT_SHA256_ALGORITHM, NULL, 0))
        {
            if (!BCryptCreateHash(Provider, &Hash, NULL, 0, NULL, 0, 0))
            {
                Ret = !BCryptHashData(Hash, Tbs.Data, Tbs.Size, 0) && !BCryptFinishHash(Hash, Digest, sizeof(Digest), 0)
                    && !BCryptSignHash(Key->EcKey, NULL, Digest, sizeof(Digest), Value, sizeof(Value), &Length, 0);
                BCryptDestroyHash(Hash);
            }
            BCryptCloseAlgorithmProvider(Provider, 0);
        }
        if (Ret)
            Signature = Tlv(0x30, 2, PositiveInteger(Value, 32), PositiveInteger(Value + 32, 32));
    }
    else
    {
        ALG_ID Id = !strcmp(AlgorithmOid, OID_SHA1RSA) ? CALG_SHA1 : !strcmp(AlgorithmOid, OID_MD5RSA) ? CALG_MD5
                  : !strcmp(AlgorithmOid, OID_SHA384RSA) ? CALG_SHA_384 : !strcmp(AlgorithmOid, OID_SHA512RSA) ? CALG_SHA_512
                  : CALG_SHA_256;
        HCRYPTHASH Hash;

        if (CryptCreateHash(Key->Provider, Id, 0, 0, &Hash))
        {
            Size = sizeof(Value);
            Ret = CryptHashData(Hash, Tbs.Data, Tbs.Size, 0) && CryptSignHashW(Hash, AT_SIGNATURE, NULL, 0, Value, &Size);
            CryptDestroyHash(Hash);
        }
        Signature.Data = Allocate(Size);
        Signature.Size = Size;
        /* CryptSignHash puts the last byte first */
        for (i = 0; Ret && i < Size; i++)
            Signature.Data[i] = Value[Size - 1 - i];
    }
    ok(Ret, "No signature with %s, error %lu\n", AlgorithmOid, GetLastError());
    return Tlv(0x30, 4, Tbs, Algorithm(AlgorithmOid), BitString(Signature.Data, Signature.Size), Certificates);
}

static DER Extension(const char *Id, DER Value)
{
    return Tlv(0x30, 2, Oid(Id), Tlv(0x04, 1, Value));
}

static DER Url(const char *Path)
{
    char Buffer[128];

    sprintf(Buffer, "http://127.0.0.1:%u%s", g_Port, Path);
    return Text(0x86, Buffer);
}

const CERT_CONTEXT *MakeCertificate(DWORD Number, const char *Subject, const TEST_KEY *SubjectKey, const char *Issuer,
                                    const TEST_KEY *IssuerKey, int NotBefore, int NotAfter,
                                    const TEST_EXTENSIONS *Extensions)
{
    static BYTE Version2[] = { 0xa0, 0x03, 0x02, 0x01, 0x02 }, True[] = { 0x01, 0x01, 0xff };
    const char *Oids = Extensions->Algorithm ? Extensions->Algorithm : IssuerKey->EcKey ? OID_SHA256ECDSA : OID_SHA256RSA;
    DER Version = { Version2, sizeof(Version2) }, None = { NULL, 0 }, All[5], Tbs, Encoded;
    DER CaTrue = { True, sizeof(True) };
    const CERT_CONTEXT *Certificate;
    int Count = 0;

    All[0] = All[1] = All[2] = All[3] = All[4] = None;
    if (Extensions->Ca)
        All[Count++] = Extension(szOID_BASIC_CONSTRAINTS2, Tlv(0x30, 1, CaTrue));
    if (Extensions->KeyUsage)
    {
        BYTE Bits[2] = { 0, (BYTE)Extensions->KeyUsage };
        All[Count++] = Extension(szOID_KEY_USAGE, Wrap(0x03, Bits, Extensions->KeyUsage == NO_BITS ? 1 : sizeof(Bits)));
    }
    if (Extensions->Usage)
        All[Count++] = Extension(szOID_ENHANCED_KEY_USAGE, Tlv(0x30, 1, Oid(Extensions->Usage)));
    if (Extensions->OcspPath)
        All[Count++] = Extension(szOID_AUTHORITY_INFO_ACCESS,
                                 Tlv(0x30, 1, Tlv(0x30, 2, Oid(szOID_PKIX_OCSP), Url(Extensions->OcspPath))));
    if (Extensions->CrlPath)
    {
        DER First = Tlv(0x30, 1, Tlv(0xa0, 1, Tlv(0xa0, 1, Url(Extensions->CrlPath)))), Second = None;
        if (Extensions->CrlPath2)
            Second = Tlv(0x30, 1, Tlv(0xa0, 1, Tlv(0xa0, 1, Url(Extensions->CrlPath2))));
        All[Count++] = Extension(szOID_CRL_DIST_POINTS, Tlv(0x30, 2, First, Second));
    }
    Tbs = Tlv(0x30, 8, Version, Serial(Number), Algorithm(Oids), Name(Issuer), Tlv(0x30, 2, Time(NotBefore), Time(NotAfter)),
              Name(Subject), SubjectKey->PublicKeyInfo,
              Count ? Tlv(0xa3, 1, Tlv(0x30, 5, All[0], All[1], All[2], All[3], All[4])) : None);
    Encoded = Sign(IssuerKey, Oids, Tbs, None);
    Certificate = CertCreateCertificateContext(X509_ASN_ENCODING, Encoded.Data, Encoded.Size);
    ok(Certificate != NULL, "No certificate %s, error %#lx\n", Subject, GetLastError());
    return Certificate;
}

void Serve(const char *Path, DER Body)
{
    int i;

    EnterCriticalSection(&g_Lock);
    for (i = 0; i < ARRAYSIZE(g_Pages) && g_Pages[i].Path && strcmp(g_Pages[i].Path, Path); i++);
    if (i < ARRAYSIZE(g_Pages))
    {
        g_Pages[i].Path = Path;
        g_Pages[i].Body = Body;
    }
    LeaveCriticalSection(&g_Lock);
    ok(i < ARRAYSIZE(g_Pages), "No room for %s\n", Path);
}

LONG Requests(const char *Path)
{
    LONG Count = 0;
    int i;

    EnterCriticalSection(&g_Lock);
    for (i = 0; i < ARRAYSIZE(g_Pages) && g_Pages[i].Path; i++)
        if (!strcmp(g_Pages[i].Path, Path))
            Count = g_Pages[i].Requests;
    LeaveCriticalSection(&g_Lock);
    return Count;
}

static void Answer(SOCKET Socket)
{
    static const char Missing[] = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    DER Body = { NULL, 0 };
    char Request[4096], Header[128], *End, *Path, *Field;
    int Length = 0, Received, Wanted, i;

    Request[0] = 0;
    while (!(End = strstr(Request, "\r\n\r\n")) && Length < (int)sizeof(Request) - 1
           && (Received = recv(Socket, Request + Length, sizeof(Request) - 1 - Length, 0)) > 0)
        Request[Length += Received] = 0;
    if (!End || !(Path = strchr(Request, ' ')))
        return;
    /* The rest of a POST request */
    if ((Field = strstr(Request, "Content-Length: ")) && Field < End)
    {
        Wanted = (int)(End + 4 - Request) + atoi(Field + 16);
        while (Length < Wanted && Length < (int)sizeof(Request) - 1
               && (Received = recv(Socket, Request + Length, sizeof(Request) - 1 - Length, 0)) > 0)
            Length += Received;
    }
    Path++;
    EnterCriticalSection(&g_Lock);
    for (i = 0; i < ARRAYSIZE(g_Pages) && g_Pages[i].Path; i++)
    {
        if (!strncmp(Path, g_Pages[i].Path, strlen(g_Pages[i].Path)))
        {
            g_Pages[i].Requests++;
            Body = g_Pages[i].Body;
        }
    }
    LeaveCriticalSection(&g_Lock);
    if (!Body.Size)
    {
        send(Socket, Missing, sizeof(Missing) - 1, 0);
        return;
    }
    sprintf(Header, "HTTP/1.1 200 OK\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n", Body.Size);
    send(Socket, Header, (int)strlen(Header), 0);
    send(Socket, (char *)Body.Data, Body.Size, 0);
}

static DWORD WINAPI ServerThread(void *Parameter)
{
    DWORD Timeout = 5000;
    SOCKET Socket;

    while ((Socket = accept(g_Listener, NULL, NULL)) != INVALID_SOCKET)
    {
        setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
        Answer(Socket);
        shutdown(Socket, SD_SEND);
        closesocket(Socket);
    }
    return 0;
}

BOOL PkiStart(void)
{
    struct sockaddr_in Address = { 0 };
    int Size = sizeof(Address);
    FILETIME Now;
    WSADATA Data;

    GetSystemTimeAsFileTime(&Now);
    g_Now = ((ULONGLONG)Now.dwHighDateTime << 32) | Now.dwLowDateTime;
    g_Used = 0;
    memset(g_Pages, 0, sizeof(g_Pages));
    InitializeCriticalSection(&g_Lock);
    g_Arena = VirtualAlloc(NULL, ARENA_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_Arena || WSAStartup(MAKEWORD(2, 2), &Data))
        return FALSE;
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    g_Listener = socket(AF_INET, SOCK_STREAM, 0);
    if (bind(g_Listener, (struct sockaddr *)&Address, sizeof(Address)) || listen(g_Listener, 16)
        || getsockname(g_Listener, (struct sockaddr *)&Address, &Size))
        return FALSE;
    g_Port = ntohs(Address.sin_port);
    g_Thread = CreateThread(NULL, 0, ServerThread, NULL, 0, NULL);
    return g_Thread != NULL;
}

void PkiStop(void)
{
    closesocket(g_Listener);
    if (g_Thread)
    {
        WaitForSingleObject(g_Thread, 10000);
        CloseHandle(g_Thread);
        g_Thread = NULL;
    }
    WSACleanup();
    VirtualFree(g_Arena, 0, MEM_RELEASE);
    DeleteCriticalSection(&g_Lock);
}
