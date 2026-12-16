/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CryptProtectData: a blob opens only with a key of the user who made it, a key the user's password protects
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The rows: a blob of the calling user is one of the LSA, holds no data in clear and opens for him (with the same
 * entropy) and for nobody else. For two throw-away users (new random passwords every run, never on a command line):
 * another user cannot open a blob of the user; a change of the password with the old one keeps the blobs; a password
 * set by an administrator does not open them (as on Windows) until the old password is set again. A virtual account
 * logged on by a service of this test with a password keeps keys its logons without a password open.
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#include <winsvc.h>
#include <wincrypt.h>
#include <lm.h>
#include <ntsecapi.h>
#include <ntstatus.h>
#include <sddl.h>
#include <stdio.h>
#include <strsafe.h>

/* Flags of CryptProtectData (dpapi.h) */
#ifndef CRYPTPROTECT_CRED_SYNC
#define CRYPTPROTECT_CRED_SYNC      0x00000008
#endif
#ifndef CRYPTPROTECT_NO_RECOVERY
#define CRYPTPROTECT_NO_RECOVERY    0x00000020
#endif

#define USER_A  L"dpapitest1"
#define USER_B  L"dpapitest2"

static const BYTE Secret[] = "dpapi row: the data of the test";
static const BYTE Secret2[] = "dpapi row: the second blob";
static BYTE EntropyBytes[] = { 1, 2, 3, 4, 5, 6, 7, 8 };
static BYTE WrongEntropyBytes[] = { 1, 2, 3, 4, 5, 6, 7, 9 };

/* A throw-away password, new for every run */
static void MakePassword(WCHAR *Password, SIZE_T Count)
{
    static const WCHAR Digits[] = L"0123456789abcdef";
    BYTE Random[12];
    SIZE_T i, n = 0;

    if (!RtlGenRandom(Random, sizeof(Random)))
    {
        for (i = 0; i < sizeof(Random); i++)
            Random[i] = (BYTE)(GetTickCount() >> (i % 4) ^ (i * 41));
    }
    Password[n++] = L'D';
    Password[n++] = L'#';
    for (i = 0; i < sizeof(Random) && n + 3 < Count; i++)
    {
        Password[n++] = Digits[Random[i] >> 4];
        Password[n++] = Digits[Random[i] & 15];
    }
    Password[n++] = L'z';
    Password[n] = 0;
    SecureZeroMemory(Random, sizeof(Random));
}

static BOOL AddUser(PCWSTR Name, PCWSTR Password)
{
    USER_INFO_1 Info;
    DWORD Err;

    NetUserDel(NULL, Name);
    ZeroMemory(&Info, sizeof(Info));
    Info.usri1_name = (LPWSTR)Name;
    Info.usri1_password = (LPWSTR)Password;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    return NetUserAdd(NULL, 1, (LPBYTE)&Info, &Err) == NERR_Success;
}

static BOOL ResetPassword(PCWSTR Name, PCWSTR Password)
{
    USER_INFO_1003 Info;
    DWORD Err;

    Info.usri1003_password = (LPWSTR)Password;
    return NetUserSetInfo(NULL, Name, 1003, (LPBYTE)&Info, &Err) == NERR_Success;
}

/* Removes the data protection record a test user left in the LSA (L$NitroDpapi_<SID>) */
static void DeleteUser(PCWSTR Name)
{
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    WCHAR Domain[64], SecretName[128];
    DWORD SidLength = sizeof(SidBuffer), DomainLength = _countof(Domain);
    SID_NAME_USE Use;
    LSA_OBJECT_ATTRIBUTES Attributes;
    LSA_HANDLE Policy;
    LSA_UNICODE_STRING Key;
    LPWSTR SidString;

    if (LookupAccountNameW(NULL, Name, SidBuffer, &SidLength, Domain, &DomainLength, &Use) &&
        ConvertSidToStringSidW(SidBuffer, &SidString))
    {
        StringCchPrintfW(SecretName, _countof(SecretName), L"L$NitroDpapi_%s", SidString);
        LocalFree(SidString);
        ZeroMemory(&Attributes, sizeof(Attributes));
        if (LsaOpenPolicy(NULL, &Attributes, POLICY_ALL_ACCESS, &Policy) == STATUS_SUCCESS)
        {
            Key.Buffer = SecretName;
            Key.Length = (USHORT)(wcslen(SecretName) * sizeof(WCHAR));
            Key.MaximumLength = Key.Length + sizeof(WCHAR);
            LsaStorePrivateData(Policy, &Key, NULL);
            LsaClose(Policy);
        }
    }
    NetUserDel(NULL, Name);
}

static HANDLE Logon(PCWSTR Name, PCWSTR Password)
{
    HANDLE Token = NULL;

    if (!LogonUserW((LPWSTR)Name, (LPWSTR)L".", (LPWSTR)Password, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT,
                    &Token))
        return NULL;
    return Token;
}

static BOOL Protect(const BYTE *Data, DWORD Size, LPCWSTR Description, BOOL Entropy, DWORD Flags, DATA_BLOB *Blob)
{
    DATA_BLOB In = { Size, (BYTE *)Data }, Ent = { sizeof(EntropyBytes), EntropyBytes };

    Blob->pbData = NULL;
    Blob->cbData = 0;
    return CryptProtectData(&In, Description, Entropy ? &Ent : NULL, NULL, NULL, Flags, Blob);
}

/* Opens a blob; the error of a failure, ERROR_SUCCESS (the data then equal Data) or a mismatch (-1) */
static DWORD Unprotect(const DATA_BLOB *Blob, const BYTE *Entropy, DWORD EntropySize, const BYTE *Data, DWORD Size,
                       DWORD Flags, DWORD *LastError)
{
    DATA_BLOB In = *Blob, Out = { 0, NULL }, Ent = { EntropySize, (BYTE *)Entropy };
    DWORD Ret;

    SetLastError(0xdeadbeef);
    if (!CryptUnprotectData(&In, NULL, Entropy ? &Ent : NULL, NULL, NULL, Flags, &Out))
        return GetLastError();
    if (LastError)
        *LastError = GetLastError();
    Ret = (Out.cbData == Size && !memcmp(Out.pbData, Data, Size)) ? ERROR_SUCCESS : (DWORD)-1;
    SecureZeroMemory(Out.pbData, Out.cbData);
    LocalFree(Out.pbData);
    return Ret;
}

/* The rows of the calling user */
static void TestCaller(void)
{
    DATA_BLOB Blob, Out;
    LPWSTR Description = NULL;
    DWORD Err;
    BOOL Ok;

    Ok = Protect(Secret, sizeof(Secret), L"row description", TRUE, 0, &Blob);
    ok(Ok, "CryptProtectData failed: %lu\n", GetLastError());
    if (!Ok)
        return;
    ok(Blob.cbData >= 4 && !memcmp(Blob.pbData, "NDPB", 4), "the blob is not one of the LSA\n");
    {
        DWORD i;
        BOOL Plain = FALSE;

        for (i = 0; i + 10 <= Blob.cbData && !Plain; i++)
            Plain = !memcmp(Blob.pbData + i, Secret, 10);
        ok(!Plain && Blob.cbData > sizeof(Secret), "the blob (%lu bytes) holds the data in clear\n", Blob.cbData);
    }

    Err = Unprotect(&Blob, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, NULL);
    ok(Err == ERROR_SUCCESS, "the blob does not open with its entropy: %ld\n", (LONG)Err);
    Err = Unprotect(&Blob, WrongEntropyBytes, sizeof(WrongEntropyBytes), Secret, sizeof(Secret), 0, NULL);
    ok(Err == ERROR_INVALID_DATA, "another entropy: %ld\n", (LONG)Err);
    Err = Unprotect(&Blob, NULL, 0, Secret, sizeof(Secret), 0, NULL);
    ok(Err == ERROR_INVALID_DATA, "no entropy: %ld\n", (LONG)Err);

    /* The description comes back */
    Out.pbData = NULL;
    {
        DATA_BLOB Ent = { sizeof(EntropyBytes), EntropyBytes };
        Ok = CryptUnprotectData(&Blob, &Description, &Ent, NULL, NULL, 0, &Out);
    }
    ok(Ok && Description && !wcscmp(Description, L"row description"), "description %S\n", Description ? Description : L"(none)");
    if (Ok)
        LocalFree(Out.pbData);
    LocalFree(Description);

    /* A changed byte of the ciphertext */
    Blob.pbData[Blob.cbData - 20] ^= 0x40;
    Err = Unprotect(&Blob, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, NULL);
    ok(Err == ERROR_INVALID_DATA, "a changed blob: %ld\n", (LONG)Err);
    Blob.pbData[Blob.cbData - 20] ^= 0x40;
    LocalFree(Blob.pbData);

    /* No description: an empty one comes back */
    Ok = Protect(Secret2, sizeof(Secret2), NULL, FALSE, 0, &Blob);
    ok(Ok, "CryptProtectData without a description failed: %lu\n", GetLastError());
    if (Ok)
    {
        Description = NULL;
        Ok = CryptUnprotectData(&Blob, &Description, NULL, NULL, NULL, 0, &Out);
        ok(Ok && Description && Description[0] == 0, "no description: %d %p\n", Ok, Description);
        if (Ok)
            LocalFree(Out.pbData);
        LocalFree(Description);
        LocalFree(Blob.pbData);
    }

    /* A blob of the computer */
    Ok = Protect(Secret, sizeof(Secret), NULL, TRUE, CRYPTPROTECT_LOCAL_MACHINE, &Blob);
    ok(Ok, "CryptProtectData (local machine) failed: %lu\n", GetLastError());
    if (Ok)
    {
        Err = Unprotect(&Blob, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, NULL);
        ok(Err == ERROR_SUCCESS, "a blob of the computer: %ld\n", (LONG)Err);
        LocalFree(Blob.pbData);
    }
}

