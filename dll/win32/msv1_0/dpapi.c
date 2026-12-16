/*
 * PROJECT:     Authentication Package DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The keys of the data protection API (CryptProtectData): ReactOS private messages, see dpapiros.h
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Every user has master keys (random, 256 bits). A blob of CryptProtectData is encrypted with a key derived from the
 * user's current master key; the blob names the key by its id. The master keys never leave the LSA.
 *
 * Where they are kept: in one LSA secret per user, L$NitroDpapi_<SID> (the LSA stores the values of its secrets
 * encrypted with its own key, in a file only SYSTEM can read). Inside that value, each master key is wrapped by one
 * or more protectors:
 *
 *  - PASSWORD: the master key encrypted (AES-256-GCM) with a key derived from the user's password (PBKDF2-HMAC-SHA256,
 *    a random salt and the user's SID). The password is never stored, nor anything derived from it but this.
 *  - MACHINE: the master key itself; only the LSA's own key protects it. Accounts without a password (the service
 *    accounts, an account whose password is blank) and keys made before the user's first logon with a password
 *    have it.
 *
 * At a logon with a password the package unwraps the user's keys and keeps them in memory (encrypted with
 * RtlEncryptMemory) while a logon session of the user that unwrapped them is alive. Such a logon also tidies the
 * record: the current key ends with the one PASSWORD protector of that password (a MACHINE protector or the
 * protector of the password before a change is dropped). When the password opens an older key but not the current
 * one (a password that key knows was set again), that key becomes the current one. When it opens no key (an
 * administrator set a new password: the old one is not known), the user gets a new current key; the old keys stay in
 * the record, unreadable until a logon with a password that opens them, as on Windows, where an administrative
 * password reset makes the user's protected data unreadable. No key is ever dropped (see DPAPI_MAX_KEYS).
 *
 * A change of the password with the old one (MsV1_0ChangePassword: the change dialog, NetUserChangePassword) adds
 * the protector of the new password before the account changes, and removes it again if the change fails; the
 * protector of the old password stays until the first logon with the new one, so a crash in between loses nothing.
 *
 * The keys of the computer (CRYPTPROTECT_LOCAL_MACHINE) are kept the same way in L$NitroDpapi_Machine, MACHINE only.
 */

#include "precomp.h"
#include <dpapiros.h>
#include <symcrypt.h>

WINE_DEFAULT_DEBUG_CHANNEL(msv1_0);

SYMCRYPT_ENVIRONMENT_DEFS(WindowsUsermodeWin8_1nLater);

#define DPAPI_KEY_SIZE          32
#define DPAPI_KEY_ID_SIZE       16
#define DPAPI_SALT_SIZE         16
#define DPAPI_NONCE_SIZE        12
#define DPAPI_TAG_SIZE          16
#define DPAPI_ITERATIONS        20000
/*
 * Master keys of one user kept in the record (the current one first). A key is never dropped: any key may still open
 * blobs of the user. A user gets a new key only when a logon's password opens none of the user's keys (an administrator
 * set a password the keys do not know); a password that opens an older key makes that key current again. So the record
 * grows by at most one key (108 bytes with its one protector, 360 at most) per such password, and its largest size,
 * DPAPI_RECORD_MAX_LENGTH, stays far below the 65535 bytes the LSA returns of a secret. When the record is full, a
 * logon whose password opens no key gets no new key (no key is dropped to make room): the logon itself succeeds, the
 * data protection of the user fails with NTE_BAD_KEY_STATE until a password that opens a key is set again.
 */
#define DPAPI_MAX_KEYS          64
#define DPAPI_MAX_PROTECTORS    4       /* protectors of one master key */

#define DPAPI_PROTECTOR_MACHINE     1
#define DPAPI_PROTECTOR_PASSWORD    2

#define DPAPI_RECORD_MAGIC      0x4b4d444e  /* "NDMK" */
#define DPAPI_RECORD_VERSION    1
#define DPAPI_BLOB_MAGIC        0x4250444e  /* "NDPB" */
#define DPAPI_BLOB_VERSION      1
#define DPAPI_BLOB_MACHINE      0x0001

#define DPAPI_SECRET_PREFIX     L"L$NitroDpapi_"
#define DPAPI_MACHINE_NAME      L"Machine"

#include <pshpack1.h>
typedef struct _DPAPI_PROTECTOR
{
    ULONG Type;
    UCHAR Salt[DPAPI_SALT_SIZE];        /* PASSWORD */
    ULONG Iterations;                   /* PASSWORD */
    UCHAR Nonce[DPAPI_NONCE_SIZE];      /* PASSWORD */
    UCHAR Key[DPAPI_KEY_SIZE];          /* PASSWORD: the wrapped master key; MACHINE: the master key */
    UCHAR Tag[DPAPI_TAG_SIZE];          /* PASSWORD */
} DPAPI_PROTECTOR, *PDPAPI_PROTECTOR;

typedef struct _DPAPI_RECORD_HEADER
{
    ULONG Magic;
    USHORT Version;
    USHORT KeyCount;
} DPAPI_RECORD_HEADER;

typedef struct _DPAPI_RECORD_KEY
{
    UCHAR KeyId[DPAPI_KEY_ID_SIZE];
    ULONG Reserved;
    ULONG ProtectorCount;
} DPAPI_RECORD_KEY;

typedef struct _DPAPI_BLOB_HEADER
{
    ULONG Magic;
    USHORT Version;
    USHORT Flags;
    UCHAR KeyId[DPAPI_KEY_ID_SIZE];
    ULONG SidLength;                    /* 0 for a blob of the computer */
    /* SID, then DPAPI_BLOB_TAIL */
} DPAPI_BLOB_HEADER;

typedef struct _DPAPI_BLOB_TAIL
{
    UCHAR Nonce[DPAPI_NONCE_SIZE];
    ULONG CipherLength;
    /* ciphertext, then the tag */
} DPAPI_BLOB_TAIL;
#include <poppack.h>

C_ASSERT(sizeof(DPAPI_PROTECTOR) == 84);
C_ASSERT(sizeof(DPAPI_BLOB_HEADER) == 28);
C_ASSERT(sizeof(DPAPI_BLOB_TAIL) == 16);

/* The largest record: every key with every protector. LsarQuerySecret returns the length of a value as 16 bits */
#define DPAPI_RECORD_MAX_LENGTH (sizeof(DPAPI_RECORD_HEADER) + \
                                 DPAPI_MAX_KEYS * (sizeof(DPAPI_RECORD_KEY) + DPAPI_MAX_PROTECTORS * sizeof(DPAPI_PROTECTOR)))
C_ASSERT(DPAPI_RECORD_MAX_LENGTH <= 0xFFFF);

/* The record of one user (or of the computer) in memory */
typedef struct _DPAPI_KEY_ENTRY
{
    UCHAR KeyId[DPAPI_KEY_ID_SIZE];
    ULONG ProtectorCount;
    DPAPI_PROTECTOR Protectors[DPAPI_MAX_PROTECTORS];
} DPAPI_KEY_ENTRY, *PDPAPI_KEY_ENTRY;

typedef struct _DPAPI_RECORD
{
    ULONG KeyCount;
    DPAPI_KEY_ENTRY Keys[DPAPI_MAX_KEYS];   /* Keys[0] is the current key */
} DPAPI_RECORD, *PDPAPI_RECORD;

/* The keys a logon with the password opened, for as long as a logon session of the user that opened them lives */
typedef struct _DPAPI_USER
{
    LIST_ENTRY Entry;
    PSID Sid;
    ULONG Sessions;
    ULONG KeyCount;
    UCHAR KeyIds[DPAPI_MAX_KEYS][DPAPI_KEY_ID_SIZE];
    UCHAR Hidden[DPAPI_MAX_KEYS][DPAPI_KEY_SIZE];   /* RtlEncryptMemory (same process); KeyIds[0]: the current key */
} DPAPI_USER, *PDPAPI_USER;

typedef struct _DPAPI_SESSION
{
    LIST_ENTRY Entry;
    LUID LogonId;
    PDPAPI_USER User;
} DPAPI_SESSION, *PDPAPI_SESSION;

/* A change of the password in progress (MsvpDpapiChangeBegin to MsvpDpapiChangeEnd) */
typedef struct _DPAPI_CHANGE
{
    LIST_ENTRY Entry;                   /* in DpapiChanges while the change is in progress */
    PSID Sid;
    ULONG AddedType;                    /* the protector added to the current key before the change (0: none) */
    UCHAR AddedSalt[DPAPI_SALT_SIZE];   /* PASSWORD: its salt */
    UCHAR KeyId[DPAPI_KEY_ID_SIZE];     /* the current key when the change began */
    BOOLEAN AddAfter;                   /* the old password does not open the current key: add after the change */
    PCUNICODE_STRING NewPassword;
} DPAPI_CHANGE, *PDPAPI_CHANGE;

static RTL_CRITICAL_SECTION DpapiLock;
static LIST_ENTRY DpapiUsers;
static LIST_ENTRY DpapiSessions;
static LIST_ENTRY DpapiChanges;
static BOOLEAN DpapiInitialized = FALSE;


/* SymCrypt callbacks (only the symmetric functions are used here) **********/

