/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The registry store of the deployment service: its keys, its protection, its version, its journal
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <sddl.h>
#include <aclapi.h>
#include "appxcore.h"

LONG WINAPI RegDeleteTreeW(HKEY hKey, LPCWSTR lpSubKey);

static WCHAR g_root[128];

static BOOL has_ace(PACL acl, PCWSTR sid_text, ACCESS_MASK mask_min, ACCESS_MASK mask_forbidden)
{
    PSID sid;
    ACL_SIZE_INFORMATION info;
    DWORD i;
    BOOL found = FALSE;

    if (!ConvertStringSidToSidW(sid_text, &sid)) return FALSE;
    GetAclInformation(acl, &info, sizeof(info), AclSizeInformation);
    for (i = 0; i < info.AceCount; i++)
    {
        ACCESS_ALLOWED_ACE *ace;

        if (!GetAce(acl, i, (PVOID *)&ace) || ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) continue;
        if (!EqualSid((PSID)&ace->SidStart, sid)) continue;
        if ((ace->Mask & mask_min) == mask_min && !(ace->Mask & mask_forbidden)) found = TRUE;
    }
    LocalFree(sid);
    return found;
}

/* the DACL of HKLM\<path>: exactly the entries of the rule, protected from inheritance */
static void check_key(PCWSTR sub, BOOL users_read)
{
    WCHAR path[256];
    HKEY key;
    PSECURITY_DESCRIPTOR sd;
    PACL dacl;
    ACL_SIZE_INFORMATION info;
    DWORD error;
    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD revision;

    _snwprintf(path, _countof(path), L"%ls%ls%ls", g_root, sub[0] ? L"\\" : L"", sub);
    error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, READ_CONTROL, &key);
    ok(error == ERROR_SUCCESS, "%ls: RegOpenKeyEx %lu\n", path, error);
    if (error) return;
    error = GetSecurityInfo(key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &sd);
    ok(error == ERROR_SUCCESS, "%ls: GetSecurityInfo %lu\n", path, error);
    if (!error)
    {
        GetSecurityDescriptorControl(sd, &control, &revision);
        ok(control & SE_DACL_PROTECTED, "%ls: the DACL is not protected\n", path);
        GetAclInformation(dacl, &info, sizeof(info), AclSizeInformation);
        ok(info.AceCount == (users_read ? 3 : 2), "%ls: %lu entries\n", path, info.AceCount);
        ok(has_ace(dacl, L"S-1-5-18", KEY_ALL_ACCESS, 0), "%ls: SYSTEM does not have full access\n", path);
        /* a store for a test gives the administrators full access (the service's own gives them read: AppxService) */
        ok(has_ace(dacl, L"S-1-5-32-544", KEY_ALL_ACCESS, 0), "%ls: administrators do not have full access\n", path);
        ok(has_ace(dacl, L"S-1-5-32-545", KEY_READ, KEY_SET_VALUE | KEY_CREATE_SUB_KEY | DELETE | WRITE_DAC | WRITE_OWNER) == users_read,
           "%ls: users' entry is %d, expected %d\n", path, !users_read, users_read);
        LocalFree(sd);
    }
    RegCloseKey(key);
}

static DWORD g_recovered;
static GUID g_recovered_ids[8];
static BOOL g_recover_answer;

static BOOL recover(void *context, const GUID *id, DWORD kind, DWORD step, const WCHAR *target, const WCHAR *user_sid)
{
    if (g_recovered < 8) g_recovered_ids[g_recovered] = *id;
    g_recovered++;
    ok(kind == 4 && step == 2 && !wcscmp(target, L"Family_x"), "entry: kind %lu step %lu target %ls\n", kind, step, target);
    ok(!wcscmp(user_sid, L"S-1-5-21-1-2-3-1000"), "entry: user %ls\n", user_sid);
    return g_recover_answer;
}