/* Is it a blob of the LSA (and nothing else)? */
static BOOL IsLsaBlob(const DATA_BLOB *Blob)
{
    return Blob->cbData >= 4 && !memcmp(Blob->pbData, "NDPB", 4);
}

/*
 * A new blob is a blob of the LSA, whatever the flags, the entropy, the description and the prompt structure; a
 * caller the LSA cannot judge (a thread that impersonates at the identification or the anonymous level) gets an error
 * and no blob, never a blob of another format. A current blob is not marked to be protected again.
 */
static void TestFormat(void)
{
    static const DWORD Flags[] =
    {
        0, CRYPTPROTECT_UI_FORBIDDEN, CRYPTPROTECT_LOCAL_MACHINE, CRYPTPROTECT_AUDIT, CRYPTPROTECT_NO_RECOVERY,
        CRYPTPROTECT_VERIFY_PROTECTION, CRYPTPROTECT_CRED_SYNC, CRYPTPROTECT_UI_FORBIDDEN | CRYPTPROTECT_LOCAL_MACHINE,
        CRYPTPROTECT_UI_FORBIDDEN | CRYPTPROTECT_AUDIT | CRYPTPROTECT_NO_RECOVERY | CRYPTPROTECT_VERIFY_PROTECTION,
    };
    CRYPTPROTECT_PROMPTSTRUCT Prompt;
    DATA_BLOB In = { sizeof(Secret), (BYTE *)Secret }, Ent = { sizeof(EntropyBytes), EntropyBytes }, Blob;
    DWORD i, Err, Last, Variant;
    BOOL Ok;

    ZeroMemory(&Prompt, sizeof(Prompt));
    Prompt.cbSize = sizeof(Prompt);
    Prompt.dwPromptFlags = 0;

    for (i = 0; i < _countof(Flags); i++)
    {
        for (Variant = 0; Variant < 4; Variant++)
        {
            Blob.pbData = NULL;
            Blob.cbData = 0;
            Ok = CryptProtectData(&In, (Variant & 1) ? L"format row" : NULL, (Variant & 2) ? &Ent : NULL,
                                  NULL, (Variant == 3) ? &Prompt : NULL, Flags[i], &Blob);
            Err = GetLastError();
            if (Flags[i] & CRYPTPROTECT_CRED_SYNC)
            {
                /* Nothing to synchronise: no blob comes back, and certainly none of another format */
                ok(!Blob.pbData || IsLsaBlob(&Blob), "flags 0x%lx variant %lu: a blob of another format\n",
                   Flags[i], Variant);
                LocalFree(Blob.pbData);
                continue;
            }
            ok(Ok, "flags 0x%lx variant %lu: CryptProtectData failed: %lu\n", Flags[i], Variant, Err);
            if (!Ok)
                continue;
            ok(IsLsaBlob(&Blob), "flags 0x%lx variant %lu: the new blob is not one of the LSA\n", Flags[i], Variant);
            Last = 0xdeadbeef;
            Err = Unprotect(&Blob, (Variant & 2) ? EntropyBytes : NULL, (Variant & 2) ? sizeof(EntropyBytes) : 0,
                            Secret, sizeof(Secret), CRYPTPROTECT_VERIFY_PROTECTION, &Last);
            ok(Err == ERROR_SUCCESS && Last != (DWORD)CRYPT_I_NEW_PROTECTION_REQUIRED,
               "flags 0x%lx variant %lu: a current blob: %ld, last error 0x%lx\n", Flags[i], Variant, (LONG)Err, Last);
            LocalFree(Blob.pbData);
        }
    }

    /* A thread that only identifies its user: an error and no blob */
    if (ImpersonateSelf(SecurityIdentification))
    {
        Blob.pbData = NULL;
        Blob.cbData = 0;
        Ok = CryptProtectData(&In, NULL, &Ent, NULL, NULL, 0, &Blob);
        Err = GetLastError();
        RevertToSelf();
        ok(!Ok && Blob.pbData == NULL && Err == ERROR_BAD_IMPERSONATION_LEVEL,
           "identification level: %d, %lu, blob %p\n", Ok, Err, Blob.pbData);
        if (Ok)
            LocalFree(Blob.pbData);
    }
    else
    {
        skip("ImpersonateSelf(SecurityIdentification) failed: %lu\n", GetLastError());
    }

    /* The anonymous logon (impersonated at the impersonation level) gets ERROR_ACCESS_DENIED from both calls, also for
       a blob of the computer, and no blob; the thread works again after RevertToSelf */
    if (ImpersonateAnonymousToken(GetCurrentThread()))
    {
        DATA_BLOB Own = { 0, NULL }, Out = { 0, NULL };

        Ok = Protect(Secret, sizeof(Secret), NULL, TRUE, 0, &Own);
        RevertToSelf();
        if (!Ok)
            Ok = Protect(Secret, sizeof(Secret), NULL, TRUE, 0, &Own);  /* a blob of the caller, to open as anonymous */
        else
            ok(0, "anonymous: CryptProtectData succeeded\n");
        if (ImpersonateAnonymousToken(GetCurrentThread()))
        {
            Blob.pbData = NULL;
            Blob.cbData = 0;
            SetLastError(0xdeadbeef);
            Ok = CryptProtectData(&In, NULL, &Ent, NULL, NULL, 0, &Blob);
            Err = GetLastError();
            ok(!Ok && Err == ERROR_ACCESS_DENIED && Blob.pbData == NULL, "anonymous: %d, %lu, blob %p\n", Ok, Err,
               Blob.pbData);
            SetLastError(0xdeadbeef);
            Ok = CryptProtectData(&In, NULL, &Ent, NULL, NULL, CRYPTPROTECT_LOCAL_MACHINE, &Blob);
            Err = GetLastError();
            ok(!Ok && Err == ERROR_ACCESS_DENIED, "anonymous, CRYPTPROTECT_LOCAL_MACHINE: %d, %lu\n", Ok, Err);
            if (Own.pbData)
            {
                SetLastError(0xdeadbeef);
                Ok = CryptUnprotectData(&Own, NULL, &Ent, NULL, NULL, 0, &Out);
                Err = GetLastError();
                ok(!Ok && Err == ERROR_ACCESS_DENIED, "anonymous opening a blob: %d, %lu\n", Ok, Err);
                if (Ok)
                    LocalFree(Out.pbData);
            }
            RevertToSelf();
        }
        if (Own.pbData)
        {
            Err = Unprotect(&Own, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, NULL);
            ok(Err == ERROR_SUCCESS, "after RevertToSelf: %ld\n", (LONG)Err);
            LocalFree(Own.pbData);
        }
    }
    else
    {
        skip("ImpersonateAnonymousToken failed: %lu\n", GetLastError());
    }
}

/*
 * A blob of the format crypt32 made before the keys moved into the LSA, made by that code (crypt32 of fork main
 * 64dc00e117e, the "oldvector" mode of this test run there) for the throw-away user dpapitest1, of Secret with
 * EntropyBytes and no description. Such blobs keep opening for their user; every caller is told that the data should
 * be protected again, and a new blob of the data is one of the LSA.
 */
static const BYTE OldBlobOfA[] =
{
    0x01, 0x00, 0x00, 0x00, 0x57, 0x69, 0x6e, 0x65, 0x20, 0x43, 0x72, 0x79, 0x70, 0x74, 0x33, 0x32,
    0x20, 0x6f, 0x6b, 0x00, 0x01, 0x00, 0x00, 0x00, 0x57, 0x69, 0x6e, 0x65, 0x20, 0x43, 0x72, 0x79,
    0x70, 0x74, 0x33, 0x32, 0x20, 0x6f, 0x6b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x03, 0x66, 0x00, 0x00, 0xa8, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x57, 0x69,
    0x6e, 0x65, 0x20, 0x43, 0x72, 0x79, 0x70, 0x74, 0x33, 0x32, 0x20, 0x6f, 0x6b, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x04, 0x80, 0x00, 0x00, 0xa0, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0xf1, 0x70,
    0xe6, 0xeb, 0x3f, 0x47, 0xfa, 0x82, 0xb3, 0xd4, 0x55, 0xe9, 0x9d, 0xfc, 0x9f, 0xb2, 0x28, 0x00,
    0x00, 0x00, 0x32, 0xf7, 0xc9, 0x67, 0x50, 0x11, 0x1e, 0x20, 0x88, 0x94, 0xa7, 0xa1, 0xc2, 0x10,
    0x4a, 0xa5, 0x42, 0xd7, 0x73, 0xfe, 0x02, 0x86, 0xf8, 0xce, 0x78, 0x59, 0x7c, 0x07, 0xa4, 0xf1,
    0xd2, 0xf2, 0x0a, 0xb4, 0x5f, 0x7d, 0xa9, 0x28, 0x59, 0x9a, 0x14, 0x00, 0x00, 0x00, 0x5f, 0xc6,
    0x8a, 0x2d, 0x93, 0x5c, 0x49, 0xbe, 0x38, 0x3c, 0xb5, 0xcc, 0x7b, 0xba, 0x55, 0x16, 0x00, 0xa3,
    0xaf, 0x73,
};