void * SYMCRYPT_CALL SymCryptCallbackAlloc(SIZE_T Size)
{
    PUCHAR Block, Aligned;

    Block = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size + SYMCRYPT_ASYM_ALIGN_VALUE + sizeof(PVOID));
    if (Block == NULL)
        return NULL;
    Aligned = (PUCHAR)(((ULONG_PTR)Block + sizeof(PVOID) + SYMCRYPT_ASYM_ALIGN_VALUE - 1) &
                       ~(ULONG_PTR)(SYMCRYPT_ASYM_ALIGN_VALUE - 1));
    ((PVOID *)Aligned)[-1] = Block;
    return Aligned;
}

void SYMCRYPT_CALL SymCryptCallbackFree(void *Block)
{
    if (Block != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, ((PVOID *)Block)[-1]);
}

SYMCRYPT_ERROR SYMCRYPT_CALL SymCryptCallbackRandom(BYTE *Buffer, SIZE_T Size)
{
    return SystemFunction036(Buffer, (ULONG)Size) ? SYMCRYPT_NO_ERROR : SYMCRYPT_EXTERNAL_FAILURE;
}


/* Helpers ********************************************************************/

static
BOOLEAN
DpapiRandom(
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size)
{
    return SystemFunction036(Buffer, Size) ? TRUE : FALSE;
}

static
PVOID
DpapiAlloc(
    _In_ SIZE_T Size)
{
    return RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Size ? Size : 1);
}

static
VOID
DpapiFree(
    _In_opt_ PVOID Block,
    _In_ SIZE_T Size)
{
    if (Block != NULL)
    {
        RtlSecureZeroMemory(Block, Size);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Block);
    }
}

static
PSID
DpapiCopySid(
    _In_ PSID Sid)
{
    ULONG Length = RtlLengthSid(Sid);
    PSID Copy = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);

    if (Copy != NULL)
        RtlCopySid(Length, Copy, Sid);
    return Copy;
}

/* The key that wraps a master key for a password: PBKDF2-HMAC-SHA256(password, salt || SID) */
static
BOOLEAN
DpapiPasswordKey(
    _In_ PCUNICODE_STRING Password,
    _In_ PSID Sid,
    _In_reads_(DPAPI_SALT_SIZE) const UCHAR *Salt,
    _In_ ULONG Iterations,
    _Out_writes_(DPAPI_KEY_SIZE) PUCHAR Key)
{
    UCHAR SaltAndSid[DPAPI_SALT_SIZE + SECURITY_MAX_SID_SIZE];
    ULONG SidLength = RtlLengthSid(Sid);
    SYMCRYPT_ERROR Error;

    if (SidLength > SECURITY_MAX_SID_SIZE || Iterations == 0)
        return FALSE;
    RtlCopyMemory(SaltAndSid, Salt, DPAPI_SALT_SIZE);
    RtlCopyMemory(SaltAndSid + DPAPI_SALT_SIZE, Sid, SidLength);

    Error = SymCryptPbkdf2(SymCryptHmacSha256Algorithm,
                           (PCBYTE)Password->Buffer, Password->Length,
                           SaltAndSid, DPAPI_SALT_SIZE + SidLength,
                           Iterations,
                           Key, DPAPI_KEY_SIZE);
    return (Error == SYMCRYPT_NO_ERROR) ? TRUE : FALSE;
}

/* The associated data of a PASSWORD protector: a label, the SID and the key id */
static
ULONG
DpapiProtectorAad(
    _In_ PSID Sid,
    _In_reads_(DPAPI_KEY_ID_SIZE) const UCHAR *KeyId,
    _Out_writes_(8 + SECURITY_MAX_SID_SIZE + DPAPI_KEY_ID_SIZE) PUCHAR Aad)
{
    ULONG SidLength = RtlLengthSid(Sid);

    RtlCopyMemory(Aad, "NDMKPW01", 8);
    RtlCopyMemory(Aad + 8, Sid, SidLength);
    RtlCopyMemory(Aad + 8 + SidLength, KeyId, DPAPI_KEY_ID_SIZE);
    return 8 + SidLength + DPAPI_KEY_ID_SIZE;
}

/* A PASSWORD protector of a master key */
static
BOOLEAN
DpapiWrapPassword(
    _In_ PCUNICODE_STRING Password,
    _In_ PSID Sid,
    _In_reads_(DPAPI_KEY_ID_SIZE) const UCHAR *KeyId,
    _In_reads_(DPAPI_KEY_SIZE) const UCHAR *MasterKey,
    _Out_ PDPAPI_PROTECTOR Protector)
{
    SYMCRYPT_GCM_EXPANDED_KEY Expanded;
    UCHAR Key[DPAPI_KEY_SIZE];
    UCHAR Aad[8 + SECURITY_MAX_SID_SIZE + DPAPI_KEY_ID_SIZE];
    ULONG AadLength;
    BOOLEAN Ok = FALSE;

    RtlZeroMemory(Protector, sizeof(*Protector));
    RtlZeroMemory(&Expanded, sizeof(Expanded));
    Protector->Type = DPAPI_PROTECTOR_PASSWORD;
    Protector->Iterations = DPAPI_ITERATIONS;
    if (!DpapiRandom(Protector->Salt, DPAPI_SALT_SIZE) || !DpapiRandom(Protector->Nonce, DPAPI_NONCE_SIZE))
        return FALSE;

    if (DpapiPasswordKey(Password, Sid, Protector->Salt, Protector->Iterations, Key) &&
        SymCryptGcmExpandKey(&Expanded, SymCryptAesBlockCipher, Key, sizeof(Key)) == SYMCRYPT_NO_ERROR)
    {
        AadLength = DpapiProtectorAad(Sid, KeyId, Aad);
        SymCryptGcmEncrypt(&Expanded, Protector->Nonce, DPAPI_NONCE_SIZE, Aad, AadLength,
                           MasterKey, Protector->Key, DPAPI_KEY_SIZE, Protector->Tag, DPAPI_TAG_SIZE);
        Ok = TRUE;
    }

    SymCryptWipeKnownSize(Key, sizeof(Key));
    SymCryptWipe(&Expanded, sizeof(Expanded));
    return Ok;
}

/* A MACHINE protector of a master key */
static
VOID
DpapiWrapMachine(
    _In_reads_(DPAPI_KEY_SIZE) const UCHAR *MasterKey,
    _Out_ PDPAPI_PROTECTOR Protector)
{
    RtlZeroMemory(Protector, sizeof(*Protector));
    Protector->Type = DPAPI_PROTECTOR_MACHINE;
    RtlCopyMemory(Protector->Key, MasterKey, DPAPI_KEY_SIZE);
}

/* Opens a protector: a MACHINE one always, a PASSWORD one with its password */
static
BOOLEAN
DpapiUnwrap(
    _In_ const DPAPI_PROTECTOR *Protector,
    _In_opt_ PCUNICODE_STRING Password,
    _In_ PSID Sid,
    _In_reads_(DPAPI_KEY_ID_SIZE) const UCHAR *KeyId,
    _Out_writes_(DPAPI_KEY_SIZE) PUCHAR MasterKey)
{
    SYMCRYPT_GCM_EXPANDED_KEY Expanded;
    UCHAR Key[DPAPI_KEY_SIZE];
    UCHAR Aad[8 + SECURITY_MAX_SID_SIZE + DPAPI_KEY_ID_SIZE];
    ULONG AadLength;
    BOOLEAN Ok = FALSE;

    if (Protector->Type == DPAPI_PROTECTOR_MACHINE)
    {
        RtlCopyMemory(MasterKey, Protector->Key, DPAPI_KEY_SIZE);
        return TRUE;
    }
    if (Protector->Type != DPAPI_PROTECTOR_PASSWORD || Password == NULL || Password->Length == 0 ||
        Protector->Iterations == 0 || Protector->Iterations > 10000000)
    {
        return FALSE;
    }

    RtlZeroMemory(&Expanded, sizeof(Expanded));
    if (DpapiPasswordKey(Password, Sid, Protector->Salt, Protector->Iterations, Key) &&
        SymCryptGcmExpandKey(&Expanded, SymCryptAesBlockCipher, Key, sizeof(Key)) == SYMCRYPT_NO_ERROR)
    {
        AadLength = DpapiProtectorAad(Sid, KeyId, Aad);
        Ok = (SymCryptGcmDecrypt(&Expanded, Protector->Nonce, DPAPI_NONCE_SIZE, Aad, AadLength,
                                 Protector->Key, MasterKey, DPAPI_KEY_SIZE,
                                 Protector->Tag, DPAPI_TAG_SIZE) == SYMCRYPT_NO_ERROR) ? TRUE : FALSE;
    }

    SymCryptWipeKnownSize(Key, sizeof(Key));
    SymCryptWipe(&Expanded, sizeof(Expanded));
    if (!Ok)
        RtlSecureZeroMemory(MasterKey, DPAPI_KEY_SIZE);
    return Ok;
}

/*
 * Puts a protector in front of the protectors of a key. When the key has no room, the oldest protector goes, but
 * never the one at index Keep: the protector that opened the key for the caller (a protector of the password the
 * account has now), so the key always keeps one the account's password opens.
 */
