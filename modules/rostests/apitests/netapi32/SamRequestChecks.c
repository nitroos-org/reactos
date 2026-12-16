/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests of an honest caller to the account database that carry counted strings and logon hours:
 *              a string attribute keeps exactly the characters it was given, logon hours of 1, 168 and 10080
 *              units are accepted, and an account name is accepted when it is well formed.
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
typedef LONG (WINAPI *F_SamLookupNames)(HANDLE, ULONG, PUNICODE_STRING, PULONG *, PULONG *);

static F_SamQueryUser pSamQueryUser;
static F_SamSetUser pSamSetUser;
static F_SamFree pSamFree;

static void init_string(UNICODE_STRING *s, PWSTR buffer, USHORT length, USHORT maximum)
{
    s->Buffer = buffer;
    s->Length = length;
    s->MaximumLength = maximum;
}

/* A string attribute keeps the characters of Length and nothing around them: the buffer is longer than the
   length and holds more text after it */
static void test_string_attribute(HANDLE user, const WCHAR *account)
{
    static WCHAR text[] = L"abcdWXYZ";
    USER_ADMIN_COMMENT_INFORMATION set;
    PUSER_ADMIN_COMMENT_INFORMATION get = NULL;
    USER_INFO_10 *i10 = NULL;
    LONG status;
    NET_API_STATUS net;

    init_string(&set.AdminComment, text, 4 * sizeof(WCHAR), sizeof(text));
    status = pSamSetUser(user, UserAdminCommentInformation, &set);
    ok(status == 0, "setting the comment gave 0x%08lx\n", (unsigned long)status);

    status = pSamQueryUser(user, UserAdminCommentInformation, (PVOID *)&get);
    ok(status == 0, "querying the comment gave 0x%08lx\n", (unsigned long)status);
    if (status == 0 && get)
    {
        ok(get->AdminComment.Length == 4 * sizeof(WCHAR), "the comment has %u bytes\n", get->AdminComment.Length);
        ok(get->AdminComment.Length >= 4 * sizeof(WCHAR) &&
           memcmp(get->AdminComment.Buffer, L"abcd", 4 * sizeof(WCHAR)) == 0, "the comment is not abcd\n");
        pSamFree(get);
    }

    net = NetUserGetInfo(NULL, account, 10, (LPBYTE *)&i10);
    ok(net == NERR_Success, "NetUserGetInfo gave %lu\n", (unsigned long)net);
    if (net == NERR_Success)
    {
        ok(i10->usri10_comment && wcscmp(i10->usri10_comment, L"abcd") == 0, "NetUserGetInfo comment is %ls\n",
           i10->usri10_comment ? i10->usri10_comment : L"(null)");
        NetApiBufferFree(i10);
    }

    /* an empty string */
    init_string(&set.AdminComment, text, 0, sizeof(text));
    status = pSamSetUser(user, UserAdminCommentInformation, &set);
    ok(status == 0, "setting an empty comment gave 0x%08lx\n", (unsigned long)status);
    status = pSamQueryUser(user, UserAdminCommentInformation, (PVOID *)&get);
    ok(status == 0 && get && get->AdminComment.Length == 0, "the empty comment has %u bytes (0x%08lx)\n",
       get ? get->AdminComment.Length : 0, (unsigned long)status);
    if (status == 0 && get)
        pSamFree(get);
}

/* Logon hours of a whole week (168 units, 21 bytes) are accepted; none (0 units) means always */
static void test_logon_hours(HANDLE user)
{
    static UCHAR hours[21], big[1260];
    USER_LOGON_HOURS_INFORMATION set;
    LONG status;
    int i;

    for (i = 0; i < sizeof(hours); i++)
        hours[i] = (UCHAR)(0x55 + i);
    set.LogonHours.UnitsPerWeek = 168;
    set.LogonHours.LogonHours = hours;
    status = pSamSetUser(user, UserLogonHoursInformation, &set);
    ok(status == 0, "setting 168 units of logon hours gave 0x%08lx\n", (unsigned long)status);

    /* 1 unit and 10080 units (1260 bytes, the most there are) are well formed too */
    set.LogonHours.UnitsPerWeek = 1;
    status = pSamSetUser(user, UserLogonHoursInformation, &set);
    ok(status == 0, "setting 1 unit of logon hours gave 0x%08lx\n", (unsigned long)status);
    set.LogonHours.UnitsPerWeek = 10080;
    set.LogonHours.LogonHours = big;
    status = pSamSetUser(user, UserLogonHoursInformation, &set);
    ok(status == 0, "setting 10080 units of logon hours gave 0x%08lx\n", (unsigned long)status);

    set.LogonHours.UnitsPerWeek = 0;
    set.LogonHours.LogonHours = NULL;
    status = pSamSetUser(user, UserLogonHoursInformation, &set);
    ok(status == 0, "setting no logon hours gave 0x%08lx\n", (unsigned long)status);
}