static void TestOldFormat(void)
{
    DATA_BLOB Old = { sizeof(OldBlobOfA), (BYTE *)OldBlobOfA }, Again = { 0, NULL };
    WCHAR Password[32];
    HANDLE Token = NULL;
    DWORD Err, Last;
    BOOL Ok;

    if (sizeof(OldBlobOfA) < 64)
    {
        skip("no blob of the old format\n");
        return;
    }
    MakePassword(Password, _countof(Password));
    if (!AddUser(USER_A, Password))
    {
        skip("the test user cannot be created\n");
        goto cleanup;
    }
    Token = Logon(USER_A, Password);
    ok(Token != NULL, "logon of A failed: %lu\n", GetLastError());
    if (!Token || !ImpersonateLoggedOnUser(Token))
        goto cleanup;

    Last = 0;
    Err = Unprotect(&Old, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, &Last);
    ok(Err == ERROR_SUCCESS && Last == (DWORD)CRYPT_I_NEW_PROTECTION_REQUIRED,
       "a blob of the old format: %ld, last error 0x%lx\n", (LONG)Err, Last);
    Last = 0;
    Err = Unprotect(&Old, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), CRYPTPROTECT_VERIFY_PROTECTION, &Last);
    ok(Err == ERROR_SUCCESS && Last == (DWORD)CRYPT_I_NEW_PROTECTION_REQUIRED,
       "a blob of the old format with CRYPTPROTECT_VERIFY_PROTECTION: %ld, last error 0x%lx\n", (LONG)Err, Last);

    /* Protected again: a blob of the LSA, current */
    Ok = Protect(Secret, sizeof(Secret), NULL, TRUE, 0, &Again);
    ok(Ok && IsLsaBlob(&Again), "the data protected again: %d, %lu\n", Ok, GetLastError());
    if (Ok)
    {
        Last = 0xdeadbeef;
        Err = Unprotect(&Again, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret),
                        CRYPTPROTECT_VERIFY_PROTECTION, &Last);
        ok(Err == ERROR_SUCCESS && Last != (DWORD)CRYPT_I_NEW_PROTECTION_REQUIRED,
           "the data protected again: %ld, last error 0x%lx\n", (LONG)Err, Last);
    }
    RevertToSelf();

    /* The blob of the old format of A does not open for another user (the caller) */
    Err = Unprotect(&Old, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, NULL);
    ok(Err != ERROR_SUCCESS, "the caller opening A's blob of the old format: %ld\n", (LONG)Err);

cleanup:
    if (Token)
        CloseHandle(Token);
    LocalFree(Again.pbData);
    SecureZeroMemory(Password, sizeof(Password));
    DeleteUser(USER_A);
}

/* The modes of the rows across machines, systems and architectures: "write FILE [machine]" protects Secret with the
 * entropy (CRYPTPROTECT_LOCAL_MACHINE with "machine") into FILE, "read FILE" opens FILE and prints the outcome,
 * "oldvector FILE" makes a blob of throw-away user dpapitest1 (the source of OldBlobOfA where crypt32 made the old
 * format). One line on standard output each. */
static void ModeWrite(PCSTR FileName, BOOL Machine)
{
    DATA_BLOB Blob;
    HANDLE File;
    DWORD Written = 0;
    BOOL Ok;

    Ok = Protect(Secret, sizeof(Secret), NULL, TRUE, Machine ? CRYPTPROTECT_LOCAL_MACHINE : 0, &Blob);
    if (!Ok)
    {
        printf("DPAPI-ROW write failed %lu\n", GetLastError());
        return;
    }
    File = CreateFileA(FileName, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File != INVALID_HANDLE_VALUE)
    {
        WriteFile(File, Blob.pbData, Blob.cbData, &Written, NULL);
        CloseHandle(File);
    }
    printf("DPAPI-ROW write ok bytes=%lu written=%lu lsa=%d\n", Blob.cbData, Written, IsLsaBlob(&Blob));
    LocalFree(Blob.pbData);
}

static void ModeRead(PCSTR FileName)
{
    BYTE Buffer[4096];
    DATA_BLOB Blob = { 0, Buffer };
    HANDLE File;
    DWORD Err, Last = 0;

    File = CreateFileA(FileName, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE || !ReadFile(File, Buffer, sizeof(Buffer), &Blob.cbData, NULL))
    {
        printf("DPAPI-ROW read nofile %lu\n", GetLastError());
        if (File != INVALID_HANDLE_VALUE)
            CloseHandle(File);
        return;
    }
    CloseHandle(File);
    Err = Unprotect(&Blob, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), CRYPTPROTECT_VERIFY_PROTECTION,
                    &Last);
    printf("DPAPI-ROW read err=%ld (0x%lx) last=0x%lx lsa=%d bytes=%lu\n", (LONG)Err, Err,
           Err == ERROR_SUCCESS ? Last : 0, IsLsaBlob(&Blob), Blob.cbData);
}

static void ModeOldVector(PCSTR FileName)
{
    WCHAR Password[32];
    HANDLE Token;
    DATA_BLOB Blob = { 0, NULL };
    HANDLE File;
    DWORD Written = 0, i;
    BOOL Ok = FALSE;

    MakePassword(Password, _countof(Password));
    if (AddUser(USER_A, Password) && (Token = Logon(USER_A, Password)) != NULL)
    {
        if (ImpersonateLoggedOnUser(Token))
        {
            Ok = Protect(Secret, sizeof(Secret), NULL, TRUE, 0, &Blob);
            RevertToSelf();
        }
        CloseHandle(Token);
    }
    SecureZeroMemory(Password, sizeof(Password));
    DeleteUser(USER_A);
    if (!Ok)
    {
        printf("DPAPI-ROW oldvector failed %lu\n", GetLastError());
        return;
    }
    File = CreateFileA(FileName, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File != INVALID_HANDLE_VALUE)
    {
        WriteFile(File, Blob.pbData, Blob.cbData, &Written, NULL);
        CloseHandle(File);
    }
    printf("DPAPI-ROW oldvector bytes=%lu written=%lu lsa=%d\n", Blob.cbData, Written, IsLsaBlob(&Blob));
    for (i = 0; i < Blob.cbData; i++)
        printf("%s0x%02x,%s", (i % 16) ? " " : "    ", Blob.pbData[i], (i % 16 == 15 || i + 1 == Blob.cbData) ? "\n" : "");
    LocalFree(Blob.pbData);
}

/*
 * A damaged blob gives a clean error: every byte changed in turn, every shorter length, nothing at all. Never the
 * data, never a crash; the error is ERROR_INVALID_DATA (the blob was changed) or NTE_BAD_KEY_STATE (the changed bytes
 * name another user or key).
 */
static void TestDamaged(void)
{
    DATA_BLOB Blob, Copy;
    DWORD i, Err, Opened = 0, Unclean = 0, LastUnclean = 0;
    BOOL Ok;

    Ok = Protect(Secret, sizeof(Secret), L"damaged row", TRUE, 0, &Blob);
    ok(Ok, "CryptProtectData failed: %lu\n", GetLastError());
    if (!Ok)
        return;
    Copy.pbData = LocalAlloc(LMEM_FIXED, Blob.cbData);
    if (!Copy.pbData)
    {
        LocalFree(Blob.pbData);
        return;
    }

    for (i = 0; i < Blob.cbData * 2; i++)
    {
        memcpy(Copy.pbData, Blob.pbData, Blob.cbData);
        Copy.cbData = Blob.cbData;
        Copy.pbData[i / 2] ^= (i & 1) ? 0x80 : 0x01;
        Err = Unprotect(&Copy, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, NULL);
        if (Err == ERROR_SUCCESS || Err == (DWORD)-1)
            Opened++;
        else if (Err != ERROR_INVALID_DATA && Err != (DWORD)NTE_BAD_KEY_STATE)
            Unclean++, LastUnclean = Err;
    }
    for (i = 0; i < Blob.cbData; i++)
    {
        memcpy(Copy.pbData, Blob.pbData, Blob.cbData);
        Copy.cbData = i;
        Err = Unprotect(&Copy, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, NULL);
        if (Err == ERROR_SUCCESS || Err == (DWORD)-1)
            Opened++;
        else if (Err != ERROR_INVALID_DATA && Err != (DWORD)NTE_BAD_KEY_STATE)
            Unclean++, LastUnclean = Err;
    }
    ok(Opened == 0, "%lu damaged blobs opened\n", Opened);
    ok(Unclean == 0, "%lu damaged blobs gave another error (last %lu, 0x%lx)\n", Unclean, LastUnclean, LastUnclean);

    /* The blob itself still opens */
    Err = Unprotect(&Blob, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, NULL);
    ok(Err == ERROR_SUCCESS, "the blob after the damaged ones: %ld\n", (LONG)Err);
    LocalFree(Copy.pbData);
    LocalFree(Blob.pbData);
}