static
VOID
DpapiPushProtector(
    _Inout_ PDPAPI_KEY_ENTRY Key,
    _In_ const DPAPI_PROTECTOR *Protector,
    _In_ ULONG Keep)
{
    ULONG Drop;

    if (Key->ProtectorCount == DPAPI_MAX_PROTECTORS)
    {
        Drop = Key->ProtectorCount - 1;
        if (Drop == Keep)
            Drop--;
        RtlMoveMemory(&Key->Protectors[Drop], &Key->Protectors[Drop + 1],
                      (Key->ProtectorCount - Drop - 1) * sizeof(DPAPI_PROTECTOR));
        Key->ProtectorCount--;
        RtlSecureZeroMemory(&Key->Protectors[Key->ProtectorCount], sizeof(DPAPI_PROTECTOR));
    }
    RtlMoveMemory(&Key->Protectors[1], &Key->Protectors[0], Key->ProtectorCount * sizeof(DPAPI_PROTECTOR));
    Key->Protectors[0] = *Protector;
    Key->ProtectorCount++;
}


/* The record in the LSA ********************************************************/

/* LSA secret functions of lsasrv (in process; the values are stored encrypted by the LSA) */
typedef struct _DPAPI_CIPHER_VALUE
{
    ULONG Length;
    ULONG MaximumLength;
    PUCHAR Buffer;
} DPAPI_CIPHER_VALUE, *PDPAPI_CIPHER_VALUE;

NTSTATUS WINAPI LsarCreateSecret(LSAPR_HANDLE, PRPC_UNICODE_STRING, ACCESS_MASK, LSAPR_HANDLE *);
NTSTATUS WINAPI LsarOpenSecret(LSAPR_HANDLE, PRPC_UNICODE_STRING, ACCESS_MASK, LSAPR_HANDLE *);
NTSTATUS WINAPI LsarSetSecret(LSAPR_HANDLE, PDPAPI_CIPHER_VALUE, PDPAPI_CIPHER_VALUE);
NTSTATUS WINAPI LsarQuerySecret(LSAPR_HANDLE, PDPAPI_CIPHER_VALUE *, PLARGE_INTEGER, PDPAPI_CIPHER_VALUE *,
                                PLARGE_INTEGER);
VOID NTAPI LsaIFree_LSAPR_CR_CIPHER_VALUE(PDPAPI_CIPHER_VALUE);

/* "L$NitroDpapi_<SID>" or "L$NitroDpapi_Machine" (SID NULL) */
static
NTSTATUS
DpapiSecretName(
    _In_opt_ PSID Sid,
    _Out_ PUNICODE_STRING Name)
{
    UNICODE_STRING SidString = {0, 0, NULL};
    UNICODE_STRING Prefix = RTL_CONSTANT_STRING(DPAPI_SECRET_PREFIX);
    UNICODE_STRING Machine = RTL_CONSTANT_STRING(DPAPI_MACHINE_NAME);
    PCUNICODE_STRING Tail;
    NTSTATUS Status;

    if (Sid != NULL)
    {
        Status = RtlConvertSidToUnicodeString(&SidString, Sid, TRUE);
        if (!NT_SUCCESS(Status))
            return Status;
        Tail = &SidString;
    }
    else
    {
        Tail = &Machine;
    }

    Name->Length = 0;
    Name->MaximumLength = Prefix.Length + Tail->Length + sizeof(WCHAR);
    Name->Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, Name->MaximumLength);
    if (Name->Buffer == NULL)
    {
        RtlFreeUnicodeString(&SidString);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlAppendUnicodeStringToString(Name, &Prefix);
    RtlAppendUnicodeStringToString(Name, Tail);
    Name->Buffer[Name->Length / sizeof(WCHAR)] = UNICODE_NULL;
    RtlFreeUnicodeString(&SidString);
    return STATUS_SUCCESS;
}

/* A new key must survive a power cut before anything is protected with it */
static
VOID
DpapiFlushSecurityHive(VOID)
{
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SECURITY");
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE KeyHandle;

    InitializeObjectAttributes(&ObjectAttributes, &KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (NT_SUCCESS(NtOpenKey(&KeyHandle, KEY_READ, &ObjectAttributes)))
    {
        NtFlushKey(KeyHandle);
        NtClose(KeyHandle);
    }
}

/* Parses a stored record; FALSE for anything that is not a well-formed record */
static
BOOLEAN
DpapiParseRecord(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _Out_ PDPAPI_RECORD Record)
{
    const DPAPI_RECORD_HEADER *Header = (const DPAPI_RECORD_HEADER *)Data;
    const DPAPI_RECORD_KEY *Key;
    ULONG Offset, i;

    RtlZeroMemory(Record, sizeof(*Record));
    if (Length < sizeof(*Header) || Header->Magic != DPAPI_RECORD_MAGIC || Header->Version != DPAPI_RECORD_VERSION ||
        Header->KeyCount == 0 || Header->KeyCount > DPAPI_MAX_KEYS)
    {
        return FALSE;
    }

    Offset = sizeof(*Header);
    for (i = 0; i < Header->KeyCount; i++)
    {
        if (Length - Offset < sizeof(*Key))
            return FALSE;
        Key = (const DPAPI_RECORD_KEY *)(Data + Offset);
        Offset += sizeof(*Key);
        if (Key->ProtectorCount == 0 || Key->ProtectorCount > DPAPI_MAX_PROTECTORS ||
            (Length - Offset) / sizeof(DPAPI_PROTECTOR) < Key->ProtectorCount)
        {
            return FALSE;
        }
        RtlCopyMemory(Record->Keys[i].KeyId, Key->KeyId, DPAPI_KEY_ID_SIZE);
        Record->Keys[i].ProtectorCount = Key->ProtectorCount;
        RtlCopyMemory(Record->Keys[i].Protectors, Data + Offset, Key->ProtectorCount * sizeof(DPAPI_PROTECTOR));
        Offset += Key->ProtectorCount * sizeof(DPAPI_PROTECTOR);
    }
    Record->KeyCount = Header->KeyCount;
    return (Offset == Length) ? TRUE : FALSE;
}

/* Reads the record of a user (SID) or of the computer (NULL). STATUS_OBJECT_NAME_NOT_FOUND: there is none */
static
NTSTATUS
DpapiReadRecord(
    _In_opt_ PSID Sid,
    _Out_ PDPAPI_RECORD Record)
{
    LSAPR_HANDLE Policy = NULL, Secret = NULL;
    PDPAPI_CIPHER_VALUE Value = NULL;
    UNICODE_STRING Name;
    NTSTATUS Status;

    RtlZeroMemory(Record, sizeof(*Record));
    Status = DpapiSecretName(Sid, &Name);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = LsaIOpenPolicyTrusted(&Policy);
    if (NT_SUCCESS(Status))
        Status = LsarOpenSecret(Policy, (PRPC_UNICODE_STRING)&Name, SECRET_QUERY_VALUE, &Secret);
    if (NT_SUCCESS(Status))
        Status = LsarQuerySecret(Secret, &Value, NULL, NULL, NULL);
    if (NT_SUCCESS(Status))
    {
        if (Value == NULL || Value->Buffer == NULL ||
            !DpapiParseRecord(Value->Buffer, Value->MaximumLength, Record))
        {
            ERR("The data protection record %wZ is damaged\n", &Name);
            Status = STATUS_INTERNAL_DB_CORRUPTION;
        }
    }

    if (Value != NULL)
    {
        if (Value->Buffer != NULL)
            DpapiFree(Value->Buffer, Value->MaximumLength);
        Value->Buffer = NULL;
        LsaIFree_LSAPR_CR_CIPHER_VALUE(Value);
    }
    if (Secret != NULL)
        LsarClose(&Secret);
    if (Policy != NULL)
        LsarClose(&Policy);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Name.Buffer);
    if (!NT_SUCCESS(Status))
        RtlSecureZeroMemory(Record, sizeof(*Record));
    return Status;
}

/* Stores the record of a user (SID) or of the computer (NULL), and flushes it to disk */
static
NTSTATUS
DpapiWriteRecord(
    _In_opt_ PSID Sid,
    _In_ const DPAPI_RECORD *Record)
{
    LSAPR_HANDLE Policy = NULL, Secret = NULL;
    DPAPI_CIPHER_VALUE Value;
    DPAPI_RECORD_HEADER *Header;
    DPAPI_RECORD_KEY *Key;
    UNICODE_STRING Name;
    PUCHAR Data;
    ULONG Length, Offset, i;
    NTSTATUS Status;

    if (Record->KeyCount == 0 || Record->KeyCount > DPAPI_MAX_KEYS)
        return STATUS_INTERNAL_ERROR;

    Length = sizeof(*Header);
    for (i = 0; i < Record->KeyCount; i++)
        Length += sizeof(*Key) + Record->Keys[i].ProtectorCount * sizeof(DPAPI_PROTECTOR);

    Data = DpapiAlloc(Length);
    if (Data == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Header = (DPAPI_RECORD_HEADER *)Data;
    Header->Magic = DPAPI_RECORD_MAGIC;
    Header->Version = DPAPI_RECORD_VERSION;
    Header->KeyCount = (USHORT)Record->KeyCount;
    Offset = sizeof(*Header);
    for (i = 0; i < Record->KeyCount; i++)
    {
        Key = (DPAPI_RECORD_KEY *)(Data + Offset);
        RtlCopyMemory(Key->KeyId, Record->Keys[i].KeyId, DPAPI_KEY_ID_SIZE);
        Key->ProtectorCount = Record->Keys[i].ProtectorCount;
        Offset += sizeof(*Key);
        RtlCopyMemory(Data + Offset, Record->Keys[i].Protectors,
                      Record->Keys[i].ProtectorCount * sizeof(DPAPI_PROTECTOR));
        Offset += Record->Keys[i].ProtectorCount * sizeof(DPAPI_PROTECTOR);
    }

    Status = DpapiSecretName(Sid, &Name);
    if (!NT_SUCCESS(Status))
    {
        DpapiFree(Data, Length);
        return Status;
    }

    Status = LsaIOpenPolicyTrusted(&Policy);
    if (NT_SUCCESS(Status))
    {
        Status = LsarOpenSecret(Policy, (PRPC_UNICODE_STRING)&Name, SECRET_SET_VALUE | SECRET_QUERY_VALUE, &Secret);
        if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
            Status = LsarCreateSecret(Policy, (PRPC_UNICODE_STRING)&Name, SECRET_SET_VALUE | SECRET_QUERY_VALUE,
                                      &Secret);
    }
    if (NT_SUCCESS(Status))
    {
        /* LsarSetSecret wipes the value it was given */
        Value.Length = Length;
        Value.MaximumLength = Length;
        Value.Buffer = Data;
        Status = LsarSetSecret(Secret, &Value, NULL);
    }
    if (NT_SUCCESS(Status))
        DpapiFlushSecurityHive();
    else
        ERR("The data protection record %wZ cannot be stored (Status 0x%08lx)\n", &Name, Status);

    if (Secret != NULL)
        LsarClose(&Secret);
    if (Policy != NULL)
        LsarClose(&Policy);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Name.Buffer);
    DpapiFree(Data, Length);
    return Status;
}

