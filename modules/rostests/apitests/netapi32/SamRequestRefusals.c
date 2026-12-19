/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The account database refuses requests whose counted strings or logon hours
 *              do not hold together.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Run as an administrator or LocalSystem. The scratch account is created and removed by the test.
 */

#include <apitest.h>
#include <stdio.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <lmaccess.h>
#include <lmerr.h>
#include <lmapibuf.h>
#include <ntsecapi.h>
#include <ndk/psfuncs.h>
#include <ntsam.h>

#define STATUS_INVALID_PARAMETER_X 0xC000000D
#define STATUS_INVALID_ACCOUNT_NAME_X 0xC0000062

typedef LONG (WINAPI *F_SamConnect)(PUNICODE_STRING, PHANDLE, ACCESS_MASK, PVOID);
typedef LONG (WINAPI *F_SamOpenDomain)(HANDLE, ACCESS_MASK, PSID, PHANDLE);
typedef LONG (WINAPI *F_SamOpenUser)(HANDLE, ACCESS_MASK, ULONG, PHANDLE);
typedef LONG (WINAPI *F_SamClose)(HANDLE);
typedef LONG (WINAPI *F_SamFree)(PVOID);
typedef LONG (WINAPI *F_SamLookupDomain)(HANDLE, PUNICODE_STRING, PSID *);
typedef LONG (WINAPI *F_SamQueryUser)(HANDLE, ULONG, PVOID *);
typedef LONG (WINAPI *F_SamSetUser)(HANDLE, ULONG, PVOID);
typedef LONG (WINAPI *F_SamCreateUser)(HANDLE, PUNICODE_STRING, ACCESS_MASK, PHANDLE, PULONG);
typedef LONG (WINAPI *F_SamDeleteUser)(HANDLE);

static F_SamQueryUser pSamQueryUser;
static F_SamSetUser pSamSetUser;
static F_SamFree pSamFree;
static F_SamCreateUser pSamCreateUser;
static F_SamDeleteUser pSamDeleteUser;

static void init_string(UNICODE_STRING *s, PWSTR buffer, USHORT length, USHORT maximum)
{
    s->Buffer = buffer;
    s->Length = length;
    s->MaximumLength = maximum;
}

/* a request that fails with the given status (or with any status when 0) */
static void check_refused(const char *what, LONG status, ULONG expected)
{
    if (expected)
        ok((ULONG)status == expected, "%s gave 0x%08lx, expected 0x%08lx\n", what, (unsigned long)status, (unsigned long)expected);
    else
        ok(status != 0, "%s was accepted\n", what);
}

static void test_logon_hours(HANDLE user)
{
    static UCHAR hours[21], big[1300];
    USER_LOGON_HOURS_INFORMATION set;
    LONG status;
    int i;

    for (i = 0; i < sizeof(hours); i++)
        hours[i] = (UCHAR)(0x33 + i);
    set.LogonHours.UnitsPerWeek = 168;
    set.LogonHours.LogonHours = hours;
    status = pSamSetUser(user, UserLogonHoursInformation, &set);
    ok(status == 0, "setting 168 units gave 0x%08lx\n", (unsigned long)status);

    set.LogonHours.UnitsPerWeek = 168;
    set.LogonHours.LogonHours = NULL;
    status = pSamSetUser(user, UserLogonHoursInformation, &set);
    check_refused("168 units without hours", status, STATUS_INVALID_PARAMETER_X);

    set.LogonHours.UnitsPerWeek = 10081;
    set.LogonHours.LogonHours = big;
    status = pSamSetUser(user, UserLogonHoursInformation, &set);
    /* the client stub refuses more units than its 1260 bytes hold (0xc0020023) before the request is sent */
    check_refused("10081 units", status, 0);
}

static void test_names(HANDLE domain)
{
    static WCHAR text[] = L"rqf_abcdefgh";
    UNICODE_STRING name;
    HANDLE created = NULL;
    ULONG rid;
    LONG status;

    /* a length with no buffer */
    init_string(&name, NULL, 8, 8);
    status = pSamCreateUser(domain, &name, MAXIMUM_ALLOWED, &created, &rid);
    check_refused("an account name with a length and no buffer", status, 0);
    if (status == 0 && created)
        pSamDeleteUser(created);

    /* an odd length */
    created = NULL;
    init_string(&name, text, 9, sizeof(text));
    status = pSamCreateUser(domain, &name, MAXIMUM_ALLOWED, &created, &rid);
    check_refused("an account name of an odd length", status, STATUS_INVALID_ACCOUNT_NAME_X);
    if (status == 0 && created)
        pSamDeleteUser(created);

    /* a length above the maximum length */
    created = NULL;
    init_string(&name, text, 12, 8);
    status = pSamCreateUser(domain, &name, MAXIMUM_ALLOWED, &created, &rid);
    check_refused("an account name longer than its maximum length", status, 0);
    if (status == 0 && created)
        pSamDeleteUser(created);
}

/* Looking up a name that is exactly its length (no room for a terminator in the received bytes), with more text after
   it in the caller's buffer: the account is found, the text after the name is not part of it. Tip only. */
