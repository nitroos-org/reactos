/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The set-password information class (UserSetPasswordInformation, 15) of the account database:
 *              a request for it that reaches the server as it is gets a failure status and changes nothing;
 *              samlib's SamSetInformationUser takes the class and sets the password through the hashes.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The raw request was measured on Windows 10: the call fails (an RPC exception, 1733, at the stub). Our server
 * returns a status instead; the test requires a failure and an unchanged password, not a code.
 * samlib's own contract (the class is taken and the password set) is what syssetup uses to give the Administrator
 * its password: VERIFY ON ORACLE what Windows' samlib does with the class.
 */

#include <apitest.h>
#include <stdio.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <lmaccess.h>
#include <lmerr.h>
#include <lmapibuf.h>
#define WIN32_NO_STATUS
#include <ndk/rtlfuncs.h>
#include <ntsam.h>

#include "SamSetPasswordClassRpc.h"

#define PW_A L"Pw#ClassA1"
#define PW_B L"Pw#ClassB2"
#define PW_C L"Pw#ClassC3"

typedef NTSTATUS (NTAPI *PFN_SAMCONNECT)(PUNICODE_STRING, PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
typedef NTSTATUS (NTAPI *PFN_SAMOPENDOMAIN)(HANDLE, ACCESS_MASK, PSID, PHANDLE);
typedef NTSTATUS (NTAPI *PFN_SAMOPENUSER)(HANDLE, ACCESS_MASK, ULONG, PHANDLE);
typedef NTSTATUS (NTAPI *PFN_SAMSETINFO)(HANDLE, USER_INFORMATION_CLASS, PVOID);
typedef NTSTATUS (NTAPI *PFN_SAMCLOSE)(HANDLE);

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

START_TEST(SamSetPasswordClass)
{
    HMODULE Samlib;
    PFN_SAMCONNECT pSamConnect;
    PFN_SAMOPENDOMAIN pSamOpenDomain;
    PFN_SAMOPENUSER pSamOpenUser;
    PFN_SAMSETINFO pSamSetInformationUser;
    PFN_SAMCLOSE pSamCloseHandle;
    USER_INFO_1 ui;
    DWORD ParmErr = 0, cchName = ARRAYSIZE(g_domain) - 1, cbSid = 0, cchDomain = 0;
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE], DomainSidBuffer[SECURITY_MAX_SID_SIZE];
    WCHAR RefDomain[256];
    SID_NAME_USE Use;
    PSID UserSid = (PSID)SidBuffer, DomainSid = (PSID)DomainSidBuffer;
    UCHAR SubCount;
    ULONG Rid;
    OBJECT_ATTRIBUTES Oa;
    HANDLE hServer = NULL, hDomain = NULL, hUser = NULL;
    NTSTATUS Status;
    LONG Raw;
    USER_SET_PASSWORD_INFORMATION Info;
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
    pSamCloseHandle = (PVOID)GetProcAddress(Samlib, "SamCloseHandle");
    if (!pSamConnect || !pSamOpenDomain || !pSamOpenUser || !pSamSetInformationUser || !pSamCloseHandle)
    {
        skip("samlib does not export the calls\n");
        return;
    }

    GetComputerNameW(g_domain, &cchName);
    _snwprintf(g_user, ARRAYSIZE(g_user), L"NitroSpc%lu", GetCurrentProcessId() % 100000);
    memset(&ui, 0, sizeof(ui));
    ui.usri1_name = g_user;
    ui.usri1_password = PW_A;
    ui.usri1_priv = USER_PRIV_USER;
    ui.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    Net = NetUserAdd(NULL, 1, (LPBYTE)&ui, &ParmErr);
    if (Net != NERR_Success)
    {
        skip("NetUserAdd failed with %lu\n", (unsigned long)Net);
        return;
    }
    ok(logon(PW_A), "the new user does not log on with its password (%lu)\n", GetLastError());

    /* the user's SID gives the RID and the domain SID */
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
    Status = pSamOpenDomain(hServer, DOMAIN_LOOKUP, DomainSid, &hDomain);
    ok(Status == STATUS_SUCCESS, "SamOpenDomain failed: 0x%08lx\n", Status);
    if (Status != STATUS_SUCCESS)
        goto cleanup;
    Status = pSamOpenUser(hDomain, USER_FORCE_PASSWORD_CHANGE | USER_READ_GENERAL, Rid, &hUser);
    ok(Status == STATUS_SUCCESS, "SamOpenUser failed: 0x%08lx\n", Status);
    if (Status != STATUS_SUCCESS)
        goto cleanup;

    /* the class as it is: a failure, and the password is the one it was */
    Raw = SspcRawSetPasswordClass(hUser, PW_B, FALSE);
    ok(Raw < 0 || Raw >= SSPC_RPC_EXCEPTION, "the raw request succeeded: 0x%08lx\n", Raw);
    ok(logon(PW_A), "after the raw request the old password does not log on (%lu)\n", GetLastError());
    ok(!logon(PW_B), "after the raw request the new password logs on\n");
    trace("raw set-password class: 0x%08lx\n", Raw);

    /* samlib takes the class and sets the password through the hashes (VERIFY ON ORACLE for Windows' samlib) */
    memset(&Info, 0, sizeof(Info));
    RtlInitUnicodeString(&Info.Password, PW_C);
    Info.PasswordExpired = FALSE;
    Status = pSamSetInformationUser(hUser, UserSetPasswordInformation, &Info);
    ok(Status == STATUS_SUCCESS, "SamSetInformationUser(15) failed: 0x%08lx\n", Status);
    if (Status == STATUS_SUCCESS)
    {
        ok(logon(PW_C), "after SamSetInformationUser the new password does not log on (%lu)\n", GetLastError());
        ok(!logon(PW_A), "after SamSetInformationUser the old password still logs on\n");
    }

cleanup:
    if (hUser)
        pSamCloseHandle(hUser);
    if (hDomain)
        pSamCloseHandle(hDomain);
    if (hServer)
        pSamCloseHandle(hServer);
    NetUserDel(NULL, g_user);
}