/* A new master key with one protector (a PASSWORD one with a password, else a MACHINE one), put in front. FALSE also
 * when the record is full: no key is ever dropped to make room (every key may still open blobs) */
static
BOOLEAN
DpapiNewCurrentKey(
    _Inout_ PDPAPI_RECORD Record,
    _In_opt_ PCUNICODE_STRING Password,
    _In_opt_ PSID Sid,
    _Out_writes_(DPAPI_KEY_SIZE) PUCHAR MasterKey)
{
    DPAPI_KEY_ENTRY Entry;

    RtlSecureZeroMemory(MasterKey, DPAPI_KEY_SIZE);
    if (Record->KeyCount >= DPAPI_MAX_KEYS)
        return FALSE;

    RtlZeroMemory(&Entry, sizeof(Entry));
    if (!DpapiRandom(Entry.KeyId, DPAPI_KEY_ID_SIZE) || !DpapiRandom(MasterKey, DPAPI_KEY_SIZE))
        return FALSE;

    if (Password != NULL)
    {
        if (!DpapiWrapPassword(Password, Sid, Entry.KeyId, MasterKey, &Entry.Protectors[0]))
        {
            RtlSecureZeroMemory(&Entry, sizeof(Entry));
            RtlSecureZeroMemory(MasterKey, DPAPI_KEY_SIZE);
            return FALSE;
        }
    }
    else
    {
        DpapiWrapMachine(MasterKey, &Entry.Protectors[0]);
    }
    Entry.ProtectorCount = 1;

    RtlMoveMemory(&Record->Keys[1], &Record->Keys[0], Record->KeyCount * sizeof(DPAPI_KEY_ENTRY));
    Record->Keys[0] = Entry;
    Record->KeyCount++;
    RtlSecureZeroMemory(&Entry, sizeof(Entry));
    return TRUE;
}


/* Cache of the keys of logged on users (call with DpapiLock held) ******************/

static
PDPAPI_USER
DpapiFindUser(
    _In_ PSID Sid)
{
    PLIST_ENTRY Entry;

    for (Entry = DpapiUsers.Flink; Entry != &DpapiUsers; Entry = Entry->Flink)
    {
        PDPAPI_USER User = CONTAINING_RECORD(Entry, DPAPI_USER, Entry);
        if (RtlEqualSid(User->Sid, Sid))
            return User;
    }
    return NULL;
}

static
VOID
DpapiFreeUser(
    _In_ PDPAPI_USER User)
{
    RemoveEntryList(&User->Entry);
    RtlFreeHeap(RtlGetProcessHeap(), 0, User->Sid);
    DpapiFree(User, sizeof(*User));
}

/* Is a change of the user's password in progress (between MsvpDpapiChangeBegin and MsvpDpapiChangeEnd)? */
static
BOOLEAN
DpapiChangePending(
    _In_ PSID Sid)
{
    PLIST_ENTRY Entry;

    for (Entry = DpapiChanges.Flink; Entry != &DpapiChanges; Entry = Entry->Flink)
    {
        PDPAPI_CHANGE Change = CONTAINING_RECORD(Entry, DPAPI_CHANGE, Entry);
        if (RtlEqualSid(Change->Sid, Sid))
            return TRUE;
    }
    return FALSE;
}

/* The key with this id among the cached keys of the user (KeyId NULL: the current key) */
static
BOOLEAN
DpapiCachedKey(
    _In_ PDPAPI_USER User,
    _In_opt_ const UCHAR *KeyId,
    _Out_writes_(DPAPI_KEY_ID_SIZE) PUCHAR FoundId,
    _Out_writes_(DPAPI_KEY_SIZE) PUCHAR MasterKey)
{
    ULONG i;

    for (i = 0; i < User->KeyCount; i++)
    {
        if (KeyId != NULL && RtlCompareMemory(User->KeyIds[i], KeyId, DPAPI_KEY_ID_SIZE) != DPAPI_KEY_ID_SIZE)
            continue;
        RtlCopyMemory(MasterKey, User->Hidden[i], DPAPI_KEY_SIZE);
        if (!NT_SUCCESS(SystemFunction041(MasterKey, DPAPI_KEY_SIZE, 0)))
        {
            RtlSecureZeroMemory(MasterKey, DPAPI_KEY_SIZE);
            return FALSE;
        }
        RtlCopyMemory(FoundId, User->KeyIds[i], DPAPI_KEY_ID_SIZE);
        return TRUE;
    }
    return FALSE;
}


/* Logon, logoff and password change ***********************************************/

VOID
MsvpDpapiInit(VOID)
{
    if (DpapiInitialized)
        return;
    RtlInitializeCriticalSection(&DpapiLock);
    InitializeListHead(&DpapiUsers);
    InitializeListHead(&DpapiSessions);
    InitializeListHead(&DpapiChanges);
    SymCryptInit();
    DpapiInitialized = TRUE;
}

/*
 * A logon with a password (not blank): open the keys of the user, keep them for the logon session, tidy the record.
 * Failures are logged and leave the logon alone: the user's data protection is then not available in this session.
 */