/* The entropy: a blob opens only with the entropy it was made with; no entropy and an empty one are the same */
static void TestEntropy(void)
{
    DATA_BLOB In = { sizeof(Secret), (BYTE *)Secret }, Empty = { 0, EntropyBytes }, Blob;
    DWORD Err;

    if (!CryptProtectData(&In, NULL, NULL, NULL, NULL, 0, &Blob))
    {
        ok(0, "CryptProtectData without entropy failed: %lu\n", GetLastError());
        return;
    }
    Err = Unprotect(&Blob, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, NULL);
    ok(Err == ERROR_INVALID_DATA, "a blob without entropy opened with one: %ld\n", (LONG)Err);
    Err = Unprotect(&Blob, EntropyBytes, 0, Secret, sizeof(Secret), 0, NULL);
    ok(Err == ERROR_SUCCESS, "a blob without entropy opened with an empty one: %ld\n", (LONG)Err);
    Err = Unprotect(&Blob, NULL, 0, Secret, sizeof(Secret), 0, NULL);
    ok(Err == ERROR_SUCCESS, "a blob without entropy: %ld\n", (LONG)Err);
    LocalFree(Blob.pbData);

    if (!CryptProtectData(&In, NULL, &Empty, NULL, NULL, 0, &Blob))
    {
        ok(0, "CryptProtectData with an empty entropy failed: %lu\n", GetLastError());
        return;
    }
    Err = Unprotect(&Blob, NULL, 0, Secret, sizeof(Secret), 0, NULL);
    ok(Err == ERROR_SUCCESS, "a blob with an empty entropy opened without one: %ld\n", (LONG)Err);
    Err = Unprotect(&Blob, WrongEntropyBytes, sizeof(WrongEntropyBytes), Secret, sizeof(Secret), 0, NULL);
    ok(Err == ERROR_INVALID_DATA, "a blob with an empty entropy opened with another: %ld\n", (LONG)Err);
    LocalFree(Blob.pbData);
}

/* Runs a protect / unprotect row while the thread impersonates Token (an impersonation token); Blob: a blob of the
 * same user made outside, to open there */
static void RowImpersonating(HANDLE Token, PCSTR Name, const DATA_BLOB *Blob)
{
    DATA_BLOB Own = { 0, NULL };
    DWORD Err;
    BOOL Ok;

    if (!SetThreadToken(NULL, Token))
    {
        skip("%s: SetThreadToken failed: %lu\n", Name, GetLastError());
        return;
    }
    Ok = Protect(Secret2, sizeof(Secret2), NULL, TRUE, 0, &Own);
    ok(Ok, "%s: CryptProtectData failed: %lu (0x%lx)\n", Name, GetLastError(), GetLastError());
    Err = Unprotect(Blob, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, NULL);
    ok(Err == ERROR_SUCCESS, "%s: a blob of the same user made outside: %ld (0x%lx)\n", Name, (LONG)Err, Err);
    if (Ok)
    {
        Err = Unprotect(&Own, EntropyBytes, sizeof(EntropyBytes), Secret2, sizeof(Secret2), 0, NULL);
        ok(Err == ERROR_SUCCESS, "%s: its own blob: %ld (0x%lx)\n", Name, (LONG)Err, Err);
    }
    RevertToSelf();
    if (Ok)
    {
        Err = Unprotect(&Own, EntropyBytes, sizeof(EntropyBytes), Secret2, sizeof(Secret2), 0, NULL);
        ok(Err == ERROR_SUCCESS, "%s: its blob opened outside: %ld (0x%lx)\n", Name, (LONG)Err, Err);
        LocalFree(Own.pbData);
    }
}

/* The outcome of one call for an exit code: 0 done, else its error (0x7ffe: it failed and still gave something) */
static DWORD Outcome(BOOL Ok, DWORD Err, const DATA_BLOB *Out)
{
    if (Ok)
        return 0;
    if (Out->pbData != NULL || Out->cbData != 0)
        return 0x7ffe;
    return Err & 0x7fff;
}

/* Child "acchild FILE" (in an AppContainer): protects, then opens the blob in FILE; exit code: the outcome of the
   protection | the outcome of the opening << 16 */
static DWORD ChildAppContainer(PCSTR FileName)
{
    BYTE Buffer[4096];
    DATA_BLOB Blob = { 0, NULL }, Old = { 0, Buffer }, Out = { 0, NULL }, Ent = { sizeof(EntropyBytes), EntropyBytes };
    DWORD P, U;
    HANDLE File;
    BOOL Ok;

    Ok = Protect(Secret, sizeof(Secret), NULL, TRUE, 0, &Blob);
    P = Outcome(Ok, GetLastError(), &Blob);
    LocalFree(Blob.pbData);
    File = CreateFileA(FileName, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE || !ReadFile(File, Buffer, sizeof(Buffer), &Old.cbData, NULL))
        return P | (0x7ffd << 16);
    CloseHandle(File);
    Ok = CryptUnprotectData(&Old, NULL, &Ent, NULL, NULL, 0, &Out);
    U = Outcome(Ok, GetLastError(), &Out);
    LocalFree(Out.pbData);
    return P | (U << 16);
}

/* Child "anonfirst": the process's very first call is made as the anonymous logon, the next one after RevertToSelf;
   exit code: the outcome of the first | the outcome of the second << 16 */
static DWORD ChildAnonymousFirst(void)
{
    DATA_BLOB Blob = { 0, NULL };
    DWORD First = 0x7ffd, Second;
    BOOL Ok;

    if (ImpersonateAnonymousToken(GetCurrentThread()))
    {
        Ok = Protect(Secret, sizeof(Secret), NULL, TRUE, 0, &Blob);
        First = Outcome(Ok, GetLastError(), &Blob);
        LocalFree(Blob.pbData);
        RevertToSelf();
    }
    Ok = Protect(Secret, sizeof(Secret), NULL, TRUE, 0, &Blob);
    Second = Outcome(Ok, GetLastError(), &Blob);
    LocalFree(Blob.pbData);
    return First | (Second << 16);
}

/* Runs this program with Arguments (with Token when not NULL); its exit code, and the time it ran */
static DWORD RunChild(HANDLE Token, PCSTR Exe, PCSTR Arguments, DWORD *Elapsed)
{
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    char CommandLine[2 * MAX_PATH];
    DWORD Code = 0xdead, Start = GetTickCount();
    BOOL Ok;

    StringCbPrintfA(CommandLine, sizeof(CommandLine), "\"%s\" ProtectDataKeys %s", Exe, Arguments);
    Ok = Token ? CreateProcessAsUserA(Token, Exe, CommandLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Si, &Pi)
               : CreateProcessA(Exe, CommandLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Si, &Pi);
    if (!Ok)
    {
        *Elapsed = 0;
        return 0xdeadbeef;
    }
    if (WaitForSingleObject(Pi.hProcess, 60000) == WAIT_OBJECT_0)
        GetExitCodeProcess(Pi.hProcess, &Code);
    else
        TerminateProcess(Pi.hProcess, 0xdead);
    *Elapsed = GetTickCount() - Start;
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    return Code;
}

/*
 * A process in an AppContainer (a primary lowbox token of the caller): on Windows both calls work there (same user,
 * same keys). Here such a process cannot connect to the LSA yet (a known limit): both calls must then fail at once
 * with ERROR_ACCESS_DENIED and give nothing, never a blob of another format. A process whose very first call is made
 * as the anonymous logon gets ERROR_ACCESS_DENIED and works after RevertToSelf.
 */