/* Looking names up: a known account is found whatever follows its characters in the caller's buffer, an unknown or
   an empty name is not mapped */
static void test_lookup(F_SamLookupNames lookup, HANDLE domain, const WCHAR *account, ULONG rid)
{
    UNICODE_STRING names[2];
    WCHAR padded[40];
    WCHAR unknown[] = L"rqc_no_such_account";
    PULONG rids;
    PULONG use;
    USHORT len = (USHORT)(wcslen(account) * sizeof(WCHAR));
    LONG status;

    /* the name, with the usual terminator room */
    init_string(&names[0], (PWSTR)account, len, (USHORT)(len + sizeof(WCHAR)));
    status = lookup(domain, 1, names, &rids, &use);
    ok(status == 0, "looking up the account gave 0x%08lx\n", (unsigned long)status);
    if (status == 0)
    {
        ok(rids[0] == rid, "the account has rid %lu, found %lu\n", (unsigned long)rid, (unsigned long)rids[0]);
        ok(use[0] == SidTypeUser, "the account has use %lu\n", (unsigned long)use[0]);
        pSamFree(rids);
        pSamFree(use);
    }

    /* the name is exactly its length, and the caller's buffer goes on with more text */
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

    /* a name that is not an account, and an empty one */
    init_string(&names[0], unknown, (USHORT)(sizeof(unknown) - sizeof(WCHAR)), (USHORT)sizeof(unknown));
    status = lookup(domain, 1, names, &rids, &use);
    ok(status == (LONG)0xC0000073, "looking up an unknown name gave 0x%08lx\n", (unsigned long)status);
    init_string(&names[0], NULL, 0, 0);
    status = lookup(domain, 1, names, &rids, &use);
    ok(status == (LONG)0xC0000073, "looking up an empty name gave 0x%08lx\n", (unsigned long)status);

    /* one known and one unknown */
    init_string(&names[0], (PWSTR)account, len, (USHORT)(len + sizeof(WCHAR)));
    init_string(&names[1], unknown, (USHORT)(sizeof(unknown) - sizeof(WCHAR)), (USHORT)sizeof(unknown));
    status = lookup(domain, 2, names, &rids, &use);
    ok(status == 0x00000107, "looking up a known and an unknown name gave 0x%08lx\n", (unsigned long)status);
    if (status == 0x00000107)
    {
        ok(rids[0] == rid && rids[1] == 0, "rids %lu and %lu\n", (unsigned long)rids[0], (unsigned long)rids[1]);
        ok(use[0] == SidTypeUser && use[1] == SidTypeUnknown, "uses %lu and %lu\n",
           (unsigned long)use[0], (unsigned long)use[1]);
        pSamFree(rids);
        pSamFree(use);
    }
}