VOID
MsvpDpapiLogon(
    _In_ PLUID LogonId,
    _In_ PSID UserSid,
    _In_ PCUNICODE_STRING Password)
{
    PDPAPI_RECORD Record;
    PDPAPI_USER User = NULL;
    PDPAPI_SESSION Session;
    UCHAR (*MasterKeys)[DPAPI_KEY_SIZE];
    PDPAPI_USER Cache = NULL;
    BOOLEAN Opened[DPAPI_MAX_KEYS];
    UCHAR OpenedByKey[DPAPI_MAX_KEYS];
    ULONG OpenedBy = 0;
    DPAPI_PROTECTOR Protector;
    BOOLEAN Write = FALSE, Tidy, Ok = TRUE;
    ULONG i, j, Count = 0;
    NTSTATUS Status;

    if (!DpapiInitialized || Password == NULL || Password->Length == 0 || !RtlValidSid(UserSid))
        return;

    Record = DpapiAlloc(sizeof(*Record));
    Session = DpapiAlloc(sizeof(*Session));
    MasterKeys = DpapiAlloc(DPAPI_MAX_KEYS * DPAPI_KEY_SIZE);
    Cache = DpapiAlloc(sizeof(*Cache));
    if (Record == NULL || Session == NULL || MasterKeys == NULL || Cache == NULL)
    {
        DpapiFree(Record, Record ? sizeof(*Record) : 0);
        DpapiFree(Session, Session ? sizeof(*Session) : 0);
        DpapiFree(MasterKeys, MasterKeys ? DPAPI_MAX_KEYS * DPAPI_KEY_SIZE : 0);
        DpapiFree(Cache, Cache ? sizeof(*Cache) : 0);
        return;
    }
    RtlZeroMemory(Opened, sizeof(Opened));
    RtlZeroMemory(OpenedByKey, sizeof(OpenedByKey));

    RtlEnterCriticalSection(&DpapiLock);

    Status = DpapiReadRecord(UserSid, Record);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        Record->KeyCount = 0;
    }
    else if (!NT_SUCCESS(Status))
    {
        /* A damaged record is never replaced: the keys in it could still be recovered */
        Ok = FALSE;
        goto done;
    }

    /* Which keys does this password (or a MACHINE protector) open? */
    for (i = 0; i < Record->KeyCount; i++)
    {
        for (j = 0; j < Record->Keys[i].ProtectorCount; j++)
        {
            if (DpapiUnwrap(&Record->Keys[i].Protectors[j], Password, UserSid, Record->Keys[i].KeyId, MasterKeys[i]))
            {
                Opened[i] = TRUE;
                OpenedByKey[i] = (UCHAR)j;
                if (i == 0)
                    OpenedBy = j;
                break;
            }
        }
    }

    /* The current key does not open with this password, an older one does (a password that key knows was set again):
       that key is current again; no new key is needed. Only a key this password opens (not one with a MACHINE
       protector, whose value the LSA's administrators could read). Not while a change of the password is in
       progress: the change works on the current key */
    if (Record->KeyCount > 1 && !Opened[0] && !DpapiChangePending(UserSid))
    {
        for (i = 1; i < Record->KeyCount; i++)
        {
            if (Opened[i] && Record->Keys[i].Protectors[OpenedByKey[i]].Type == DPAPI_PROTECTOR_PASSWORD)
                break;
        }
        if (i < Record->KeyCount)
        {
            DPAPI_KEY_ENTRY *Promoted = DpapiAlloc(sizeof(*Promoted));
            UCHAR PromotedKey[DPAPI_KEY_SIZE];

            if (Promoted == NULL)
            {
                Ok = FALSE;
                goto done;
            }
            *Promoted = Record->Keys[i];
            RtlCopyMemory(PromotedKey, MasterKeys[i], DPAPI_KEY_SIZE);
            OpenedBy = OpenedByKey[i];
            RtlMoveMemory(&Record->Keys[1], &Record->Keys[0], i * sizeof(DPAPI_KEY_ENTRY));
            RtlMoveMemory(MasterKeys[1], MasterKeys[0], i * DPAPI_KEY_SIZE);
            RtlMoveMemory(&Opened[1], &Opened[0], i * sizeof(BOOLEAN));
            Record->Keys[0] = *Promoted;
            RtlCopyMemory(MasterKeys[0], PromotedKey, DPAPI_KEY_SIZE);
            Opened[0] = TRUE;
            Write = TRUE;
            RtlSecureZeroMemory(PromotedKey, sizeof(PromotedKey));
            DpapiFree(Promoted, sizeof(*Promoted));
        }
    }

    if (Record->KeyCount == 0 || !Opened[0])
    {
        /* No key yet, or no key opens with this password (a password set by an administrator): a new current key;
           the old keys stay. A full record gets none: no key is dropped for it */
        if (Record->KeyCount >= DPAPI_MAX_KEYS)
        {
            ERR("A user's data protection record is full (%lu keys) and no key opens with the password: "
                "no new key, the user's data protection is not available in this logon\n", Record->KeyCount);
            Ok = FALSE;
            goto done;
        }
        if (Record->KeyCount > 0)
            WARN("A user's data protection key does not open with the password: a new key is made\n");
        RtlMoveMemory(&Opened[1], &Opened[0], Record->KeyCount * sizeof(BOOLEAN));
        RtlMoveMemory(MasterKeys[1], MasterKeys[0], Record->KeyCount * DPAPI_KEY_SIZE);
        if (!DpapiNewCurrentKey(Record, Password, UserSid, MasterKeys[0]))
        {
            Ok = FALSE;
            goto done;
        }
        Opened[0] = TRUE;
        Write = TRUE;
    }
    else if ((Record->Keys[0].ProtectorCount != 1 || OpenedBy != 0 ||
              Record->Keys[0].Protectors[0].Type != DPAPI_PROTECTOR_PASSWORD) &&
             !DpapiChangePending(UserSid))
    {
        /* The current key keeps only the protector of this password: a MACHINE protector (a key made before the first
           logon with a password) and the protector of the password before a change go. Not while a change of the
           password is in progress: a logon with the old password then would take away the protector the change has
           just added for the new one, and after the change the new password would no longer open the key */
        if (Record->Keys[0].Protectors[OpenedBy].Type == DPAPI_PROTECTOR_PASSWORD)
        {
            Protector = Record->Keys[0].Protectors[OpenedBy];
            Tidy = TRUE;
        }
        else
        {
            Tidy = DpapiWrapPassword(Password, UserSid, Record->Keys[0].KeyId, MasterKeys[0], &Protector);
        }
        if (Tidy)
        {
            RtlSecureZeroMemory(Record->Keys[0].Protectors, sizeof(Record->Keys[0].Protectors));
            Record->Keys[0].Protectors[0] = Protector;
            Record->Keys[0].ProtectorCount = 1;
            Write = TRUE;
        }
        RtlSecureZeroMemory(&Protector, sizeof(Protector));
    }

    if (Write)
    {
        Status = DpapiWriteRecord(UserSid, Record);
        if (!NT_SUCCESS(Status))
        {
            Ok = FALSE;
            goto done;
        }
    }

    /* The keys to cache, built aside (a failure leaves the cache of the user's other logon sessions as it was): the
       keys that opened (the current one first), then the keys other logon sessions of the user opened that are not
       among them: a session that is still alive keeps what it had (an administrator who sets a password while the
       user is logged on gets nothing he could not read from the LSA's memory anyway) */
    for (i = 0; i < Record->KeyCount && Count < DPAPI_MAX_KEYS; i++)
    {
        if (!Opened[i])
            continue;
        if (!NT_SUCCESS(SystemFunction040(MasterKeys[i], DPAPI_KEY_SIZE, 0)))
        {
            if (i == 0)
                break;  /* without the current key the cache would make blobs with an old one */
            continue;
        }
        RtlCopyMemory(Cache->KeyIds[Count], Record->Keys[i].KeyId, DPAPI_KEY_ID_SIZE);
        RtlCopyMemory(Cache->Hidden[Count], MasterKeys[i], DPAPI_KEY_SIZE);
        Count++;
    }
    if (Count == 0 || RtlCompareMemory(Cache->KeyIds[0], Record->Keys[0].KeyId, DPAPI_KEY_ID_SIZE) != DPAPI_KEY_ID_SIZE)
    {
        Ok = FALSE;
        goto done;
    }

    User = DpapiFindUser(UserSid);
    if (User != NULL)
    {
        for (i = 0; i < User->KeyCount && Count < DPAPI_MAX_KEYS; i++)
        {
            for (j = 0; j < Count; j++)
            {
                if (RtlCompareMemory(Cache->KeyIds[j], User->KeyIds[i], DPAPI_KEY_ID_SIZE) == DPAPI_KEY_ID_SIZE)
                    break;
            }
            if (j < Count)
                continue;
            RtlCopyMemory(Cache->KeyIds[Count], User->KeyIds[i], DPAPI_KEY_ID_SIZE);
            RtlCopyMemory(Cache->Hidden[Count], User->Hidden[i], DPAPI_KEY_SIZE);
            Count++;
        }
    }
    else
    {
        User = DpapiAlloc(sizeof(*User));
        if (User == NULL || (User->Sid = DpapiCopySid(UserSid)) == NULL)
        {
            DpapiFree(User, User ? sizeof(*User) : 0);
            User = NULL;
            Ok = FALSE;
            goto done;
        }
        InsertTailList(&DpapiUsers, &User->Entry);
    }
    RtlCopyMemory(User->KeyIds, Cache->KeyIds, sizeof(User->KeyIds));
    RtlCopyMemory(User->Hidden, Cache->Hidden, sizeof(User->Hidden));
    User->KeyCount = Count;

done:
    if (Ok)
    {
        Session->LogonId = *LogonId;
        Session->User = User;
        User->Sessions++;
        InsertTailList(&DpapiSessions, &Session->Entry);
        Session = NULL;
    }
    else
    {
        ERR("The data protection keys of a logon could not be prepared\n");
        if (User != NULL && User->Sessions == 0)
            DpapiFreeUser(User);
    }
    RtlLeaveCriticalSection(&DpapiLock);

    DpapiFree(Cache, sizeof(*Cache));
    DpapiFree(MasterKeys, DPAPI_MAX_KEYS * DPAPI_KEY_SIZE);
    DpapiFree(Record, sizeof(*Record));
    DpapiFree(Session, sizeof(DPAPI_SESSION));
}

/* The end of a logon session: the keys go when no logon session of the user that opened them is left */
VOID
MsvpDpapiLogoff(
    _In_ PLUID LogonId)
{
    PLIST_ENTRY Entry;
    PDPAPI_SESSION Session = NULL;

    if (!DpapiInitialized)
        return;

    RtlEnterCriticalSection(&DpapiLock);
    for (Entry = DpapiSessions.Flink; Entry != &DpapiSessions; Entry = Entry->Flink)
    {
        PDPAPI_SESSION This = CONTAINING_RECORD(Entry, DPAPI_SESSION, Entry);
        if (RtlEqualLuid(&This->LogonId, LogonId))
        {
            Session = This;
            break;
        }
    }
    if (Session != NULL)
    {
        RemoveEntryList(&Session->Entry);
        if (--Session->User->Sessions == 0)
            DpapiFreeUser(Session->User);
    }
    RtlLeaveCriticalSection(&DpapiLock);

    DpapiFree(Session, sizeof(DPAPI_SESSION));
}

/* The SID of a user of a domain: DomainSid + Rid (process heap) */
static
PSID
DpapiUserSid(
    _In_ PSID DomainSid,
    _In_ ULONG Rid)
{
    UCHAR Count = *RtlSubAuthorityCountSid(DomainSid);
    ULONG Length;
    PSID Sid;

    if (Count >= SID_MAX_SUB_AUTHORITIES)
        return NULL;
    Length = RtlLengthRequiredSid(Count + 1);
    Sid = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
    if (Sid == NULL)
        return NULL;
    RtlCopySid(Length, Sid, DomainSid);
    *RtlSubAuthorityCountSid(Sid) = Count + 1;
    *RtlSubAuthoritySid(Sid, Count) = Rid;
    return Sid;
}

/*
 * Before a change of the password with the old one: while the old password opens the current key, the key gets the
 * protector of the new password (a MACHINE protector for a blank new password) now; a change that SAM refuses takes it
 * away again (MsvpDpapiChangeEnd). A key the old password does not open (it has only a MACHINE protector: the account
 * had no password) gets the protector of the new password after the change. The result is opaque (NULL: nothing to
 * do); MsvpDpapiChangeEnd must follow.
 */