static void TestProcesses(HANDLE Lowbox)
{
    char Exe[MAX_PATH], Dir[MAX_PATH], Copy[MAX_PATH], BlobFile[MAX_PATH], Arguments[MAX_PATH + 16];
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    PSECURITY_DESCRIPTOR Sd = NULL;
    HANDLE Primary = NULL, File;
    DATA_BLOB Blob = { 0, NULL };
    DWORD Code, Elapsed, Written;

    GetModuleFileNameA(NULL, Exe, sizeof(Exe));
    Code = RunChild(NULL, Exe, "anonfirst", &Elapsed);
    ok(Code == ERROR_ACCESS_DENIED, "a process whose first call is anonymous: 0x%lx (first %lu, then %lu)\n", Code,
       Code & 0xffff, Code >> 16);

    if (!Lowbox || !DuplicateTokenEx(Lowbox, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Primary))
    {
        skip("no primary lowbox token: %lu\n", GetLastError());
        return;
    }
    /* The program and a blob of the caller where a process in an AppContainer may read them */
    GetEnvironmentVariableA("SystemDrive", Dir, sizeof(Dir));
    StringCbCatA(Dir, sizeof(Dir), "\\crypt32_apitest_acc");
    StringCbPrintfA(Copy, sizeof(Copy), "%s\\crypt32_apitest.exe", Dir);
    StringCbPrintfA(BlobFile, sizeof(BlobFile), "%s\\blob.bin", Dir);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(
            "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;OW)(A;OICI;GRGX;;;WD)(A;OICI;GRGX;;;AC)", SDDL_REVISION_1,
            &Sd, NULL))
    {
        skip("no security descriptor: %lu\n", GetLastError());
        CloseHandle(Primary);
        return;
    }
    Sa.lpSecurityDescriptor = Sd;
    DeleteFileA(Copy);
    DeleteFileA(BlobFile);
    RemoveDirectoryA(Dir);
    if ((!CreateDirectoryA(Dir, &Sa) && GetLastError() != ERROR_ALREADY_EXISTS) || !CopyFileA(Exe, Copy, FALSE) ||
        !Protect(Secret, sizeof(Secret), NULL, TRUE, 0, &Blob))
    {
        skip("the AppContainer process cannot be set up: %lu\n", GetLastError());
        goto done;
    }
    File = CreateFileA(BlobFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File != INVALID_HANDLE_VALUE)
    {
        WriteFile(File, Blob.pbData, Blob.cbData, &Written, NULL);
        CloseHandle(File);
    }

    StringCbPrintfA(Arguments, sizeof(Arguments), "acchild \"%s\"", BlobFile);
    Code = RunChild(Primary, Copy, Arguments, &Elapsed);
    ok(Code != 0xdeadbeef && Code != 0xdead, "the AppContainer process did not run or end: 0x%lx (%lu)\n", Code,
       GetLastError());
    todo_ros ok(Code == 0, "in an AppContainer process: protect %lu, open %lu\n", Code & 0xffff, Code >> 16);
    ok(Code == 0 || ((Code & 0xffff) == ERROR_ACCESS_DENIED && (Code >> 16) == ERROR_ACCESS_DENIED && Elapsed < 10000),
       "in an AppContainer process, not a clean failure: protect %lu, open %lu, %lu ms\n", Code & 0xffff, Code >> 16,
       Elapsed);

done:
    LocalFree(Blob.pbData);
    DeleteFileA(Copy);
    DeleteFileA(BlobFile);
    RemoveDirectoryA(Dir);
    LocalFree(Sd);
    CloseHandle(Primary);
}

/*
 * Callers of the same user at a low integrity level and in an AppContainer (lowbox token) are judged by the user of
 * the token, as every caller: they protect and open the user's data. The AppContainer caller also connects to the LSA
 * itself (a process of its own has no connection made outside).
 */
static void TestRestrictedCallers(void)
{
    typedef NTSTATUS (NTAPI *PFN_CreateLowBox)(PHANDLE, HANDLE, ACCESS_MASK, PVOID, PSID, ULONG,
                                               PSID_AND_ATTRIBUTES, ULONG, HANDLE *);
    typedef NTSTATUS (NTAPI *PFN_ConnectUntrusted)(PHANDLE);
    PFN_CreateLowBox pNtCreateLowBoxToken =
        (PFN_CreateLowBox)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateLowBoxToken");
    PFN_ConnectUntrusted pLsaConnectUntrusted =
        (PFN_ConnectUntrusted)GetProcAddress(LoadLibraryW(L"secur32.dll"), "LsaConnectUntrusted");
    TOKEN_MANDATORY_LABEL Label;
    DATA_BLOB Blob;
    HANDLE Process = NULL, Plain = NULL, Low = NULL, Lowbox = NULL, LowboxImp = NULL, Lsa;
    PSID LowSid = NULL, Package = NULL;
    NTSTATUS Status;

    if (!Protect(Secret, sizeof(Secret), NULL, TRUE, 0, &Blob))
    {
        ok(0, "CryptProtectData failed: %lu\n", GetLastError());
        return;
    }
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Process) ||
        !DuplicateTokenEx(Process, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Plain))
    {
        skip("no impersonation token: %lu\n", GetLastError());
        goto done;
    }

    /* Low integrity */
    if (DuplicateTokenEx(Process, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Low) &&
        ConvertStringSidToSidW(L"S-1-16-4096", &LowSid))
    {
        Label.Label.Sid = LowSid;
        Label.Label.Attributes = SE_GROUP_INTEGRITY;
        if (SetTokenInformation(Low, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(LowSid)))
            RowImpersonating(Low, "low integrity", &Blob);
        else
            skip("the integrity level cannot be set: %lu\n", GetLastError());
    }
    else
    {
        skip("no low integrity token: %lu\n", GetLastError());
    }

    /* AppContainer */
    if (!pNtCreateLowBoxToken || !ConvertStringSidToSidW(L"S-1-15-2-1-2-3-4-5-6-7", &Package))
    {
        skip("NtCreateLowBoxToken is not available\n");
        goto done;
    }
    Status = pNtCreateLowBoxToken(&Lowbox, Plain, TOKEN_ALL_ACCESS, NULL, Package, 0, NULL, 0, NULL);
    ok(Status == STATUS_SUCCESS, "NtCreateLowBoxToken returned 0x%lx\n", Status);
    if (Status != STATUS_SUCCESS)
        goto done;
    if (!DuplicateTokenEx(Lowbox, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &LowboxImp))
    {
        skip("the lowbox token cannot be duplicated: %lu\n", GetLastError());
        goto done;
    }
    RowImpersonating(LowboxImp, "AppContainer", &Blob);

    /* A process of its own in an AppContainer has to connect to the LSA itself. It cannot yet: the event the client
       waits for and the authentication port admit no AppContainer token, so CryptProtectData fails in such a process
       (a known limit of this change, see the release notes) */
    if (pLsaConnectUntrusted && SetThreadToken(NULL, LowboxImp))
    {
        Status = pLsaConnectUntrusted(&Lsa);
        RevertToSelf();
        todo_ros ok(Status == STATUS_SUCCESS, "an AppContainer caller cannot connect to the LSA: 0x%lx\n", Status);
        if (Status == STATUS_SUCCESS)
            CloseHandle(Lsa);
    }

done:
    TestProcesses(Lowbox);
    if (LowboxImp)
        CloseHandle(LowboxImp);
    if (Lowbox)
        CloseHandle(Lowbox);
    if (Low)
        CloseHandle(Low);
    if (Plain)
        CloseHandle(Plain);
    if (Process)
        CloseHandle(Process);
    LocalFree(LowSid);
    LocalFree(Package);
    LocalFree(Blob.pbData);
}

/* Unprotect as the user of Token */
static DWORD UnprotectAs(HANDLE Token, const DATA_BLOB *Blob, const BYTE *Data, DWORD Size)
{
    DWORD Err;

    if (!ImpersonateLoggedOnUser(Token))
        return GetLastError();
    Err = Unprotect(Blob, EntropyBytes, sizeof(EntropyBytes), Data, Size, 0, NULL);
    RevertToSelf();
    return Err;
}

/* Waits until a fresh logon of the user no longer opens the blob (the logon sessions that held its key ended) */
static DWORD WaitUnreadable(PCWSTR User, PCWSTR Password, const DATA_BLOB *Blob, const BYTE *Data, DWORD Size)
{
    DWORD Err = ERROR_SUCCESS, Waited;
    HANDLE Token;

    for (Waited = 0; Waited <= 20000; Waited += 500)
    {
        Token = Logon(User, Password);
        if (!Token)
            return GetLastError();
        Err = UnprotectAs(Token, Blob, Data, Size);
        CloseHandle(Token);
        if (Err != ERROR_SUCCESS)
            break;
        Sleep(500);
    }
    return Err;
}

