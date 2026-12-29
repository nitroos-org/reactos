/*
 * PROJECT:     ReactOS Kernel Security Support Provider Interface Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Encryption and decryption support for ksecdd
 * COPYRIGHT:   Copyright 2014-2020 Timo Kreuzer <timo.kreuzer@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "ksecdd.h"

/* The first two make the key, the third one makes the start value of the block chaining */
MD5_CTX KsecLoadTimeStartMd5s[3];
DES3_KEY KsecGlobalDes3Key;
AES_KEY KsecGlobalAesKey;
UCHAR KsecGlobalStartValue[16];

typedef struct _KSEC_PROCESS_DATA
{
    PEPROCESS Process;
    HANDLE ProcessId;
    LONGLONG CreateTime;
    ULONG_PTR DirectoryTableBase;
} KSEC_PROCESS_DATA, *PKSEC_PROCESS_DATA;

typedef struct _KSEC_LOGON_DATA
{
    LUID LogonId;
} KSEC_LOGON_DATA, *PKSEC_LOGON_DATA;

VOID
NTAPI
KsecInitializeEncryptionSupport (
    VOID)
{
    KSEC_ENTROPY_DATA EntropyData;
    MD5_CTX Md5Context;
    static const UCHAR StartValueLabel[] = "KsecStartValue";
    UCHAR KeyDataBuffer[32];
    UCHAR RandomData[96];
    ULONG i;

    /* Secret material from the system random number generator; the gathered data stays in, for the case where
       the generator failed its self-test (then RandomData is zero) */
    RtlZeroMemory(RandomData, sizeof(RandomData));
    KsecGenRandom(RandomData, sizeof(RandomData));

    KsecGatherEntropyData(&EntropyData);
    MD5Init(&Md5Context);
    MD5Update(&Md5Context, RandomData, 32);
    MD5Update(&Md5Context, (PVOID)&EntropyData, sizeof(EntropyData));
    KsecLoadTimeStartMd5s[0] = Md5Context;
    MD5Final(&Md5Context);
    RtlCopyMemory(KeyDataBuffer, &Md5Context.digest, 16);

    KsecGatherEntropyData(&EntropyData);
    Md5Context = KsecLoadTimeStartMd5s[0];
    MD5Update(&Md5Context, (PVOID)&EntropyData, sizeof(EntropyData));
    KsecLoadTimeStartMd5s[1] = Md5Context;
    MD5Final(&Md5Context);
    RtlCopyMemory(&KeyDataBuffer[16], &Md5Context.digest, 16);

    /* The start value has a state of its own, with random data and gathered data that are in no key: it says nothing
       about the key bytes */
    KsecGatherEntropyData(&EntropyData);
    MD5Init(&Md5Context);
    MD5Update(&Md5Context, (PVOID)StartValueLabel, sizeof(StartValueLabel));
    MD5Update(&Md5Context, &RandomData[64], 32);
    MD5Update(&Md5Context, (PVOID)&EntropyData, sizeof(EntropyData));
    KsecLoadTimeStartMd5s[2] = Md5Context;
    MD5Final(&Md5Context);
    RtlCopyMemory(KsecGlobalStartValue, &Md5Context.digest, sizeof(KsecGlobalStartValue));

    /* The keys themselves are random: the MD5 values above only add to them */
    for (i = 0; i < sizeof(KeyDataBuffer); i++)
        KeyDataBuffer[i] ^= RandomData[32 + i];
    RtlSecureZeroMemory(RandomData, sizeof(RandomData));
    RtlSecureZeroMemory(&EntropyData, sizeof(EntropyData));

    /* Create the global keys */
    aes_setup(KeyDataBuffer, 32, 0, &KsecGlobalAesKey);
    des3_setup(KeyDataBuffer, 24, 0, &KsecGlobalDes3Key);

    /* Erase the temp data */
    RtlSecureZeroMemory(KeyDataBuffer, sizeof(KeyDataBuffer));
    RtlSecureZeroMemory(&Md5Context, sizeof(Md5Context));
}

