/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Known answers of the hashes and of AES of the default cryptographic provider on messages of every
 *              size class, and the same computations on several threads at once. The library behind the provider
 *              has code for the instructions of the processor (AES-NI, SHA-NI, vector registers): this checks that
 *              it computes the same as the portable code did, and that the vector registers of a thread stay its own.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka
 *
 * Vectors: MD5, SHA-1, SHA-256 and SHA-512 of the bytes (i * 7 + 3) & 0xff, i = 0 ... n - 1 (computed with another
 * implementation); FIPS 197 appendix C.1, C.2 and C.3 (AES-128, AES-192, AES-256 in ECB mode); NIST SP 800-38A
 * F.2.1 (AES-128 in CBC mode).
 */

#include "precomp.h"

#include <wincrypt.h>

typedef struct _HASH_VECTOR
{
    DWORD Length;
    const char *Md5;
    const char *Sha1;
    const char *Sha256;
    const char *Sha512;
} HASH_VECTOR;

static const HASH_VECTOR HashVectors[] =
{
    { 0,
      "d41d8cd98f00b204e9800998ecf8427e",
      "da39a3ee5e6b4b0d3255bfef95601890afd80709",
      "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
      "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e" },
    { 1,
      "8666683506aacd900bbd5a74ac4edf68",
      "9842926af7ca0a8cca12604f945414f07b01e13d",
      "084fed08b978af4d7d196a7446a86b58009e636b611db16211b65a9aadff29c5",
      "e45bf5817ddf94aa2f7a407071f0eedc6beb98f768b4cd33d1176d44d1563a45a5d7212290eb7670c6786b13591aedac86478993895e8b24e612014abaa6ba04" },
    { 3,
      "c9aee4810523ef8658121b8d492c6b41",
      "4201de9f98cb0a9b8cf52398be7802b55d45266a",
      "6ab0dba1f4f1dfbb37b4f9eeb092c09fca4900ad32bdcd147d8dde35d6c87c35",
      "8853167ab14c043919981a6409307ef68b5b726f4b80dcab259daa24b7cabcb8b4bbfd3e2e36ed98465059661f672e6529cdcc673e7eabfa78dd3186745b112a" },
    { 55,
      "52c0e574e1198de5fe3f8f11440dcb1b",
      "ddf57317ef34bfee3b6df83d359098930eb278bc",
      "e7313d333c272e639f790978283f9eb392e843d0f29b7016828bb1daa4aac70b",
      "14fd424b1fcadee624da946ab03f7e1def7c0d6e00f689594319881a26ff30b875ba4c622ac13100c8cc784c9c2eb23159aecbb4a02e3999062f551193e2b256" },
    { 56,
      "46c9907fc908ee68b1e7b8e71286a518",
      "a0d492bb0fc889d0eca3bc137066ab6f4f74f369",
      "4324d65f3c103567f5589c710bc08f8523f929a9272e3af36fc968e52abc6c27",
      "480fa85be41ef55a41208ca28ffc8743c91cf7d24758defe6f95bfb16de614fc86b701034896b047dd571de4318853d80e0809df162f1752cb26da6ddb94a0dd" },
    { 63,
      "a62f6d59e837867693f042f5b8f5a236",
      "c55856749bef509bdfe6bfebfc7bf4e793e82132",
      "81c80242132f230c3bd41b3e63bbcff16107339549214a99614ff26664625055",
      "ecd42a703a4e93e163d60d55e3785b1a763838b0351bc2e6f7c94b4bfb24f9aa15da5d744ebcebe11f0fc4315d45ba3a047b6e60e07448357f2795bf34b73502" },
    { 64,
      "7160b8fb5e9e4023d549c3971fbaeead",
      "bede92be29c3874e1b54ddc77988d606fc857a8e",
      "39e3d7b6b5d075d37d053ad89b24b41bef4f3c29760c84447cab3f3be1882241",
      "8f3cc30b3fb5bf963688a46488249248ac2c67f0f85a145233c6c1e3c16dcd1df634c07d1d31da02576f65b9cf64e1c3fdb318b689b8a14e2e9552bcf30fb133" },
    { 65,
      "70bd662e7aefbda85a0f7244167b7897",
      "b05a80522b053d6dc7e0a517d0e70212c7dad11f",
      "aacca6ff74fdbb296d165a45cecfa04e5127bc008770fbbdd48006f2d2fae95e",
      "22050d1b2c5bd016c4b04c3e84f513ffbbbc057f83dc9ab196fee6684e5ee19d98b84c6538b3c5e1fc67dbc484e9d0a198254e41d0fa0cf5106991e106632419" },
    { 127,
      "acce2474d6cc8302120d09c818d17ef7",
      "34d5e582029e9b9b85b2febe31da3db7cdabaaea",
      "a8d23e75d936f303d248888d9b165ee543f4cbafcad3c9dd2a79bd84faa11d07",
      "e0b6a20f1c0c88970a9340152cd5a1c1ecf3d3b8de55102741879438079473540133b812706e5dbec322c8c9523b6fc8c6d16ee626e87ad5fe3d2916afedc369" },
    { 128,
      "10b2da1a82f16d99a81a7203fe9f02cb",
      "a09133e6730ffe899efb70204cb5646cd5dc24ee",
      "d2742f1f4ac6bb7ca2b239ee18402ba8b3f9f8e652d2a72973c2b9ba11c08cf6",
      "99b16f17aa0b969a5b8f08f367719d516e330ccd2660b6f0688ec031dbc783de50a1cd185a2568dba75070a2403d17d4741d163578515dfd2ff756ddfe4d47b1" },
    { 129,
      "03fefbbcebe2959cf2270241aafe0250",
      "808aea332ce367541d37adae7f94e59c5c1a934e",
      "307f8fc2c1622b92762e818d39a185d4d667ad49a4b07ceae1f4afa008a93ec4",
      "a1556e29185778aa5991e34b8884c840d589f0fbb4b8ed590e51e9ac4eb03a008125000db2671f8fe7f485b59a77b518670078ecb41a54b4cd02a7f1d2ca4c6d" },
    { 1000,
      "10046f077f2082ac19676b8079f1cb1a",
      "4231a8a50a10fa9758db8ec71fdef855b751048a",
      "1e9bc38cbf860b9ec31918b065f9b52476c549a782e0e7990bed8ce3868d2371",
      "00e36fccf193e59697a92b5ab24666ce6326d7fa16bf10832d0991ddc591112e9dfa6a636950ed9c4d67344a760654c2ff7785e1d60094d651038735b5dccabd" },
    { 65537,
      "8bbe2ba9b420c53493027ed87dbc57c8",
      "445ae28c60d5dd584606c8f399c2ae4581279c7a",
      "ad8b370d36508e55e3c9cd44667a6e36e35955d0ff9f8fe59805bb18c2db5dd8",
      "09ea91cb14254d3769252330d6deed58ac5c5579a7cd22767073c2976e999d0da03590c9fb524859155bcd8eeaf9a14cd1051449b4533f7b37a2abed43c4b44e" },
    { 1048581,
      "358cbc539eda81753a429046ded55d68",
      "1213f4d0d1133809c959f68ef5472235ac8af78c",
      "925197be3ab2011bae3afd2c8bd521a918aaf9971c56aaabaa6a5b4bdd57043a",
      "bf2321ae00a9b7df66eaa356f8b54572d1b589408c9f91875fdb4b9869aee59f5178c1241e38c4d10b0a4363723e77fd66389f8f13bf5bb80981eafc8ca03dae" },
};