PVOID
MsvpDpapiChangeBegin(
    _In_ PSID DomainSid,
    _In_ ULONG Rid,
    _In_ PCUNICODE_STRING OldPassword,
    _In_ PCUNICODE_STRING NewPassword)
{
    PDPAPI_CHANGE Change;
    PDPAPI_RECORD Record;
    DPAPI_PROTECTOR Protector;
    UCHAR MasterKey[DPAPI_KEY_SIZE];
    ULONG j;

    if (!DpapiInitialized)
        return NULL;

    Change = DpapiAlloc(sizeof(*Change));
    Record = DpapiAlloc(sizeof(*Record));
    if (Change == NULL || Record == NULL)
    {
        DpapiFree(Change, Change ? sizeof(*Change) : 0);
        DpapiFree(Record, Record ? sizeof(*Record) : 0);
        return NULL;
    }
    Change->Sid = DpapiUserSid(DomainSid, Rid);
    Change->NewPassword = NewPassword;
    if (Change->Sid == NULL)
    {
        DpapiFree(Change, sizeof(*Change));
        DpapiFree(Record, sizeof(*Record));
        return NULL;
    }

    RtlEnterCriticalSection(&DpapiLock);
    InsertTailList(&DpapiChanges, &Change->Entry);
    if (NT_SUCCESS(DpapiReadRecord(Change->Sid, Record)))
    {
        RtlCopyMemory(Change->KeyId, Record->Keys[0].KeyId, DPAPI_KEY_ID_SIZE);
        for (j = 0; j < Record->Keys[0].ProtectorCount; j++)
        {
            if (Record->Keys[0].Protectors[j].Type == DPAPI_PROTECTOR_PASSWORD &&
                DpapiUnwrap(&Record->Keys[0].Protectors[j], OldPassword, Change->Sid, Record->Keys[0].KeyId,
                            MasterKey))
            {
                break;
            }
        }
        if (j == Record->Keys[0].ProtectorCount)
        {
            Change->AddAfter = TRUE;
        }
        else
        {
            if (NewPassword->Length != 0)
            {
                if (DpapiWrapPassword(NewPassword, Change->Sid, Record->Keys[0].KeyId, MasterKey, &Protector))
                    Change->AddedType = DPAPI_PROTECTOR_PASSWORD;
            }
            else
            {
                DpapiWrapMachine(MasterKey, &Protector);
                Change->AddedType = DPAPI_PROTECTOR_MACHINE;
            }
            if (Change->AddedType != 0)
            {
                RtlCopyMemory(Change->AddedSalt, Protector.Salt, DPAPI_SALT_SIZE);
                DpapiPushProtector(&Record->Keys[0], &Protector, j);
                if (!NT_SUCCESS(DpapiWriteRecord(Change->Sid, Record)))
                    Change->AddedType = 0;
            }
            RtlSecureZeroMemory(&Protector, sizeof(Protector));
        }
        RtlSecureZeroMemory(MasterKey, sizeof(MasterKey));
    }
    RtlLeaveCriticalSection(&DpapiLock);

    DpapiFree(Record, sizeof(*Record));
    return Change;
}

VOID
MsvpDpapiChangeEnd(
    _In_opt_ PVOID Context,
    _In_ BOOLEAN Changed)
{
    PDPAPI_CHANGE Change = Context;
    PDPAPI_RECORD Record;
    DPAPI_PROTECTOR Protector;
    UCHAR MasterKey[DPAPI_KEY_SIZE];
    PDPAPI_KEY_ENTRY Key = NULL;
    BOOLEAN Write = FALSE;
    ULONG i, j;

    if (Change == NULL)
        return;

    Record = DpapiAlloc(sizeof(*Record));

    RtlEnterCriticalSection(&DpapiLock);
    if (Record != NULL &&
        ((Change->AddedType != 0 && !Changed) || (Change->AddAfter && Changed && Change->NewPassword->Length != 0)) &&
        NT_SUCCESS(DpapiReadRecord(Change->Sid, Record)))
    {
        /* The key that was current when the change began (by its id: the order of the keys may have changed) */
        for (i = 0; i < Record->KeyCount; i++)
        {
            if (RtlCompareMemory(Record->Keys[i].KeyId, Change->KeyId, DPAPI_KEY_ID_SIZE) == DPAPI_KEY_ID_SIZE)
            {
                Key = &Record->Keys[i];
                break;
            }
        }
    }
    if (Key != NULL)
    {
        if (Change->AddedType != 0)
        {
            /* The change was refused: the protector added for it goes */
            for (j = 0; j < Key->ProtectorCount && Key->ProtectorCount > 1; j++)
            {
                if (Key->Protectors[j].Type == Change->AddedType &&
                    (Change->AddedType == DPAPI_PROTECTOR_MACHINE ||
                     RtlCompareMemory(Key->Protectors[j].Salt, Change->AddedSalt, DPAPI_SALT_SIZE) == DPAPI_SALT_SIZE))
                {
                    RtlMoveMemory(&Key->Protectors[j], &Key->Protectors[j + 1],
                                  (Key->ProtectorCount - j - 1) * sizeof(DPAPI_PROTECTOR));
                    Key->ProtectorCount--;
                    RtlSecureZeroMemory(&Key->Protectors[Key->ProtectorCount], sizeof(DPAPI_PROTECTOR));
                    Write = TRUE;
                    break;
                }
            }
        }
        else
        {
            /* The account had no password the key knew of: a key opened by a MACHINE protector gets the protector of
               the new password (the logon with it drops the MACHINE one) */
            for (j = 0; j < Key->ProtectorCount; j++)
            {
                if (Key->Protectors[j].Type == DPAPI_PROTECTOR_MACHINE)
                    break;
            }
            if (j < Key->ProtectorCount &&
                DpapiUnwrap(&Key->Protectors[j], NULL, Change->Sid, Key->KeyId, MasterKey) &&
                DpapiWrapPassword(Change->NewPassword, Change->Sid, Key->KeyId, MasterKey, &Protector))
            {
                DpapiPushProtector(Key, &Protector, j);
                Write = TRUE;
            }
            RtlSecureZeroMemory(MasterKey, sizeof(MasterKey));
            RtlSecureZeroMemory(&Protector, sizeof(Protector));
        }
        if (Write)
            DpapiWriteRecord(Change->Sid, Record);
    }
    RemoveEntryList(&Change->Entry);
    RtlLeaveCriticalSection(&DpapiLock);

    DpapiFree(Record, Record ? sizeof(*Record) : 0);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Change->Sid);
    DpapiFree(Change, sizeof(*Change));
}


/* CryptProtectData and CryptUnprotectData ***********************************************/

/* The user of the caller (process heap). A thread that only identifies its client cannot act as it */
static
NTSTATUS
DpapiCallerSid(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _Out_ PSID *Sid)
{
    UCHAR Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    SECURITY_IMPERSONATION_LEVEL Level;
    TOKEN_TYPE Type;
    HANDLE Token = NULL;
    ULONG Size;
    NTSTATUS Status;

    *Sid = NULL;
    if (DispatchTable.OpenClientToken == NULL)
        return STATUS_NOT_SUPPORTED;
    Status = DispatchTable.OpenClientToken(ClientRequest, &Token);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtQueryInformationToken(Token, TokenType, &Type, sizeof(Type), &Size);
    if (NT_SUCCESS(Status) && Type == TokenImpersonation)
    {
        Status = NtQueryInformationToken(Token, TokenImpersonationLevel, &Level, sizeof(Level), &Size);
        if (NT_SUCCESS(Status) && Level < SecurityImpersonation)
            Status = STATUS_BAD_IMPERSONATION_LEVEL;
    }
    if (NT_SUCCESS(Status))
        Status = NtQueryInformationToken(Token, TokenUser, Buffer, sizeof(Buffer), &Size);
    NtClose(Token);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!RtlValidSid(User->User.Sid))
        return STATUS_INVALID_SID;

    /* The anonymous logon has no data protection of its own (nor of the computer) */
    {
        SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
        SID Anonymous;  /* room for its one sub-authority */

        RtlInitializeSid(&Anonymous, &NtAuthority, 1);
        *RtlSubAuthoritySid(&Anonymous, 0) = SECURITY_ANONYMOUS_LOGON_RID;
        if (RtlEqualSid(User->User.Sid, &Anonymous))
            return STATUS_ACCESS_DENIED;
    }

    *Sid = DpapiCopySid(User->User.Sid);
    return (*Sid != NULL) ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

/* The current key of the user (SID) or of the computer (NULL): one the user's logon opened, else one with a MACHINE
 * protector; a user or computer without a record gets a new key with a MACHINE protector */