static
VOID
KsecGetKeyData (
    _Out_ UCHAR KeyData[32],
    _Out_ UCHAR StartValue[16],
    _In_ ULONG OptionFlags)
{
    MD5_CTX Md5Contexts[3];
    KSEC_PROCESS_DATA ProcessData;
    KSEC_LOGON_DATA LogonData;
    PEPROCESS CurrentProcess;
    PACCESS_TOKEN Token;

    /* We need to generate the key, start with our load MD5s */
    Md5Contexts[0] = KsecLoadTimeStartMd5s[0];
    Md5Contexts[1] = KsecLoadTimeStartMd5s[1];
    Md5Contexts[2] = KsecLoadTimeStartMd5s[2];

    /* Get the current process */
    CurrentProcess = PsGetCurrentProcess();

    if (OptionFlags == RTL_ENCRYPT_OPTION_SAME_PROCESS)
    {
        /* Hash some process specific data to generate the key */
        RtlZeroMemory(&ProcessData, sizeof(ProcessData));
        ProcessData.Process = CurrentProcess;
        ProcessData.ProcessId = CurrentProcess->UniqueProcessId;
        ProcessData.CreateTime = PsGetProcessCreateTimeQuadPart(CurrentProcess);
        ProcessData.DirectoryTableBase = CurrentProcess->Pcb.DirectoryTableBase[0];
        MD5Update(&Md5Contexts[0], (PVOID)&ProcessData, sizeof(ProcessData));
        MD5Update(&Md5Contexts[1], (PVOID)&ProcessData, sizeof(ProcessData));
        MD5Update(&Md5Contexts[2], (PVOID)&ProcessData, sizeof(ProcessData));
    }
    else if (OptionFlags == RTL_ENCRYPT_OPTION_SAME_LOGON)
    {
        /* Hash the logon id to generate the key */
        RtlZeroMemory(&LogonData, sizeof(LogonData));
        Token = PsReferencePrimaryToken(CurrentProcess);
        SeQueryAuthenticationIdToken(Token, &LogonData.LogonId);
        PsDereferencePrimaryToken(Token);
        MD5Update(&Md5Contexts[0], (PVOID)&LogonData, sizeof(LogonData));
        MD5Update(&Md5Contexts[1], (PVOID)&LogonData, sizeof(LogonData));
        MD5Update(&Md5Contexts[2], (PVOID)&LogonData, sizeof(LogonData));
    }
    else if (OptionFlags == RTL_ENCRYPT_OPTION_CROSS_PROCESS)
    {
        /* Use the original MD5s to generate the global key */
        NOTHING;
    }
    else
    {
        /* Must not pass anything else */
        ASSERT(FALSE);
    }

    /* Finalize the MD5s */
    MD5Final(&Md5Contexts[0]);
    MD5Final(&Md5Contexts[1]);
    MD5Final(&Md5Contexts[2]);

    /* Copy the md5 data */
    RtlCopyMemory(KeyData, &Md5Contexts[0].digest, 16);
    RtlCopyMemory((PUCHAR)KeyData + 16, &Md5Contexts[1].digest, 16);
    RtlCopyMemory(StartValue, &Md5Contexts[2].digest, 16);

    /* Erase the temp data */
    RtlSecureZeroMemory(&Md5Contexts, sizeof(Md5Contexts));
    RtlSecureZeroMemory(&ProcessData, sizeof(ProcessData));
    RtlSecureZeroMemory(&LogonData, sizeof(LogonData));
}

static
VOID
KsecGetDes3Key (
    _Out_ PDES3_KEY Des3Key,
    _Out_ UCHAR StartValue[16],
    _In_ ULONG OptionFlags)
{
    UCHAR KeyDataBuffer[32];

    /* Check if the caller allows cross process encryption */
    if (OptionFlags == RTL_ENCRYPT_OPTION_CROSS_PROCESS)
    {
        /* Return our global cached DES3 key */
        *Des3Key = KsecGlobalDes3Key;
        RtlCopyMemory(StartValue, KsecGlobalStartValue, sizeof(KsecGlobalStartValue));
    }
    else
    {
        /* Setup the key */
        KsecGetKeyData(KeyDataBuffer, StartValue, OptionFlags);
        des3_setup(KeyDataBuffer, 24, 0, Des3Key);

        /* Erase the temp data */
        RtlSecureZeroMemory(KeyDataBuffer, sizeof(KeyDataBuffer));
    }
}