/* the entries of the second recovery: a long target, and one a crash cut short */
static WCHAR g_long_target[20001];
static DWORD g_seen_long, g_seen_cut;

static BOOL recover2(void *context, const GUID *id, DWORD kind, DWORD step, const WCHAR *target, const WCHAR *user_sid)
{
    if (id->Data1 == 0x55555555)
    {
        g_seen_long++;
        ok(kind == 1 && !wcscmp(target, g_long_target) && !wcscmp(user_sid, L"S-1-5-21-1-2-3-1000"),
           "long entry: kind %lu, target of %Iu units, user %ls\n", kind, wcslen(target), user_sid);
    }
    else
    {
        g_seen_cut++;
        ok(kind == 0 && !target[0] && !user_sid[0], "cut entry: kind %lu target %ls user %ls\n", kind, target, user_sid);
    }
    return TRUE;
}

START_TEST(AppxStore)
{
    DWORD error, version, size, type;
    HKEY key;
    GUID id1 = { 0x11111111, 0x2222, 0x3333, { 4, 5, 6, 7, 8, 9, 10, 11 } };
    GUID id2 = { 0xAAAAAAAA, 0xBBBB, 0xCCCC, { 0xDD, 0xEE, 0xFF, 0, 1, 2, 3, 4 } };
    WCHAR path[256];

    _snwprintf(g_root, _countof(g_root), L"SOFTWARE\\ReactOS\\Nitro\\AppxTest-%lu", GetCurrentProcessId());

    /* a new store: keys, version, protection */
    error = appx_store_open(g_root);
    ok(error == ERROR_SUCCESS, "appx_store_open: %lu\n", error);
    if (error)
    {
        skip("no store (not an administrator?)\n");
        return;
    }
    check_key(L"", FALSE);
    check_key(L"Packages", TRUE);
    check_key(L"Provisioned", TRUE);
    check_key(L"Users", FALSE);
    check_key(L"Deprovisioned", FALSE);
    check_key(L"Journal", FALSE);
    error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, g_root, 0, KEY_QUERY_VALUE, &key);
    size = sizeof(version);
    ok(error == ERROR_SUCCESS && RegQueryValueExW(key, L"Version", NULL, &type, (BYTE *)&version, &size) == ERROR_SUCCESS &&
       type == REG_DWORD && version == APPX_STORE_VERSION, "version\n");
    RegCloseKey(key);

    /* opening again keeps everything; a key whose protection somebody changed is brought back */
    ok(appx_store_open(g_root) == ERROR_SUCCESS, "second open\n");
    error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, g_root, 0, WRITE_DAC, &key);
    if (error == ERROR_SUCCESS)
    {
        PSECURITY_DESCRIPTOR sd;

        ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;OICI;KA;;;WD)", SDDL_REVISION_1, &sd, NULL);
        error = RegSetKeySecurity(key, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, sd);
        LocalFree(sd);
        RegCloseKey(key);
        ok(error == ERROR_SUCCESS, "RegSetKeySecurity %lu\n", error);
        ok(appx_store_open(g_root) == ERROR_SUCCESS, "open after a change\n");
        check_key(L"", FALSE);
    }

    /* a journal: entries stay until the operation ends */
    ok(appx_journal_begin(g_root, &id1, 4, L"Family_x", L"S-1-5-21-1-2-3-1000") == ERROR_SUCCESS, "journal begin\n");
    ok(appx_journal_begin(g_root, &id1, 4, L"Family_x", L"S-1-5-21-1-2-3-1000") == ERROR_ALREADY_EXISTS, "the same entry twice\n");
    ok(appx_journal_begin(g_root, &id2, 4, L"Family_x", L"S-1-5-21-1-2-3-1000") == ERROR_SUCCESS, "journal begin 2\n");
    ok(appx_journal_step(g_root, &id1, 2) == ERROR_SUCCESS, "journal step\n");
    ok(appx_journal_step(g_root, &id2, 2) == ERROR_SUCCESS, "journal step 2\n");
    ok(appx_journal_end(g_root, &id2) == ERROR_SUCCESS, "journal end\n");
    ok(appx_journal_end(g_root, &id2) != ERROR_SUCCESS, "journal end twice\n");

    /* recovery: the entry that is left is reported; if the handler says no, it stays */
    g_recovered = 0;
    g_recover_answer = FALSE;
    error = appx_journal_recover(g_root, recover, NULL);
    ok(error == ERROR_SUCCESS && g_recovered == 1 && IsEqualGUID(&g_recovered_ids[0], &id1), "recover: %lu, %lu entries\n", error, g_recovered);
    g_recovered = 0;
    g_recover_answer = TRUE;
    error = appx_journal_recover(g_root, recover, NULL);
    ok(error == ERROR_SUCCESS && g_recovered == 1, "recover again: %lu, %lu entries\n", error, g_recovered);
    g_recovered = 0;
    error = appx_journal_recover(g_root, recover, NULL);
    ok(error == ERROR_SUCCESS && g_recovered == 0, "recover after the answer yes: %lu, %lu entries\n", error, g_recovered);

    /* a name in the journal that is not an id is left alone */
    _snwprintf(path, _countof(path), L"%ls\\Journal\\not-a-guid", g_root);
    error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL);
    ok(error == ERROR_SUCCESS, "create\n");
    RegCloseKey(key);
    g_recovered = 0;
    error = appx_journal_recover(g_root, recover, NULL);
    ok(error == ERROR_SUCCESS && g_recovered == 0, "a strange name: %lu, %lu entries\n", error, g_recovered);
    ok(RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key) == ERROR_SUCCESS, "the strange name was removed\n");
    RegCloseKey(key);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, path);

    /* recovery gets a target of any length whole, and the user; an entry a crash cut before its values were written
     * comes as kind 0 */
    {
        GUID id3 = { 0x55555555, 1, 2, { 3, 4, 5, 6, 7, 8, 9, 10 } };
        DWORD i, step = 1;

        for (i = 0; i < _countof(g_long_target) - 1; i++) g_long_target[i] = L'a' + (WCHAR)(i % 26);
        ok(appx_journal_begin(g_root, &id3, 1, g_long_target, L"S-1-5-21-1-2-3-1000") == ERROR_SUCCESS, "journal begin, long target\n");
        _snwprintf(path, _countof(path), L"%ls\\Journal\\{66666666-0001-0002-0304-05060708090A}", g_root);
        error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL);
        ok(error == ERROR_SUCCESS, "create a cut entry: %lu\n", error);
        if (!error)
        {
            RegSetValueExW(key, L"Step", 0, REG_DWORD, (BYTE *)&step, sizeof(step));
            RegCloseKey(key);
        }
        error = appx_journal_recover(g_root, recover2, NULL);
        ok(error == ERROR_SUCCESS && g_seen_long == 1 && g_seen_cut == 1, "recover: %lu, long %lu, cut %lu\n", error, g_seen_long, g_seen_cut);
    }

    /* a version this service does not know: refused, nothing changed */
    error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, g_root, 0, KEY_SET_VALUE, &key);
    version = 2;
    RegSetValueExW(key, L"Version", 0, REG_DWORD, (BYTE *)&version, sizeof(version));
    RegCloseKey(key);
    error = appx_store_open(g_root);
    ok(error == ERROR_PACKAGE_REPOSITORY_CORRUPTED, "version 2: %lu\n", error);
    RegOpenKeyExW(HKEY_LOCAL_MACHINE, g_root, 0, KEY_QUERY_VALUE, &key);
    size = sizeof(version);
    RegQueryValueExW(key, L"Version", NULL, &type, (BYTE *)&version, &size);
    RegCloseKey(key);
    ok(version == 2, "the version was changed to %lu\n", version);

    /* a name that is too long */
    {
        WCHAR Long[600];
        DWORD i;

        for (i = 0; i < _countof(Long) - 1; i++) Long[i] = L'a';
        Long[_countof(Long) - 1] = 0;
        ok(appx_store_open(Long) != ERROR_SUCCESS, "a root of 599 units\n");
    }

    RegDeleteTreeW(HKEY_LOCAL_MACHINE, g_root);
}