static
NTSTATUS
DpapiCurrentKey(
    _In_opt_ PSID Sid,
    _Out_writes_(DPAPI_KEY_ID_SIZE) PUCHAR KeyId,
    _Out_writes_(DPAPI_KEY_SIZE) PUCHAR MasterKey)
{
    PDPAPI_RECORD Record;
    PDPAPI_USER User;
    NTSTATUS Status;
    ULONG j;

    Record = DpapiAlloc(sizeof(*Record));
    if (Record == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlEnterCriticalSection(&DpapiLock);
    User = (Sid != NULL) ? DpapiFindUser(Sid) : NULL;
    if (User != NULL && DpapiCachedKey(User, NULL, KeyId, MasterKey))
    {
        Status = STATUS_SUCCESS;
        goto done;
    }

    Status = DpapiReadRecord(Sid, Record);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        /* The first key of an account that has not logged on with a password (or of the computer) */
        Record->KeyCount = 0;
        if (!DpapiNewCurrentKey(Record, NULL, Sid, MasterKey))
        {
            Status = STATUS_INTERNAL_ERROR;
            goto done;
        }
        Status = DpapiWriteRecord(Sid, Record);
        if (NT_SUCCESS(Status))
            RtlCopyMemory(KeyId, Record->Keys[0].KeyId, DPAPI_KEY_ID_SIZE);
        goto done;
    }
    if (!NT_SUCCESS(Status))
        goto done;

    Status = STATUS_ROS_DPAPI_NO_KEY;
    for (j = 0; j < Record->Keys[0].ProtectorCount; j++)
    {
        if (Record->Keys[0].Protectors[j].Type == DPAPI_PROTECTOR_MACHINE &&
            DpapiUnwrap(&Record->Keys[0].Protectors[j], NULL, Sid, Record->Keys[0].KeyId, MasterKey))
        {
            RtlCopyMemory(KeyId, Record->Keys[0].KeyId, DPAPI_KEY_ID_SIZE);
            Status = STATUS_SUCCESS;
            break;
        }
    }

done:
    RtlLeaveCriticalSection(&DpapiLock);
    DpapiFree(Record, sizeof(*Record));
    if (!NT_SUCCESS(Status))
        RtlSecureZeroMemory(MasterKey, DPAPI_KEY_SIZE);
    return Status;
}