/* The rows of two users with passwords */
static void TestUsers(void)
{
    WCHAR PasswordA[32], PasswordA2[32], PasswordReset[32], PasswordB[32];
    DATA_BLOB BlobA = { 0, NULL }, BlobB;
    HANDLE TokenA = NULL, TokenB = NULL;
    DWORD Err;
    BOOL Ok;

    MakePassword(PasswordA, _countof(PasswordA));
    MakePassword(PasswordA2, _countof(PasswordA2));
    MakePassword(PasswordReset, _countof(PasswordReset));
    MakePassword(PasswordB, _countof(PasswordB));

    if (!AddUser(USER_A, PasswordA) || !AddUser(USER_B, PasswordB))
    {
        skip("the test users cannot be created\n");
        goto cleanup;
    }

    /* A blob of A */
    TokenA = Logon(USER_A, PasswordA);
    ok(TokenA != NULL, "logon of A failed: %lu\n", GetLastError());
    if (!TokenA || !ImpersonateLoggedOnUser(TokenA))
        goto cleanup;
    Ok = Protect(Secret, sizeof(Secret), NULL, TRUE, 0, &BlobA);
    RevertToSelf();
    ok(Ok, "CryptProtectData as A failed: %lu\n", GetLastError());
    if (!Ok)
        goto cleanup;
    Err = UnprotectAs(TokenA, &BlobA, Secret, sizeof(Secret));
    ok(Err == ERROR_SUCCESS, "A cannot open his blob: %ld\n", (LONG)Err);

    /* B cannot open it; B's own blob opens for B */
    TokenB = Logon(USER_B, PasswordB);
    ok(TokenB != NULL, "logon of B failed: %lu\n", GetLastError());
    if (TokenB)
    {
        Err = UnprotectAs(TokenB, &BlobA, Secret, sizeof(Secret));
        ok(Err == (DWORD)NTE_BAD_KEY_STATE, "B opening A's blob: %ld (0x%lx)\n", (LONG)Err, Err);
        if (ImpersonateLoggedOnUser(TokenB))
        {
            Ok = Protect(Secret2, sizeof(Secret2), NULL, TRUE, 0, &BlobB);
            RevertToSelf();
            ok(Ok, "CryptProtectData as B failed: %lu\n", GetLastError());
            if (Ok)
            {
                Err = UnprotectAs(TokenB, &BlobB, Secret2, sizeof(Secret2));
                ok(Err == ERROR_SUCCESS, "B cannot open his blob: %ld\n", (LONG)Err);
                Err = UnprotectAs(TokenA, &BlobB, Secret2, sizeof(Secret2));
                ok(Err == (DWORD)NTE_BAD_KEY_STATE, "A opening B's blob: %ld (0x%lx)\n", (LONG)Err, Err);
                LocalFree(BlobB.pbData);
            }
        }
        CloseHandle(TokenB);
        TokenB = NULL;
    }
    /* Neither can the caller of this test (another user, an administrator) */
    Err = Unprotect(&BlobA, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, NULL);
    ok(Err == (DWORD)NTE_BAD_KEY_STATE, "the administrator opening A's blob: %ld (0x%lx)\n", (LONG)Err, Err);
    CloseHandle(TokenA);
    TokenA = NULL;

    /* A changes his password with the old one: the blob still opens after a logon with the new one */
    Err = NetUserChangePassword(NULL, USER_A, PasswordA, PasswordA2);
    ok(Err == NERR_Success, "NetUserChangePassword failed: %lu\n", Err);
    TokenA = Logon(USER_A, PasswordA2);
    ok(TokenA != NULL, "logon of A with the new password failed: %lu\n", GetLastError());
    if (TokenA)
    {
        Err = UnprotectAs(TokenA, &BlobA, Secret, sizeof(Secret));
        ok(Err == ERROR_SUCCESS, "after a change of the password the blob does not open: %ld\n", (LONG)Err);
        CloseHandle(TokenA);
        TokenA = NULL;
    }

    /* An administrator sets a password: the blob does not open with it (once the logons that opened it ended) */
    ok(ResetPassword(USER_A, PasswordReset), "the password of A cannot be set\n");
    Err = WaitUnreadable(USER_A, PasswordReset, &BlobA, Secret, sizeof(Secret));
    ok(Err == (DWORD)NTE_BAD_KEY_STATE, "after a password set by an administrator: %ld (0x%lx)\n", (LONG)Err, Err);

    /* With the new password A protects again */
    TokenA = Logon(USER_A, PasswordReset);
    if (TokenA && ImpersonateLoggedOnUser(TokenA))
    {
        Ok = Protect(Secret2, sizeof(Secret2), NULL, TRUE, 0, &BlobB);
        RevertToSelf();
        ok(Ok, "CryptProtectData after the reset failed: %lu\n", GetLastError());
        if (Ok)
        {
            Err = UnprotectAs(TokenA, &BlobB, Secret2, sizeof(Secret2));
            ok(Err == ERROR_SUCCESS, "the blob made after the reset does not open: %ld\n", (LONG)Err);
            LocalFree(BlobB.pbData);
        }
    }
    if (TokenA)
    {
        CloseHandle(TokenA);
        TokenA = NULL;
    }

    /* The password the old key knows is set again: the first blob opens again (the old key was kept) */
    ok(ResetPassword(USER_A, PasswordA2), "the password of A cannot be set back\n");
    TokenA = Logon(USER_A, PasswordA2);
    ok(TokenA != NULL, "logon of A with the old password failed: %lu\n", GetLastError());
    if (TokenA)
    {
        Err = UnprotectAs(TokenA, &BlobA, Secret, sizeof(Secret));
        ok(Err == ERROR_SUCCESS, "the old password set again does not open the blob: %ld\n", (LONG)Err);
        CloseHandle(TokenA);
        TokenA = NULL;
    }

cleanup:
    if (TokenA)
        CloseHandle(TokenA);
    LocalFree(BlobA.pbData);
    SecureZeroMemory(PasswordA, sizeof(PasswordA));
    SecureZeroMemory(PasswordA2, sizeof(PasswordA2));
    SecureZeroMemory(PasswordReset, sizeof(PasswordReset));
    SecureZeroMemory(PasswordB, sizeof(PasswordB));
    DeleteUser(USER_A);
    DeleteUser(USER_B);
}

#define USER_D          L"dpapitest4"
#define USER_E          L"dpapitest5"

/* Protects Data as the user of Token */
static BOOL ProtectAs(HANDLE Token, const BYTE *Data, DWORD Size, DWORD Flags, DATA_BLOB *Blob)
{
    BOOL Ok;

    Blob->pbData = NULL;
    Blob->cbData = 0;
    if (!ImpersonateLoggedOnUser(Token))
        return FALSE;
    Ok = Protect(Data, Size, NULL, TRUE, Flags, Blob);
    RevertToSelf();
    return Ok;
}

/* The SID of the user of Token (LocalFree) */
static PSID TokenSid(HANDLE Token)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD Size;
    PSID Sid;

    if (!GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Size))
        return NULL;
    Size = GetLengthSid(((TOKEN_USER *)Buffer)->User.Sid);
    Sid = LocalAlloc(LMEM_FIXED, Size);
    if (Sid)
        CopySid(Size, Sid, ((TOKEN_USER *)Buffer)->User.Sid);
    return Sid;
}

/*
 * Two throw-away users D and E. A blob of the computer (CRYPTPROTECT_LOCAL_MACHINE) made by D opens for E and for the
 * caller; a blob of D whose user is rewritten to E opens neither for E nor for D. D logged on in two sessions: both
 * open what the other made, and the keys stay while one of them lives, even when the password was set anew meanwhile.
 */