static const DWORD ChunkSizes[] = { 0, 1, 7, 64, 100, 4096 };  /* 0: the whole message in one call */

static void
FillPattern(BYTE *Buffer, DWORD Length)
{
    DWORD i;

    for (i = 0; i < Length; i++)
        Buffer[i] = (BYTE)(i * 7 + 3);
}

static void
ToHex(const BYTE *Data, DWORD Length, char *Out)
{
    static const char Digits[] = "0123456789abcdef";
    DWORD i;

    for (i = 0; i < Length; i++)
    {
        Out[2 * i] = Digits[Data[i] >> 4];
        Out[2 * i + 1] = Digits[Data[i] & 15];
    }
    Out[2 * Length] = 0;
}

/* The digest of Data, handed to the provider in pieces of Chunk bytes (0: all at once), as hex */
static BOOL
HashHex(HCRYPTPROV Prov, ALG_ID Alg, const BYTE *Data, DWORD Length, DWORD Chunk, char *Hex)
{
    HCRYPTHASH Hash;
    BYTE Digest[64];
    DWORD Size = sizeof(Digest), Done = 0, Piece;

    if (!CryptCreateHash(Prov, Alg, 0, 0, &Hash))
        return FALSE;
    do
    {
        Piece = (Chunk && Length - Done > Chunk) ? Chunk : Length - Done;
        if (Piece && !CryptHashData(Hash, Data + Done, Piece, 0))
        {
            CryptDestroyHash(Hash);
            return FALSE;
        }
        Done += Piece;
    } while (Done < Length);
    if (!CryptGetHashParam(Hash, HP_HASHVAL, Digest, &Size, 0))
    {
        CryptDestroyHash(Hash);
        return FALSE;
    }
    CryptDestroyHash(Hash);
    ToHex(Digest, Size, Hex);
    return TRUE;
}

