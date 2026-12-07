/*
 * PROJECT:     ReactOS certutil
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CertUtil hashfile implementation
 * COPYRIGHT:   Copyright 2020 Mark Jansen (mark.jansen@reactos.org)
 */

#include "precomp.h"
#include <wincrypt.h>
#include <stdlib.h>


typedef struct
{
    LPCWSTR Name;
    ALG_ID Alg;
    DWORD ProvType;
} HashAlgorithm;

/* The SHA-2 family is only offered by the AES provider */
static const HashAlgorithm HashAlgorithms[] = {
    { L"MD2", CALG_MD2, PROV_RSA_FULL },
    { L"MD4", CALG_MD4, PROV_RSA_FULL },
    { L"MD5", CALG_MD5, PROV_RSA_FULL },
    { L"SHA1", CALG_SHA1, PROV_RSA_FULL },
    { L"SHA256", CALG_SHA_256, PROV_RSA_AES },
    { L"SHA384", CALG_SHA_384, PROV_RSA_AES },
    { L"SHA512", CALG_SHA_512, PROV_RSA_AES },
};

BOOL hash_file(LPCWSTR Filename, LPCWSTR Algorithm)
{
    HCRYPTPROV hProv;
    BOOL bSuccess = FALSE;
    const HashAlgorithm *Algo = NULL;
    size_t i;

    if (Algorithm == NULL)
        Algorithm = L"SHA1";

    for (i = 0; i < RTL_NUMBER_OF(HashAlgorithms); ++i)
    {
        if (!_wcsicmp(HashAlgorithms[i].Name, Algorithm))
        {
            Algo = &HashAlgorithms[i];
            break;
        }
    }

    if (Algo == NULL)
    {
        ConPrintf(StdOut, L"CertUtil: -hashfile command failed: unknown algorithm %s\n", Algorithm);
        return FALSE;
    }

    HANDLE hFile = CreateFileW(Filename, GENERIC_READ, FILE_SHARE_READ, NULL,
                               OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);

    if (hFile == INVALID_HANDLE_VALUE)
    {
        ConPrintf(StdOut, L"CertUtil: -hashfile command failed: %d\n", GetLastError());
        return bSuccess;
    }

    if (CryptAcquireContextW(&hProv, NULL, NULL, Algo->ProvType, CRYPT_VERIFYCONTEXT))
    {
        HCRYPTHASH hHash;

        if (CryptCreateHash(hProv, Algo->Alg, 0, 0, &hHash))
        {
            BYTE Buffer[16384];
            DWORD cbRead;

            while ((bSuccess = ReadFile(hFile, Buffer, sizeof(Buffer), &cbRead, NULL)))
            {
                if (cbRead == 0)
                    break;

                if (!CryptHashData(hHash, Buffer, cbRead, 0))
                {
                    bSuccess = FALSE;
                    ConPrintf(StdOut, L"CertUtil: -hashfile command failed to hash: %d\n", GetLastError());
                    break;
                }
            }

            if (bSuccess)
            {
                BYTE rgbHash[64];
                DWORD cbHash = sizeof(rgbHash), n;

                if (CryptGetHashParam(hHash, HP_HASHVAL, rgbHash, &cbHash, 0))
                {
                    ConPrintf(StdOut, L"%s hash of %s:\n", Algo->Name, Filename);
                    for (n = 0; n < cbHash; ++n)
                    {
                        ConPrintf(StdOut, L"%02x", rgbHash[n]);
                    }
                    ConPuts(StdOut, L"\n");
                }
                else
                {
                    ConPrintf(StdOut, L"CertUtil: -hashfile command failed to extract hash: %d\n", GetLastError());
                    bSuccess = FALSE;
                }
            }

            CryptDestroyHash(hHash);
        }
        else
        {
            ConPrintf(StdOut, L"CertUtil: -hashfile command no algorithm: %d\n", GetLastError());
        }

        CryptReleaseContext(hProv, 0);
    }
    else
    {
        ConPrintf(StdOut, L"CertUtil: -hashfile command no context: %d\n", GetLastError());
    }

    CloseHandle(hFile);
    return bSuccess;
}
