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

    TestCaller();
    TestUsers();
    TestServiceAccount();
}