static void TestMoreUsers(void)
{
    WCHAR PasswordD[32], PasswordE[32], PasswordReset[32];
    DATA_BLOB BlobD = { 0, NULL }, BlobM = { 0, NULL }, Blob2 = { 0, NULL }, Moved;
    HANDLE TokenD1 = NULL, TokenD2 = NULL, TokenE = NULL;
    PSID SidE = NULL;
    DWORD Err, SidLength;

    MakePassword(PasswordD, _countof(PasswordD));
    MakePassword(PasswordE, _countof(PasswordE));
    MakePassword(PasswordReset, _countof(PasswordReset));
    Moved.pbData = NULL;
    if (!AddUser(USER_D, PasswordD) || !AddUser(USER_E, PasswordE))
    {
        skip("the test users cannot be created\n");
        goto cleanup;
    }
    TokenD1 = Logon(USER_D, PasswordD);
    TokenD2 = Logon(USER_D, PasswordD);
    TokenE = Logon(USER_E, PasswordE);
    ok(TokenD1 && TokenD2 && TokenE, "logons failed: %lu\n", GetLastError());
    if (!TokenD1 || !TokenD2 || !TokenE)
        goto cleanup;
    if (!ProtectAs(TokenD1, Secret, sizeof(Secret), 0, &BlobD) ||
        !ProtectAs(TokenD1, Secret, sizeof(Secret), CRYPTPROTECT_LOCAL_MACHINE, &BlobM) ||
        !ProtectAs(TokenD2, Secret2, sizeof(Secret2), 0, &Blob2))
    {
        ok(0, "CryptProtectData as D failed: %lu\n", GetLastError());
        goto cleanup;
    }

    /* A blob of the computer opens for every user of the computer */
    Err = UnprotectAs(TokenE, &BlobM, Secret, sizeof(Secret));
    ok(Err == ERROR_SUCCESS, "E opening D's blob of the computer: %ld (0x%lx)\n", (LONG)Err, Err);
    Err = Unprotect(&BlobM, EntropyBytes, sizeof(EntropyBytes), Secret, sizeof(Secret), 0, NULL);
    ok(Err == ERROR_SUCCESS, "the caller opening D's blob of the computer: %ld (0x%lx)\n", (LONG)Err, Err);

    /* A blob of D moved to E (its user rewritten to E) opens for nobody */
    SidE = TokenSid(TokenE);
    Moved.cbData = BlobD.cbData;
    Moved.pbData = LocalAlloc(LMEM_FIXED, BlobD.cbData);
    if (SidE && Moved.pbData && BlobD.cbData > 32)
    {
        memcpy(Moved.pbData, BlobD.pbData, BlobD.cbData);
        memcpy(&SidLength, Moved.pbData + 24, sizeof(SidLength));
        if (SidLength == GetLengthSid(SidE) && 28 + SidLength <= Moved.cbData)
        {
            memcpy(Moved.pbData + 28, SidE, SidLength);
            Err = UnprotectAs(TokenE, &Moved, Secret, sizeof(Secret));
            ok(Err == (DWORD)NTE_BAD_KEY_STATE || Err == ERROR_INVALID_DATA,
               "E opening D's blob rewritten to E: %ld (0x%lx)\n", (LONG)Err, Err);
            Err = UnprotectAs(TokenD1, &Moved, Secret, sizeof(Secret));
            ok(Err == (DWORD)NTE_BAD_KEY_STATE || Err == ERROR_INVALID_DATA,
               "D opening his blob rewritten to E: %ld (0x%lx)\n", (LONG)Err, Err);
        }
        else
        {
            skip("the SIDs of D and E differ in length\n");
        }
    }
    Err = UnprotectAs(TokenE, &BlobD, Secret, sizeof(Secret));
    ok(Err == (DWORD)NTE_BAD_KEY_STATE, "E opening D's blob: %ld (0x%lx)\n", (LONG)Err, Err);

    /* Two sessions of D: each opens what the other made */
    Err = UnprotectAs(TokenD2, &BlobD, Secret, sizeof(Secret));
    ok(Err == ERROR_SUCCESS, "D's second session opening the blob of the first: %ld (0x%lx)\n", (LONG)Err, Err);
    Err = UnprotectAs(TokenD1, &Blob2, Secret2, sizeof(Secret2));
    ok(Err == ERROR_SUCCESS, "D's first session opening the blob of the second: %ld (0x%lx)\n", (LONG)Err, Err);

    /* The first session ends and an administrator sets a new password: the second session still has the key */
    CloseHandle(TokenD1);
    TokenD1 = NULL;
    ok(ResetPassword(USER_D, PasswordReset), "the password of D cannot be set\n");
    Err = UnprotectAs(TokenD2, &BlobD, Secret, sizeof(Secret));
    ok(Err == ERROR_SUCCESS, "D's remaining session after the first ended: %ld (0x%lx)\n", (LONG)Err, Err);

    /* Once no session of D that opened the key is left, the new password does not open it */
    CloseHandle(TokenD2);
    TokenD2 = NULL;
    Err = WaitUnreadable(USER_D, PasswordReset, &BlobD, Secret, sizeof(Secret));
    ok(Err == (DWORD)NTE_BAD_KEY_STATE, "after D's sessions ended, the new password: %ld (0x%lx)\n", (LONG)Err, Err);

cleanup:
    if (TokenD1)
        CloseHandle(TokenD1);
    if (TokenD2)
        CloseHandle(TokenD2);
    if (TokenE)
        CloseHandle(TokenE);
    LocalFree(SidE);
    LocalFree(Moved.pbData);
    LocalFree(BlobD.pbData);
    LocalFree(BlobM.pbData);
    LocalFree(Blob2.pbData);
    SecureZeroMemory(PasswordD, sizeof(PasswordD));
    SecureZeroMemory(PasswordE, sizeof(PasswordE));
    SecureZeroMemory(PasswordReset, sizeof(PasswordReset));
    DeleteUser(USER_D);
    DeleteUser(USER_E);
}

#define USER_C          L"dpapitest3"
#define RECORD_KEYS     64      /* the keys a user's record holds at most */

/* The outcome of a logon with Password: what CryptUnprotectData of Blob gives (ERROR_SUCCESS: the data came back) */
static DWORD OpenAfterLogon(PCWSTR User, PCWSTR Password, const DATA_BLOB *Blob, const BYTE *Data, DWORD Size)
{
    HANDLE Token;
    DWORD Err;

    Token = Logon(User, Password);
    if (!Token)
        return GetLastError();
    Err = UnprotectAs(Token, Blob, Data, Size);
    CloseHandle(Token);
    return Err;
}

/*
 * No key of a user is dropped. Every password set by an administrator that opens none of the user's keys gives the
 * user a new key at the next logon; after more of them than the record held before (eight keys), the first password
 * set again opens the first blob, and a password in between opens its blob. With Resets >= RECORD_KEYS the record is
 * full: the logon still succeeds, the user cannot protect data (no key is dropped for a new one), and a password that
 * opens a key makes the user's data protection work again.
 */
static void TestResets(DWORD Resets)
{
    WCHAR (*Passwords)[32];
    DATA_BLOB *Blobs;
    HANDLE Token;
    DWORD Err, i, Middle = Resets / 2;
    BOOL Ok;

    Passwords = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (Resets + 1) * sizeof(*Passwords));
    Blobs = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (Resets + 1) * sizeof(*Blobs));
    if (!Passwords || !Blobs)
    {
        skip("no memory\n");
        goto cleanup;
    }
    for (i = 0; i <= Resets; i++)
        MakePassword(Passwords[i], _countof(Passwords[i]));
    if (!AddUser(USER_C, Passwords[0]))
    {
        skip("the test user cannot be created\n");
        goto cleanup;
    }

    for (i = 0; i <= Resets; i++)
    {
        if (i > 0 && !ResetPassword(USER_C, Passwords[i]))
        {
            ok(0, "the password cannot be set (%lu)\n", i);
            goto cleanup;
        }
        Token = Logon(USER_C, Passwords[i]);
        ok(Token != NULL, "logon after %lu passwords set by an administrator failed: %lu\n", i, GetLastError());
        if (!Token)
            goto cleanup;
        Ok = ProtectAs(Token, Secret, sizeof(Secret), 0, &Blobs[i]);
        Err = Ok ? ERROR_SUCCESS : GetLastError();
        CloseHandle(Token);
        if (i < RECORD_KEYS)
        {
            ok(Ok, "CryptProtectData after %lu passwords set by an administrator failed: %lu (0x%lx)\n", i, Err, Err);
            if (!Ok)
                goto cleanup;
        }
        else
        {
            /* The record is full: no key is dropped for a new one */
            ok(!Ok && Err == (DWORD)NTE_BAD_KEY_STATE, "CryptProtectData with a full record: %d, %lu (0x%lx)\n",
               Ok, Err, Err);
        }
    }

    /* The first password again: the first key is still there (and becomes the current one) */
    ok(ResetPassword(USER_C, Passwords[0]), "the first password cannot be set again\n");
    Err = OpenAfterLogon(USER_C, Passwords[0], &Blobs[0], Secret, sizeof(Secret));
    ok(Err == ERROR_SUCCESS, "after %lu passwords set by an administrator the first password does not open the first "
       "blob: %ld (0x%lx)\n", Resets, (LONG)Err, Err);
    Token = Logon(USER_C, Passwords[0]);
    if (Token)
    {
        DATA_BLOB Again;

        Ok = ProtectAs(Token, Secret2, sizeof(Secret2), 0, &Again);
        ok(Ok, "CryptProtectData with the first password set again failed: %lu\n", GetLastError());
        if (Ok)
        {
            Err = UnprotectAs(Token, &Again, Secret2, sizeof(Secret2));
            ok(Err == ERROR_SUCCESS, "the blob made with the first password set again: %ld\n", (LONG)Err);
            LocalFree(Again.pbData);
        }
        CloseHandle(Token);
    }

    /* A password in between opens its blob */
    ok(ResetPassword(USER_C, Passwords[Middle]), "the password %lu cannot be set again\n", Middle);
    Err = OpenAfterLogon(USER_C, Passwords[Middle], &Blobs[Middle], Secret, sizeof(Secret));
    ok(Err == ERROR_SUCCESS, "the password %lu set again does not open its blob: %ld (0x%lx)\n", Middle, (LONG)Err, Err);

cleanup:
    if (Blobs)
    {
        for (i = 0; i <= Resets; i++)
            LocalFree(Blobs[i].pbData);
        HeapFree(GetProcessHeap(), 0, Blobs);
    }
    if (Passwords)
    {
        SecureZeroMemory(Passwords, (Resets + 1) * sizeof(*Passwords));
        HeapFree(GetProcessHeap(), 0, Passwords);
    }
    DeleteUser(USER_C);
}

/*
 * A virtual account (NT SERVICE\<the service of this test>) is logged on without a check of a password: only a caller
 * with SeTcbPrivilege may do it, and a password it gives proves nothing. A logon given a password must not put the
 * account's keys under that password: a blob made in it opens in the account's logons without a password (the ones
 * the service controller makes) also after the first logon has ended. Run in a service of this test (LocalSystem);
 * the result is one line in a file.
 */
static WCHAR ServiceName[64];
static WCHAR ResultFile[MAX_PATH];
static SERVICE_STATUS_HANDLE StatusHandle;

