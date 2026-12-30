/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SamGetAliasMembership with a good SID array, and with a NULL or invalid SID in it;
 *              adding and removing several members of an alias at once
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <stdio.h>
#include <windef.h>
#include <winbase.h>
#include <winnt.h>
#include <lmaccess.h>
#include <lmerr.h>
#include <lmapibuf.h>
#include <sddl.h>
#include <ntsecapi.h>
#include <ndk/rtlfuncs.h>
#include <ntsam.h>

#define ALIAS_RID_USERS 545

typedef LONG (WINAPI *F_SamConnect)(PUNICODE_STRING, PHANDLE, ACCESS_MASK, PVOID);
typedef LONG (WINAPI *F_SamOpenDomain)(HANDLE, ACCESS_MASK, PSID, PHANDLE);
typedef LONG (WINAPI *F_SamGetAliasMembership)(HANDLE, ULONG, PSID *, PULONG, PULONG *);
typedef LONG (WINAPI *F_SamClose)(HANDLE);
typedef LONG (WINAPI *F_SamFree)(PVOID);
typedef LONG (WINAPI *F_SamCreateAliasInDomain)(HANDLE, PUNICODE_STRING, ACCESS_MASK, PHANDLE, PULONG);
typedef LONG (WINAPI *F_SamDeleteAlias)(HANDLE);
typedef LONG (WINAPI *F_SamMultipleMembers)(HANDLE, PSID *, ULONG);

static F_SamGetAliasMembership pSamGetAliasMembership;
static F_SamFree pSamFree;

/* The call succeeds and the built-in Users alias is in the result only when expected */
static void check_membership(UINT line, HANDLE domain, ULONG count, PSID *sids, BOOL users)
{
    PULONG aliases = NULL;
    ULONG found = 0, i, returned = 0xdeadbeef;
    LONG status;

    status = pSamGetAliasMembership(domain, count, sids, &returned, &aliases);
    ok_(__FILE__, line)(status == 0, "got 0x%08lx\n", status);
    if (status != 0)
        return;

    for (i = 0; i < returned; i++)
        if (aliases[i] == ALIAS_RID_USERS)
            found++;
    ok_(__FILE__, line)(users ? found >= 1 : returned == 0, "got %lu aliases, Users %lu times\n", returned, found);
    if (aliases)
        pSamFree(aliases);
}

static void check_invalid(UINT line, HANDLE domain, PSID first, PSID second)
{
    PSID sids[2] = { first, second };
    PULONG aliases = NULL;
    ULONG returned = 0;
    LONG status;

    status = pSamGetAliasMembership(domain, 2, sids, &returned, &aliases);
    ok_(__FILE__, line)((ULONG)status == 0xC000000D, "got 0x%08lx\n", status);
    if (status == 0 && aliases)
        pSamFree(aliases);
}

/* How often the alias is in the result */
static ULONG count_alias(UINT line, HANDLE domain, ULONG count, PSID *sids, ULONG rid)
{
    PULONG aliases = NULL;
    ULONG found = 0, i, returned = 0;
    LONG status;

    status = pSamGetAliasMembership(domain, count, sids, &returned, &aliases);
    ok_(__FILE__, line)(status == 0, "got 0x%08lx\n", status);
    if (status != 0)
        return 0;
    for (i = 0; i < returned; i++)
        if (aliases[i] == rid)
            found++;
    if (aliases)
        pSamFree(aliases);
    return found;
}