static void test_lookup_without_terminator(HANDLE domain, const WCHAR *account, ULONG rid)
{
    typedef LONG (WINAPI *F_SamLookupNames)(HANDLE, ULONG, PUNICODE_STRING, PULONG *, PULONG *);
    F_SamLookupNames lookup = (F_SamLookupNames)GetProcAddress(GetModuleHandleW(L"samlib.dll"), "SamLookupNamesInDomain");
    UNICODE_STRING names[1];
    WCHAR padded[40];
    PULONG rids;
    PULONG use;
    USHORT len = (USHORT)(wcslen(account) * sizeof(WCHAR));
    LONG status;

    if (!lookup)
    {
        skip("samlib.dll lacks SamLookupNamesInDomain\n");
        return;
    }

    wcscpy(padded, account);
    wcscat(padded, L"XYZ");
    init_string(&names[0], padded, len, len);
    status = lookup(domain, 1, names, &rids, &use);
    ok(status == 0, "looking up the account without room for a terminator gave 0x%08lx\n", (unsigned long)status);
    if (status == 0)
    {
        ok(rids[0] == rid, "the account has rid %lu, found %lu\n", (unsigned long)rid, (unsigned long)rids[0]);
        pSamFree(rids);
        pSamFree(use);
    }
}

START_TEST(SamRequestRefusals)
{
    HMODULE sam = LoadLibraryW(L"samlib.dll");
    F_SamConnect pSamConnect;
    F_SamOpenDomain pSamOpenDomain;
    F_SamOpenUser pSamOpenUser;
    F_SamClose pSamClose;
    F_SamLookupDomain pSamLookupDomain;
    WCHAR computer[MAX_COMPUTERNAME_LENGTH + 1], account[24];
    DWORD size = ARRAYSIZE(computer), rid = 0, parm_err = 0;
    HANDLE server = NULL, domain = NULL, user = NULL;
    BYTE admin_sid[SECURITY_MAX_SID_SIZE];
    DWORD sid_len = sizeof(admin_sid);
    BOOL admin = FALSE;
    USER_INFO_1 u1;
    USER_INFO_3 *u3 = NULL;
    PSID domain_sid = NULL;
    UNICODE_STRING name;
    LONG status;
    NET_API_STATUS net;

    if (!sam)
    {
        skip("samlib.dll not available\n");
        return;
    }
    pSamConnect = (F_SamConnect)GetProcAddress(sam, "SamConnect");
    pSamOpenDomain = (F_SamOpenDomain)GetProcAddress(sam, "SamOpenDomain");
    pSamOpenUser = (F_SamOpenUser)GetProcAddress(sam, "SamOpenUser");
    pSamClose = (F_SamClose)GetProcAddress(sam, "SamCloseHandle");
    pSamFree = (F_SamFree)GetProcAddress(sam, "SamFreeMemory");
    pSamLookupDomain = (F_SamLookupDomain)GetProcAddress(sam, "SamLookupDomainInSamServer");
    pSamQueryUser = (F_SamQueryUser)GetProcAddress(sam, "SamQueryInformationUser");
    pSamSetUser = (F_SamSetUser)GetProcAddress(sam, "SamSetInformationUser");
    pSamCreateUser = (F_SamCreateUser)GetProcAddress(sam, "SamCreateUserInDomain");
    pSamDeleteUser = (F_SamDeleteUser)GetProcAddress(sam, "SamDeleteUser");
    if (!pSamConnect || !pSamOpenDomain || !pSamOpenUser || !pSamClose || !pSamFree || !pSamLookupDomain ||
        !pSamQueryUser || !pSamSetUser || !pSamCreateUser || !pSamDeleteUser)
    {
        skip("samlib.dll lacks an entry point\n");
        return;
    }

    if (CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admin_sid, &sid_len))
        CheckTokenMembership(NULL, admin_sid, &admin);
    if (!admin)
    {
        skip("must run as an administrator\n");
        return;
    }

    GetComputerNameW(computer, &size);
    swprintf(account, ARRAYSIZE(account), L"rqf_a%lu", (unsigned long)(GetTickCount() % 100000));
    NetUserDel(NULL, account);
    memset(&u1, 0, sizeof(u1));
    u1.usri1_name = account;
    u1.usri1_password = L"Rq7cA1b2c3d4";
    u1.usri1_priv = USER_PRIV_USER;
    u1.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    net = NetUserAdd(NULL, 1, (PBYTE)&u1, &parm_err);
    ok(net == NERR_Success, "NetUserAdd failed with %lu\n", (unsigned long)net);
    if (net != NERR_Success)
        return;

    net = NetUserGetInfo(NULL, account, 3, (LPBYTE *)&u3);
    ok(net == NERR_Success, "NetUserGetInfo failed with %lu\n", (unsigned long)net);
    if (net != NERR_Success)
        goto cleanup;
    rid = u3->usri3_user_id;
    NetApiBufferFree(u3);

    init_string(&name, computer, (USHORT)(wcslen(computer) * sizeof(WCHAR)), (USHORT)(wcslen(computer) * sizeof(WCHAR)));
    status = pSamConnect(NULL, &server, MAXIMUM_ALLOWED, NULL);
    ok(status == 0, "SamConnect gave 0x%08lx\n", (unsigned long)status);
    if (status)
        goto cleanup;
    status = pSamLookupDomain(server, &name, &domain_sid);
    ok(status == 0, "SamLookupDomainInSamServer gave 0x%08lx\n", (unsigned long)status);
    if (status)
        goto cleanup;
    status = pSamOpenDomain(server, MAXIMUM_ALLOWED, domain_sid, &domain);
    ok(status == 0, "SamOpenDomain gave 0x%08lx\n", (unsigned long)status);
    if (status)
        goto cleanup;
    status = pSamOpenUser(domain, MAXIMUM_ALLOWED, rid, &user);
    ok(status == 0, "SamOpenUser gave 0x%08lx\n", (unsigned long)status);
    if (status)
        goto cleanup;

    test_logon_hours(user);
    test_names(domain);
    test_lookup_without_terminator(domain, account, rid);

cleanup:
    if (user)
        pSamClose(user);
    if (domain)
        pSamClose(domain);
    if (server)
        pSamClose(server);
    if (domain_sid)
        pSamFree(domain_sid);
    NetUserDel(NULL, account);
    FreeLibrary(sam);
}