/* HKLM\<path>: a DACL that is not protected and has only inherited entries (what a key made with no descriptor gets) */
static void check_inherited(PCWSTR path)
{
    HKEY key;
    PSECURITY_DESCRIPTOR sd;
    PACL dacl;
    ACL_SIZE_INFORMATION info;
    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD error, revision, i, own = 0;

    error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, READ_CONTROL, &key);
    ok(error == ERROR_SUCCESS, "%ls: RegOpenKeyEx %lu\n", path, error);
    if (error) return;
    error = GetSecurityInfo(key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &sd);
    ok(error == ERROR_SUCCESS, "%ls: GetSecurityInfo %lu\n", path, error);
    if (!error)
    {
        GetSecurityDescriptorControl(sd, &control, &revision);
        ok(!(control & SE_DACL_PROTECTED), "%ls: the DACL is protected\n", path);
        GetAclInformation(dacl, &info, sizeof(info), AclSizeInformation);
        for (i = 0; i < info.AceCount; i++)
        {
            ACE_HEADER *ace;

            if (GetAce(dacl, i, (PVOID *)&ace) && !(ace->AceFlags & INHERITED_ACE)) own++;
        }
        ok(info.AceCount > 0 && own == 0, "%ls: %lu entries, %lu not inherited\n", path, info.AceCount, own);
        /* users read SOFTWARE and what is made below it with no descriptor */
        ok(has_ace(dacl, L"S-1-5-32-545", KEY_READ, 0), "%ls: users cannot read\n", path);
        LocalFree(sd);
    }
    RegCloseKey(key);
}