static
VOID
KsecGetAesKey (
    _Out_ PAES_KEY AesKey,
    _Out_ UCHAR StartValue[16],
    _In_ ULONG OptionFlags)
{
    UCHAR KeyDataBuffer[32];

    /* Check if the caller allows cross process encryption */
    if (OptionFlags == RTL_ENCRYPT_OPTION_CROSS_PROCESS)
    {
        /* Return our global cached AES key */
        *AesKey = KsecGlobalAesKey;
        RtlCopyMemory(StartValue, KsecGlobalStartValue, sizeof(KsecGlobalStartValue));
    }
    else
    {
        /* Setup the key */
        KsecGetKeyData(KeyDataBuffer, StartValue, OptionFlags);
        aes_setup(KeyDataBuffer, 32, 0, AesKey);

        /* Erase the temp data */
        RtlSecureZeroMemory(KeyDataBuffer, sizeof(KeyDataBuffer));
    }
}

static
VOID
KsecEncryptMemoryDes3 (
    _Inout_ PVOID Buffer,
    _In_ ULONG Length,
    _In_ ULONG OptionFlags)
{
    UCHAR EncryptedBlockData[8];
    UCHAR ChainData[8];
    UCHAR StartValue[16];
    ULONG i;
    DES3_KEY Des3Key;

    /* Get they triple DES key */
    KsecGetDes3Key(&Des3Key, StartValue, OptionFlags);
    RtlCopyMemory(ChainData, StartValue, sizeof(ChainData));

    /* Do the triple DES encryption */
    while (Length >= sizeof(EncryptedBlockData))
    {
        /* Combine the block with the encrypted block before it */
        for (i = 0; i < sizeof(ChainData); i++)
            ChainData[i] ^= ((PUCHAR)Buffer)[i];

        des3_ecb_encrypt(ChainData, EncryptedBlockData, &Des3Key);
        RtlCopyMemory(Buffer, EncryptedBlockData, sizeof(EncryptedBlockData));
        RtlCopyMemory(ChainData, EncryptedBlockData, sizeof(ChainData));
        Buffer = (PUCHAR)Buffer + sizeof(EncryptedBlockData);
        Length -= sizeof(EncryptedBlockData);
    }

    /* Erase the key data */
    RtlSecureZeroMemory(&Des3Key, sizeof(Des3Key));
    RtlSecureZeroMemory(StartValue, sizeof(StartValue));
    RtlSecureZeroMemory(ChainData, sizeof(ChainData));
}

static
VOID
KsecDecryptMemoryDes3 (
    _Inout_ PVOID Buffer,
    _In_ ULONG Length,
    _In_ ULONG OptionFlags)
{
    UCHAR EncryptedBlockData[8];
    UCHAR ChainData[8];
    UCHAR BlockData[8];
    UCHAR StartValue[16];
    ULONG i;
    DES3_KEY Des3Key;

    /* Get they triple DES key */
    KsecGetDes3Key(&Des3Key, StartValue, OptionFlags);
    RtlCopyMemory(ChainData, StartValue, sizeof(ChainData));

    /* Do the triple DES decryption */
    while (Length >= sizeof(BlockData))
    {
        /* The caller can write to the buffer meanwhile: read the encrypted block once */
        RtlCopyMemory(EncryptedBlockData, Buffer, sizeof(EncryptedBlockData));
        des3_ecb_decrypt(EncryptedBlockData, BlockData, &Des3Key);

        /* Take the encrypted block before it out again */
        for (i = 0; i < sizeof(BlockData); i++)
            BlockData[i] ^= ChainData[i];

        RtlCopyMemory(Buffer, BlockData, sizeof(BlockData));
        RtlCopyMemory(ChainData, EncryptedBlockData, sizeof(ChainData));
        Buffer = (PUCHAR)Buffer + sizeof(BlockData);
        Length -= sizeof(BlockData);
    }

    /* Erase the key data and the last decrypted block */
    RtlSecureZeroMemory(&Des3Key, sizeof(Des3Key));
    RtlSecureZeroMemory(StartValue, sizeof(StartValue));
    RtlSecureZeroMemory(ChainData, sizeof(ChainData));
    RtlSecureZeroMemory(BlockData, sizeof(BlockData));
}