/* The key with this id of the user (SID) or of the computer (NULL), if the caller can have it */
static
NTSTATUS
DpapiKeyById(
    _In_opt_ PSID Sid,
    _In_reads_(DPAPI_KEY_ID_SIZE) const UCHAR *KeyId,
    _Out_writes_(DPAPI_KEY_SIZE) PUCHAR MasterKey)
{
    UCHAR FoundId[DPAPI_KEY_ID_SIZE];
    PDPAPI_RECORD Record;
    PDPAPI_USER User;
    NTSTATUS Status;
    ULONG i, j;

    Record = DpapiAlloc(sizeof(*Record));
    if (Record == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlEnterCriticalSection(&DpapiLock);
    User = (Sid != NULL) ? DpapiFindUser(Sid) : NULL;
    if (User != NULL && DpapiCachedKey(User, KeyId, FoundId, MasterKey))
    {
        Status = STATUS_SUCCESS;
        goto done;
    }

    Status = DpapiReadRecord(Sid, Record);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
        Status = STATUS_ROS_DPAPI_NO_KEY;
    if (!NT_SUCCESS(Status))
        goto done;

    Status = STATUS_ROS_DPAPI_NO_KEY;
    for (i = 0; i < Record->KeyCount; i++)
    {
        if (RtlCompareMemory(Record->Keys[i].KeyId, KeyId, DPAPI_KEY_ID_SIZE) != DPAPI_KEY_ID_SIZE)
            continue;
        for (j = 0; j < Record->Keys[i].ProtectorCount; j++)
        {
            if (Record->Keys[i].Protectors[j].Type == DPAPI_PROTECTOR_MACHINE &&
                DpapiUnwrap(&Record->Keys[i].Protectors[j], NULL, Sid, KeyId, MasterKey))
            {
                Status = STATUS_SUCCESS;
                break;
            }
        }
        break;
    }

done:
    RtlLeaveCriticalSection(&DpapiLock);
    DpapiFree(Record, sizeof(*Record));
    if (!NT_SUCCESS(Status))
        RtlSecureZeroMemory(MasterKey, DPAPI_KEY_SIZE);
    return Status;
}

/* The key of one blob: HKDF-SHA256 of the master key, salted with the nonce, bound to the entropy */
static
BOOLEAN
DpapiBlobKey(
    _In_reads_(DPAPI_KEY_SIZE) const UCHAR *MasterKey,
    _In_reads_(DPAPI_NONCE_SIZE) const UCHAR *Nonce,
    _In_reads_bytes_(EntropyLength) const UCHAR *Entropy,
    _In_ ULONG EntropyLength,
    _Out_ PSYMCRYPT_GCM_EXPANDED_KEY Expanded)
{
    UCHAR Info[16 + SYMCRYPT_SHA256_RESULT_SIZE];
    UCHAR Key[DPAPI_KEY_SIZE];
    BOOLEAN Ok;

    RtlCopyMemory(Info, "NitroOS DPAPI v1", 16);
    SymCryptSha256(Entropy, EntropyLength, Info + 16);
    Ok = (SymCryptHkdf(SymCryptHmacSha256Algorithm, MasterKey, DPAPI_KEY_SIZE, Nonce, DPAPI_NONCE_SIZE,
                       Info, sizeof(Info), Key, sizeof(Key)) == SYMCRYPT_NO_ERROR &&
          SymCryptGcmExpandKey(Expanded, SymCryptAesBlockCipher, Key, sizeof(Key)) == SYMCRYPT_NO_ERROR) ? TRUE : FALSE;
    SymCryptWipeKnownSize(Key, sizeof(Key));
    SymCryptWipeKnownSize(Info, sizeof(Info));
    return Ok;
}

/* The answer in the caller's memory (released by it with LsaFreeReturnBuffer) */
static
NTSTATUS
DpapiReturn(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_reads_bytes_(Size) PVOID Data,
    _In_ ULONG Size,
    _Out_ PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength)
{
    PVOID Client = NULL;
    NTSTATUS Status;

    Status = DispatchTable.AllocateClientBuffer(ClientRequest, Size, &Client);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = DispatchTable.CopyToClientBuffer(ClientRequest, Size, Client, Data);
    if (!NT_SUCCESS(Status))
    {
        DispatchTable.FreeClientBuffer(ClientRequest, Client);
        return Status;
    }
    *ProtocolReturnBuffer = Client;
    *ReturnBufferLength = Size;
    return STATUS_SUCCESS;
}

/* Is [Offset, Offset + Length) inside a buffer of Size bytes? */
static
BOOLEAN
DpapiInside(
    _In_ ULONG Size,
    _In_ ULONG Offset,
    _In_ ULONG Length)
{
    return (Offset <= Size && Length <= Size - Offset) ? TRUE : FALSE;
}

static
NTSTATUS
DpapiProtect(
    _In_ PSID Caller,
    _In_ const MSV1_0_ROS_DPAPI_REQUEST *Request,
    _Out_ PUCHAR *Answer,
    _Out_ PULONG AnswerLength)
{
    const UCHAR *Base = (const UCHAR *)Request;
    BOOLEAN Machine = (Request->Flags & DPAPI_ROS_LOCAL_MACHINE) ? TRUE : FALSE;
    PSID KeyOwner = Machine ? NULL : Caller;
    ULONG SidLength = Machine ? 0 : RtlLengthSid(Caller);
    UCHAR KeyId[DPAPI_KEY_ID_SIZE], MasterKey[DPAPI_KEY_SIZE];
    SYMCRYPT_GCM_EXPANDED_KEY Expanded;
    PMSV1_0_ROS_DPAPI_RESPONSE Response;
    DPAPI_BLOB_HEADER *Header;
    DPAPI_BLOB_TAIL *Tail;
    PUCHAR Plain, Blob;
    ULONG PlainLength, BlobLength, Length;
    NTSTATUS Status;

    *Answer = NULL;
    *AnswerLength = 0;

    PlainLength = sizeof(ULONG) + Request->DescriptionLength + Request->DataLength;
    BlobLength = sizeof(*Header) + SidLength + sizeof(*Tail) + PlainLength + DPAPI_TAG_SIZE;
    Length = sizeof(*Response) + BlobLength;

    Status = DpapiCurrentKey(KeyOwner, KeyId, MasterKey);
    if (!NT_SUCCESS(Status))
        return Status;

    Plain = DpapiAlloc(PlainLength);
    Response = DpapiAlloc(Length);
    if (Plain == NULL || Response == NULL)
    {
        DpapiFree(Plain, Plain ? PlainLength : 0);
        DpapiFree(Response, Response ? Length : 0);
        RtlSecureZeroMemory(MasterKey, sizeof(MasterKey));
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* The plaintext: the length of the description, the description, the data */
    *(ULONG *)Plain = Request->DescriptionLength;
    RtlCopyMemory(Plain + sizeof(ULONG), Base + Request->DescriptionOffset, Request->DescriptionLength);
    RtlCopyMemory(Plain + sizeof(ULONG) + Request->DescriptionLength, Base + Request->DataOffset, Request->DataLength);

    Response->MessageType = MsV1_0RosDpapiProtect;
    Response->DataOffset = sizeof(*Response);
    Response->DataLength = BlobLength;
    Blob = (PUCHAR)(Response + 1);
    Header = (DPAPI_BLOB_HEADER *)Blob;
    Header->Magic = DPAPI_BLOB_MAGIC;
    Header->Version = DPAPI_BLOB_VERSION;
    Header->Flags = Machine ? DPAPI_BLOB_MACHINE : 0;
    RtlCopyMemory(Header->KeyId, KeyId, DPAPI_KEY_ID_SIZE);
    Header->SidLength = SidLength;
    if (SidLength != 0)
        RtlCopySid(SidLength, Blob + sizeof(*Header), Caller);
    Tail = (DPAPI_BLOB_TAIL *)(Blob + sizeof(*Header) + SidLength);
    Tail->CipherLength = PlainLength;

    RtlZeroMemory(&Expanded, sizeof(Expanded));
    if (!DpapiRandom(Tail->Nonce, DPAPI_NONCE_SIZE) ||
        !DpapiBlobKey(MasterKey, Tail->Nonce, Base + Request->EntropyOffset, Request->EntropyLength, &Expanded))
    {
        Status = STATUS_INTERNAL_ERROR;
    }
    else
    {
        /* The associated data: everything in front of the ciphertext */
        SymCryptGcmEncrypt(&Expanded, Tail->Nonce, DPAPI_NONCE_SIZE,
                           Blob, sizeof(*Header) + SidLength + sizeof(*Tail),
                           Plain, (PUCHAR)(Tail + 1), PlainLength,
                           (PUCHAR)(Tail + 1) + PlainLength, DPAPI_TAG_SIZE);
        Status = STATUS_SUCCESS;
    }

    SymCryptWipe(&Expanded, sizeof(Expanded));
    RtlSecureZeroMemory(MasterKey, sizeof(MasterKey));
    DpapiFree(Plain, PlainLength);
    if (!NT_SUCCESS(Status))
    {
        DpapiFree(Response, Length);
        return Status;
    }
    *Answer = (PUCHAR)Response;
    *AnswerLength = Length;
    return STATUS_SUCCESS;
}

static
NTSTATUS
DpapiUnprotect(
    _In_ PSID Caller,
    _In_ const MSV1_0_ROS_DPAPI_REQUEST *Request,
    _Out_ PUCHAR *Answer,
    _Out_ PULONG AnswerLength)
{
    const UCHAR *Base = (const UCHAR *)Request;
    const UCHAR *Blob = Base + Request->DataOffset;
    ULONG BlobLength = Request->DataLength;
    const DPAPI_BLOB_HEADER *Header = (const DPAPI_BLOB_HEADER *)Blob;
    const DPAPI_BLOB_TAIL *Tail;
    UCHAR MasterKey[DPAPI_KEY_SIZE];
    SYMCRYPT_GCM_EXPANDED_KEY Expanded;
    PMSV1_0_ROS_DPAPI_RESPONSE Response;
    PUCHAR Plain = NULL;
    ULONG PlainLength, DescriptionLength, DataLength, Length;
    BOOLEAN Machine;
    NTSTATUS Status;

    *Answer = NULL;
    *AnswerLength = 0;

    /* The shape of the blob */
    if (BlobLength < sizeof(*Header) || Header->Magic != DPAPI_BLOB_MAGIC || Header->Version != DPAPI_BLOB_VERSION ||
        (Header->Flags & ~DPAPI_BLOB_MACHINE) != 0 || Header->SidLength > SECURITY_MAX_SID_SIZE ||
        BlobLength - sizeof(*Header) < Header->SidLength + sizeof(*Tail))
    {
        return STATUS_DECRYPTION_FAILED;
    }
    Machine = (Header->Flags & DPAPI_BLOB_MACHINE) ? TRUE : FALSE;
    if (Machine ? (Header->SidLength != 0) :
                  (Header->SidLength < RtlLengthRequiredSid(0) || !RtlValidSid((PSID)(Blob + sizeof(*Header))) ||
                   RtlLengthSid((PSID)(Blob + sizeof(*Header))) != Header->SidLength))
    {
        return STATUS_DECRYPTION_FAILED;
    }
    Tail = (const DPAPI_BLOB_TAIL *)(Blob + sizeof(*Header) + Header->SidLength);
    PlainLength = Tail->CipherLength;
    if (PlainLength < sizeof(ULONG) ||
        BlobLength - sizeof(*Header) - Header->SidLength - sizeof(*Tail) < DPAPI_TAG_SIZE ||
        BlobLength - sizeof(*Header) - Header->SidLength - sizeof(*Tail) - DPAPI_TAG_SIZE != PlainLength)
    {
        return STATUS_DECRYPTION_FAILED;
    }

    /* A blob of the user can be opened only by that user, with a key of his */
    if (!Machine && !RtlEqualSid((PSID)(Blob + sizeof(*Header)), Caller))
        return STATUS_ROS_DPAPI_NO_KEY;

    Status = DpapiKeyById(Machine ? NULL : Caller, Header->KeyId, MasterKey);
    if (!NT_SUCCESS(Status))
        return Status;

    Plain = DpapiAlloc(PlainLength);
    if (Plain == NULL)
    {
        RtlSecureZeroMemory(MasterKey, sizeof(MasterKey));
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(&Expanded, sizeof(Expanded));
    if (!DpapiBlobKey(MasterKey, Tail->Nonce, Base + Request->EntropyOffset, Request->EntropyLength, &Expanded))
        Status = STATUS_INTERNAL_ERROR;
    else if (SymCryptGcmDecrypt(&Expanded, Tail->Nonce, DPAPI_NONCE_SIZE,
                                Blob, sizeof(*Header) + Header->SidLength + sizeof(*Tail),
                                (PCBYTE)(Tail + 1), Plain, PlainLength,
                                (PCBYTE)(Tail + 1) + PlainLength, DPAPI_TAG_SIZE) != SYMCRYPT_NO_ERROR)
        Status = STATUS_DECRYPTION_FAILED;   /* another entropy, or the blob was changed */
    SymCryptWipe(&Expanded, sizeof(Expanded));
    RtlSecureZeroMemory(MasterKey, sizeof(MasterKey));
    if (!NT_SUCCESS(Status))
    {
        DpapiFree(Plain, PlainLength);
        return Status;
    }

    DescriptionLength = *(ULONG *)Plain;
    if (DescriptionLength > PlainLength - sizeof(ULONG) || (DescriptionLength & 1))
    {
        DpapiFree(Plain, PlainLength);
        return STATUS_DECRYPTION_FAILED;
    }
    DataLength = PlainLength - sizeof(ULONG) - DescriptionLength;

    Length = sizeof(*Response) + DataLength + DescriptionLength;
    Response = DpapiAlloc(Length);
    if (Response == NULL)
    {
        DpapiFree(Plain, PlainLength);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Response->MessageType = MsV1_0RosDpapiUnprotect;
    Response->DataOffset = sizeof(*Response);
    Response->DataLength = DataLength;
    Response->DescriptionOffset = sizeof(*Response) + DataLength;
    Response->DescriptionLength = DescriptionLength;
    RtlCopyMemory((PUCHAR)Response + Response->DataOffset, Plain + sizeof(ULONG) + DescriptionLength, DataLength);
    RtlCopyMemory((PUCHAR)Response + Response->DescriptionOffset, Plain + sizeof(ULONG), DescriptionLength);
    DpapiFree(Plain, PlainLength);

    *Answer = (PUCHAR)Response;
    *AnswerLength = Length;
    return STATUS_SUCCESS;
}

/* The messages of the data protection API, for any caller (crypt32 connects untrusted) */
NTSTATUS
MsvpRosDpapiCall(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ ULONG MessageType,
    _In_ PVOID ProtocolSubmitBuffer,
    _In_ ULONG SubmitBufferLength,
    _Out_ PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus)
{
    PMSV1_0_ROS_DPAPI_REQUEST Request = ProtocolSubmitBuffer;
    PUCHAR Answer = NULL;
    ULONG AnswerLength = 0;
    PSID Caller = NULL;
    NTSTATUS Status;

    *ProtocolStatus = STATUS_SUCCESS;
    *ProtocolReturnBuffer = NULL;
    *ReturnBufferLength = 0;

    if (!DpapiInitialized)
        return STATUS_NOT_SUPPORTED;

    if (SubmitBufferLength < sizeof(*Request) ||
        (Request->Flags & ~DPAPI_ROS_LOCAL_MACHINE) != 0 ||
        !DpapiInside(SubmitBufferLength, Request->DataOffset, Request->DataLength) ||
        !DpapiInside(SubmitBufferLength, Request->EntropyOffset, Request->EntropyLength) ||
        !DpapiInside(SubmitBufferLength, Request->DescriptionOffset, Request->DescriptionLength) ||
        Request->DataLength > DPAPI_ROS_MAX_DATA || Request->EntropyLength > DPAPI_ROS_MAX_DATA ||
        Request->DescriptionLength > DPAPI_ROS_MAX_DATA ||
        Request->DataLength + Request->DescriptionLength > DPAPI_ROS_MAX_DATA ||
        (Request->DescriptionLength & 1))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Status = DpapiCallerSid(ClientRequest, &Caller);
    if (!NT_SUCCESS(Status))
    {
        *ProtocolStatus = Status;
        return STATUS_SUCCESS;
    }

    if (MessageType == MsV1_0RosDpapiProtect)
        Status = DpapiProtect(Caller, Request, &Answer, &AnswerLength);
    else if (MessageType == MsV1_0RosDpapiUnprotect)
        Status = DpapiUnprotect(Caller, Request, &Answer, &AnswerLength);
    else
        Status = STATUS_INVALID_PARAMETER;
    RtlFreeHeap(RtlGetProcessHeap(), 0, Caller);

    if (NT_SUCCESS(Status))
    {
        Status = DpapiReturn(ClientRequest, Answer, AnswerLength, ProtocolReturnBuffer, ReturnBufferLength);
        DpapiFree(Answer, AnswerLength);
        return Status;
    }

    /* The outcome for the caller (a blob that does not open, no key for it) */
    *ProtocolStatus = Status;
    return STATUS_SUCCESS;
}