START_TEST(SamRequestChecks)
{
    HMODULE sam = LoadLibraryW(L"samlib.dll");
    F_SamConnect pSamConnect;
    F_SamOpenDomain pSamOpenDomain;
    F_SamOpenUser pSamOpenUser;
    F_SamClose pSamClose;
    F_SamLookupDomain pSamLookupDomain;
    F_SamCreateUser pSamCreateUser;
    F_SamDeleteUser pSamDeleteUser;
    F_SamLookupNames pSamLookupNames;
    WCHAR computer[MAX_COMPUTERNAME_LENGTH + 1], account[24], renamed[24], toolong[32];
    DWORD size = ARRAYSIZE(computer), rid = 0, parm_err = 0;
    HANDLE server = NULL, domain = NULL, user = NULL, created = NULL;
    BYTE admin_sid[SECURITY_MAX_SID_SIZE];
    DWORD sid_len = sizeof(admin_sid);
    BOOL admin = FALSE;
    USER_INFO_1 u1;
    USER_INFO_3 *u3 = NULL;
    PSID domain_sid = NULL;
    UNICODE_STRING name;
    USER_NAME_INFORMATION nameinfo;
    LONG status;
    NET_API_STATUS net;
    ULONG created_rid;
    USHORT len;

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
    pSamLookupNames = (F_SamLookupNames)GetProcAddress(sam, "SamLookupNamesInDomain");
    if (!pSamLookupNames ||!pSamConnect || !pSamOpenDomain || !pSamOpenUser || !pSamClose || !pSamFree || !pSamLookupDomain ||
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
    swprintf(account, ARRAYSIZE(account), L"rqc_a%lu", (unsigned long)(GetTickCount() % 100000));
    swprintf(renamed, ARRAYSIZE(renamed), L"rqc_b%lu", (unsigned long)(GetTickCount() % 100000));
    wcscpy(toolong, L"rqc_name_that_is_longer_than_twenty");

    NetUserDel(NULL, account);
    NetUserDel(NULL, renamed);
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

    test_string_attribute(user, account);
    test_logon_hours(user);
    test_lookup(pSamLookupNames, domain, account, rid);

    /* an account is renamed to a well formed name; the old name no longer exists */
    init_string(&nameinfo.UserName, renamed, (USHORT)(wcslen(renamed) * sizeof(WCHAR)),
                (USHORT)(wcslen(renamed) * sizeof(WCHAR) + 2 * sizeof(WCHAR)));
    init_string(&nameinfo.FullName, NULL, 0, 0);
    status = pSamSetUser(user, UserNameInformation, &nameinfo);
    ok(status == 0, "renaming the account gave 0x%08lx\n", (unsigned long)status);
    if (status == 0)
    {
        net = NetUserGetInfo(NULL, renamed, 0, (LPBYTE *)&u3);
        ok(net == NERR_Success, "the renamed account is not found (%lu)\n", (unsigned long)net);
        if (net == NERR_Success)
            NetApiBufferFree(u3);
        wcscpy(account, renamed);
    }

    /* a well formed name creates an account (a buffer larger than the length is fine); a name of 21 characters
       does not */
    swprintf(renamed, ARRAYSIZE(renamed), L"rqc_c%lu", (unsigned long)(GetTickCount() % 100000));
    init_string(&name, renamed, (USHORT)(wcslen(renamed) * sizeof(WCHAR)), (USHORT)(sizeof(renamed)));
    status = pSamCreateUser(domain, &name, MAXIMUM_ALLOWED, &created, &created_rid);
    ok(status == 0, "creating an account gave 0x%08lx\n", (unsigned long)status);
    if (status == 0)
    {
        pSamDeleteUser(created);
        created = NULL;
    }
    /* the name is exactly its length (no room for a terminator in the maximum); the text after it in the caller's
       buffer is not part of the name */
    swprintf(renamed, ARRAYSIZE(renamed), L"rqc_d%lu", (unsigned long)(GetTickCount() % 100000));
    len = (USHORT)(wcslen(renamed) * sizeof(WCHAR));
    wcscat(renamed, L"XYZ");
    init_string(&name, renamed, len, len);
    status = pSamCreateUser(domain, &name, MAXIMUM_ALLOWED, &created, &created_rid);
    ok(status == 0, "creating an account with a name as long as its buffer gave 0x%08lx\n", (unsigned long)status);
    if (status == 0)
    {
        pSamDeleteUser(created);
        created = NULL;
    }
    init_string(&name, toolong, (USHORT)(wcslen(toolong) * sizeof(WCHAR)), (USHORT)(sizeof(toolong)));
    status = pSamCreateUser(domain, &name, MAXIMUM_ALLOWED, &created, &created_rid);
    ok(status != 0, "an account with a name of %lu characters was created\n", (unsigned long)wcslen(toolong));
    if (status == 0 && created)
        pSamDeleteUser(created);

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
    NetUserDel(NULL, renamed);
    FreeLibrary(sam);
}
