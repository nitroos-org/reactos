/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Valid requests of the account database that carry counted strings and password hashes:
 *              SamLookupDomainInSamServer and SamGetDisplayEnumerationIndex use the Length characters of a name
 *              whose buffer holds more, and an empty name; SamSetInformationUser with UserAllInformation sets
 *              the password from the text and from a whole NT hash
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Run as an administrator. The scratch account is created and removed by the test; its passwords are fixed test text.
 */

#include <apitest.h>
#include <stdio.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <lmaccess.h>
#include <lmerr.h>
#include <lmapibuf.h>
#define WIN32_NO_STATUS
#include <ndk/rtlfuncs.h>
#include <ntsam.h>

#define PW_A L"Pw#BoundsA1"
#define PW_B L"Pw#BoundsB2"
#define PW_C L"Pw#BoundsC3"

#ifndef STATUS_NO_SUCH_DOMAIN
#define STATUS_NO_SUCH_DOMAIN ((NTSTATUS)0xC00000DF)
#endif

typedef NTSTATUS (NTAPI *PFN_SAMCONNECT)(PUNICODE_STRING, PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
typedef NTSTATUS (NTAPI *PFN_SAMOPENDOMAIN)(HANDLE, ACCESS_MASK, PSID, PHANDLE);
typedef NTSTATUS (NTAPI *PFN_SAMOPENUSER)(HANDLE, ACCESS_MASK, ULONG, PHANDLE);
typedef NTSTATUS (NTAPI *PFN_SAMSETINFO)(HANDLE, USER_INFORMATION_CLASS, PVOID);
typedef NTSTATUS (NTAPI *PFN_SAMLOOKUPDOMAIN)(HANDLE, PUNICODE_STRING, PSID *);
typedef NTSTATUS (NTAPI *PFN_SAMDISPLAYINDEX)(HANDLE, DOMAIN_DISPLAY_INFORMATION, PUNICODE_STRING, PULONG);
typedef NTSTATUS (NTAPI *PFN_SAMFREE)(PVOID);
typedef NTSTATUS (NTAPI *PFN_SAMCLOSE)(HANDLE);

NTSTATUS WINAPI SystemFunction007(const UNICODE_STRING *string, LPBYTE hash);

static WCHAR g_user[32];
static WCHAR g_domain[MAX_COMPUTERNAME_LENGTH + 2] = L".";

static BOOL logon(const WCHAR *password)
{
    HANDLE token = NULL;
    BOOL ret = LogonUserW(g_user, g_domain, (LPWSTR)password, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &token);

    if (ret)
        CloseHandle(token);
    return ret;
}

START_TEST(SamStringBounds)
{
    HMODULE Samlib;
    PFN_SAMCONNECT pSamConnect;
    PFN_SAMOPENDOMAIN pSamOpenDomain;
    PFN_SAMOPENUSER pSamOpenUser;
    PFN_SAMSETINFO pSamSetInformationUser;
    PFN_SAMLOOKUPDOMAIN pSamLookupDomainInSamServer;
    PFN_SAMDISPLAYINDEX pSamGetDisplayEnumerationIndex;
    PFN_SAMFREE pSamFreeMemory;
    PFN_SAMCLOSE pSamCloseHandle;
    USER_INFO_1 ui;
    DWORD ParmErr = 0, cchName = ARRAYSIZE(g_domain) - 1, cbSid, cchDomain;
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE], DomainSidBuffer[SECURITY_MAX_SID_SIZE], Hash[16];
    WCHAR RefDomain[256], WithTail[64];
    SID_NAME_USE Use;
    PSID UserSid = (PSID)SidBuffer, DomainSid = (PSID)DomainSidBuffer, Found = NULL;
    UCHAR SubCount;
    ULONG Rid, Index;
    OBJECT_ATTRIBUTES Oa;
    HANDLE hServer = NULL, hDomain = NULL, hUser = NULL;
    UNICODE_STRING Name, Text;
    USER_ALL_INFORMATION All;
    NTSTATUS Status;
    NET_API_STATUS Net;

    Samlib = LoadLibraryW(L"samlib.dll");
    if (!Samlib)
    {
        skip("samlib.dll is not there\n");
        return;
    }
    pSamConnect = (PVOID)GetProcAddress(Samlib, "SamConnect");
    pSamOpenDomain = (PVOID)GetProcAddress(Samlib, "SamOpenDomain");
    pSamOpenUser = (PVOID)GetProcAddress(Samlib, "SamOpenUser");
    pSamSetInformationUser = (PVOID)GetProcAddress(Samlib, "SamSetInformationUser");
    pSamLookupDomainInSamServer = (PVOID)GetProcAddress(Samlib, "SamLookupDomainInSamServer");
    pSamGetDisplayEnumerationIndex = (PVOID)GetProcAddress(Samlib, "SamGetDisplayEnumerationIndex");
    pSamFreeMemory = (PVOID)GetProcAddress(Samlib, "SamFreeMemory");
    pSamCloseHandle = (PVOID)GetProcAddress(Samlib, "SamCloseHandle");
    if (!pSamConnect || !pSamOpenDomain || !pSamOpenUser || !pSamSetInformationUser || !pSamLookupDomainInSamServer ||
        !pSamGetDisplayEnumerationIndex || !pSamFreeMemory || !pSamCloseHandle)
    {
        skip("samlib does not export the calls\n");
        FreeLibrary(Samlib);
        return;
    }

    GetComputerNameW(g_domain, &cchName);
    _snwprintf(g_user, ARRAYSIZE(g_user), L"NitroSsb%lu", GetCurrentProcessId() % 100000);
    memset(&ui, 0, sizeof(ui));
    ui.usri1_name = g_user;
    ui.usri1_password = PW_A;
    ui.usri1_priv = USER_PRIV_USER;
    ui.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    Net = NetUserAdd(NULL, 1, (LPBYTE)&ui, &ParmErr);
    if (Net != NERR_Success)
    {
        skip("NetUserAdd failed with %lu (run as an administrator)\n", (unsigned long)Net);
        FreeLibrary(Samlib);
        return;
    }

    cbSid = sizeof(SidBuffer);
    cchDomain = ARRAYSIZE(RefDomain);
    if (!LookupAccountNameW(NULL, g_user, UserSid, &cbSid, RefDomain, &cchDomain, &Use))
    {
        skip("LookupAccountName failed: %lu\n", GetLastError());
        goto cleanup;
    }
    SubCount = *GetSidSubAuthorityCount(UserSid);
    Rid = *GetSidSubAuthority(UserSid, SubCount - 1);
    CopySid(sizeof(DomainSidBuffer), DomainSid, UserSid);
    (*GetSidSubAuthorityCount(DomainSid))--;

    InitializeObjectAttributes(&Oa, NULL, 0, NULL, NULL);
    Status = pSamConnect(NULL, &hServer, SAM_SERVER_CONNECT | SAM_SERVER_LOOKUP_DOMAIN, &Oa);
    ok(Status == STATUS_SUCCESS, "SamConnect failed: 0x%08lx\n", Status);
    if (Status != STATUS_SUCCESS)
        goto cleanup;

    /* The domain name is its Length characters: "Builtin" out of a longer buffer */
    wcscpy(WithTail, L"BuiltinTail");
    Name.Buffer = WithTail;
    Name.Length = 7 * sizeof(WCHAR);
    Name.MaximumLength = (USHORT)((wcslen(WithTail) + 1) * sizeof(WCHAR));
    Status = pSamLookupDomainInSamServer(hServer, &Name, &Found);
    ok(Status == STATUS_SUCCESS, "SamLookupDomainInSamServer (counted name): 0x%08lx\n", Status);
    if (Found != NULL)
    {
        ok(IsWellKnownSid(Found, WinBuiltinDomainSid), "the counted name found another domain\n");
        pSamFreeMemory(Found);
        Found = NULL;
    }

    /* An empty name is no domain */
    Name.Buffer = NULL;
    Name.Length = 0;
    Name.MaximumLength = 0;
    Status = pSamLookupDomainInSamServer(hServer, &Name, &Found);
    ok(Status == STATUS_NO_SUCH_DOMAIN, "SamLookupDomainInSamServer (empty name): 0x%08lx\n", Status);
    if (Found != NULL)
    {
        pSamFreeMemory(Found);
        Found = NULL;
    }

    Status = pSamOpenDomain(hServer, DOMAIN_LOOKUP | DOMAIN_LIST_ACCOUNTS, DomainSid, &hDomain);
    ok(Status == STATUS_SUCCESS, "SamOpenDomain failed: 0x%08lx\n", Status);
    if (Status != STATUS_SUCCESS)
        goto cleanup;

    /* The display prefix is its Length characters, an empty prefix is the start of the list */
    _snwprintf(WithTail, ARRAYSIZE(WithTail), L"%lsTail", g_user);
    Name.Buffer = WithTail;
    Name.Length = (USHORT)(wcslen(g_user) * sizeof(WCHAR));
    Name.MaximumLength = (USHORT)((wcslen(WithTail) + 1) * sizeof(WCHAR));
    Index = 0xdeadbeef;
    Status = pSamGetDisplayEnumerationIndex(hDomain, DomainDisplayUser, &Name, &Index);
    ok(Status == STATUS_SUCCESS, "SamGetDisplayEnumerationIndex (counted prefix): 0x%08lx\n", Status);
    ok(Index != 0xdeadbeef, "no index\n");

    Name.Buffer = NULL;
    Name.Length = 0;
    Name.MaximumLength = 0;
    Index = 0xdeadbeef;
    Status = pSamGetDisplayEnumerationIndex(hDomain, DomainDisplayUser, &Name, &Index);
    ok(Status == STATUS_SUCCESS, "SamGetDisplayEnumerationIndex (empty prefix): 0x%08lx\n", Status);
    ok(Index == 0, "the empty prefix gave index %lu\n", Index);

    Status = pSamOpenUser(hDomain, USER_FORCE_PASSWORD_CHANGE | USER_READ_GENERAL, Rid, &hUser);
    ok(Status == STATUS_SUCCESS, "SamOpenUser failed: 0x%08lx\n", Status);
    if (Status != STATUS_SUCCESS)
        goto cleanup;

    /* UserAllInformation: the password as text (samlib makes the hashes) */
    memset(&All, 0, sizeof(All));
    All.WhichFields = USER_ALL_NTPASSWORDPRESENT;
    All.NtPasswordPresent = TRUE;
    RtlInitUnicodeString(&All.NtPassword, PW_B);
    Status = pSamSetInformationUser(hUser, UserAllInformation, &All);
    ok(Status == STATUS_SUCCESS, "SamSetInformationUser (text password): 0x%08lx\n", Status);
    ok(logon(PW_B), "the text password does not log on (%lu)\n", GetLastError());

    /* UserAllInformation: a whole NT hash */
    RtlInitUnicodeString(&Text, PW_C);
    Status = SystemFunction007(&Text, Hash);
    ok(Status == STATUS_SUCCESS, "SystemFunction007: 0x%08lx\n", Status);
    memset(&All, 0, sizeof(All));
    All.WhichFields = USER_ALL_NTPASSWORDPRESENT | USER_ALL_OWFPASSWORD;
    All.NtPasswordPresent = TRUE;
    All.NtPassword.Buffer = (PWSTR)Hash;
    All.NtPassword.Length = sizeof(Hash);
    All.NtPassword.MaximumLength = sizeof(Hash);
    Status = pSamSetInformationUser(hUser, UserAllInformation, &All);
    ok(Status == STATUS_SUCCESS, "SamSetInformationUser (NT hash): 0x%08lx\n", Status);
    ok(logon(PW_C), "the password of the hash does not log on (%lu)\n", GetLastError());
    ok(!logon(PW_B), "the previous password still logs on\n");

cleanup:
    if (hUser)
        pSamCloseHandle(hUser);
    if (hDomain)
        pSamCloseHandle(hDomain);
    if (hServer)
        pSamCloseHandle(hServer);
    NetUserDel(NULL, g_user);
    FreeLibrary(Samlib);
}