static
VOID
KsecEncryptMemoryAes (
    _Inout_ PVOID Buffer,
    _In_ ULONG Length,
    _In_ ULONG OptionFlags)
{
    UCHAR EncryptedBlockData[16];
    UCHAR ChainData[16];
    UCHAR StartValue[16];
    ULONG i;
    AES_KEY AesKey;

    /* Get they AES key */
    KsecGetAesKey(&AesKey, StartValue, OptionFlags);
    RtlCopyMemory(ChainData, StartValue, sizeof(ChainData));

    /* Do the AES encryption */
    while (Length >= sizeof(EncryptedBlockData))
    {
        /* Combine the block with the encrypted block before it */
        for (i = 0; i < sizeof(ChainData); i++)
            ChainData[i] ^= ((PUCHAR)Buffer)[i];

        aes_ecb_encrypt(ChainData, EncryptedBlockData, &AesKey);
        RtlCopyMemory(Buffer, EncryptedBlockData, sizeof(EncryptedBlockData));
        RtlCopyMemory(ChainData, EncryptedBlockData, sizeof(ChainData));
        Buffer = (PUCHAR)Buffer + sizeof(EncryptedBlockData);
        Length -= sizeof(EncryptedBlockData);
    }

    /* Erase the key data */
    RtlSecureZeroMemory(&AesKey, sizeof(AesKey));
    RtlSecureZeroMemory(StartValue, sizeof(StartValue));
    RtlSecureZeroMemory(ChainData, sizeof(ChainData));
}

static
VOID
KsecDecryptMemoryAes (
    _Inout_ PVOID Buffer,
    _In_ ULONG Length,
    _In_ ULONG OptionFlags)
{
    UCHAR EncryptedBlockData[16];
    UCHAR ChainData[16];
    UCHAR BlockData[16];
    UCHAR StartValue[16];
    ULONG i;
    AES_KEY AesKey;

    /* Get they AES key */
    KsecGetAesKey(&AesKey, StartValue, OptionFlags);
    RtlCopyMemory(ChainData, StartValue, sizeof(ChainData));

    /* Do the AES decryption */
    while (Length >= sizeof(BlockData))
    {
        /* The caller can write to the buffer meanwhile: read the encrypted block once */
        RtlCopyMemory(EncryptedBlockData, Buffer, sizeof(EncryptedBlockData));
        aes_ecb_decrypt(EncryptedBlockData, BlockData, &AesKey);

        /* Take the encrypted block before it out again */
        for (i = 0; i < sizeof(BlockData); i++)
            BlockData[i] ^= ChainData[i];

        RtlCopyMemory(Buffer, BlockData, sizeof(BlockData));
        RtlCopyMemory(ChainData, EncryptedBlockData, sizeof(ChainData));
        Buffer = (PUCHAR)Buffer + sizeof(BlockData);
        Length -= sizeof(BlockData);
    }

    /* Erase the key data and the last decrypted block */
    RtlSecureZeroMemory(&AesKey, sizeof(AesKey));
    RtlSecureZeroMemory(StartValue, sizeof(StartValue));
    RtlSecureZeroMemory(ChainData, sizeof(ChainData));
    RtlSecureZeroMemory(BlockData, sizeof(BlockData));
}

NTSTATUS
NTAPI
KsecEncryptMemory (
    _Inout_ PVOID Buffer,
    _In_ ULONG Length,
    _In_ ULONG OptionFlags)
{
    /* Validate parameter */
    if (OptionFlags > RTL_ENCRYPT_OPTION_SAME_LOGON)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Check if the length is not 16 bytes aligned */
    if (Length & 15)
    {
        /* Is it at least 8 bytes aligned? */
        if (Length & 7)
        {
            /* No, we can't deal with it! */
            return STATUS_INVALID_PARAMETER;
        }

        /* Use triple DES encryption */
        KsecEncryptMemoryDes3(Buffer, Length, OptionFlags);
    }
    else
    {
        /* Use AES encryption */
        KsecEncryptMemoryAes(Buffer, Length, OptionFlags);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
KsecDecryptMemory (
    _Inout_ PVOID Buffer,
    _In_ ULONG Length,
    _In_ ULONG OptionFlags)
{
    /* Validate parameter */
    if (OptionFlags > RTL_ENCRYPT_OPTION_SAME_LOGON)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Check if the length is not 16 bytes aligned */
    if (Length & 15)
    {
        /* Is it at least 8 bytes aligned? */
        if (Length & 7)
        {
            /* No, we can't deal with it! */
            return STATUS_INVALID_PARAMETER;
        }

        /* Use triple DES encryption */
        KsecDecryptMemoryDes3(Buffer, Length, OptionFlags);
    }
    else
    {
        /* Use AES encryption */
        KsecDecryptMemoryAes(Buffer, Length, OptionFlags);
    }

    return STATUS_SUCCESS;
}