/* Members come and go in a new alias of the account domain; an array with a NULL SID is refused at that SID */
static void test_members(HMODULE samlib, HANDLE server, F_SamOpenDomain pSamOpenDomain, F_SamClose pSamClose,
                         PSID first, PSID second)
{
    F_SamCreateAliasInDomain pSamCreateAliasInDomain = (PVOID)GetProcAddress(samlib, "SamCreateAliasInDomain");
    F_SamDeleteAlias pSamDeleteAlias = (PVOID)GetProcAddress(samlib, "SamDeleteAlias");
    F_SamMultipleMembers pAdd = (PVOID)GetProcAddress(samlib, "SamAddMultipleMembersToAlias");
    F_SamMultipleMembers pRemove = (PVOID)GetProcAddress(samlib, "SamRemoveMultipleMembersFromAlias");
    USER_MODALS_INFO_2 *modals = NULL;
    PSID both[2] = { first, second }, with_null[2] = { NULL, second };
    HANDLE domain = NULL, alias = NULL;
    WCHAR text[32];
    UNICODE_STRING name;
    ULONG rid = 0;
    LONG status;

    if (!pSamCreateAliasInDomain || !pSamDeleteAlias || !pAdd || !pRemove)
    {
        skip("samlib.dll is missing a function\n");
        return;
    }
    status = NetUserModalsGet(NULL, 2, (LPBYTE *)&modals);
    ok(status == NERR_Success, "NetUserModalsGet: %ld\n", status);
    if (status != NERR_Success)
        return;
    /* DOMAIN_CREATE_ALIAS | DOMAIN_GET_ALIAS_MEMBERSHIP | DOMAIN_LOOKUP */
    status = pSamOpenDomain(server, 0x02C0, modals->usrmod2_domain_id, &domain);
    NetApiBufferFree(modals);
    if (status != 0)
    {
        skip("SamOpenDomain: 0x%08lx (run as an administrator)\n", status);
        return;
    }
    _snwprintf(text, ARRAYSIZE(text), L"GamScratch%lu", GetCurrentProcessId());
    RtlInitUnicodeString(&name, text);
    status = pSamCreateAliasInDomain(domain, &name, ALIAS_ALL_ACCESS, &alias, &rid);
    ok(status == 0, "SamCreateAliasInDomain: 0x%08lx\n", status);
    if (status == 0)
    {
        status = pAdd(alias, both, 2);
        ok(status == 0, "adding two members: 0x%08lx\n", status);
        ok_long(count_alias(__LINE__, domain, 2, both, rid), 2);
        ok_long(count_alias(__LINE__, domain, 1, &both[1], rid), 1);

        status = pRemove(alias, with_null, 2);
        ok((ULONG)status == 0xC000000D, "removing with a NULL SID: 0x%08lx\n", status);
        ok_long(count_alias(__LINE__, domain, 2, both, rid), 2);

        status = pRemove(alias, &both[1], 1);
        ok(status == 0, "removing a member: 0x%08lx\n", status);
        ok_long(count_alias(__LINE__, domain, 2, both, rid), 1);

        status = pAdd(alias, with_null, 2);
        ok((ULONG)status == 0xC000000D, "adding with a NULL SID: 0x%08lx\n", status);
        ok_long(count_alias(__LINE__, domain, 2, both, rid), 1);

        status = pRemove(alias, &both[0], 1);
        ok(status == 0, "removing the other member: 0x%08lx\n", status);
        ok_long(count_alias(__LINE__, domain, 2, both, rid), 0);

        status = pSamDeleteAlias(alias);
        ok(status == 0, "SamDeleteAlias: 0x%08lx\n", status);
        if (status != 0)
            pSamClose(alias);
    }
    pSamClose(domain);
}

START_TEST(SamGetAliasMembership)
{
    static SID_IDENTIFIER_AUTHORITY nt = {SECURITY_NT_AUTHORITY};
    HMODULE samlib = LoadLibraryW(L"samlib.dll");
    F_SamConnect pSamConnect;
    F_SamOpenDomain pSamOpenDomain;
    F_SamClose pSamClose;
    HANDLE server = NULL, domain = NULL;
    PSID builtin, interactive, authenticated;
    UCHAR bad[SECURITY_MAX_SID_SIZE];
    PSID sids[2];
    LONG status;

    pSamConnect = (F_SamConnect)GetProcAddress(samlib, "SamConnect");
    pSamOpenDomain = (F_SamOpenDomain)GetProcAddress(samlib, "SamOpenDomain");
    pSamClose = (F_SamClose)GetProcAddress(samlib, "SamCloseHandle");
    pSamGetAliasMembership = (F_SamGetAliasMembership)GetProcAddress(samlib, "SamGetAliasMembership");
    pSamFree = (F_SamFree)GetProcAddress(samlib, "SamFreeMemory");
    if (!pSamConnect || !pSamOpenDomain || !pSamClose || !pSamGetAliasMembership || !pSamFree)
    {
        skip("samlib.dll is missing a function\n");
        return;
    }

    AllocateAndInitializeSid(&nt, 1, SECURITY_BUILTIN_DOMAIN_RID, 0, 0, 0, 0, 0, 0, 0, &builtin);
    AllocateAndInitializeSid(&nt, 1, SECURITY_INTERACTIVE_RID, 0, 0, 0, 0, 0, 0, 0, &interactive);
    AllocateAndInitializeSid(&nt, 1, SECURITY_AUTHENTICATED_USER_RID, 0, 0, 0, 0, 0, 0, 0, &authenticated);

    /* SAM_SERVER_CONNECT | SAM_SERVER_LOOKUP_DOMAIN */
    status = pSamConnect(NULL, &server, 0x0021, NULL);
    ok(status == 0, "SamConnect: 0x%08lx\n", status);
    if (status != 0)
        goto done;
    /* DOMAIN_GET_ALIAS_MEMBERSHIP | DOMAIN_LOOKUP */
    status = pSamOpenDomain(server, 0x0280, builtin, &domain);
    ok(status == 0, "SamOpenDomain: 0x%08lx\n", status);
    if (status != 0)
        goto done;

    sids[0] = interactive;
    sids[1] = authenticated;
    check_membership(__LINE__, domain, 1, sids, TRUE);
    check_membership(__LINE__, domain, 2, sids, TRUE);
    check_membership(__LINE__, domain, 0, sids, FALSE);

    check_invalid(__LINE__, domain, interactive, NULL);
    check_invalid(__LINE__, domain, NULL, interactive);

    /* a SID of another revision */
    CopySid(sizeof(bad), bad, interactive);
    ((SID *)bad)->Revision = 2;
    check_invalid(__LINE__, domain, interactive, bad);

    /* the service still answers */
    check_membership(__LINE__, domain, 2, sids, TRUE);

    test_members(samlib, server, pSamOpenDomain, pSamClose, interactive, authenticated);

done:
    if (domain)
        pSamClose(domain);
    if (server)
        pSamClose(server);
    FreeSid(builtin);
    FreeSid(interactive);
    FreeSid(authenticated);
}