/* Removes the data protection record of the account of Token (as SYSTEM) */
static void DeleteRecordOf(HANDLE Token)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    WCHAR SecretName[128];
    LSA_OBJECT_ATTRIBUTES Attributes;
    LSA_UNICODE_STRING Key;
    LSA_HANDLE Policy;
    LPWSTR SidString;
    DWORD Size;

    if (!GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Size) ||
        !ConvertSidToStringSidW(((TOKEN_USER *)Buffer)->User.Sid, &SidString))
        return;
    StringCchPrintfW(SecretName, _countof(SecretName), L"L$NitroDpapi_%s", SidString);
    LocalFree(SidString);
    ZeroMemory(&Attributes, sizeof(Attributes));
    if (LsaOpenPolicy(NULL, &Attributes, POLICY_ALL_ACCESS, &Policy) == STATUS_SUCCESS)
    {
        Key.Buffer = SecretName;
        Key.Length = (USHORT)(wcslen(SecretName) * sizeof(WCHAR));
        Key.MaximumLength = Key.Length + sizeof(WCHAR);
        LsaStorePrivateData(Policy, &Key, NULL);
        LsaClose(Policy);
    }
}

static HANDLE LogonService(PCWSTR Password)
{
    HANDLE Token = NULL;

    if (!LogonUserW(ServiceName, (LPWSTR)L"NT SERVICE", (LPWSTR)Password, LOGON32_LOGON_SERVICE,
                    LOGON32_PROVIDER_DEFAULT, &Token))
        return NULL;
    return Token;
}

static void ServiceWork(void)
{
    WCHAR Password[32];
    DATA_BLOB Blob = { 0, NULL };
    HANDLE Token, File;
    DWORD Err = ERROR_SUCCESS, Written, Waited;
    char Line[96];
    BOOL Ok;

    MakePassword(Password, _countof(Password));
    File = CreateFileW(ResultFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;

    /* A logon of the virtual account given a password; a blob made in it */
    Token = LogonService(Password);
    if (!Token)
    {
        _snprintf(Line, sizeof(Line), "NOLOGON %lu\r\n", GetLastError());
        goto done;
    }
    DeleteRecordOf(Token);
    Ok = ImpersonateLoggedOnUser(Token) && Protect(Secret, sizeof(Secret), NULL, TRUE, 0, &Blob);
    RevertToSelf();
    CloseHandle(Token);
    if (!Ok)
    {
        _snprintf(Line, sizeof(Line), "NOPROTECT %lu\r\n", GetLastError());
        goto done;
    }

    /* The logons the service controller makes (no password) open it, also once the first logon has ended */
    for (Waited = 0; Waited <= 20000; Waited += 500)
    {
        Token = LogonService(L"");
        if (!Token)
        {
            Err = GetLastError();
            break;
        }
        Err = UnprotectAs(Token, &Blob, Secret, sizeof(Secret));
        if (Waited + 500 > 20000 || Err != ERROR_SUCCESS)
            DeleteRecordOf(Token);
        CloseHandle(Token);
        if (Err != ERROR_SUCCESS)
            break;
        Sleep(500);
    }
    _snprintf(Line, sizeof(Line), "RESULT %ld %lu\r\n", (LONG)Err, Waited);

done:
    WriteFile(File, Line, (DWORD)strlen(Line), &Written, NULL);
    CloseHandle(File);
    LocalFree(Blob.pbData);
    SecureZeroMemory(Password, sizeof(Password));
}

static void ReportState(DWORD State)
{
    SERVICE_STATUS Status;

    ZeroMemory(&Status, sizeof(Status));
    Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    Status.dwCurrentState = State;
    Status.dwControlsAccepted = 0;
    Status.dwWaitHint = (State == SERVICE_RUNNING || State == SERVICE_STOPPED) ? 0 : 5000;
    SetServiceStatus(StatusHandle, &Status);
}

static DWORD WINAPI ServiceHandler(DWORD Control, DWORD EventType, LPVOID EventData, LPVOID Context)
{
    return NO_ERROR;
}

static VOID WINAPI ServiceMain(DWORD argc, LPWSTR *argv)
{
    StatusHandle = RegisterServiceCtrlHandlerExW(ServiceName, ServiceHandler, NULL);
    if (!StatusHandle)
        return;
    ReportState(SERVICE_RUNNING);
    ServiceWork();
    ReportState(SERVICE_STOPPED);
}

static void ServiceProcess(PCSTR Name, PCSTR File)
{
    SERVICE_TABLE_ENTRYW Table[2];

    MultiByteToWideChar(CP_ACP, 0, Name, -1, ServiceName, _countof(ServiceName));
    MultiByteToWideChar(CP_ACP, 0, File, -1, ResultFile, _countof(ResultFile));
    Table[0].lpServiceName = ServiceName;
    Table[0].lpServiceProc = ServiceMain;
    Table[1].lpServiceName = NULL;
    Table[1].lpServiceProc = NULL;
    StartServiceCtrlDispatcherW(Table);
}

static BOOL WaitStopped(SC_HANDLE Service)
{
    SERVICE_STATUS_PROCESS Status;
    DWORD Needed, Waited;

    for (Waited = 0; Waited <= 90000; Waited += 200)
    {
        if (QueryServiceStatusEx(Service, SC_STATUS_PROCESS_INFO, (LPBYTE)&Status, sizeof(Status), &Needed) &&
            Status.dwCurrentState == SERVICE_STOPPED)
            return TRUE;
        Sleep(200);
    }
    return FALSE;
}

static void TestServiceAccount(void)
{
    CHAR FileName[MAX_PATH], Command[2 * MAX_PATH + 128], Name[64], Result[MAX_PATH], Temp[MAX_PATH], Text[128];
    WCHAR CommandW[2 * MAX_PATH + 128], NameW[64];
    SC_HANDLE Scm, Service;
    HANDLE File;
    DWORD Read = 0, Waited = 0;
    LONG Err = -1;

    Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!Scm)
    {
        skip("OpenSCManager failed with %lu\n", GetLastError());
        return;
    }
    GetModuleFileNameA(NULL, FileName, _countof(FileName));
    GetTempPathA(_countof(Temp), Temp);
    StringCbPrintfA(Name, sizeof(Name), "RosDpapiVa%lu", GetTickCount());
    StringCbPrintfA(Result, sizeof(Result), "%s%s.txt", Temp, Name);
    StringCbPrintfA(Command, sizeof(Command), "\"%s\" ProtectDataKeys service %s \"%s\"", FileName, Name, Result);
    MultiByteToWideChar(CP_ACP, 0, Command, -1, CommandW, _countof(CommandW));
    MultiByteToWideChar(CP_ACP, 0, Name, -1, NameW, _countof(NameW));

    DeleteFileA(Result);
    Service = CreateServiceW(Scm, NameW, NameW, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                             SERVICE_ERROR_IGNORE, CommandW, NULL, NULL, NULL, NULL, NULL);
    if (!Service)
    {
        skip("CreateService failed with %lu\n", GetLastError());
        CloseServiceHandle(Scm);
        return;
    }
    ok(StartServiceW(Service, 0, NULL), "StartService failed with %lu\n", GetLastError());
    ok(WaitStopped(Service), "the service did not finish\n");
    DeleteService(Service);
    CloseServiceHandle(Service);
    CloseServiceHandle(Scm);

    File = CreateFileA(Result, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "the service wrote no result (%lu)\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    ReadFile(File, Text, sizeof(Text) - 1, &Read, NULL);
    Text[Read] = 0;
    CloseHandle(File);
    DeleteFileA(Result);

    if (!strncmp(Text, "NO", 2))
    {
        skip("the virtual account row could not be set up: %.24s\n", Text);
        return;
    }
    ok(sscanf(Text, "RESULT %ld %lu", &Err, &Waited) == 2, "no result line: %.40s\n", Text);
    ok(Err == ERROR_SUCCESS, "a blob of a virtual account made in a logon given a password does not open in its "
       "logons without one: %ld (0x%lx) after %lu ms\n", Err, (ULONG)Err, Waited);
}

START_TEST(ProtectDataKeys)
{
    int argc;
    char **argv;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 5 && !strcmp(argv[2], "service"))
    {
        ServiceProcess(argv[3], argv[4]);
        return;
    }
    /* "full": a user's record filled up by passwords set by an administrator (minutes; not part of the default run) */
    if (argc >= 3 && !strcmp(argv[2], "full"))
    {
        TestResets(RECORD_KEYS);
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "write"))
    {
        ModeWrite(argv[3], argc >= 5 && !strcmp(argv[4], "machine"));
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "read"))
    {
        ModeRead(argv[3]);
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "oldvector"))
    {
        ModeOldVector(argv[3]);
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "acchild"))
        ExitProcess(ChildAppContainer(argv[3]));
    if (argc >= 3 && !strcmp(argv[2], "anonfirst"))
        ExitProcess(ChildAnonymousFirst());

    TestCaller();
    TestFormat();
    TestEntropy();
    TestDamaged();
    TestRestrictedCallers();
    TestUsers();
    TestMoreUsers();
    TestOldFormat();
    TestResets(10);
    TestServiceAccount();
}