/* A store opened where the keys above it are missing: those are made with the security they inherit, as any program would make
 * them; only the store's own key (and those below it) have its protected descriptor */
START_TEST(AppxStoreParent)
{
    WCHAR top[96], parent[128], probe[160];
    HKEY key;
    DWORD error, disposition;

    _snwprintf(top, _countof(top), L"SOFTWARE\\ReactOS\\AppxParentTest-%lu", GetCurrentProcessId());
    _snwprintf(parent, _countof(parent), L"%ls\\Nitro", top);
    _snwprintf(g_root, _countof(g_root), L"%ls\\Appx", parent);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, top);
    error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, top, 0, KEY_QUERY_VALUE, &key);
    ok(error == ERROR_FILE_NOT_FOUND, "%ls is there before the test: %lu\n", top, error);
    if (!error) RegCloseKey(key);

    error = appx_store_open(g_root);
    ok(error == ERROR_SUCCESS, "appx_store_open: %lu\n", error);
    if (error)
    {
        skip("no store (not an administrator?)\n");
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, top);
        return;
    }
    /* P1: the keys made on the way inherit */
    check_inherited(top);
    check_inherited(parent);
    /* P2: an administrator (this test) makes a key next to the store, as other parts of the system do below Nitro */
    _snwprintf(probe, _countof(probe), L"%ls\\Other", parent);
    error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, probe, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &key, &disposition);
    ok(error == ERROR_SUCCESS && disposition == REG_CREATED_NEW_KEY, "a key next to the store: %lu, %lu\n", error, disposition);
    if (!error) RegCloseKey(key);
    /* P3: the store's own keys keep their protected descriptor */
    check_key(L"", FALSE);
    check_key(L"Packages", TRUE);
    check_key(L"Journal", FALSE);
    /* P4: a second open (the keys are all there) changes nothing above the store */
    ok(appx_store_open(g_root) == ERROR_SUCCESS, "second open\n");
    check_inherited(parent);

    RegDeleteTreeW(HKEY_LOCAL_MACHINE, top);
}