static void
TestHashes(HCRYPTPROV Prov)
{
    static const ALG_ID Algs[] = { CALG_MD5, CALG_SHA1, CALG_SHA_256, CALG_SHA_512 };
    static const char *Names[] = { "MD5", "SHA-1", "SHA-256", "SHA-512" };
    BYTE *Data;
    char Hex[130];
    DWORD v, a, c;

    Data = HeapAlloc(GetProcessHeap(), 0, 1048581 + 1);
    if (!Data)
    {
        skip("out of memory\n");
        return;
    }
    FillPattern(Data, 1048581);

    for (v = 0; v < ARRAYSIZE(HashVectors); v++)
    {
        for (a = 0; a < ARRAYSIZE(Algs); a++)
        {
            const char *Expected = a == 0 ? HashVectors[v].Md5 : a == 1 ? HashVectors[v].Sha1 :
                                   a == 2 ? HashVectors[v].Sha256 : HashVectors[v].Sha512;

            for (c = 0; c < ARRAYSIZE(ChunkSizes); c++)
            {
                /* the long messages in one-byte pieces would only cost time */
                if (ChunkSizes[c] && ChunkSizes[c] < 64 && HashVectors[v].Length > 70000)
                    continue;
                Hex[0] = 0;
                ok(HashHex(Prov, Algs[a], Data, HashVectors[v].Length, ChunkSizes[c], Hex),
                   "%s of %lu bytes failed, error %lu\n", Names[a], HashVectors[v].Length, GetLastError());
                ok(!strcmp(Hex, Expected), "%s of %lu bytes in pieces of %lu: got %s, expected %s\n",
                   Names[a], HashVectors[v].Length, ChunkSizes[c], Hex, Expected);
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Data);
}

static void
HexToBytes(const char *Hex, BYTE *Out, DWORD Length)
{
    DWORD i;

    for (i = 0; i < Length; i++)
    {
        BYTE hi = Hex[2 * i] <= '9' ? Hex[2 * i] - '0' : Hex[2 * i] - 'a' + 10;
        BYTE lo = Hex[2 * i + 1] <= '9' ? Hex[2 * i + 1] - '0' : Hex[2 * i + 1] - 'a' + 10;

        Out[i] = (hi << 4) | lo;
    }
}

typedef struct _AES_VECTOR
{
    ALG_ID Alg;
    DWORD KeyLength;
    BOOL Cbc;
    const char *Key;
    const char *Iv;
    const char *Plain;
    const char *Cipher;
    DWORD Length;
} AES_VECTOR;

static const AES_VECTOR AesVectors[] =
{
    { CALG_AES_128, 16, FALSE, "000102030405060708090a0b0c0d0e0f", NULL,
      "00112233445566778899aabbccddeeff", "69c4e0d86a7b0430d8cdb78070b4c55a", 16 },
    { CALG_AES_192, 24, FALSE, "000102030405060708090a0b0c0d0e0f1011121314151617", NULL,
      "00112233445566778899aabbccddeeff", "dda97ca4864cdfe06eaf70a0ec0d7191", 16 },
    { CALG_AES_256, 32, FALSE, "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", NULL,
      "00112233445566778899aabbccddeeff", "8ea2b7ca516745bfeafc49904b496089", 16 },
    { CALG_AES_128, 16, TRUE, "2b7e151628aed2a6abf7158809cf4f3c", "000102030405060708090a0b0c0d0e0f",
      "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
      "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710",
      "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2"
      "73bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7", 64 },
};

/* Encrypts the vector, without padding, and returns whether the ciphertext is the expected one */
static BOOL
EncryptVector(HCRYPTPROV Prov, const AES_VECTOR *Vector, BYTE *Out)
{
    struct
    {
        BLOBHEADER Header;
        DWORD KeyLength;
        BYTE Key[32];
    } Blob;
    HCRYPTKEY Key;
    DWORD Mode = Vector->Cbc ? CRYPT_MODE_CBC : CRYPT_MODE_ECB, Length = Vector->Length;
    BYTE Iv[16];
    BOOL Ret;

    Blob.Header.bType = PLAINTEXTKEYBLOB;
    Blob.Header.bVersion = CUR_BLOB_VERSION;
    Blob.Header.reserved = 0;
    Blob.Header.aiKeyAlg = Vector->Alg;
    Blob.KeyLength = Vector->KeyLength;
    HexToBytes(Vector->Key, Blob.Key, Vector->KeyLength);
    if (!CryptImportKey(Prov, (BYTE *)&Blob, sizeof(BLOBHEADER) + sizeof(DWORD) + Vector->KeyLength, 0, 0, &Key))
        return FALSE;
    Ret = CryptSetKeyParam(Key, KP_MODE, (BYTE *)&Mode, 0);
    if (Ret && Vector->Cbc)
    {
        HexToBytes(Vector->Iv, Iv, 16);
        Ret = CryptSetKeyParam(Key, KP_IV, Iv, 0);
    }
    if (Ret)
    {
        HexToBytes(Vector->Plain, Out, Vector->Length);
        Ret = CryptEncrypt(Key, 0, FALSE, 0, Out, &Length, Vector->Length);
    }
    CryptDestroyKey(Key);
    return Ret;
}

static void
TestAes(HCRYPTPROV Prov)
{
    DWORD i;
    BYTE Out[64];
    char Hex[130];

    for (i = 0; i < ARRAYSIZE(AesVectors); i++)
    {
        BOOL Ret = EncryptVector(Prov, &AesVectors[i], Out);

        ok(Ret, "AES vector %lu failed, error %lu\n", i, GetLastError());
        if (!Ret)
            continue;
        ToHex(Out, AesVectors[i].Length, Hex);
        ok(!strcmp(Hex, AesVectors[i].Cipher), "AES vector %lu: got %s, expected %s\n", i, Hex, AesVectors[i].Cipher);
    }
}

#define THREADS 4
#define ROUNDS 150

static LONG Failures;

/* A vector register of this thread is live across the calls into the provider: the sum must come out right no
 * matter how often the thread is switched out in the middle of it */
static DWORD WINAPI
ThreadProc(PVOID Context)
{
    HCRYPTPROV Prov;
    BYTE *Data;
    char Hex[130];
    DWORD i, k;
    volatile double Sum = 0.0;

    if (!CryptAcquireContextW(&Prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
    {
        InterlockedIncrement(&Failures);
        return 0;
    }
    Data = HeapAlloc(GetProcessHeap(), 0, 65537);
    if (!Data)
    {
        CryptReleaseContext(Prov, 0);
        InterlockedIncrement(&Failures);
        return 0;
    }
    FillPattern(Data, 65537);
    for (i = 0; i < ROUNDS; i++)
    {
        BYTE Out[64];

        for (k = 0; k < 64; k++)
            Sum += (double)(k + 1) * (double)(Context ? 3 : 5);
        if (!HashHex(Prov, CALG_SHA_256, Data, 65537, 0, Hex) || strcmp(Hex, HashVectors[12].Sha256))
            InterlockedIncrement(&Failures);
        if (!HashHex(Prov, CALG_SHA_512, Data, 65537, 0, Hex) || strcmp(Hex, HashVectors[12].Sha512))
            InterlockedIncrement(&Failures);
        if (!HashHex(Prov, CALG_SHA1, Data, 65537, 0, Hex) || strcmp(Hex, HashVectors[12].Sha1))
            InterlockedIncrement(&Failures);
        if (!EncryptVector(Prov, &AesVectors[3], Out))
            InterlockedIncrement(&Failures);
        else
        {
            ToHex(Out, 64, Hex);
            if (strcmp(Hex, AesVectors[3].Cipher))
                InterlockedIncrement(&Failures);
        }
        for (k = 0; k < 64; k++)
            Sum -= (double)(k + 1) * (double)(Context ? 3 : 5);
        if (Sum != 0.0)
        {
            InterlockedIncrement(&Failures);
            Sum = 0.0;
        }
    }
    HeapFree(GetProcessHeap(), 0, Data);
    CryptReleaseContext(Prov, 0);
    return 0;
}

static void
TestThreads(void)
{
    HANDLE Threads[THREADS];
    DWORD i;

    Failures = 0;
    for (i = 0; i < THREADS; i++)
    {
        Threads[i] = CreateThread(NULL, 0, ThreadProc, (PVOID)(ULONG_PTR)(i & 1), 0, NULL);
        ok(Threads[i] != NULL, "CreateThread failed, error %lu\n", GetLastError());
    }
    for (i = 0; i < THREADS; i++)
    {
        if (!Threads[i])
            continue;
        WaitForSingleObject(Threads[i], INFINITE);
        CloseHandle(Threads[i]);
    }
    ok(Failures == 0, "%ld wrong results with %d threads at once\n", Failures, THREADS);
}

START_TEST(CryptSimd)
{
    HCRYPTPROV Prov;

    if (!CryptAcquireContextW(&Prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
    {
        skip("CryptAcquireContext failed, error %lu\n", GetLastError());
        return;
    }
    TestHashes(Prov);
    TestAes(Prov);
    CryptReleaseContext(Prov, 0);
    TestThreads();
}
