/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SamGetAliasMembership with a good SID array, and with a NULL or invalid SID in it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winnt.h>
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

done:
    if (domain)
        pSamClose(domain);
    if (server)
        pSamClose(server);
    FreeSid(builtin);
    FreeSid(interactive);
    FreeSid(authenticated);
}
